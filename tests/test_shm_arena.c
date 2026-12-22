/*
 * tests/test_shm_arena.c - Contract, cross-process, and RTLD_LOCAL dlsym(RTLD_DEFAULT) proofs
 * for holywisp/shm_arena.h.
 */
#include "holywisp/shm_arena.h"

#include "test.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifdef HW_SHM_PLUGIN_PATH
#include "holywisp/sys.h"

#include <dlfcn.h>

#include <sys/wait.h>
#endif

static void make_arena_name(char *buf, size_t cap, const char *tag) {
	// Keep names under 30 bytes so macOS PSHMNAMLEN (31 with leading '/') accepts them too.
	snprintf(buf, cap, "hw_%s_%lu", tag, (unsigned long)getpid());
}

static void test_contract_shared_arena(void) {
	char name[64];
	make_arena_name(name, sizeof(name), "c1");

	char err[256];
	hw_shm_arena *a = hw_shm_arena_open(name, 65536U, HW_SHM_CREATE | HW_SHM_READ | HW_SHM_WRITE, err, sizeof(err));
	CHECK(a != NULL, "open shared arena failed: %s", err);
	CHECK_EQ(hw_shm_arena_is_shared(a), 1);
	CHECK(hw_shm_arena_fd(a) >= 0, "expected valid fd, got %d", hw_shm_arena_fd(a));
	CHECK(hw_shm_arena_base(a) != NULL, "base must be non-NULL");
	CHECK_EQ(hw_shm_arena_size(a), 65536U);

	uint64_t off1 = 0;
	uint64_t off2 = 0;
	void *p1 = hw_shm_arena_alloc(a, 37U, 16U, &off1);
	void *p2 = hw_shm_arena_alloc(a, 128U, 64U, &off2);
	CHECK(p1 != NULL && p2 != NULL, "aligned allocations must succeed");
	CHECK_EQ(off1 % 16U, 0U);
	CHECK_EQ(off2 % 64U, 0U);
	CHECK_EQ((uintptr_t)p1 % 16U, 0U);
	CHECK_EQ((uintptr_t)p2 % 64U, 0U);
	CHECK(off2 >= off1 + 37U, "allocations overlap: off1=%llu off2=%llu", (unsigned long long)off1,
	      (unsigned long long)off2);
	CHECK(p1 == (uint8_t *)hw_shm_arena_base(a) + off1, "p1 pointer mismatch");
	CHECK(p2 == (uint8_t *)hw_shm_arena_base(a) + off2, "p2 pointer mismatch");

	// Non-power-of-two alignment and overflow/OOM requests must fail cleanly.
	CHECK(hw_shm_arena_alloc(a, 16U, 24U, NULL) == NULL, "non-power-of-two align must fail");
	CHECK(hw_shm_arena_alloc(a, SIZE_MAX - 8U, 64U, NULL) == NULL, "overflow size must fail");
	CHECK(hw_shm_arena_alloc(a, 65536U, 8U, NULL) == NULL, "oversize alloc must fail");

	// Publish and look up a canonical slot, then republish with a new generation.
	CHECK_EQ(hw_shm_arena_publish_slot(a, HW_SHM_SLOT_HOLT_FILTER_LISTS, off1, 37U, 1U), 0);
	hw_shm_slot_view v;
	memset(&v, 0, sizeof(v));
	CHECK_EQ(hw_shm_arena_lookup_slot(a, HW_SHM_SLOT_HOLT_FILTER_LISTS, &v), 0);
	CHECK_EQ(v.offset, off1);
	CHECK_EQ(v.len, 37U);
	CHECK_EQ(v.generation, 1U);

	CHECK_EQ(hw_shm_arena_publish_slot(a, HW_SHM_SLOT_HOLT_FILTER_LISTS, off2, 128U, 42U), 0);
	memset(&v, 0, sizeof(v));
	CHECK_EQ(hw_shm_arena_lookup_slot(a, HW_SHM_SLOT_HOLT_FILTER_LISTS, &v), 0);
	CHECK_EQ(v.offset, off2);
	CHECK_EQ(v.len, 128U);
	CHECK_EQ(v.generation, 42U);

	// gen == 0 auto-increments the previous generation.
	CHECK_EQ(hw_shm_arena_publish_slot(a, HW_SHM_SLOT_HOLT_FILTER_LISTS, off2, 128U, 0U), 0);
	CHECK_EQ(hw_shm_arena_lookup_slot(a, HW_SHM_SLOT_HOLT_FILTER_LISTS, &v), 0);
	CHECK_EQ(v.generation, 43U);

	// Unknown slot returns -1 with ENOENT.
	errno = 0;
	CHECK_EQ(hw_shm_arena_lookup_slot(a, HW_SHM_SLOT_JS2WASM_LINEAR, &v), -1);
	CHECK_EQ(errno, ENOENT);

	// Seal shrink: further allocations must fail, while slot publish still works until SEAL_WRITE.
	CHECK_EQ(hw_shm_arena_seal(a, HW_SHM_SEAL_SHRINK | HW_SHM_SEAL_GROW), 0);
	CHECK(hw_shm_arena_alloc(a, 16U, 8U, NULL) == NULL, "alloc must fail after HW_SHM_SEAL_SHRINK");
	CHECK_EQ(hw_shm_arena_publish_slot(a, HW_SHM_SLOT_HOLT_ACCOUNTS, off1, 37U, 3U), 0);

	// Seal write: mapping becomes read-only; publish fails, lookup still succeeds.
	CHECK_EQ(hw_shm_arena_seal(a, HW_SHM_SEAL_WRITE), 0);
	CHECK_EQ(hw_shm_arena_publish_slot(a, HW_SHM_SLOT_HOLT_ACCOUNTS, off1, 37U, 4U), -1);
	memset(&v, 0, sizeof(v));
	CHECK_EQ(hw_shm_arena_lookup_slot(a, HW_SHM_SLOT_HOLT_ACCOUNTS, &v), 0);
	CHECK_EQ(v.offset, off1);
	CHECK_EQ(v.len, 37U);
	CHECK_EQ(v.generation, 3U);

	hw_shm_arena_close(a);
}

static void test_private_fallback_and_errors(void) {
	char err[128];
	memset(err, 0, sizeof(err));

	// Opening a missing segment without HW_SHM_CREATE or HW_SHM_FALLBACK_PRIVATE must fail with err.
	hw_shm_arena *missing = hw_shm_arena_open("hw_no_such_arena_99999", 65536U, HW_SHM_READ | HW_SHM_WRITE, err,
	                                          sizeof(err));
	CHECK(missing == NULL, "missing arena without create must fail");
	CHECK(err[0] != '\0', "error buffer must be populated on failure");

	// Small err_cap must never overflow.
	char tiny[12];
	memset(tiny, 0x5A, sizeof(tiny));
	hw_shm_arena *bad = hw_shm_arena_open("hw_bad", 64U, HW_SHM_CREATE | HW_SHM_WRITE, tiny, 8U);
	CHECK(bad == NULL, "too-small arena must fail");
	CHECK(tiny[0] != '\0' && tiny[7] == '\0', "tiny err buffer must be NUL-terminated at cap-1");
	CHECK_EQ((unsigned char)tiny[8], 0x5AU);

	// Explicit private fallback: is_shared == 0, fd == -1, full API works.
	memset(err, 0, sizeof(err));
	hw_shm_arena *priv = hw_shm_arena_open(NULL, 32768U, HW_SHM_READ | HW_SHM_WRITE | HW_SHM_FALLBACK_PRIVATE, err,
	                                       sizeof(err));
	CHECK(priv != NULL, "private fallback open failed: %s", err);
	CHECK_EQ(hw_shm_arena_is_shared(priv), 0);
	CHECK_EQ(hw_shm_arena_fd(priv), -1);
	CHECK_EQ(hw_shm_arena_size(priv), 32768U);

	uint64_t off = 0;
	void *p = hw_shm_arena_alloc(priv, 64U, 32U, &off);
	CHECK(p != NULL && (off % 32U) == 0U, "private arena alloc failed");
	CHECK_EQ(hw_shm_arena_publish_slot(priv, HW_SHM_SLOT_JS2WASM_BYTECODE, off, 64U, 9U), 0);

	hw_shm_slot_view v;
	CHECK_EQ(hw_shm_arena_lookup_slot(priv, HW_SHM_SLOT_JS2WASM_BYTECODE, &v), 0);
	CHECK_EQ(v.offset, off);
	CHECK_EQ(v.len, 64U);
	CHECK_EQ(v.generation, 9U);

	CHECK_EQ(hw_shm_arena_seal(priv, HW_SHM_SEAL_SHRINK | HW_SHM_SEAL_WRITE), 0);
	CHECK(hw_shm_arena_alloc(priv, 16U, 8U, NULL) == NULL, "private alloc after seal must fail");
	CHECK_EQ(hw_shm_arena_lookup_slot(priv, HW_SHM_SLOT_JS2WASM_BYTECODE, &v), 0);
	CHECK_EQ(v.generation, 9U);

	hw_shm_arena_close(priv);
}

#ifdef HW_SHM_PLUGIN_PATH
static void test_cross_process_visibility(void) {
	char name[64];
	make_arena_name(name, sizeof(name), "xp");

	char err[256];
	hw_shm_arena *parent = hw_shm_arena_open(name, 65536U, HW_SHM_CREATE | HW_SHM_READ | HW_SHM_WRITE, err,
	                                         sizeof(err));
	CHECK(parent != NULL, "parent open failed: %s", err);
	CHECK_EQ(hw_shm_arena_is_shared(parent), 1);

	const char parent_msg[] = "parent-seed-bytes-2026";
	const char child_msg[] = "child-cross-process-bytes-2026";

	uint64_t p_off = 0;
	void *p_buf = hw_shm_arena_alloc(parent, sizeof(parent_msg), 16U, &p_off);
	CHECK(p_buf != NULL, "parent alloc failed");
	memcpy(p_buf, parent_msg, sizeof(parent_msg));
	CHECK_EQ(hw_shm_arena_publish_slot(parent, HW_SHM_SLOT_JS2WASM_BYTECODE, p_off, sizeof(parent_msg), 1U), 0);

	pid_t pid = fork();
	CHECK(pid >= 0, "fork failed: errno %d", errno);
	if (pid == 0) {
		char cerr[256];
		hw_shm_arena *child = hw_shm_arena_open(name, 0U, HW_SHM_READ | HW_SHM_WRITE, cerr, sizeof(cerr));
		if (!child || hw_shm_arena_is_shared(child) != 1) _exit(10);

		hw_shm_slot_view v;
		if (hw_shm_arena_lookup_slot(child, HW_SHM_SLOT_JS2WASM_BYTECODE, &v) != 0) _exit(11);
		if (v.generation != 1U || v.len != sizeof(parent_msg)) _exit(12);
		const char *seen = (const char *)hw_shm_arena_base(child) + v.offset;
		if (memcmp(seen, parent_msg, sizeof(parent_msg)) != 0) _exit(13);

		uint64_t c_off = 0;
		void *c_buf = hw_shm_arena_alloc(child, sizeof(child_msg), 32U, &c_off);
		if (!c_buf || (c_off % 32U) != 0U) _exit(14);
		memcpy(c_buf, child_msg, sizeof(child_msg));
		if (hw_shm_arena_publish_slot(child, HW_SHM_SLOT_HOLT_ACCOUNTS, c_off, sizeof(child_msg), 2U) != 0) _exit(15);

		hw_shm_arena_close(child);
		_exit(0);
	}

	int status = 0;
	CHECK_EQ(waitpid(pid, &status, 0), pid);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "child exited abnormally: status=%d code=%d", status,
	      WIFEXITED(status) ? WEXITSTATUS(status) : -1);

	hw_shm_slot_view cv;
	memset(&cv, 0, sizeof(cv));
	CHECK_EQ(hw_shm_arena_lookup_slot(parent, HW_SHM_SLOT_HOLT_ACCOUNTS, &cv), 0);
	CHECK_EQ(cv.generation, 2U);
	CHECK_EQ(cv.len, sizeof(child_msg));
	const char *from_child = (const char *)hw_shm_arena_base(parent) + cv.offset;
	CHECK_STR(from_child, child_msg);

	hw_shm_arena_close(parent);
}

static void test_dlsym_rtld_default_from_rtld_local_so(void) {
	void *dl = dlopen(HW_SHM_PLUGIN_PATH, RTLD_NOW | RTLD_LOCAL);
	CHECK(dl != NULL, "dlopen(%s, RTLD_NOW | RTLD_LOCAL) failed: %s", HW_SHM_PLUGIN_PATH, dlerror());

	void *sym = dlsym(dl, "hw_shm_plugin_roundtrip");
	CHECK(sym != NULL, "dlsym(hw_shm_plugin_roundtrip) failed: %s", dlerror());

	typedef int (*roundtrip_fn)(const char *arena_name, char *err, size_t err_cap);
	roundtrip_fn fn;
	memcpy(&fn, &sym, sizeof(fn));

	char name[64];
	make_arena_name(name, sizeof(name), "dl");
	char err[256];
	memset(err, 0, sizeof(err));

	int rc = fn(name, err, sizeof(err));
	CHECK(rc == 0, "RTLD_LOCAL plugin dlsym(RTLD_DEFAULT) roundtrip failed: %s", err);

	dlclose(dl);
}

static void test_foreign_magic_collision(void) {
	// A leftover POSIX shm segment with a foreign header magic (e.g. Holt's 0x484f4c54 "HOLT"
	// created by an earlier POSIX fallback run) must not silently pin a plugin to the fallback path.
	// hw_shm_arena_open() must refuse to touch or unlink the foreign segment, return NULL with
	// errno = EEXIST, and report the observed magic in err even when the foreign segment is smaller
	// than the requested arena size.
	const uint32_t foreign_magic = 0x484f4c54U; // "HOLT" in little-endian
	const size_t foreign_size = 32768U;
	const size_t requested_size = 65536U;

	char name[64];
	make_arena_name(name, sizeof(name), "fm");

	int created = 0;
	size_t actual = 0;
	int fd = hw_sys_shm_open(name, foreign_size, 1, 1, &created, &actual);
	CHECK(fd >= 0 && created == 1, "failed to seed foreign shm segment: errno %d", errno);

	void *base = hw_sys_shm_map(fd, foreign_size, 1);
	CHECK(base != NULL, "failed to map foreign shm segment: errno %d", errno);
	memset(base, 0, foreign_size);
	memcpy(base, &foreign_magic, sizeof(foreign_magic));
	hw_sys_shm_unmap(base, foreign_size);
	close(fd);

	// 1. Smaller foreign segment (matches the live edge /dev/shm/holt_shared_v1 incident).
	char err[256];
	memset(err, 0, sizeof(err));
	errno = 0;
	hw_shm_arena *a = hw_shm_arena_open(name, requested_size, HW_SHM_CREATE | HW_SHM_READ | HW_SHM_WRITE, err,
	                                    sizeof(err));
	CHECK(a == NULL, "hw_shm_arena_open must reject a foreign-magic segment");
	CHECK_EQ(errno, EEXIST);
	CHECK(strstr(err, "foreign segment magic 0x484f4c54") != NULL, "unexpected error message: %s", err);

	// 2. Same-size foreign segment must also return NULL with EEXIST.
	memset(err, 0, sizeof(err));
	errno = 0;
	a = hw_shm_arena_open(name, foreign_size, HW_SHM_CREATE | HW_SHM_READ | HW_SHM_WRITE, err, sizeof(err));
	CHECK(a == NULL, "hw_shm_arena_open must reject a same-size foreign-magic segment");
	CHECK_EQ(errno, EEXIST);
	CHECK(strstr(err, "foreign segment magic 0x484f4c54") != NULL, "unexpected error message: %s", err);

	// 3. The foreign segment must still exist intact (never unlinked or overwritten).
	int check_created = 0;
	size_t check_size = 0;
	int check_fd = hw_sys_shm_open(name, 0U, 0, 0, &check_created, &check_size);
	CHECK(check_fd >= 0 && check_size == foreign_size, "foreign segment was removed or resized");
	void *check_base = hw_sys_shm_map(check_fd, foreign_size, 0);
	CHECK(check_base != NULL, "failed to re-map foreign segment");
	uint32_t seen_magic = 0U;
	memcpy(&seen_magic, check_base, sizeof(seen_magic));
	CHECK_EQ(seen_magic, foreign_magic);
	hw_sys_shm_unmap(check_base, foreign_size);
	close(check_fd);

	(void)hw_sys_shm_unlink(name);
}

static void test_size_mismatch_distinct_from_collision(void) {
	// An existing valid HWSM arena smaller than requested must fail with EINVAL and a size error,
	// distinct from EEXIST (foreign-magic collision) and ENOENT (absent segment).
	char name[64];
	make_arena_name(name, sizeof(name), "sz");

	char err[256];
	hw_shm_arena *small = hw_shm_arena_open(name, 32768U, HW_SHM_CREATE | HW_SHM_READ | HW_SHM_WRITE, err, sizeof(err));
	CHECK(small != NULL, "failed to create valid small arena: %s", err);

	memset(err, 0, sizeof(err));
	errno = 0;
	hw_shm_arena *larger = hw_shm_arena_open(name, 65536U, HW_SHM_CREATE | HW_SHM_READ | HW_SHM_WRITE, err,
	                                         sizeof(err));
	CHECK(larger == NULL, "opening small valid arena with larger size must fail");
	CHECK_EQ(errno, EINVAL);
	CHECK(strstr(err, "existing segment size 32768 is smaller than requested 65536") != NULL,
	      "unexpected size error message: %s", err);

	// Attaching with size_bytes == 0 accepts the existing arena size without growing it.
	memset(err, 0, sizeof(err));
	hw_shm_arena *attach = hw_shm_arena_open(name, 0U, HW_SHM_READ | HW_SHM_WRITE, err, sizeof(err));
	CHECK(attach != NULL, "attaching with size_bytes=0 must succeed: %s", err);
	CHECK_EQ(hw_shm_arena_size(attach), 32768U);

	hw_shm_arena_close(attach);
	hw_shm_arena_close(small);
}
#endif

int main(void) {
	RUN(test_contract_shared_arena);
	RUN(test_private_fallback_and_errors);
#ifdef HW_SHM_PLUGIN_PATH
	RUN(test_cross_process_visibility);
	RUN(test_dlsym_rtld_default_from_rtld_local_so);
	RUN(test_foreign_magic_collision);
	RUN(test_size_mismatch_distinct_from_collision);
#endif
	return 0;
}
