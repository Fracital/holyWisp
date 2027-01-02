/*
 * server/app_registry.h - Internal app registry helpers for server-wide reload deduplication.
 */
#ifndef HOLYWISP_SERVER_APP_REGISTRY_H
#define HOLYWISP_SERVER_APP_REGISTRY_H

#include "holywisp/app.h"

#include <stddef.h>
#include <stdint.h>

// Reload every module in `reg`, invoking on_reload() at most once per shared `.so` module
// instance for a given non-zero reload generation `gen`.
int hw_app_registry_reload_all_gen(hw_app_registry *reg, uint64_t gen, char *err, size_t err_cap);

#endif
