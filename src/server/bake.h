/*
 * server/bake.h - declarative prebake pipeline runner (`holywisp bake`):
 * builds a site manifest into a versioned directory, runs optional lightningcss,
 * estrogen and precompression passes, and atomically swaps `<out>/current`.
 */
#ifndef HOLYWISP_SERVER_BAKE_H
#define HOLYWISP_SERVER_BAKE_H

#include <stddef.h>

// Locate an executable `tool` on PATH and write its full path into `out[0..cap)`.
// Returns 1 if found and executable, 0 otherwise.
int hw_bake_find_in_path(const char *tool, char *out, size_t cap);

// Run the prebake pipeline described by the site manifest at `manifest_path`.
// Returns 0 on success, or -1 with a human-readable error message in `err`.
int hw_bake_run(const char *manifest_path, char *err, size_t err_cap);

#endif
