#ifndef HW_LUAU_LIFT_ABI_H
#define HW_LUAU_LIFT_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUAU_LIFT_FLAG_JSON       1
#define LUAU_LIFT_FLAG_STATS_HDR  2
#define LUAU_LIFT_FLAG_PROTO_DUMP 4

/* Browser/WASM & FFI ABI for lifting Luau bytecode in memory. */
void *luau_lift_alloc(size_t n);
void luau_lift_free(void *ptr);
char *luau_lift_bytes(const uint8_t *data, size_t len, int flags);
char *luau_lift_string(const uint8_t *data, size_t len);
char *luau_lift_stats_json(const uint8_t *data, size_t len);
const char *luau_lift_version(void);

#ifdef __cplusplus
}
#endif

#endif /* HW_LUAU_LIFT_ABI_H */
