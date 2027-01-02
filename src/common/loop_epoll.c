/*
 * loop_backend.h on epoll (Linux). An event carries (fd, generation) in its user data, and the
 * wakeup is an eventfd. A wait shorter than forever and longer than nothing is epoll_pwait2's
 * (Linux 5.11), whose timeout is a timespec: epoll_wait's is in milliseconds, and a pacer that
 * releases a few datagrams every hundred microseconds cannot wait for one of those.
 */
#include "holywisp/loop.h"

#include "loop_backend.h"

#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
#include <time.h>
#include <unistd.h>

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>

#define EPOLL_BATCH 512

#if !defined(__SANITIZE_ADDRESS__) && (defined(__x86_64__) || defined(__aarch64__))
#define HW_RAW_SYSCALL 1
#if defined(__x86_64__)
static inline long ep_raw4(long n, long a1, long a2, long a3, long a4) {
	long r;
	register long r10 __asm__("r10") = a4;
	__asm__ __volatile__("syscall" : "=a"(r) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10) : "rcx", "r11", "memory");
	return r;
}
static inline long ep_raw6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
	long r;
	register long r10 __asm__("r10") = a4;
	register long r8 __asm__("r8") = a5;
	register long r9 __asm__("r9") = a6;
	__asm__ __volatile__("syscall"
	                     : "=a"(r)
	                     : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
	                     : "rcx", "r11", "memory");
	return r;
}
#else
static inline long ep_raw4(long n, long a1, long a2, long a3, long a4) {
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a1;
	register long x1 __asm__("x1") = a2;
	register long x2 __asm__("x2") = a3;
	register long x3 __asm__("x3") = a4;
	__asm__ __volatile__("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
	return x0;
}
static inline long ep_raw6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a1;
	register long x1 __asm__("x1") = a2;
	register long x2 __asm__("x2") = a3;
	register long x3 __asm__("x3") = a4;
	register long x4 __asm__("x4") = a5;
	register long x5 __asm__("x5") = a6;
	__asm__ __volatile__("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
	return x0;
}
#endif
static inline int ep_ret(long r) {
	if ((unsigned long)r >= (unsigned long)-4095L) {
		errno = (int)-r;
		return -1;
	}
	return (int)r;
}
#endif

// Called by number: glibc wraps it from 2.35 and musl not at all. The number is one of those every
// architecture shares (after 424); a C library older than its kernel lacks the name.
#ifndef SYS_epoll_pwait2
#define SYS_epoll_pwait2 441
#endif

// Set once epoll_pwait2 is missing: ENOSYS from a kernel before 5.11, EPERM from a seccomp filter
// that does not know it (systemd's @system-service before v249, with SystemCallErrorNumber=EPERM
// as in our unit). From then on a wait is epoll_wait's, rounded up to a millisecond.
static _Atomic int g_pwait2_off;

int hw_poller_open(void) {
	int ep = epoll_create1(EPOLL_CLOEXEC);
	if (ep >= 0 && !atomic_load_explicit(&g_pwait2_off, memory_order_relaxed)) {
		// Whether epoll_pwait2 is there is known before the first wait, so that a caller sizing
		// what it does to the timers' resolution (the WebTransport pacer) knows it from the start.
		struct epoll_event ev;
		struct timespec zero = {0, 0};
		if (syscall(SYS_epoll_pwait2, ep, &ev, 1, &zero, NULL, 0) < 0 && (errno == ENOSYS || errno == EPERM)) {
			atomic_store_explicit(&g_pwait2_off, 1, memory_order_relaxed);
		}
	}
	return ep;
}

unsigned hw_poller_resolution_us(void) {
	return atomic_load_explicit(&g_pwait2_off, memory_order_relaxed) ? 1000 : 1;
}

int hw_poller_wake_open(int fds[2]) {
	int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (fd < 0) return -1;
	fds[0] = fd;
	fds[1] = fd;
	return 0;
}

int hw_poller_set(int poller, int fd, int fresh, unsigned old, unsigned events, uint32_t gen) {
	struct epoll_event ev;
	// A peer's half-close is reported as readable, because reading is how it is noticed, and so
	// only while reading is wanted: the condition never clears, and an fd whose reads are paused
	// would otherwise wake the loop for as long as the pause lasts.
	uint32_t ev_bits = ((events & HW_EV_READ) ? (EPOLLIN | EPOLLRDHUP) : 0u) | ((events & HW_EV_WRITE) ? EPOLLOUT : 0u) |
	                   ((events & HW_EV_EDGE) ? EPOLLET : 0u);
	ev.events = ev_bits;
	ev.data.u64 = (uint64_t)fd << 32 | gen;
#ifdef HW_RAW_SYSCALL
	return ep_ret(ep_raw4(SYS_epoll_ctl, poller, fresh ? EPOLL_CTL_ADD : EPOLL_CTL_MOD, fd, (long)&ev));
#else
	return epoll_ctl(poller, fresh ? EPOLL_CTL_ADD : EPOLL_CTL_MOD, fd, &ev);
#endif
}

void hw_poller_del(int poller, int fd, unsigned events) {
#ifdef HW_RAW_SYSCALL
	(void)ep_raw4(SYS_epoll_ctl, poller, EPOLL_CTL_DEL, fd, 0);
#else
	epoll_ctl(poller, EPOLL_CTL_DEL, fd, NULL);
#endif
}

void hw_poller_forget(int poller, int fd, unsigned events) {
	(void)poller;
	(void)fd;
	(void)events;
}

static int poller_epoll_wait(int poller, struct epoll_event *events, int max, int64_t timeout_us) {
	// Only use epoll_pwait2 (timespec + kernel hrtimer) for sub-2ms microsecond waits; coarse
	// millisecond waits (e.g. 500ms heartbeat) use cheaper epoll_wait.
	if (timeout_us > 0 && timeout_us < 2000 && !atomic_load_explicit(&g_pwait2_off, memory_order_relaxed)) {
		struct timespec ts = {.tv_sec = (time_t)(timeout_us / 1000000), .tv_nsec = (long)(timeout_us % 1000000) * 1000};
#ifdef HW_RAW_SYSCALL
		int n = ep_ret(ep_raw6(SYS_epoll_pwait2, poller, (long)events, max, (long)&ts, 0, 0));
#else
		int n = (int)syscall(SYS_epoll_pwait2, poller, events, max, &ts, NULL, 0);
#endif
		if (n >= 0 || (errno != ENOSYS && errno != EPERM)) return n;
		atomic_store_explicit(&g_pwait2_off, 1, memory_order_relaxed);
	}
	int ms = timeout_us < 0 ? -1 : (timeout_us == 0 ? 0 : (int)((timeout_us + 999) / 1000));
#ifdef HW_RAW_SYSCALL
#if defined(__x86_64__) && defined(SYS_epoll_wait)
	// Skip the kernel sigmask check on x86_64 when no signal mask is passed.
	return ep_ret(ep_raw4(SYS_epoll_wait, poller, (long)events, max, ms));
#else
	return ep_ret(ep_raw6(SYS_epoll_pwait, poller, (long)events, max, ms, 0, 8));
#endif
#else
	return epoll_wait(poller, events, max, ms);
#endif
}

int hw_poller_wait(int poller, hw_poll_event *out, int max, int64_t timeout_us) {
	struct epoll_event events[EPOLL_BATCH];
	int n = poller_epoll_wait(poller, events, max < EPOLL_BATCH ? max : EPOLL_BATCH, timeout_us);
	if (n <= 0) return n;
	for (int i = 0; i < n; i++) {
		// NOLINTNEXTLINE(clang-analyzer-core.uninitialized.Assign) -- filled by epoll_pwait2/epoll_wait syscall
		uint32_t e = events[i].events;
		uint64_t u = events[i].data.u64;
		// Branchless bit-pack: EPOLLIN(0)->READ(0), EPOLLOUT(2)->WRITE(1), EPOLLERR(3)->ERROR(2),
		// EPOLLHUP(4)->HUP(3), EPOLLRDHUP(13)->READ|RDHUP.
		unsigned ev = (e & 1u) | ((e & 0x1cu) >> 1) | (((e >> 13) & 1u) * (HW_EV_READ | HW_EV_RDHUP));
		out[i].fd = (int)(u >> 32);
		out[i].gen = (uint32_t)u;
		out[i].events = ev;
	}
	return n;
}

int hw_poller_connect_error_event(void) {
	return 1;
}

int hw_poller_has_edge(void) {
	return 1;
}
