/*
 * holywisp/shm_arena.h - Host-owned shared memory arena API.
 *
 * holyWisp owns named shared memory arenas so dlopen'd modules (libhw_holt.so, libhw_js2wasm.so)
 * and sibling worker processes attach to the same backing pages instead of duplicating read-mostly
 * filter tables, L1 caches, account state, and compiled WASM artifacts in private RAM.
 *
 * Why a real shared segment rather than a private mapping:
 *   Independent processes (such as separate Holt and JS2WASM workers, or a reuseport_replace
 *   handoff) must attach by name and observe the same bytes. All pointers inside an arena are
 *   stored as base-relative byte offsets so different virtual addresses map to the same data.
 *
 * Failure mode when the OS refuses a shared segment:
 *   hw_shm_arena_open() returns NULL and writes a human-readable message into `err` (bounded by
 *   `err_cap`). It never silently downgrades to private memory unless the caller passes
 *   HW_SHM_FALLBACK_PRIVATE, in which case hw_shm_arena_is_shared() returns 0 and
 *   hw_shm_arena_fd() returns -1.
 *
 * Concurrency:
 *   The slot table and bump allocator metadata live inside the shared arena. Writers serialize on
 *   an atomic lock in the header; slot lookups use a lock-free C11 seqlock that performs zero
 *   writes to the mapping, so lookups remain safe on read-only and write-sealed mappings.
 */
#ifndef HOLYWISP_SHM_ARENA_H
#define HOLYWISP_SHM_ARENA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_SHM_ABI_VERSION      1U
#define HW_SHM_READ             (1U << 0)
#define HW_SHM_WRITE            (1U << 1)
#define HW_SHM_CREATE           (1U << 2)
#define HW_SHM_SEALABLE         (1U << 3)
#define HW_SHM_FALLBACK_PRIVATE (1U << 4)

#define HW_SHM_SEAL_SHRINK (1U << 0)
#define HW_SHM_SEAL_GROW   (1U << 1)
#define HW_SHM_SEAL_WRITE  (1U << 2)

// Canonical named slot keys shared by libhw_holt.so and libhw_js2wasm.so.
#define HW_SHM_SLOT_HOLT_FILTER_LISTS "holt.filter_lists"
#define HW_SHM_SLOT_HOLT_FILTER_L1    "holt.filter_l1"
#define HW_SHM_SLOT_HOLT_ACCOUNTS     "holt.accounts"
#define HW_SHM_SLOT_JS2WASM_BYTECODE  "js2wasm.bytecode"
#define HW_SHM_SLOT_JS2WASM_LINEAR    "js2wasm.linear_pool"

typedef struct hw_shm_arena hw_shm_arena;

typedef struct hw_shm_slot_view {
	uint64_t offset;     // Byte offset from hw_shm_arena_base(arena).
	uint64_t len;        // Payload length in bytes.
	uint64_t generation; // Monotonic generation set or incremented on publish.
	uint32_t flags;      // Slot flags (bit 0 = read-only).
	uint32_t reserved;
} hw_shm_slot_view;

// Open or create a host-owned shared memory arena. Returns NULL on failure and writes a
// NUL-terminated error message into err[0..err_cap) when err is non-NULL and err_cap > 0.
// If a segment already exists at `name` with a non-HWSM header magic, returns NULL with
// errno = EEXIST without unlinking the foreign segment.
hw_shm_arena *hw_shm_arena_open(const char *name, size_t size_bytes, uint32_t flags, char *err, size_t err_cap);

// Mapped base address of the arena, or NULL if arena is NULL.
void *hw_shm_arena_base(const hw_shm_arena *arena);

// Total mapped byte size of the arena, or 0 if arena is NULL.
size_t hw_shm_arena_size(const hw_shm_arena *arena);

// Backing shared-memory descriptor (>= 0), or -1 for a private fallback mapping.
int hw_shm_arena_fd(const hw_shm_arena *arena);

// Returns 1 if the arena is backed by a real cross-process shared mapping, 0 if private.
int hw_shm_arena_is_shared(const hw_shm_arena *arena);

// Aligned bump allocation inside the arena. Writes the base-relative byte offset to *offset_out
// when non-NULL. Returns NULL if the arena is read-only, sealed against allocation, align is not
// a power of two, or space is exhausted.
void *hw_shm_arena_alloc(hw_shm_arena *arena, size_t size, size_t align, uint64_t *offset_out);

// Apply HW_SHM_SEAL_* flags to the arena. HW_SHM_SEAL_SHRINK blocks further allocations,
// HW_SHM_SEAL_GROW forbids growing the arena, and HW_SHM_SEAL_WRITE marks the mapping read-only.
// Returns 0 on success, -1 with errno on failure.
int hw_shm_arena_seal(hw_shm_arena *arena, uint32_t seal_flags);

// Publish or update a named slot in the shared slot table. Passing gen > 0 sets the generation to
// gen; passing gen == 0 increments the slot's previous generation (starting at 1).
// Returns 0 on success, -1 with errno on failure.
int hw_shm_arena_publish_slot(hw_shm_arena *arena, const char *slot_name, uint64_t offset, uint64_t len, uint64_t gen);

// Look up a named slot into *out without writing to the arena mapping.
// Returns 0 on hit, -1 with errno (ENOENT on miss) on failure.
int hw_shm_arena_lookup_slot(const hw_shm_arena *arena, const char *slot_name, hw_shm_slot_view *out);

// Unmap and release the arena handle. If this handle created the named shared segment, unlinks
// the name so no orphaned segment remains after all handles close.
void hw_shm_arena_close(hw_shm_arena *arena);

#ifdef __cplusplus
}
#endif

#endif // HOLYWISP_SHM_ARENA_H
