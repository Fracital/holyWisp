/*
 * server/bundler.h - Native C11 frontend build/watch/HMR/preview engine (`holywisp build|dev|preview`).
 *
 * Replaces Vite / Vite Preview with a zero-dependency C11 pipeline:
 *   - Native JS & CSS comment stripping + minification
 *   - Deterministic SHA-256 8-hex content hashing (<name>.<hash8>.{js,css,wasm}) + HTML rewriting
 *   - manifest.json generation + optional .zst/.br/.gz precompression sidecars
 *   - Linux inotify file watcher + live /__hmr CSS hot-swap & module reload (`holywisp dev`)
 *   - Zero-config production preview server (`holywisp preview`)
 */
#ifndef HOLYWISP_SERVER_BUNDLER_H
#define HOLYWISP_SERVER_BUNDLER_H

#include <stddef.h>
#include <stdint.h>

typedef struct hw_bundle_opts {
	const char *src_dir; // input directory (default ".")
	const char *out_dir; // output directory for `build` (default "dist")
	int minify;          // 1 = strip comments & minify JS/CSS (default 1)
	int hash_assets;     // 1 = emit <name>.<hash8>.{js,css,wasm} (default 1)
	int precompress;     // 1 = emit .zst/.br/.gz sidecars when tools exist (default 1)
	uint16_t port;       // listen port for `dev` (default 5173) / `preview` (default 4173)
} hw_bundle_opts;

typedef struct hw_bundle_result {
	size_t files_processed;
	size_t files_hashed;
	size_t css_imports_rewritten;
	size_t bare_specifiers;
	int importmap_injected;
	uint64_t bytes_in;
	uint64_t bytes_out;
} hw_bundle_result;

void hw_bundle_opts_defaults(hw_bundle_opts *opts);

// Native C11 CSS comment stripper + minifier. Preserves quoted strings.
// Returns 0 on success with `*out_len` set, -1 if `out_cap` is too small.
int hw_minify_css(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len);

// Native C11 JS comment stripper + whitespace minifier. Preserves strings, template literals,
// and regex literals. Returns 0 on success with `*out_len` set, -1 if `out_cap` is too small.
int hw_minify_js(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len);

// Native C11 HTML minifier: strips comments, collapses inter-tag/text whitespace, minifies
// inline <style> and JS <script> blocks, and preserves <pre>/<textarea>/<code> verbatim.
// Returns 0 on success with `*out_len` set, -1 if `out_cap` is too small.
int hw_minify_html(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len);

// Run a deterministic production build from `opts->src_dir` into `opts->out_dir`.
// Returns 0 on success, -1 with diagnostic in `err`.
int hw_bundle_build(const hw_bundle_opts *opts, hw_bundle_result *res, char *err, size_t err_cap);

// Run `holywisp preview` serving `opts->src_dir` (e.g. "dist") on `127.0.0.1:opts->port`.
// Blocks until SIGINT/SIGTERM. Returns 0 on clean exit, -1 on error.
int hw_bundle_preview(const hw_bundle_opts *opts, char *err, size_t err_cap);

// Run `holywisp dev` with inotify/mtime watch + live /__hmr reload on `127.0.0.1:opts->port`.
// Automatically links/populates a content-addressed node_modules cache when package.json is present.
// Blocks until SIGINT/SIGTERM. Returns 0 on clean exit, -1 on error.
int hw_bundle_dev(const hw_bundle_opts *opts, char *err, size_t err_cap);

// Content-addressed live node_modules cache keyed by SHA-256 of the project's lockfile
// (package-lock.json / pnpm-lock.yaml / yarn.lock / bun.lock / package.json).
// On cache hit, symlinks `<project_dir>/node_modules` to `<cache_root>/<hash16>/node_modules` in <1ms.
// If `allow_install` is non-zero and cache misses, runs `npm ci` / `npm install` via fork/execvp.
// Returns 0 on success (with `*cache_hit_out` set to 1 on cache reuse, 0 on fresh install/no package.json), -1 on
// error.
int hw_nm_cache_ensure(const char *project_dir, const char *cache_root, int allow_install, char *key_out,
                       size_t key_cap, int *cache_hit_out, char *err, size_t err_cap);

#endif
