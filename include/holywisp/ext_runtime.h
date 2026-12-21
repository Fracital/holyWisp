/*
 * holywisp/ext_runtime.h - Pure C11 Chrome extension runtime scaffold for backend filter checking.
 *
 * Implements unpacked MV2/MV3 manifest loading, deterministic Chrome [a-p] extension ID
 * derivation, static and dynamic declarativeNetRequest (DNR) rule evaluation, Chrome match
 * patterns, in-memory chrome.storage.{local,sync,session,managed} with read-only managed
 * enterprise policies, virtual chrome.alarms scheduling, safe packaged-file reads, and C11 hooks
 * for webRequest and pluggable JS engines (such as plugins/hw-v8 libhw_v8.so).
 *
 * Deliberately excludes DOM rendering, IndexedDB, and live network traffic from extensions.
 */
#ifndef HOLYWISP_EXT_RUNTIME_H
#define HOLYWISP_EXT_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_EXT_ID_LEN              32
#define HW_EXT_MAX_NAME            128
#define HW_EXT_MAX_VERSION         64
#define HW_EXT_MAX_PATH            512
#define HW_EXT_MAX_SCRIPTS         16
#define HW_EXT_MAX_RULE_FILES      16
#define HW_EXT_MAX_PERMS           64
#define HW_EXT_MAX_PERM_LEN        128
#define HW_EXT_MAX_RULE_DOMAINS    16
#define HW_EXT_MAX_DOMAIN_LEN      128
#define HW_EXT_MAX_FILTER_LEN      256
#define HW_EXT_MAX_REDIRECT_LEN    512
#define HW_EXT_MAX_STORAGE_KEY             128
#define HW_EXT_MAX_ALARM_NAME              128
#define HW_EXT_MAX_EXTENSIONS              64
#define HW_EXT_DNR_MAX_DYNAMIC_AND_SESSION 30000

enum hw_ext_manifest_version {
	HW_EXT_MV2 = 2,
	HW_EXT_MV3 = 3
};

// Bitmask matching Chrome declarativeNetRequest.ResourceType values.
enum hw_ext_resource_type {
	HW_EXT_RES_MAIN_FRAME     = 1u << 0,
	HW_EXT_RES_SUB_FRAME      = 1u << 1,
	HW_EXT_RES_STYLESHEET     = 1u << 2,
	HW_EXT_RES_SCRIPT         = 1u << 3,
	HW_EXT_RES_IMAGE          = 1u << 4,
	HW_EXT_RES_FONT           = 1u << 5,
	HW_EXT_RES_OBJECT         = 1u << 6,
	HW_EXT_RES_XMLHTTPREQUEST = 1u << 7,
	HW_EXT_RES_PING           = 1u << 8,
	HW_EXT_RES_CSP_REPORT     = 1u << 9,
	HW_EXT_RES_MEDIA          = 1u << 10,
	HW_EXT_RES_WEBSOCKET      = 1u << 11,
	HW_EXT_RES_OTHER          = 1u << 12
};
#define HW_EXT_RES_ALL 0xFFFFFFFFu

enum hw_ext_request_method {
	HW_EXT_METHOD_GET     = 1u << 0,
	HW_EXT_METHOD_POST    = 1u << 1,
	HW_EXT_METHOD_PUT     = 1u << 2,
	HW_EXT_METHOD_DELETE  = 1u << 3,
	HW_EXT_METHOD_HEAD    = 1u << 4,
	HW_EXT_METHOD_OPTIONS = 1u << 5,
	HW_EXT_METHOD_PATCH   = 1u << 6
};

enum hw_ext_dnr_action_type {
	HW_EXT_DNR_NONE = 0,
	HW_EXT_DNR_ALLOW,
	HW_EXT_DNR_ALLOW_ALL_REQUESTS,
	HW_EXT_DNR_BLOCK,
	HW_EXT_DNR_UPGRADE_SCHEME,
	HW_EXT_DNR_REDIRECT,
	HW_EXT_DNR_MODIFY_HEADERS
};

enum hw_ext_storage_area {
	HW_EXT_STORAGE_LOCAL = 0,
	HW_EXT_STORAGE_SYNC = 1,
	HW_EXT_STORAGE_SESSION = 2,
	HW_EXT_STORAGE_MANAGED = 3
};

typedef struct hw_ext_manifest {
	char id[HW_EXT_ID_LEN + 1];
	int manifest_version; // HW_EXT_MV2 or HW_EXT_MV3
	char name[HW_EXT_MAX_NAME];
	char version[HW_EXT_MAX_VERSION];
	char root_dir[HW_EXT_MAX_PATH];
	char service_worker[HW_EXT_MAX_PATH];
	char bg_page[HW_EXT_MAX_PATH];
	char bg_scripts[HW_EXT_MAX_SCRIPTS][HW_EXT_MAX_PATH];
	size_t bg_script_count;
	char dnr_rule_files[HW_EXT_MAX_RULE_FILES][HW_EXT_MAX_PATH];
	size_t dnr_rule_file_count;
	char permissions[HW_EXT_MAX_PERMS][HW_EXT_MAX_PERM_LEN];
	size_t permission_count;
	char host_permissions[HW_EXT_MAX_PERMS][HW_EXT_MAX_PERM_LEN];
	size_t host_permission_count;
} hw_ext_manifest;

typedef struct hw_ext_page_script {
	int is_inline; // 0 = external src (leading '/' stripped), 1 = inline script body
	char *value;   // malloc'd NUL-terminated string
	size_t len;
} hw_ext_page_script;

typedef struct hw_ext_dnr_rule {
	int32_t id;
	int32_t priority; // Chrome default is 1 when omitted
	enum hw_ext_dnr_action_type action;
	int is_case_sensitive; // 0 = case-insensitive (Chrome urlFilter default)
	char url_filter[HW_EXT_MAX_FILTER_LEN];
	char regex_filter[HW_EXT_MAX_FILTER_LEN];
	char redirect_url[HW_EXT_MAX_REDIRECT_LEN];
	char request_domains[HW_EXT_MAX_RULE_DOMAINS][HW_EXT_MAX_DOMAIN_LEN];
	size_t request_domain_count;
	char excluded_request_domains[HW_EXT_MAX_RULE_DOMAINS][HW_EXT_MAX_DOMAIN_LEN];
	size_t excluded_request_domain_count;
	char initiator_domains[HW_EXT_MAX_RULE_DOMAINS][HW_EXT_MAX_DOMAIN_LEN];
	size_t initiator_domain_count;
	char excluded_initiator_domains[HW_EXT_MAX_RULE_DOMAINS][HW_EXT_MAX_DOMAIN_LEN];
	size_t excluded_initiator_domain_count;
	uint32_t request_methods_mask;         // 0 = match all HTTP methods
	uint32_t resource_types_mask;          // 0 = match all resource types
	uint32_t excluded_resource_types_mask; // 0 = exclude none
	int is_dynamic;                        // 0 = non-dynamic, 1 = dynamic rule
	int is_session;                        // 0 = non-session, 1 = session rule
} hw_ext_dnr_rule;

typedef struct hw_ext_match_result {
	char ext_id[HW_EXT_ID_LEN + 1];
	char ext_name[HW_EXT_MAX_NAME];
	enum hw_ext_dnr_action_type action;
	int32_t matched_rule_id;
	int32_t priority;
	int is_dynamic;
	int is_session;
	char redirect_url[HW_EXT_MAX_REDIRECT_LEN];
} hw_ext_match_result;

typedef struct hw_ext_info {
	char id[HW_EXT_ID_LEN + 1];
	char name[HW_EXT_MAX_NAME];
	char version[HW_EXT_MAX_VERSION];
	char root_dir[HW_EXT_MAX_PATH];
	int manifest_version;
	int has_service_worker;
	int has_bg_page;
	size_t bg_script_count;
	size_t static_rule_count;
	size_t dynamic_rule_count;
	size_t session_rule_count;
	uint64_t virtual_now_ms;
} hw_ext_info;

typedef struct hw_ext_alarm {
	char name[HW_EXT_MAX_ALARM_NAME];
	uint64_t scheduled_time_ms;
	double period_minutes; // 0.0 for one-shot alarm
} hw_ext_alarm;

typedef void (*hw_ext_alarm_cb)(const char *ext_id, const hw_ext_alarm *alarm, void *ud);

// Invoked after a storage key changes (old_value_json is NULL on insert, new_value_json is NULL on remove/clear).
// Runs without holding the registry lock so callbacks may safely query the registry.
typedef void (*hw_ext_storage_on_changed_cb)(const char *ext_id, enum hw_ext_storage_area area,
                                              const char *key, const char *old_value_json,
                                              const char *new_value_json, void *ud);

// Optional synchronous webRequest hook for C11 observers or JS engine bridges.
// Returning HW_EXT_DNR_BLOCK or HW_EXT_DNR_REDIRECT overrides the DNR verdict.
typedef enum hw_ext_dnr_action_type (*hw_ext_webrequest_hook)(const char *ext_id, const char *url,
                                                              uint32_t resource_type,
                                                              char *redirect_out, size_t redirect_cap,
                                                              void *ud);

// Optional pluggable JS backend vtable so libhw_v8.so (plugins/hw-v8) can execute MV3
// service workers or MV2 background scripts against this runtime's storage/DNR/alarm state.
typedef struct hw_ext_registry hw_ext_registry;

typedef struct hw_ext_js_backend {
	const char *name;
	void *(*init_ext)(hw_ext_registry *reg, const hw_ext_manifest *manifest, void *backend_ud,
	                  char *err, size_t err_cap);
	void (*destroy_ext)(void *ext_js_ctx, void *backend_ud);
	int (*on_alarm)(void *ext_js_ctx, const hw_ext_alarm *alarm, void *backend_ud);
	int (*on_before_request)(void *ext_js_ctx, const char *url, uint32_t resource_type,
	                         enum hw_ext_dnr_action_type *action_out,
	                         char *redirect_out, size_t redirect_cap, void *backend_ud);
	void *backend_ud;
} hw_ext_js_backend;

// ---- Registry lifecycle & extension management ------------------------------------------------

hw_ext_registry *hw_ext_registry_new(void);
void hw_ext_registry_free(hw_ext_registry *reg);

// Thread-safe lazy process-wide registry shared by /_hw/ext/* and dlopen'd apps.
hw_ext_registry *hw_ext_global_registry(void);
void hw_ext_global_registry_shutdown(void);

// Attach an optional JS execution engine (must remain valid until registry teardown).
void hw_ext_registry_set_js_backend(hw_ext_registry *reg, const hw_ext_js_backend *backend);

// Resolve hw_ext_js_backend_v1 from RTLD_DEFAULT (or dlopen so_path / /usr/lib/holywisp/apps/libhw_v8.so)
// and attach it to reg. Returns 0 if attached, -1 if unavailable.
int hw_ext_registry_try_attach_v8(hw_ext_registry *reg, const char *so_path);

// Install an optional C11 webRequest hook invoked during URL evaluation.
void hw_ext_registry_set_webrequest_hook(hw_ext_registry *reg, hw_ext_webrequest_hook hook, void *ud);

// Set a global callback invoked when any extension's virtual alarm fires.
void hw_ext_registry_set_alarm_cb(hw_ext_registry *reg, hw_ext_alarm_cb cb, void *ud);

// Set a global callback invoked when any extension's storage key changes.
void hw_ext_storage_set_on_changed_cb(hw_ext_registry *reg, hw_ext_storage_on_changed_cb cb, void *ud);

// Derive a deterministic 32-char Chrome extension ID (alphabet 'a'..'p') from seed bytes.
void hw_ext_derive_id(const void *seed, size_t seed_len, char id_out[HW_EXT_ID_LEN + 1]);

// Parse and install an unpacked extension directory containing manifest.json and optional
// declarative_net_request.rule_resources JSON files. Returns 0 on success, -1 on error.
int hw_ext_install_dir(hw_ext_registry *reg, const char *dir_path, const char *override_id,
                       char id_out[HW_EXT_ID_LEN + 1], char *err, size_t err_cap);

typedef struct hw_ext_storage_seed {
	enum hw_ext_storage_area area;
	const char *key;
	const char *value_json;
} hw_ext_storage_seed;

// Same as hw_ext_install_dir, but seeds chrome.storage entries before JS startup scripts run
// so extensions that read managed or local policy during cold start see the seeded values.
int hw_ext_install_dir_seeded(hw_ext_registry *reg, const char *dir_path, const char *override_id,
                              const hw_ext_storage_seed *seeds, size_t seed_count,
                              char id_out[HW_EXT_ID_LEN + 1], char *err, size_t err_cap);

// Uninstall an extension by ID. Returns 0 on success, -1 if not found.
int hw_ext_uninstall(hw_ext_registry *reg, const char *ext_id);

// Copy summaries of installed extensions into out[0..cap-1]. Returns total installed count.
size_t hw_ext_list(const hw_ext_registry *reg, hw_ext_info *out, size_t cap);

// Copy one extension's summary. Returns 0 on success, -1 if not found.
int hw_ext_get_info(const hw_ext_registry *reg, const char *ext_id, hw_ext_info *out);

// Copy one extension's parsed manifest. Returns 0 on success, -1 if not found.
int hw_ext_get_manifest(const hw_ext_registry *reg, const char *ext_id, hw_ext_manifest *out);

// Extract <script src="..."> and non-empty inline <script>...</script> tags from MV2 background.page HTML
// in document order. Returns total script count found (writes up to cap entries into out[]).
size_t hw_ext_extract_page_scripts(const char *html, hw_ext_page_script *out, size_t cap);
void hw_ext_free_page_scripts(hw_ext_page_script *scripts, size_t count);

// Safe packaged-file read relative to extension root (rejects '..' traversal and absolute paths).
// Caller frees *data_out with free(). Returns 0 on success, -1 on error.
int hw_ext_read_resource(const hw_ext_registry *reg, const char *ext_id, const char *rel_path,
                         uint8_t **data_out, size_t *len_out);

// ---- DNR rule management & URL matching -------------------------------------------------------

int hw_ext_dnr_add_dynamic_rule(hw_ext_registry *reg, const char *ext_id,
                                const hw_ext_dnr_rule *rule, char *err, size_t err_cap);
int hw_ext_dnr_remove_dynamic_rule(hw_ext_registry *reg, const char *ext_id, int32_t rule_id);
int hw_ext_dnr_clear_dynamic_rules(hw_ext_registry *reg, const char *ext_id);
int hw_ext_dnr_add_session_rule(hw_ext_registry *reg, const char *ext_id,
                                const hw_ext_dnr_rule *rule, char *err, size_t err_cap);
int hw_ext_dnr_remove_session_rule(hw_ext_registry *reg, const char *ext_id, int32_t rule_id);
int hw_ext_dnr_clear_session_rules(hw_ext_registry *reg, const char *ext_id);
size_t hw_ext_dnr_rule_count(const hw_ext_registry *reg, const char *ext_id);

// Evaluate one installed extension against url, optional initiator URL/host, optional HTTP method,
// and resource_type bitmask.
// Returns 1 if a rule or hook matched, 0 if no match (out->action = HW_EXT_DNR_NONE), -1 if unknown ext.
int hw_ext_match_url_ex(const hw_ext_registry *reg, const char *ext_id, const char *url,
                        const char *initiator, const char *method, uint32_t resource_type,
                        hw_ext_match_result *out);

// Wrapper around hw_ext_match_url_ex with initiator = NULL and method = NULL.
int hw_ext_match_url(const hw_ext_registry *reg, const char *ext_id, const char *url,
                     uint32_t resource_type, hw_ext_match_result *out);

// Evaluate every installed extension against url. Writes up to cap results into out[].
// Returns total number of installed extensions evaluated.
size_t hw_ext_match_all(const hw_ext_registry *reg, const char *url, uint32_t resource_type,
                        hw_ext_match_result *out, size_t cap);

// Chrome match-pattern check (<all_urls>, scheme://*.host/path*). Returns 1 on match, 0 otherwise.
int hw_ext_url_match_pattern(const char *pattern, const char *url);

// Convert Chrome resourceType string ("main_frame", "xmlhttprequest", ...) to bitmask flag.
uint32_t hw_ext_resource_type_from_str(const char *name);

// Convert HTTP method string ("GET", "post", ...) to bitmask flag, or 0 if unknown.
uint32_t hw_ext_request_method_from_str(const char *name);

// Human-readable action name ("none", "allow", "allowAllRequests", "block", "upgradeScheme", "redirect", "modifyHeaders").
const char *hw_ext_dnr_action_name(enum hw_ext_dnr_action_type action);

// ---- Storage (chrome.storage.{local,sync,session,managed}) ------------------------------------

// Set a value (typically JSON string) in local/sync/session storage.
// Refuses writes to HW_EXT_STORAGE_MANAGED (returns -1).
int hw_ext_storage_set(hw_ext_registry *reg, const char *ext_id, enum hw_ext_storage_area area,
                       const char *key, const char *value_json);

// Enterprise-policy seed helper: writes into HW_EXT_STORAGE_MANAGED (allowed only via host API).
int hw_ext_storage_seed_managed(hw_ext_registry *reg, const char *ext_id,
                                const char *key, const char *value_json);

// Read a key into out[0..cap-1]. Returns 1 if found, 0 if missing, -1 on error/overflow.
int hw_ext_storage_get(const hw_ext_registry *reg, const char *ext_id,
                       enum hw_ext_storage_area area, const char *key,
                       char *out, size_t cap);

// Remove a key. Refuses HW_EXT_STORAGE_MANAGED (returns -1).
int hw_ext_storage_remove(hw_ext_registry *reg, const char *ext_id,
                          enum hw_ext_storage_area area, const char *key);

// Clear an area. Refuses HW_EXT_STORAGE_MANAGED (returns -1).
int hw_ext_storage_clear(hw_ext_registry *reg, const char *ext_id,
                         enum hw_ext_storage_area area);

// ---- Virtual alarms (chrome.alarms) -----------------------------------------------------------

// Schedule/replace an alarm on the extension's virtual clock.
// First fire is delay_minutes if > 0, else period_minutes if > 0, else immediate (0 ms).
int hw_ext_alarms_create(hw_ext_registry *reg, const char *ext_id, const char *name,
                         double delay_minutes, double period_minutes);
int hw_ext_alarms_get(const hw_ext_registry *reg, const char *ext_id, const char *name,
                      hw_ext_alarm *out);
int hw_ext_alarms_clear(hw_ext_registry *reg, const char *ext_id, const char *name);
int hw_ext_alarms_clear_all(hw_ext_registry *reg, const char *ext_id);

// Advance extension's virtual clock by delta_ms and fire due alarms in chronological order.
// Returns the number of alarm fires triggered (capped against runaway zero-period loops).
size_t hw_ext_alarms_advance_ms(hw_ext_registry *reg, const char *ext_id, uint64_t delta_ms);

#ifdef __cplusplus
}
#endif

#endif /* HOLYWISP_EXT_RUNTIME_H */
