//! Sans-IO WebPKI TLS 1.3/1.2 (+ ALPN h2/http1.1) WASM engine for `holywisp/transport`.
//!
//! Uses `rustls::client::UnbufferedClientConnection` + pure-Rust `rustls-rustcrypto` +
//! `webpki-roots`: zero `std::time` panics on wasm32, zero SharedArrayBuffer, zero COOP/COEP,
//! non-SIMD baseline + SIMD128 build.
//!
//! Host imports (module "env"):
//!   - `hw_random(ptr: u32, len: u32) -> i32`: fills `len` cryptographically secure random bytes.
//!   - `hw_now_ms() -> f64`: current Unix epoch milliseconds (for certificate validity checks).

use std::collections::{HashMap, VecDeque};
use std::sync::{Arc, Mutex, OnceLock};

use rustls::client::UnbufferedClientConnection;
use rustls::pki_types::{ServerName, UnixTime};
use rustls::unbuffered::{ConnectionState, EncodeError, EncryptError, UnbufferedStatus};
use rustls::{ClientConfig, RootCertStore};

#[link(wasm_import_module = "env")]
extern "C" {
    fn hw_random(ptr: u32, len: u32) -> i32;
    fn hw_now_ms() -> f64;
}

fn custom_getrandom(buf: &mut [u8]) -> Result<(), getrandom::Error> {
    if buf.is_empty() {
        return Ok(());
    }
    let rc = unsafe { hw_random(buf.as_mut_ptr() as u32, buf.len() as u32) };
    if rc == 0 {
        Ok(())
    } else {
        Err(getrandom::Error::UNSUPPORTED)
    }
}

getrandom::register_custom_getrandom!(custom_getrandom);

#[derive(Debug)]
struct HostTimeProvider;

impl rustls::time_provider::TimeProvider for HostTimeProvider {
    fn current_time(&self) -> Option<UnixTime> {
        let ms = unsafe { hw_now_ms() };
        if ms.is_finite() && ms >= 0.0 {
            Some(UnixTime::since_unix_epoch(std::time::Duration::from_millis(
                ms as u64,
            )))
        } else {
            None
        }
    }
}

struct TlsSession {
    conn: UnbufferedClientConnection,
    in_enc: Vec<u8>,
    out_enc: VecDeque<u8>,
    out_app: VecDeque<u8>,
    pending_app: VecDeque<u8>,
    handshaking: bool,
    closed: bool,
    eof: bool,
    want_close: bool,
    alpn_h2: bool,
    last_err: String,
}

impl TlsSession {
    fn pump(&mut self) -> Result<(), String> {
        let mut scratch = vec![0u8; 20480];
        loop {
            let UnbufferedStatus { discard, state } = self.conn.process_tls_records(&mut self.in_enc);
            let mut progressed = false;
            match state {
                Ok(ConnectionState::EncodeTlsData(mut st)) => {
                    match st.encode(&mut scratch) {
                        Ok(n) => {
                            self.out_enc.extend(&scratch[..n]);
                            progressed = true;
                        }
                        Err(EncodeError::InsufficientSize(e)) => {
                            scratch.resize(e.required_size, 0);
                            if let Ok(n) = st.encode(&mut scratch) {
                                self.out_enc.extend(&scratch[..n]);
                                progressed = true;
                            }
                        }
                        Err(e) => {
                            if discard > 0 {
                                self.in_enc.drain(..discard);
                            }
                            return Err(format!("{e:?}"));
                        }
                    }
                }
                Ok(ConnectionState::TransmitTlsData(st)) => {
                    st.done();
                    progressed = true;
                }
                Ok(ConnectionState::ReadTraffic(mut st)) => {
                    self.handshaking = false;
                    while let Some(res) = st.next_record() {
                        match res {
                            Ok(rec) => {
                                self.out_app.extend(rec.payload);
                                progressed = true;
                            }
                            Err(e) => {
                                if discard > 0 {
                                    self.in_enc.drain(..discard);
                                }
                                return Err(e.to_string());
                            }
                        }
                    }
                }
                Ok(ConnectionState::WriteTraffic(mut st)) => {
                    self.handshaking = false;
                    if !self.pending_app.is_empty() {
                        let take = self.pending_app.len().min(16384);
                        let mut chunk = Vec::with_capacity(take);
                        for _ in 0..take {
                            if let Some(b) = self.pending_app.pop_front() {
                                chunk.push(b);
                            }
                        }
                        match st.encrypt(&chunk, &mut scratch) {
                            Ok(n) => {
                                self.out_enc.extend(&scratch[..n]);
                                progressed = true;
                            }
                            Err(EncryptError::InsufficientSize(e)) => {
                                scratch.resize(e.required_size, 0);
                                match st.encrypt(&chunk, &mut scratch) {
                                    Ok(n) => {
                                        self.out_enc.extend(&scratch[..n]);
                                        progressed = true;
                                    }
                                    Err(err) => {
                                        if discard > 0 {
                                            self.in_enc.drain(..discard);
                                        }
                                        return Err(format!("{err:?}"));
                                    }
                                }
                            }
                            Err(err) => {
                                if discard > 0 {
                                    self.in_enc.drain(..discard);
                                }
                                return Err(format!("{err:?}"));
                            }
                        }
                    } else if self.want_close && !self.closed {
                        self.want_close = false;
                        self.closed = true;
                        if let Ok(n) = st.queue_close_notify(&mut scratch) {
                            self.out_enc.extend(&scratch[..n]);
                            progressed = true;
                        }
                    }
                }
                Ok(ConnectionState::BlockedHandshake) => {}
                Ok(ConnectionState::PeerClosed) | Ok(ConnectionState::Closed) => {
                    self.eof = true;
                    self.closed = true;
                }
                Ok(_) => {}
                Err(e) => {
                    if discard > 0 {
                        self.in_enc.drain(..discard);
                    }
                    return Err(e.to_string());
                }
            }
            if discard > 0 {
                self.in_enc.drain(..discard);
                progressed = true;
            }
            if !self.handshaking && !self.alpn_h2 {
                if let Some(b"h2") = self.conn.alpn_protocol() {
                    self.alpn_h2 = true;
                }
            }
            if !progressed {
                break;
            }
        }
        Ok(())
    }
}

static ROOTS: OnceLock<Arc<RootCertStore>> = OnceLock::new();
static SESSIONS: OnceLock<Mutex<(u32, HashMap<u32, TlsSession>)>> = OnceLock::new();

fn roots() -> Arc<RootCertStore> {
    ROOTS
        .get_or_init(|| {
            let mut store = RootCertStore::empty();
            store.extend(webpki_roots::TLS_SERVER_ROOTS.iter().cloned());
            Arc::new(store)
        })
        .clone()
}

fn sessions() -> &'static Mutex<(u32, HashMap<u32, TlsSession>)> {
    SESSIONS.get_or_init(|| Mutex::new((1, HashMap::new())))
}

#[no_mangle]
pub extern "C" fn hw_alloc(len: usize) -> *mut u8 {
    let mut buf = Vec::<u8>::with_capacity(len);
    let ptr = buf.as_mut_ptr();
    std::mem::forget(buf);
    ptr
}

#[no_mangle]
pub extern "C" fn hw_dealloc(ptr: *mut u8, len: usize) {
    if !ptr.is_null() {
        unsafe {
            let _ = Vec::from_raw_parts(ptr, 0, len);
        }
    }
}

#[no_mangle]
pub extern "C" fn hw_tls_new(
    host_ptr: *const u8,
    host_len: usize,
    alpn_flags: u32,
    ech_ptr: *const u8,
    ech_len: usize,
) -> u32 {
    let _ = (ech_ptr, ech_len);
    if host_ptr.is_null() || host_len == 0 {
        return 0;
    }
    let host_bytes = unsafe { std::slice::from_raw_parts(host_ptr, host_len) };
    let Ok(host_str) = std::str::from_utf8(host_bytes) else {
        return 0;
    };
    let Ok(server_name) = ServerName::try_from(host_str.to_string()) else {
        return 0;
    };

    let provider = Arc::new(rustls_rustcrypto::provider());
    let Ok(builder) = ClientConfig::builder_with_details(provider, Arc::new(HostTimeProvider))
        .with_safe_default_protocol_versions()
    else {
        return 0;
    };

    let mut cfg = builder.with_root_certificates(roots()).with_no_client_auth();
    let mut alpn = Vec::new();
    if (alpn_flags & 1) != 0 {
        alpn.push(b"h2".to_vec());
    }
    if (alpn_flags & 2) != 0 || alpn.is_empty() {
        alpn.push(b"http/1.1".to_vec());
    }
    cfg.alpn_protocols = alpn;

    let Ok(conn) = UnbufferedClientConnection::new(Arc::new(cfg), server_name) else {
        return 0;
    };

    let mut sess = TlsSession {
        conn,
        in_enc: Vec::with_capacity(16384),
        out_enc: VecDeque::with_capacity(16384),
        out_app: VecDeque::with_capacity(16384),
        pending_app: VecDeque::with_capacity(8192),
        handshaking: true,
        closed: false,
        eof: false,
        want_close: false,
        alpn_h2: false,
        last_err: String::new(),
    };
    // Emit initial ClientHello immediately.
    if let Err(e) = sess.pump() {
        sess.last_err = e;
        return 0;
    }

    let mut guard = sessions().lock().unwrap();
    let id = guard.0;
    guard.0 = id.wrapping_add(1).max(1);
    guard.1.insert(id, sess);
    id
}

#[no_mangle]
pub extern "C" fn hw_tls_free(id: u32) {
    let mut guard = sessions().lock().unwrap();
    guard.1.remove(&id);
}

#[no_mangle]
pub extern "C" fn hw_tls_feed_net(id: u32, ptr: *const u8, len: usize) -> i32 {
    if ptr.is_null() || len == 0 {
        return 0;
    }
    let data = unsafe { std::slice::from_raw_parts(ptr, len) };
    let mut guard = sessions().lock().unwrap();
    let Some(sess) = guard.1.get_mut(&id) else {
        return -1;
    };
    sess.in_enc.extend_from_slice(data);
    if let Err(e) = sess.pump() {
        sess.last_err = e;
        return -1;
    }
    len as i32
}

#[no_mangle]
pub extern "C" fn hw_tls_pull_net(id: u32, out_ptr: *mut u8, out_cap: usize) -> i32 {
    if out_ptr.is_null() || out_cap == 0 {
        return 0;
    }
    let out = unsafe { std::slice::from_raw_parts_mut(out_ptr, out_cap) };
    let mut guard = sessions().lock().unwrap();
    let Some(sess) = guard.1.get_mut(&id) else {
        return -1;
    };
    let n = sess.out_enc.len().min(out.len());
    for slot in &mut out[..n] {
        *slot = sess.out_enc.pop_front().unwrap();
    }
    n as i32
}

#[no_mangle]
pub extern "C" fn hw_tls_write_app(id: u32, ptr: *const u8, len: usize) -> i32 {
    if ptr.is_null() || len == 0 {
        return 0;
    }
    let data = unsafe { std::slice::from_raw_parts(ptr, len) };
    let mut guard = sessions().lock().unwrap();
    let Some(sess) = guard.1.get_mut(&id) else {
        return -1;
    };
    sess.pending_app.extend(data);
    if let Err(e) = sess.pump() {
        sess.last_err = e;
        return -1;
    }
    len as i32
}

#[no_mangle]
pub extern "C" fn hw_tls_read_app(id: u32, out_ptr: *mut u8, out_cap: usize) -> i32 {
    if out_ptr.is_null() || out_cap == 0 {
        return 0;
    }
    let out = unsafe { std::slice::from_raw_parts_mut(out_ptr, out_cap) };
    let mut guard = sessions().lock().unwrap();
    let Some(sess) = guard.1.get_mut(&id) else {
        return -1;
    };
    if sess.out_app.is_empty() {
        return if sess.eof { -2 } else { 0 };
    }
    let n = sess.out_app.len().min(out.len());
    for slot in &mut out[..n] {
        *slot = sess.out_app.pop_front().unwrap();
    }
    n as i32
}

#[no_mangle]
pub extern "C" fn hw_tls_is_handshaking(id: u32) -> i32 {
    let guard = sessions().lock().unwrap();
    match guard.1.get(&id) {
        Some(sess) => if sess.handshaking { 1 } else { 0 },
        None => -1,
    }
}

#[no_mangle]
pub extern "C" fn hw_tls_alpn(id: u32) -> i32 {
    let guard = sessions().lock().unwrap();
    match guard.1.get(&id) {
        Some(sess) => if sess.alpn_h2 { 2 } else { 0 },
        None => -1,
    }
}

#[no_mangle]
pub extern "C" fn hw_tls_close(id: u32) {
    let mut guard = sessions().lock().unwrap();
    if let Some(sess) = guard.1.get_mut(&id) {
        sess.want_close = true;
        let _ = sess.pump();
    }
}

#[no_mangle]
pub extern "C" fn hw_tls_last_error(id: u32, out_ptr: *mut u8, out_cap: usize) -> i32 {
    if out_ptr.is_null() || out_cap == 0 {
        return 0;
    }
    let guard = sessions().lock().unwrap();
    let Some(sess) = guard.1.get(&id) else {
        return 0;
    };
    let bytes = sess.last_err.as_bytes();
    let n = bytes.len().min(out_cap);
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_ptr, n);
    }
    n as i32
}
