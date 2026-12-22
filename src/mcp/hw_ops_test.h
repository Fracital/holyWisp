/*
 * src/mcp/hw_ops_test.h - Pure C11 implementation of hw_diagnose_error, hw_build,
 * hw_test, hw_test_list, and hw_test_suite MCP tools.
 *
 * Reuses src/mcp/hw_ci.h repo lookups and JSON helpers where possible.
 * Provides shared JSON escaping, project resolution, subprocess execution, and
 * structured compiler/runtime diagnostic parsing used by hw_ops_dev and hw_ops_worktree.
 */
#ifndef HW_OPS_TEST_H
#define HW_OPS_TEST_H

#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

// Shared lightweight JSON builder helpers used across hw_ops_*.c.
void hw_dt_buf_append_json_str(hw_buf *b, const char *s);
int hw_dt_json_get_bool(const char *json, const char *key, int default_val);
int64_t hw_dt_json_get_i64(const char *json, const char *key, int64_t default_val);
int hw_dt_json_get_str(const char *json, const char *key, char *out, size_t cap);

// Check that a string contains only safe identifier/path characters for shell/git args.
int hw_dt_is_safe_name(const char *s);
int hw_dt_is_safe_id(const char *s);

// Monotonic millisecond clock.
uint64_t hw_dt_now_ms(void);

// Run an argv command directly (no shell) with optional cwd, extra envp ("K=V"),
// timeout_ms, and captured stdout/stderr. Returns exit code, or -1 on spawn/timeout error.
int hw_dt_run_argv(const char *const *argv, const char *cwd, const char *const *extra_env, uint64_t timeout_ms,
                   hw_buf *out_stdout, hw_buf *out_stderr, int *exit_code_out, int *signal_out,
                   uint64_t *duration_ms_out);

// Resolve a known project name or alias to its canonical name and repo path.
// Returns 1 on match, 0 otherwise.
int hw_dt_resolve_project(const char *name_or_alias, const char **canon_name_out, const char **repo_path_out);

// Parse arbitrary compiler, tsc, cargo, cmake, vite/esbuild, holywisp, or ssh/deploy output
// into structured JSON: { category, summary, errorCount, warningCount, diagnostics: [...] }.
int hw_dt_parse_diagnostics_json(const char *raw_output, const char *category_hint, hw_buf *out);

// Public tool handlers (also used directly by ctest).
int hw_ops_diagnose_error(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_build(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_test(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_test_list(const char *args_json, hw_buf *out, int *is_error);
int hw_ops_test_suite(const char *args_json, hw_buf *out, int *is_error);

// Single-line registration contract for src/mcp/hw_mcp.c.
int hw_ops_test_register(int (*add_tool)(const char *schema_json, void *ud), void *ud);
const char *const *hw_ops_test_schemas(size_t *count_out);
int hw_ops_test_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error);

#endif
