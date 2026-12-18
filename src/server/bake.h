/*
 * server/bake.h - declarative prebake pipeline runner (`holywisp bake`):
 * builds a site manifest into a versioned directory, runs optional lightningcss,
 * estrogen and precompression passes, and atomically swaps `<out>/current`.
 */
#ifndef HOLYWISP_SERVER_BAKE_H
#define HOLYWISP_SERVER_BAKE_H

#include <stddef.h>

typedef struct hw_bake_spec {
	const char *src_dir;
	const char *out_dir;
	const char *build_cmd;
	const char *env_file;
	int ensure_node_modules;
	int lightningcss;
	int estrogen;
	int minify;
	int compress;
} hw_bake_spec;

typedef int (*hw_bake_env_cb)(const char *key, const char *val, void *ud);

void hw_bake_spec_defaults(hw_bake_spec *spec);

// Parse a KEY=VALUE env file without shell expansion. Rejects dangerous loader/shell variables
// and malformed keys. Calls `cb(key, val, ud)` for each entry. Returns entry count, or -1 on error.
int hw_bake_parse_env_file(const char *env_file, hw_bake_env_cb cb, void *ud, char *err, size_t err_cap);

// Ensure `<out_dir>/current` exists (creating `<out_dir>/.bootstrap` and `current -> .bootstrap`
// if `current` is absent) so site root initialization succeeds before initial background clone/bake.
int hw_bake_ensure_bootstrap(const char *out_dir, char *err, size_t err_cap);

// Build and atomically stage `spec->src_dir` into `<spec->out_dir>/current` (including `<src_dir>/dist`
// and top-level `blox/` when `blox/blox.html` is present), precompressing `.zst`/`.br`/`.gz` sidecars.
int hw_bake_site_dir(const hw_bake_spec *spec, char *err, size_t err_cap);

// Locate an executable `tool` on PATH and write its full path into `out[0..cap)`.
// Returns 1 if found and executable, 0 otherwise.
int hw_bake_find_in_path(const char *tool, char *out, size_t cap);

// Run the prebake pipeline described by the site manifest at `manifest_path`.
// Returns 0 on success, or -1 with a human-readable error message in `err`.
int hw_bake_run(const char *manifest_path, char *err, size_t err_cap);

#endif
