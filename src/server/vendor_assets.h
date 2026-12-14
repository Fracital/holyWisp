/*
 * server/vendor_assets.h - first-party vendored proxy runtime asset store (scramjet, epoxy,
 * bare-mux, libcurl), lock-free refcounted lookup table for worker threads, one-command
 * updater, and JSON status reporting.
 */
#ifndef HOLYWISP_SERVER_VENDOR_ASSETS_H
#define HOLYWISP_SERVER_VENDOR_ASSETS_H

#include "site.h"

#include <stddef.h>
#include <stdint.h>

#define HW_VENDOR_DEFAULT_DIR "/var/lib/holywisp/vendor"
#define HW_VENDOR_PKG_COUNT   4

typedef struct hw_vendor_store hw_vendor_store;

// Load the vendored asset store rooted at `base_dir` (or HW_VENDOR_DEFAULT_DIR when NULL/empty).
// Returns an immutable, reference-counted store safe for lock-free worker reads and atomic
// hot-swap, or NULL with an error message in `err` on allocation or invalid-directory failure.
// A missing base_dir is not an error: it returns a valid empty store so callers fall through
// cleanly until `hw_vendor_update` populates the directory.
hw_vendor_store *hw_vendor_store_load(const char *base_dir, char *err, size_t err_cap);

// Increment the reference count of `vs` (thread-safe). Returns `vs` for convenience.
hw_vendor_store *hw_vendor_store_ref(hw_vendor_store *vs);

// Decrement the reference count of `vs` and free it when the last reference drops (thread-safe).
void hw_vendor_store_unref(hw_vendor_store *vs);

// Match `req_path` against vendored runtime mounts (/scram/*, /epoxy/*, /baremux/*, /libcurl/*
// and /vendor/<pkg>/*, /libs/<pkg>/* aliases) and open the best precompressed (.zst/.br/.gz)
// or identity file under the store's canonical package directory.
// Returns:
//   1  matched and opened (`out->fd >= 0`, caller owns fd)
//   0  not a vendor path or asset not present in the store (caller falls through to site files)
//  -1  malformed path, path traversal attempt, or symlink escape outside the package root
int hw_vendor_match_path(const hw_vendor_store *vs, const char *req_path, const char *accept_encoding,
                         hw_static_target *out);

// Fetch, verify, precompress (.zst/.br/.gz), and atomically install vendored proxy runtimes
// into `base_dir` (or HW_VENDOR_DEFAULT_DIR when NULL/empty). When `pkg_filter` is non-NULL
// and non-empty, only that package ("scramjet", "epoxy", "bare-mux", or "libcurl") is updated.
// Returns 0 on success, or -1 with a human-readable error message in `err`.
int hw_vendor_update(const char *base_dir, const char *pkg_filter, char *err, size_t err_cap);

// Format a JSON status object describing all vendored packages (name, npm_package, mount,
// installed, version, files, updated_at) into `out_json[0..cap)`.
// Returns the number of bytes written (excluding NUL), or -1 on invalid arguments or truncation.
int hw_vendor_status(const hw_vendor_store *vs, char *out_json, size_t cap);

#endif
