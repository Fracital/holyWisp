//! Native V8 host bindings backed by `hw_js_host_v1`.

use crate::abi::{
    c_buf_to_str, resp_free, resp_init, HwJsFetchReq, HwJsHostV1, HwJsKv, HwJsResponse,
};
use libc::{c_char, c_int, c_void, size_t};
use std::ffi::CString;
use std::mem::MaybeUninit;
use std::ptr;
use std::sync::atomic::{AtomicPtr, Ordering};
use std::sync::Arc;

#[derive(Clone)]
pub struct HostSlot {
    ptr: Arc<AtomicPtr<HwJsHostV1>>,
}

impl HostSlot {
    pub fn new() -> Self {
        Self {
            ptr: Arc::new(AtomicPtr::new(ptr::null_mut())),
        }
    }

    pub fn set(&self, host: *const HwJsHostV1) {
        self.ptr.store(host as *mut HwJsHostV1, Ordering::Release);
    }

    pub fn get(&self) -> *const HwJsHostV1 {
        self.ptr.load(Ordering::Acquire) as *const HwJsHostV1
    }
}

fn throw_err<'s, 'i>(scope: &mut v8::PinScope<'s, 'i>, msg: &str) {
    let s = v8::String::new(scope, msg).unwrap();
    let e = v8::Exception::error(scope, s);
    scope.throw_exception(e);
}

fn get_host<'s, 'i>(scope: &mut v8::PinScope<'s, 'i>) -> Option<&'static HwJsHostV1> {
    let ptr = scope.get_slot::<HostSlot>()?.get();
    if ptr.is_null() {
        None
    } else {
        Some(unsafe { &*ptr })
    }
}

fn value_to_bytes<'s, 'i>(scope: &mut v8::PinScope<'s, 'i>, val: v8::Local<'s, v8::Value>) -> Vec<u8> {
    if val.is_null_or_undefined() {
        return Vec::new();
    }
    if let Ok(view) = v8::Local::<v8::ArrayBufferView>::try_from(val) {
        let len = view.byte_length();
        let mut buf = vec![0u8; len];
        if len > 0 {
            view.copy_contents(&mut buf);
        }
        return buf;
    }
    if let Ok(ab) = v8::Local::<v8::ArrayBuffer>::try_from(val) {
        let len = ab.byte_length();
        if len == 0 {
            return Vec::new();
        }
        let store = ab.get_backing_store();
        let mut buf = vec![0u8; len];
        for i in 0..len {
            buf[i] = store[i].get();
        }
        return buf;
    }
    val.to_rust_string_lossy(scope).into_bytes()
}

fn bytes_to_uint8array<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    data: &[u8],
) -> v8::Local<'s, v8::Uint8Array> {
    let len = data.len();
    let backing = v8::ArrayBuffer::new_backing_store_from_boxed_slice(data.to_vec().into_boxed_slice())
        .make_shared();
    let ab = v8::ArrayBuffer::with_backing_store(scope, &backing);
    v8::Uint8Array::new(scope, ab, 0, len).unwrap()
}

fn parse_json_or_string<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    raw: &str,
) -> v8::Local<'s, v8::Value> {
    let s = v8::String::new(scope, raw).unwrap();
    if let Some(parsed) = v8::json::parse(scope, s) {
        parsed
    } else {
        s.into()
    }
}

fn extract_string_array<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    val: v8::Local<'s, v8::Value>,
) -> Vec<CString> {
    let mut out = Vec::new();
    if let Ok(arr) = v8::Local::<v8::Array>::try_from(val) {
        let len = arr.length();
        for i in 0..len {
            if let Some(item) = arr.get_index(scope, i) {
                let s = if item.is_null_or_undefined() {
                    String::new()
                } else {
                    item.to_rust_string_lossy(scope)
                };
                if let Ok(cs) = CString::new(s) {
                    out.push(cs);
                }
            }
        }
    }
    out
}

fn extract_nullable_string_array<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    val: v8::Local<'s, v8::Value>,
) -> Vec<Option<CString>> {
    let mut out = Vec::new();
    if let Ok(arr) = v8::Local::<v8::Array>::try_from(val) {
        let len = arr.length();
        for i in 0..len {
            if let Some(item) = arr.get_index(scope, i) {
                if item.is_null_or_undefined() {
                    out.push(None);
                } else {
                    out.push(CString::new(item.to_rust_string_lossy(scope)).ok());
                }
            } else {
                out.push(None);
            }
        }
    }
    out
}

fn set_fn<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    obj: v8::Local<'s, v8::Object>,
    name: &str,
    cb: impl v8::MapFnTo<v8::FunctionCallback>,
) {
    let k = v8::String::new(scope, name).unwrap();
    let f = v8::Function::new(scope, cb).unwrap();
    obj.set(scope, k.into(), f.into());
}

// ---- Logging ----------------------------------------------------------------

fn cb_hw_log<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    _rv: v8::ReturnValue,
) {
    let level = args.get(0).to_rust_string_lossy(scope);
    let msg = args.get(1).to_rust_string_lossy(scope);
    eprintln!("[hw-v8:{}] {}", level, msg);
}

// ---- __hw_fetch -------------------------------------------------------------

fn cb_hw_fetch<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => {
            throw_err(scope, "hw_js_host_v1 not attached");
            return;
        }
    };
    let fetch_fn = match host.http_fetch {
        Some(f) => f,
        None => {
            throw_err(scope, "host.http_fetch not available");
            return;
        }
    };

    let method = args.get(0).to_rust_string_lossy(scope);
    let url = args.get(1).to_rust_string_lossy(scope);
    let headers_json = if args.length() >= 3 && !args.get(2).is_null_or_undefined() {
        args.get(2).to_rust_string_lossy(scope)
    } else {
        "{}".to_string()
    };
    let body_bytes = if args.length() >= 4 {
        value_to_bytes(scope, args.get(3))
    } else {
        Vec::new()
    };
    let timeout_ms = if args.length() >= 5 && args.get(4).is_number() {
        args.get(4).uint32_value(scope).unwrap_or(0)
    } else {
        0
    };

    let c_method = match CString::new(method) {
        Ok(c) => c,
        Err(_) => {
            throw_err(scope, "invalid method string");
            return;
        }
    };
    let c_url = match CString::new(url) {
        Ok(c) => c,
        Err(_) => {
            throw_err(scope, "invalid url string");
            return;
        }
    };

    let mut hdr_storage: Vec<(CString, CString)> = Vec::new();
    if let Ok(serde_json::Value::Object(map)) = serde_json::from_str::<serde_json::Value>(&headers_json) {
        for (k, v) in map {
            let vs = match v {
                serde_json::Value::String(s) => s,
                other => other.to_string(),
            };
            if let (Ok(ck), Ok(cv)) = (CString::new(k), CString::new(vs)) {
                hdr_storage.push((ck, cv));
            }
        }
    }
    let kvs: Vec<HwJsKv> = hdr_storage
        .iter()
        .map(|(k, v)| HwJsKv {
            key: k.as_ptr(),
            value: v.as_ptr(),
        })
        .collect();

    let req = HwJsFetchReq {
        method: c_method.as_ptr(),
        url: c_url.as_ptr(),
        headers: if kvs.is_empty() { ptr::null() } else { kvs.as_ptr() },
        header_count: kvs.len(),
        body: if body_bytes.is_empty() {
            ptr::null()
        } else {
            body_bytes.as_ptr()
        },
        body_len: body_bytes.len(),
        timeout_ms,
    };

    let mut resp_uninit = MaybeUninit::<HwJsResponse>::uninit();
    let resp = unsafe {
        let r = &mut *resp_uninit.as_mut_ptr();
        resp_init(r);
        r
    };
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        fetch_fn(
            host.host_ctx,
            &req as *const HwJsFetchReq,
            resp as *mut HwJsResponse,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        unsafe { resp_free(resp) };
        throw_err(
            scope,
            if emsg.is_empty() {
                "http_fetch failed"
            } else {
                emsg
            },
        );
        return;
    }

    let out = v8::Object::new(scope);
    let k_status = v8::String::new(scope, "status").unwrap();
    let v_status = v8::Integer::new(scope, resp.status);
    out.set(scope, k_status.into(), v_status.into());

    let ct = unsafe { c_buf_to_str(&resp.content_type) };
    let k_ct = v8::String::new(scope, "contentType").unwrap();
    let v_ct = v8::String::new(scope, ct).unwrap();
    out.set(scope, k_ct.into(), v_ct.into());

    let hdrs_obj = v8::Object::new(scope);
    let hcount = resp.extra_header_count.min(resp.extra_headers.len());
    for i in 0..hcount {
        let hname = unsafe { c_buf_to_str(&resp.extra_headers[i].name) };
        let hval = unsafe { c_buf_to_str(&resp.extra_headers[i].value) };
        let hk = v8::String::new(scope, hname).unwrap();
        let hv = v8::String::new(scope, hval).unwrap();
        hdrs_obj.set(scope, hk.into(), hv.into());
    }
    let k_hdrs = v8::String::new(scope, "headers").unwrap();
    out.set(scope, k_hdrs.into(), hdrs_obj.into());

    let body_slice = if !resp.body.is_null() && resp.body_len > 0 {
        unsafe { std::slice::from_raw_parts(resp.body, resp.body_len) }
    } else {
        &[]
    };
    let body_u8 = bytes_to_uint8array(scope, body_slice);
    let k_body = v8::String::new(scope, "body").unwrap();
    out.set(scope, k_body.into(), body_u8.into());

    unsafe { resp_free(resp) };
    rv.set(out.into());
}

// ---- __krunk.call -----------------------------------------------------------

fn cb_krunk_call<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => {
            throw_err(scope, "hw_js_host_v1 not attached");
            return;
        }
    };
    let krunk_fn = match host.krunk_call {
        Some(f) => f,
        None => {
            throw_err(scope, "host.krunk_call not available");
            return;
        }
    };

    let op = args.get(0).to_rust_string_lossy(scope);
    let arg_bytes = if args.length() >= 2 {
        value_to_bytes(scope, args.get(1))
    } else {
        Vec::new()
    };
    let c_op = match CString::new(op) {
        Ok(c) => c,
        Err(_) => {
            throw_err(scope, "invalid krunk op");
            return;
        }
    };

    let mut out_buf = vec![0u8; 256 * 1024];
    let mut out_len: size_t = 0;
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        krunk_fn(
            host.host_ctx,
            c_op.as_ptr(),
            if arg_bytes.is_empty() {
                ptr::null()
            } else {
                arg_bytes.as_ptr()
            },
            arg_bytes.len(),
            out_buf.as_mut_ptr(),
            out_buf.len(),
            &mut out_len as *mut size_t,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        throw_err(
            scope,
            if emsg.is_empty() {
                "krunk_call failed"
            } else {
                emsg
            },
        );
        return;
    }

    let n = out_len.min(out_buf.len());
    let s = String::from_utf8_lossy(&out_buf[..n]);
    let v = v8::String::new(scope, &s).unwrap();
    rv.set(v.into());
}

// ---- __hw_redis -------------------------------------------------------------

fn cb_redis_get<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_get {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_get not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let mut val_out: *mut c_char = ptr::null_mut();
    let mut len_out: size_t = 0;
    let rc = unsafe { f(host.host_ctx, key.as_ptr(), &mut val_out, &mut len_out) };
    if rc != 0 || val_out.is_null() {
        rv.set_null();
        return;
    }
    let slice = unsafe { std::slice::from_raw_parts(val_out as *const u8, len_out) };
    let s = String::from_utf8_lossy(slice);
    let v = v8::String::new(scope, &s).unwrap();
    unsafe { libc::free(val_out as *mut c_void) };
    rv.set(v.into());
}

fn cb_redis_set<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_set {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_set not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let val = value_to_bytes(scope, args.get(1));
    let ttl_ms = if args.length() >= 3 && args.get(2).is_number() {
        args.get(2).number_value(scope).unwrap_or(0.0).max(0.0) as u64
    } else {
        0
    };
    let rc = unsafe {
        f(
            host.host_ctx,
            key.as_ptr(),
            val.as_ptr() as *const c_void,
            val.len(),
            ttl_ms,
        )
    };
    rv.set_bool(rc == 0);
}

fn cb_redis_del<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_del {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_del not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let rc = unsafe { f(host.host_ctx, key.as_ptr()) };
    rv.set_bool(rc == 0);
}

fn cb_redis_publish<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_publish {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_publish not available"),
    };
    let chan = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis channel"),
    };
    let msg = value_to_bytes(scope, args.get(1));
    let rc = unsafe {
        f(
            host.host_ctx,
            chan.as_ptr(),
            msg.as_ptr() as *const c_void,
            msg.len(),
        )
    };
    rv.set_bool(rc == 0);
}

fn cb_redis_eval<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_eval {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_eval not available"),
    };
    let script = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis script"),
    };
    let keys_cs = extract_string_array(scope, args.get(1));
    let args_cs = extract_string_array(scope, args.get(2));
    let key_ptrs: Vec<*const c_char> = keys_cs.iter().map(|c| c.as_ptr()).collect();
    let arg_ptrs: Vec<*const c_char> = args_cs.iter().map(|c| c.as_ptr()).collect();

    let mut out = vec![0 as c_char; 256 * 1024];
    let mut out_len: size_t = 0;
    let rc = unsafe {
        f(
            host.host_ctx,
            script.as_ptr(),
            key_ptrs.len() as c_int,
            if key_ptrs.is_empty() { ptr::null() } else { key_ptrs.as_ptr() },
            arg_ptrs.len() as c_int,
            if arg_ptrs.is_empty() { ptr::null() } else { arg_ptrs.as_ptr() },
            out.as_mut_ptr(),
            out.len(),
            &mut out_len,
        )
    };
    if rc != 0 {
        return throw_err(scope, "redis_eval failed");
    }
    let n = out_len.min(out.len());
    let raw = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out.as_ptr() as *const u8, n)).unwrap_or("null")
    };
    let v = parse_json_or_string(scope, raw);
    rv.set(v);
}

fn cb_redis_getdel<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_getdel {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_getdel not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let mut out = vec![0 as c_char; 64 * 1024];
    let mut out_len: size_t = 0;
    let rc = unsafe { f(host.host_ctx, key.as_ptr(), out.as_mut_ptr(), out.len(), &mut out_len) };
    if rc != 0 {
        rv.set_null();
        return;
    }
    let n = out_len.min(out.len());
    let raw = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out.as_ptr() as *const u8, n)).unwrap_or("null")
    };
    let v = parse_json_or_string(scope, raw);
    rv.set(v);
}

fn cb_redis_set_nx<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_set_nx {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_set_nx not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let val = value_to_bytes(scope, args.get(1));
    let ttl_ms = if args.length() >= 3 && args.get(2).is_number() {
        args.get(2).number_value(scope).unwrap_or(0.0).max(0.0) as u64
    } else {
        0
    };
    let rc = unsafe {
        f(
            host.host_ctx,
            key.as_ptr(),
            val.as_ptr() as *const c_void,
            val.len(),
            ttl_ms,
        )
    };
    rv.set_bool(rc == 0);
}

fn cb_redis_mget<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_mget {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_mget not available"),
    };
    let keys_cs = extract_string_array(scope, args.get(0));
    let key_ptrs: Vec<*const c_char> = keys_cs.iter().map(|c| c.as_ptr()).collect();
    let mut out = vec![0 as c_char; 256 * 1024];
    let mut out_len: size_t = 0;
    let rc = unsafe {
        f(
            host.host_ctx,
            key_ptrs.len() as c_int,
            if key_ptrs.is_empty() { ptr::null() } else { key_ptrs.as_ptr() },
            out.as_mut_ptr(),
            out.len(),
            &mut out_len,
        )
    };
    if rc != 0 {
        return throw_err(scope, "redis_mget failed");
    }
    let n = out_len.min(out.len());
    let raw = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out.as_ptr() as *const u8, n)).unwrap_or("[]")
    };
    let v = parse_json_or_string(scope, raw);
    rv.set(v);
}

fn cb_redis_scan<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_scan {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_scan not available"),
    };
    let cursor = CString::new(args.get(0).to_rust_string_lossy(scope)).unwrap_or_default();
    let pattern = if args.length() >= 2 && !args.get(1).is_null_or_undefined() {
        CString::new(args.get(1).to_rust_string_lossy(scope)).ok()
    } else {
        None
    };
    let count = if args.length() >= 3 && args.get(2).is_number() {
        args.get(2).int32_value(scope).unwrap_or(100)
    } else {
        100
    };
    let mut out = vec![0 as c_char; 256 * 1024];
    let mut out_len: size_t = 0;
    let rc = unsafe {
        f(
            host.host_ctx,
            cursor.as_ptr(),
            pattern.as_ref().map_or(ptr::null(), |p| p.as_ptr()),
            count,
            out.as_mut_ptr(),
            out.len(),
            &mut out_len,
        )
    };
    if rc != 0 {
        return throw_err(scope, "redis_scan failed");
    }
    let n = out_len.min(out.len());
    let raw = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out.as_ptr() as *const u8, n)).unwrap_or("[]")
    };
    let v = parse_json_or_string(scope, raw);
    rv.set(v);
}

fn cb_redis_incr<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_incr {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_incr not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let mut val_out: i64 = 0;
    let rc = unsafe { f(host.host_ctx, key.as_ptr(), &mut val_out) };
    if rc != 0 {
        return throw_err(scope, "redis_incr failed");
    }
    rv.set_double(val_out as f64);
}

fn cb_redis_expire<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_expire {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_expire not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let ttl_s = args.get(1).number_value(scope).unwrap_or(0.0).max(0.0) as u64;
    let rc = unsafe { f(host.host_ctx, key.as_ptr(), ttl_s) };
    rv.set_bool(rc == 0);
}

fn cb_redis_ttl<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.redis_ttl {
        Some(f) => f,
        None => return throw_err(scope, "host.redis_ttl not available"),
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid redis key"),
    };
    let mut ttl_out: i64 = -2;
    let rc = unsafe { f(host.host_ctx, key.as_ptr(), &mut ttl_out) };
    if rc != 0 {
        return throw_err(scope, "redis_ttl failed");
    }
    rv.set_double(ttl_out as f64);
}

// ---- __hw_pg ----------------------------------------------------------------

fn cb_pg_query<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.pg_query_json {
        Some(f) => f,
        None => return throw_err(scope, "host.pg_query_json not available"),
    };
    let sql = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid sql"),
    };
    let params_cs = extract_nullable_string_array(scope, args.get(1));
    let param_ptrs: Vec<*const c_char> = params_cs
        .iter()
        .map(|o| o.as_ref().map_or(ptr::null(), |c| c.as_ptr()))
        .collect();
    let mut out = vec![0 as c_char; 512 * 1024];
    let mut out_len: size_t = 0;
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        f(
            host.host_ctx,
            sql.as_ptr(),
            param_ptrs.len() as c_int,
            if param_ptrs.is_empty() { ptr::null() } else { param_ptrs.as_ptr() },
            out.as_mut_ptr(),
            out.len(),
            &mut out_len,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        return throw_err(scope, if emsg.is_empty() { "pg_query failed" } else { emsg });
    }
    let n = out_len.min(out.len());
    let raw = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out.as_ptr() as *const u8, n)).unwrap_or("[]")
    };
    let v = parse_json_or_string(scope, raw);
    rv.set(v);
}

fn cb_pg_query_role<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.pg_query_role_json {
        Some(f) => f,
        None => return throw_err(scope, "host.pg_query_role_json not available"),
    };
    let role = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid role"),
    };
    let sql = match CString::new(args.get(1).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid sql"),
    };
    let params_cs = extract_nullable_string_array(scope, args.get(2));
    let param_ptrs: Vec<*const c_char> = params_cs
        .iter()
        .map(|o| o.as_ref().map_or(ptr::null(), |c| c.as_ptr()))
        .collect();
    let mut out = vec![0 as c_char; 512 * 1024];
    let mut out_len: size_t = 0;
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        f(
            host.host_ctx,
            role.as_ptr(),
            sql.as_ptr(),
            param_ptrs.len() as c_int,
            if param_ptrs.is_empty() { ptr::null() } else { param_ptrs.as_ptr() },
            out.as_mut_ptr(),
            out.len(),
            &mut out_len,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        return throw_err(scope, if emsg.is_empty() { "pg_query_role failed" } else { emsg });
    }
    let n = out_len.min(out.len());
    let raw = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out.as_ptr() as *const u8, n)).unwrap_or("[]")
    };
    let v = parse_json_or_string(scope, raw);
    rv.set(v);
}

fn cb_pg_tx_begin<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.pg_tx_begin {
        Some(f) => f,
        None => return throw_err(scope, "host.pg_tx_begin not available"),
    };
    let role = if args.length() >= 1 && !args.get(0).is_null_or_undefined() {
        CString::new(args.get(0).to_rust_string_lossy(scope)).ok()
    } else {
        None
    };
    let iso = if args.length() >= 2 && !args.get(1).is_null_or_undefined() {
        CString::new(args.get(1).to_rust_string_lossy(scope)).ok()
    } else {
        None
    };
    let mut tx_id: u64 = 0;
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        f(
            host.host_ctx,
            role.as_ref().map_or(ptr::null(), |c| c.as_ptr()),
            iso.as_ref().map_or(ptr::null(), |c| c.as_ptr()),
            &mut tx_id,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        return throw_err(scope, if emsg.is_empty() { "pg_tx_begin failed" } else { emsg });
    }
    rv.set_double(tx_id as f64);
}

fn cb_pg_tx_query<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.pg_tx_query_json {
        Some(f) => f,
        None => return throw_err(scope, "host.pg_tx_query_json not available"),
    };
    let tx_id = args.get(0).number_value(scope).unwrap_or(0.0).max(0.0) as u64;
    let sql = match CString::new(args.get(1).to_rust_string_lossy(scope)) {
        Ok(c) => c,
        Err(_) => return throw_err(scope, "invalid sql"),
    };
    let params_cs = extract_nullable_string_array(scope, args.get(2));
    let param_ptrs: Vec<*const c_char> = params_cs
        .iter()
        .map(|o| o.as_ref().map_or(ptr::null(), |c| c.as_ptr()))
        .collect();
    let mut out = vec![0 as c_char; 512 * 1024];
    let mut out_len: size_t = 0;
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        f(
            host.host_ctx,
            tx_id,
            sql.as_ptr(),
            param_ptrs.len() as c_int,
            if param_ptrs.is_empty() { ptr::null() } else { param_ptrs.as_ptr() },
            out.as_mut_ptr(),
            out.len(),
            &mut out_len,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        return throw_err(scope, if emsg.is_empty() { "pg_tx_query failed" } else { emsg });
    }
    let n = out_len.min(out.len());
    let raw = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out.as_ptr() as *const u8, n)).unwrap_or("[]")
    };
    let v = parse_json_or_string(scope, raw);
    rv.set(v);
}

fn cb_pg_tx_commit<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.pg_tx_commit {
        Some(f) => f,
        None => return throw_err(scope, "host.pg_tx_commit not available"),
    };
    let tx_id = args.get(0).number_value(scope).unwrap_or(0.0).max(0.0) as u64;
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe { f(host.host_ctx, tx_id, err_buf.as_mut_ptr(), err_buf.len()) };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        return throw_err(scope, if emsg.is_empty() { "pg_tx_commit failed" } else { emsg });
    }
    rv.set_bool(true);
}

fn cb_pg_tx_rollback<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.pg_tx_rollback {
        Some(f) => f,
        None => return throw_err(scope, "host.pg_tx_rollback not available"),
    };
    let tx_id = args.get(0).number_value(scope).unwrap_or(0.0).max(0.0) as u64;
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe { f(host.host_ctx, tx_id, err_buf.as_mut_ptr(), err_buf.len()) };
    if rc != 0 {
        let emsg = unsafe { c_buf_to_str(&err_buf) };
        return throw_err(scope, if emsg.is_empty() { "pg_tx_rollback failed" } else { emsg });
    }
    rv.set_bool(true);
}

// ---- crypto -----------------------------------------------------------------

fn fill_random_bytes(host: Option<&HwJsHostV1>, out: &mut [u8]) -> Result<(), &'static str> {
    if out.is_empty() {
        return Ok(());
    }
    if let Some(h) = host {
        if let Some(f) = h.crypto_random {
            let rc = unsafe { f(out.as_mut_ptr() as *mut c_void, out.len()) };
            if rc == 0 {
                return Ok(());
            }
            return Err("host.crypto_random failed");
        }
    }
    // Fallback to OS CSPRNG if host is not yet attached.
    let rc = unsafe { libc::getrandom(out.as_mut_ptr() as *mut c_void, out.len(), 0) };
    if rc as usize == out.len() {
        Ok(())
    } else {
        Err("getrandom failed")
    }
}

fn cb_crypto_get_random_values<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let val = args.get(0);
    let view = match v8::Local::<v8::ArrayBufferView>::try_from(val) {
        Ok(v) => v,
        Err(_) => return throw_err(scope, "getRandomValues expects an ArrayBufferView"),
    };
    let len = view.byte_length();
    let offset = view.byte_offset();
    let mut tmp = vec![0u8; len];
    let host = get_host(scope);
    if let Err(e) = fill_random_bytes(host, &mut tmp) {
        return throw_err(scope, e);
    }
    if let Some(ab) = view.buffer(scope) {
        let store = ab.get_backing_store();
        for (i, &b) in tmp.iter().enumerate() {
            if offset + i < store.len() {
                store[offset + i].set(b);
            }
        }
    }
    rv.set(val);
}

fn cb_crypto_random_uuid<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    _args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let mut b = [0u8; 16];
    let host = get_host(scope);
    if let Err(e) = fill_random_bytes(host, &mut b) {
        return throw_err(scope, e);
    }
    b[6] = (b[6] & 0x0f) | 0x40;
    b[8] = (b[8] & 0x3f) | 0x80;
    let uuid = format!(
        "{:02x}{:02x}{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}",
        b[0], b[1], b[2], b[3],
        b[4], b[5],
        b[6], b[7],
        b[8], b[9],
        b[10], b[11], b[12], b[13], b[14], b[15]
    );
    let s = v8::String::new(scope, &uuid).unwrap();
    rv.set(s.into());
}

fn cb_crypto_sha256<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.crypto_sha256 {
        Some(f) => f,
        None => return throw_err(scope, "host.crypto_sha256 not available"),
    };
    let data = value_to_bytes(scope, args.get(0));
    let mut out = [0u8; 32];
    unsafe { f(data.as_ptr() as *const c_void, data.len(), out.as_mut_ptr()) };
    let arr = bytes_to_uint8array(scope, &out);
    rv.set(arr.into());
}

fn cb_crypto_hmac_sha256<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.crypto_hmac_sha256 {
        Some(f) => f,
        None => return throw_err(scope, "host.crypto_hmac_sha256 not available"),
    };
    let key = value_to_bytes(scope, args.get(0));
    let msg = value_to_bytes(scope, args.get(1));
    let mut out = [0u8; 32];
    unsafe {
        f(
            key.as_ptr() as *const c_void,
            key.len(),
            msg.as_ptr() as *const c_void,
            msg.len(),
            out.as_mut_ptr(),
        )
    };
    let arr = bytes_to_uint8array(scope, &out);
    rv.set(arr.into());
}

fn cb_crypto_hmac_sha1<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.crypto_hmac_sha1 {
        Some(f) => f,
        None => return throw_err(scope, "host.crypto_hmac_sha1 not available"),
    };
    let key = value_to_bytes(scope, args.get(0));
    let msg = value_to_bytes(scope, args.get(1));
    let mut out = [0u8; 20];
    unsafe {
        f(
            key.as_ptr() as *const c_void,
            key.len(),
            msg.as_ptr() as *const c_void,
            msg.len(),
            out.as_mut_ptr(),
        )
    };
    let arr = bytes_to_uint8array(scope, &out);
    rv.set(arr.into());
}

fn cb_crypto_sha512<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.crypto_sha512 {
        Some(f) => f,
        None => return throw_err(scope, "host.crypto_sha512 not available"),
    };
    let data = value_to_bytes(scope, args.get(0));
    let mut out = [0u8; 64];
    let rc = unsafe { f(data.as_ptr() as *const c_void, data.len(), out.as_mut_ptr()) };
    if rc != 0 {
        return throw_err(scope, "crypto_sha512 failed");
    }
    let arr = bytes_to_uint8array(scope, &out);
    rv.set(arr.into());
}

fn cb_crypto_hmac_sha512<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.crypto_hmac_sha512 {
        Some(f) => f,
        None => return throw_err(scope, "host.crypto_hmac_sha512 not available"),
    };
    let key = value_to_bytes(scope, args.get(0));
    let msg = value_to_bytes(scope, args.get(1));
    let mut out = [0u8; 64];
    let rc = unsafe {
        f(
            key.as_ptr() as *const c_void,
            key.len(),
            msg.as_ptr() as *const c_void,
            msg.len(),
            out.as_mut_ptr(),
        )
    };
    if rc != 0 {
        return throw_err(scope, "crypto_hmac_sha512 failed");
    }
    let arr = bytes_to_uint8array(scope, &out);
    rv.set(arr.into());
}

fn cb_crypto_aes256_gcm_encrypt<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.crypto_aes_256_gcm_encrypt {
        Some(f) => f,
        None => return throw_err(scope, "host.crypto_aes_256_gcm_encrypt not available"),
    };
    let key = value_to_bytes(scope, args.get(0));
    let iv = value_to_bytes(scope, args.get(1));
    let aad = value_to_bytes(scope, args.get(2));
    let pt = value_to_bytes(scope, args.get(3));
    if key.len() != 32 {
        return throw_err(scope, "aes256GcmEncrypt requires 32-byte key");
    }
    if iv.len() != 12 {
        return throw_err(scope, "aes256GcmEncrypt requires 12-byte iv");
    }
    let mut ct = vec![0u8; pt.len()];
    let mut tag = [0u8; 16];
    let rc = unsafe {
        f(
            key.as_ptr(),
            iv.as_ptr(),
            if aad.is_empty() { ptr::null() } else { aad.as_ptr() },
            aad.len(),
            if pt.is_empty() { ptr::null() } else { pt.as_ptr() },
            pt.len(),
            if ct.is_empty() { ptr::null_mut() } else { ct.as_mut_ptr() },
            tag.as_mut_ptr(),
        )
    };
    if rc != 0 {
        return throw_err(scope, "aes256GcmEncrypt failed");
    }
    let obj = v8::Object::new(scope);
    let k_ct = v8::String::new(scope, "ciphertext").unwrap();
    let v_ct = bytes_to_uint8array(scope, &ct);
    obj.set(scope, k_ct.into(), v_ct.into());
    let k_tag = v8::String::new(scope, "tag").unwrap();
    let v_tag = bytes_to_uint8array(scope, &tag);
    obj.set(scope, k_tag.into(), v_tag.into());
    rv.set(obj.into());
}

fn cb_crypto_aes256_gcm_decrypt<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return throw_err(scope, "hw_js_host_v1 not attached"),
    };
    let f = match host.crypto_aes_256_gcm_decrypt {
        Some(f) => f,
        None => return throw_err(scope, "host.crypto_aes_256_gcm_decrypt not available"),
    };
    let key = value_to_bytes(scope, args.get(0));
    let iv = value_to_bytes(scope, args.get(1));
    let aad = value_to_bytes(scope, args.get(2));
    let ct = value_to_bytes(scope, args.get(3));
    let tag = value_to_bytes(scope, args.get(4));
    if key.len() != 32 {
        return throw_err(scope, "aes256GcmDecrypt requires 32-byte key");
    }
    if iv.len() != 12 {
        return throw_err(scope, "aes256GcmDecrypt requires 12-byte iv");
    }
    if tag.len() != 16 {
        return throw_err(scope, "aes256GcmDecrypt requires 16-byte tag");
    }
    let mut pt = vec![0u8; ct.len()];
    let rc = unsafe {
        f(
            key.as_ptr(),
            iv.as_ptr(),
            if aad.is_empty() { ptr::null() } else { aad.as_ptr() },
            aad.len(),
            if ct.is_empty() { ptr::null() } else { ct.as_ptr() },
            ct.len(),
            tag.as_ptr(),
            if pt.is_empty() { ptr::null_mut() } else { pt.as_mut_ptr() },
        )
    };
    if rc != 0 {
        return throw_err(scope, "aes256GcmDecrypt authentication failed");
    }
    let arr = bytes_to_uint8array(scope, &pt);
    rv.set(arr.into());
}

fn cb_crypto_timing_safe_equal<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let a = value_to_bytes(scope, args.get(0));
    let b = value_to_bytes(scope, args.get(1));
    if a.len() != b.len() {
        rv.set_bool(false);
        return;
    }
    if let Some(host) = get_host(scope) {
        if let Some(f) = host.crypto_timing_safe_equal {
            let rc = unsafe { f(a.as_ptr() as *const c_void, b.as_ptr() as *const c_void, a.len()) };
            rv.set_bool(rc != 0);
            return;
        }
    }
    let mut diff: u8 = 0;
    for (x, y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    rv.set_bool(diff == 0);
}

// ---- Install all host bindings on globalThis --------------------------------

pub fn install_host_bindings<'s, 'i>(scope: &mut v8::PinScope<'s, 'i>) {
    let global = scope.get_current_context().global(scope);

    // __hw_log, __hw_fetch, __hw_env_get, streaming & incoming server WS
    set_fn(scope, global, "__hw_log", cb_hw_log);
    set_fn(scope, global, "__hw_fetch", cb_hw_fetch);
    set_fn(scope, global, "__hw_env_get", cb_env_get);
    set_fn(scope, global, "__hw_stream_start", cb_stream_start);
    set_fn(scope, global, "__hw_stream_write", cb_stream_write);
    set_fn(scope, global, "__hw_stream_end", cb_stream_end);
    set_fn(scope, global, "__hw_ws_server_send", cb_ws_server_send);
    set_fn(scope, global, "__hw_ws_server_close", cb_ws_server_close);

    // __krunk
    let krunk = v8::Object::new(scope);
    set_fn(scope, krunk, "call", cb_krunk_call);
    let k_krunk = v8::String::new(scope, "__krunk").unwrap();
    global.set(scope, k_krunk.into(), krunk.into());

    // __hw_redis
    let redis = v8::Object::new(scope);
    set_fn(scope, redis, "get", cb_redis_get);
    set_fn(scope, redis, "set", cb_redis_set);
    set_fn(scope, redis, "del", cb_redis_del);
    set_fn(scope, redis, "publish", cb_redis_publish);
    set_fn(scope, redis, "eval", cb_redis_eval);
    set_fn(scope, redis, "getdel", cb_redis_getdel);
    set_fn(scope, redis, "setNx", cb_redis_set_nx);
    set_fn(scope, redis, "mget", cb_redis_mget);
    set_fn(scope, redis, "scan", cb_redis_scan);
    set_fn(scope, redis, "incr", cb_redis_incr);
    set_fn(scope, redis, "expire", cb_redis_expire);
    set_fn(scope, redis, "ttl", cb_redis_ttl);
    let k_redis = v8::String::new(scope, "__hw_redis").unwrap();
    global.set(scope, k_redis.into(), redis.into());

    // __hw_pg
    let pg = v8::Object::new(scope);
    set_fn(scope, pg, "query", cb_pg_query);
    set_fn(scope, pg, "queryRole", cb_pg_query_role);
    set_fn(scope, pg, "txBegin", cb_pg_tx_begin);
    set_fn(scope, pg, "txQuery", cb_pg_tx_query);
    set_fn(scope, pg, "txCommit", cb_pg_tx_commit);
    set_fn(scope, pg, "txRollback", cb_pg_tx_rollback);
    let k_pg = v8::String::new(scope, "__hw_pg").unwrap();
    global.set(scope, k_pg.into(), pg.into());

    // crypto
    let crypto = v8::Object::new(scope);
    set_fn(scope, crypto, "getRandomValues", cb_crypto_get_random_values);
    set_fn(scope, crypto, "randomUUID", cb_crypto_random_uuid);
    set_fn(scope, crypto, "sha256", cb_crypto_sha256);
    set_fn(scope, crypto, "hmacSha256", cb_crypto_hmac_sha256);
    set_fn(scope, crypto, "hmacSha1", cb_crypto_hmac_sha1);
    set_fn(scope, crypto, "sha512", cb_crypto_sha512);
    set_fn(scope, crypto, "hmacSha512", cb_crypto_hmac_sha512);
    set_fn(scope, crypto, "aes256GcmEncrypt", cb_crypto_aes256_gcm_encrypt);
    set_fn(scope, crypto, "aes256GcmDecrypt", cb_crypto_aes256_gcm_decrypt);
    set_fn(scope, crypto, "timingSafeEqual", cb_crypto_timing_safe_equal);
    let k_crypto = v8::String::new(scope, "crypto").unwrap();
    global.set(scope, k_crypto.into(), crypto.into());
}

#[derive(Clone, Copy)]
pub struct ActiveStream {
    pub stream_head: Option<crate::abi::HwStreamHeadFn>,
    pub stream_write: Option<crate::abi::HwStreamWriteFn>,
    pub stream_end: Option<crate::abi::HwStreamEndFn>,
    pub stream_ud: *mut c_void,
}

unsafe impl Send for ActiveStream {}
unsafe impl Sync for ActiveStream {}

#[derive(Clone)]
pub struct StreamSlot(std::sync::Arc<std::sync::Mutex<(Option<ActiveStream>, bool)>>);

impl StreamSlot {
    pub fn new() -> Self {
        Self(std::sync::Arc::new(std::sync::Mutex::new((None, false))))
    }

    pub fn set(&self, s: Option<ActiveStream>) {
        if let Ok(mut g) = self.0.lock() {
            *g = (s, false);
        }
    }

    pub fn get(&self) -> Option<ActiveStream> {
        self.0.lock().ok().and_then(|g| g.0)
    }

    pub fn mark_started(&self) {
        if let Ok(mut g) = self.0.lock() {
            g.1 = true;
        }
    }

    pub fn was_started(&self) -> bool {
        self.0.lock().ok().map(|g| g.1).unwrap_or(false)
    }
}

fn cb_env_get<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => {
            rv.set(v8::undefined(scope).into());
            return;
        }
    };
    let f = match host.env_get {
        Some(f) => f,
        None => {
            rv.set(v8::undefined(scope).into());
            return;
        }
    };
    let key = match CString::new(args.get(0).to_rust_string_lossy(scope)) {
        Ok(k) => k,
        Err(_) => {
            rv.set(v8::undefined(scope).into());
            return;
        }
    };
    let mut buf = vec![0u8; 8192];
    let rc = unsafe { f(host.host_ctx, key.as_ptr(), buf.as_mut_ptr() as *mut c_char, buf.len()) };
    if rc == 0 {
        let s = unsafe { crate::abi::cstr_to_str(buf.as_ptr() as *const c_char) }.unwrap_or("");
        let vs = v8::String::new(scope, s).unwrap();
        rv.set(vs.into());
    } else {
        rv.set(v8::undefined(scope).into());
    }
}

fn cb_stream_start<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let slot = match scope.get_slot::<StreamSlot>() {
        Some(s) => s.clone(),
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let active = match slot.get() {
        Some(a) => a,
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let head_fn = match active.stream_head {
        Some(f) => f,
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let status = if args.length() >= 1 && args.get(0).is_number() {
        args.get(0).int32_value(scope).unwrap_or(200)
    } else {
        200
    };
    let ct_s = if args.length() >= 2 && !args.get(1).is_null_or_undefined() {
        args.get(1).to_rust_string_lossy(scope)
    } else {
        "text/plain; charset=utf-8".to_string()
    };
    let ct_c = CString::new(ct_s).unwrap_or_else(|_| CString::new("text/plain").unwrap());
    let mut hdrs: Vec<crate::abi::HwJsHdr> = Vec::new();
    if args.length() >= 3 && args.get(2).is_object() {
        let h_obj = args.get(2).to_object(scope).unwrap();
        if let Some(names) = h_obj.get_own_property_names(scope, Default::default()) {
            for i in 0..names.length().min(crate::abi::HW_JS_MAX_HEADERS as u32) {
                if let Some(k) = names.get_index(scope, i) {
                    let ks = k.to_rust_string_lossy(scope);
                    if let Some(v) = h_obj.get(scope, k) {
                        let vs = v.to_rust_string_lossy(scope);
                        let mut h = crate::abi::HwJsHdr {
                            name: [0; 64],
                            value: [0; 4096],
                        };
                        crate::abi::copy_str_to_buf(&mut h.name, &ks);
                        crate::abi::copy_str_to_buf(&mut h.value, &vs);
                        hdrs.push(h);
                    }
                }
            }
        }
    }
    let rc = unsafe {
        head_fn(
            active.stream_ud,
            status,
            ct_c.as_ptr(),
            if hdrs.is_empty() {
                std::ptr::null()
            } else {
                hdrs.as_ptr()
            },
            hdrs.len(),
        )
    };
    if rc == 0 {
        slot.mark_started();
        rv.set_bool(true);
    } else {
        rv.set_bool(false);
    }
}

fn cb_stream_write<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let slot = match scope.get_slot::<StreamSlot>() {
        Some(s) => s.clone(),
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let active = match slot.get() {
        Some(a) => a,
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let write_fn = match active.stream_write {
        Some(f) => f,
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let data = value_to_bytes(scope, args.get(0));
    let rc = unsafe { write_fn(active.stream_ud, data.as_ptr(), data.len()) };
    rv.set_bool(rc == 0);
}

fn cb_stream_end<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let slot = match scope.get_slot::<StreamSlot>() {
        Some(s) => s.clone(),
        None => return,
    };
    if let Some(active) = slot.get() {
        if let Some(end_fn) = active.stream_end {
            let ok = if args.length() >= 1 {
                args.get(0).boolean_value(scope)
            } else {
                true
            };
            unsafe { end_fn(active.stream_ud, if ok { 1 } else { 0 }) };
        }
    }
    rv.set_bool(true);
}

fn cb_ws_server_send<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let f = match host.ws_server_send {
        Some(f) => f,
        None => {
            rv.set_bool(false);
            return;
        }
    };
    let conn_id_s = args.get(0).to_rust_string_lossy(scope);
    let conn_id: u64 = conn_id_s.parse().unwrap_or(0);
    if conn_id == 0 {
        rv.set_bool(false);
        return;
    }
    let val = args.get(1);
    let is_binary = val.is_uint8_array() || val.is_array_buffer();
    let data = value_to_bytes(scope, val);
    let rc = unsafe {
        f(
            host.host_ctx,
            conn_id,
            if is_binary { 1 } else { 0 },
            data.as_ptr(),
            data.len(),
        )
    };
    rv.set_bool(rc == 0);
}

fn cb_ws_server_close<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let host = match get_host(scope) {
        Some(h) => h,
        None => return,
    };
    let f = match host.ws_server_close {
        Some(f) => f,
        None => return,
    };
    let conn_id_s = args.get(0).to_rust_string_lossy(scope);
    let conn_id: u64 = conn_id_s.parse().unwrap_or(0);
    if conn_id == 0 {
        return;
    }
    let code = if args.length() >= 2 && args.get(1).is_number() {
        args.get(1).int32_value(scope).unwrap_or(1000).clamp(1000, 4999) as u16
    } else {
        1000
    };
    let reason = if args.length() >= 3 && !args.get(2).is_null_or_undefined() {
        CString::new(args.get(2).to_rust_string_lossy(scope)).ok()
    } else {
        None
    };
    unsafe {
        f(
            host.host_ctx,
            conn_id,
            code,
            reason
                .as_ref()
                .map(|c| c.as_ptr())
                .unwrap_or(std::ptr::null()),
        )
    };
    rv.set_bool(true);
}
