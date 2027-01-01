//! Dedicated-thread V8 isolate lifecycle, module loader, and SSR/API executor.

use crate::abi::{
    copy_str_to_buf, cstr_to_str, resp_add_header, resp_set_body, HwJsHostV1, HwJsRequest,
    HwJsResponse,
};
use crate::host_bindings::{install_host_bindings, ActiveStream, HostSlot, StreamSlot};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Sender};
use std::sync::{Mutex, Once};
use std::thread::{self, JoinHandle};

static V8_INIT: Once = Once::new();
static SNAPSHOT_MU: Mutex<()> = Mutex::new(());
const SHIMS_JS: &str = include_str!("shims.js");

fn ensure_v8_init() {
    V8_INIT.call_once(|| {
        let platform = v8::new_default_platform(0, false).make_shared();
        v8::V8::initialize_platform(platform);
        v8::V8::initialize();
    });
}

/// Build a serialized V8 heap snapshot pre-loaded with `SHIMS_JS` plus optional `extra_script`.
pub fn create_heap_snapshot(extra_script: Option<&str>) -> Result<Vec<u8>, String> {
    ensure_v8_init();
    let _guard = SNAPSHOT_MU.lock().map_err(|_| "snapshot mutex poisoned")?;
    let mut creator = v8::Isolate::snapshot_creator(None, None);
    {
        v8::scope!(let handle_scope, &mut creator);
        let context = v8::Context::new(handle_scope, Default::default());
        let scope = &mut v8::ContextScope::new(handle_scope, context);
        eval_script(scope, SHIMS_JS, "<hw-v8:shims.js>")?;
        if let Some(src) = extra_script {
            if !src.trim().is_empty() {
                eval_script(scope, src, "<hw-v8:snapshot-bootstrap>")?;
            }
        }
        scope.set_default_context(context);
    }
    let blob = creator
        .create_blob(v8::FunctionCodeHandling::Keep)
        .ok_or_else(|| "V8 SnapshotCreator::create_blob returned None".to_string())?;
    Ok(blob.to_vec())
}

#[derive(Clone, Copy)]
pub enum ExecMode {
    Ssr,
    Api,
}

pub struct OwnedRequest {
    pub method: String,
    pub path: String,
    pub query: Option<String>,
    pub route_pattern: Option<String>,
    pub module_path: Option<String>,
    pub build_id: Option<String>,
    pub host: Option<String>,
    pub client_ip: Option<String>,
    pub headers: Vec<(String, String)>,
    pub params: Vec<(String, String)>,
    pub body: Vec<u8>,
    pub is_rsc: bool,
    pub mode: ExecMode,
    pub timeout_ms: u32,
    pub stream: Option<ActiveStream>,
}

impl OwnedRequest {
    pub unsafe fn from_raw(req: &HwJsRequest, mode: ExecMode) -> Self {
        let mut headers = Vec::new();
        if !req.headers.is_null() && req.header_count > 0 {
            let slice = std::slice::from_raw_parts(req.headers, req.header_count);
            for kv in slice {
                if let (Some(k), Some(v)) = (cstr_to_str(kv.key), cstr_to_str(kv.value)) {
                    headers.push((k.to_string(), v.to_string()));
                }
            }
        }
        let mut params = Vec::new();
        if !req.params.is_null() && req.param_count > 0 {
            let slice = std::slice::from_raw_parts(req.params, req.param_count);
            for kv in slice {
                if let (Some(k), Some(v)) = (cstr_to_str(kv.key), cstr_to_str(kv.value)) {
                    params.push((k.to_string(), v.to_string()));
                }
            }
        }
        let body = if !req.body.is_null() && req.body_len > 0 {
            std::slice::from_raw_parts(req.body, req.body_len).to_vec()
        } else {
            Vec::new()
        };
        Self {
            method: cstr_to_str(req.method).unwrap_or("GET").to_string(),
            path: cstr_to_str(req.path).unwrap_or("/").to_string(),
            query: cstr_to_str(req.query).map(|s| s.to_string()),
            route_pattern: cstr_to_str(req.route_pattern).map(|s| s.to_string()),
            module_path: cstr_to_str(req.module_path).map(|s| s.to_string()),
            build_id: cstr_to_str(req.build_id).map(|s| s.to_string()),
            host: cstr_to_str(req.host).map(|s| s.to_string()),
            client_ip: cstr_to_str(req.client_ip).map(|s| s.to_string()),
            headers,
            params,
            body,
            is_rsc: req.is_rsc != 0,
            mode,
            timeout_ms: req.timeout_ms,
            stream: if req.stream_head.is_some() {
                Some(ActiveStream {
                    stream_head: req.stream_head,
                    stream_write: req.stream_write,
                    stream_end: req.stream_end,
                    stream_ud: req.stream_ud,
                })
            } else {
                None
            },
        }
    }
}

pub struct OwnedResponse {
    pub status: i32,
    pub content_type: String,
    pub cache_control: String,
    pub headers: Vec<(String, String)>,
    pub body: Vec<u8>,
}

impl OwnedResponse {
    pub unsafe fn write_into(self, resp: &mut HwJsResponse) -> Result<(), String> {
        resp.status = self.status;
        if !self.content_type.is_empty() {
            copy_str_to_buf(&mut resp.content_type, &self.content_type);
        }
        if !self.cache_control.is_empty() {
            copy_str_to_buf(&mut resp.cache_control, &self.cache_control);
        }
        for (k, v) in &self.headers {
            let _ = resp_add_header(resp, k, v);
        }
        resp_set_body(resp, &self.body).map_err(|_| "failed to allocate response body".to_string())
    }
}

pub enum ExecResult {
    Handled(OwnedResponse),
    Streamed,
    Declined,
    Error(String),
}

enum Command {
    Exec {
        req: OwnedRequest,
        reply: Sender<ExecResult>,
    },
    WsOpen {
        conn_id: u64,
        path: String,
        query: Option<String>,
        client_ip: Option<String>,
        headers: Vec<(String, String)>,
        reply: Sender<Result<(), String>>,
    },
    WsMessage {
        conn_id: u64,
        is_binary: bool,
        data: Vec<u8>,
        reply: Sender<Result<(), String>>,
    },
    WsClose {
        conn_id: u64,
        code: u16,
        reason: Option<String>,
    },
    Invalidate {
        module_path: Option<String>,
        generation: u64,
        reply: Sender<i32>,
    },
    Shutdown,
}

pub struct V8Runtime {
    tx: Sender<Command>,
    host_slot: HostSlot,
    default_timeout_ms: u64,
    isolate_handle: v8::IsolateHandle,
    thread: Option<JoinHandle<()>>,
}

impl V8Runtime {
    pub fn new(site_root: String, config_json: Option<String>) -> Result<Self, String> {
        ensure_v8_init();
        let host_slot = HostSlot::new();
        let host_slot_worker = host_slot.clone();
        let (tx, rx) = mpsc::channel::<Command>();
        let (ready_tx, ready_rx) = mpsc::channel::<Result<v8::IsolateHandle, String>>();

        let cfg_timeout_ms = config_json
            .as_deref()
            .and_then(|s| serde_json::from_str::<serde_json::Value>(s).ok())
            .and_then(|v| v.get("execTimeoutMs").and_then(|n| n.as_u64()))
            .filter(|&n| n > 0);
        let default_timeout_ms: u64 = cfg_timeout_ms
            .or_else(|| {
                std::env::var("HW_V8_EXEC_TIMEOUT_MS")
                    .ok()
                    .and_then(|s| s.parse::<u64>().ok())
            })
            .unwrap_or(8000)
            .clamp(500, 300_000);

        let handle = thread::Builder::new()
            .name("hw-v8-isolate".to_string())
            .stack_size(8 * 1024 * 1024)
            .spawn(move || {
                isolate_thread_main(site_root, config_json, host_slot_worker, rx, ready_tx);
            })
            .map_err(|e| format!("failed to spawn V8 isolate thread: {}", e))?;

        match ready_rx.recv_timeout(std::time::Duration::from_secs(15)) {
            Ok(Ok(isolate_handle)) => Ok(Self {
                tx,
                host_slot,
                default_timeout_ms,
                isolate_handle,
                thread: Some(handle),
            }),
            Ok(Err(e)) => {
                let _ = handle.join();
                Err(e)
            }
            Err(mpsc::RecvTimeoutError::Timeout) => {
                Err("V8 isolate initialization timed out".to_string())
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => {
                let _ = handle.join();
                Err("V8 isolate thread exited during initialization".to_string())
            }
        }
    }

    pub fn set_host(&self, host: *const HwJsHostV1) {
        self.host_slot.set(host);
    }

    pub fn exec(&self, req: OwnedRequest) -> ExecResult {
        let timeout_ms: u64 = if req.timeout_ms > 0 {
            (req.timeout_ms as u64).clamp(500, 300_000)
        } else {
            self.default_timeout_ms
        };
        let (reply_tx, reply_rx) = mpsc::channel();
        if self.tx.send(Command::Exec { req, reply: reply_tx }).is_err() {
            return ExecResult::Error("V8 isolate thread is not running".to_string());
        }
        match reply_rx.recv_timeout(std::time::Duration::from_millis(timeout_ms)) {
            Ok(res) => res,
            Err(mpsc::RecvTimeoutError::Timeout) => {
                self.isolate_handle.terminate_execution();
                eprintln!(
                    "[hw-v8] exec timed out after {}ms; terminating V8 execution",
                    timeout_ms
                );
                ExecResult::Error(format!("V8 execution timed out after {}ms", timeout_ms))
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => {
                ExecResult::Error("V8 isolate thread terminated".to_string())
            }
        }
    }

    pub fn ws_open(
        &self,
        conn_id: u64,
        path: String,
        query: Option<String>,
        client_ip: Option<String>,
        headers: Vec<(String, String)>,
    ) -> Result<(), String> {
        let (reply_tx, reply_rx) = mpsc::channel();
        if self
            .tx
            .send(Command::WsOpen {
                conn_id,
                path,
                query,
                client_ip,
                headers,
                reply: reply_tx,
            })
            .is_err()
        {
            return Err("V8 isolate thread is not running".to_string());
        }
        match reply_rx.recv_timeout(std::time::Duration::from_millis(self.default_timeout_ms)) {
            Ok(res) => res,
            Err(mpsc::RecvTimeoutError::Timeout) => {
                self.isolate_handle.terminate_execution();
                Err("V8 ws_open timed out".to_string())
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => Err("V8 isolate terminated".to_string()),
        }
    }

    pub fn ws_message(&self, conn_id: u64, is_binary: bool, data: Vec<u8>) -> Result<(), String> {
        let (reply_tx, reply_rx) = mpsc::channel();
        if self
            .tx
            .send(Command::WsMessage {
                conn_id,
                is_binary,
                data,
                reply: reply_tx,
            })
            .is_err()
        {
            return Err("V8 isolate thread is not running".to_string());
        }
        match reply_rx.recv_timeout(std::time::Duration::from_millis(self.default_timeout_ms)) {
            Ok(res) => res,
            Err(mpsc::RecvTimeoutError::Timeout) => {
                self.isolate_handle.terminate_execution();
                Err("V8 ws_message timed out".to_string())
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => Err("V8 isolate terminated".to_string()),
        }
    }

    pub fn ws_close(&self, conn_id: u64, code: u16, reason: Option<String>) {
        let _ = self.tx.send(Command::WsClose {
            conn_id,
            code,
            reason,
        });
    }

    pub fn invalidate_module(&self, module_path: Option<String>, generation: u64) -> i32 {
        let (reply_tx, reply_rx) = mpsc::channel();
        if self
            .tx
            .send(Command::Invalidate {
                module_path,
                generation,
                reply: reply_tx,
            })
            .is_err()
        {
            return -1;
        }
        match reply_rx.recv_timeout(std::time::Duration::from_secs(10)) {
            Ok(rc) => rc,
            Err(mpsc::RecvTimeoutError::Timeout) => {
                self.isolate_handle.terminate_execution();
                eprintln!("[hw-v8] module invalidation timed out after 10000ms; terminating V8 execution");
                -1
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => -1,
        }
    }
}

impl Drop for V8Runtime {
    fn drop(&mut self) {
        let _ = self.tx.send(Command::Shutdown);
        if let Some(h) = self.thread.take() {
            let _ = h.join();
        }
    }
}

fn format_tc<'a, 'b, 's, 'i>(
    tc: &mut v8::PinnedRef<'a, v8::TryCatch<'b, 's, v8::HandleScope<'i>>>,
) -> String {
    if let Some(stack) = tc.stack_trace() {
        return stack.to_rust_string_lossy(tc);
    }
    if let Some(exc) = tc.exception() {
        return exc.to_rust_string_lossy(tc);
    }
    if let Some(msg) = tc.message() {
        return msg.get(tc).to_rust_string_lossy(tc);
    }
    "unknown V8 exception".to_string()
}

fn eval_script<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    source: &str,
    filename: &str,
) -> Result<v8::Local<'s, v8::Value>, String> {
    v8::tc_scope!(let tc, scope);
    let code = v8::String::new(tc, source).ok_or_else(|| "script string allocation failed".to_string())?;
    let name = v8::String::new(tc, filename).unwrap();
    let origin = v8::ScriptOrigin::new(
        tc,
        name.into(),
        0,
        0,
        false,
        0,
        None,
        false,
        false,
        false,
        None,
    );
    let script = match v8::Script::compile(tc, code, Some(&origin)) {
        Some(s) => s,
        None => return Err(format_tc(tc)),
    };
    match script.run(tc) {
        Some(val) => Ok(val),
        None => Err(format_tc(tc)),
    }
}

fn resolve_module_path(site_root: &str, raw: &str) -> PathBuf {
    let p = Path::new(raw);
    if p.is_absolute() {
        p.to_path_buf()
    } else if !site_root.is_empty() {
        Path::new(site_root).join(p)
    } else {
        p.to_path_buf()
    }
}

fn load_module_exports<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    full_path: &Path,
) -> Result<v8::Local<'s, v8::Value>, String> {
    let src = std::fs::read_to_string(full_path)
        .map_err(|e| format!("failed to read module {}: {}", full_path.display(), e))?;
    let path_str = full_path.to_string_lossy();
    let is_esm = full_path.extension().and_then(|e| e.to_str()) == Some("mjs")
        || src.contains("export default")
        || src.contains("export function")
        || src.contains("export async function")
        || src.contains("export const");

    if is_esm {
        v8::tc_scope!(let tc, scope);
        let code = v8::String::new(tc, &src).ok_or_else(|| "module string alloc failed".to_string())?;
        let name = v8::String::new(tc, &path_str).unwrap();
        let origin = v8::ScriptOrigin::new(
            tc,
            name.into(),
            0,
            0,
            false,
            0,
            None,
            false,
            false,
            true,
            None,
        );
        let mut source = v8::script_compiler::Source::new(code, Some(&origin));
        let module = match v8::script_compiler::compile_module(tc, &mut source) {
            Some(m) => m,
            None => return Err(format_tc(tc)),
        };
        let inst = module.instantiate_module(tc, |_, _, _, _| None);
        if inst != Some(true) {
            return Err(format_tc(tc));
        }
        let eval_res = match module.evaluate(tc) {
            Some(v) => v,
            None => return Err(format_tc(tc)),
        };
        tc.perform_microtask_checkpoint();
        if let Ok(p) = v8::Local::<v8::Promise>::try_from(eval_res) {
            if p.state() == v8::PromiseState::Rejected {
                let err_val = p.result(tc);
                return Err(err_val.to_rust_string_lossy(tc));
            }
        }
        let ns = module.get_module_namespace();
        return Ok(ns);
    }

    // CommonJS / plain script wrapper: `(function(exports, module, __filename, __dirname) { ... })`
    let wrapped = format!(
        "(function(exports, module, __filename, __dirname) {{\n{}\n}})",
        src
    );
    let fn_val = eval_script(scope, &wrapped, &path_str)?;
    let func = v8::Local::<v8::Function>::try_from(fn_val)
        .map_err(|_| "failed to wrap CJS module".to_string())?;

    v8::tc_scope!(let tc, scope);
    let exports_obj = v8::Object::new(tc);
    let module_obj = v8::Object::new(tc);
    let k_exports = v8::String::new(tc, "exports").unwrap();
    module_obj.set(tc, k_exports.into(), exports_obj.into());

    let filename_v = v8::String::new(tc, &path_str).unwrap();
    let dirname_str = full_path
        .parent()
        .map(|p| p.to_string_lossy().into_owned())
        .unwrap_or_else(|| ".".to_string());
    let dirname_v = v8::String::new(tc, &dirname_str).unwrap();
    let recv = v8::undefined(tc).into();
    let call_args: [v8::Local<v8::Value>; 4] = [
        exports_obj.into(),
        module_obj.into(),
        filename_v.into(),
        dirname_v.into(),
    ];
    if func.call(tc, recv, &call_args).is_none() {
        return Err(format_tc(tc));
    }
    let final_exports = module_obj
        .get(tc, k_exports.into())
        .unwrap_or_else(|| exports_obj.into());
    Ok(final_exports)
}

fn build_js_request<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    req: &OwnedRequest,
) -> v8::Local<'s, v8::Object> {
    let obj = v8::Object::new(scope);
    let set_str = |scope: &mut v8::PinScope<'s, 'i>, k: &str, v: &str| {
        let kk = v8::String::new(scope, k).unwrap();
        let vv = v8::String::new(scope, v).unwrap();
        obj.set(scope, kk.into(), vv.into());
    };
    set_str(scope, "method", &req.method);
    set_str(scope, "path", &req.path);
    let full_url = match &req.query {
        Some(q) if !q.is_empty() => format!("{}?{}", req.path, q),
        _ => req.path.clone(),
    };
    set_str(scope, "url", &full_url);
    set_str(
        scope,
        "mode",
        match req.mode {
            ExecMode::Ssr => "ssr",
            ExecMode::Api => "api",
        },
    );
    if let Some(q) = &req.query {
        set_str(scope, "query", q);
    }
    if let Some(rp) = &req.route_pattern {
        set_str(scope, "routePattern", rp);
    }
    if let Some(mp) = &req.module_path {
        set_str(scope, "modulePath", mp);
    }
    if let Some(bid) = &req.build_id {
        set_str(scope, "buildId", bid);
    }
    if let Some(h) = &req.host {
        set_str(scope, "host", h);
    }
    if let Some(ip) = &req.client_ip {
        set_str(scope, "clientIp", ip);
    }

    let k_rsc = v8::String::new(scope, "isRsc").unwrap();
    let v_rsc = v8::Boolean::new(scope, req.is_rsc);
    obj.set(scope, k_rsc.into(), v_rsc.into());

    let hdrs = v8::Object::new(scope);
    for (k, v) in &req.headers {
        let kk = v8::String::new(scope, &k.to_lowercase()).unwrap();
        let vv = v8::String::new(scope, v).unwrap();
        hdrs.set(scope, kk.into(), vv.into());
    }
    let k_hdrs = v8::String::new(scope, "headers").unwrap();
    obj.set(scope, k_hdrs.into(), hdrs.into());

    let params = v8::Object::new(scope);
    for (k, v) in &req.params {
        let kk = v8::String::new(scope, k).unwrap();
        let vv = v8::String::new(scope, v).unwrap();
        params.set(scope, kk.into(), vv.into());
    }
    let k_params = v8::String::new(scope, "params").unwrap();
    obj.set(scope, k_params.into(), params.into());

    let backing =
        v8::ArrayBuffer::new_backing_store_from_boxed_slice(req.body.clone().into_boxed_slice())
            .make_shared();
    let ab = v8::ArrayBuffer::with_backing_store(scope, &backing);
    let u8arr = v8::Uint8Array::new(scope, ab, 0, req.body.len()).unwrap();
    let k_body = v8::String::new(scope, "body").unwrap();
    obj.set(scope, k_body.into(), u8arr.into());

    let body_text = String::from_utf8_lossy(&req.body);
    set_str(scope, "bodyText", &body_text);

    obj
}

fn pick_handler<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    exports: Option<v8::Local<'s, v8::Value>>,
    req: &OwnedRequest,
) -> Option<v8::Local<'s, v8::Function>> {
    if let Some(exp) = exports {
        if let Ok(f) = v8::Local::<v8::Function>::try_from(exp) {
            return Some(f);
        }
        if let Ok(obj) = v8::Local::<v8::Object>::try_from(exp) {
            let candidates: Vec<&str> = match req.mode {
                ExecMode::Api => vec![req.method.as_str(), "default", "handler"],
                ExecMode::Ssr => vec!["render", "default", req.method.as_str(), "handler"],
            };
            for name in candidates {
                let k = v8::String::new(scope, name).unwrap();
                if let Some(v) = obj.get(scope, k.into()) {
                    if let Ok(f) = v8::Local::<v8::Function>::try_from(v) {
                        return Some(f);
                    }
                }
            }
        }
    }

    let global = scope.get_current_context().global(scope);
    let global_candidates: &[&str] = match req.mode {
        ExecMode::Ssr => &["__hw_ssr", "__hw_handle"],
        ExecMode::Api => &["__hw_api", "__hw_handle"],
    };
    for name in global_candidates {
        let k = v8::String::new(scope, name).unwrap();
        if let Some(v) = global.get(scope, k.into()) {
            if let Ok(f) = v8::Local::<v8::Function>::try_from(v) {
                return Some(f);
            }
        }
    }
    None
}

fn js_val_to_response<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    val: v8::Local<'s, v8::Value>,
    mode: ExecMode,
) -> ExecResult {
    if val.is_null_or_undefined() {
        return ExecResult::Declined;
    }

    if val.is_string() {
        let s = val.to_rust_string_lossy(scope);
        let ct = match mode {
            ExecMode::Ssr => "text/html; charset=utf-8",
            ExecMode::Api => {
                let trimmed = s.trim_start();
                if trimmed.starts_with('{') || trimmed.starts_with('[') {
                    "application/json; charset=utf-8"
                } else {
                    "text/plain; charset=utf-8"
                }
            }
        };
        return ExecResult::Handled(OwnedResponse {
            status: 200,
            content_type: ct.to_string(),
            cache_control: String::new(),
            headers: Vec::new(),
            body: s.into_bytes(),
        });
    }

    let obj = match v8::Local::<v8::Object>::try_from(val) {
        Ok(o) => o,
        Err(_) => {
            return ExecResult::Error("handler returned unsupported value type".to_string());
        }
    };

    let k_status = v8::String::new(scope, "status").unwrap();
    let status = obj
        .get(scope, k_status.into())
        .and_then(|v| v.int32_value(scope))
        .unwrap_or(200);

    let mut content_type = String::new();
    for kname in &["contentType", "content_type"] {
        let k = v8::String::new(scope, kname).unwrap();
        if let Some(v) = obj.get(scope, k.into()) {
            if v.is_string() {
                content_type = v.to_rust_string_lossy(scope);
                break;
            }
        }
    }

    let mut cache_control = String::new();
    for kname in &["cacheControl", "cache_control"] {
        let k = v8::String::new(scope, kname).unwrap();
        if let Some(v) = obj.get(scope, k.into()) {
            if v.is_string() {
                cache_control = v.to_rust_string_lossy(scope);
                break;
            }
        }
    }

    let mut headers = Vec::new();
    let k_headers = v8::String::new(scope, "headers").unwrap();
    if let Some(hv) = obj.get(scope, k_headers.into()) {
        if let Ok(hobj) = v8::Local::<v8::Object>::try_from(hv) {
            // Support both plain objects and Headers shim (which stores entries on `_map`).
            let k_map = v8::String::new(scope, "_map").unwrap();
            let target = hobj
                .get(scope, k_map.into())
                .and_then(|v| v8::Local::<v8::Object>::try_from(v).ok())
                .unwrap_or(hobj);
            if let Some(names) = target.get_own_property_names(scope, Default::default()) {
                for i in 0..names.length() {
                    if let Some(nk) = names.get_index(scope, i) {
                        let name_s = nk.to_rust_string_lossy(scope);
                        if let Some(val_v) = target.get(scope, nk) {
                            if !val_v.is_null_or_undefined() {
                                let val_s = val_v.to_rust_string_lossy(scope);
                                let lower = name_s.to_ascii_lowercase();
                                if lower == "content-type" && content_type.is_empty() {
                                    content_type = val_s;
                                } else if lower == "cache-control" && cache_control.is_empty() {
                                    cache_control = val_s;
                                } else {
                                    headers.push((name_s, val_s));
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Body: check `_bytes` (from Response shim) first, then `body`.
    let mut body = Vec::new();
    let k_bytes = v8::String::new(scope, "_bytes").unwrap();
    let k_body = v8::String::new(scope, "body").unwrap();
    let raw_body = obj
        .get(scope, k_bytes.into())
        .filter(|v| !v.is_null_or_undefined())
        .or_else(|| obj.get(scope, k_body.into()));

    if let Some(bv) = raw_body {
        if let Ok(view) = v8::Local::<v8::ArrayBufferView>::try_from(bv) {
            let len = view.byte_length();
            body.resize(len, 0);
            if len > 0 {
                view.copy_contents(&mut body);
            }
        } else if bv.is_string() {
            body = bv.to_rust_string_lossy(scope).into_bytes();
        } else if !bv.is_null_or_undefined() {
            if let Some(s) = v8::json::stringify(scope, bv) {
                body = s.to_rust_string_lossy(scope).into_bytes();
                if content_type.is_empty() {
                    content_type = "application/json; charset=utf-8".to_string();
                }
            }
        }
    }

    if content_type.is_empty() {
        content_type = match mode {
            ExecMode::Ssr => "text/html; charset=utf-8".to_string(),
            ExecMode::Api => "application/json; charset=utf-8".to_string(),
        };
    }

    ExecResult::Handled(OwnedResponse {
        status,
        content_type,
        cache_control,
        headers,
        body,
    })
}

fn isolate_thread_main(
    site_root: String,
    config_json: Option<String>,
    host_slot: HostSlot,
    rx: mpsc::Receiver<Command>,
    ready_tx: Sender<Result<v8::IsolateHandle, String>>,
) {
    // Optional pre-baked V8 heap snapshot from config_json.snapshot_path.
    let custom_snap: Option<Vec<u8>> = config_json
        .as_deref()
        .and_then(|s| serde_json::from_str::<serde_json::Value>(s).ok())
        .and_then(|v| {
            v.get("snapshot_path")
                .and_then(|p| p.as_str())
                .map(|p| resolve_module_path(&site_root, p))
        })
        .and_then(|p| std::fs::read(&p).ok());

    let (params, from_snapshot) = if let Some(bytes) = custom_snap {
        (v8::CreateParams::default().snapshot_blob(bytes.into()), true)
    } else {
        (v8::CreateParams::default(), false)
    };

    let stream_slot = StreamSlot::new();
    let mut isolate = v8::Isolate::new(params);
    isolate.set_slot(host_slot);
    isolate.set_slot(stream_slot.clone());

    let global_context: v8::Global<v8::Context> = {
        v8::scope!(let handle_scope, &mut isolate);
        let context = v8::Context::new(handle_scope, Default::default());
        let scope = &mut v8::ContextScope::new(handle_scope, context);

        install_host_bindings(scope);

        if !from_snapshot {
            if let Err(e) = eval_script(scope, SHIMS_JS, "<hw-v8:shims.js>") {
                let _ = ready_tx.send(Err(format!("shims init failed: {}", e)));
                return;
            }
        }

        // Optional per-site env injection, bootstrap script, or entry file from config_json.
        if let Some(cfg_str) = &config_json {
            if !cfg_str.trim().is_empty() {
                if let Ok(serde_json::Value::Object(map)) = serde_json::from_str::<serde_json::Value>(cfg_str) {
                    if let Some(serde_json::Value::Object(env_map)) = map.get("env") {
                        let global = scope.get_current_context().global(scope);
                        let pk = v8::String::new(scope, "process").unwrap();
                        let ek = v8::String::new(scope, "env").unwrap();
                        if let Some(pv) = global.get(scope, pk.into()) {
                            if let Ok(pobj) = v8::Local::<v8::Object>::try_from(pv) {
                                if let Some(ev) = pobj.get(scope, ek.into()) {
                                    if let Ok(eobj) = v8::Local::<v8::Object>::try_from(ev) {
                                        for (k, v) in env_map {
                                            if let Some(vs) = v.as_str() {
                                                let jk = v8::String::new(scope, k).unwrap();
                                                let jv = v8::String::new(scope, vs).unwrap();
                                                eobj.set(scope, jk.into(), jv.into());
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if let Some(serde_json::Value::String(script)) = map.get("script") {
                        if let Err(e) = eval_script(scope, script, "<hw-v8:config.script>") {
                            let _ = ready_tx.send(Err(format!("config.script failed: {}", e)));
                            return;
                        }
                    }
                    if let Some(serde_json::Value::String(entry)) = map.get("entry") {
                        let p = resolve_module_path(&site_root, entry);
                        match std::fs::read_to_string(&p) {
                            Ok(src) => {
                                if let Err(e) = eval_script(scope, &src, &p.to_string_lossy()) {
                                    let _ = ready_tx.send(Err(format!("config.entry failed: {}", e)));
                                    return;
                                }
                            }
                            Err(e) => {
                                let _ = ready_tx.send(Err(format!("failed to read entry {}: {}", p.display(), e)));
                                return;
                            }
                        }
                    }
                }
            }
        }

        v8::Global::new(scope, context)
    };

    let isolate_handle = isolate.thread_safe_handle();
    let _ = ready_tx.send(Ok(isolate_handle));

    let mut module_cache: HashMap<String, v8::Global<v8::Value>> = HashMap::new();
    let mut _active_generation: u64 = 0;

    while let Ok(cmd) = rx.recv() {
        match cmd {
            Command::Shutdown => break,
            Command::Invalidate {
                module_path,
                generation,
                reply,
            } => {
                _active_generation = generation;
                let rc = {
                    v8::scope_with_context!(let scope, &mut isolate, &global_context);
                    match module_path {
                        Some(mp) => {
                            let full = resolve_module_path(&site_root, &mp);
                            match load_module_exports(scope, &full) {
                                Ok(exp) => {
                                    let g = v8::Global::new(scope, exp);
                                    module_cache.insert(mp, g);
                                    0
                                }
                                Err(e) => {
                                    eprintln!(
                                        "[hw-v8] hot-reload failed for {} (keeping previous module): {}",
                                        full.display(),
                                        e
                                    );
                                    -1
                                }
                            }
                        }
                        None => {
                            let keys: Vec<String> = module_cache.keys().cloned().collect();
                            let mut had_err = false;
                            for key in keys {
                                let full = resolve_module_path(&site_root, &key);
                                if !full.exists() {
                                    module_cache.remove(&key);
                                    continue;
                                }
                                match load_module_exports(scope, &full) {
                                    Ok(exp) => {
                                        let g = v8::Global::new(scope, exp);
                                        module_cache.insert(key, g);
                                    }
                                    Err(e) => {
                                        eprintln!(
                                            "[hw-v8] hot-reload failed for {} (keeping previous module): {}",
                                            full.display(),
                                            e
                                        );
                                        had_err = true;
                                    }
                                }
                            }
                            if had_err {
                                -1
                            } else {
                                0
                            }
                        }
                    }
                };
                let _ = reply.send(rc);
            }
            Command::WsOpen {
                conn_id,
                path,
                query,
                client_ip,
                headers,
                reply,
            } => {
                isolate.cancel_terminate_execution();
                let res = {
                    v8::scope_with_context!(let scope, &mut isolate, &global_context);
                    let global = scope.get_current_context().global(scope);
                    let dk = v8::String::new(scope, "__hw_ws_dispatch").unwrap();
                    match global.get(scope, dk.into()).and_then(|v| v8::Local::<v8::Function>::try_from(v).ok()) {
                        Some(func) => {
                            v8::tc_scope!(let tc, scope);
                            let meta = v8::Object::new(tc);
                            let pk = v8::String::new(tc, "path").unwrap();
                            let pv = v8::String::new(tc, &path).unwrap();
                            meta.set(tc, pk.into(), pv.into());
                            if let Some(q) = &query {
                                let qk = v8::String::new(tc, "query").unwrap();
                                let qv = v8::String::new(tc, q).unwrap();
                                meta.set(tc, qk.into(), qv.into());
                            }
                            if let Some(ip) = &client_ip {
                                let ik = v8::String::new(tc, "clientIp").unwrap();
                                let iv = v8::String::new(tc, ip).unwrap();
                                meta.set(tc, ik.into(), iv.into());
                            }
                            let hobj = v8::Object::new(tc);
                            for (k, v) in &headers {
                                let hk = v8::String::new(tc, k).unwrap();
                                let hv = v8::String::new(tc, v).unwrap();
                                hobj.set(tc, hk.into(), hv.into());
                            }
                            let hkey = v8::String::new(tc, "headers").unwrap();
                            meta.set(tc, hkey.into(), hobj.into());

                            let ev = v8::String::new(tc, "open").unwrap().into();
                            let cid = v8::String::new(tc, &conn_id.to_string()).unwrap().into();
                            let args = [ev, cid, meta.into()];
                            let recv = tc.get_current_context().global(tc).into();
                            match func.call(tc, recv, &args) {
                                None => Err(format_tc(tc)),
                                Some(ret) => {
                                    tc.perform_microtask_checkpoint();
                                    if ret.is_false() {
                                        Err("rejected by WS handler".to_string())
                                    } else {
                                        Ok(())
                                    }
                                }
                            }
                        }
                        None => Err("no __hw_ws_dispatch handler registered".to_string()),
                    }
                };
                let _ = reply.send(res);
            }
            Command::WsMessage {
                conn_id,
                is_binary,
                data,
                reply,
            } => {
                isolate.cancel_terminate_execution();
                let res = {
                    v8::scope_with_context!(let scope, &mut isolate, &global_context);
                    let global = scope.get_current_context().global(scope);
                    let dk = v8::String::new(scope, "__hw_ws_dispatch").unwrap();
                    match global.get(scope, dk.into()).and_then(|v| v8::Local::<v8::Function>::try_from(v).ok()) {
                        Some(func) => {
                            v8::tc_scope!(let tc, scope);
                            let ev = v8::String::new(tc, "message").unwrap().into();
                            let cid = v8::String::new(tc, &conn_id.to_string()).unwrap().into();
                            let payload: v8::Local<v8::Value> = if is_binary {
                                let bs = v8::ArrayBuffer::new_backing_store_from_vec(data).make_shared();
                                let ab = v8::ArrayBuffer::with_backing_store(tc, &bs);
                                v8::Uint8Array::new(tc, ab, 0, bs.byte_length()).unwrap().into()
                            } else {
                                let s = String::from_utf8_lossy(&data);
                                v8::String::new(tc, &s).unwrap().into()
                            };
                            let args = [ev, cid, payload];
                            let recv = tc.get_current_context().global(tc).into();
                            match func.call(tc, recv, &args) {
                                None => Err(format_tc(tc)),
                                Some(_) => {
                                    tc.perform_microtask_checkpoint();
                                    Ok(())
                                }
                            }
                        }
                        None => Err("no __hw_ws_dispatch handler registered".to_string()),
                    }
                };
                let _ = reply.send(res);
            }
            Command::WsClose {
                conn_id,
                code,
                reason,
            } => {
                isolate.cancel_terminate_execution();
                v8::scope_with_context!(let scope, &mut isolate, &global_context);
                let global = scope.get_current_context().global(scope);
                let dk = v8::String::new(scope, "__hw_ws_dispatch").unwrap();
                if let Some(func) = global
                    .get(scope, dk.into())
                    .and_then(|v| v8::Local::<v8::Function>::try_from(v).ok())
                {
                    v8::tc_scope!(let tc, scope);
                    let ev = v8::String::new(tc, "close").unwrap().into();
                    let cid = v8::String::new(tc, &conn_id.to_string()).unwrap().into();
                    let ccode = v8::Integer::new(tc, code as i32).into();
                    let rs = v8::String::new(tc, reason.as_deref().unwrap_or("")).unwrap().into();
                    let args = [ev, cid, ccode, rs];
                    let recv = tc.get_current_context().global(tc).into();
                    let _ = func.call(tc, recv, &args);
                    tc.perform_microtask_checkpoint();
                }
            }
            Command::Exec { req, reply } => {
                isolate.cancel_terminate_execution();
                stream_slot.set(req.stream);
                let res = {
                    v8::scope_with_context!(let scope, &mut isolate, &global_context);
                    let mut mod_exports: Option<v8::Local<v8::Value>> = None;

                    if let Some(mp) = &req.module_path {
                        if !mp.is_empty() {
                            if let Some(cached) = module_cache.get(mp) {
                                mod_exports = Some(v8::Local::new(scope, cached));
                            } else {
                                let full = resolve_module_path(&site_root, mp);
                                if full.exists() {
                                    match load_module_exports(scope, &full) {
                                        Ok(exp) => {
                                            let g = v8::Global::new(scope, exp);
                                            module_cache.insert(mp.clone(), g);
                                            mod_exports = Some(exp);
                                        }
                                        Err(e) => {
                                            let _ = reply.send(ExecResult::Error(e));
                                            continue;
                                        }
                                    }
                                }
                            }
                        }
                    }

                    let handler = match pick_handler(scope, mod_exports, &req) {
                        Some(f) => f,
                        None => {
                            let _ = reply.send(ExecResult::Declined);
                            continue;
                        }
                    };

                    let js_req = build_js_request(scope, &req);
                    let exec_res = {
                        v8::tc_scope!(let tc, scope);
                        let recv = tc.get_current_context().global(tc).into();
                        let args = [js_req.into()];
                        match handler.call(tc, recv, &args) {
                            None => ExecResult::Error(format_tc(tc)),
                            Some(mut ret) => {
                                tc.perform_microtask_checkpoint();
                                if stream_slot.was_started() {
                                    ExecResult::Streamed
                                } else if let Ok(p) = v8::Local::<v8::Promise>::try_from(ret) {
                                    match p.state() {
                                        v8::PromiseState::Fulfilled => {
                                            ret = p.result(tc);
                                            js_val_to_response(tc, ret, req.mode)
                                        }
                                        v8::PromiseState::Rejected => {
                                            let err_v = p.result(tc);
                                            ExecResult::Error(err_v.to_rust_string_lossy(tc))
                                        }
                                        v8::PromiseState::Pending => ExecResult::Error(
                                            "handler returned an unresolved Promise".to_string(),
                                        ),
                                    }
                                } else {
                                    js_val_to_response(tc, ret, req.mode)
                                }
                            }
                        }
                    };
                    exec_res
                };
                stream_slot.set(None);
                let _ = reply.send(res);
            }
        }
    }

    // Drop persistent handles before isolate drops on this thread.
    drop(module_cache);
    drop(global_context);
}
