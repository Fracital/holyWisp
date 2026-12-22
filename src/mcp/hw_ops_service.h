/*
 * src/mcp/hw_ops_service.h - Pure C11 implementations of the service, site, cloak, and domain MCP tools:
 *   hw_services_list, hw_service_add, hw_service_delete, hw_site_toggle, hw_cloak, hw_domain.
 */
#ifndef HOLYWISP_HW_OPS_SERVICE_H
#define HOLYWISP_HW_OPS_SERVICE_H

#include "holywisp/buf.h"

#include "hw_ops_config.h"

#include <stddef.h>

typedef int (*hw_ops_svc_tool_fn)(const char *args_json, hw_buf *out, char *err, size_t err_cap);
typedef void (*hw_ops_svc_reg_cb)(const char *name, const char *schema_json, hw_ops_svc_tool_fn handler, void *ud);

/* Pure template and validation helpers (exported for unit tests). */
int hw_ops_build_site_config_template(const char *name, const char *server_names_space, const char *root,
                                      const char *proxy_pass, const char *preset, int coop_coep, int listen_port,
                                      const char *visibility, hw_buf *out, char *err, size_t err_cap);
int hw_ops_build_systemd_unit(const char *unit_name, const char *description, const char *exec_start,
                              const char *working_dir, const char *user, const char *restart, const char *after,
                              hw_buf *out, char *err, size_t err_cap);
int hw_ops_is_safe_site_name(const char *s);
int hw_ops_is_safe_unit_name(const char *s);
int hw_ops_is_safe_domain(const char *s);

/* Per-tool handlers. Return 0 on success, 1 on tool-level error (JSON written to out). */
int hw_tool_services_list(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_service_add(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_service_delete(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_site_toggle(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_cloak(const char *args_json, hw_buf *out, char *err, size_t err_cap);
int hw_tool_domain(const char *args_json, hw_buf *out, char *err, size_t err_cap);

/* Single-line registration contract for src/mcp/hw_mcp.c (6 tools). */
int hw_ops_service_register(hw_ops_svc_reg_cb cb, void *ud);
const char *const *hw_ops_service_schemas(size_t *count_out);
int hw_ops_service_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

/* Dispatch helper: returns 0 (ok), 1 (tool error), or -1 (tool_name not owned by this module). */
int hw_ops_service_dispatch(const char *tool_name, const char *args_json, hw_buf *out, char *err, size_t err_cap);

#endif
