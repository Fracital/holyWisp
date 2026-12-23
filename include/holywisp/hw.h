/*
 * holywisp/hw.h - project-wide macros, error codes and tiny helpers every module uses.
 */
#ifndef HOLYWISP_HW_H
#define HOLYWISP_HW_H

#include <stddef.h>
#include <stdint.h>

#ifndef HW_VERSION
#define HW_VERSION "0.5.10" // overridden by CMakeLists.txt PROJECT_VERSION
#endif
#ifndef HW_VERSION_SUFFIX
#define HW_VERSION_SUFFIX "" // set at build time to a git commit, e.g. "+abc123"
#endif

// Clang 18 through 21 (including Zig's older bundled LLVM) can be told to leave 512-bit vectors
// off, and a function that asks for avx512f then has to ask for evex512 too. Clang 22+ removed
// the evex512 target feature, and older Clang and GCC never needed it, so for them it is empty.
// Used as target(HW_EVEX512 "avx512f,...").
#if defined(__clang__) && __clang_major__ >= 18 && __clang_major__ < 22
#define HW_EVEX512 "evex512,"
#else
#define HW_EVEX512 ""
#endif

#define HW_UNUSED                        __attribute__((unused))
#define HW_MUST_USE                      __attribute__((warn_unused_result)) // dropping the result is a bug
#define HW_PRINTF(fmt_index, args_index) __attribute__((format(printf, fmt_index, args_index)))
#define HW_LIKELY(x)                     __builtin_expect(!!(x), 1)
#define HW_UNLIKELY(x)                   __builtin_expect(!!(x), 0)

#define HW_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define HW_MIN(a, b)    ((a) < (b) ? (a) : (b))
#define HW_MAX(a, b)    ((a) > (b) ? (a) : (b))

// Negative return codes for functions where errno has nothing useful to say.
enum hw_err {
	HW_OK = 0,
	HW_ERR_INVALID = -1,  // malformed input
	HW_ERR_AGAIN = -2,    // need more input
	HW_ERR_NOMEM = -3,    // allocation failed
	HW_ERR_TOOBIG = -4,   // input exceeds a configured limit
	HW_ERR_CLOSED = -5,   // the peer or the object is closed
	HW_ERR_TIMEOUT = -6,  // waited too long
	HW_ERR_PROTOCOL = -7, // the peer violated the protocol
	HW_ERR_IO = -8        // a system call failed; errno is set
};

// CLOCK_MONOTONIC in milliseconds, and the same clock in microseconds (hw_now_us() / 1000 is
// hw_now_ms() when both are read in the same millisecond).
uint64_t hw_now_ms(void);
uint64_t hw_now_us(void);
int hw_set_nonblock(int fd);
int hw_set_cloexec(int fd);

// Zero sensitive memory (keys, passwords, PEM blobs) without dead-store elimination.
static inline void hw_memzero(void *p, size_t n) {
	if (!p || n == 0) return;
	volatile uint8_t *vp = (volatile uint8_t *)p;
	while (n--) *vp++ = 0;
}

#endif
