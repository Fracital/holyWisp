//! Exact C ABI v1 bindings matching `include/holywisp/js_runtime.h`.

use libc::{c_char, c_int, c_void, size_t};
use std::ffi::CStr;
use std::ptr;

pub const HW_JS_RUNTIME_ABI_VERSION: u32 = 1;
pub const HW_JS_MAX_HEADERS: usize = 64;
pub const HW_JS_MAX_PARAMS: usize = 16;
pub const HW_JS_INLINE_BODY_CAP: usize = 512;

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct HwJsKv {
    pub key: *const c_char,
    pub value: *const c_char,
}

#[repr(C)]
#[derive(Copy, Clone)]
pub struct HwJsHdr {
    pub name: [c_char; 64],
    pub value: [c_char; 4096],
}

pub type HwStreamHeadFn = unsafe extern "C" fn(
    stream_ud: *mut c_void,
    status: c_int,
    content_type: *const c_char,
    headers: *const HwJsHdr,
    header_count: size_t,
) -> c_int;

pub type HwStreamWriteFn =
    unsafe extern "C" fn(stream_ud: *mut c_void, chunk: *const u8, len: size_t) -> c_int;

pub type HwStreamEndFn = unsafe extern "C" fn(stream_ud: *mut c_void, ok: c_int);

#[repr(C)]
#[derive(Copy, Clone)]
pub struct HwJsRequest {
    pub method: *const c_char,
    pub path: *const c_char,
    pub query: *const c_char,
    pub route_pattern: *const c_char,
    pub module_path: *const c_char,
    pub build_id: *const c_char,
    pub host: *const c_char,
    pub client_ip: *const c_char,
    pub headers: *const HwJsKv,
    pub header_count: size_t,
    pub params: *const HwJsKv,
    pub param_count: size_t,
    pub body: *const u8,
    pub body_len: size_t,
    pub is_rsc: c_int,
    pub timeout_ms: u32,
    pub stream_head: Option<HwStreamHeadFn>,
    pub stream_write: Option<HwStreamWriteFn>,
    pub stream_end: Option<HwStreamEndFn>,
    pub stream_ud: *mut c_void,
}

#[repr(C)]
pub struct HwJsResponse {
    pub status: c_int,
    pub content_type: [c_char; 128],
    pub cache_control: [c_char; 128],
    pub extra_headers: [HwJsHdr; HW_JS_MAX_HEADERS],
    pub extra_header_count: size_t,
    pub body: *mut u8,
    pub body_len: size_t,
    pub body_cap: size_t,
    pub inline_body: [u8; HW_JS_INLINE_BODY_CAP],
}

#[repr(C)]
#[derive(Copy, Clone)]
pub struct HwJsFetchReq {
    pub method: *const c_char,
    pub url: *const c_char,
    pub headers: *const HwJsKv,
    pub header_count: size_t,
    pub body: *const u8,
    pub body_len: size_t,
    pub timeout_ms: u32,
}

pub type HwKrunkHostFn = unsafe extern "C" fn(
    op: *const c_char,
    arg: *const u8,
    arg_len: size_t,
    out: *mut u8,
    out_cap: size_t,
    out_len: *mut size_t,
    err: *mut c_char,
    err_cap: size_t,
    ud: *mut c_void,
) -> c_int;

pub type HwRedisSubCb = unsafe extern "C" fn(
    channel: *const c_char,
    msg: *const c_char,
    msg_len: size_t,
    ud: *mut c_void,
);

pub type HwWsOnMsgCb = unsafe extern "C" fn(
    ws_id: u64,
    is_binary: c_int,
    data: *const u8,
    len: size_t,
    ud: *mut c_void,
);

#[repr(C)]
pub struct HwJsHostV1 {
    pub abi_version: u32,
    pub host_ctx: *mut c_void,

    pub http_fetch: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            req: *const HwJsFetchReq,
            resp_out: *mut HwJsResponse,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,

    pub redis_get: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            val_out: *mut *mut c_char,
            len_out: *mut size_t,
        ) -> c_int,
    >,
    pub redis_set: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            val: *const c_void,
            len: size_t,
            ttl_ms: u64,
        ) -> c_int,
    >,
    pub redis_del: Option<
        unsafe extern "C" fn(host_ctx: *mut c_void, key: *const c_char) -> c_int,
    >,
    pub redis_publish: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            channel: *const c_char,
            msg: *const c_void,
            len: size_t,
        ) -> c_int,
    >,
    pub redis_subscribe: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            channel: *const c_char,
            cb: Option<HwRedisSubCb>,
            ud: *mut c_void,
            sub_out: *mut *mut c_void,
        ) -> c_int,
    >,
    pub redis_unsubscribe:
        Option<unsafe extern "C" fn(host_ctx: *mut c_void, sub: *mut c_void)>,
    pub redis_cmd_json: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            argc: c_int,
            argv: *const *const c_char,
            lens: *const size_t,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
        ) -> c_int,
    >,
    pub redis_eval: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            script: *const c_char,
            nkeys: c_int,
            keys: *const *const c_char,
            nargs: c_int,
            args: *const *const c_char,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
        ) -> c_int,
    >,
    pub redis_getdel: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
        ) -> c_int,
    >,
    pub redis_set_nx: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            val: *const c_void,
            len: size_t,
            ttl_ms: u64,
        ) -> c_int,
    >,
    pub redis_mget: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            nkeys: c_int,
            keys: *const *const c_char,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
        ) -> c_int,
    >,
    pub redis_scan: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            cursor: *const c_char,
            pattern: *const c_char,
            count: c_int,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
        ) -> c_int,
    >,
    pub redis_incr: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            val_out: *mut i64,
        ) -> c_int,
    >,
    pub redis_expire: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            ttl_s: u64,
        ) -> c_int,
    >,
    pub redis_ttl: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            ttl_out: *mut i64,
        ) -> c_int,
    >,

    pub pg_query_json: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            sql: *const c_char,
            nparams: c_int,
            params: *const *const c_char,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub pg_query_role_json: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            role: *const c_char,
            sql: *const c_char,
            nparams: c_int,
            params: *const *const c_char,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub pg_tx_begin: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            role: *const c_char,
            isolation_level: *const c_char,
            tx_id_out: *mut u64,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub pg_tx_query_json: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            tx_id: u64,
            sql: *const c_char,
            nparams: c_int,
            params: *const *const c_char,
            out_json: *mut c_char,
            out_cap: size_t,
            out_len: *mut size_t,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub pg_tx_commit: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            tx_id: u64,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub pg_tx_rollback: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            tx_id: u64,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,

    pub crypto_random:
        Option<unsafe extern "C" fn(buf: *mut c_void, len: size_t) -> c_int>,
    pub crypto_sha256: Option<
        unsafe extern "C" fn(input: *const c_void, len: size_t, out32: *mut u8),
    >,
    pub crypto_hmac_sha256: Option<
        unsafe extern "C" fn(
            key: *const c_void,
            klen: size_t,
            msg: *const c_void,
            mlen: size_t,
            out32: *mut u8,
        ),
    >,
    pub crypto_hmac_sha1: Option<
        unsafe extern "C" fn(
            key: *const c_void,
            klen: size_t,
            msg: *const c_void,
            mlen: size_t,
            out20: *mut u8,
        ),
    >,
    pub crypto_sha512: Option<
        unsafe extern "C" fn(
            input: *const c_void,
            len: size_t,
            out64: *mut u8,
        ) -> c_int,
    >,
    pub crypto_hmac_sha512: Option<
        unsafe extern "C" fn(
            key: *const c_void,
            klen: size_t,
            msg: *const c_void,
            mlen: size_t,
            out64: *mut u8,
        ) -> c_int,
    >,
    pub crypto_aes_256_gcm_encrypt: Option<
        unsafe extern "C" fn(
            key32: *const u8,
            iv12: *const u8,
            aad: *const u8,
            aad_len: size_t,
            pt: *const u8,
            pt_len: size_t,
            ct_out: *mut u8,
            tag16_out: *mut u8,
        ) -> c_int,
    >,
    pub crypto_aes_256_gcm_decrypt: Option<
        unsafe extern "C" fn(
            key32: *const u8,
            iv12: *const u8,
            aad: *const u8,
            aad_len: size_t,
            ct: *const u8,
            ct_len: size_t,
            tag16: *const u8,
            pt_out: *mut u8,
        ) -> c_int,
    >,
    pub crypto_timing_safe_equal: Option<
        unsafe extern "C" fn(a: *const c_void, b: *const c_void, len: size_t) -> c_int,
    >,
    pub crypto_argon2_hash: Option<
        unsafe extern "C" fn(
            password: *const c_char,
            pw_len: size_t,
            t_cost: u32,
            m_cost_kib: u32,
            parallelism: u32,
            encoded_out: *mut c_char,
            encoded_cap: size_t,
        ) -> c_int,
    >,
    pub crypto_argon2_verify: Option<
        unsafe extern "C" fn(
            encoded: *const c_char,
            password: *const c_char,
            pw_len: size_t,
        ) -> c_int,
    >,

    pub ws_connect: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            url: *const c_char,
            headers: *const HwJsKv,
            header_count: size_t,
            on_msg: Option<HwWsOnMsgCb>,
            ud: *mut c_void,
            ws_id_out: *mut u64,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub ws_send: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            ws_id: u64,
            is_binary: c_int,
            data: *const u8,
            len: size_t,
        ) -> c_int,
    >,
    pub ws_close: Option<
        unsafe extern "C" fn(host_ctx: *mut c_void, ws_id: u64, code: u16),
    >,

    pub krunk_call: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            op: *const c_char,
            arg: *const u8,
            arg_len: size_t,
            out: *mut u8,
            out_cap: size_t,
            out_len: *mut size_t,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,

    pub env_get: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            key: *const c_char,
            val_out: *mut c_char,
            val_cap: size_t,
        ) -> c_int,
    >,

    pub ws_server_send: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            conn_id: u64,
            is_binary: c_int,
            data: *const u8,
            len: size_t,
        ) -> c_int,
    >,
    pub ws_server_close: Option<
        unsafe extern "C" fn(
            host_ctx: *mut c_void,
            conn_id: u64,
            code: u16,
            reason: *const c_char,
        ),
    >,
}

#[repr(C)]
pub struct HwJsRuntimeV1 {
    pub abi_version: u32,
    pub name: *const c_char,

    pub create: Option<
        unsafe extern "C" fn(
            site_root: *const c_char,
            config_json: *const c_char,
            err: *mut c_char,
            err_cap: size_t,
        ) -> *mut c_void,
    >,
    pub destroy: Option<unsafe extern "C" fn(ctx: *mut c_void)>,

    pub render_ssr: Option<
        unsafe extern "C" fn(
            ctx: *mut c_void,
            req: *const HwJsRequest,
            resp: *mut HwJsResponse,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub exec_api: Option<
        unsafe extern "C" fn(
            ctx: *mut c_void,
            req: *const HwJsRequest,
            resp: *mut HwJsResponse,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,

    pub invalidate_module: Option<
        unsafe extern "C" fn(
            ctx: *mut c_void,
            module_path: *const c_char,
            generation: u64,
        ) -> c_int,
    >,

    pub set_host:
        Option<unsafe extern "C" fn(ctx: *mut c_void, host: *const HwJsHostV1)>,

    pub on_ws_open: Option<
        unsafe extern "C" fn(
            ctx: *mut c_void,
            conn_id: u64,
            path: *const c_char,
            query: *const c_char,
            client_ip: *const c_char,
            headers: *const HwJsKv,
            header_count: size_t,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub on_ws_message: Option<
        unsafe extern "C" fn(
            ctx: *mut c_void,
            conn_id: u64,
            is_binary: c_int,
            data: *const u8,
            len: size_t,
            err: *mut c_char,
            err_cap: size_t,
        ) -> c_int,
    >,
    pub on_ws_close: Option<
        unsafe extern "C" fn(
            ctx: *mut c_void,
            conn_id: u64,
            code: u16,
            reason: *const c_char,
        ),
    >,
}

// HwJsRuntimeV1 only holds static function pointers and a static C string.
unsafe impl Sync for HwJsRuntimeV1 {}

pub unsafe fn cstr_to_str<'a>(p: *const c_char) -> Option<&'a str> {
    if p.is_null() {
        return None;
    }
    CStr::from_ptr(p).to_str().ok()
}

pub unsafe fn write_c_err(err: *mut c_char, err_cap: usize, msg: &str) {
    if err.is_null() || err_cap == 0 {
        return;
    }
    let bytes = msg.as_bytes();
    let n = bytes.len().min(err_cap - 1);
    ptr::copy_nonoverlapping(bytes.as_ptr(), err as *mut u8, n);
    *err.add(n) = 0;
}

pub fn copy_str_to_buf(buf: &mut [c_char], s: &str) {
    if buf.is_empty() {
        return;
    }
    let bytes = s.as_bytes();
    let n = bytes.len().min(buf.len() - 1);
    unsafe {
        ptr::copy_nonoverlapping(bytes.as_ptr(), buf.as_mut_ptr() as *mut u8, n);
    }
    buf[n] = 0;
}

pub unsafe fn resp_init(resp: &mut HwJsResponse) {
    resp.status = 200;
    resp.content_type[0] = 0;
    resp.cache_control[0] = 0;
    resp.extra_header_count = 0;
    resp.body = resp.inline_body.as_mut_ptr();
    resp.body_len = 0;
    resp.body_cap = HW_JS_INLINE_BODY_CAP;
}

pub unsafe fn resp_free(resp: &mut HwJsResponse) {
    let inline_ptr = resp.inline_body.as_mut_ptr();
    if !resp.body.is_null() && resp.body != inline_ptr {
        libc::free(resp.body as *mut c_void);
    }
    resp.body = ptr::null_mut();
    resp.body_len = 0;
    resp.body_cap = 0;
}

pub unsafe fn resp_set_body(resp: &mut HwJsResponse, data: &[u8]) -> Result<(), ()> {
    let len = data.len();
    let inline_ptr = resp.inline_body.as_mut_ptr();
    if len <= HW_JS_INLINE_BODY_CAP && (resp.body == inline_ptr || resp.body.is_null()) {
        resp.body = inline_ptr;
        resp.body_cap = HW_JS_INLINE_BODY_CAP;
        if len > 0 {
            ptr::copy_nonoverlapping(data.as_ptr(), inline_ptr, len);
        }
        resp.body_len = len;
        return Ok(());
    }
    if len <= resp.body_cap && !resp.body.is_null() {
        if len > 0 {
            ptr::copy_nonoverlapping(data.as_ptr(), resp.body, len);
        }
        resp.body_len = len;
        return Ok(());
    }
    let alloc_len = len.max(1);
    let buf = libc::malloc(alloc_len) as *mut u8;
    if buf.is_null() {
        return Err(());
    }
    if len > 0 {
        ptr::copy_nonoverlapping(data.as_ptr(), buf, len);
    }
    if !resp.body.is_null() && resp.body != inline_ptr {
        libc::free(resp.body as *mut c_void);
    }
    resp.body = buf;
    resp.body_len = len;
    resp.body_cap = alloc_len;
    Ok(())
}

pub fn resp_add_header(resp: &mut HwJsResponse, name: &str, value: &str) -> Result<(), ()> {
    if name.is_empty() || resp.extra_header_count >= HW_JS_MAX_HEADERS {
        return Err(());
    }
    for &b in name.as_bytes() {
        if b <= b' ' || b >= 0x7f || b == b':' || b == b'\r' || b == b'\n' {
            return Err(());
        }
    }
    for &b in value.as_bytes() {
        if b == b'\r' || b == b'\n' || b < 0x20 || b == 0x7f {
            return Err(());
        }
    }
    let idx = resp.extra_header_count;
    resp.extra_header_count += 1;
    let h = &mut resp.extra_headers[idx];
    copy_str_to_buf(&mut h.name, name);
    copy_str_to_buf(&mut h.value, value);
    Ok(())
}

pub unsafe fn c_buf_to_str(buf: &[c_char]) -> &str {
    let end = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
    let bytes = std::slice::from_raw_parts(buf.as_ptr() as *const u8, end);
    std::str::from_utf8(bytes).unwrap_or("")
}
