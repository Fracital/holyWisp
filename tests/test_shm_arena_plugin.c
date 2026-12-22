/*
 * tests/test_shm_arena_plugin.c - Real shared library loaded with dlopen(..., RTLD_NOW | RTLD_LOCAL)
 * to prove that an RTLD_LOCAL module resolves all hw_shm_arena_* symbols from the host executable
 * via dlsym(RTLD_DEFAULT, ...) and completes a full arena round trip through those pointers.
 */
#include "holywisp/shm_arena.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef struct plugin_shm_syms {
	hw_shm_arena *(*open)(const char *name, size_t size_bytes, uint32_t flags, char *err, size_t err_cap);
	void *(*base)(const hw_shm_arena *arena);
	size_t (*size)(const hw_shm_arena *arena);
	int (*fd)(const hw_shm_arena *arena);
	int (*is_shared)(const hw_shm_arena *arena);
	void *(*alloc)(hw_shm_arena *arena, size_t size, size_t align, uint64_t *offset_out);
	int (*seal)(hw_shm_arena *arena, uint32_t seal_flags);
	int (*publish_slot)(hw_shm_arena *arena, const char *slot_name, uint64_t offset, uint64_t len, uint64_t gen);
	int (*lookup_slot)(const hw_shm_arena *arena, const char *slot_name, hw_shm_slot_view *out);
	void (*close)(hw_shm_arena *arena);
} plugin_shm_syms;

static int resolve_sym(void *dst, size_t sz, const char *name, char *err, size_t err_cap) {
	void *sym = dlsym(RTLD_DEFAULT, name);
	if (!sym) {
		if (err && err_cap > 0) snprintf(err, err_cap, "dlsym(RTLD_DEFAULT, \"%s\") returned NULL", name);
		return -1;
	}
	memcpy(dst, &sym, sz);
	return 0;
}

int hw_shm_plugin_roundtrip(const char *arena_name, char *err, size_t err_cap);

int hw_shm_plugin_roundtrip(const char *arena_name, char *err, size_t err_cap) {
	plugin_shm_syms s;
	memset(&s, 0, sizeof(s));

	if (resolve_sym(&s.open, sizeof(s.open), "hw_shm_arena_open", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.base, sizeof(s.base), "hw_shm_arena_base", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.size, sizeof(s.size), "hw_shm_arena_size", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.fd, sizeof(s.fd), "hw_shm_arena_fd", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.is_shared, sizeof(s.is_shared), "hw_shm_arena_is_shared", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.alloc, sizeof(s.alloc), "hw_shm_arena_alloc", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.seal, sizeof(s.seal), "hw_shm_arena_seal", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.publish_slot, sizeof(s.publish_slot), "hw_shm_arena_publish_slot", err, err_cap) != 0) {
		return -1;
	}
	if (resolve_sym(&s.lookup_slot, sizeof(s.lookup_slot), "hw_shm_arena_lookup_slot", err, err_cap) != 0) return -1;
	if (resolve_sym(&s.close, sizeof(s.close), "hw_shm_arena_close", err, err_cap) != 0) return -1;

	hw_shm_arena *a = s.open(arena_name, 65536U, HW_SHM_CREATE | HW_SHM_READ | HW_SHM_WRITE, err, err_cap);
	if (!a) return -1;

	if (!s.base(a) || s.size(a) != 65536U || s.fd(a) < 0 || s.is_shared(a) != 1) {
		if (err && err_cap > 0) snprintf(err, err_cap, "unexpected arena metadata from host symbols");
		s.close(a);
		return -1;
	}

	uint64_t off = 0;
	const char payload[] = "rtld-local-dlsym-roundtrip-ok";
	void *ptr = s.alloc(a, sizeof(payload), 32U, &off);
	if (!ptr || (off % 32U) != 0U) {
		if (err && err_cap > 0) snprintf(err, err_cap, "alloc failed or misaligned");
		s.close(a);
		return -1;
	}
	memcpy(ptr, payload, sizeof(payload));

	if (s.publish_slot(a, HW_SHM_SLOT_HOLT_FILTER_L1, off, sizeof(payload), 5U) != 0) {
		if (err && err_cap > 0) snprintf(err, err_cap, "publish_slot failed");
		s.close(a);
		return -1;
	}

	hw_shm_slot_view view;
	memset(&view, 0, sizeof(view));
	if (s.lookup_slot(a, HW_SHM_SLOT_HOLT_FILTER_L1, &view) != 0 || view.offset != off || view.len != sizeof(payload) ||
	    view.generation != 5U) {
		if (err && err_cap > 0) snprintf(err, err_cap, "lookup_slot mismatch");
		s.close(a);
		return -1;
	}

	const char *readback = (const char *)s.base(a) + view.offset;
	if (memcmp(readback, payload, sizeof(payload)) != 0) {
		if (err && err_cap > 0) snprintf(err, err_cap, "payload readback mismatch");
		s.close(a);
		return -1;
	}

	if (s.seal(a, HW_SHM_SEAL_SHRINK | HW_SHM_SEAL_WRITE) != 0) {
		if (err && err_cap > 0) snprintf(err, err_cap, "seal failed");
		s.close(a);
		return -1;
	}

	if (s.alloc(a, 16U, 8U, NULL) != NULL) {
		if (err && err_cap > 0) snprintf(err, err_cap, "alloc succeeded after seal");
		s.close(a);
		return -1;
	}

	// Lookup must still succeed on a write-sealed mapping.
	memset(&view, 0, sizeof(view));
	if (s.lookup_slot(a, HW_SHM_SLOT_HOLT_FILTER_L1, &view) != 0 || view.generation != 5U) {
		if (err && err_cap > 0) snprintf(err, err_cap, "lookup_slot failed after write seal");
		s.close(a);
		return -1;
	}

	s.close(a);
	return 0;
}
