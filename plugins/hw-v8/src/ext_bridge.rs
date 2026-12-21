//! Extension JS backend (`hw_ext_js_backend_v1`) executing MV3 service workers
//! and MV2 background scripts inside per-extension dedicated-thread V8 isolates.
//!
//! Matches the exact C11 ABI in `include/holywisp/ext_runtime.h`. When loaded
//! into a host binary that exports `hw_ext_*` symbols, `dlsym(RTLD_DEFAULT, ...)`
//! binds storage, DNR, alarm, and resource calls to the C11 registry. When run
//! standalone (such as under `cargo test`), an in-memory Rust store backs every
//! callback.
//!
//! Calls back into `hw_ext_registry` during `init_ext`, `on_alarm` and
//! `on_before_request`: `ext_runtime.c` unlocks `reg->rwlock` before it invokes
//! any of the three, so a host call from inside a JS callback is safe. The
//! registry pointer is exposed for the duration of each callback window
//! (`active_reg`), so a `chrome.storage.managed` read sees host-seeded policy
//! instead of an empty local mirror.

use crate::abi::{c_buf_to_str, copy_str_to_buf, cstr_to_str, write_c_err};
use libc::{c_char, c_int, c_void, size_t};
use std::cell::RefCell;
use std::collections::{BTreeMap, HashMap};
use std::ffi::CString;
use std::path::{Component, Path};
use std::ptr;
use std::rc::Rc;
use std::sync::mpsc::{self, Sender};
use std::sync::{Once, OnceLock};
use std::thread::{self, JoinHandle};

pub const HW_EXT_ID_LEN: usize = 32;
pub const HW_EXT_MAX_NAME: usize = 128;
pub const HW_EXT_MAX_VERSION: usize = 64;
pub const HW_EXT_MAX_PATH: usize = 512;
pub const HW_EXT_MAX_SCRIPTS: usize = 16;
pub const HW_EXT_MAX_RULE_FILES: usize = 16;
pub const HW_EXT_MAX_PERMS: usize = 64;
pub const HW_EXT_MAX_PERM_LEN: usize = 128;
pub const HW_EXT_MAX_RULE_DOMAINS: usize = 16;
pub const HW_EXT_MAX_DOMAIN_LEN: usize = 128;
pub const HW_EXT_MAX_FILTER_LEN: usize = 256;
pub const HW_EXT_MAX_REDIRECT_LEN: usize = 512;
pub const HW_EXT_MAX_ALARM_NAME: usize = 128;

const HW_EXT_MAX_RESOURCE_BYTES: usize = 16 * 1024 * 1024;
const HW_EXT_STORAGE_INIT_CAP: usize = 64 * 1024;
const HW_EXT_STORAGE_MAX_CAP: usize = 1024 * 1024;

static EXT_V8_INIT: Once = Once::new();
static SHIMS_JS: &str = include_str!("shims.js");
static EXT_SHIMS_JS: &str = include_str!("ext_shims.js");
static EXT_BACKEND_NAME: &[u8] = b"hw-v8-ext\0";

/// Ensure V8 platform initialization runs exactly once through `runtime.rs`'s
/// shared `V8_INIT` `Once`, preventing double-init if both
/// `hw_js_runtime_v1_entry` and `hw_ext_js_backend_v1` are active in one process.
fn ensure_v8_init() -> Result<(), String> {
    let mut init_err: Option<String> = None;
    EXT_V8_INIT.call_once(|| {
        if let Err(e) = crate::runtime::create_heap_snapshot(None) {
            init_err = Some(e);
        }
    });
    match init_err {
        Some(e) => Err(e),
        None => Ok(()),
    }
}

#[repr(C)]
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum HwExtDnrActionType {
    None = 0,
    Allow = 1,
    AllowAllRequests = 2,
    Block = 3,
    UpgradeScheme = 4,
    Redirect = 5,
    ModifyHeaders = 6,
}

#[repr(C)]
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum HwExtStorageArea {
    Local = 0,
    Sync = 1,
    Session = 2,
    Managed = 3,
}

impl HwExtStorageArea {
    fn from_i32(v: i32) -> Option<Self> {
        match v {
            0 => Some(Self::Local),
            1 => Some(Self::Sync),
            2 => Some(Self::Session),
            3 => Some(Self::Managed),
            _ => None,
        }
    }

    fn idx(self) -> usize {
        self as usize
    }
}

#[repr(C)]
pub struct HwExtRegistry {
    _private: [u8; 0],
}

#[repr(C)]
pub struct HwExtManifest {
    pub id: [c_char; HW_EXT_ID_LEN + 1],
    pub manifest_version: c_int,
    pub name: [c_char; HW_EXT_MAX_NAME],
    pub version: [c_char; HW_EXT_MAX_VERSION],
    pub root_dir: [c_char; HW_EXT_MAX_PATH],
    pub service_worker: [c_char; HW_EXT_MAX_PATH],
    pub bg_page: [c_char; HW_EXT_MAX_PATH],
    pub bg_scripts: [[c_char; HW_EXT_MAX_PATH]; HW_EXT_MAX_SCRIPTS],
    pub bg_script_count: size_t,
    pub dnr_rule_files: [[c_char; HW_EXT_MAX_PATH]; HW_EXT_MAX_RULE_FILES],
    pub dnr_rule_file_count: size_t,
    pub permissions: [[c_char; HW_EXT_MAX_PERM_LEN]; HW_EXT_MAX_PERMS],
    pub permission_count: size_t,
    pub host_permissions: [[c_char; HW_EXT_MAX_PERM_LEN]; HW_EXT_MAX_PERMS],
    pub host_permission_count: size_t,
}

#[repr(C)]
#[derive(Copy, Clone)]
pub struct HwExtDnrRule {
    pub id: i32,
    pub priority: i32,
    pub action: HwExtDnrActionType,
    pub is_case_sensitive: c_int,
    pub url_filter: [c_char; HW_EXT_MAX_FILTER_LEN],
    pub regex_filter: [c_char; HW_EXT_MAX_FILTER_LEN],
    pub redirect_url: [c_char; HW_EXT_MAX_REDIRECT_LEN],
    pub request_domains: [[c_char; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
    pub request_domain_count: size_t,
    pub excluded_request_domains: [[c_char; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
    pub excluded_request_domain_count: size_t,
    pub initiator_domains: [[c_char; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
    pub initiator_domain_count: size_t,
    pub excluded_initiator_domains: [[c_char; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
    pub excluded_initiator_domain_count: size_t,
    pub request_methods_mask: u32,
    pub resource_types_mask: u32,
    pub excluded_resource_types_mask: u32,
    pub is_dynamic: c_int,
    pub is_session: c_int,
}

impl Default for HwExtDnrRule {
    fn default() -> Self {
        Self {
            id: 0,
            priority: 1,
            action: HwExtDnrActionType::None,
            is_case_sensitive: 0,
            url_filter: [0; HW_EXT_MAX_FILTER_LEN],
            regex_filter: [0; HW_EXT_MAX_FILTER_LEN],
            redirect_url: [0; HW_EXT_MAX_REDIRECT_LEN],
            request_domains: [[0; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
            request_domain_count: 0,
            excluded_request_domains: [[0; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
            excluded_request_domain_count: 0,
            initiator_domains: [[0; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
            initiator_domain_count: 0,
            excluded_initiator_domains: [[0; HW_EXT_MAX_DOMAIN_LEN]; HW_EXT_MAX_RULE_DOMAINS],
            excluded_initiator_domain_count: 0,
            request_methods_mask: 0,
            resource_types_mask: 0,
            excluded_resource_types_mask: 0,
            is_dynamic: 1,
            is_session: 0,
        }
    }
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct HwExtAlarm {
    pub name: [c_char; HW_EXT_MAX_ALARM_NAME],
    pub scheduled_time_ms: u64,
    pub period_minutes: f64,
}

#[repr(C)]
pub struct HwExtJsBackend {
    pub name: *const c_char,
    pub init_ext: Option<
        unsafe extern "C" fn(
            reg: *mut HwExtRegistry,
            manifest: *const HwExtManifest,
            backend_ud: *mut c_void,
            err: *mut c_char,
            err_cap: size_t,
        ) -> *mut c_void,
    >,
    pub destroy_ext:
        Option<unsafe extern "C" fn(ext_js_ctx: *mut c_void, backend_ud: *mut c_void)>,
    pub on_alarm: Option<
        unsafe extern "C" fn(
            ext_js_ctx: *mut c_void,
            alarm: *const HwExtAlarm,
            backend_ud: *mut c_void,
        ) -> c_int,
    >,
    pub on_before_request: Option<
        unsafe extern "C" fn(
            ext_js_ctx: *mut c_void,
            url: *const c_char,
            resource_type: u32,
            action_out: *mut HwExtDnrActionType,
            redirect_out: *mut c_char,
            redirect_cap: size_t,
            backend_ud: *mut c_void,
        ) -> c_int,
    >,
    pub backend_ud: *mut c_void,
}

unsafe impl Sync for HwExtJsBackend {}

// ---- Optional host C11 symbol resolution via dlsym -------------------------

type HostStorageGetFn = unsafe extern "C" fn(
    reg: *const HwExtRegistry,
    ext_id: *const c_char,
    area: HwExtStorageArea,
    key: *const c_char,
    out: *mut c_char,
    cap: size_t,
) -> c_int;

type HostStorageGetAllJsonFn = unsafe extern "C" fn(
    reg: *const HwExtRegistry,
    ext_id: *const c_char,
    area: HwExtStorageArea,
    out: *mut c_char,
    cap: size_t,
) -> c_int;

type HostStorageSetFn = unsafe extern "C" fn(
    reg: *mut HwExtRegistry,
    ext_id: *const c_char,
    area: HwExtStorageArea,
    key: *const c_char,
    value_json: *const c_char,
) -> c_int;

type HostStorageRemoveFn = unsafe extern "C" fn(
    reg: *mut HwExtRegistry,
    ext_id: *const c_char,
    area: HwExtStorageArea,
    key: *const c_char,
) -> c_int;

type HostStorageClearFn = unsafe extern "C" fn(
    reg: *mut HwExtRegistry,
    ext_id: *const c_char,
    area: HwExtStorageArea,
) -> c_int;

type HostDnrAddRuleFn = unsafe extern "C" fn(
    reg: *mut HwExtRegistry,
    ext_id: *const c_char,
    rule: *const HwExtDnrRule,
    err: *mut c_char,
    err_cap: size_t,
) -> c_int;

type HostDnrRemoveRuleFn = unsafe extern "C" fn(
    reg: *mut HwExtRegistry,
    ext_id: *const c_char,
    rule_id: i32,
) -> c_int;

type HostAlarmsCreateFn = unsafe extern "C" fn(
    reg: *mut HwExtRegistry,
    ext_id: *const c_char,
    name: *const c_char,
    delay_minutes: f64,
    period_minutes: f64,
) -> c_int;

type HostAlarmsClearFn = unsafe extern "C" fn(
    reg: *mut HwExtRegistry,
    ext_id: *const c_char,
    name: *const c_char,
) -> c_int;

type HostReadResourceFn = unsafe extern "C" fn(
    reg: *const HwExtRegistry,
    ext_id: *const c_char,
    rel_path: *const c_char,
    data_out: *mut *mut u8,
    len_out: *mut size_t,
) -> c_int;

#[derive(Copy, Clone)]
struct HwExtHostFns {
    storage_get: Option<HostStorageGetFn>,
    storage_get_all_json: Option<HostStorageGetAllJsonFn>,
    storage_set: Option<HostStorageSetFn>,
    storage_remove: Option<HostStorageRemoveFn>,
    storage_clear: Option<HostStorageClearFn>,
    dnr_add_dynamic_rule: Option<HostDnrAddRuleFn>,
    dnr_remove_dynamic_rule: Option<HostDnrRemoveRuleFn>,
    alarms_create: Option<HostAlarmsCreateFn>,
    alarms_clear: Option<HostAlarmsClearFn>,
    read_resource: Option<HostReadResourceFn>,
}

unsafe impl Send for HwExtHostFns {}
unsafe impl Sync for HwExtHostFns {}

impl HwExtHostFns {
    fn resolve() -> Self {
        unsafe fn sym<T: Copy>(name: &str) -> Option<T> {
            let cname = CString::new(name).ok()?;
            let ptr = libc::dlsym(libc::RTLD_DEFAULT, cname.as_ptr());
            if ptr.is_null() {
                None
            } else {
                Some(std::mem::transmute_copy::<*mut c_void, T>(&ptr))
            }
        }
        unsafe {
            Self {
                storage_get: sym("hw_ext_storage_get"),
                storage_get_all_json: sym("hw_ext_storage_get_all_json"),
                storage_set: sym("hw_ext_storage_set"),
                storage_remove: sym("hw_ext_storage_remove"),
                storage_clear: sym("hw_ext_storage_clear"),
                dnr_add_dynamic_rule: sym("hw_ext_dnr_add_dynamic_rule"),
                dnr_remove_dynamic_rule: sym("hw_ext_dnr_remove_dynamic_rule"),
                alarms_create: sym("hw_ext_alarms_create"),
                alarms_clear: sym("hw_ext_alarms_clear"),
                read_resource: sym("hw_ext_read_resource"),
            }
        }
    }

    fn get() -> Self {
        static HOST_FNS: OnceLock<HwExtHostFns> = OnceLock::new();
        *HOST_FNS.get_or_init(Self::resolve)
    }

    fn has_any(&self) -> bool {
        self.storage_get.is_some()
            || self.storage_set.is_some()
            || self.dnr_add_dynamic_rule.is_some()
            || self.alarms_create.is_some()
            || self.read_resource.is_some()
    }
}

// ---- Owned manifest & local mirror state -----------------------------------

#[derive(Clone, Debug)]
struct OwnedManifest {
    id: String,
    manifest_version: i32,
    name: String,
    version: String,
    root_dir: String,
    service_worker: String,
    bg_page: String,
    bg_scripts: Vec<String>,
    permissions: Vec<String>,
    host_permissions: Vec<String>,
}

impl OwnedManifest {
    unsafe fn from_raw(m: &HwExtManifest) -> Self {
        let mut bg_scripts = Vec::new();
        let bg_count = m.bg_script_count.min(HW_EXT_MAX_SCRIPTS);
        for i in 0..bg_count {
            let s = c_buf_to_str(&m.bg_scripts[i]);
            if !s.is_empty() {
                bg_scripts.push(s.to_string());
            }
        }
        let mut permissions = Vec::new();
        let perm_count = m.permission_count.min(HW_EXT_MAX_PERMS);
        for i in 0..perm_count {
            let s = c_buf_to_str(&m.permissions[i]);
            if !s.is_empty() {
                permissions.push(s.to_string());
            }
        }
        let mut host_permissions = Vec::new();
        let hperm_count = m.host_permission_count.min(HW_EXT_MAX_PERMS);
        for i in 0..hperm_count {
            let s = c_buf_to_str(&m.host_permissions[i]);
            if !s.is_empty() {
                host_permissions.push(s.to_string());
            }
        }
        Self {
            id: c_buf_to_str(&m.id).to_string(),
            manifest_version: m.manifest_version,
            name: c_buf_to_str(&m.name).to_string(),
            version: c_buf_to_str(&m.version).to_string(),
            root_dir: c_buf_to_str(&m.root_dir).to_string(),
            service_worker: c_buf_to_str(&m.service_worker).to_string(),
            bg_page: c_buf_to_str(&m.bg_page).to_string(),
            bg_scripts,
            permissions,
            host_permissions,
        }
    }

    fn background_path(&self) -> &str {
        if self.manifest_version == 3 && !self.service_worker.is_empty() {
            &self.service_worker
        } else if let Some(first) = self.bg_scripts.first() {
            first.as_str()
        } else if !self.bg_page.is_empty() {
            &self.bg_page
        } else {
            "background.js"
        }
    }

    fn to_init_config_json(&self) -> serde_json::Value {
        let mut bg = serde_json::Map::new();
        if !self.service_worker.is_empty() {
            bg.insert(
                "service_worker".to_string(),
                serde_json::Value::String(self.service_worker.clone()),
            );
        }
        if !self.bg_page.is_empty() {
            bg.insert(
                "page".to_string(),
                serde_json::Value::String(self.bg_page.clone()),
            );
        }
        if !self.bg_scripts.is_empty() {
            bg.insert(
                "scripts".to_string(),
                serde_json::Value::Array(
                    self.bg_scripts
                        .iter()
                        .cloned()
                        .map(serde_json::Value::String)
                        .collect(),
                ),
            );
        }
        let manifest_json = serde_json::json!({
            "manifest_version": self.manifest_version,
            "name": self.name,
            "version": self.version,
            "background": bg,
            "permissions": self.permissions,
            "host_permissions": self.host_permissions,
        });
        serde_json::json!({
            "id": self.id,
            "manifest": manifest_json,
            "backgroundPath": self.background_path(),
            "nowMs": 0,
        })
    }
}

enum PendingHostOp {
    StorageSet {
        area: HwExtStorageArea,
        key: String,
        value_json: String,
    },
    StorageRemove {
        area: HwExtStorageArea,
        key: String,
    },
    StorageClear {
        area: HwExtStorageArea,
    },
    DnrAdd(HwExtDnrRule),
    DnrRemove(i32),
    AlarmCreate {
        name: String,
        delay_minutes: f64,
        period_minutes: f64,
    },
    AlarmClear {
        name: String,
    },
}

struct ExtHostState {
    host: HwExtHostFns,
    /// Only non-zero during synchronous calls where `ext_runtime.c` does not hold `reg->mu`.
    active_reg: usize,
    ext_id: String,
    ext_id_c: CString,
    root_dir: String,
    local_store: [BTreeMap<String, String>; 4],
    local_dnr: BTreeMap<i32, HwExtDnrRule>,
    local_alarms: BTreeMap<String, (f64, f64)>,
    pending_ops: Vec<PendingHostOp>,
    webrequest_blocking_count: usize,
    webrequest_total_count: usize,
    module_by_path: HashMap<String, v8::Global<v8::Module>>,
    module_path_by_hash: HashMap<i32, Vec<(v8::Global<v8::Module>, String)>>,
}

type SharedHostState = Rc<RefCell<ExtHostState>>;

impl ExtHostState {
    fn new(ext_id: &str, root_dir: &str) -> Self {
        Self {
            host: HwExtHostFns::get(),
            active_reg: 0,
            ext_id: ext_id.to_string(),
            ext_id_c: CString::new(ext_id).unwrap_or_else(|_| CString::new("").unwrap()),
            root_dir: root_dir.to_string(),
            local_store: Default::default(),
            local_dnr: BTreeMap::new(),
            local_alarms: BTreeMap::new(),
            pending_ops: Vec::new(),
            webrequest_blocking_count: 0,
            webrequest_total_count: 0,
            module_by_path: HashMap::new(),
            module_path_by_hash: HashMap::new(),
        }
    }

    fn clear_modules(&mut self) {
        self.module_by_path.clear();
        self.module_path_by_hash.clear();
    }

    fn register_module(
        &mut self,
        rel_path: String,
        identity_hash: i32,
        module_a: v8::Global<v8::Module>,
        module_b: v8::Global<v8::Module>,
    ) {
        self.module_by_path.insert(rel_path.clone(), module_a);
        self.module_path_by_hash
            .entry(identity_hash)
            .or_default()
            .push((module_b, rel_path));
    }

    fn find_module_path<'s, 'i>(
        &self,
        scope: &v8::PinScope<'s, 'i>,
        module: v8::Local<'s, v8::Module>,
    ) -> Option<String> {
        let hash = module.get_identity_hash().get();
        let bucket = self.module_path_by_hash.get(&hash)?;
        for (g, path) in bucket {
            if v8::Local::new(scope, g) == module {
                return Some(path.clone());
            }
        }
        None
    }

    fn live_reg(&self) -> Option<*mut HwExtRegistry> {
        if self.active_reg != 0 && self.host.has_any() {
            Some(self.active_reg as *mut HwExtRegistry)
        } else {
            None
        }
    }

    fn flush_pending(&mut self) {
        let reg = match self.live_reg() {
            Some(r) => r,
            None => return,
        };
        let ops = std::mem::take(&mut self.pending_ops);
        for op in ops {
            match op {
                PendingHostOp::StorageSet {
                    area,
                    key,
                    value_json,
                } => {
                    if let (Some(f), Ok(ck), Ok(cv)) = (
                        self.host.storage_set,
                        CString::new(key),
                        CString::new(value_json),
                    ) {
                        unsafe {
                            let _ = f(reg, self.ext_id_c.as_ptr(), area, ck.as_ptr(), cv.as_ptr());
                        }
                    }
                }
                PendingHostOp::StorageRemove { area, key } => {
                    if let (Some(f), Ok(ck)) = (self.host.storage_remove, CString::new(key)) {
                        unsafe {
                            let _ = f(reg, self.ext_id_c.as_ptr(), area, ck.as_ptr());
                        }
                    }
                }
                PendingHostOp::StorageClear { area } => {
                    if let Some(f) = self.host.storage_clear {
                        unsafe {
                            let _ = f(reg, self.ext_id_c.as_ptr(), area);
                        }
                    }
                }
                PendingHostOp::DnrAdd(rule) => {
                    if let Some(f) = self.host.dnr_add_dynamic_rule {
                        let mut err = [0 as c_char; 256];
                        unsafe {
                            let _ = f(
                                reg,
                                self.ext_id_c.as_ptr(),
                                &rule,
                                err.as_mut_ptr(),
                                err.len(),
                            );
                        }
                    }
                }
                PendingHostOp::DnrRemove(rule_id) => {
                    if let Some(f) = self.host.dnr_remove_dynamic_rule {
                        unsafe {
                            let _ = f(reg, self.ext_id_c.as_ptr(), rule_id);
                        }
                    }
                }
                PendingHostOp::AlarmCreate {
                    name,
                    delay_minutes,
                    period_minutes,
                } => {
                    if let (Some(f), Ok(cn)) = (self.host.alarms_create, CString::new(name)) {
                        unsafe {
                            let _ = f(
                                reg,
                                self.ext_id_c.as_ptr(),
                                cn.as_ptr(),
                                delay_minutes,
                                period_minutes,
                            );
                        }
                    }
                }
                PendingHostOp::AlarmClear { name } => {
                    if let (Some(f), Ok(cn)) = (self.host.alarms_clear, CString::new(name)) {
                        unsafe {
                            let _ = f(reg, self.ext_id_c.as_ptr(), cn.as_ptr());
                        }
                    }
                }
            }
        }
    }

    fn storage_get(&mut self, area: HwExtStorageArea, key: &str) -> Option<String> {
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.storage_get) {
            if let Ok(ck) = CString::new(key) {
                let mut cap = HW_EXT_STORAGE_INIT_CAP;
                loop {
                    let mut buf = vec![0 as c_char; cap];
                    let rc = unsafe {
                        f(
                            reg,
                            self.ext_id_c.as_ptr(),
                            area,
                            ck.as_ptr(),
                            buf.as_mut_ptr(),
                            buf.len(),
                        )
                    };
                    if rc == 1 {
                        let s = unsafe { c_buf_to_str(&buf) }.to_string();
                        self.local_store[area.idx()].insert(key.to_string(), s.clone());
                        return Some(s);
                    }
                    if rc == 0 {
                        self.local_store[area.idx()].remove(key);
                        return None;
                    }
                    if cap >= HW_EXT_STORAGE_MAX_CAP {
                        break;
                    }
                    cap *= 4;
                }
            }
        }
        self.local_store[area.idx()].get(key).cloned()
    }

    fn storage_get_all_json(&mut self, area: HwExtStorageArea) -> String {
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.storage_get_all_json) {
            let mut cap = HW_EXT_STORAGE_INIT_CAP;
            loop {
                let mut buf = vec![0 as c_char; cap];
                let rc = unsafe {
                    f(
                        reg,
                        self.ext_id_c.as_ptr(),
                        area,
                        buf.as_mut_ptr(),
                        buf.len(),
                    )
                };
                if rc == 1 {
                    let s = unsafe { c_buf_to_str(&buf) }.to_string();
                    if let Ok(serde_json::Value::Object(obj)) = serde_json::from_str::<serde_json::Value>(&s) {
                        for (k, v) in obj {
                            if let Some(vs) = v.as_str() {
                                self.local_store[area.idx()].insert(k, vs.to_string());
                            }
                        }
                    }
                    return s;
                }
                if cap >= HW_EXT_STORAGE_MAX_CAP {
                    break;
                }
                cap *= 4;
            }
        }
        let mut map = serde_json::Map::new();
        for (k, v) in &self.local_store[area.idx()] {
            map.insert(k.clone(), serde_json::Value::String(v.clone()));
        }
        serde_json::Value::Object(map).to_string()
    }

    fn storage_set(&mut self, area: HwExtStorageArea, key: String, value_json: String) -> i32 {
        if area == HwExtStorageArea::Managed || key.is_empty() {
            return -1;
        }
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.storage_set) {
            if let (Ok(ck), Ok(cv)) = (CString::new(key.as_str()), CString::new(value_json.as_str()))
            {
                let rc = unsafe { f(reg, self.ext_id_c.as_ptr(), area, ck.as_ptr(), cv.as_ptr()) };
                if rc < 0 {
                    return rc;
                }
                self.local_store[area.idx()].insert(key, value_json);
                return 0;
            }
            return -1;
        }
        self.local_store[area.idx()].insert(key.clone(), value_json.clone());
        if self.host.storage_set.is_some() {
            self.pending_ops.push(PendingHostOp::StorageSet {
                area,
                key,
                value_json,
            });
        }
        0
    }

    fn storage_remove(&mut self, area: HwExtStorageArea, key: &str) -> i32 {
        if area == HwExtStorageArea::Managed {
            return -1;
        }
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.storage_remove) {
            if let Ok(ck) = CString::new(key) {
                let rc = unsafe { f(reg, self.ext_id_c.as_ptr(), area, ck.as_ptr()) };
                if rc < 0 {
                    return rc;
                }
                self.local_store[area.idx()].remove(key);
                return 0;
            }
            return -1;
        }
        self.local_store[area.idx()].remove(key);
        if self.host.storage_remove.is_some() {
            self.pending_ops.push(PendingHostOp::StorageRemove {
                area,
                key: key.to_string(),
            });
        }
        0
    }

    fn storage_clear(&mut self, area: HwExtStorageArea) -> i32 {
        if area == HwExtStorageArea::Managed {
            return -1;
        }
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.storage_clear) {
            let rc = unsafe { f(reg, self.ext_id_c.as_ptr(), area) };
            if rc < 0 {
                return rc;
            }
            self.local_store[area.idx()].clear();
            return 0;
        }
        self.local_store[area.idx()].clear();
        if self.host.storage_clear.is_some() {
            self.pending_ops.push(PendingHostOp::StorageClear { area });
        }
        0
    }

    fn dnr_add_rule(&mut self, rule: HwExtDnrRule) -> i32 {
        if rule.action == HwExtDnrActionType::None {
            return -1;
        }
        if self.local_dnr.contains_key(&rule.id) {
            return -1;
        }
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.dnr_add_dynamic_rule) {
            let mut err = [0 as c_char; 256];
            let rc = unsafe {
                f(
                    reg,
                    self.ext_id_c.as_ptr(),
                    &rule,
                    err.as_mut_ptr(),
                    err.len(),
                )
            };
            if rc < 0 {
                return rc;
            }
            self.local_dnr.insert(rule.id, rule);
            return 0;
        }
        self.local_dnr.insert(rule.id, rule);
        if self.host.dnr_add_dynamic_rule.is_some() {
            self.pending_ops.push(PendingHostOp::DnrAdd(rule));
        }
        0
    }

    fn dnr_remove_rule(&mut self, rule_id: i32) -> i32 {
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.dnr_remove_dynamic_rule) {
            let rc = unsafe { f(reg, self.ext_id_c.as_ptr(), rule_id) };
            self.local_dnr.remove(&rule_id);
            return rc;
        }
        self.local_dnr.remove(&rule_id);
        if self.host.dnr_remove_dynamic_rule.is_some() {
            self.pending_ops.push(PendingHostOp::DnrRemove(rule_id));
        }
        0
    }

    fn alarms_create(&mut self, name: String, delay_minutes: f64, period_minutes: f64) -> i32 {
        if name.len() >= HW_EXT_MAX_ALARM_NAME {
            return -1;
        }
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.alarms_create) {
            if let Ok(cn) = CString::new(name.as_str()) {
                let rc = unsafe {
                    f(
                        reg,
                        self.ext_id_c.as_ptr(),
                        cn.as_ptr(),
                        delay_minutes,
                        period_minutes,
                    )
                };
                if rc < 0 {
                    return rc;
                }
                self.local_alarms
                    .insert(name, (delay_minutes, period_minutes));
                return 0;
            }
            return -1;
        }
        self.local_alarms
            .insert(name.clone(), (delay_minutes, period_minutes));
        if self.host.alarms_create.is_some() {
            self.pending_ops.push(PendingHostOp::AlarmCreate {
                name,
                delay_minutes,
                period_minutes,
            });
        }
        0
    }

    fn alarms_clear(&mut self, name: &str) -> i32 {
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.alarms_clear) {
            if let Ok(cn) = CString::new(name) {
                let rc = unsafe { f(reg, self.ext_id_c.as_ptr(), cn.as_ptr()) };
                self.local_alarms.remove(name);
                return rc;
            }
            return -1;
        }
        let existed = self.local_alarms.remove(name).is_some();
        if self.host.alarms_clear.is_some() {
            self.pending_ops.push(PendingHostOp::AlarmClear {
                name: name.to_string(),
            });
        }
        if existed {
            1
        } else {
            0
        }
    }

    fn read_resource(&self, rel_path: &str) -> Option<Vec<u8>> {
        if !is_safe_rel_path(rel_path) {
            return None;
        }
        if let (Some(reg), Some(f)) = (self.live_reg(), self.host.read_resource) {
            if let Ok(cr) = CString::new(rel_path) {
                let mut data_ptr: *mut u8 = ptr::null_mut();
                let mut len: size_t = 0;
                let rc = unsafe {
                    f(
                        reg,
                        self.ext_id_c.as_ptr(),
                        cr.as_ptr(),
                        &mut data_ptr,
                        &mut len,
                    )
                };
                if rc == 0 && !data_ptr.is_null() {
                    let bytes = unsafe { std::slice::from_raw_parts(data_ptr, len).to_vec() };
                    unsafe { libc::free(data_ptr as *mut c_void) };
                    return Some(bytes);
                }
                return None;
            }
        }
        read_resource_from_dir(&self.root_dir, rel_path)
    }
}

fn is_safe_rel_path(rel: &str) -> bool {
    if rel.is_empty() || rel.starts_with('/') || rel.contains('\\') || rel.contains('\0') {
        return false;
    }
    for comp in Path::new(rel).components() {
        match comp {
            Component::ParentDir | Component::RootDir | Component::Prefix(_) => return false,
            _ => {}
        }
    }
    true
}

fn read_resource_from_dir(root_dir: &str, rel_path: &str) -> Option<Vec<u8>> {
    if root_dir.is_empty() || !is_safe_rel_path(rel_path) {
        return None;
    }
    let root = std::fs::canonicalize(root_dir).ok()?;
    let joined = root.join(rel_path);
    let canon = std::fs::canonicalize(&joined).ok()?;
    if !canon.starts_with(&root) {
        return None;
    }
    let meta = std::fs::metadata(&canon).ok()?;
    if !meta.is_file() || meta.len() as usize > HW_EXT_MAX_RESOURCE_BYTES {
        return None;
    }
    std::fs::read(&canon).ok()
}

pub fn resource_type_to_str(mask: u32) -> &'static str {
    if mask & (1u32 << 0) != 0 {
        "main_frame"
    } else if mask & (1u32 << 1) != 0 {
        "sub_frame"
    } else if mask & (1u32 << 2) != 0 {
        "stylesheet"
    } else if mask & (1u32 << 3) != 0 {
        "script"
    } else if mask & (1u32 << 4) != 0 {
        "image"
    } else if mask & (1u32 << 5) != 0 {
        "font"
    } else if mask & (1u32 << 6) != 0 {
        "object"
    } else if mask & (1u32 << 7) != 0 {
        "xmlhttprequest"
    } else if mask & (1u32 << 8) != 0 {
        "ping"
    } else if mask & (1u32 << 9) != 0 {
        "csp_report"
    } else if mask & (1u32 << 10) != 0 {
        "media"
    } else if mask & (1u32 << 11) != 0 {
        "websocket"
    } else {
        "other"
    }
}

fn resource_type_from_str(name: &str) -> u32 {
    match name {
        "main_frame" => 1u32 << 0,
        "sub_frame" => 1u32 << 1,
        "stylesheet" => 1u32 << 2,
        "script" => 1u32 << 3,
        "image" => 1u32 << 4,
        "font" => 1u32 << 5,
        "object" => 1u32 << 6,
        "xmlhttprequest" => 1u32 << 7,
        "ping" => 1u32 << 8,
        "csp_report" => 1u32 << 9,
        "media" => 1u32 << 10,
        "websocket" => 1u32 << 11,
        "other" => 1u32 << 12,
        _ => 0,
    }
}

fn request_method_from_str(name: &str) -> u32 {
    match name.to_ascii_lowercase().as_str() {
        "get" => 1u32 << 0,
        "post" => 1u32 << 1,
        "put" => 1u32 << 2,
        "delete" => 1u32 << 3,
        "head" => 1u32 << 4,
        "options" => 1u32 << 5,
        "patch" => 1u32 << 6,
        _ => 0,
    }
}

fn parse_dnr_action(s: &str) -> HwExtDnrActionType {
    match s {
        "allow" => HwExtDnrActionType::Allow,
        "allowAllRequests" => HwExtDnrActionType::AllowAllRequests,
        "block" => HwExtDnrActionType::Block,
        "upgradeScheme" => HwExtDnrActionType::UpgradeScheme,
        "redirect" => HwExtDnrActionType::Redirect,
        "modifyHeaders" => HwExtDnrActionType::ModifyHeaders,
        _ => HwExtDnrActionType::None,
    }
}

fn parse_dnr_rule_json(raw: &str) -> Result<HwExtDnrRule, String> {
    let val: serde_json::Value =
        serde_json::from_str(raw).map_err(|e| format!("invalid DNR rule JSON: {}", e))?;
    let obj = val
        .as_object()
        .ok_or_else(|| "DNR rule must be a JSON object".to_string())?;
    let mut rule = HwExtDnrRule::default();
    rule.id = obj
        .get("id")
        .and_then(|v| v.as_i64())
        .ok_or_else(|| "DNR rule missing numeric id".to_string())? as i32;
    if let Some(p) = obj.get("priority").and_then(|v| v.as_i64()) {
        if p >= 1 {
            rule.priority = p as i32;
        }
    }
    if let Some(act) = obj.get("action").and_then(|v| v.as_object()) {
        if let Some(t) = act.get("type").and_then(|v| v.as_str()) {
            rule.action = parse_dnr_action(t);
        }
        if let Some(rurl) = act
            .get("redirect")
            .and_then(|v| v.get("url"))
            .and_then(|v| v.as_str())
        {
            copy_str_to_buf(&mut rule.redirect_url, rurl);
        }
    }
    if rule.action == HwExtDnrActionType::None {
        return Err("DNR rule missing valid action.type".to_string());
    }
    if let Some(cond) = obj.get("condition").and_then(|v| v.as_object()) {
        if let Some(uf) = cond.get("urlFilter").and_then(|v| v.as_str()) {
            copy_str_to_buf(&mut rule.url_filter, uf);
        }
        if let Some(rf) = cond.get("regexFilter").and_then(|v| v.as_str()) {
            copy_str_to_buf(&mut rule.regex_filter, rf);
        }
        if let Some(cs) = cond
            .get("isUrlFilterCaseSensitive")
            .and_then(|v| v.as_bool())
        {
            rule.is_case_sensitive = if cs { 1 } else { 0 };
        }
        if let Some(arr) = cond.get("requestDomains").and_then(|v| v.as_array()) {
            for item in arr.iter().take(HW_EXT_MAX_RULE_DOMAINS) {
                if let Some(d) = item.as_str() {
                    copy_str_to_buf(&mut rule.request_domains[rule.request_domain_count], d);
                    rule.request_domain_count += 1;
                }
            }
        }
        if let Some(arr) = cond.get("excludedRequestDomains").and_then(|v| v.as_array()) {
            for item in arr.iter().take(HW_EXT_MAX_RULE_DOMAINS) {
                if let Some(d) = item.as_str() {
                    copy_str_to_buf(
                        &mut rule.excluded_request_domains[rule.excluded_request_domain_count],
                        d,
                    );
                    rule.excluded_request_domain_count += 1;
                }
            }
        }
        if let Some(arr) = cond.get("initiatorDomains").and_then(|v| v.as_array()) {
            for item in arr.iter().take(HW_EXT_MAX_RULE_DOMAINS) {
                if let Some(d) = item.as_str() {
                    copy_str_to_buf(&mut rule.initiator_domains[rule.initiator_domain_count], d);
                    rule.initiator_domain_count += 1;
                }
            }
        }
        if let Some(arr) = cond
            .get("excludedInitiatorDomains")
            .and_then(|v| v.as_array())
        {
            for item in arr.iter().take(HW_EXT_MAX_RULE_DOMAINS) {
                if let Some(d) = item.as_str() {
                    copy_str_to_buf(
                        &mut rule.excluded_initiator_domains[rule.excluded_initiator_domain_count],
                        d,
                    );
                    rule.excluded_initiator_domain_count += 1;
                }
            }
        }
        if let Some(arr) = cond.get("requestMethods").and_then(|v| v.as_array()) {
            let mut mask = 0u32;
            for item in arr {
                if let Some(s) = item.as_str() {
                    mask |= request_method_from_str(s);
                }
            }
            rule.request_methods_mask = mask;
        }
        if let Some(arr) = cond.get("resourceTypes").and_then(|v| v.as_array()) {
            let mut mask = 0u32;
            for item in arr {
                if let Some(s) = item.as_str() {
                    mask |= resource_type_from_str(s);
                }
            }
            rule.resource_types_mask = mask;
        }
        if let Some(arr) = cond.get("excludedResourceTypes").and_then(|v| v.as_array()) {
            let mut mask = 0u32;
            for item in arr {
                if let Some(s) = item.as_str() {
                    mask |= resource_type_from_str(s);
                }
            }
            rule.excluded_resource_types_mask = mask;
        }
    }
    rule.is_dynamic = 1;
    rule.is_session = 0;
    Ok(rule)
}

// ---- V8 native callbacks ---------------------------------------------------

fn get_state<'s, 'i>(scope: &mut v8::PinScope<'s, 'i>) -> Option<SharedHostState> {
    scope.get_slot::<SharedHostState>().cloned()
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

fn cb_ext_log<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    _rv: v8::ReturnValue,
) {
    if std::env::var_os("HW_EXT_CONSOLE").is_some() {
        let level = args.get(0).to_rust_string_lossy(scope);
        let msg = args.get(1).to_rust_string_lossy(scope);
        eprintln!("[hw-ext:{}] {}", level, msg);
    }
}

fn cb_ext_storage_get<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::undefined(scope).into());
            return;
        }
    };
    let area = match args.get(0).int32_value(scope).and_then(HwExtStorageArea::from_i32) {
        Some(a) => a,
        None => {
            rv.set(v8::undefined(scope).into());
            return;
        }
    };
    let key_arg = args.get(1);
    if key_arg.is_null_or_undefined() {
        let json = state.borrow_mut().storage_get_all_json(area);
        rv.set(v8::String::new(scope, &json).unwrap().into());
        return;
    }
    let key = key_arg.to_rust_string_lossy(scope);
    let found = state.borrow_mut().storage_get(area, &key);
    match found {
        Some(val) => rv.set(v8::String::new(scope, &val).unwrap().into()),
        None => rv.set(v8::undefined(scope).into()),
    }
}

fn cb_ext_storage_set<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let area = match args.get(0).int32_value(scope).and_then(HwExtStorageArea::from_i32) {
        Some(a) => a,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let key = args.get(1).to_rust_string_lossy(scope);
    let val_json = args.get(2).to_rust_string_lossy(scope);
    let rc = state.borrow_mut().storage_set(area, key, val_json);
    rv.set(v8::Integer::new(scope, rc).into());
}

fn cb_ext_storage_remove<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let area = match args.get(0).int32_value(scope).and_then(HwExtStorageArea::from_i32) {
        Some(a) => a,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let key = args.get(1).to_rust_string_lossy(scope);
    let rc = state.borrow_mut().storage_remove(area, &key);
    rv.set(v8::Integer::new(scope, rc).into());
}

fn cb_ext_storage_clear<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let area = match args.get(0).int32_value(scope).and_then(HwExtStorageArea::from_i32) {
        Some(a) => a,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let rc = state.borrow_mut().storage_clear(area);
    rv.set(v8::Integer::new(scope, rc).into());
}

fn cb_ext_dnr_add_rule<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let raw = args.get(0).to_rust_string_lossy(scope);
    let rule = match parse_dnr_rule_json(&raw) {
        Ok(r) => r,
        Err(_) => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let rc = state.borrow_mut().dnr_add_rule(rule);
    rv.set(v8::Integer::new(scope, rc).into());
}

fn cb_ext_dnr_remove_rule<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let rule_id = match args.get(0).int32_value(scope) {
        Some(id) => id,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let rc = state.borrow_mut().dnr_remove_rule(rule_id);
    rv.set(v8::Integer::new(scope, rc).into());
}

fn cb_ext_alarms_create<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let name = args.get(0).to_rust_string_lossy(scope);
    let delay = args.get(1).number_value(scope).unwrap_or(0.0);
    let period = args.get(2).number_value(scope).unwrap_or(0.0);
    let rc = state.borrow_mut().alarms_create(name, delay, period);
    rv.set(v8::Integer::new(scope, rc).into());
}

fn cb_ext_alarms_clear<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::Integer::new(scope, -1).into());
            return;
        }
    };
    let name = args.get(0).to_rust_string_lossy(scope);
    let rc = state.borrow_mut().alarms_clear(&name);
    rv.set(v8::Integer::new(scope, rc).into());
}

fn cb_ext_read_resource<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            rv.set(v8::null(scope).into());
            return;
        }
    };
    let rel = args.get(0).to_rust_string_lossy(scope);
    let found = state.borrow().read_resource(&rel);
    match found {
        Some(bytes) => {
            let len = bytes.len();
            let backing =
                v8::ArrayBuffer::new_backing_store_from_boxed_slice(bytes.into_boxed_slice())
                    .make_shared();
            let ab = v8::ArrayBuffer::with_backing_store(scope, &backing);
            let u8arr = v8::Uint8Array::new(scope, ab, 0, len).unwrap();
            rv.set(u8arr.into());
        }
        None => rv.set(v8::null(scope).into()),
    }
}

fn fill_os_random_bytes(out: &mut [u8]) -> Result<(), String> {
    let mut off = 0;
    while off < out.len() {
        let rc = unsafe {
            libc::getrandom(
                out[off..].as_mut_ptr() as *mut c_void,
                out.len() - off,
                0,
            )
        };
        if rc > 0 {
            off += rc as usize;
        } else if rc < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() == std::io::ErrorKind::Interrupted {
                continue;
            }
            return Err(format!("getrandom failed: {}", err));
        } else {
            return Err("getrandom returned 0".to_string());
        }
    }
    Ok(())
}

fn cb_ext_get_random_values<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let val = args.get(0);
    let view = match v8::Local::<v8::ArrayBufferView>::try_from(val) {
        Ok(v) => v,
        Err(_) => {
            let msg = v8::String::new(scope, "getRandomValues expects an ArrayBufferView").unwrap();
            let err = v8::Exception::type_error(scope, msg);
            scope.throw_exception(err);
            return;
        }
    };
    let len = view.byte_length();
    let offset = view.byte_offset();
    if len > 65536 {
        let msg = v8::String::new(
            scope,
            "QuotaExceededError: getRandomValues byteLength exceeds 65536",
        )
        .unwrap();
        let err = v8::Exception::range_error(scope, msg);
        scope.throw_exception(err);
        return;
    }
    if len > 0 {
        let mut tmp = vec![0u8; len];
        if let Err(e) = fill_os_random_bytes(&mut tmp) {
            let msg = v8::String::new(scope, &e).unwrap();
            let err = v8::Exception::error(scope, msg);
            scope.throw_exception(err);
            return;
        }
        if let Some(ab) = view.buffer(scope) {
            let store = ab.get_backing_store();
            for (i, &b) in tmp.iter().enumerate() {
                if offset + i < store.len() {
                    store[offset + i].set(b);
                }
            }
        }
    }
    rv.set(val);
}

fn cb_ext_eval_script<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    mut rv: v8::ReturnValue,
) {
    let source = args.get(0).to_rust_string_lossy(scope);
    let filename = if args.length() > 1 && args.get(1).is_string() {
        args.get(1).to_rust_string_lossy(scope)
    } else {
        "<hw-v8:importScripts>".to_string()
    };
    let code = match v8::String::new(scope, &source) {
        Some(s) => s,
        None => {
            let msg = v8::String::new(scope, "importScripts string allocation failed").unwrap();
            let err = v8::Exception::error(scope, msg);
            scope.throw_exception(err);
            return;
        }
    };
    let name = v8::String::new(scope, &filename).unwrap();
    let origin = v8::ScriptOrigin::new(
        scope,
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
    let script = match v8::Script::compile(scope, code, Some(&origin)) {
        Some(s) => s,
        None => return,
    };
    if let Some(val) = script.run(scope) {
        rv.set(val);
    }
}

fn cb_ext_webrequest_register<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    args: v8::FunctionCallbackArguments<'s>,
    _rv: v8::ReturnValue,
) {
    if let Some(state) = get_state(scope) {
        let blocking = args.get(0).uint32_value(scope).unwrap_or(0) as usize;
        let total = args.get(1).uint32_value(scope).unwrap_or(0) as usize;
        if std::env::var_os("HW_EXT_CONSOLE").is_some() {
            eprintln!("[hw-ext:webrequest] blocking={} total={}", blocking, total);
        }
        let mut st = state.borrow_mut();
        st.webrequest_blocking_count = blocking;
        st.webrequest_total_count = total;
    }
}

fn install_ext_bindings<'s, 'i>(scope: &mut v8::PinScope<'s, 'i>) {
    let global = scope.get_current_context().global(scope);
    set_fn(scope, global, "__hw_log", cb_ext_log);
    set_fn(scope, global, "__hw_ext_storage_get", cb_ext_storage_get);
    set_fn(scope, global, "__hw_ext_storage_set", cb_ext_storage_set);
    set_fn(scope, global, "__hw_ext_storage_remove", cb_ext_storage_remove);
    set_fn(scope, global, "__hw_ext_storage_clear", cb_ext_storage_clear);
    set_fn(scope, global, "__hw_ext_dnr_add_rule", cb_ext_dnr_add_rule);
    set_fn(scope, global, "__hw_ext_dnr_remove_rule", cb_ext_dnr_remove_rule);
    set_fn(scope, global, "__hw_ext_alarms_create", cb_ext_alarms_create);
    set_fn(scope, global, "__hw_ext_alarms_clear", cb_ext_alarms_clear);
    set_fn(scope, global, "__hw_ext_read_resource", cb_ext_read_resource);
    set_fn(
        scope,
        global,
        "__hw_ext_get_random_values",
        cb_ext_get_random_values,
    );
    set_fn(scope, global, "__hw_ext_eval_script", cb_ext_eval_script);
    set_fn(
        scope,
        global,
        "__hw_ext_webrequest_register",
        cb_ext_webrequest_register,
    );
}

// ---- V8 script execution helpers -------------------------------------------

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
    let code =
        v8::String::new(tc, source).ok_or_else(|| "script string allocation failed".to_string())?;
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

fn call_global_fn<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    name: &str,
    args: &[v8::Local<'s, v8::Value>],
) -> Result<v8::Local<'s, v8::Value>, String> {
    let global = scope.get_current_context().global(scope);
    let k = v8::String::new(scope, name).unwrap();
    let fval = global
        .get(scope, k.into())
        .ok_or_else(|| format!("missing global dispatcher {}", name))?;
    let func = v8::Local::<v8::Function>::try_from(fval)
        .map_err(|_| format!("global {} is not a function", name))?;
    v8::tc_scope!(let tc, scope);
    let recv = global.into();
    match func.call(tc, recv, args) {
        Some(v) => {
            tc.perform_microtask_checkpoint();
            Ok(v)
        }
        None => Err(format_tc(tc)),
    }
}

// ---- Worker thread & public handle -----------------------------------------

#[derive(Clone, Debug)]
struct BeforeRequestReply {
    handled: bool,
    action: HwExtDnrActionType,
    redirect_url: String,
}

enum Command {
    OnAlarm {
        name: String,
        scheduled_time_ms: u64,
        period_minutes: f64,
        reg_addr: usize,
        reply: Sender<Result<(), String>>,
    },
    OnBeforeRequest {
        url: String,
        resource_type: u32,
        reg_addr: usize,
        reply: Sender<Result<BeforeRequestReply, String>>,
    },
    #[cfg(test)]
    Eval {
        source: String,
        reply: Sender<Result<String, String>>,
    },
    #[cfg(test)]
    SeedManaged {
        key: String,
        value_json: String,
        reply: Sender<()>,
    },
    #[cfg(test)]
    Inspect {
        reply: Sender<StoreSnapshot>,
    },
    Shutdown,
}

#[cfg(test)]
#[derive(Debug)]
struct StoreSnapshot {
    local: BTreeMap<String, String>,
    managed: BTreeMap<String, String>,
    dnr_ids: Vec<i32>,
    alarm_names: Vec<String>,
    webrequest_blocking_count: usize,
}

pub struct ExtV8Context {
    reg_addr: usize,
    tx: Sender<Command>,
    thread: Option<JoinHandle<()>>,
}

impl ExtV8Context {
    fn new(reg: *mut HwExtRegistry, manifest: OwnedManifest) -> Result<Self, String> {
        ensure_v8_init()?;
        let reg_addr = reg as usize;
        let (tx, rx) = mpsc::channel::<Command>();
        let (ready_tx, ready_rx) = mpsc::channel::<Result<(), String>>();
        let handle = thread::Builder::new()
            .name("hw-v8-ext".to_string())
            .stack_size(8 * 1024 * 1024)
            .spawn(move || {
                ext_thread_main(reg_addr, manifest, rx, ready_tx);
            })
            .map_err(|e| format!("failed to spawn extension V8 thread: {}", e))?;

        match ready_rx.recv() {
            Ok(Ok(())) => Ok(Self {
                reg_addr: reg as usize,
                tx,
                thread: Some(handle),
            }),
            Ok(Err(e)) => {
                let _ = handle.join();
                Err(e)
            }
            Err(_) => {
                let _ = handle.join();
                Err("extension V8 thread exited during initialization".to_string())
            }
        }
    }

    fn dispatch_alarm(&self, alarm: &HwExtAlarm) -> Result<(), String> {
        let name = unsafe { c_buf_to_str(&alarm.name) }.to_string();
        let (reply_tx, reply_rx) = mpsc::channel();
        self.tx
            .send(Command::OnAlarm {
                name,
                scheduled_time_ms: alarm.scheduled_time_ms,
                period_minutes: alarm.period_minutes,
                reg_addr: self.reg_addr,
                reply: reply_tx,
            })
            .map_err(|_| "extension V8 thread is not running".to_string())?;
        reply_rx
            .recv()
            .unwrap_or_else(|_| Err("extension V8 thread terminated".to_string()))
    }

    fn dispatch_before_request(
        &self,
        url: String,
        resource_type: u32,
    ) -> Result<BeforeRequestReply, String> {
        let (reply_tx, reply_rx) = mpsc::channel();
        self.tx
            .send(Command::OnBeforeRequest {
                url,
                resource_type,
                reg_addr: self.reg_addr,
                reply: reply_tx,
            })
            .map_err(|_| "extension V8 thread is not running".to_string())?;
        reply_rx
            .recv()
            .unwrap_or_else(|_| Err("extension V8 thread terminated".to_string()))
    }

    #[cfg(test)]
    fn eval(&self, source: &str) -> Result<String, String> {
        let (reply_tx, reply_rx) = mpsc::channel();
        self.tx
            .send(Command::Eval {
                source: source.to_string(),
                reply: reply_tx,
            })
            .map_err(|_| "extension V8 thread is not running".to_string())?;
        reply_rx
            .recv()
            .unwrap_or_else(|_| Err("extension V8 thread terminated".to_string()))
    }

    #[cfg(test)]
    fn seed_managed(&self, key: &str, value_json: &str) {
        let (reply_tx, reply_rx) = mpsc::channel();
        let _ = self.tx.send(Command::SeedManaged {
            key: key.to_string(),
            value_json: value_json.to_string(),
            reply: reply_tx,
        });
        let _ = reply_rx.recv();
    }

    #[cfg(test)]
    fn inspect(&self) -> StoreSnapshot {
        let (reply_tx, reply_rx) = mpsc::channel();
        self.tx
            .send(Command::Inspect { reply: reply_tx })
            .expect("extension V8 thread running");
        reply_rx.recv().expect("inspect reply")
    }
}

impl Drop for ExtV8Context {
    fn drop(&mut self) {
        let _ = self.tx.send(Command::Shutdown);
        if let Some(h) = self.thread.take() {
            let _ = h.join();
        }
    }
}

fn normalize_rel_path(raw: &str) -> Result<String, String> {
    let mut parts: Vec<&str> = Vec::new();
    for seg in raw.split('/') {
        match seg {
            "" | "." => {}
            ".." => {
                if parts.pop().is_none() {
                    return Err(format!("module path escapes extension root: {}", raw));
                }
            }
            other => parts.push(other),
        }
    }
    let joined = parts.join("/");
    if !is_safe_rel_path(&joined) {
        return Err(format!("invalid module path: {}", raw));
    }
    Ok(joined)
}

fn resolve_module_specifier(
    ext_id: &str,
    root_dir: &str,
    referrer_rel: &str,
    specifier: &str,
) -> Result<String, String> {
    let stripped = specifier.split(&['?', '#'][..]).next().unwrap_or("");
    if stripped.is_empty() {
        return Err("empty module specifier".to_string());
    }
    let ext_prefix = format!("chrome-extension://{}/", ext_id);
    if let Some(rest) = stripped.strip_prefix(&ext_prefix) {
        return normalize_rel_path(rest);
    }
    if stripped.starts_with("//") {
        return Err(format!(
            "remote module import not supported in offline extension host: {}",
            specifier
        ));
    }
    if let Some(colon_pos) = stripped.find(':') {
        let scheme = &stripped[..colon_pos];
        if !scheme.is_empty()
            && scheme
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'+' | b'-' | b'.'))
        {
            return Err(format!(
                "remote or unsupported module specifier: {}",
                specifier
            ));
        }
    }
    if let Some(rest) = stripped.strip_prefix('/') {
        return normalize_rel_path(rest);
    }
    let base_dir = match referrer_rel.rfind('/') {
        Some(idx) => &referrer_rel[..idx],
        None => "",
    };
    let joined = if base_dir.is_empty() {
        stripped.to_string()
    } else {
        format!("{}/{}", base_dir, stripped)
    };
    if stripped.starts_with("./") || stripped.starts_with("../") {
        return normalize_rel_path(&joined);
    }
    if let Ok(candidate) = normalize_rel_path(&joined) {
        if read_resource_from_dir(root_dir, &candidate).is_some() {
            return Ok(candidate);
        }
    }
    normalize_rel_path(stripped)
}

fn compile_module_graph<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    host_state: &SharedHostState,
    rel_path: &str,
) -> Result<v8::Local<'s, v8::Module>, String> {
    let rel = normalize_rel_path(rel_path)?;
    if let Some(existing) = host_state.borrow().module_by_path.get(&rel) {
        return Ok(v8::Local::new(scope, existing));
    }
    let (ext_id, root_dir) = {
        let st = host_state.borrow();
        (st.ext_id.clone(), st.root_dir.clone())
    };
    let bytes = read_resource_from_dir(&root_dir, &rel)
        .ok_or_else(|| format!("failed to read extension module {}", rel))?;
    let src = std::str::from_utf8(&bytes)
        .map_err(|_| format!("extension module {} is not valid UTF-8", rel))?;
    let label = format!("chrome-extension://{}/{}", ext_id, rel);

    let module = {
        v8::tc_scope!(let tc, scope);
        let code = v8::String::new(tc, src)
            .ok_or_else(|| format!("module string allocation failed: {}", rel))?;
        let name = v8::String::new(tc, &label).unwrap();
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
        match v8::script_compiler::compile_module(tc, &mut source) {
            Some(m) => m,
            None => return Err(format_tc(tc)),
        }
    };

    let identity_hash = module.get_identity_hash().get();
    let g_a = v8::Global::new(scope, module);
    let g_b = v8::Global::new(scope, module);
    host_state
        .borrow_mut()
        .register_module(rel.clone(), identity_hash, g_a, g_b);

    let requests = module.get_module_requests();
    for i in 0..requests.length() {
        let req_data = requests.get(scope, i).unwrap();
        let req = v8::Local::<v8::ModuleRequest>::try_from(req_data)
            .map_err(|_| "invalid V8 ModuleRequest entry".to_string())?;
        let spec = req.get_specifier().to_rust_string_lossy(scope);
        let dep_rel = resolve_module_specifier(&ext_id, &root_dir, &rel, &spec)?;
        compile_module_graph(scope, host_state, &dep_rel)?;
    }

    Ok(module)
}

fn ext_resolve_module_callback<'s>(
    context: v8::Local<'s, v8::Context>,
    specifier: v8::Local<'s, v8::String>,
    _import_attributes: v8::Local<'s, v8::FixedArray>,
    referrer: v8::Local<'s, v8::Module>,
) -> Option<v8::Local<'s, v8::Module>> {
    v8::callback_scope!(unsafe scope, context);
    let state = match get_state(scope) {
        Some(s) => s,
        None => {
            let msg = v8::String::new(scope, "missing extension host state").unwrap();
            let err = v8::Exception::error(scope, msg);
            scope.throw_exception(err);
            return None;
        }
    };
    let spec = specifier.to_rust_string_lossy(scope);
    let st = state.borrow();
    let referrer_rel = match st.find_module_path(scope, referrer) {
        Some(p) => p,
        None => {
            let msg = v8::String::new(scope, "unknown referrer module").unwrap();
            let err = v8::Exception::error(scope, msg);
            scope.throw_exception(err);
            return None;
        }
    };
    let dep_rel = match resolve_module_specifier(&st.ext_id, &st.root_dir, &referrer_rel, &spec) {
        Ok(p) => p,
        Err(e) => {
            let msg = v8::String::new(scope, &e).unwrap();
            let err = v8::Exception::error(scope, msg);
            scope.throw_exception(err);
            return None;
        }
    };
    match st.module_by_path.get(&dep_rel) {
        Some(g) => Some(v8::Local::new(scope, g)),
        None => {
            let err_text = format!("uncompiled module dependency: {}", dep_rel);
            let msg = v8::String::new(scope, &err_text).unwrap();
            let err = v8::Exception::error(scope, msg);
            scope.throw_exception(err);
            None
        }
    }
}

extern "C" fn ext_init_import_meta_callback(
    context: v8::Local<v8::Context>,
    module: v8::Local<v8::Module>,
    meta: v8::Local<v8::Object>,
) {
    v8::callback_scope!(unsafe scope, context);
    v8::scope!(let scope, scope);
    if let Some(state) = get_state(scope) {
        let st = state.borrow();
        if let Some(rel) = st.find_module_path(scope, module) {
            let url = format!("chrome-extension://{}/{}", st.ext_id, rel);
            let k = v8::String::new(scope, "url").unwrap();
            let v = v8::String::new(scope, &url).unwrap();
            let _ = meta.create_data_property(scope, k.into(), v.into());
        }
    }
}

fn eval_module<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    host_state: &SharedHostState,
    rel_path: &str,
) -> Result<(), String> {
    let module = compile_module_graph(scope, host_state, rel_path)?;
    v8::tc_scope!(let tc, scope);
    if module
        .instantiate_module(tc, ext_resolve_module_callback)
        .is_none()
    {
        return Err(format_tc(tc));
    }
    let eval_val = match module.evaluate(tc) {
        Some(v) => v,
        None => return Err(format_tc(tc)),
    };
    tc.perform_microtask_checkpoint();
    if let Ok(p) = v8::Local::<v8::Promise>::try_from(eval_val) {
        if p.state() == v8::PromiseState::Rejected {
            let reason = p.result(tc);
            let msg = if let Ok(obj) = v8::Local::<v8::Object>::try_from(reason) {
                let k_stack = v8::String::new(tc, "stack").unwrap();
                match obj.get(tc, k_stack.into()) {
                    Some(s) if s.is_string() => s.to_rust_string_lossy(tc),
                    _ => reason.to_rust_string_lossy(tc),
                }
            } else {
                reason.to_rust_string_lossy(tc)
            };
            return Err(msg);
        }
    }
    Ok(())
}

fn manifest_service_worker_is_module(root_dir: &str) -> bool {
    let bytes = match read_resource_from_dir(root_dir, "manifest.json") {
        Some(b) => b,
        None => return false,
    };
    let val: serde_json::Value = match serde_json::from_slice(&bytes) {
        Ok(v) => v,
        Err(_) => return false,
    };
    val.get("background")
        .and_then(|b| b.get("type"))
        .and_then(|t| t.as_str())
        == Some("module")
}

fn load_extension_entrypoints<'s, 'i>(
    scope: &mut v8::PinScope<'s, 'i>,
    host_state: &SharedHostState,
    manifest: &OwnedManifest,
) -> Result<(), String> {
    let is_sw_module = manifest_service_worker_is_module(&manifest.root_dir);
    let mut scripts: Vec<(String, bool)> = Vec::new();
    if manifest.manifest_version == 3 && !manifest.service_worker.is_empty() {
        scripts.push((manifest.service_worker.clone(), is_sw_module));
    } else if !manifest.bg_scripts.is_empty() {
        scripts.extend(manifest.bg_scripts.iter().cloned().map(|s| (s, false)));
    } else if !manifest.service_worker.is_empty() {
        scripts.push((manifest.service_worker.clone(), is_sw_module));
    }

    for (raw_rel, as_module) in scripts {
        let rel = normalize_rel_path(raw_rel.trim_start_matches('/'))?;
        if as_module {
            eval_module(scope, host_state, &rel)?;
        } else {
            let bytes = read_resource_from_dir(&manifest.root_dir, &rel)
                .ok_or_else(|| format!("failed to read extension script {}", rel))?;
            let src = std::str::from_utf8(&bytes)
                .map_err(|_| format!("extension script {} is not valid UTF-8", rel))?;
            let label = format!("chrome-extension://{}/{}", manifest.id, rel);
            eval_script(scope, src, &label)?;
            scope.perform_microtask_checkpoint();
        }
    }

    let _ = call_global_fn(scope, "__hw_ext_dispatch_installed", &[])?;
    Ok(())
}

fn ext_thread_main(
    init_reg_addr: usize,
    manifest: OwnedManifest,
    rx: mpsc::Receiver<Command>,
    ready_tx: Sender<Result<(), String>>,
) {
    let mut isolate = v8::Isolate::new(v8::CreateParams::default());
    isolate.set_host_initialize_import_meta_object_callback(ext_init_import_meta_callback);
    let host_state: SharedHostState =
        Rc::new(RefCell::new(ExtHostState::new(&manifest.id, &manifest.root_dir)));
    isolate.set_slot(host_state.clone());

    let global_context: v8::Global<v8::Context> = {
        v8::scope!(let handle_scope, &mut isolate);
        let context = v8::Context::new(handle_scope, Default::default());
        let scope = &mut v8::ContextScope::new(handle_scope, context);

        install_ext_bindings(scope);

        if let Err(e) = eval_script(scope, SHIMS_JS, "<hw-v8:shims.js>") {
            let _ = ready_tx.send(Err(format!("shims.js init failed: {}", e)));
            return;
        }

        let init_json = manifest.to_init_config_json().to_string();
        let json_str = v8::String::new(scope, &init_json).unwrap();
        let init_val = match v8::json::parse(scope, json_str) {
            Some(v) => v,
            None => {
                let _ = ready_tx.send(Err("failed to serialize extension manifest".to_string()));
                return;
            }
        };
        let global = scope.get_current_context().global(scope);
        let k_init = v8::String::new(scope, "__hw_ext_init_config").unwrap();
        global.set(scope, k_init.into(), init_val);

        if let Err(e) = eval_script(scope, EXT_SHIMS_JS, "<hw-v8:ext_shims.js>") {
            let _ = ready_tx.send(Err(format!("ext_shims.js init failed: {}", e)));
            return;
        }

        // ext_runtime.c unlocks reg->rwlock before calling init_ext, so host storage
        // reads and DNR/alarm writes during startup can hit the live registry directly.
        host_state.borrow_mut().active_reg = init_reg_addr;
        let load_res = load_extension_entrypoints(scope, &host_state, &manifest);
        host_state.borrow_mut().active_reg = 0;
        if let Err(e) = load_res {
            host_state.borrow_mut().clear_modules();
            let _ = ready_tx.send(Err(e));
            return;
        }

        v8::Global::new(scope, context)
    };

    let _ = ready_tx.send(Ok(()));

    while let Ok(cmd) = rx.recv() {
        match cmd {
            Command::Shutdown => break,
            Command::OnAlarm {
                name,
                scheduled_time_ms,
                period_minutes,
                reg_addr,
                reply,
            } => {
                let res = {
                    let mut st = host_state.borrow_mut();
                    st.active_reg = reg_addr;
                    st.flush_pending();
                    drop(st);

                    let call_res = {
                        v8::scope_with_context!(let scope, &mut isolate, &global_context);
                        let v_name = v8::String::new(scope, &name).unwrap();
                        let v_time = v8::Number::new(scope, scheduled_time_ms as f64);
                        let v_period = v8::Number::new(scope, period_minutes);
                        let args: [v8::Local<v8::Value>; 3] =
                            [v_name.into(), v_time.into(), v_period.into()];
                        call_global_fn(scope, "__hw_ext_dispatch_alarm", &args).map(|_| ())
                    };

                    host_state.borrow_mut().active_reg = 0;
                    call_res
                };
                let _ = reply.send(res);
            }
            Command::OnBeforeRequest {
                url,
                resource_type,
                reg_addr,
                reply,
            } => {
                let blocking_count = host_state.borrow().webrequest_blocking_count;
                if blocking_count == 0 {
                    let _ = reply.send(Ok(BeforeRequestReply {
                        handled: false,
                        action: HwExtDnrActionType::None,
                        redirect_url: String::new(),
                    }));
                    continue;
                }
                // ext_runtime.c calls on_before_request outside reg->rwlock, so the request
                // path can hold the registry pointer the same way init_ext and on_alarm do.
                // Without this, a chrome.storage.managed read inside a webRequest listener
                // falls back to the empty local mirror and a host-seeded policy looks like an
                // empty list, which is indistinguishable from nothing being blocked.
                let res = {
                    let mut st = host_state.borrow_mut();
                    st.active_reg = reg_addr;
                    st.flush_pending();
                    drop(st);

                    let call_res = {
                        v8::scope_with_context!(let scope, &mut isolate, &global_context);
                        let rtype = resource_type_to_str(resource_type);
                        let v_url = v8::String::new(scope, &url).unwrap();
                        let v_rtype = v8::String::new(scope, rtype).unwrap();
                        let args: [v8::Local<v8::Value>; 2] = [v_url.into(), v_rtype.into()];
                        call_global_fn(scope, "__hw_ext_dispatch_before_request", &args).map(|val| {
                            let mut out = BeforeRequestReply {
                                handled: false,
                                action: HwExtDnrActionType::None,
                                redirect_url: String::new(),
                            };
                            if let Ok(obj) = v8::Local::<v8::Object>::try_from(val) {
                                let k_act = v8::String::new(scope, "action").unwrap();
                                if let Some(av) = obj.get(scope, k_act.into()) {
                                    let act_s = av.to_rust_string_lossy(scope);
                                    out.action = parse_dnr_action(&act_s);
                                    if out.action == HwExtDnrActionType::Block
                                        || out.action == HwExtDnrActionType::Redirect
                                        || out.action == HwExtDnrActionType::Allow
                                    {
                                        out.handled = true;
                                    }
                                }
                                let k_redir = v8::String::new(scope, "redirectUrl").unwrap();
                                if let Some(rv) = obj.get(scope, k_redir.into()) {
                                    if rv.is_string() {
                                        out.redirect_url = rv.to_rust_string_lossy(scope);
                                    }
                                }
                            }
                            out
                        })
                    };

                    host_state.borrow_mut().active_reg = 0;
                    call_res
                };
                let _ = reply.send(res);
            }
            #[cfg(test)]
            Command::Eval { source, reply } => {
                let res = {
                    v8::scope_with_context!(let scope, &mut isolate, &global_context);
                    match eval_script(scope, &source, "<hw-v8:test-eval>") {
                        Ok(mut val) => {
                            scope.perform_microtask_checkpoint();
                            if let Ok(p) = v8::Local::<v8::Promise>::try_from(val) {
                                match p.state() {
                                    v8::PromiseState::Fulfilled => {
                                        val = p.result(scope);
                                        if let Some(s) = v8::json::stringify(scope, val) {
                                            Ok(s.to_rust_string_lossy(scope))
                                        } else {
                                            Ok(val.to_rust_string_lossy(scope))
                                        }
                                    }
                                    v8::PromiseState::Rejected => {
                                        Err(p.result(scope).to_rust_string_lossy(scope))
                                    }
                                    v8::PromiseState::Pending => {
                                        Err("eval promise remained pending".to_string())
                                    }
                                }
                            } else if let Some(s) = v8::json::stringify(scope, val) {
                                Ok(s.to_rust_string_lossy(scope))
                            } else {
                                Ok(val.to_rust_string_lossy(scope))
                            }
                        }
                        Err(e) => Err(e),
                    }
                };
                let _ = reply.send(res);
            }
            #[cfg(test)]
            Command::SeedManaged {
                key,
                value_json,
                reply,
            } => {
                host_state.borrow_mut().local_store[HwExtStorageArea::Managed.idx()]
                    .insert(key, value_json);
                let _ = reply.send(());
            }
            #[cfg(test)]
            Command::Inspect { reply } => {
                let st = host_state.borrow();
                let snap = StoreSnapshot {
                    local: st.local_store[HwExtStorageArea::Local.idx()].clone(),
                    managed: st.local_store[HwExtStorageArea::Managed.idx()].clone(),
                    dnr_ids: st.local_dnr.keys().copied().collect(),
                    alarm_names: st.local_alarms.keys().cloned().collect(),
                    webrequest_blocking_count: st.webrequest_blocking_count,
                };
                let _ = reply.send(snap);
            }
        }
    }

    host_state.borrow_mut().clear_modules();
    drop(global_context);
}

// ---- C ABI vtable entrypoints ----------------------------------------------

unsafe extern "C" fn ext_init(
    reg: *mut HwExtRegistry,
    manifest: *const HwExtManifest,
    _backend_ud: *mut c_void,
    err: *mut c_char,
    err_cap: size_t,
) -> *mut c_void {
    if manifest.is_null() {
        write_c_err(err, err_cap, "null manifest passed to hw_ext_js_backend_v1");
        return ptr::null_mut();
    }
    let owned = OwnedManifest::from_raw(&*manifest);
    match ExtV8Context::new(reg, owned) {
        Ok(ctx) => Box::into_raw(Box::new(ctx)) as *mut c_void,
        Err(msg) => {
            write_c_err(err, err_cap, &msg);
            ptr::null_mut()
        }
    }
}

unsafe extern "C" fn ext_destroy(ext_js_ctx: *mut c_void, _backend_ud: *mut c_void) {
    if !ext_js_ctx.is_null() {
        drop(Box::from_raw(ext_js_ctx as *mut ExtV8Context));
    }
}

unsafe extern "C" fn ext_on_alarm(
    ext_js_ctx: *mut c_void,
    alarm: *const HwExtAlarm,
    _backend_ud: *mut c_void,
) -> c_int {
    if ext_js_ctx.is_null() || alarm.is_null() {
        return -1;
    }
    let ctx = &*(ext_js_ctx as *const ExtV8Context);
    match ctx.dispatch_alarm(&*alarm) {
        Ok(()) => 0,
        Err(_) => -1,
    }
}

unsafe extern "C" fn ext_on_before_request(
    ext_js_ctx: *mut c_void,
    url: *const c_char,
    resource_type: u32,
    action_out: *mut HwExtDnrActionType,
    redirect_out: *mut c_char,
    redirect_cap: size_t,
    _backend_ud: *mut c_void,
) -> c_int {
    if !action_out.is_null() {
        *action_out = HwExtDnrActionType::None;
    }
    if !redirect_out.is_null() && redirect_cap > 0 {
        *redirect_out = 0;
    }
    if ext_js_ctx.is_null() || url.is_null() || action_out.is_null() {
        return -1;
    }
    let url_s = match cstr_to_str(url) {
        Some(s) => s.to_string(),
        None => return -1,
    };
    let ctx = &*(ext_js_ctx as *const ExtV8Context);
    match ctx.dispatch_before_request(url_s, resource_type) {
        Ok(res) => {
            if !res.handled {
                return 1;
            }
            *action_out = res.action;
            if !redirect_out.is_null() && redirect_cap > 0 && !res.redirect_url.is_empty() {
                write_c_err(redirect_out, redirect_cap, &res.redirect_url);
            }
            0
        }
        Err(_) => -1,
    }
}

pub static EXT_VTABLE: HwExtJsBackend = HwExtJsBackend {
    name: EXT_BACKEND_NAME.as_ptr() as *const c_char,
    init_ext: Some(ext_init),
    destroy_ext: Some(ext_destroy),
    on_alarm: Some(ext_on_alarm),
    on_before_request: Some(ext_on_before_request),
    backend_ud: ptr::null_mut(),
};

pub fn backend_vtable() -> *const HwExtJsBackend {
    &EXT_VTABLE as *const HwExtJsBackend
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static TEST_DIR_SEQ: AtomicU64 = AtomicU64::new(1);

    struct TempExtDir {
        path: PathBuf,
    }

    impl TempExtDir {
        fn new(files: &[(&str, &str)]) -> Self {
            let seq = TEST_DIR_SEQ.fetch_add(1, Ordering::Relaxed);
            let dir = std::env::temp_dir().join(format!("hw-v8-ext-test-{}-{}", std::process::id(), seq));
            let _ = fs::remove_dir_all(&dir);
            fs::create_dir_all(&dir).unwrap();
            for (rel, body) in files {
                let full = dir.join(rel);
                if let Some(parent) = full.parent() {
                    fs::create_dir_all(parent).unwrap();
                }
                fs::write(full, body).unwrap();
            }
            Self { path: dir }
        }
    }

    impl Drop for TempExtDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.path);
        }
    }

    fn make_manifest(id: &str, root_dir: &str, sw: &str, perms: &[&str], host_perms: &[&str]) -> HwExtManifest {
        let mut m = HwExtManifest {
            id: [0; HW_EXT_ID_LEN + 1],
            manifest_version: 3,
            name: [0; HW_EXT_MAX_NAME],
            version: [0; HW_EXT_MAX_VERSION],
            root_dir: [0; HW_EXT_MAX_PATH],
            service_worker: [0; HW_EXT_MAX_PATH],
            bg_page: [0; HW_EXT_MAX_PATH],
            bg_scripts: [[0; HW_EXT_MAX_PATH]; HW_EXT_MAX_SCRIPTS],
            bg_script_count: 0,
            dnr_rule_files: [[0; HW_EXT_MAX_PATH]; HW_EXT_MAX_RULE_FILES],
            dnr_rule_file_count: 0,
            permissions: [[0; HW_EXT_MAX_PERM_LEN]; HW_EXT_MAX_PERMS],
            permission_count: 0,
            host_permissions: [[0; HW_EXT_MAX_PERM_LEN]; HW_EXT_MAX_PERMS],
            host_permission_count: 0,
        };
        copy_str_to_buf(&mut m.id, id);
        copy_str_to_buf(&mut m.name, "TestMV3Filter");
        copy_str_to_buf(&mut m.version, "1.0.0");
        copy_str_to_buf(&mut m.root_dir, root_dir);
        copy_str_to_buf(&mut m.service_worker, sw);
        for p in perms {
            copy_str_to_buf(&mut m.permissions[m.permission_count], p);
            m.permission_count += 1;
        }
        for hp in host_perms {
            copy_str_to_buf(&mut m.host_permissions[m.host_permission_count], hp);
            m.host_permission_count += 1;
        }
        m
    }

    #[test]
    fn test_mv3_service_worker_full_surface() {
        let ext_id = "abcdefghijklmnopabcdefghijklmnop";
        let dir = TempExtDir::new(&[
            (
                "sw.js",
                r#"
                importScripts("helper.js");
                globalThis.__alarmEvents = [];
                globalThis.__focusCbFired = false;

                // Unimplemented APIs and module-interop checks must stay clean.
                globalThis.__esModuleFlag = chrome.__esModule;
                globalThis.__defaultFlag = chrome.default;
                globalThis.__talonFlag = chrome.talon;
                chrome.windows.onFocusChanged.addListener(() => {
                    globalThis.__focusCbFired = true;
                });

                chrome.alarms.onAlarm.addListener((alarm) => {
                    globalThis.__alarmEvents.push(alarm);
                });

                chrome.webRequest.onBeforeRequest.addListener(
                    (details) => {
                        if (details.url.includes("blocked.example")) {
                            return { cancel: true };
                        }
                        if (details.url.includes("redir.example")) {
                            return { redirectUrl: "https://notice.local/blocked" };
                        }
                        return {};
                    },
                    { urls: ["<all_urls>"], types: ["main_frame", "xmlhttprequest"] },
                    ["blocking"]
                );
                "#,
            ),
            ("helper.js", "globalThis.__helperLoaded = 1337;\n"),
            ("policy.txt", "offline-packaged-ok"),
        ]);

        let raw_manifest = make_manifest(
            ext_id,
            dir.path.to_str().unwrap(),
            "sw.js",
            &[
                "storage",
                "alarms",
                "declarativeNetRequest",
                "webRequest",
                "webRequestBlocking",
            ],
            &["<all_urls>"],
        );
        let ctx = ExtV8Context::new(ptr::null_mut(), unsafe {
            OwnedManifest::from_raw(&raw_manifest)
        })
        .expect("ExtV8Context init");

        // 1. Managed storage: seeded read succeeds, set/remove/clear reject.
        ctx.seed_managed("tenant", r#""district-alpha""#);
        let res = ctx
            .eval(
                r#"(async () => {
                    const got = await chrome.storage.managed.get("tenant");
                    let setRejected = false;
                    try {
                        await chrome.storage.managed.set({ tenant: "evil" });
                    } catch (e) {
                        setRejected = String(e.message).includes("read-only");
                    }
                    let removeRejected = false;
                    try {
                        await chrome.storage.managed.remove("tenant");
                    } catch (_) {
                        removeRejected = true;
                    }
                    let clearRejected = false;
                    try {
                        await chrome.storage.managed.clear();
                    } catch (_) {
                        clearRejected = true;
                    }
                    return { tenant: got.tenant, setRejected, removeRejected, clearRejected };
                })()"#,
            )
            .expect("managed storage eval");
        let managed_val: serde_json::Value = serde_json::from_str(&res).unwrap();
        assert_eq!(managed_val["tenant"], "district-alpha");
        assert_eq!(managed_val["setRejected"], true);
        assert_eq!(managed_val["removeRejected"], true);
        assert_eq!(managed_val["clearRejected"], true);

        // 2. Local storage write + read (both MV3 promise and MV2 callback styles).
        let local_res = ctx
            .eval(
                r#"(async () => {
                    await chrome.storage.local.set({ mode: "strict", count: 7 });
                    const p = await chrome.storage.local.get(["mode", "count"]);
                    const cbVal = await new Promise((resolve) => {
                        chrome.storage.local.get({ mode: "fallback", missing: "def" }, resolve);
                    });
                    return { p, cbVal };
                })()"#,
            )
            .expect("local storage eval");
        let local_val: serde_json::Value = serde_json::from_str(&local_res).unwrap();
        assert_eq!(local_val["p"]["mode"], "strict");
        assert_eq!(local_val["p"]["count"], 7);
        assert_eq!(local_val["cbVal"]["mode"], "strict");
        assert_eq!(local_val["cbVal"]["missing"], "def");

        // 3. DNR dynamic rules add + duplicate rejection (atomic rollback) + getDynamicRules.
        let dnr_res = ctx
            .eval(
                r#"(async () => {
                    const rule1 = {
                        id: 10,
                        priority: 2,
                        action: { type: "block" },
                        condition: { urlFilter: "||ads.example^", resourceTypes: ["script", "xmlhttprequest"] }
                    };
                    await chrome.declarativeNetRequest.updateDynamicRules({ addRules: [rule1] });
                    let dupRejected = false;
                    try {
                        await chrome.declarativeNetRequest.updateDynamicRules({
                            removeRuleIds: [10],
                            addRules: [
                                { id: 20, priority: 1, action: { type: "block" }, condition: { urlFilter: "||a.test^" } },
                                { id: 20, priority: 1, action: { type: "block" }, condition: { urlFilter: "||b.test^" } }
                            ]
                        });
                    } catch (e) {
                        dupRejected = String(e.message).includes("already exists");
                    }
                    const rules = await chrome.declarativeNetRequest.getDynamicRules();
                    return { dupRejected, count: rules.length, firstId: rules[0].id };
                })()"#,
            )
            .expect("dnr eval");
        let dnr_val: serde_json::Value = serde_json::from_str(&dnr_res).unwrap();
        assert_eq!(dnr_val["dupRejected"], true);
        assert_eq!(dnr_val["count"], 1);
        assert_eq!(dnr_val["firstId"], 10);

        // 4. Alarms create + dispatch via on_alarm.
        ctx.eval(r#"chrome.alarms.create("policy-sync", { delayInMinutes: 5, periodInMinutes: 30 })"#)
            .expect("alarms create");
        let mut alarm = HwExtAlarm {
            name: [0; HW_EXT_MAX_ALARM_NAME],
            scheduled_time_ms: 300_000,
            period_minutes: 30.0,
        };
        copy_str_to_buf(&mut alarm.name, "policy-sync");
        ctx.dispatch_alarm(&alarm).expect("dispatch_alarm");
        let alarm_res = ctx
            .eval("globalThis.__alarmEvents")
            .expect("read alarm events");
        let alarm_val: serde_json::Value = serde_json::from_str(&alarm_res).unwrap();
        assert_eq!(alarm_val.as_array().unwrap().len(), 1);
        assert_eq!(alarm_val[0]["name"], "policy-sync");
        assert_eq!(alarm_val[0]["scheduledTime"], 300_000);
        assert_eq!(alarm_val[0]["periodInMinutes"], 30);

        // 5. webRequest blocking listener blocks and redirects matching URLs.
        let blocked = ctx
            .dispatch_before_request("https://blocked.example/game".to_string(), 1u32 << 0)
            .expect("before request block");
        assert!(blocked.handled);
        assert_eq!(blocked.action, HwExtDnrActionType::Block);

        let redir = ctx
            .dispatch_before_request("https://redir.example/page".to_string(), 1u32 << 7)
            .expect("before request redir");
        assert!(redir.handled);
        assert_eq!(redir.action, HwExtDnrActionType::Redirect);
        assert_eq!(redir.redirect_url, "https://notice.local/blocked");

        let allowed = ctx
            .dispatch_before_request("https://safe.school.edu/".to_string(), 1u32 << 0)
            .expect("before request none");
        assert!(!allowed.handled);
        assert_eq!(allowed.action, HwExtDnrActionType::None);

        // 6. universalStub, ServiceWorkerGlobalScope, importScripts, offline fetch, Chromebook navigator.
        let env_res = ctx
            .eval(
                r#"(async () => {
                    await chrome.windows.getCurrent();
                    const extResp = await fetch(chrome.runtime.getURL("policy.txt"));
                    const extText = await extResp.text();
                    const travResp = await fetch("chrome-extension://abcdefghijklmnopabcdefghijklmnop/../secret.txt");
                    const offResp = await fetch("https://external.example/ping");
                    const offJson = await offResp.json();
                    const cache = await caches.open("v1");
                    const clientsList = await clients.matchAll();
                    return {
                        helperLoaded: globalThis.__helperLoaded,
                        esModuleUndef: globalThis.__esModuleFlag === undefined,
                        defaultUndef: globalThis.__defaultFlag === undefined,
                        talonUndef: globalThis.__talonFlag === undefined,
                        focusCbFired: globalThis.__focusCbFired,
                        isSwScope: self instanceof ServiceWorkerGlobalScope,
                        uaHasCros: navigator.userAgent.includes("CrOS"),
                        extStatus: extResp.status,
                        extText,
                        travStatus: travResp.status,
                        offStatus: offResp.status,
                        offJson,
                        hasCache: typeof cache.match === "function",
                        clientsCount: clientsList.length,
                        browserAlias: browser.runtime.id === chrome.runtime.id
                    };
                })()"#,
            )
            .expect("env eval");
        let env_val: serde_json::Value = serde_json::from_str(&env_res).unwrap();
        assert_eq!(env_val["helperLoaded"], 1337);
        assert_eq!(env_val["esModuleUndef"], true);
        assert_eq!(env_val["defaultUndef"], true);
        assert_eq!(env_val["talonUndef"], true);
        assert_eq!(env_val["focusCbFired"], false);
        assert_eq!(env_val["isSwScope"], true);
        assert_eq!(env_val["uaHasCros"], true);
        assert_eq!(env_val["extStatus"], 200);
        assert_eq!(env_val["extText"], "offline-packaged-ok");
        assert_eq!(env_val["travStatus"], 503);
        assert_eq!(env_val["offStatus"], 503);
        assert_eq!(env_val["offJson"], serde_json::json!({}));
        assert_eq!(env_val["hasCache"], true);
        assert_eq!(env_val["clientsCount"], 0);
        assert_eq!(env_val["browserAlias"], true);

        let snap = ctx.inspect();
        assert_eq!(snap.local.get("mode").map(String::as_str), Some(r#""strict""#));
        assert_eq!(snap.managed.get("tenant").map(String::as_str), Some(r#""district-alpha""#));
        assert_eq!(snap.dnr_ids, vec![10]);
        assert_eq!(snap.alarm_names, vec!["policy-sync".to_string()]);
        assert_eq!(snap.webrequest_blocking_count, 1);
    }

    #[test]
    fn test_ext_abi_layout() {
        use std::mem::{offset_of, size_of};
        assert_eq!(size_of::<HwExtManifest>(), 34568);
        assert_eq!(offset_of!(HwExtManifest, bg_script_count), 9960);
        assert_eq!(offset_of!(HwExtManifest, permissions), 18168);
        assert_eq!(offset_of!(HwExtManifest, host_permission_count), 34560);
        assert_eq!(size_of::<HwExtDnrRule>(), 9288);
        assert_eq!(offset_of!(HwExtDnrRule, action), 8);
        assert_eq!(offset_of!(HwExtDnrRule, request_domain_count), 3088);
        assert_eq!(offset_of!(HwExtDnrRule, is_dynamic), 9276);
        assert_eq!(size_of::<HwExtAlarm>(), 144);
        assert_eq!(offset_of!(HwExtAlarm, scheduled_time_ms), 128);
        assert_eq!(offset_of!(HwExtAlarm, period_minutes), 136);
        assert_eq!(size_of::<HwExtJsBackend>(), 48);
        assert_eq!(size_of::<HwExtDnrActionType>(), 4);
        assert_eq!(size_of::<HwExtStorageArea>(), 4);
    }

    #[test]
    fn test_ext_c_vtable_roundtrip() {
        let vt = crate::hw_ext_js_backend_v1();
        assert!(!vt.is_null());
        let vt = unsafe { &*vt };
        assert_eq!(unsafe { cstr_to_str(vt.name) }, Some("hw-v8-ext"));

        let dir = TempExtDir::new(&[(
            "sw.js",
            r#"
            chrome.runtime.onInstalled.addListener(() => {
                chrome.webRequest.onBeforeRequest.addListener(
                    (d) => d.url.includes("deny.test") ? { cancel: true } : {},
                    { urls: ["<all_urls>"] },
                    ["blocking"]
                );
            });
            "#,
        )]);
        let manifest = make_manifest(
            "pppppppppppppppppppppppppppppppp",
            dir.path.to_str().unwrap(),
            "sw.js",
            &["webRequest", "webRequestBlocking"],
            &["<all_urls>"],
        );
        let mut err = [0 as c_char; 256];
        let ctx = unsafe {
            (vt.init_ext.unwrap())(
                ptr::null_mut(),
                &manifest,
                vt.backend_ud,
                err.as_mut_ptr(),
                err.len(),
            )
        };
        assert!(!ctx.is_null(), "init_ext failed: {}", unsafe { c_buf_to_str(&err) });

        let deny_url = CString::new("https://deny.test/block-me").unwrap();
        let mut act = HwExtDnrActionType::None;
        let mut redir = [0 as c_char; HW_EXT_MAX_REDIRECT_LEN];
        let rc = unsafe {
            (vt.on_before_request.unwrap())(
                ctx,
                deny_url.as_ptr(),
                1u32 << 0,
                &mut act,
                redir.as_mut_ptr(),
                redir.len(),
                vt.backend_ud,
            )
        };
        assert_eq!(rc, 0);
        assert_eq!(act, HwExtDnrActionType::Block);

        let mut alarm = HwExtAlarm {
            name: [0; HW_EXT_MAX_ALARM_NAME],
            scheduled_time_ms: 1000,
            period_minutes: 0.0,
        };
        copy_str_to_buf(&mut alarm.name, "tick");
        let arc = unsafe { (vt.on_alarm.unwrap())(ctx, &alarm, vt.backend_ud) };
        assert_eq!(arc, 0);

        unsafe { (vt.destroy_ext.unwrap())(ctx, vt.backend_ud) };
    }

    #[test]
    fn test_crypto_get_random_values_and_random_uuid() {
        let dir = TempExtDir::new(&[("sw.js", "")]);
        let raw = make_manifest(
            "cccccccccccccccccccccccccccccccc",
            dir.path.to_str().unwrap(),
            "sw.js",
            &[],
            &[],
        );
        let ctx = ExtV8Context::new(ptr::null_mut(), unsafe { OwnedManifest::from_raw(&raw) })
            .expect("ExtV8Context init");

        let res = ctx
            .eval(
                r#"(() => {
                    const a = new Uint8Array(32);
                    const ret = crypto.getRandomValues(a);
                    const b = new Uint8Array(32);
                    crypto.getRandomValues(b);
                    const anyNonZero = a.some((x) => x !== 0);
                    const differs = a.some((x, i) => x !== b[i]);

                    // Subarray with non-zero byteOffset must only overwrite its slice.
                    const full = new Uint8Array(16);
                    full.fill(0xAA);
                    const sub = full.subarray(4, 12);
                    crypto.getRandomValues(sub);
                    const prefixIntact = full.slice(0, 4).every((x) => x === 0xAA);
                    const suffixIntact = full.slice(12).every((x) => x === 0xAA);

                    const u1 = crypto.randomUUID();
                    const u2 = crypto.randomUUID();
                    const uuidRe = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;

                    let floatRejected = false;
                    try {
                        crypto.getRandomValues(new Float32Array(4));
                    } catch (e) {
                        floatRejected = e instanceof TypeError;
                    }
                    let overQuotaRejected = false;
                    try {
                        crypto.getRandomValues(new Uint8Array(65537));
                    } catch (_) {
                        overQuotaRejected = true;
                    }

                    return {
                        sameRef: ret === a,
                        anyNonZero,
                        differs,
                        prefixIntact,
                        suffixIntact,
                        u1Valid: uuidRe.test(u1),
                        u2Valid: uuidRe.test(u2),
                        uuidDiffers: u1 !== u2,
                        floatRejected,
                        overQuotaRejected,
                    };
                })()"#,
            )
            .expect("crypto eval");
        let v: serde_json::Value = serde_json::from_str(&res).unwrap();
        assert_eq!(v["sameRef"], true);
        assert_eq!(v["anyNonZero"], true);
        assert_eq!(v["differs"], true);
        assert_eq!(v["prefixIntact"], true);
        assert_eq!(v["suffixIntact"], true);
        assert_eq!(v["u1Valid"], true);
        assert_eq!(v["u2Valid"], true);
        assert_eq!(v["uuidDiffers"], true);
        assert_eq!(v["floatRejected"], true);
        assert_eq!(v["overQuotaRejected"], true);
    }

    #[test]
    fn test_es_module_imports_and_webrequest() {
        let ext_id = "mmmmmmmmmmmmmmmmmmmmmmmmmmmmmmmm";
        let dir = TempExtDir::new(&[
            (
                "manifest.json",
                r#"{
                    "manifest_version": 3,
                    "name": "ModExt",
                    "version": "1.0.0",
                    "background": { "service_worker": "worker.js", "type": "module" }
                }"#,
            ),
            (
                "worker.js",
                r#"
                import "/js/side_effect.js";
                import { blockedHost } from "./js/rules.js";
                globalThis.__workerMetaUrl = import.meta.url;
                chrome.webRequest.onBeforeRequest.addListener(
                    (details) => details.url.includes(blockedHost) ? { cancel: true } : {},
                    { urls: ["<all_urls>"] },
                    ["blocking"]
                );
                "#,
            ),
            (
                "js/side_effect.js",
                r#"globalThis.__sideEffectRan = true;"#,
            ),
            (
                "js/rules.js",
                r#"
                import { hostPart } from "./nested/part.js";
                export const blockedHost = hostPart + ".blocked.test";
                "#,
            ),
            (
                "js/nested/part.js",
                r#"
                import { prefix } from "../prefix.js";
                export const hostPart = prefix + "bad";
                "#,
            ),
            (
                "js/prefix.js",
                r#"export const prefix = "very-";"#,
            ),
        ]);
        let raw = make_manifest(
            ext_id,
            dir.path.to_str().unwrap(),
            "worker.js",
            &["webRequest", "webRequestBlocking"],
            &["<all_urls>"],
        );
        let ctx = ExtV8Context::new(ptr::null_mut(), unsafe { OwnedManifest::from_raw(&raw) })
            .expect("ES module ExtV8Context init");

        let meta_res = ctx
            .eval("({ sideEffect: globalThis.__sideEffectRan, url: globalThis.__workerMetaUrl })")
            .expect("read module globals");
        let meta_v: serde_json::Value = serde_json::from_str(&meta_res).unwrap();
        assert_eq!(meta_v["sideEffect"], true);
        assert_eq!(
            meta_v["url"],
            format!("chrome-extension://{}/worker.js", ext_id)
        );

        let blocked = ctx
            .dispatch_before_request("https://very-bad.blocked.test/".to_string(), 1u32 << 0)
            .expect("before request");
        assert!(blocked.handled);
        assert_eq!(blocked.action, HwExtDnrActionType::Block);

        let snap = ctx.inspect();
        assert_eq!(snap.webrequest_blocking_count, 1);
    }

    #[test]
    fn test_es_module_rejects_remote_import() {
        let dir = TempExtDir::new(&[
            (
                "manifest.json",
                r#"{
                    "manifest_version": 3,
                    "name": "RemoteMod",
                    "version": "1.0.0",
                    "background": { "service_worker": "worker.js", "type": "module" }
                }"#,
            ),
            (
                "worker.js",
                r#"import x from "https://cdn.example/evil.js"; console.log(x);"#,
            ),
        ]);
        let raw = make_manifest(
            "rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr",
            dir.path.to_str().unwrap(),
            "worker.js",
            &[],
            &[],
        );
        let err = ExtV8Context::new(ptr::null_mut(), unsafe { OwnedManifest::from_raw(&raw) })
            .err()
            .expect("remote module import must fail");
        assert!(
            err.contains("remote") || err.contains("unsupported"),
            "unexpected error: {}",
            err
        );
    }
}
