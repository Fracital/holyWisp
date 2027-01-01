/*
 * holywisp/sys.h for macOS. A development port: correct, not tuned. Nothing is spliced (remote
 * payloads are copied, the path every small read takes on Linux too) and the workers share one
 * listening socket.
 */
#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>

// <util.h> declares this, and the SDK subset a cross-compiler carries may not have that header.
// The function itself is in libSystem.
struct termios;
pid_t forkpty(int *master, char *name, struct termios *termp, struct winsize *winp);
// Declared directly so older macOS SDK subsets without <sys/clonefile.h> still compile cleanly.
int clonefile(const char *src, const char *dst, uint32_t flags);

// No MSG_NOSIGNAL here: the socket carries the property instead.
static int socket_prepare(int fd, int nonblock) {
	int one = 1;
	if (hw_set_cloexec(fd) != 0 || (nonblock && hw_set_nonblock(fd) != 0) ||
	    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0) {
		int saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}
	return fd;
}

// Track sockets known to be non-blocking from hw_sys_socket(..., 1) or hw_sys_accept so
// hw_sys_send_now skips the redundant fcntl(F_GETFL) syscall on them.
#define HW_NB_TRACK_MAX 65536
static _Atomic uint64_t g_nb_bits[HW_NB_TRACK_MAX / 64];

static void nb_track_set(int fd, int nonblock) {
	if (fd < 0 || fd >= HW_NB_TRACK_MAX) return;
	uint64_t mask = (uint64_t)1 << (fd & 63);
	if (nonblock) {
		atomic_fetch_or_explicit(&g_nb_bits[fd >> 6], mask, memory_order_relaxed);
	} else {
		atomic_fetch_and_explicit(&g_nb_bits[fd >> 6], ~mask, memory_order_relaxed);
	}
}

static int nb_track_is_set(int fd) {
	if (fd < 0 || fd >= HW_NB_TRACK_MAX) return 0;
	uint64_t mask = (uint64_t)1 << (fd & 63);
	return (atomic_load_explicit(&g_nb_bits[fd >> 6], memory_order_relaxed) & mask) != 0;
}

int hw_sys_socket(int domain, int type, int protocol, int nonblock) {
	int fd = socket(domain, type, protocol);
	if (fd < 0) return -1;
	if (socket_prepare(fd, nonblock) < 0) return -1;
	nb_track_set(fd, nonblock);
	return fd;
}

int hw_sys_accept(int listen_fd, struct sockaddr *addr, socklen_t *addr_len) {
	int fd = accept(listen_fd, addr, addr_len);
	if (fd < 0) return -1;
	if (socket_prepare(fd, 1) < 0) return -1;
	nb_track_set(fd, 1);
	return fd;
}

ssize_t hw_sys_send_now(int fd, const void *buf, size_t len) {
	// XNU's send honours only the socket's own non-blocking flag: with MSG_DONTWAIT a blocking
	// socket still waits for room, as long as the peer does not read. The socket carries
	// SO_NOSIGPIPE.
	if (nb_track_is_set(fd)) return send(fd, buf, len, 0);
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl < 0) return -1;
	if (fl & O_NONBLOCK) return send(fd, buf, len, 0);
	if (fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0) return -1;
	ssize_t n = send(fd, buf, len, 0);
	int saved = errno;
	fcntl(fd, F_SETFL, fl);
	errno = saved;
	return n;
}

int hw_sys_connect(int fd, const struct sockaddr *addr, socklen_t len) {
	return connect(fd, addr, len);
}

ssize_t hw_sys_send(int fd, const void *buf, size_t len, int flags) {
	return send(fd, buf, len, flags);
}

ssize_t hw_sys_recv(int fd, void *buf, size_t len, int flags) {
	return recv(fd, buf, len, flags);
}

ssize_t hw_sys_sendmsg(int fd, const struct msghdr *msg, int flags) {
	return sendmsg(fd, msg, flags);
}

void hw_sys_keepalive(int fd, int idle_s, int interval_s, int count) {
	// The idle time goes by another name here.
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &idle_s, sizeof(idle_s));
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval_s, sizeof(interval_s));
	setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
}

int hw_sys_set_tcp_lowat(int fd, int bytes) {
	if (fd < 0 || bytes <= 0) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}

void hw_sys_tune_tcp_listener(int fd, int qlen) {
	(void)fd;
	(void)qlen;
}

int hw_sys_attach_tcp_reuseport_cpu(int fd, int n) {
	(void)fd;
	(void)n;
	return 0;
}

int hw_sys_listen_more(int first, const char *host, uint16_t port, int backlog) {
	// The duplicate shares the listening socket and its non-blocking mode.
	return fcntl(first, F_DUPFD_CLOEXEC, 0);
}

int hw_sys_relay_pipe(int fds[2], size_t want, size_t min, size_t *size) {
	errno = ENOTSUP;
	return -1;
}

ssize_t hw_sys_splice(int from, int to, size_t n, int more) {
	errno = ENOSYS;
	return -1;
}

int hw_sys_has_close_reset(void) {
	return 0;
}

int hw_sys_close_reset(int fd) {
	nb_track_set(fd, 0);
	close(fd);
	return 0;
}

int hw_sys_tcp_reset_reuse(int fd) {
	(void)fd;
	return 0;
}

hw_sys_uring *hw_sys_uring_new(void) {
	return NULL;
}

void hw_sys_uring_free(hw_sys_uring *ur) {
	(void)ur;
}

void hw_sys_tcp_reset_reuse_batch(hw_sys_uring *ur, const int *fds, int n, uint8_t *reused_out) {
	(void)ur;
	for (int i = 0; i < n; i++) {
		close(fds[i]);
		reused_out[i] = 0;
	}
}

int hw_sys_random(void *buf, size_t len) {
	// Seeded from the kernel and reseeded by it; it cannot fail.
	arc4random_buf(buf, len);
	return 0;
}

int hw_sys_has_udp_unreachable(void) {
	return 1;
}

// macOS has no socket marks for policy routing.
size_t hw_sys_recv_buffer(int fd, int bytes) {
	setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
	int got = 0;
	socklen_t gl = sizeof(got);
	return getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &got, &gl) == 0 && got > 0 ? (size_t)got : 0;
}

size_t hw_sys_udp_buffers(int fd, int bytes) {
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
	return hw_sys_recv_buffer(fd, bytes);
}

int hw_sys_has_mark(void) {
	return 0;
}

int hw_sys_set_mark(int fd, uint32_t mark) {
	(void)fd;
	(void)mark;
	errno = ENOTSUP;
	return -1;
}

// One socket, one worker: the kernel can only spread datagrams by their addresses here.
int hw_sys_has_udp_steer(void) {
	return 0;
}

int hw_sys_udp_steer(const int fds[], size_t n) {
	(void)fds;
	(void)n;
	errno = ENOTSUP;
	return -1;
}

int hw_sys_recv_batch(int fd, hw_sys_dgram *d, size_t n) {
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	size_t got = 0;
	while (got < n) {
		// A recvmsg that fails takes the socket's error with it, and after a datagram this call
		// returns the count, not the error: a port unreachable behind queued datagrams would be
		// lost. So past the first, read only while one is queued, and leave the error to the
		// next call, as recvmmsg does on Linux (kqueue reports a socket with an error readable).
		int queued = 0;
		if (got > 0 && (ioctl(fd, FIONREAD, &queued) != 0 || queued <= 0)) break;
		struct iovec iov = {.iov_base = d[got].buf, .iov_len = d[got].cap};
		struct msghdr mh;
		memset(&mh, 0, sizeof(mh));
		mh.msg_name = &d[got].addr;
		mh.msg_namelen = sizeof(d[got].addr);
		mh.msg_iov = &iov;
		mh.msg_iovlen = 1;
		ssize_t r = recvmsg(fd, &mh, MSG_DONTWAIT);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) break;
		d[got].len = (mh.msg_flags & MSG_TRUNC) ? 0 : (size_t)r;
		d[got].segment = d[got].len;
		d[got].addr_len = mh.msg_namelen;
		got++;
	}
	return got > 0 ? (int)got : -1;
}

struct hw_sys_udp_rx {
	size_t slots;
	size_t stride;
	size_t cap;
	uint8_t *mem;
	size_t headroom;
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
	rx->stride = stride;
	rx->cap = cap;
	rx->headroom = headroom;
	return rx;
}

void hw_sys_udp_rx_free(hw_sys_udp_rx *rx) {
	if (!rx) return;
	free(rx->mem);
	free(rx);
}

int hw_sys_udp_rx_recv(hw_sys_udp_rx *rx, int fd, uint8_t **bufs, size_t *lens) {
	size_t got = 0;
	while (got < rx->slots) {
		uint8_t *buf = rx->mem + got * rx->stride + rx->headroom;
		ssize_t r;
		do {
			r = recv(fd, buf, rx->cap, MSG_DONTWAIT);
		} while (r < 0 && errno == EINTR);
		if (r < 0) return got > 0 ? (int)got : -1;
		bufs[got] = buf;
		lens[got] = (size_t)r;
		got++;
	}
	return (int)got;
}

int hw_sys_recv_batch_connected(int fd, hw_sys_dgram *d, size_t n) {
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	size_t got = 0;
	while (got < n) {
		ssize_t r;
		do {
			r = recv(fd, d[got].buf, d[got].cap, MSG_DONTWAIT);
		} while (r < 0 && errno == EINTR);
		if (r < 0) return got > 0 ? (int)got : -1;
		d[got].len = (size_t)r;
		d[got].segment = (size_t)r;
		d[got].addr_len = 0;
		got++;
	}
	return (int)got;
}

int hw_sys_send_batch(int fd, const hw_sys_dgram *d, size_t n) {
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	size_t sent = 0;
	while (sent < n) {
		ssize_t r = d[sent].addr_len ? sendto(fd, d[sent].buf, d[sent].len, MSG_DONTWAIT,
		                                      (const struct sockaddr *)&d[sent].addr, d[sent].addr_len)
		                             : send(fd, d[sent].buf, d[sent].len, MSG_DONTWAIT);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) break;
		sent++;
	}
	return sent > 0 ? (int)sent : -1;
}

int hw_sys_send_batch_connected_nogso(int fd, const struct iovec *iov, size_t n) {
	return hw_sys_send_batch_connected(fd, iov, n);
}

int hw_sys_send_batch_connected(int fd, const struct iovec *iov, size_t n) {
	if (n > HW_SYS_BATCH_MAX) n = HW_SYS_BATCH_MAX;
	size_t sent = 0;
	while (sent < n) {
		ssize_t r = send(fd, iov[sent].iov_base, iov[sent].iov_len, MSG_DONTWAIT);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) break;
		sent++;
	}
	return sent > 0 ? (int)sent : -1;
}

// No segmentation offload: every datagram is a write and a read of its own.
int hw_sys_has_udp_gso(void) {
	return 0;
}

int hw_sys_udp_gro(int fd) {
	(void)fd;
	return 0;
}

// libSystem's crypt(3) is FreeBSD's DES one: the traditional two-character salt and BSDi's "_"
// form. It knows no `$id$` method (SHA-crypt, yescrypt, bcrypt) and does not fail on one either:
// "$6$salt$..." is hashed as DES with the salt "$6", 13 characters that no stored hash equals.
int hw_sys_has_crypt(const char *setting) {
	return setting[0] != '$';
}

int hw_sys_crypt(const char *key, const char *setting, char *out, size_t out_cap) {
	// crypt(3) returns a static buffer; auth is far from the data path, so one lock is enough.
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	int r = -1;
	pthread_mutex_lock(&lock);
	const char *got = crypt(key, setting);
	if (got && got[0] != '*') {
		size_t n = strlen(got);
		if (n > 0 && n < out_cap) {
			memcpy(out, got, n + 1);
			r = 0;
		}
	}
	pthread_mutex_unlock(&lock);
	return r;
}

// No affinity masks or CPU quotas a process can see here: the CPUs online.
int hw_sys_cpu_count(void) {
	long online = sysconf(_SC_NPROCESSORS_ONLN);
	return online > 0 && online < INT_MAX ? (int)online : 1;
}

int hw_sys_pin_worker_cpu(int worker_index) {
	(void)worker_index;
	return -1;
}

int hw_sys_has_pty(void) {
	return 1;
}

pid_t hw_sys_pty_spawn(char *const argv[], int *master) {
	pid_t pid = forkpty(master, NULL, NULL, NULL);
	if (pid < 0) return -1;
	if (pid == 0) {
		// Nothing of the server's goes into the command. A descriptor is made close-on-exec in a
		// second call here (hw_sys_socket and friends), and a fork on another thread between the
		// two would hand the child a client's socket or the listener: close everything above the
		// terminal's three, whatever its flags.
		int top = getdtablesize();
		for (int fd = 3; fd < top; fd++) close(fd);
		// An ignored signal stays ignored across exec, where a shell cannot even set it back, and
		// a blocked one blocked: the server blocks the two it takes on a thread.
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

#ifndef IP_DONTFRAG
#define IP_DONTFRAG 28 // macOS 11
#endif
#ifndef IPV6_DONTFRAG
#define IPV6_DONTFRAG 62
#endif

int hw_sys_udp_no_fragment(int fd) {
	// The family decides which option must take; a socket not bound yet has none to tell (Windows
	// refuses getsockname then), and takes whichever applies. A dual-stack socket's IPv4 datagrams
	// follow the IPv4 option, so an IPv6 socket gets both.
	struct sockaddr_storage ss;
	memset(&ss, 0, sizeof(ss));
	socklen_t sl = sizeof(ss);
	int family = getsockname(fd, (struct sockaddr *)&ss, &sl) == 0 ? ss.ss_family : AF_UNSPEC;
	int v4 = 1, v6 = 1;
	int r4 = setsockopt(fd, IPPROTO_IP, IP_DONTFRAG, (const void *)&v4, sizeof(v4));
	if (family == AF_INET) return r4 == 0 ? 0 : -1;
	int r6 = setsockopt(fd, IPPROTO_IPV6, IPV6_DONTFRAG, (const void *)&v6, sizeof(v6));
	if (family == AF_INET6) return r6 == 0 ? 0 : -1;
	return r4 == 0 || r6 == 0 ? 0 : -1;
}

int hw_sys_poll_us(struct pollfd *fds, nfds_t n, int64_t timeout_us) {
	// poll's timeout is in milliseconds: rounded up, so a timer is not polled for in a loop.
	int64_t ms = timeout_us < 0 ? -1 : (timeout_us + 999) / 1000;
	return poll(fds, n, ms > INT_MAX ? INT_MAX : (int)ms);
}

unsigned hw_sys_poll_resolution_us(void) {
	return 1000;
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
	hw_sys_thread_begin(u->name);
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

// A development port: threads are named (macOS names only the calling thread), and a crash is
// left to the system's own crash reporter, which writes a report with every thread's stack.
void *hw_sys_thread_begin(const char *name) {
	pthread_setname_np(name);
	return NULL;
}

void hw_sys_thread_end(void *stack) {
	(void)stack;
}

int hw_sys_crash_init(const char *version) {
	(void)version;
	errno = ENOTSUP;
	return -1;
}

void hw_sys_crash_refresh_modules(void) {
}

int hw_sys_crash_thread(pthread_t th) {
	int e = pthread_kill(th, SIGABRT);
	if (e == 0) return 0;
	errno = e;
	return -1;
}

int hw_sys_memory(uint64_t *current, uint64_t *max) {
	*current = 0;
	*max = 0;
	errno = ENOTSUP;
	return -1;
}

ssize_t hw_sys_sendfile(int sock_fd, int file_fd, uint64_t *offset, size_t count) {
	if (count == 0) return 0;
	off_t len = (off_t)(count > (size_t)INT64_MAX ? (size_t)INT64_MAX : count);
	int r = sendfile(file_fd, sock_fd, (off_t)*offset, &len, NULL, 0);
	if (len > 0) {
		*offset += (uint64_t)len;
		return (ssize_t)len;
	}
	if (r == 0) return 0;
	return -1;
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

#include <dlfcn.h>

void *hw_sys_dlopen(const char *name) {
	return dlopen(name, RTLD_LAZY | RTLD_LOCAL);
}

void *hw_sys_dlsym(void *handle, const char *symbol) {
	return handle ? dlsym(handle, symbol) : NULL;
}

void hw_sys_dlclose(void *handle) {
	if (handle) dlclose(handle);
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
	const char *home = getenv("HOME");
	if (home && home[0] == '/') {
		int n = snprintf(buf, cap, "%s/Library/Application Support/holywisp", home);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	int n = snprintf(buf, cap, "/tmp/holywisp");
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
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

	// True APFS CoW clone; creates a distinct inode so chmod is safe.
	if (clonefile(src, dst, 0) == 0) {
		if (want_mode != (st.st_mode & 07777)) (void)chmod(dst, want_mode);
		return 0;
	}
	if (errno == EEXIST) return -1;

	// Fallback: mode-checked hardlink (never chmod shared inode).
	if ((st.st_mode & 07777) == want_mode && link(src, dst) == 0) return 0;
	if (errno == EEXIST) return -1;

	// Fallback: plain copy.
	int src_fd = open(src, O_RDONLY | O_CLOEXEC);
	if (src_fd < 0) return -1;
	int dst_fd = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, want_mode);
	if (dst_fd < 0) {
		int saved = errno;
		close(src_fd);
		errno = saved;
		return -1;
	}
	uint8_t buf[65536];
	int rc = 0;
	for (;;) {
		ssize_t nr = read(src_fd, buf, sizeof(buf));
		if (nr < 0) {
			if (errno == EINTR) continue;
			rc = -1;
			break;
		}
		if (nr == 0) break;
		ssize_t off = 0;
		while (off < nr) {
			ssize_t nw = write(dst_fd, buf + off, (size_t)(nr - off));
			if (nw < 0) {
				if (errno == EINTR) continue;
				rc = -1;
				break;
			}
			off += nw;
		}
		if (rc != 0) break;
	}
	int saved = errno;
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
	return 0;
}

int hw_sys_sd_notify(const char *msg) {
	(void)msg;
	return 0;
}

// XNU caps POSIX shm_open names at PSHMNAMLEN (31 bytes including the leading '/').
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
	char shm_name[32];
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

	struct stat st;
	memset(&st, 0, sizeof(st));
	if (fstat(fd, &st) != 0) {
		int saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}
	if (size_out) *size_out = st.st_size > 0 ? (size_t)st.st_size : 0;
	return fd;
}

int hw_sys_shm_unlink(const char *name) {
	char shm_name[32];
	if (shm_format_name(name, shm_name, sizeof(shm_name)) != 0) return -1;
	return shm_unlink(shm_name);
}

void *hw_sys_shm_map(int fd, size_t size_bytes, int writable) {
	if (size_bytes == 0) {
		errno = EINVAL;
		return NULL;
	}
	int prot = PROT_READ | (writable ? PROT_WRITE : 0);
	int flags = (fd >= 0) ? MAP_SHARED : (MAP_PRIVATE | MAP_ANON);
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
	(void)fd;
	(void)seal_flags;
	errno = ENOTSUP;
	return -1;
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
