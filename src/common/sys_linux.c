/*
 * holywisp/sys.h for Linux: every call here is the kernel's own.
 */
#include "holywisp/hw.h"
#include "holywisp/net.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <pthread.h>
#include <pty.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <linux/filter.h>
#include <linux/fs.h>
#include <linux/io_uring.h>
#include <linux/sockios.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netinet/udp.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>

#if !defined(__SANITIZE_ADDRESS__) && !defined(__clang_analyzer__) && (defined(__x86_64__) || defined(__aarch64__))
#define HW_RAW_SYSCALL 1
#if defined(__x86_64__)
static inline long sys_raw1(long n, long a1) {
	long r;
	__asm__ __volatile__("syscall" : "=a"(r) : "a"(n), "D"(a1) : "rcx", "r11", "memory");
	return r;
}
static inline long sys_raw3(long n, long a1, long a2, long a3) {
	long r;
	__asm__ __volatile__("syscall" : "=a"(r) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
	return r;
}
static inline long sys_raw4(long n, long a1, long a2, long a3, long a4) {
	long r;
	register long r10 __asm__("r10") = a4;
	__asm__ __volatile__("syscall" : "=a"(r) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10) : "rcx", "r11", "memory");
	return r;
}
static inline long sys_raw5(long n, long a1, long a2, long a3, long a4, long a5) {
	long r;
	register long r10 __asm__("r10") = a4;
	register long r8 __asm__("r8") = a5;
	__asm__ __volatile__("syscall"
	                     : "=a"(r)
	                     : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
	                     : "rcx", "r11", "memory");
	return r;
}
static inline long sys_raw6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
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
static inline long sys_raw1(long n, long a1) {
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a1;
	__asm__ __volatile__("svc #0" : "+r"(x0) : "r"(x8) : "memory");
	return x0;
}
static inline long sys_raw3(long n, long a1, long a2, long a3) {
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a1;
	register long x1 __asm__("x1") = a2;
	register long x2 __asm__("x2") = a3;
	__asm__ __volatile__("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
	return x0;
}
static inline long sys_raw4(long n, long a1, long a2, long a3, long a4) {
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a1;
	register long x1 __asm__("x1") = a2;
	register long x2 __asm__("x2") = a3;
	register long x3 __asm__("x3") = a4;
	__asm__ __volatile__("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
	return x0;
}
static inline long sys_raw5(long n, long a1, long a2, long a3, long a4, long a5) {
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a1;
	register long x1 __asm__("x1") = a2;
	register long x2 __asm__("x2") = a3;
	register long x3 __asm__("x3") = a4;
	register long x4 __asm__("x4") = a5;
	__asm__ __volatile__("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
	return x0;
}
static inline long sys_raw6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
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
static inline long sys_ret(long r) {
	if ((unsigned long)r >= (unsigned long)-4095L) {
		errno = (int)-r;
		return -1;
	}
	return r;
}
#endif

int hw_sys_socket(int domain, int type, int protocol, int nonblock) {
#ifdef HW_RAW_SYSCALL
	return (int)sys_ret(sys_raw3(SYS_socket, domain, type | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0), protocol));
#else
	return socket(domain, type | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0), protocol);
#endif
}

int hw_sys_accept(int listen_fd, struct sockaddr *addr, socklen_t *addr_len) {
	return accept4(listen_fd, addr, addr_len, SOCK_NONBLOCK | SOCK_CLOEXEC);
}

ssize_t hw_sys_send_now(int fd, const void *buf, size_t len) {
#ifdef HW_RAW_SYSCALL
	return (ssize_t)sys_ret(sys_raw6(SYS_sendto, fd, (long)buf, (long)len, MSG_DONTWAIT | MSG_NOSIGNAL, 0, 0));
#else
	return send(fd, buf, len, MSG_DONTWAIT | MSG_NOSIGNAL);
#endif
}

int hw_sys_connect(int fd, const struct sockaddr *addr, socklen_t len) {
#ifdef HW_RAW_SYSCALL
	return (int)sys_ret(sys_raw3(SYS_connect, fd, (long)addr, (long)len));
#else
	return connect(fd, addr, len);
#endif
}

ssize_t hw_sys_send(int fd, const void *buf, size_t len, int flags) {
#ifdef HW_RAW_SYSCALL
	return (ssize_t)sys_ret(sys_raw6(SYS_sendto, fd, (long)buf, (long)len, flags, 0, 0));
#else
	return send(fd, buf, len, flags);
#endif
}

ssize_t hw_sys_recv(int fd, void *buf, size_t len, int flags) {
#ifdef HW_RAW_SYSCALL
	return (ssize_t)sys_ret(sys_raw6(SYS_recvfrom, fd, (long)buf, (long)len, flags, 0, 0));
#else
	return recv(fd, buf, len, flags);
#endif
}

ssize_t hw_sys_sendmsg(int fd, const struct msghdr *msg, int flags) {
#ifdef HW_RAW_SYSCALL
	return (ssize_t)sys_ret(sys_raw3(SYS_sendmsg, fd, (long)msg, flags));
#else
	return sendmsg(fd, msg, flags);
#endif
}

void hw_sys_keepalive(int fd, int idle_s, int interval_s, int count) {
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle_s, sizeof(idle_s));
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval_s, sizeof(interval_s));
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
}

int hw_sys_listen_more(int first, const char *host, uint16_t port, int backlog) {
	return hw_listen_tcp(host, port, 1, backlog, NULL);
}

int hw_sys_relay_pipe(int fds[2], size_t want, size_t min, size_t *size) {
	if (pipe2(fds, O_NONBLOCK | O_CLOEXEC) != 0) return -1;
	// Past fs.pipe-user-pages-soft the kernel hands out two-page pipes that cannot be enlarged.
	long sz = fcntl(fds[1], F_SETPIPE_SZ, (int)want);
	if (sz < (long)min) sz = fcntl(fds[1], F_SETPIPE_SZ, (int)min);
	if (sz < (long)min) {
		// EPERM is the same limit refusing an unprivileged resize outright: ENOBUFS, as promised.
		int saved = sz >= 0 || errno == EPERM ? ENOBUFS : errno;
		close(fds[0]);
		close(fds[1]);
		errno = saved;
		return -1;
	}
	*size = (size_t)sz;
	return 0;
}

ssize_t hw_sys_splice(int from, int to, size_t n, int more) {
#ifdef HW_RAW_SYSCALL
	return (ssize_t)sys_ret(
	    sys_raw6(SYS_splice, from, 0, to, 0, (long)n, SPLICE_F_MOVE | SPLICE_F_NONBLOCK | (more ? SPLICE_F_MORE : 0)));
#else
	return splice(from, NULL, to, NULL, n, SPLICE_F_MOVE | SPLICE_F_NONBLOCK | (more ? SPLICE_F_MORE : 0));
#endif
}

int hw_sys_has_close_reset(void) {
	return 1;
}

int hw_sys_close_reset(int fd) {
	// SIOCOUTQ counts what the peer has not acknowledged, sent or not. A close with a zero linger
	// time resets the connection and discards exactly that, so it is asked for only at zero.
	int queued = 1;
	struct linger lg = {.l_onoff = 1, .l_linger = 0};
#ifdef HW_RAW_SYSCALL
	int reset = sys_raw3(SYS_ioctl, fd, (long)SIOCOUTQ, (long)&queued) == 0 && queued == 0 &&
	            sys_raw5(SYS_setsockopt, fd, SOL_SOCKET, SO_LINGER, (long)&lg, (long)sizeof(lg)) == 0;
	(void)sys_raw1(SYS_close, fd);
	return reset;
#else
	int reset = ioctl(fd, SIOCOUTQ, &queued) == 0 && queued == 0 &&
	            setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg)) == 0;
	close(fd);
	return reset;
#endif
}

int hw_sys_tcp_reset_reuse(int fd) {
	int queued = 1;
	struct sockaddr unspec = {.sa_family = AF_UNSPEC};
#ifdef HW_RAW_SYSCALL
	if (sys_raw3(SYS_ioctl, fd, (long)SIOCOUTQ, (long)&queued) != 0 || queued != 0) return 0;
	return sys_raw3(SYS_connect, fd, (long)&unspec, (long)sizeof(unspec)) == 0;
#else
	if (ioctl(fd, SIOCOUTQ, &queued) != 0 || queued != 0) return 0;
	return connect(fd, &unspec, sizeof(unspec)) == 0;
#endif
}

#if defined(IORING_SETUP_DEFER_TASKRUN) && defined(SYS_io_uring_setup) && defined(SYS_io_uring_enter)
#define HW_HAVE_URING_BATCH 1
#define HW_URING_ENTRIES    128u
// Linux 6.7+ enum io_uring_socket_op value (runtime-probed; defined numerically for Linux 6.1 headers).
#define HW_SOCKET_URING_OP_SIOCOUTQ 1u

struct hw_sys_uring {
	int fd;
	int disabled;
	void *sq_ring;
	size_t sq_ring_sz;
	void *cq_ring;
	size_t cq_ring_sz;
	struct io_uring_sqe *sqes;
	size_t sqes_sz;
	_Atomic uint32_t *sq_tail;
	uint32_t *sq_mask;
	uint32_t *sq_array;
	_Atomic uint32_t *cq_head;
	_Atomic uint32_t *cq_tail;
	uint32_t *cq_mask;
	struct io_uring_cqe *cqes;
};

static inline long uring_enter(int fd, unsigned to_submit, unsigned min_complete, unsigned flags) {
#ifdef HW_RAW_SYSCALL
	return sys_raw6(SYS_io_uring_enter, fd, (long)to_submit, (long)min_complete, (long)flags, 0, 0);
#else
	long r = syscall(SYS_io_uring_enter, fd, to_submit, min_complete, flags, NULL, (size_t)0);
	return r < 0 ? -errno : r;
#endif
}

hw_sys_uring *hw_sys_uring_new(void) {
	struct io_uring_params p;
	memset(&p, 0, sizeof(p));
	// No retry without the base flags: a kernel that refuses them (before 6.0) has no socket
	// commands either (6.7), and a ring made there failed the first batch's SIOCOUTQ at preparation.
	// Try IORING_SETUP_DEFER_TASKRUN (6.1+) first, falling back cleanly if the kernel rejects it.
	p.flags =
	    IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_COOP_TASKRUN | IORING_SETUP_DEFER_TASKRUN | IORING_SETUP_SUBMIT_ALL;
	int fd = (int)syscall(SYS_io_uring_setup, HW_URING_ENTRIES, &p);
	if (fd < 0 && errno == EINVAL) {
		memset(&p, 0, sizeof(p));
		p.flags = IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_COOP_TASKRUN | IORING_SETUP_SUBMIT_ALL;
		fd = (int)syscall(SYS_io_uring_setup, HW_URING_ENTRIES, &p);
	}
	if (fd < 0) return NULL;
	hw_sys_uring *ur = calloc(1, sizeof(*ur));
	if (!ur) {
		close(fd);
		return NULL;
	}
	ur->fd = fd;
	size_t sq_sz = p.sq_off.array + p.sq_entries * sizeof(uint32_t);
	size_t cq_sz = p.cq_off.cqes + p.cq_entries * sizeof(struct io_uring_cqe);
	if (p.features & IORING_FEAT_SINGLE_MMAP) {
		if (cq_sz > sq_sz) sq_sz = cq_sz;
		cq_sz = sq_sz;
	}
	ur->sq_ring = mmap(NULL, sq_sz, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd, IORING_OFF_SQ_RING);
	if (ur->sq_ring == MAP_FAILED) {
		ur->sq_ring = NULL;
		hw_sys_uring_free(ur);
		return NULL;
	}
	ur->sq_ring_sz = sq_sz;
	if (p.features & IORING_FEAT_SINGLE_MMAP) {
		ur->cq_ring = ur->sq_ring;
		ur->cq_ring_sz = 0;
	} else {
		ur->cq_ring = mmap(NULL, cq_sz, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd, IORING_OFF_CQ_RING);
		if (ur->cq_ring == MAP_FAILED) {
			ur->cq_ring = NULL;
			hw_sys_uring_free(ur);
			return NULL;
		}
		ur->cq_ring_sz = cq_sz;
	}
	ur->sqes_sz = p.sq_entries * sizeof(struct io_uring_sqe);
	ur->sqes = mmap(NULL, ur->sqes_sz, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd, IORING_OFF_SQES);
	if (ur->sqes == MAP_FAILED) {
		ur->sqes = NULL;
		hw_sys_uring_free(ur);
		return NULL;
	}
	uint8_t *sqb = ur->sq_ring;
	uint8_t *cqb = ur->cq_ring;
	ur->sq_tail = (_Atomic uint32_t *)(sqb + p.sq_off.tail);
	ur->sq_mask = (uint32_t *)(sqb + p.sq_off.ring_mask);
	ur->sq_array = (uint32_t *)(sqb + p.sq_off.array);
	ur->cq_head = (_Atomic uint32_t *)(cqb + p.cq_off.head);
	ur->cq_tail = (_Atomic uint32_t *)(cqb + p.cq_off.tail);
	ur->cq_mask = (uint32_t *)(cqb + p.cq_off.ring_mask);
	ur->cqes = (struct io_uring_cqe *)(cqb + p.cq_off.cqes);
	return ur;
}

void hw_sys_uring_free(hw_sys_uring *ur) {
	if (!ur) return;
	if (ur->sqes) munmap(ur->sqes, ur->sqes_sz);
	if (ur->cq_ring && ur->cq_ring_sz > 0) munmap(ur->cq_ring, ur->cq_ring_sz);
	if (ur->sq_ring) munmap(ur->sq_ring, ur->sq_ring_sz);
	if (ur->fd >= 0) close(ur->fd);
	free(ur);
}

// Submits the n queued entries and waits for every completion of the ones the kernel took.
// *took is how many it took, in queue order (0 when none). Returns 0 when it took all n and all
// are complete, -1 otherwise. Waiting for n when the kernel took fewer slept in io_uring_enter
// for completions that could never come, with the stop signals blocked on the worker.
static int uring_submit_and_wait(hw_sys_uring *ur, unsigned n, unsigned *took) {
	long r;
	do {
		r = uring_enter(ur->fd, n, n, IORING_ENTER_GETEVENTS);
	} while (r == -EINTR); // EINTR only when nothing was submitted: a submission returns its count
	*took = r > 0 ? (unsigned)r : 0;
	if (r <= 0) return -1;
	uint32_t want = (uint32_t)r;
	uint32_t head = atomic_load_explicit(ur->cq_head, memory_order_relaxed);
	uint32_t tail = atomic_load_explicit(ur->cq_tail, memory_order_acquire);
	while (tail - head < want) {
		r = uring_enter(ur->fd, 0, want - (tail - head), IORING_ENTER_GETEVENTS);
		if (r < 0 && r != -EINTR) return -1;
		tail = atomic_load_explicit(ur->cq_tail, memory_order_acquire);
	}
	return want == n ? 0 : -1;
}
#else
struct hw_sys_uring {
	int unused;
};
hw_sys_uring *hw_sys_uring_new(void) {
	return NULL;
}
void hw_sys_uring_free(hw_sys_uring *ur) {
	free(ur);
}
#endif

static void tcp_reset_reuse_fallback(const int *fds, int n, uint8_t *reused_out) {
	for (int i = 0; i < n; i++) {
		if (hw_sys_tcp_reset_reuse(fds[i])) {
			reused_out[i] = 1;
		} else {
			close(fds[i]);
			reused_out[i] = 0;
		}
	}
}

void hw_sys_tcp_reset_reuse_batch(hw_sys_uring *ur, const int *fds, int n, uint8_t *reused_out) {
	if (n <= 0) return;
#ifdef HW_HAVE_URING_BATCH
	if (!ur || ur->disabled || n == 1 || (unsigned)n > HW_URING_ENTRIES) {
		tcp_reset_reuse_fallback(fds, n, reused_out);
		return;
	}
	uint32_t sq_mask = *ur->sq_mask;
	uint32_t cq_mask = *ur->cq_mask;
	uint32_t tail = atomic_load_explicit(ur->sq_tail, memory_order_relaxed);
	// Pass 1: check SIOCOUTQ == 0 for every fd in one ring submission.
	for (int i = 0; i < n; i++) {
		uint32_t idx = tail & sq_mask;
		struct io_uring_sqe *sqe = &ur->sqes[idx];
		memset(sqe, 0, sizeof(*sqe));
		sqe->opcode = IORING_OP_URING_CMD;
		sqe->fd = fds[i];
		sqe->cmd_op = HW_SOCKET_URING_OP_SIOCOUTQ;
		sqe->user_data = (uint64_t)i;
		ur->sq_array[idx] = idx;
		tail++;
	}
	atomic_store_explicit(ur->sq_tail, tail, memory_order_release);
	unsigned took;
	if (uring_submit_and_wait(ur, (unsigned)n, &took) != 0) {
		ur->disabled = 1;                             // the ring may hold entries never submitted: it is not used again
		tcp_reset_reuse_fallback(fds, n, reused_out); // a SIOCOUTQ changed nothing
		return;
	}
	uint8_t outq_ok[HW_URING_ENTRIES];
	memset(outq_ok, 0, (size_t)n);
	int unsupported = 0;
	uint32_t head = atomic_load_explicit(ur->cq_head, memory_order_relaxed);
	for (int i = 0; i < n; i++) {
		struct io_uring_cqe *cqe = &ur->cqes[head & cq_mask];
		int idx = (int)cqe->user_data;
		if (cqe->res == -EINVAL || cqe->res == -EOPNOTSUPP) unsupported = 1;
		if (idx >= 0 && idx < n && cqe->res == 0) outq_ok[idx] = 1;
		head++;
	}
	atomic_store_explicit(ur->cq_head, head, memory_order_release);
	if (unsupported) {
		ur->disabled = 1;
		tcp_reset_reuse_fallback(fds, n, reused_out);
		return;
	}
	// Pass 2: connect(AF_UNSPEC) for SIOCOUTQ==0 sockets, ordinary FIN close() for the rest.
	static const struct sockaddr unspec = {.sa_family = AF_UNSPEC};
	for (int i = 0; i < n; i++) {
		uint32_t idx = tail & sq_mask;
		struct io_uring_sqe *sqe = &ur->sqes[idx];
		memset(sqe, 0, sizeof(*sqe));
		sqe->fd = fds[i];
		sqe->user_data = (uint64_t)i;
		if (outq_ok[i]) {
			sqe->opcode = IORING_OP_CONNECT;
			sqe->addr = (uint64_t)(uintptr_t)&unspec;
			sqe->off = sizeof(unspec);
		} else {
			sqe->opcode = IORING_OP_CLOSE;
		}
		ur->sq_array[idx] = idx;
		tail++;
	}
	atomic_store_explicit(ur->sq_tail, tail, memory_order_release);
	if (uring_submit_and_wait(ur, (unsigned)n, &took) != 0) {
		ur->disabled = 1;
		// A CLOSE the kernel took has closed its descriptor, and another thread may have been
		// given the number since: it is never closed again. Everything else is still open.
		for (int i = 0; i < n; i++) {
			if ((unsigned)i >= took || outq_ok[i]) close(fds[i]);
			reused_out[i] = 0;
		}
		return;
	}
	memset(reused_out, 0, (size_t)n);
	for (int i = 0; i < n; i++) {
		struct io_uring_cqe *cqe = &ur->cqes[head & cq_mask];
		int idx = (int)cqe->user_data;
		if (idx >= 0 && idx < n && outq_ok[idx]) {
			if (cqe->res == 0) {
				reused_out[idx] = 1;
			} else {
				close(fds[idx]);
			}
		}
		head++;
	}
	atomic_store_explicit(ur->cq_head, head, memory_order_release);
#else
	(void)ur;
	tcp_reset_reuse_fallback(fds, n, reused_out);
#endif
}

int hw_sys_random(void *buf, size_t len) {
	uint8_t *p = buf;
	while (len > 0) {
		ssize_t n = getrandom(p, len, 0);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return -1;
		p += n;
		len -= (size_t)n;
	}
	return 0;
}

int hw_sys_has_udp_unreachable(void) {
	return 1;
}

int hw_sys_has_udp_steer(void) {
	return 1;
}

// A classic BPF program on the reuseport group (SO_ATTACH_REUSEPORT_CBPF, no capability needed).
// It runs with the UDP payload at offset 0 and returns the index of the socket to deliver to; an
// index past the group's end makes the kernel fall back to its hash (reuseport_select_sock). A
// load past the end of the datagram would end the program with 0, which is a valid index, so the
// length is checked first.
#define STEER_NONE 0xffffffffu

int hw_sys_udp_steer(const int fds[], size_t n) {
	if (n == 0) {
		errno = EINVAL;
		return -1;
	}
	// Jump offsets count from the instruction after the jump.
	struct sock_filter code[] = {
	    BPF_STMT(BPF_LD | BPF_W | BPF_LEN, 0),            // 0: A = length
	    BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 7, 0, 8),     // 1: under 7 bytes: 10
	    BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 0),            // 2: A = first byte
	    BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x80, 2, 0), // 3: long header: 6
	    BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 1),            // 4: short header: A = DCID[0]
	    BPF_STMT(BPF_RET | BPF_A, 0),                     // 5
	    BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 5),            // 6: A = DCID length
	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 8, 0, 2),     // 7: not 8 bytes: 10
	    BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 6),            // 8: A = DCID[0]
	    BPF_STMT(BPF_RET | BPF_A, 0),                     // 9
	    BPF_STMT(BPF_RET | BPF_K, STEER_NONE),            // 10: the kernel's hash decides
	};
	struct sock_fprog prog = {.len = (unsigned short)HW_ARRAY_LEN(code), .filter = code};
	// The program belongs to the group, whichever member it is set on.
	return setsockopt(fds[0], SOL_SOCKET, SO_ATTACH_REUSEPORT_CBPF, &prog, sizeof(prog));
}

#ifndef TCP_NOTSENT_LOWAT
#define TCP_NOTSENT_LOWAT 25
#endif
#ifndef TCP_FASTOPEN
#define TCP_FASTOPEN 23
#endif
#ifndef TCP_DEFER_ACCEPT
#define TCP_DEFER_ACCEPT 9
#endif

int hw_sys_set_tcp_lowat(int fd, int bytes) {
	if (fd < 0 || bytes <= 0) {
		errno = EINVAL;
		return -1;
	}
	return setsockopt(fd, IPPROTO_TCP, TCP_NOTSENT_LOWAT, &bytes, sizeof(bytes));
}

void hw_sys_tune_tcp_listener(int fd, int qlen) {
	if (fd < 0) return;
	int tfo = qlen > 0 ? qlen : 256;
	if (tfo > 4096) tfo = 4096;
	(void)setsockopt(fd, IPPROTO_TCP, TCP_FASTOPEN, &tfo, sizeof(tfo));
}

int hw_sys_attach_tcp_reuseport_cpu(int fd, int n) {
	if (fd < 0 || n <= 1) return 0;
#if defined(SO_ATTACH_REUSEPORT_CBPF) && defined(SKF_AD_OFF) && defined(SKF_AD_CPU)
	struct sock_filter code[] = {
	    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)(SKF_AD_OFF + SKF_AD_CPU)),
	    BPF_STMT(BPF_ALU | BPF_MOD | BPF_K, (uint32_t)n),
	    BPF_STMT(BPF_RET | BPF_A, 0),
	};
	struct sock_fprog prog = {.len = (unsigned short)HW_ARRAY_LEN(code), .filter = code};
	return setsockopt(fd, SOL_SOCKET, SO_ATTACH_REUSEPORT_CBPF, &prog, sizeof(prog));
#else
	(void)fd;
	(void)n;
	return 0;
#endif
}

// UDP_SEGMENT and UDP_GRO are Linux 4.18 and 5.0; a C library older than its kernel lacks the names.
#ifndef UDP_SEGMENT
#define UDP_SEGMENT 103
#endif
#ifndef UDP_GRO
#define UDP_GRO 104
#endif

// A run the kernel cuts up again: at most UDP_MAX_SEGMENTS (64 before Linux 6.9) datagrams, and
// at most what one UDP write may hold, which is a little under 64 KiB with the headers of either
// family; 65000 leaves room for both.
#define GSO_SEGMENTS_MAX 64
#define GSO_BYTES_MAX    65000

// Set once a write with UDP_SEGMENT has failed in a way that says the kernel or the device cannot
// do it at all (EIO: no checksum offload on the route; ENOPROTOOPT or EOPNOTSUPP: an old kernel).
// From then on every datagram is a write of its own, as everywhere else.
static _Atomic int g_gso_off;

int hw_sys_has_udp_gso(void) {
	return !atomic_load_explicit(&g_gso_off, memory_order_relaxed);
}

int hw_sys_udp_gro(int fd) {
	int one = 1;
	return setsockopt(fd, SOL_UDP, UDP_GRO, &one, sizeof(one)) == 0;
}

// Room for one control message, aligned as one (a union with struct cmsghdr would be the usual
// way, but its flexible array member keeps it out of arrays).
typedef struct {
	_Alignas(struct cmsghdr) char buf[CMSG_SPACE(sizeof(int))];
} sys_cmsg_int;

typedef struct {
	_Alignas(struct cmsghdr) char buf[CMSG_SPACE(sizeof(uint16_t))];
} sys_cmsg_u16;

int hw_sys_recv_batch(int fd, hw_sys_dgram *d, size_t n) {
	struct mmsghdr mm[HW_SYS_BATCH_MAX];
	struct iovec iov[HW_SYS_BATCH_MAX];
	sys_cmsg_int ctl[HW_SYS_BATCH_MAX];
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	for (size_t i = 0; i < n; i++) {
		iov[i].iov_base = d[i].buf;
		iov[i].iov_len = d[i].cap;
		struct msghdr *mh = &mm[i].msg_hdr;
		mh->msg_name = &d[i].addr;
		mh->msg_namelen = sizeof(d[i].addr);
		mh->msg_iov = &iov[i];
		mh->msg_iovlen = 1;
		mh->msg_control = ctl[i].buf;
		mh->msg_controllen = sizeof(ctl[i].buf);
		mh->msg_flags = 0;
		mm[i].msg_len = 0;
	}
	int r;
	do {
#ifdef HW_RAW_SYSCALL
		r = (int)sys_ret(sys_raw5(SYS_recvmmsg, fd, (long)mm, (long)n, MSG_DONTWAIT, 0));
#else
		r = recvmmsg(fd, mm, (unsigned)n, MSG_DONTWAIT, NULL);
#endif
	} while (r < 0 && errno == EINTR);
	for (int i = 0; i < r; i++) {
		struct msghdr *mh = &mm[i].msg_hdr;
		d[i].len = (mh->msg_flags & MSG_TRUNC) ? 0 : mm[i].msg_len;
		d[i].segment = d[i].len;
		d[i].addr_len = mh->msg_namelen;
		// The walk is written out: musl's CMSG_NXTHDR compares a size_t with a ptrdiff_t, which
		// -Wsign-compare makes an error in the static npm build. It counts the bytes left and
		// reads a header only when one fits in them: past the last message the buffer is
		// whatever the stack held, and a length read there once made a pointer that wrapped
		// round the end check and took the worker down.
		const char *p = (const char *)mh->msg_control;
		size_t left = mh->msg_controllen <= sizeof(ctl[i].buf) ? (size_t)mh->msg_controllen : 0;
		while (left >= sizeof(struct cmsghdr)) {
			struct cmsghdr cm;
			memcpy(&cm, p, sizeof(cm));
			if (cm.cmsg_len < sizeof(cm) || cm.cmsg_len > left) break;
			if (cm.cmsg_level == SOL_UDP && cm.cmsg_type == UDP_GRO && cm.cmsg_len >= CMSG_LEN(sizeof(int))) {
				int seg;
				memcpy(&seg, p + CMSG_LEN(0), sizeof(seg));
				if (seg > 0 && (size_t)seg < d[i].len) d[i].segment = (size_t)seg;
			}
			size_t step = CMSG_ALIGN(cm.cmsg_len);
			if (step >= left) break;
			p += step;
			left -= step;
		}
	}
	return r;
}

int hw_sys_recv_batch_connected(int fd, hw_sys_dgram *d, size_t n) {
	struct mmsghdr mm[HW_SYS_BATCH_MAX];
	struct iovec iov[HW_SYS_BATCH_MAX];
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	for (size_t i = 0; i < n; i++) {
		iov[i].iov_base = d[i].buf;
		iov[i].iov_len = d[i].cap;
		struct msghdr *mh = &mm[i].msg_hdr;
		mh->msg_name = NULL;
		mh->msg_namelen = 0;
		mh->msg_iov = &iov[i];
		mh->msg_iovlen = 1;
		mh->msg_control = NULL;
		mh->msg_controllen = 0;
		mh->msg_flags = 0;
		mm[i].msg_len = 0;
	}
	int r;
	do {
#ifdef HW_RAW_SYSCALL
		r = (int)sys_ret(sys_raw5(SYS_recvmmsg, fd, (long)mm, (long)n, MSG_DONTWAIT, 0));
#else
		r = recvmmsg(fd, mm, (unsigned)n, MSG_DONTWAIT, NULL);
#endif
	} while (r < 0 && errno == EINTR);
	for (int i = 0; i < r; i++) {
		d[i].len = (mm[i].msg_hdr.msg_flags & MSG_TRUNC) ? 0 : mm[i].msg_len;
		d[i].segment = d[i].len;
		d[i].addr_len = 0;
	}
	return r;
}

struct hw_sys_udp_rx {
	size_t slots;
	size_t headroom;
	size_t stride;
	uint8_t *mem;
	struct mmsghdr mm[HW_SYS_BATCH_MAX];
	struct iovec iov[HW_SYS_BATCH_MAX];
};

hw_sys_udp_rx *hw_sys_udp_rx_new(size_t slots, size_t headroom, size_t cap) {
	if (slots == 0 || slots > HW_SYS_BATCH_MAX) return NULL;
	hw_sys_udp_rx *rx = calloc(1, sizeof(*rx));
	if (!rx) return NULL;
	// Non-power-of-2 stride avoids 64 KiB L1d set aliasing across consecutive slots.
	size_t stride = headroom + cap + 128;
	rx->mem = malloc(slots * stride);
	if (!rx->mem) {
		free(rx);
		return NULL;
	}
	rx->slots = slots;
	rx->headroom = headroom;
	rx->stride = stride;
	for (size_t i = 0; i < slots; i++) {
		rx->iov[i].iov_base = rx->mem + i * stride + headroom;
		rx->iov[i].iov_len = cap;
		rx->mm[i].msg_hdr.msg_iov = &rx->iov[i];
		rx->mm[i].msg_hdr.msg_iovlen = 1;
	}
	return rx;
}

void hw_sys_udp_rx_free(hw_sys_udp_rx *rx) {
	if (!rx) return;
	free(rx->mem);
	free(rx);
}

int hw_sys_udp_rx_recv(hw_sys_udp_rx *rx, int fd, uint8_t **bufs, size_t *lens) {
	int r;
	do {
#ifdef HW_RAW_SYSCALL
		r = (int)sys_ret(sys_raw5(SYS_recvmmsg, fd, (long)rx->mm, (long)rx->slots, MSG_DONTWAIT, 0));
#else
		r = recvmmsg(fd, rx->mm, (unsigned)rx->slots, MSG_DONTWAIT, NULL);
#endif
	} while (r < 0 && errno == EINTR);
	for (int i = 0; i < r; i++) {
		bufs[i] = (uint8_t *)rx->iov[i].iov_base;
		lens[i] = (rx->mm[i].msg_hdr.msg_flags & MSG_TRUNC) ? 0 : rx->mm[i].msg_len;
	}
	return r;
}

// How many datagrams from d[0] the kernel may take as one write: the same address, the same
// length, and the last of them no longer than the others, up to one that starts a run of its own;
// one that goes alone, by itself.
static inline int dgram_addr_eq(const hw_sys_dgram *a, const hw_sys_dgram *b) {
	if (a->addr_len != b->addr_len) return 0;
	if (a->addr_len == 0) return 1;
	if (a->addr.ss_family != b->addr.ss_family) return 0;
	if (a->addr.ss_family == AF_INET) {
		const struct sockaddr_in *x = (const struct sockaddr_in *)&a->addr;
		const struct sockaddr_in *y = (const struct sockaddr_in *)&b->addr;
		return x->sin_port == y->sin_port && x->sin_addr.s_addr == y->sin_addr.s_addr;
	}
	return memcmp(&a->addr, &b->addr, a->addr_len) == 0;
}

static size_t gso_run(const hw_sys_dgram *d, size_t n) {
	size_t seg = d[0].len, total = seg, k = 1;
	if (d[0].alone) return 1;
	while (k < n && k < GSO_SEGMENTS_MAX && !d[k].alone && !d[k].run_start && d[k].len <= seg && d[k].len > 0 &&
	       total + d[k].len <= GSO_BYTES_MAX && dgram_addr_eq(&d[k], &d[0])) {
		total += d[k].len;
		k++;
		if (d[k - 1].len < seg) break; // a shorter one ends the run
	}
	return k;
}

static int send_batch(int fd, const hw_sys_dgram *d, size_t n, int gso) {
	struct mmsghdr mm[HW_SYS_BATCH_MAX];
	struct iovec iov[HW_SYS_BATCH_MAX];
	sys_cmsg_u16 ctl[HW_SYS_BATCH_MAX];
	size_t count[HW_SYS_BATCH_MAX]; // datagrams in each message
	size_t nmsg = 0;
	for (size_t i = 0; i < n;) {
		size_t k = gso && d[i].len > 0 ? gso_run(d + i, n - i) : 1;
		struct msghdr *mh = &mm[nmsg].msg_hdr;
		for (size_t j = 0; j < k; j++) {
			iov[i + j].iov_base = d[i + j].buf;
			iov[i + j].iov_len = d[i + j].len;
		}
		mh->msg_iov = &iov[i];
		mh->msg_iovlen = k;
		mh->msg_name = d[i].addr_len ? (void *)(uintptr_t)&d[i].addr : NULL; // sendmmsg does not write it
		mh->msg_namelen = d[i].addr_len;
		mh->msg_flags = 0;
		mm[nmsg].msg_len = 0;
		if (k > 1) {
			mh->msg_control = ctl[nmsg].buf;
			mh->msg_controllen = sizeof(ctl[nmsg].buf);
			struct cmsghdr *cm = CMSG_FIRSTHDR(mh);
			cm->cmsg_level = SOL_UDP;
			cm->cmsg_type = UDP_SEGMENT;
			cm->cmsg_len = CMSG_LEN(sizeof(uint16_t));
			uint16_t seg = (uint16_t)d[i].len;
			memcpy(CMSG_DATA(cm), &seg, sizeof(seg));
		} else {
			mh->msg_control = NULL;
			mh->msg_controllen = 0;
		}
		count[nmsg++] = k;
		i += k;
	}
	int r;
	do {
#ifdef HW_RAW_SYSCALL
		r = (int)sys_ret(sys_raw4(SYS_sendmmsg, fd, (long)mm, (long)nmsg, MSG_DONTWAIT | MSG_NOSIGNAL));
#else
		r = sendmmsg(fd, mm, (unsigned)nmsg, MSG_DONTWAIT | MSG_NOSIGNAL);
#endif
	} while (r < 0 && errno == EINTR);
	if (r <= 0) return r < 0 ? -1 : 0;
	size_t sent = 0;
	for (size_t m = 0; m < (size_t)r && m < nmsg; m++) sent += count[m];
	return (int)sent;
}

int hw_sys_send_batch_connected_nogso(int fd, const struct iovec *iov, size_t n) {
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	if (n == 0) return 0;
	struct mmsghdr mm[HW_SYS_BATCH_MAX];
	for (size_t i = 0; i < n; i++) {
		struct msghdr *mh = &mm[i].msg_hdr;
		mh->msg_name = NULL;
		mh->msg_namelen = 0;
		mh->msg_iov = (struct iovec *)(uintptr_t)&iov[i];
		mh->msg_iovlen = 1;
		mh->msg_control = NULL;
		mh->msg_controllen = 0;
		mh->msg_flags = 0;
		mm[i].msg_len = 0;
	}
	int r;
	do {
#ifdef HW_RAW_SYSCALL
		r = (int)sys_ret(sys_raw4(SYS_sendmmsg, fd, (long)mm, (long)n, MSG_DONTWAIT | MSG_NOSIGNAL));
#else
		r = sendmmsg(fd, mm, (unsigned)n, MSG_DONTWAIT | MSG_NOSIGNAL);
#endif
	} while (r < 0 && errno == EINTR);
	return r <= 0 ? (r < 0 ? -1 : 0) : r;
}

int hw_sys_send_batch_connected(int fd, const struct iovec *iov, size_t n) {
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	if (n == 0) return 0;
	// Coalesce same-sized runs with UDP_SEGMENT (GSO): one sk_buff through ip_output/loopback
	// instead of k separate datagrams. Falls back cleanly to sendmmsg if the path refuses GSO.
	if (!atomic_load_explicit(&g_gso_off, memory_order_relaxed) && n > 1 && iov[0].iov_len > 0 &&
	    iov[0].iov_len <= UINT16_MAX) {
		size_t seg = iov[0].iov_len, total = seg, k = 1;
		while (k < n && k < GSO_SEGMENTS_MAX && iov[k].iov_len > 0 && iov[k].iov_len <= seg &&
		       total + iov[k].iov_len <= GSO_BYTES_MAX) {
			total += iov[k].iov_len;
			k++;
			if (iov[k - 1].iov_len < seg) break;
		}
		if (k > 1) {
			sys_cmsg_u16 ctl;
			struct msghdr mh = {
			    .msg_iov = (struct iovec *)(uintptr_t)iov,
			    .msg_iovlen = k,
			    .msg_control = ctl.buf,
			    .msg_controllen = sizeof(ctl.buf),
			};
			struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
			cm->cmsg_level = SOL_UDP;
			cm->cmsg_type = UDP_SEGMENT;
			cm->cmsg_len = CMSG_LEN(sizeof(uint16_t));
			uint16_t s16 = (uint16_t)seg;
			memcpy(CMSG_DATA(cm), &s16, sizeof(s16));
			ssize_t r;
			do {
#ifdef HW_RAW_SYSCALL
				r = sys_ret(sys_raw3(SYS_sendmsg, fd, (long)&mh, MSG_DONTWAIT | MSG_NOSIGNAL));
#else
				r = sendmsg(fd, &mh, MSG_DONTWAIT | MSG_NOSIGNAL);
#endif
			} while (r < 0 && errno == EINTR);
			if (r >= 0) return (int)k;
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNREFUSED || errno == EMSGSIZE) return -1;
			if (errno == EIO || errno == ENOPROTOOPT || errno == EOPNOTSUPP) {
				atomic_store_explicit(&g_gso_off, 1, memory_order_relaxed);
			}
			// EINVAL (path MTU < segment size or GSO rejected for this run) falls through to sendmmsg.
		}
	}
	return hw_sys_send_batch_connected_nogso(fd, iov, n);
}

int hw_sys_send_batch(int fd, const hw_sys_dgram *d, size_t n) {
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	if (n == 0) return 0;
	int gso = !atomic_load_explicit(&g_gso_off, memory_order_relaxed);
	int r = send_batch(fd, d, n, gso);
	if (r >= 0 || !gso || errno == EAGAIN || errno == EWOULDBLOCK) return r;
	// The first write failed. If it was a run, the run may be what failed (a path whose MTU is
	// under the segment size takes datagrams that size, refused only as a run: EINVAL), so it goes
	// again one datagram at a time, and only when the kernel cannot cut runs at all is that for good.
	if (gso_run(d, n) == 1) return r;
	int saved = errno;
	if (saved == EIO || saved == ENOPROTOOPT || saved == EOPNOTSUPP) {
		atomic_store_explicit(&g_gso_off, 1, memory_order_relaxed);
	}
	return send_batch(fd, d, n, 0);
}

size_t hw_sys_recv_buffer(int fd, int bytes) {
	if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &bytes, sizeof(bytes)) != 0) {
		setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
	}
	int got = 0;
	socklen_t gl = sizeof(got);
	return getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &got, &gl) == 0 && got > 0 ? (size_t)got : 0;
}

size_t hw_sys_udp_buffers(int fd, int bytes) {
	if (setsockopt(fd, SOL_SOCKET, SO_SNDBUFFORCE, &bytes, sizeof(bytes)) != 0) {
		setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
	}
	return hw_sys_recv_buffer(fd, bytes);
}

int hw_sys_has_mark(void) {
	return 1;
}

int hw_sys_set_mark(int fd, uint32_t mark) {
	unsigned int v = mark;
	return setsockopt(fd, SOL_SOCKET, SO_MARK, &v, sizeof(v));
}

// The tightest cgroup v2 CPU quota from this process's cgroup up to the root, in whole CPUs
// rounded up, or 0 for none (no cgroup v2, no quota, unreadable).
static int cgroup_cpu_quota(void) {
	char line[512];
	char rel[sizeof(line)] = "";
	FILE *f = fopen("/proc/self/cgroup", "re");
	if (!f) return 0;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "0::", 3) != 0) continue;
		snprintf(rel, sizeof(rel), "%s", line + 3);
		rel[strcspn(rel, "\n")] = '\0';
		break;
	}
	fclose(f);
	if (rel[0] != '/') return 0;
	int best = 0;
	for (;;) {
		char path[sizeof(rel) + 32];
		snprintf(path, sizeof(path), "/sys/fs/cgroup%s/cpu.max", strcmp(rel, "/") == 0 ? "" : rel);
		f = fopen(path, "re");
		if (f) {
			char max[64];
			if (fgets(max, sizeof(max), f)) {
				// "<quota> <period>", or "max <period>" for no quota at this level.
				char *end = NULL;
				errno = 0;
				long long quota = strtoll(max, &end, 10);
				long long period = end != max && errno == 0 && *end == ' ' ? strtoll(end + 1, NULL, 10) : 0;
				if (quota > 0 && period > 0 && errno == 0) {
					long long cpus = quota / period + (quota % period != 0);
					if (cpus < INT_MAX && (best == 0 || cpus < best)) best = (int)cpus;
				}
			}
			fclose(f);
		}
		char *slash = strrchr(rel, '/');
		if (!slash || strcmp(rel, "/") == 0) break;
		if (slash == rel) {
			rel[1] = '\0';
		} else {
			*slash = '\0';
		}
	}
	return best;
}

int hw_sys_cpu_count(void) {
	int n = 0;
	cpu_set_t set;
	CPU_ZERO(&set);
	if (sched_getaffinity(0, sizeof(set), &set) == 0) n = CPU_COUNT(&set);
	if (n <= 0) { // more CPUs than a cpu_set_t holds, or no answer
		long online = sysconf(_SC_NPROCESSORS_ONLN);
		n = online > 0 && online < INT_MAX ? (int)online : 1;
	}
	int quota = cgroup_cpu_quota();
	return quota > 0 && quota < n ? quota : n;
}

int hw_sys_pin_worker_cpu(int worker_index) {
	if (worker_index < 0) return -1;
	cpu_set_t allowed;
	CPU_ZERO(&allowed);
	if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0) return -1;
	int avail = CPU_COUNT(&allowed);
	if (avail <= 0) return -1;
	int pick = worker_index % avail;
	int target = -1;
	for (int cpu = 0; cpu < CPU_SETSIZE; cpu++) {
		if (!CPU_ISSET(cpu, &allowed)) continue;
		if (pick == 0) {
			target = cpu;
			break;
		}
		pick--;
	}
	if (target < 0) return -1;
	cpu_set_t one;
	CPU_ZERO(&one);
	CPU_SET(target, &one);
	if (pthread_setaffinity_np(pthread_self(), sizeof(one), &one) != 0) return -1;
	return target;
}

int hw_sys_has_pty(void) {
	return 1;
}

pid_t hw_sys_pty_spawn(char *const argv[], int *master) {
	pid_t pid = forkpty(master, NULL, NULL, NULL);
	if (pid < 0) return -1;
	if (pid == 0) {
		// The server ignores SIGPIPE and an ignored signal stays ignored across exec, where a
		// shell cannot even set it back: `yes | head` would never end. A blocked one stays
		// blocked, and the server blocks the two it takes on a thread (hw_sys_user_signals).
		signal(SIGPIPE, SIG_DFL);
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		setenv("TERM", "xterm-256color", 1);
		execvp(argv[0], argv);
		_exit(127); // exec failed; the master sees the end at once
	}
	if (hw_set_nonblock(*master) != 0 || hw_set_cloexec(*master) != 0) {
		int saved = errno;
		close(*master);
		hw_sys_pty_end(pid);
		errno = saved;
		return -1;
	}
	return pid;
}

void hw_sys_pty_resize(int master, uint16_t rows, uint16_t cols) {
	struct winsize ws;
	memset(&ws, 0, sizeof(ws));
	ws.ws_row = rows;
	ws.ws_col = cols;
	ioctl(master, TIOCSWINSZ, &ws);
}

void hw_sys_pty_end(pid_t pid) {
	// A hang-up on its controlling terminal ends a shell promptly. What ignores it is killed: the
	// caller is a loop thread and cannot wait out a grace period.
	kill(pid, SIGHUP);
	if (waitpid(pid, NULL, WNOHANG) == 0) {
		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
	}
}

int hw_sys_udp_no_fragment(int fd) {
	// The family decides which option must take; a socket not bound yet has none to tell (Windows
	// refuses getsockname then), and takes whichever applies. A dual-stack socket's IPv4 datagrams
	// follow the IPv4 option, so an IPv6 socket gets both.
	struct sockaddr_storage ss;
	memset(&ss, 0, sizeof(ss));
	socklen_t sl = sizeof(ss);
	int family = getsockname(fd, (struct sockaddr *)&ss, &sl) == 0 ? ss.ss_family : AF_UNSPEC;
	int v4 = IP_PMTUDISC_PROBE, v6 = IPV6_PMTUDISC_PROBE;
	int r4 = setsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, (const void *)&v4, sizeof(v4));
	if (family == AF_INET) return r4 == 0 ? 0 : -1;
	int r6 = setsockopt(fd, IPPROTO_IPV6, IPV6_MTU_DISCOVER, (const void *)&v6, sizeof(v6));
	if (family == AF_INET6) return r6 == 0 ? 0 : -1;
	return r4 == 0 || r6 == 0 ? 0 : -1;
}

int hw_sys_poll_us(struct pollfd *fds, nfds_t n, int64_t timeout_us) {
	if (timeout_us < 0) return ppoll(fds, n, NULL, NULL);
	struct timespec ts = {.tv_sec = (time_t)(timeout_us / 1000000), .tv_nsec = (long)(timeout_us % 1000000) * 1000};
	return ppoll(fds, n, &ts, NULL);
}

unsigned hw_sys_poll_resolution_us(void) {
	return 1;
}

uint64_t hw_sys_thread_cpu_us(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

typedef struct {
	void (*fn)(int which);
	sigset_t set;
	int first; // the signal that is fn(1); the other one is fn(2)
	const char *name;
} user_signals;

static void *user_signals_main(void *arg) {
	user_signals *u = arg;
	// Every signal but the faults is blocked here, so that this thread can take no signal that is
	// another one's to wait for: the first of these threads is made before the second has blocked
	// its pair in the threads to come.
	sigset_t all;
	sigfillset(&all);
	static const int faults[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP};
	for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) sigdelset(&all, faults[i]);
	pthread_sigmask(SIG_BLOCK, &all, NULL);
	hw_sys_thread_begin(u->name); // never ends, so its alternate stack is never given back
	for (;;) {
		int sig = 0;
		if (sigwait(&u->set, &sig) != 0) continue;
		u->fn(sig == u->first ? 1 : 2);
	}
	return NULL;
}

// A thread that takes signals a and b for fn, which every thread made after this one has blocked.
static int take_signals(void (*fn)(int which), int a, int b, const char *name) {
	user_signals *u = malloc(sizeof(*u));
	if (!u) return -1;
	u->fn = fn;
	u->first = a;
	u->name = name;
	sigemptyset(&u->set);
	sigaddset(&u->set, a);
	if (b > 0) sigaddset(&u->set, b);
	sigset_t old;
	int e = pthread_sigmask(SIG_BLOCK, &u->set, &old);
	pthread_t th;
	if (e == 0) {
		e = pthread_create(&th, NULL, user_signals_main, u);
		if (e == 0) {
			pthread_detach(th);
			return 0; // u is the thread's for as long as the process lives
		}
		pthread_sigmask(SIG_SETMASK, &old, NULL);
	}
	free(u);
	errno = e;
	return -1;
}

int hw_sys_user_signals(void (*fn)(int which)) {
	return take_signals(fn, SIGUSR1, SIGUSR2, "hw-usr-signals");
}

int hw_sys_stop_signals(void (*fn)(int which)) {
	return take_signals(fn, SIGTERM, SIGINT, "hw-stop-signals");
}

int hw_sys_reload_signal(void (*fn)(int which)) {
	return take_signals(fn, SIGHUP, 0, "hw-hup-signal");
}

// ---------------------------------------------------------------------------------- crash reports
//
// Everything the handler uses is ready before it can run: the version, the modules mapped (for
// module+offset), the unwinder loaded. In the handler itself only write(2), clock_gettime,
// raise and sigaction, and the formatting below, which takes no lock and allocates nothing.

#define CRASH_ALT_STACK (64 * 1024)
#define CRASH_MODULES   48
#define CRASH_FRAMES    64

typedef struct {
	uintptr_t lo, hi, bias;
	char path[160];
} crash_module;

typedef struct {
	stack_t old;
	stack_t mine;
} crash_stack;

static _Thread_local char g_t_name[16];
static _Thread_local uintptr_t g_t_stack_lo; // the lowest address of the thread's stack, 0 unknown
static atomic_int g_crash_on;
static atomic_int g_crashing;
static char g_crash_version[48];
static char g_crash_exe[160];
static crash_module g_mods[2][CRASH_MODULES];
static int g_nmods[2];
static atomic_int g_mods_active;
static pthread_mutex_t g_mods_mu = PTHREAD_MUTEX_INITIALIZER;

// glibc's, in libc itself, which loads the unwinder on its first call. musl has none: a static
// musl binary reports no frames, and says so.
int backtrace(void **buffer, int size);
#pragma weak backtrace

void *hw_sys_thread_begin(const char *name) {
	snprintf(g_t_name, sizeof(g_t_name), "%s", name);
	pthread_setname_np(pthread_self(), g_t_name);
	pthread_attr_t a;
	if (pthread_getattr_np(pthread_self(), &a) == 0) {
		void *addr = NULL;
		size_t size = 0;
		if (pthread_attr_getstack(&a, &addr, &size) == 0) g_t_stack_lo = (uintptr_t)addr;
		pthread_attr_destroy(&a);
	}
	if (!atomic_load_explicit(&g_crash_on, memory_order_relaxed)) return NULL;
	crash_stack *cs = malloc(sizeof(*cs));
	void *mem = mmap(NULL, CRASH_ALT_STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (!cs || mem == MAP_FAILED) {
		free(cs);
		if (mem != MAP_FAILED) munmap(mem, CRASH_ALT_STACK);
		return NULL;
	}
	memset(&cs->mine, 0, sizeof(cs->mine));
	cs->mine.ss_sp = mem;
	cs->mine.ss_size = CRASH_ALT_STACK;
	if (sigaltstack(&cs->mine, &cs->old) != 0) {
		munmap(mem, CRASH_ALT_STACK);
		free(cs);
		return NULL;
	}
	return cs;
}

void hw_sys_thread_end(void *stack) {
	crash_stack *cs = stack;
	if (!cs) return;
	// Whatever was there before, a sanitizer's included (which it unmaps when the thread ends),
	// or none (SS_DISABLE in the old flags).
	sigaltstack(&cs->old, NULL);
	munmap(cs->mine.ss_sp, CRASH_ALT_STACK);
	free(cs);
}

typedef struct {
	char b[1024];
	size_t n;
} crash_line;

static void cl_ch(crash_line *l, char c) {
	if (l->n < sizeof(l->b) - 1) l->b[l->n++] = c;
}

// A path or a name as bytes a terminal shows as they are, anything else as '?'.
static void cl_str(crash_line *l, const char *s) {
	for (; *s; s++) cl_ch(l, (unsigned char)*s >= 0x20 && *s != 0x7f ? *s : '?');
}

static void cl_dec(crash_line *l, uint64_t v) {
	char t[24];
	int i = 0;
	do {
		t[i++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (i) cl_ch(l, t[--i]);
}

static void cl_dec2(crash_line *l, unsigned v, int width) {
	char t[8];
	for (int i = width - 1; i >= 0; i--) {
		t[i] = (char)('0' + v % 10);
		v /= 10;
	}
	for (int i = 0; i < width; i++) cl_ch(l, t[i]);
}

static void cl_hex(crash_line *l, uint64_t v) {
	static const char hex[] = "0123456789abcdef";
	char t[16];
	int i = 0;
	do {
		t[i++] = hex[v & 15];
		v >>= 4;
	} while (v);
	cl_str(l, "0x");
	while (i) cl_ch(l, t[--i]);
}

// The head hw_log writes, so a report sorts and greps with the rest of the log.
static void cl_begin(crash_line *l) {
	l->n = 0;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	int64_t secs = (int64_t)ts.tv_sec;
	int64_t days = secs / 86400, rem = secs % 86400;
	// Civil from days (H. Hinnant), for dates from 1970 on.
	int64_t z = days + 719468, era = z / 146097;
	unsigned doe = (unsigned)(z - era * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t y = (int64_t)yoe + era * 400;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;
	unsigned d = doy - (153 * mp + 2) / 5 + 1;
	unsigned m = mp < 10 ? mp + 3 : mp - 9;
	if (m <= 2) y++;
	cl_dec2(l, (unsigned)y, 4);
	cl_ch(l, '-');
	cl_dec2(l, m, 2);
	cl_ch(l, '-');
	cl_dec2(l, d, 2);
	cl_ch(l, 'T');
	cl_dec2(l, (unsigned)(rem / 3600), 2);
	cl_ch(l, ':');
	cl_dec2(l, (unsigned)(rem / 60 % 60), 2);
	cl_ch(l, ':');
	cl_dec2(l, (unsigned)(rem % 60), 2);
	cl_ch(l, '.');
	cl_dec2(l, (unsigned)(ts.tv_nsec / 1000000), 3);
	cl_str(l, "Z [error] crash: ");
}

static void cl_end(crash_line *l) {
	l->b[l->n++] = '\n';
	for (size_t off = 0; off < l->n;) {
		ssize_t w = write(STDERR_FILENO, l->b + off, l->n - off);
		if (w <= 0 && errno != EINTR) break;
		if (w > 0) off += (size_t)w;
	}
	l->n = 0;
}

static const char *crash_sig_name(int sig) {
	switch (sig) {
	case SIGSEGV:
		return "SIGSEGV";
	case SIGBUS:
		return "SIGBUS";
	case SIGFPE:
		return "SIGFPE";
	case SIGILL:
		return "SIGILL";
	default:
		return "SIGABRT";
	}
}

static const crash_module *crash_module_of(const crash_module *mods, int nmods, uintptr_t pc) {
	for (int i = 0; i < nmods; i++) {
		if (pc >= mods[i].lo && pc < mods[i].hi) return &mods[i];
	}
	return NULL;
}

static void crash_handler(int sig, siginfo_t *si, void *uc) {
	(void)uc;
	int saved = errno;
	if (atomic_exchange(&g_crashing, 1)) {
		// Another thread is writing its report: the process ends when that one has, so wait.
		for (;;) pause();
	}
	crash_line l;
	cl_begin(&l);
	cl_str(&l, "holywisp ");
	cl_str(&l, g_crash_version);
	cl_str(&l, ": ");
	cl_str(&l, crash_sig_name(sig));
	cl_str(&l, " (code ");
	if (si->si_code < 0) {
		cl_ch(&l, '-');
		cl_dec(&l, (uint64_t)-(int64_t)si->si_code);
	} else {
		cl_dec(&l, (uint64_t)si->si_code);
	}
	cl_ch(&l, ')');
	if (si->si_code <= 0) {
		// Sent, not a fault: kill(2) or a watchdog's pthread_kill (SI_TKILL), with the sender.
		cl_str(&l, " sent by pid ");
		cl_dec(&l, (uint64_t)si->si_pid);
		if (si->si_pid == getpid()) cl_str(&l, " (this process)");
	} else if (sig != SIGABRT) {
		uintptr_t a = (uintptr_t)si->si_addr;
		cl_str(&l, " at ");
		cl_hex(&l, a);
		if ((sig == SIGSEGV || sig == SIGBUS) && a < 65536) {
			cl_str(&l, ", a null pointer or one near it");
		} else if (sig == SIGSEGV && g_t_stack_lo && a < g_t_stack_lo + 4096 &&
		           a + ((uintptr_t)1 << 20) >= g_t_stack_lo) {
			cl_str(&l, ", at this thread's stack guard: the stack ran over");
		}
	}
	long tid = syscall(SYS_gettid);
	cl_str(&l, " on thread ");
	cl_str(&l, g_t_name[0] ? g_t_name : tid == getpid() ? "main" : "(unnamed)");
	cl_str(&l, " (tid ");
	cl_dec(&l, (uint64_t)tid);
	cl_str(&l, ", pid ");
	cl_dec(&l, (uint64_t)getpid());
	cl_ch(&l, ')');
	cl_end(&l);

	void *pcs[CRASH_FRAMES];
	int n = backtrace ? backtrace(pcs, CRASH_FRAMES) : 0;
	if (n <= 0) {
		cl_begin(&l);
		cl_str(&l, "no backtrace in this build (its libc has no unwinder to ask)");
		cl_end(&l);
	}
	int slot = atomic_load_explicit(&g_mods_active, memory_order_acquire);
	const crash_module *mods = g_mods[slot];
	int nmods = g_nmods[slot];
	for (int i = 0; i < n; i++) {
		uintptr_t pc = (uintptr_t)pcs[i];
		const crash_module *m = crash_module_of(mods, nmods, pc);
		cl_begin(&l);
		cl_ch(&l, '#');
		cl_dec(&l, (uint64_t)i);
		cl_ch(&l, ' ');
		cl_hex(&l, pc);
		if (m) {
			cl_ch(&l, ' ');
			cl_str(&l, m->path);
			cl_ch(&l, '+');
			cl_hex(&l, pc - m->bias);
		}
		cl_end(&l);
	}
	if (n > 0 && nmods > 0) {
		// The first module is the executable: what to paste to name its frames.
		cl_begin(&l);
		cl_str(&l, "frames by name: addr2line -Cfipe ");
		cl_str(&l, mods[0].path);
		for (int i = 0; i < n; i++) {
			uintptr_t pc = (uintptr_t)pcs[i];
			if (crash_module_of(mods, nmods, pc) != &mods[0]) continue;
			cl_ch(&l, ' ');
			cl_hex(&l, pc - mods[0].bias - (i > 0)); // a return address is one past its call
		}
		cl_end(&l);
	}

	// The default action now: a fault comes back as the instruction runs again, and what was sent
	// is sent again, so the process ends as it would have without this report.
	struct sigaction dfl;
	memset(&dfl, 0, sizeof(dfl));
	dfl.sa_handler = SIG_DFL;
	sigemptyset(&dfl.sa_mask);
	sigaction(sig, &dfl, NULL);
	if (si->si_code <= 0 || sig == SIGABRT) raise(sig);
	errno = saved;
}

typedef struct {
	crash_module *mods;
	int nmods;
	const char *exe;
} crash_mod_ctx;

static int crash_module_cb(struct dl_phdr_info *info, size_t size, void *ud) {
	(void)size;
	crash_mod_ctx *ctx = ud;
	if (ctx->nmods >= CRASH_MODULES) return 1;
	uintptr_t lo = UINTPTR_MAX, hi = 0;
	for (int i = 0; i < info->dlpi_phnum; i++) {
		const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
		if (ph->p_type != PT_LOAD) continue;
		uintptr_t a = (uintptr_t)info->dlpi_addr + (uintptr_t)ph->p_vaddr;
		if (a < lo) lo = a;
		if (a + ph->p_memsz > hi) hi = a + (uintptr_t)ph->p_memsz;
	}
	if (hi == 0) return 0;
	crash_module *m = &ctx->mods[ctx->nmods++];
	m->lo = lo;
	m->hi = hi;
	m->bias = (uintptr_t)info->dlpi_addr;
	// The executable is the first and has no name of its own here.
	const char *name = info->dlpi_name && info->dlpi_name[0] ? info->dlpi_name : ctx->nmods == 1 ? ctx->exe : "?";
	snprintf(m->path, sizeof(m->path), "%s", name);
	return 0;
}

void hw_sys_crash_refresh_modules(void) {
	pthread_mutex_lock(&g_mods_mu);
	int next = 1 - atomic_load_explicit(&g_mods_active, memory_order_relaxed);
	crash_mod_ctx ctx = {
	    .mods = g_mods[next],
	    .nmods = 0,
	    .exe = g_crash_exe[0] ? g_crash_exe : "holywisp",
	};
	dl_iterate_phdr(crash_module_cb, &ctx);
	g_nmods[next] = ctx.nmods;
	atomic_store_explicit(&g_mods_active, next, memory_order_release);
	pthread_mutex_unlock(&g_mods_mu);
}

int hw_sys_crash_init(const char *version) {
	snprintf(g_crash_version, sizeof(g_crash_version), "%s", version);
	if (backtrace) {
		void *warm[4];
		backtrace(warm, 4); // loads the unwinder now, not inside a handler
	}
	ssize_t n = readlink("/proc/self/exe", g_crash_exe, sizeof(g_crash_exe) - 1);
	g_crash_exe[n > 0 ? n : 0] = '\0';
	hw_sys_crash_refresh_modules();
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_sigaction = crash_handler;
	sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
	sigfillset(&sa.sa_mask);
	static const int sigs[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
	for (size_t i = 0; i < HW_ARRAY_LEN(sigs); i++) {
		struct sigaction cur;
		if (sigaction(sigs[i], NULL, &cur) != 0) continue;
		if ((cur.sa_flags & SA_SIGINFO) || cur.sa_handler != SIG_DFL) continue; // someone else's
		sigaction(sigs[i], &sa, NULL);
	}
	atomic_store_explicit(&g_crash_on, 1, memory_order_release);
	return 0;
}

int hw_sys_crash_thread(pthread_t th) {
	int e = pthread_kill(th, SIGABRT);
	if (e == 0) return 0;
	errno = e;
	return -1;
}

// "0::/path" of /proc/self/cgroup: the process's cgroup v2, relative to /sys/fs/cgroup.
static int cgroup_rel(char *rel, size_t cap) {
	char line[512];
	FILE *f = fopen("/proc/self/cgroup", "re");
	if (!f) return -1;
	int found = 0;
	while (!found && fgets(line, sizeof(line), f)) {
		if (strncmp(line, "0::", 3) != 0) continue;
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		found = snprintf(rel, cap, "%s", line + 3) < (int)cap && rel[0] == '/';
	}
	fclose(f);
	return found ? 0 : -1;
}

// A cgroup file holding one number (or "max", which is 0 here). 0 and *v, or -1.
static int cgroup_read(const char *rel, const char *file, uint64_t *v) {
	char path[640];
	snprintf(path, sizeof(path), "/sys/fs/cgroup%s/%s", strcmp(rel, "/") == 0 ? "" : rel, file);
	FILE *f = fopen(path, "re");
	if (!f) return -1;
	char buf[64];
	int ok = fgets(buf, sizeof(buf), f) != NULL;
	fclose(f);
	if (!ok) return -1;
	if (strncmp(buf, "max", 3) == 0) {
		*v = 0;
		return 0;
	}
	char *end = NULL;
	errno = 0;
	unsigned long long x = strtoull(buf, &end, 10);
	if (end == buf || errno != 0) return -1;
	*v = (uint64_t)x;
	return 0;
}

int hw_sys_memory(uint64_t *current, uint64_t *max) {
	char rel[512];
	*current = 0;
	*max = 0;
	if (cgroup_rel(rel, sizeof(rel)) != 0 || cgroup_read(rel, "memory.current", current) != 0) {
		errno = ENOENT;
		return -1;
	}
	// The tightest limit on the way up: a container's, or the slice's, may be lower than the unit's.
	for (;;) {
		uint64_t m = 0;
		if (cgroup_read(rel, "memory.max", &m) == 0 && m > 0 && (*max == 0 || m < *max)) *max = m;
		char *slash = strrchr(rel, '/');
		if (!slash || strcmp(rel, "/") == 0) break;
		if (slash == rel) {
			rel[1] = '\0';
		} else {
			*slash = '\0';
		}
	}
	return 0;
}

ssize_t hw_sys_sendfile(int sock_fd, int file_fd, uint64_t *offset, size_t count) {
	if (count == 0) return 0;
	if (count > 0x7ffff000u) count = 0x7ffff000u;
	off_t off = (off_t)*offset;
	ssize_t n = sendfile(sock_fd, file_fd, &off, count);
	if (n > 0) *offset = (uint64_t)off;
	return n;
}

char *hw_sys_realpath(const char *path, char *resolved, size_t cap) {
	char tmp[PATH_MAX];
	if (!realpath(path, tmp)) return NULL;
	size_t n = strlen(tmp);
	if (n >= cap) {
		errno = ENAMETOOLONG;
		return NULL;
	}
	memcpy(resolved, tmp, n + 1);
	return resolved;
}

#include "holywisp/net.h"

#include <ifaddrs.h>
#include <net/if.h>

#include <arpa/inet.h>

int hw_sys_list_public_ipv4(uint32_t *out, int cap) {
	if (!out || cap <= 0) return 0;
	uint32_t primary = 0;
	int probe = socket(AF_INET, SOCK_DGRAM, 0);
	if (probe >= 0) {
		struct sockaddr_in dst;
		memset(&dst, 0, sizeof(dst));
		dst.sin_family = AF_INET;
		dst.sin_port = htons(53);
		(void)inet_pton(AF_INET, "8.8.8.8", &dst.sin_addr);
		if (connect(probe, (struct sockaddr *)&dst, sizeof(dst)) == 0) {
			struct sockaddr_in me;
			memset(&me, 0, sizeof(me));
			socklen_t me_len = sizeof(me);
			if (getsockname(probe, (struct sockaddr *)&me, &me_len) == 0) primary = me.sin_addr.s_addr;
		}
		close(probe);
	}
	struct ifaddrs *ifs = NULL;
	if (getifaddrs(&ifs) != 0) return -1;
	int count = 0;
	for (struct ifaddrs *i = ifs; i; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
		if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
		uint32_t a = ((const struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr;
		if (!a || a == primary) continue;
		if (hw_addr_classify(i->ifa_addr) != HW_ADDR_PUBLIC) continue;
		int dup = 0;
		for (int k = 0; k < count; k++) {
			if (out[k] == a) {
				dup = 1;
				break;
			}
		}
		if (dup) continue;
		if (count >= cap) break;
		out[count++] = a;
	}
	freeifaddrs(ifs);
	return count;
}

const char *hw_sys_hosts_path(char *buf, size_t cap) {
	if (buf && cap > 0) snprintf(buf, cap, "/etc/hosts");
	return "/etc/hosts";
}

int hw_sys_runtime_dir(char *buf, size_t cap) {
	if (!buf || cap < 32) return -1;
	const char *xdg = getenv("XDG_RUNTIME_DIR");
	if (xdg && xdg[0] == '/') {
		int n = snprintf(buf, cap, "%s/holywisp", xdg);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	const char *home = getenv("HOME");
	if (home && home[0] == '/') {
		int n = snprintf(buf, cap, "%s/.local/state/holywisp", home);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	int n = snprintf(buf, cap, "/run/holywisp");
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static int copy_fd_contents(int src_fd, int dst_fd, off_t size) {
	off_t off = 0;
	int use_cfr = 1;
	while (off < size) {
		size_t chunk = (size_t)(size - off);
		if (chunk > 0x7ffff000u) chunk = 0x7ffff000u;
		if (use_cfr) {
			ssize_t n = copy_file_range(src_fd, NULL, dst_fd, NULL, chunk, 0);
			if (n > 0) {
				off += n;
				continue;
			}
			if (n == 0) break;
			if (errno == EINTR) continue;
			if (errno == EXDEV || errno == ENOSYS || errno == EOPNOTSUPP || errno == EINVAL) {
				use_cfr = 0;
				if (lseek(src_fd, off, SEEK_SET) < 0 || lseek(dst_fd, off, SEEK_SET) < 0) return -1;
			} else {
				return -1;
			}
		}
		uint8_t buf[65536];
		size_t want = chunk < sizeof(buf) ? chunk : sizeof(buf);
		ssize_t nr = read(src_fd, buf, want);
		if (nr < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (nr == 0) break;
		ssize_t written = 0;
		while (written < nr) {
			ssize_t nw = write(dst_fd, buf + written, (size_t)(nr - written));
			if (nw < 0) {
				if (errno == EINTR) continue;
				return -1;
			}
			written += nw;
		}
		off += nr;
	}
	return 0;
}

int hw_sys_clone_file(const char *src, const char *dst, mode_t mode) {
	if (!src || !dst) {
		errno = EINVAL;
		return -1;
	}
	struct stat st;
	if (stat(src, &st) != 0) return -1;
	if (!S_ISREG(st.st_mode)) {
		errno = EINVAL;
		return -1;
	}
	mode_t want_mode = mode ? (mode & 07777) : (st.st_mode & 07777);

	int src_fd = open(src, O_RDONLY | O_CLOEXEC);
	if (src_fd < 0) return -1;

	// Attempt FICLONE (true CoW on btrfs/xfs same-fs) first.
	int dst_fd = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, want_mode);
	if (dst_fd < 0) {
		int saved = errno;
		close(src_fd);
		errno = saved;
		return -1;
	}
#ifdef FICLONE
	if (ioctl(dst_fd, FICLONE, src_fd) == 0) {
		// Safe to fchmod: FICLONE gives dst its own inode.
		(void)fchmod(dst_fd, want_mode);
		close(src_fd);
		return close(dst_fd) == 0 ? 0 : -1;
	}
	int ficlone_err = errno;
#else
	int ficlone_err = EOPNOTSUPP;
#endif
	// FICLONE unsupported/failed. On same-dev ext4 with matching mode, try a hardlink without
	// ever chmod-ing the shared inode in place.
	if (ficlone_err == EOPNOTSUPP || ficlone_err == ENOTTY || ficlone_err == EINVAL || ficlone_err == EXDEV) {
		if ((st.st_mode & 07777) == want_mode) {
			struct stat dst_st;
			if (fstat(dst_fd, &dst_st) == 0 && dst_st.st_dev == st.st_dev) {
				close(dst_fd);
				unlink(dst);
				if (link(src, dst) == 0) {
					close(src_fd);
					return 0;
				}
				if (errno == EEXIST) {
					close(src_fd);
					errno = EEXIST;
					return -1;
				}
				// Hardlink failed (e.g. EXDEV/EPERM/EMLINK): reopen for copy fallback.
				dst_fd = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, want_mode);
				if (dst_fd < 0) {
					int saved = errno;
					close(src_fd);
					errno = saved;
					return -1;
				}
			}
		}
	}

	int rc = copy_fd_contents(src_fd, dst_fd, st.st_size);
	int saved = errno;
	if (rc == 0) {
		(void)fchmod(dst_fd, want_mode);
	}
	close(src_fd);
	if (close(dst_fd) != 0 && rc == 0) {
		rc = -1;
		saved = errno;
	}
	if (rc != 0) {
		unlink(dst);
		errno = saved;
	}
	return rc;
}

int hw_sys_sandbox_available(void) {
	return 1;
}

int hw_sys_sd_notify(const char *msg) {
	if (!msg || !msg[0]) return 0;
	const char *sock_path = getenv("NOTIFY_SOCKET");
	if (!sock_path || !sock_path[0]) return 0;
	size_t path_len = strlen(sock_path);
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (path_len >= sizeof(addr.sun_path)) return -1;
	memcpy(addr.sun_path, sock_path, path_len);
	if (addr.sun_path[0] == '@') addr.sun_path[0] = '\0';
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + path_len);
	ssize_t n = sendto(fd, msg, strlen(msg), MSG_NOSIGNAL, (const struct sockaddr *)&addr, alen);
	close(fd);
	return n >= 0 ? 0 : -1;
}

static int shm_format_name(const char *name, char *out, size_t cap) {
	if (!name || !name[0]) {
		errno = EINVAL;
		return -1;
	}
	const char *p = (name[0] == '/') ? name + 1 : name;
	if (!p[0] || strcmp(p, ".") == 0 || strcmp(p, "..") == 0) {
		errno = EINVAL;
		return -1;
	}
	for (const char *c = p; *c; c++) {
		if (*c == '/') {
			errno = EINVAL;
			return -1;
		}
	}
	int n = snprintf(out, cap, "/%s", p);
	if (n <= 1 || (size_t)n >= cap) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

int hw_sys_shm_open(const char *name, size_t size_bytes, int create, int writable, int *created_out, size_t *size_out) {
	if (created_out) *created_out = 0;
	if (size_out) *size_out = 0;
	char shm_name[256];
	if (shm_format_name(name, shm_name, sizeof(shm_name)) != 0) return -1;

	int fd = -1;
	int created = 0;
	if (create) {
		if (!writable || size_bytes == 0 || size_bytes > (size_t)INT64_MAX) {
			errno = EINVAL;
			return -1;
		}
		fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
		if (fd >= 0) {
			created = 1;
		} else if (errno != EEXIST) {
			return -1;
		}
	}

	if (fd < 0) {
		fd = shm_open(shm_name, writable ? O_RDWR : O_RDONLY, 0600);
		if (fd < 0) return -1;
	}

	if (hw_set_cloexec(fd) != 0) {
		int saved = errno;
		close(fd);
		if (created) (void)shm_unlink(shm_name);
		errno = saved;
		return -1;
	}

	if (created) {
		if (ftruncate(fd, (off_t)size_bytes) != 0) {
			int saved = errno;
			close(fd);
			(void)shm_unlink(shm_name);
			errno = saved;
			return -1;
		}
		if (created_out) *created_out = 1;
		if (size_out) *size_out = size_bytes;
		return fd;
	}

	// An existing segment may briefly report size 0 while its creator finishes ftruncate.
	struct stat st;
	memset(&st, 0, sizeof(st));
	for (int attempt = 0; attempt < 50; attempt++) {
		if (fstat(fd, &st) != 0) {
			int saved = errno;
			close(fd);
			errno = saved;
			return -1;
		}
		if (st.st_size > 0) break;
		struct timespec ts = {.tv_sec = 0, .tv_nsec = 1000000L};
		nanosleep(&ts, NULL);
	}
	if (size_out) *size_out = st.st_size > 0 ? (size_t)st.st_size : 0;
	return fd;
}

int hw_sys_shm_unlink(const char *name) {
	char shm_name[256];
	if (shm_format_name(name, shm_name, sizeof(shm_name)) != 0) return -1;
	return shm_unlink(shm_name);
}

void *hw_sys_shm_map(int fd, size_t size_bytes, int writable) {
	if (size_bytes == 0) {
		errno = EINVAL;
		return NULL;
	}
	int prot = PROT_READ | (writable ? PROT_WRITE : 0);
	int flags = (fd >= 0) ? MAP_SHARED : (MAP_PRIVATE | MAP_ANONYMOUS);
	void *p = mmap(NULL, size_bytes, prot, flags, fd, 0);
	return (p == MAP_FAILED) ? NULL : p;
}

void hw_sys_shm_unmap(void *base, size_t size_bytes) {
	if (!base || size_bytes == 0) return;
	(void)munmap(base, size_bytes);
}

int hw_sys_shm_protect_ro(void *base, size_t size_bytes) {
	if (!base || size_bytes == 0) {
		errno = EINVAL;
		return -1;
	}
	return mprotect(base, size_bytes, PROT_READ);
}

int hw_sys_shm_seal_fd(int fd, uint32_t seal_flags) {
	if (fd < 0) {
		errno = EBADF;
		return -1;
	}
#if defined(F_ADD_SEALS) && defined(F_SEAL_SHRINK) && defined(F_SEAL_GROW) && defined(F_SEAL_WRITE)
	int seals = 0;
	if (seal_flags & (1U << 0)) seals |= F_SEAL_SHRINK;
	if (seal_flags & (1U << 1)) seals |= F_SEAL_GROW;
	if (seal_flags & (1U << 2)) seals |= F_SEAL_WRITE;
	if (seals == 0) return 0;
	return fcntl(fd, F_ADD_SEALS, seals);
#else
	(void)seal_flags;
	errno = ENOTSUP;
	return -1;
#endif
}

size_t hw_sys_page_size(void) {
	long ps = sysconf(_SC_PAGESIZE);
	return (ps >= 4096) ? (size_t)ps : 4096U;
}

void *hw_sys_aligned_alloc(size_t alignment, size_t size) {
	if (size == 0 || alignment < sizeof(void *) || (alignment & (alignment - 1)) != 0) {
		errno = EINVAL;
		return NULL;
	}
	void *p = NULL;
	int rc = posix_memalign(&p, alignment, size);
	if (rc != 0) {
		errno = rc;
		return NULL;
	}
	return p;
}

void hw_sys_aligned_free(void *ptr) {
	free(ptr);
}

#ifdef __GLIBC__
// Cap glibc malloc arenas so multi-worker + resolver + curl threads do not bloat virtual memory
// and RSS with up to 8*NCPU arenas. Respect an explicit MALLOC_ARENA_MAX environment override.
__attribute__((constructor)) static void hw_sys_glibc_tune(void) {
	if (!getenv("MALLOC_ARENA_MAX")) {
		(void)mallopt(M_ARENA_MAX, 4);
	}
}
#endif
