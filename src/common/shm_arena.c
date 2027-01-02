/*
 * src/common/shm_arena.c - Portable host-owned shared memory arena implementation.
 *
 * All OS-specific backing operations (shm_open, mmap, mprotect, F_ADD_SEALS) live behind
 * holywisp/sys.h. This file holds only portable C11 layout, overflow-safe aligned bump
 * allocation, lock-free seqlock slot lookup, and seal enforcement.
 */
#include "holywisp/shm_arena.h"

#include "holywisp/sys.h"

#include <errno.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HW_SHM_HDR_MAGIC     0x4857534DU // "HWSM"
#define HW_SHM_MAX_SLOTS     64U
#define HW_SHM_SLOT_NAME_MAX 64U
#define HW_SHM_HDR_ALIGN     64U
#define HW_SHM_ALL_SEALS     (HW_SHM_SEAL_SHRINK | HW_SHM_SEAL_GROW | HW_SHM_SEAL_WRITE)

// Stored inside the shared arena mapping; every field uses fixed-width types and C11 atomics so
// sibling processes mapping the segment at different virtual addresses agree on the layout.
typedef struct hw_shm_slot_entry {
	_Atomic uint64_t seq; // Odd while a writer is mutating this slot; even when stable.
	uint64_t offset;
	uint64_t len;
	uint64_t generation;
	uint32_t flags;
	uint32_t reserved;
	char name[HW_SHM_SLOT_NAME_MAX];
} hw_shm_slot_entry;

typedef struct hw_shm_hdr {
	_Atomic uint32_t magic; // Written last with release ordering once initialization finishes.
	uint32_t abi_version;
	uint64_t total_size;
	_Atomic uint64_t used_offset;
	_Atomic uint32_t seals;
	_Atomic uint32_t writer_lock;
	_Atomic uint32_t slot_count;
	uint32_t reserved;
	hw_shm_slot_entry slots[HW_SHM_MAX_SLOTS];
} hw_shm_hdr;

struct hw_shm_arena {
	void *base;
	size_t size;
	int fd;
	int is_shared;
	int writable;
	int unlink_on_close;
	uint32_t seals;
	char name[256];
};

static size_t arena_header_bytes(void) {
	size_t raw = sizeof(hw_shm_hdr);
	size_t rem = raw % HW_SHM_HDR_ALIGN;
	return rem ? (raw + (HW_SHM_HDR_ALIGN - rem)) : raw;
}

static void arena_set_err(char *err, size_t err_cap, const char *fmt, ...) {
	if (!err || err_cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(err, err_cap, fmt, ap);
	va_end(ap);
	if (n < 0) err[0] = '\0';
}

static inline void shm_cpu_pause(void) {
#if defined(__x86_64__)
	__builtin_ia32_pause();
#endif
}

static inline void hdr_lock_writers(hw_shm_hdr *hdr) {
	uint32_t expected = 0;
	if (__builtin_expect(atomic_compare_exchange_strong_explicit(&hdr->writer_lock, &expected, 1U, memory_order_acquire,
	                                                             memory_order_relaxed),
	                     1)) {
		return;
	}
	// Contended TTAS spinlock: read-only spin avoids exclusive cache-line bouncing.
	for (;;) {
		while (atomic_load_explicit(&hdr->writer_lock, memory_order_relaxed) != 0U) shm_cpu_pause();
		expected = 0;
		if (atomic_compare_exchange_weak_explicit(&hdr->writer_lock, &expected, 1U, memory_order_acquire,
		                                          memory_order_relaxed)) {
			return;
		}
	}
}

static inline void hdr_unlock_writers(hw_shm_hdr *hdr) {
	atomic_store_explicit(&hdr->writer_lock, 0U, memory_order_release);
}

static void hdr_init(hw_shm_hdr *hdr, size_t total_size, size_t header_bytes) {
	memset(hdr, 0, header_bytes);
	hdr->abi_version = HW_SHM_ABI_VERSION;
	hdr->total_size = (uint64_t)total_size;
	atomic_store_explicit(&hdr->used_offset, (uint64_t)header_bytes, memory_order_relaxed);
	atomic_store_explicit(&hdr->seals, 0U, memory_order_relaxed);
	atomic_store_explicit(&hdr->writer_lock, 0U, memory_order_relaxed);
	atomic_store_explicit(&hdr->slot_count, 0U, memory_order_relaxed);
	// Release store publishes all preceding header fields to attaching processes.
	atomic_store_explicit(&hdr->magic, HW_SHM_HDR_MAGIC, memory_order_release);
}

static int hdr_wait_ready(const hw_shm_hdr *hdr, uint32_t *magic_out) {
	uint32_t magic = 0U;
	for (int attempt = 0; attempt < 200; attempt++) {
		magic = atomic_load_explicit(&hdr->magic, memory_order_acquire);
		if (magic == HW_SHM_HDR_MAGIC) {
			if (magic_out) *magic_out = magic;
			return 0;
		}
		if (magic != 0U) {
			if (magic_out) *magic_out = magic;
			return -1;
		}
		(void)hw_sys_poll_us(NULL, 0, 1000);
	}
	if (magic_out) *magic_out = magic;
	return -1;
}

hw_shm_arena *hw_shm_arena_open(const char *name, size_t size_bytes, uint32_t flags, char *err, size_t err_cap) {
	if (err && err_cap > 0) err[0] = '\0';

	if ((flags & (HW_SHM_READ | HW_SHM_WRITE)) == 0U) {
		arena_set_err(err, err_cap, "hw_shm_arena_open: flags must include HW_SHM_READ or HW_SHM_WRITE");
		errno = EINVAL;
		return NULL;
	}

	int create = (flags & HW_SHM_CREATE) != 0U;
	int writable = (flags & HW_SHM_WRITE) != 0U;
	int fallback_private = (flags & HW_SHM_FALLBACK_PRIVATE) != 0U;
	size_t hdr_bytes = arena_header_bytes();

	if (create && !writable) {
		arena_set_err(err, err_cap, "hw_shm_arena_open: HW_SHM_CREATE requires HW_SHM_WRITE");
		errno = EINVAL;
		return NULL;
	}
	if (create && size_bytes < hdr_bytes) {
		arena_set_err(err, err_cap, "hw_shm_arena_open: size %zu is smaller than minimum header size %zu", size_bytes,
		              hdr_bytes);
		errno = EINVAL;
		return NULL;
	}

	hw_shm_arena *arena = calloc(1, sizeof(*arena));
	if (!arena) {
		arena_set_err(err, err_cap, "hw_shm_arena_open: out of memory");
		errno = ENOMEM;
		return NULL;
	}
	arena->fd = -1;

	int use_private = 0;
	int created = 0;
	size_t map_size = size_bytes;
	int shm_err = 0;

	if (!name || !name[0]) {
		if (!fallback_private) {
			arena_set_err(err, err_cap, "hw_shm_arena_open: arena name must be non-empty");
			free(arena);
			errno = EINVAL;
			return NULL;
		}
		use_private = 1;
	} else {
		size_t actual_size = 0;
		int fd = hw_sys_shm_open(name, size_bytes, create, writable, &created, &actual_size);
		if (fd < 0) {
			shm_err = errno;
			if (!fallback_private) {
				arena_set_err(err, err_cap, "hw_shm_arena_open(%s): shared segment open failed: %s", name,
				              strerror(shm_err));
				free(arena);
				errno = shm_err;
				return NULL;
			}
			use_private = 1;
		} else {
			if (!created) {
				if (actual_size < hdr_bytes) {
					arena_set_err(err, err_cap, "hw_shm_arena_open(%s): existing segment size %zu is below header %zu",
					              name, actual_size, hdr_bytes);
					close(fd);
					free(arena);
					errno = EINVAL;
					return NULL;
				}
				map_size = actual_size;
			}
			void *base = hw_sys_shm_map(fd, map_size, writable);
			if (!base) {
				int saved = errno;
				close(fd);
				if (created) (void)hw_sys_shm_unlink(name);
				if (!fallback_private) {
					arena_set_err(err, err_cap, "hw_shm_arena_open(%s): mmap failed: %s", name, strerror(saved));
					free(arena);
					errno = saved;
					return NULL;
				}
				use_private = 1;
			} else {
				hw_shm_hdr *hdr = (hw_shm_hdr *)base;
				if (created) {
					hdr_init(hdr, map_size, hdr_bytes);
				} else {
					uint32_t seen_magic = 0U;
					if (hdr_wait_ready(hdr, &seen_magic) != 0) {
						// Never unlink a foreign segment: another live process may own and actively map it.
						// Return EEXIST so callers distinguish a name collision from a missing or invalid arena.
						arena_set_err(err, err_cap,
						              "hw_shm_arena_open(%s): foreign segment magic 0x%08x (expected 0x%08x, size %zu)",
						              name, (unsigned)seen_magic, (unsigned)HW_SHM_HDR_MAGIC, actual_size);
						hw_sys_shm_unmap(base, map_size);
						close(fd);
						free(arena);
						errno = EEXIST;
						return NULL;
					}
					if (hdr->abi_version != HW_SHM_ABI_VERSION || hdr->total_size > (uint64_t)map_size) {
						arena_set_err(err, err_cap, "hw_shm_arena_open(%s): invalid or incompatible arena header",
						              name);
						hw_sys_shm_unmap(base, map_size);
						close(fd);
						free(arena);
						errno = EINVAL;
						return NULL;
					}
					if (size_bytes > 0 && actual_size < size_bytes) {
						arena_set_err(err, err_cap,
						              "hw_shm_arena_open(%s): existing segment size %zu is smaller than requested %zu",
						              name, actual_size, size_bytes);
						hw_sys_shm_unmap(base, map_size);
						close(fd);
						free(arena);
						errno = EINVAL;
						return NULL;
					}
				}
				arena->base = base;
				arena->size = map_size;
				arena->fd = fd;
				arena->is_shared = 1;
				arena->writable = writable;
				arena->unlink_on_close = created;
				arena->seals = atomic_load_explicit(&hdr->seals, memory_order_acquire);
				if (arena->seals & HW_SHM_SEAL_WRITE) {
					if (writable) (void)hw_sys_shm_protect_ro(base, map_size);
					arena->writable = 0;
				}
				int n = snprintf(arena->name, sizeof(arena->name), "%s", name);
				if (n < 0 || (size_t)n >= sizeof(arena->name)) arena->name[0] = '\0';
				return arena;
			}
		}
	}

	// Explicit private fallback path (only reached when HW_SHM_FALLBACK_PRIVATE is set).
	if (use_private) {
		if (size_bytes < hdr_bytes) {
			arena_set_err(err, err_cap, "hw_shm_arena_open: private fallback size %zu is smaller than header %zu",
			              size_bytes, hdr_bytes);
			free(arena);
			errno = EINVAL;
			return NULL;
		}
		void *base = hw_sys_shm_map(-1, size_bytes, 1);
		if (!base) {
			int saved = errno;
			arena_set_err(err, err_cap, "hw_shm_arena_open: private fallback map failed: %s", strerror(saved));
			free(arena);
			errno = saved;
			return NULL;
		}
		hdr_init((hw_shm_hdr *)base, size_bytes, hdr_bytes);
		if (!writable) {
			if (hw_sys_shm_protect_ro(base, size_bytes) != 0) {
				int saved = errno;
				hw_sys_shm_unmap(base, size_bytes);
				arena_set_err(err, err_cap, "hw_shm_arena_open: read-only protect failed: %s", strerror(saved));
				free(arena);
				errno = saved;
				return NULL;
			}
		}
		arena->base = base;
		arena->size = size_bytes;
		arena->fd = -1;
		arena->is_shared = 0;
		arena->writable = writable;
		arena->unlink_on_close = 0;
		arena->seals = 0;
		return arena;
	}

	free(arena);
	return NULL;
}

void *hw_shm_arena_base(const hw_shm_arena *arena) {
	return arena ? arena->base : NULL;
}

size_t hw_shm_arena_size(const hw_shm_arena *arena) {
	return arena ? arena->size : 0U;
}

int hw_shm_arena_fd(const hw_shm_arena *arena) {
	return arena ? arena->fd : -1;
}

int hw_shm_arena_is_shared(const hw_shm_arena *arena) {
	return arena ? arena->is_shared : 0;
}

void *hw_shm_arena_alloc(hw_shm_arena *arena, size_t size, size_t align, uint64_t *offset_out) {
	if (__builtin_expect(!arena || !arena->base || size == 0, 0)) {
		errno = EINVAL;
		return NULL;
	}
	if (__builtin_expect(!arena->writable || (arena->seals & (HW_SHM_SEAL_SHRINK | HW_SHM_SEAL_WRITE)) != 0U, 0)) {
		errno = EACCES;
		return NULL;
	}
	if (align == 0) align = sizeof(void *);
	if (__builtin_expect((align & (align - 1U)) != 0U, 0)) {
		errno = EINVAL;
		return NULL;
	}

	hw_shm_hdr *hdr = (hw_shm_hdr *)arena->base;
	hdr_lock_writers(hdr);

	// Lock acquire synchronizes with hw_shm_arena_seal and prior allocations.
	uint32_t seals = atomic_load_explicit(&hdr->seals, memory_order_relaxed);
	if (__builtin_expect((seals & (HW_SHM_SEAL_SHRINK | HW_SHM_SEAL_WRITE)) != 0U, 0)) {
		arena->seals |= seals;
		hdr_unlock_writers(hdr);
		errno = EACCES;
		return NULL;
	}

	uint64_t cur = atomic_load_explicit(&hdr->used_offset, memory_order_relaxed);
	uint64_t align_u64 = (uint64_t)align;
	uint64_t rem = cur & (align_u64 - 1U);
	uint64_t aligned = cur;
	if (__builtin_expect(rem != 0U, 0)) {
		uint64_t pad = align_u64 - rem;
		if (__builtin_expect(pad > UINT64_MAX - cur, 0)) {
			hdr_unlock_writers(hdr);
			errno = ENOMEM;
			return NULL;
		}
		aligned = cur + pad;
	}
	uint64_t total = hdr->total_size;
	if (__builtin_expect((uint64_t)size > total || aligned > total - (uint64_t)size, 0)) {
		hdr_unlock_writers(hdr);
		errno = ENOMEM;
		return NULL;
	}
	atomic_store_explicit(&hdr->used_offset, aligned + (uint64_t)size, memory_order_relaxed);
	hdr_unlock_writers(hdr);

	if (offset_out) *offset_out = aligned;
	return (uint8_t *)arena->base + aligned;
}

int hw_shm_arena_seal(hw_shm_arena *arena, uint32_t seal_flags) {
	if (!arena || !arena->base || seal_flags == 0U || (seal_flags & ~HW_SHM_ALL_SEALS) != 0U) {
		errno = EINVAL;
		return -1;
	}
	if (!arena->writable) {
		errno = EACCES;
		return -1;
	}

	hw_shm_hdr *hdr = (hw_shm_hdr *)arena->base;
	hdr_lock_writers(hdr);
	uint32_t next_seals = atomic_load_explicit(&hdr->seals, memory_order_relaxed) | seal_flags;
	atomic_store_explicit(&hdr->seals, next_seals, memory_order_release);
	hdr_unlock_writers(hdr);

	// Best-effort kernel fd sealing when backed by a sealable descriptor (e.g. memfd).
	if (arena->fd >= 0) (void)hw_sys_shm_seal_fd(arena->fd, seal_flags);

	if (seal_flags & HW_SHM_SEAL_WRITE) {
		if (hw_sys_shm_protect_ro(arena->base, arena->size) != 0) return -1;
		arena->writable = 0;
	}
	arena->seals = next_seals;
	return 0;
}

int hw_shm_arena_publish_slot(hw_shm_arena *arena, const char *slot_name, uint64_t offset, uint64_t len, uint64_t gen) {
	if (!arena || !arena->base || !slot_name || !slot_name[0]) {
		errno = EINVAL;
		return -1;
	}
	size_t name_len = strlen(slot_name);
	if (name_len >= HW_SHM_SLOT_NAME_MAX) {
		errno = ENAMETOOLONG;
		return -1;
	}
	if (!arena->writable || (arena->seals & HW_SHM_SEAL_WRITE) != 0U) {
		errno = EACCES;
		return -1;
	}
	if (offset > (uint64_t)arena->size || len > (uint64_t)arena->size - offset) {
		errno = EINVAL;
		return -1;
	}

	hw_shm_hdr *hdr = (hw_shm_hdr *)arena->base;
	hdr_lock_writers(hdr);

	uint32_t seals = atomic_load_explicit(&hdr->seals, memory_order_relaxed);
	if (__builtin_expect((seals & HW_SHM_SEAL_WRITE) != 0U, 0)) {
		arena->seals |= seals;
		hdr_unlock_writers(hdr);
		errno = EACCES;
		return -1;
	}

	uint32_t count = atomic_load_explicit(&hdr->slot_count, memory_order_relaxed);
	if (count > HW_SHM_MAX_SLOTS) count = HW_SHM_MAX_SLOTS;

	hw_shm_slot_entry *slot = NULL;
	int is_new = 0;
	char first = slot_name[0];
	size_t match_len = name_len + 1U;
	for (uint32_t i = 0; i < count; i++) {
		if (hdr->slots[i].name[0] == first && memcmp(hdr->slots[i].name, slot_name, match_len) == 0) {
			slot = &hdr->slots[i];
			break;
		}
	}
	if (!slot) {
		if (count >= HW_SHM_MAX_SLOTS) {
			hdr_unlock_writers(hdr);
			errno = ENOSPC;
			return -1;
		}
		slot = &hdr->slots[count];
		is_new = 1;
	}

	uint64_t cur_seq = atomic_load_explicit(&slot->seq, memory_order_relaxed);
	// Odd sequence marks an in-flight update so lock-free readers retry until even.
	atomic_store_explicit(&slot->seq, cur_seq + 1U, memory_order_release);
	atomic_thread_fence(memory_order_release);

	if (is_new) {
		memcpy(slot->name, slot_name, name_len + 1U);
		slot->generation = (gen != 0U) ? gen : 1U;
	} else {
		slot->generation = (gen != 0U) ? gen : (slot->generation + 1U);
	}
	slot->offset = offset;
	slot->len = len;
	slot->flags = 0U;
	slot->reserved = 0U;

	atomic_store_explicit(&slot->seq, cur_seq + 2U, memory_order_release);
	if (is_new) atomic_store_explicit(&hdr->slot_count, count + 1U, memory_order_release);

	hdr_unlock_writers(hdr);
	return 0;
}

int hw_shm_arena_lookup_slot(const hw_shm_arena *arena, const char *slot_name, hw_shm_slot_view *out) {
	if (__builtin_expect(!arena || !arena->base || !slot_name || !slot_name[0] || !out, 0)) {
		errno = EINVAL;
		return -1;
	}
	size_t name_len = strlen(slot_name);
	if (__builtin_expect(name_len >= HW_SHM_SLOT_NAME_MAX, 0)) {
		errno = ENOENT;
		return -1;
	}
	size_t match_len = name_len + 1U;
	char first = slot_name[0];

	const hw_shm_hdr *hdr = (const hw_shm_hdr *)arena->base;
	uint32_t count = atomic_load_explicit(&hdr->slot_count, memory_order_acquire);
	if (count > HW_SHM_MAX_SLOTS) count = HW_SHM_MAX_SLOTS;

	for (uint32_t i = 0; i < count; i++) {
		const hw_shm_slot_entry *slot = &hdr->slots[i];
		for (int attempt = 0; attempt < 1024; attempt++) {
			uint64_t s1 = atomic_load_explicit(&slot->seq, memory_order_acquire);
			if (__builtin_expect(s1 == 0U, 0)) break;
			if (__builtin_expect((s1 & 1U) != 0U, 0)) {
				shm_cpu_pause();
				continue;
			}

			// Check name directly before snapshotting payload fields or issuing the trailing fence.
			// match_len <= HW_SHM_SLOT_NAME_MAX keeps reads strictly within slot->name[64].
			if (slot->name[0] != first || memcmp(slot->name, slot_name, match_len) != 0) {
				uint64_t s2 = atomic_load_explicit(&slot->seq, memory_order_relaxed);
				if (__builtin_expect(s1 != s2, 0)) continue;
				break;
			}

			hw_shm_slot_view snap;
			snap.offset = slot->offset;
			snap.len = slot->len;
			snap.generation = slot->generation;
			snap.flags = slot->flags;
			snap.reserved = slot->reserved;

			atomic_thread_fence(memory_order_acquire);
			uint64_t s2 = atomic_load_explicit(&slot->seq, memory_order_relaxed);
			if (__builtin_expect(s1 != s2, 0)) continue;

			*out = snap;
			return 0;
		}
	}

	errno = ENOENT;
	return -1;
}

void hw_shm_arena_close(hw_shm_arena *arena) {
	if (!arena) return;
	if (arena->base) hw_sys_shm_unmap(arena->base, arena->size);
	if (arena->fd >= 0) close(arena->fd);
	if (arena->unlink_on_close && arena->name[0]) (void)hw_sys_shm_unlink(arena->name);
	free(arena);
}
