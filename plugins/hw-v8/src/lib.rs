//! Standalone out-of-tree V8 isolate runtime plugin (`libhw_v8.so`) for holyWisp.

pub mod abi;
pub mod ext_bridge;
mod host_bindings;
mod runtime;

use abi::{
    cstr_to_str, write_c_err, HwJsHostV1, HwJsRequest, HwJsResponse, HwJsRuntimeV1,
    HW_JS_RUNTIME_ABI_VERSION,
};
use libc::{c_char, c_int, c_void, size_t};
use runtime::{ExecMode, ExecResult, OwnedRequest, V8Runtime};
use std::ptr;

static RUNTIME_NAME: &[u8] = b"v8\0";

unsafe extern "C" fn v8_create(
    site_root: *const c_char,
    config_json: *const c_char,
    err: *mut c_char,
    err_cap: size_t,
) -> *mut c_void {
    let root = cstr_to_str(site_root).unwrap_or("").to_string();
    let cfg = cstr_to_str(config_json).map(|s| s.to_string());
    match V8Runtime::new(root, cfg) {
        Ok(rt) => Box::into_raw(Box::new(rt)) as *mut c_void,
        Err(msg) => {
            write_c_err(err, err_cap, &msg);
            ptr::null_mut()
        }
    }
}

unsafe extern "C" fn v8_destroy(ctx: *mut c_void) {
    if !ctx.is_null() {
        drop(Box::from_raw(ctx as *mut V8Runtime));
    }
}

unsafe fn v8_exec_common(
    ctx: *mut c_void,
    req: *const HwJsRequest,
    resp: *mut HwJsResponse,
    err: *mut c_char,
    err_cap: size_t,
    mode: ExecMode,
) -> c_int {
    if ctx.is_null() || req.is_null() || resp.is_null() {
        write_c_err(err, err_cap, "null argument to hw_v8");
        return -1;
    }
    let rt = &*(ctx as *const V8Runtime);
    let owned_req = OwnedRequest::from_raw(&*req, mode);
    match rt.exec(owned_req) {
        ExecResult::Handled(owned_resp) => {
            if let Err(e) = owned_resp.write_into(&mut *resp) {
                write_c_err(err, err_cap, &e);
                return -1;
            }
            1
        }
        ExecResult::Streamed => 1,
        ExecResult::Declined => 0,
        ExecResult::Error(msg) => {
            write_c_err(err, err_cap, &msg);
            -1
        }
    }
}

unsafe extern "C" fn v8_render_ssr(
    ctx: *mut c_void,
    req: *const HwJsRequest,
    resp: *mut HwJsResponse,
    err: *mut c_char,
    err_cap: size_t,
) -> c_int {
    v8_exec_common(ctx, req, resp, err, err_cap, ExecMode::Ssr)
}

unsafe extern "C" fn v8_exec_api(
    ctx: *mut c_void,
    req: *const HwJsRequest,
    resp: *mut HwJsResponse,
    err: *mut c_char,
    err_cap: size_t,
) -> c_int {
    v8_exec_common(ctx, req, resp, err, err_cap, ExecMode::Api)
}

unsafe extern "C" fn v8_invalidate_module(
    ctx: *mut c_void,
    module_path: *const c_char,
    generation: u64,
) -> c_int {
    if ctx.is_null() {
        return -1;
    }
    let rt = &*(ctx as *const V8Runtime);
    let mp = cstr_to_str(module_path).map(|s| s.to_string());
    rt.invalidate_module(mp, generation)
}

unsafe extern "C" fn v8_set_host(ctx: *mut c_void, host: *const HwJsHostV1) {
    if ctx.is_null() {
        return;
    }
    let rt = &*(ctx as *const V8Runtime);
    rt.set_host(host);
}

unsafe extern "C" fn v8_on_ws_open(
    ctx: *mut c_void,
    conn_id: u64,
    path: *const c_char,
    query: *const c_char,
    client_ip: *const c_char,
    headers: *const abi::HwJsKv,
    header_count: size_t,
    err: *mut c_char,
    err_cap: size_t,
) -> c_int {
    if ctx.is_null() {
        write_c_err(err, err_cap, "null ctx in v8_on_ws_open");
        return -1;
    }
    let rt = &*(ctx as *const V8Runtime);
    let mut hdrs = Vec::new();
    if !headers.is_null() && header_count > 0 {
        for kv in std::slice::from_raw_parts(headers, header_count) {
            if let (Some(k), Some(v)) = (cstr_to_str(kv.key), cstr_to_str(kv.value)) {
                hdrs.push((k.to_string(), v.to_string()));
            }
        }
    }
    match rt.ws_open(
        conn_id,
        cstr_to_str(path).unwrap_or("/").to_string(),
        cstr_to_str(query).map(|s| s.to_string()),
        cstr_to_str(client_ip).map(|s| s.to_string()),
        hdrs,
    ) {
        Ok(()) => 0,
        Err(msg) => {
            write_c_err(err, err_cap, &msg);
            -1
        }
    }
}

unsafe extern "C" fn v8_on_ws_message(
    ctx: *mut c_void,
    conn_id: u64,
    is_binary: c_int,
    data: *const u8,
    len: size_t,
    err: *mut c_char,
    err_cap: size_t,
) -> c_int {
    if ctx.is_null() {
        write_c_err(err, err_cap, "null ctx in v8_on_ws_message");
        return -1;
    }
    let rt = &*(ctx as *const V8Runtime);
    let bytes = if !data.is_null() && len > 0 {
        std::slice::from_raw_parts(data, len).to_vec()
    } else {
        Vec::new()
    };
    match rt.ws_message(conn_id, is_binary != 0, bytes) {
        Ok(()) => 0,
        Err(msg) => {
            write_c_err(err, err_cap, &msg);
            -1
        }
    }
}

unsafe extern "C" fn v8_on_ws_close(
    ctx: *mut c_void,
    conn_id: u64,
    code: u16,
    reason: *const c_char,
) {
    if ctx.is_null() {
        return;
    }
    let rt = &*(ctx as *const V8Runtime);
    rt.ws_close(conn_id, code, cstr_to_str(reason).map(|s| s.to_string()));
}

static VTABLE: HwJsRuntimeV1 = HwJsRuntimeV1 {
    abi_version: HW_JS_RUNTIME_ABI_VERSION,
    name: RUNTIME_NAME.as_ptr() as *const c_char,
    create: Some(v8_create),
    destroy: Some(v8_destroy),
    render_ssr: Some(v8_render_ssr),
    exec_api: Some(v8_exec_api),
    invalidate_module: Some(v8_invalidate_module),
    set_host: Some(v8_set_host),
    on_ws_open: Some(v8_on_ws_open),
    on_ws_message: Some(v8_on_ws_message),
    on_ws_close: Some(v8_on_ws_close),
};

/// Build a serialized V8 startup heap snapshot (SHIMS_JS + optional extra UTF-8 script).
/// Caller frees `*out_buf` via `hw_v8_free_snapshot_v1(*out_buf, *out_len)`.
#[no_mangle]
pub unsafe extern "C" fn hw_v8_create_snapshot_v1(
    script_utf8: *const c_char,
    script_len: size_t,
    out_buf: *mut *mut u8,
    out_len: *mut size_t,
    err: *mut c_char,
    err_cap: size_t,
) -> c_int {
    if out_buf.is_null() || out_len.is_null() {
        write_c_err(err, err_cap, "null out_buf/out_len");
        return -1;
    }
    *out_buf = ptr::null_mut();
    *out_len = 0;
    let extra = if !script_utf8.is_null() && script_len > 0 {
        let slice = std::slice::from_raw_parts(script_utf8 as *const u8, script_len);
        match std::str::from_utf8(slice) {
            Ok(s) => Some(s),
            Err(_) => {
                write_c_err(err, err_cap, "snapshot script is not valid UTF-8");
                return -1;
            }
        }
    } else {
        None
    };
    match runtime::create_heap_snapshot(extra) {
        Ok(mut bytes) => {
            bytes.shrink_to_fit();
            let len = bytes.len();
            let ptr = bytes.as_mut_ptr();
            std::mem::forget(bytes);
            *out_buf = ptr;
            *out_len = len;
            0
        }
        Err(msg) => {
            write_c_err(err, err_cap, &msg);
            -1
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn hw_v8_free_snapshot_v1(buf: *mut u8, len: size_t) {
    if !buf.is_null() && len > 0 {
        drop(Vec::from_raw_parts(buf, len, len));
    }
}

#[no_mangle]
pub extern "C" fn hw_js_runtime_v1_entry() -> *const HwJsRuntimeV1 {
    &VTABLE as *const HwJsRuntimeV1
}

#[no_mangle]
pub extern "C" fn hw_ext_js_backend_v1() -> *const ext_bridge::HwExtJsBackend {
    ext_bridge::backend_vtable()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::abi::{
        c_buf_to_str, copy_str_to_buf, resp_add_header, resp_free, resp_init, resp_set_body,
        HwJsFetchReq, HwJsHdr, HW_JS_INLINE_BODY_CAP, HW_JS_MAX_HEADERS,
    };
    use std::ffi::CString;
    use std::mem::{size_of, MaybeUninit};

    unsafe extern "C" fn mock_http_fetch(
        _host_ctx: *mut c_void,
        req: *const HwJsFetchReq,
        resp_out: *mut HwJsResponse,
        _err: *mut c_char,
        _err_cap: size_t,
    ) -> c_int {
        let r = &*req;
        let method = cstr_to_str(r.method).unwrap_or("");
        let url = cstr_to_str(r.url).unwrap_or("");
        let body = if !r.body.is_null() && r.body_len > 0 {
            std::str::from_utf8(std::slice::from_raw_parts(r.body, r.body_len)).unwrap_or("")
        } else {
            ""
        };
        let resp = &mut *resp_out;
        resp.status = 201;
        copy_str_to_buf(&mut resp.content_type, "application/json");
        let _ = resp_add_header(resp, "X-Mock-Fetch", "yes");
        let payload = format!(
            r#"{{"method":"{}","url":"{}","echo":"{}"}}"#,
            method, url, body
        );
        let _ = resp_set_body(resp, payload.as_bytes());
        0
    }

    unsafe extern "C" fn mock_krunk_call(
        _host_ctx: *mut c_void,
        op: *const c_char,
        arg: *const u8,
        arg_len: size_t,
        out: *mut u8,
        out_cap: size_t,
        out_len: *mut size_t,
        _err: *mut c_char,
        _err_cap: size_t,
    ) -> c_int {
        let op_s = cstr_to_str(op).unwrap_or("");
        let arg_s = if !arg.is_null() && arg_len > 0 {
            std::str::from_utf8(std::slice::from_raw_parts(arg, arg_len)).unwrap_or("")
        } else {
            ""
        };
        let reply = format!(r#"{{"op":"{}","arg":{}}}"#, op_s, if arg_s.is_empty() { "null" } else { arg_s });
        let bytes = reply.as_bytes();
        let n = bytes.len().min(out_cap);
        ptr::copy_nonoverlapping(bytes.as_ptr(), out, n);
        *out_len = n;
        0
    }

    unsafe extern "C" fn mock_crypto_hmac_sha256(
        key: *const c_void,
        klen: size_t,
        msg: *const c_void,
        mlen: size_t,
        out32: *mut u8,
    ) {
        // Deterministic mock HMAC: xor key and msg lengths + first bytes into 32-byte digest.
        let k = std::slice::from_raw_parts(key as *const u8, klen);
        let m = std::slice::from_raw_parts(msg as *const u8, mlen);
        let mut digest = [0u8; 32];
        for i in 0..32 {
            let kb = if k.is_empty() { 0 } else { k[i % k.len()] };
            let mb = if m.is_empty() { 0 } else { m[i % m.len()] };
            digest[i] = kb ^ mb ^ (i as u8);
        }
        ptr::copy_nonoverlapping(digest.as_ptr(), out32, 32);
    }

    unsafe extern "C" fn mock_crypto_random(buf: *mut c_void, len: size_t) -> c_int {
        let slice = std::slice::from_raw_parts_mut(buf as *mut u8, len);
        for (i, b) in slice.iter_mut().enumerate() {
            *b = (0x40 + (i as u8)) as u8;
        }
        0
    }

    unsafe extern "C" fn mock_crypto_timing_safe_equal(
        a: *const c_void,
        b: *const c_void,
        len: size_t,
    ) -> c_int {
        let sa = std::slice::from_raw_parts(a as *const u8, len);
        let sb = std::slice::from_raw_parts(b as *const u8, len);
        if sa == sb { 1 } else { 0 }
    }

    fn empty_host() -> HwJsHostV1 {
        HwJsHostV1 {
            abi_version: HW_JS_RUNTIME_ABI_VERSION,
            host_ctx: ptr::null_mut(),
            http_fetch: Some(mock_http_fetch),
            redis_get: None,
            redis_set: None,
            redis_del: None,
            redis_publish: None,
            redis_subscribe: None,
            redis_unsubscribe: None,
            redis_cmd_json: None,
            redis_eval: None,
            redis_getdel: None,
            redis_set_nx: None,
            redis_mget: None,
            redis_scan: None,
            redis_incr: None,
            redis_expire: None,
            redis_ttl: None,
            pg_query_json: None,
            pg_query_role_json: None,
            pg_tx_begin: None,
            pg_tx_query_json: None,
            pg_tx_commit: None,
            pg_tx_rollback: None,
            crypto_random: Some(mock_crypto_random),
            crypto_sha256: None,
            crypto_hmac_sha256: Some(mock_crypto_hmac_sha256),
            crypto_hmac_sha1: None,
            crypto_sha512: None,
            crypto_hmac_sha512: None,
            crypto_aes_256_gcm_encrypt: None,
            crypto_aes_256_gcm_decrypt: None,
            crypto_timing_safe_equal: Some(mock_crypto_timing_safe_equal),
            crypto_argon2_hash: None,
            crypto_argon2_verify: None,
            ws_connect: None,
            ws_send: None,
            ws_close: None,
            krunk_call: Some(mock_krunk_call),
            env_get: None,
            ws_server_send: None,
            ws_server_close: None,
        }
    }

    #[test]
    fn test_abi_layout() {
        assert_eq!(HW_JS_RUNTIME_ABI_VERSION, 1);
        assert_eq!(HW_JS_MAX_HEADERS, 64);
        assert_eq!(HW_JS_INLINE_BODY_CAP, 512);
        assert_eq!(size_of::<HwJsHdr>(), 64 + 4096);
        let vt = unsafe { &*hw_js_runtime_v1_entry() };
        assert_eq!(vt.abi_version, 1);
        assert_eq!(unsafe { cstr_to_str(vt.name) }, Some("v8"));
    }

    #[test]
    fn test_v8_exec_with_mock_host() {
        let vt = unsafe { &*hw_js_runtime_v1_entry() };
        let script = r#"
            globalThis.__hw_handle = async function(req) {
                const krunkRes = JSON.parse(globalThis.__krunk.call("wallet.balance", JSON.stringify({ user: "u1" })));
                const mac = globalThis.crypto.hmacSha256("secret", "hello");
                const mac2 = globalThis.crypto.hmacSha256("secret", "hello");
                const equal = globalThis.crypto.timingSafeEqual(mac, mac2);
                const uuid = globalThis.crypto.randomUUID();
                const fetchResp = await fetch("https://example.test/ping", {
                    method: "POST",
                    headers: { "X-Test": "1" },
                    body: "ping-body"
                });
                const fetchJson = await fetchResp.json();
                const enc = new TextEncoder().encode("hi");
                const dec = new TextDecoder().decode(enc);
                const b64 = atob(btoa("holywisp"));
                const u = new URL("https://wisp.baby/api?foo=bar");
                return {
                    status: 200,
                    contentType: "application/json",
                    headers: { "X-V8-Plugin": "ok" },
                    body: JSON.stringify({
                        path: req.path,
                        krunk: krunkRes,
                        macLen: mac.length,
                        mac0: mac[0],
                        equal,
                        uuidLen: uuid.length,
                        fetchStatus: fetchResp.status,
                        fetchHeader: fetchResp.headers.get("x-mock-fetch"),
                        fetchJson,
                        dec,
                        b64,
                        foo: u.searchParams.get("foo")
                    })
                };
            };
        "#;
        let cfg = serde_json::json!({ "script": script }).to_string();
        let c_root = CString::new("/tmp").unwrap();
        let c_cfg = CString::new(cfg).unwrap();
        let mut err_buf = [0 as c_char; 512];

        let ctx = unsafe {
            (vt.create.unwrap())(
                c_root.as_ptr(),
                c_cfg.as_ptr(),
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        assert!(!ctx.is_null(), "create failed: {}", unsafe { c_buf_to_str(&err_buf) });

        let host = empty_host();
        unsafe { (vt.set_host.unwrap())(ctx, &host as *const HwJsHostV1) };

        let c_method = CString::new("GET").unwrap();
        let c_path = CString::new("/api/test").unwrap();
        let req = HwJsRequest {
            method: c_method.as_ptr(),
            path: c_path.as_ptr(),
            query: ptr::null(),
            route_pattern: ptr::null(),
            module_path: ptr::null(),
            build_id: ptr::null(),
            host: ptr::null(),
            client_ip: ptr::null(),
            headers: ptr::null(),
            header_count: 0,
            params: ptr::null(),
            param_count: 0,
            body: ptr::null(),
            body_len: 0,
            is_rsc: 0,
            timeout_ms: 0,
            stream_head: None,
            stream_write: None,
            stream_end: None,
            stream_ud: ptr::null_mut(),
        };

        let mut resp_uninit = MaybeUninit::<HwJsResponse>::uninit();
        let resp = unsafe {
            let r = &mut *resp_uninit.as_mut_ptr();
            resp_init(r);
            r
        };

        let rc = unsafe {
            (vt.exec_api.unwrap())(ctx, &req, resp, err_buf.as_mut_ptr(), err_buf.len())
        };
        assert_eq!(rc, 1, "exec_api failed: {}", unsafe { c_buf_to_str(&err_buf) });
        assert_eq!(resp.status, 200);
        assert_eq!(unsafe { c_buf_to_str(&resp.content_type) }, "application/json");
        assert_eq!(resp.extra_header_count, 1);
        assert_eq!(unsafe { c_buf_to_str(&resp.extra_headers[0].name) }, "X-V8-Plugin");
        assert_eq!(unsafe { c_buf_to_str(&resp.extra_headers[0].value) }, "ok");

        let body_bytes = unsafe { std::slice::from_raw_parts(resp.body, resp.body_len) };
        let body_val: serde_json::Value = serde_json::from_slice(body_bytes).unwrap();
        assert_eq!(body_val["path"], "/api/test");
        assert_eq!(body_val["krunk"]["op"], "wallet.balance");
        assert_eq!(body_val["krunk"]["arg"]["user"], "u1");
        assert_eq!(body_val["macLen"], 32);
        assert_eq!(body_val["mac0"], (b's' ^ b'h') as u64);
        assert_eq!(body_val["equal"], true);
        assert_eq!(body_val["uuidLen"], 36);
        assert_eq!(body_val["fetchStatus"], 201);
        assert_eq!(body_val["fetchHeader"], "yes");
        assert_eq!(body_val["fetchJson"]["method"], "POST");
        assert_eq!(body_val["fetchJson"]["echo"], "ping-body");
        assert_eq!(body_val["dec"], "hi");
        assert_eq!(body_val["b64"], "holywisp");
        assert_eq!(body_val["foo"], "bar");

        unsafe {
            resp_free(resp);
            assert_eq!((vt.invalidate_module.unwrap())(ctx, ptr::null(), 1), 0);
            (vt.destroy.unwrap())(ctx);
        }
    }

    #[test]
    fn test_v8_custom_heap_snapshot() {
        let snap_script = r#"
            globalThis.__SNAP_MAGIC = 42;
            globalThis.__hw_handle = (req) => ({
                status: 200,
                contentType: "application/json",
                body: JSON.stringify({ snap: globalThis.__SNAP_MAGIC, path: req.path })
            });
        "#;
        let mut out_ptr: *mut u8 = ptr::null_mut();
        let mut out_len: size_t = 0;
        let mut err_buf = [0 as c_char; 512];
        let rc = unsafe {
            hw_v8_create_snapshot_v1(
                snap_script.as_ptr() as *const c_char,
                snap_script.len(),
                &mut out_ptr,
                &mut out_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        assert_eq!(rc, 0, "snapshot failed: {}", unsafe { c_buf_to_str(&err_buf) });
        assert!(!out_ptr.is_null() && out_len > 1024);

        let snap_path = format!("/tmp/hw_v8_test_snap_{}.bin", std::process::id());
        let bytes = unsafe { std::slice::from_raw_parts(out_ptr, out_len) };
        std::fs::write(&snap_path, bytes).unwrap();
        unsafe { hw_v8_free_snapshot_v1(out_ptr, out_len) };

        let vt = unsafe { &*hw_js_runtime_v1_entry() };
        let cfg = serde_json::json!({ "snapshot_path": snap_path }).to_string();
        let c_root = CString::new("/tmp").unwrap();
        let c_cfg = CString::new(cfg).unwrap();
        let ctx = unsafe {
            (vt.create.unwrap())(
                c_root.as_ptr(),
                c_cfg.as_ptr(),
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        assert!(!ctx.is_null(), "create from snapshot failed: {}", unsafe {
            c_buf_to_str(&err_buf)
        });
        let host = empty_host();
        unsafe { (vt.set_host.unwrap())(ctx, &host as *const HwJsHostV1) };

        let c_method = CString::new("GET").unwrap();
        let c_path = CString::new("/snap-test").unwrap();
        let req = HwJsRequest {
            method: c_method.as_ptr(),
            path: c_path.as_ptr(),
            query: ptr::null(),
            route_pattern: ptr::null(),
            module_path: ptr::null(),
            build_id: ptr::null(),
            host: ptr::null(),
            client_ip: ptr::null(),
            headers: ptr::null(),
            header_count: 0,
            params: ptr::null(),
            param_count: 0,
            body: ptr::null(),
            body_len: 0,
            is_rsc: 0,
            timeout_ms: 0,
            stream_head: None,
            stream_write: None,
            stream_end: None,
            stream_ud: ptr::null_mut(),
        };
        let mut resp_uninit = MaybeUninit::<HwJsResponse>::uninit();
        let resp = unsafe {
            let r = &mut *resp_uninit.as_mut_ptr();
            resp_init(r);
            r
        };
        let erc = unsafe {
            (vt.exec_api.unwrap())(ctx, &req, resp, err_buf.as_mut_ptr(), err_buf.len())
        };
        assert_eq!(erc, 1, "exec_api from snapshot failed: {}", unsafe {
            c_buf_to_str(&err_buf)
        });
        let body_bytes = unsafe { std::slice::from_raw_parts(resp.body, resp.body_len) };
        let val: serde_json::Value = serde_json::from_slice(body_bytes).unwrap();
        assert_eq!(val["snap"], 42);
        assert_eq!(val["path"], "/snap-test");

        unsafe {
            resp_free(resp);
            (vt.destroy.unwrap())(ctx);
        }
        let _ = std::fs::remove_file(&snap_path);
    }
}
