/*
 * src/mcp/hw_ops_config.h - Pure C11 implementations of the edge config MCP tools:
 *   hw_config_read, hw_config_apply, hw_config_edit, hw_config_delete.
 */
#ifndef HOLYWISP_HW_OPS_CONFIG_H
#define HOLYWISP_HW_OPS_CONFIG_H

#include "holywisp/buf.h"

#include <stddef.h>

typedef int (*hw_ops_cfg_exec_fn)(const char *host, const char *remote_cmd, const char *stdin_data, int timeout_ms,
                                  hw_buf *stdout_out, hw_buf *stderr_out, int *exit_code, long long *duration_ms,
                                  void *ud);

typedef int (*hw_ops_cfg_tool_fn)(const char *args_json, hw_buf *out, char *err, size_t err_cap);
typedef void (*hw_ops_cfg_reg_cb)(const char *name, const char *schema_json, hw_ops_cfg_tool_fn handler, void *ud);

/* Optional hook to inject a fake SSH runner in unit tests. Pass NULL to restore default ssh. */
void hw_ops_config_set_ssh_runner(hw_ops_cfg_exec_fn fn, void *ud);

/* Pure validation and transform helpers (exported for unit tests). */
int hw_ops_validate_edge_rel_path(const char *rel, char *out, size_t cap, char *err, size_t err_cap);
int hw_ops_is_secret_env_key(const char *key);
int hw_ops_redact_env_content(const char *content, hw_buf *out, int *redacted_count, hw_buf *redacted_keys_json);
int hw_ops_validate_env_content(const char *content, char *err, size_t err_cap);
int hw_ops_apply_config_edits(const char *current, const char *edits_json, int is_env, const char *file_path,
                              hw_buf *out, char *err, size_t err_cap);
int hw_ops_is_protected_core_config(const char *rel);
int hw_ops_is_protected_core_site(const char *site_base);

/* Truncation-safe bounded copy (always NUL-terminates when cap > 0). */
void hw_ops_copy_trunc(char *dst, size_t cap, const char *src);

/* Shared JSON and shell helpers reused by sibling hw_ops modules. */
int hw_ops_buf_append_str(hw_buf *b, const char *s);
int hw_ops_buf_append_json_str(hw_buf *b, const char *s);
int hw_ops_buf_append_fmt(hw_buf *b, const char *fmt, ...);
int hw_ops_json_get_str_alloc(const char *json, const char *key, char **out);
int hw_ops_json_get_bool(const char *json, const char *key, int default_val);
int hw_ops_json_get_int(const char *json, const char *key, int default_val);
int hw_ops_json_has_key(const char *json, const char *key);
int hw_ops_sh_quote(const char *s, hw_buf *out);
const char *hw_ops_edge_host(void);
int hw_ops_ssh_run_default(const char *host, const char *remote_cmd, const char *stdin_data, int timeout_ms,
                           hw_buf *stdout_out, hw_buf *stderr_out, int *exit_code, long long *duration_ms, void *ud);
int hw_ops_local_run(const char *const *argv, const char *cwd, const char *stdin_data, int timeout_ms,
                     hw_buf *stdout_out, hw_buf *stderr_out, int *exit_code, long long *duration_ms);
int hw_ops_record_audit(const char *action, const char *target, int ok, const char *summary);

/* Per-tool handlers. Return 0 on success, 1 on tool-level error (JSON written to out). */
int hw_tool_config_read(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_config_apply(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_config_edit(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_config_delete(const char *args_json, hw_buf *out, char *err, size_t err_cap);

/* Single-line registration contract for src/mcp/hw_mcp.c (4 tools). */
int hw_ops_config_register(hw_ops_cfg_reg_cb cb, void *ud);
const char *const *hw_ops_config_schemas(size_t *count_out);
int hw_ops_config_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

/* Dispatch helper: returns 0 (ok), 1 (tool error), or -1 (tool_name not owned by this module). */
int hw_ops_config_dispatch(const char *tool_name, const char *args_json, hw_buf *out, char *err, size_t err_cap);

#endif
