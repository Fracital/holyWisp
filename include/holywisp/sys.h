/*
 * holywisp/sys.h - the calls that differ between kernels.
 *
 * holyWisp is written for Linux; macOS and Windows are ports for development machines. Everything
 * the three disagree on is declared here and implemented once for each, in sys_linux.c,
 * sys_darwin.c and sys_win32.c, and the event loop has a backend per kernel (loop_epoll.c,
 * loop_kqueue.c, loop_select.c). The conditional below is the only one in the tree: code elsewhere
 * calls these and stays the same on all of them. (On Windows the POSIX socket calls themselves are
 * supplied by src/compat/win32, which is why this file can include <sys/socket.h> there.)
 */
#ifndef HOLYWISP_SYS_H
#define HOLYWISP_SYS_H

#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include <sys/socket.h>
#include <sys/types.h>

// send(2) flags. Without MSG_NOSIGNAL the socket itself is marked (hw_sys_socket, hw_sys_accept)
// so a write to a closed peer is EPIPE and never a signal. MSG_MORE is only a hint.
#if defined(__linux__)
#define HW_MSG_NOSIGNAL MSG_NOSIGNAL
#define HW_MSG_MORE     MSG_MORE
#else
#define HW_MSG_NOSIGNAL 0
#define HW_MSG_MORE     0
#endif

// socket(2), close-on-exec, non-blocking when `nonblock`, and never raising SIGPIPE.
int hw_sys_socket(int domain, int type, int protocol, int nonblock);
// accept(2) with the same three properties, always non-blocking.
int hw_sys_accept(int listen_fd, struct sockaddr *addr, socklen_t *addr_len);

// send(2) on a stream socket from hw_sys_socket or hw_sys_accept that never waits, whether the
// socket is blocking or not: the bytes it took now, which may be fewer than len, or -1 with errno
// (EAGAIN or EWOULDBLOCK when it took none; EPIPE or ECONNRESET, never a signal, when the peer is
// gone). The socket is as blocking afterwards as it was before. Linux and Windows have a flag for
// this; macOS's send ignores MSG_DONTWAIT and waits for room, so there the socket is made
// non-blocking for the one call, and it must be one that no other thread uses meanwhile.
ssize_t hw_sys_send_now(int fd, const void *buf, size_t len);

// Fast non-blocking socket I/O (raw inline syscall on Linux to bypass glibc cancellation wrappers).
struct msghdr;
int hw_sys_connect(int fd, const struct sockaddr *addr, socklen_t len);
ssize_t hw_sys_send(int fd, const void *buf, size_t len, int flags);
ssize_t hw_sys_recv(int fd, void *buf, size_t len, int flags);
ssize_t hw_sys_sendmsg(int fd, const struct msghdr *msg, int flags);

// Tune TCP keepalive on a socket that has SO_KEEPALIVE: the first probe after idle_s seconds of
// silence, then one every interval_s, and the peer is given up on after `count` unanswered.
void hw_sys_keepalive(int fd, int idle_s, int interval_s, int count);

// Cap unsent TCP send-queue bytes before the kernel reports the socket writable again
// (Linux TCP_NOTSENT_LOWAT; clean no-op on macOS/Windows). Callers should pass 64-128 KiB on
// interactive Wisp/WebSocket streams to prevent BBR send-buffer bloat, and leave bulk HTTP/CDN
// sendfile sockets at the kernel default so EPOLLOUT does not thrash. Returns 0 on success (or
// no-op), or -1 with errno on invalid arguments or setsockopt failure.
int hw_sys_set_tcp_lowat(int fd, int bytes);

// Best-effort tuning on a TCP listening socket: enables TCP_FASTOPEN (bounded queue depth,
// defaulting to 256 when qlen <= 0) on Linux. Avoids TCP_DEFER_ACCEPT because deferring accept()
// on silent peers breaks immediate max-handshakes-per-ip 429 rejection. Never fails startup if
// the kernel disallows the option; clean no-op on macOS/Windows.
void hw_sys_tune_tcp_listener(int fd, int qlen);

// Attach a classic BPF program (Linux SO_ATTACH_REUSEPORT_CBPF) to a TCP SO_REUSEPORT listener
// group so incoming connections are steered by SKF_AD_CPU modulo `n` (the listener count),
// keeping accept() local to the pinned worker on that CPU. Best-effort: falls back cleanly to
// the kernel's default SO_REUSEPORT hash on error or non-Linux. Returns 0 on success (or no-op
// when n <= 1 or on macOS/Windows), or -1 with errno on failure.
int hw_sys_attach_tcp_reuseport_cpu(int fd, int n);

// A listener for one more worker on the address `first` is bound to. Linux binds another
// SO_REUSEPORT socket and the kernel deals connections out between them. macOS gives every
// connection to one of such sockets, so there the result is a duplicate of `first` and the
// workers accept from one queue. -1 with errno on failure.
int hw_sys_listen_more(int first, const char *host, uint16_t port, int backlog);

// A non-blocking pipe to relay socket payloads through without copying them: fds[0] is read,
// fds[1] written. Its capacity is `want` if the kernel grants it and at least `min`, reported in
// *size. -1 with errno when no such pipe can be had (ENOBUFS: only a smaller one; ENOTSUP: this
// kernel cannot splice), and the caller copies instead.
int hw_sys_relay_pipe(int fds[2], size_t want, size_t min, size_t *size);
// Move up to n bytes from one descriptor to the other, one of them a relay pipe, without
// blocking. With `more`, the caller has more bytes for `to` right behind these, so a socket may
// hold back a partly filled segment for them, as MSG_MORE does for a send; the bytes are sent all
// the same once the next write without it is made. The byte count, 0 at end of input, or -1 with
// errno (EAGAIN when nothing can move, EINVAL/ENOSYS when the pair cannot be spliced).
ssize_t hw_sys_splice(int from, int to, size_t n, int more);

// Zero-copy (Linux sendfile(2)) or buffered file-to-socket send, non-blocking. Reads from
// `file_fd` at `*offset`, writes up to `count` bytes to `sock_fd`, advances `*offset` by the
// bytes sent, and returns that count, 0 at EOF, or -1 with errno (EAGAIN when the socket is full).
ssize_t hw_sys_sendfile(int sock_fd, int file_fd, uint64_t *offset, size_t count);

// Canonicalize an existing filesystem path into `resolved[0..cap)`. Returns `resolved` on success
// or NULL with errno on failure (missing path, path too long).
char *hw_sys_realpath(const char *path, char *resolved, size_t cap);

// Whether hw_sys_close_reset ever does more than close.
int hw_sys_has_close_reset(void);
// Close a connected TCP socket the caller has no more use for, without what an ordinary close
// leaves behind: the connection in TIME_WAIT for a minute, and its local port taken for as long.
// It is reset instead, but only when the peer has acknowledged every byte written to it.
// Otherwise, and where the kernel cannot tell, this is close(2): nothing that was written is ever
// dropped on its way to the peer. 1 when the connection was reset, 0 when it was closed.
int hw_sys_close_reset(int fd);
// Reset a connected TCP socket back to unconnected (AF_UNSPEC) for reuse without closing the fd
// or removing it from epoll, only when the peer has acknowledged every written byte (SIOCOUTQ == 0).
// Returns 1 if the socket was reset and is ready for a new connect(), 0 if the caller must close it.
int hw_sys_tcp_reset_reuse(int fd);
// Per-worker io_uring batcher for resetting/closing multiple TCP sockets in 2 ring submissions
// instead of 2N syscalls. Silently falls back to direct syscalls if io_uring is unavailable.
typedef struct hw_sys_uring hw_sys_uring;
hw_sys_uring *hw_sys_uring_new(void);
void hw_sys_uring_free(hw_sys_uring *ur);
// For each fd in fds[0..n), checks SIOCOUTQ == 0 and resets via connect(AF_UNSPEC) (reused_out[i]=1),
// or closes the fd cleanly with FIN (reused_out[i]=0) if unacked bytes remain or reset fails.
void hw_sys_tcp_reset_reuse_batch(hw_sys_uring *ur, const int *fds, int n, uint8_t *reused_out);

// Whether a datagram that a socket from hw_sys_socket sends to a port nothing listens on comes back
// as an error on that socket (ECONNREFUSED from a later send or receive on a connected socket), so
// a UDP stream to a closed port can be closed as unreachable. 0 where such a datagram is just lost
// and the socket goes on as if it had been delivered.
int hw_sys_has_udp_unreachable(void);

// ---- UDP for the WebTransport listener (docs/webtransport.md, "Connection IDs and steering")

// Whether hw_sys_udp_steer can work here. Where it cannot, the listener opens one UDP socket, on
// one worker, and that worker owns every WebTransport connection.
int hw_sys_has_udp_steer(void);
// Steer the datagrams that reach a group of UDP sockets bound one after another with
// SO_REUSEPORT to the same address, fds[0] first, by the QUIC connection ID they carry: a datagram
// of at least 7 bytes goes to fds[i] when i is byte 1 (a short header, whose DCID starts there) or,
// for a long header whose DCID is 8 bytes, byte 6 (where that DCID starts). Everything else, and an
// index of n or more (a client's first Initial, whose DCID it chose itself), goes where the
// kernel's hash of the addresses sends it, which is the same socket for every datagram of one
// client address. The index holds while no socket of the group is closed. 0, or -1 with errno
// (ENOTSUP without hw_sys_has_udp_steer).
int hw_sys_udp_steer(const int fds[], size_t n);

// One datagram of a batch. To receive: buf and cap are the caller's, and len, segment, addr and
// addr_len come back (a read longer than cap comes back with len 0: it was cut, and is to be
// dropped). buf then holds len bytes, which are one datagram, or on a socket with hw_sys_udp_gro
// on several datagrams of one sender back to back: each `segment` bytes long but the last, which
// may be shorter (segment == len for one). To send: buf, len, addr, addr_len and alone are the
// caller's, and an addr_len of 0 sends to a connected socket's peer; run_start too.
typedef struct hw_sys_dgram {
	uint8_t *buf;
	size_t cap;
	size_t len;
	size_t segment;
	struct sockaddr_storage addr;
	socklen_t addr_len;
	// Sending: never in one write with others (Linux UDP_SEGMENT). A QUIC PMTU probe is one: a
	// hop that cannot carry it drops the whole write, and the packets that shared it with it.
	int alone;
	// Sending: never in one write with the datagram before it. One write of a run leaves the NIC
	// back to back however it was paced, so a sender marks the first datagram of each of its
	// pacer's releases, and a run is never more than one release.
	int run_start;
} hw_sys_dgram;

#define HW_SYS_BATCH_MAX 32    // the most datagrams (or coalesced reads) one batch call moves
#define HW_SYS_GRO_SLOT  65536 // the receive room a slot needs on a socket with hw_sys_udp_gro on

// Receive up to n datagrams from a non-blocking UDP socket, never waiting (one recvmmsg on Linux,
// one recvfrom after another elsewhere). The number of slots filled, at least 1, or -1 with errno
// (EAGAIN: none were waiting).
int hw_sys_recv_batch(int fd, hw_sys_dgram *d, size_t n);
int hw_sys_recv_batch_connected(int fd, hw_sys_dgram *d, size_t n);
// Persistent pre-initialized connected-UDP receive batch: avoids re-initializing mmsghdr/iovec
// and 5 KiB of stack structs on every read event. Each slot has `headroom` bytes before its
// payload pointer so callers can prepend framing headers in place for zero-copy sendmsg.
typedef struct hw_sys_udp_rx hw_sys_udp_rx;
hw_sys_udp_rx *hw_sys_udp_rx_new(size_t slots, size_t headroom, size_t cap);
void hw_sys_udp_rx_free(hw_sys_udp_rx *rx);
int hw_sys_udp_rx_recv(hw_sys_udp_rx *rx, int fd, uint8_t **bufs, size_t *lens);
// Send d[0..n) in order from a non-blocking UDP socket, never waiting (one sendmmsg on Linux).
// The number of datagrams sent from the front, at least 1, or -1 with errno when the first one
// could not go (EAGAIN: the socket buffer is full). Where the kernel can (hw_sys_has_udp_gso), a
// run of datagrams to one address, all of one length but the last, which may be shorter, is
// handed to it as one write that it cuts up again (Linux UDP_SEGMENT): the datagrams on the wire
// are the same, and a batch costs the kernel a few writes instead of one per datagram. A run ends
// before a datagram marked run_start, and never takes one marked alone.
struct iovec;
int hw_sys_send_batch(int fd, const hw_sys_dgram *d, size_t n);
// Fast path for a connected UDP socket: sends iov[0..n) directly without per-datagram addresses.
// Coalesces equal-sized runs with UDP_SEGMENT (GSO) where available.
int hw_sys_send_batch_connected(int fd, const struct iovec *iov, size_t n);
// Same as hw_sys_send_batch_connected, but never enables UDP_SEGMENT (GSO) and never disables GSO
// process-wide on failure. For relayed client UDP streams.
int hw_sys_send_batch_connected_nogso(int fd, const struct iovec *iov, size_t n);
// Whether hw_sys_send_batch coalesces runs at all here.
int hw_sys_has_udp_gso(void);
// Ask the kernel to hand a UDP socket the datagrams one sender sends back to back as one read
// (Linux UDP_GRO), which hw_sys_recv_batch then reports with their segment size. 1 when that is
// on, and from then on every slot given to hw_sys_recv_batch for this socket must have a cap of
// at least HW_SYS_GRO_SLOT, or a coalesced read is cut and lost. 0 where it cannot be had: every
// read is one datagram, as before.
int hw_sys_udp_gro(int fd);

// Ask for a receive and a send buffer of `bytes` each on a socket, past the system's cap where the
// process may (Linux: SO_RCVBUFFORCE and SO_SNDBUFFORCE, which take CAP_NET_ADMIN; without it
// net.core.rmem_max and wmem_max cap what is granted). Returns the receive buffer the socket now
// has, as the kernel counts it (Linux counts double what it grants, for its bookkeeping), 0 when
// it cannot say.
size_t hw_sys_udp_buffers(int fd, int bytes);
// The receive buffer alone, the same way: past the system's cap where the process may (Linux:
// SO_RCVBUFFORCE), the send buffer left as it is. For a socket that may queue a burst of datagrams
// before it is read (a UDP stream's, whose remote answers a window of them at once). Returns the
// receive buffer the socket now has, as the kernel counts it, 0 when it cannot say.
size_t hw_sys_recv_buffer(int fd, int bytes);

// Every datagram of a UDP socket leaves whole with the don't-fragment bit set, whatever the path
// MTU the system has learnt (Linux IP_PMTUDISC_PROBE, macOS IP_DONTFRAG, Windows
// IP_DONTFRAGMENT; their IPv6 twins). One the path cannot carry is lost on the way, never sent in
// fragments. QUIC finds its own datagram size by probing (RFC 8899) and needs a probe that does not
// fit to be lost: a probe that got through fragmented made every packet after it two fragments,
// and the loss of either cost the packet. 0, or -1 with errno.
int hw_sys_udp_no_fragment(int fd);

// poll(2) with the timeout in microseconds (-1: none, 0: do not wait), never cut short: where the
// kernel waits only in milliseconds (macOS, Windows) it is rounded up to the next one. Linux
// waits in ppoll, to within its timer slack. What poll returns, EINTR included.
int hw_sys_poll_us(struct pollfd *fds, nfds_t n, int64_t timeout_us);
// The unit hw_sys_poll_us keeps a timeout in: 1 (microseconds) on Linux, 1000 where it rounds up.
unsigned hw_sys_poll_resolution_us(void);

// The CPU time the calling thread has used, in microseconds, on a clock that only goes forward;
// 0 where it cannot be read. A worker compares two readings to learn how busy its loop is.
uint64_t hw_sys_thread_cpu_us(void);

// Whether hw_sys_set_mark can work at all here.
int hw_sys_has_mark(void);
// Give a socket a firewall mark (Linux SO_MARK), which policy routing can send out another way:
// the WARP tunnels pick their UDP this way. Takes CAP_NET_ADMIN. 0, or -1 with errno (EPERM
// without the capability; ENOTSUP without hw_sys_has_mark), and then the socket is as it was.
int hw_sys_set_mark(int fd, uint32_t mark);

// Fill buf with len bytes from the kernel's random source, the one that is fit for keys: nothing
// about them can be guessed from the clock, the pid or earlier output. 0, or -1 when the kernel
// has none to give, and then buf holds nothing to rely on.
int hw_sys_random(void *buf, size_t len);

// Whether hw_sys_crypt knows the method of `setting` (a stored hash, or a method and salt), so
// that a password hashed that way can ever match. The server refuses a config holding a hash
// this says no to, rather than leave it to never match. Windows has no crypt(3), so it is never;
// macOS's knows the traditional DES form and none of the `$id$` ones (it would take "$6$..." for
// DES with "$6" as the salt, which matches no hash made elsewhere); on Linux it is always, and
// the C library judges the method when it hashes. This and hw_sys_crypt are the server's: on
// Linux they are in libholywisp-server, with libcrypt, so that the client does not need it.
int hw_sys_has_crypt(const char *setting);
// crypt(3): hash `key` with the method and salt of `setting` into out. 0, or -1 when the hash
// does not fit or the method is unknown. Thread-safe. Which methods exist is the C library's
// business: glibc and musl know $5$ and $6$ (libxcrypt also $y$ and $2b$), macOS only DES.
int hw_sys_crypt(const char *key, const char *setting, char *out, size_t out_cap);

// Load a shared library on demand (server-only, so optional libraries like libcurl do not add
// startup RSS when their feature is not configured). NULL when the library or symbol is absent.
void *hw_sys_dlopen(const char *name);
void *hw_sys_dlsym(void *handle, const char *symbol);
void hw_sys_dlclose(void *handle);

// How many CPUs this process may run on, at least 1: what a worker per CPU should count. Linux
// takes the affinity mask (taskset, a container's cpuset) and no more than a cgroup v2 CPU quota
// allows on the way to the root (cpu.max, rounded up: Docker's --cpus); elsewhere the CPUs online.
int hw_sys_cpu_count(void);

// Pin the calling worker thread via pthread_setaffinity_np to the (worker_index % allowed_cpus)-th
// CPU in the process's current sched_getaffinity mask so container/cpuset limits are honored
// (clean no-op on macOS/Windows). Returns the pinned CPU id (>= 0) on Linux, or -1 if skipped or
// unsupported.
int hw_sys_pin_worker_cpu(int worker_index);

// Whether hw_sys_pty_spawn can work at all here.
int hw_sys_has_pty(void);
// Run argv[0] (looked up on PATH) with the arguments argv on a new pseudo-terminal with default
// settings and TERM=xterm-256color, with SIGPIPE at its default whatever the caller has made of
// it, no signal blocked (hw_sys_user_signals blocks two), and with none of the caller's descriptors. The child's pid,
// with the terminal's master side in *master: non-blocking, close-on-exec, read and written like a socket, EIO once the
// child has gone. -1 with errno (ENOTSUP without hw_sys_has_pty).
pid_t hw_sys_pty_spawn(char *const argv[], int *master);
// Tell the terminal behind `master` the size of its window.
void hw_sys_pty_resize(int master, uint16_t rows, uint16_t cols);
// End a child of hw_sys_pty_spawn and reap it: hang up, and kill it if that did not end it at once.
void hw_sys_pty_end(pid_t pid);

// The operator's two signals, SIGUSR1 and SIGUSR2 where there are such: fn(1) is called for each
// SIGUSR1 sent to the process and fn(2) for each SIGUSR2, on a thread of its own that does
// nothing else, so fn may log or lock as any thread may and nothing is ever interrupted to run
// it. Two of one kind sent before the first is taken may come as one call. Call it once, before
// any other thread exists: the calling thread, and every thread it makes afterwards, has both
// signals blocked, and a thread made before would still die of one. 0, or -1 with errno
// (ENOTSUP where there are no such signals: Windows), and then nothing has changed.
int hw_sys_user_signals(void (*fn)(int which));
// The two that stop a process, SIGTERM and SIGINT, the same way: fn(1) for each SIGTERM, fn(2) for
// each SIGINT, on a thread of its own, so that stopping may take as long as it takes (a drain) and
// lock what it needs. The same rules as hw_sys_user_signals: once, before any other thread. 0, or
// -1 with errno (ENOTSUP: Windows, where the caller's own handlers stay the way to stop).
int hw_sys_stop_signals(void (*fn)(int which));
// SIGHUP, on a thread of its own (as hw_sys_stop_signals): fn(1) for each SIGHUP, so the reload
// hook may lock what it needs and wake the maintenance thread immediately. Call once, before any
// other thread exists. 0, or -1 with errno (ENOTSUP: Windows).
int hw_sys_reload_signal(void (*fn)(int which));

// Thread names and crash reports. The library names the threads it makes; only the server binary
// turns the reports on (hw_sys_crash_init), so a program that links the library keeps its own.
//
// Name the calling thread (the first 15 bytes): what top -H, ps -L, gdb, perf and a crash report
// call it. Once crash reports are on, the thread also gets an alternate signal stack, so that its
// own stack running over is reported too. Returns what hw_sys_thread_end takes back, NULL when
// there is nothing to.
void *hw_sys_thread_begin(const char *name);
// Before a thread that called hw_sys_thread_begin returns: its alternate stack given back and the
// one it had before (a sanitizer's) put back.
void hw_sys_thread_end(void *stack);
// From now on SIGSEGV, SIGBUS, SIGFPE, SIGILL and SIGABRT write a report to stderr, a line at a
// time: the signal, its code and address and what the address looks like (a null pointer, the
// thread's stack guard), who sent it when it was sent, the name of the thread that took it, and
// that thread's return addresses, each as module+offset for addr2line. Then the signal's default
// action ends the process, so its exit status, and a core where they are on, are a crash's. A
// signal that already has a handler (a sanitizer's) is left to it. `version` heads the report.
// Call it once, before the threads it should cover exist. 0, or -1 with errno (ENOTSUP where
// there is no such report: macOS, Windows).
int hw_sys_crash_init(const char *version);
// Refresh the cached module table used by crash reports (call after dlopen).
void hw_sys_crash_refresh_modules(void);
// Make the thread `th` of this process take SIGABRT, so that the report is its own: a watchdog's
// answer to a thread that has stopped. 0, or -1 with errno (ENOTSUP where a thread cannot be
// signalled: Windows), and the caller then ends the process itself.
int hw_sys_crash_thread(pthread_t th);

// This process's memory as its cgroup counts it (Linux, cgroup v2), which is what a unit's
// MemoryMax= kills it for: *current what it is charged now (the kernel's socket buffers and pipes
// included), *max the tightest memory.max from its cgroup up to the root, 0 for none. 0, or -1
// with errno (ENOENT: no cgroup v2; ENOTSUP: macOS, Windows).
int hw_sys_memory(uint64_t *current, uint64_t *max);

// Enumerate every public IPv4 address (network byte order) on UP non-loopback interfaces, excluding
// the host's primary outbound IPv4 (probed via UDP connect). Used by `egress-source-pool = auto`.
// Returns the number of addresses written to out[0..cap), or -1 on error (0 when none found).
int hw_sys_list_public_ipv4(uint32_t *out, int cap);

// Platform path to the OS hosts file ("/etc/hosts" on POSIX, "%SystemRoot%\System32\drivers\etc\hosts" on Windows).
const char *hw_sys_hosts_path(char *buf, size_t cap);

// Platform directory for user-level runtime manifests (e.g. $XDG_RUNTIME_DIR/holywisp on Linux,
// ~/Library/Application Support/holywisp on macOS, %LOCALAPPDATA%\holywisp on Windows).
// Returns 0 on success with `buf` populated, -1 if unavailable.
int hw_sys_runtime_dir(char *buf, size_t cap);

// Clone a regular file from `src` to `dst` with requested `mode` (0 preserves src's mode bits).
// Linux tries FICLONE (CoW on btrfs/xfs), then mode-checked hardlink on same-dev ext4 (never
// chmod-ing a shared inode in place), then copy_file_range/read+write fallback on EXDEV.
// macOS tries APFS clonefile(2), then mode-checked link(2), then copy fallback.
// Windows uses CopyFileA (failing if `dst` already exists).
// Returns 0 on success, -1 with errno on failure.
int hw_sys_clone_file(const char *src, const char *dst, mode_t mode);

// Whether OS-level child sandboxing (hw_sandbox_run_cmd) is available on this platform.
// Returns 1 on Linux, 0 on macOS/Windows.
int hw_sys_sandbox_available(void);

// Send a readiness/watchdog datagram to systemd's NOTIFY_SOCKET (e.g. "READY=1", "WATCHDOG=1").
// No-op returning 0 when NOTIFY_SOCKET is unset or unsupported.
int hw_sys_sd_notify(const char *msg);

// ---- Shared memory backing primitives for holywisp/shm_arena.h ----

// Open or create a named cross-process shared-memory backing descriptor. `name` is a logical
// arena name (with or without a leading '/'); embedded slashes are rejected with EINVAL. When
// `create` is non-zero, attempts atomic creation first (*created_out = 1, sized to `size_bytes`)
// and attaches to an existing segment (*created_out = 0) on EEXIST. When `create` is zero, opens
// an existing segment only. `writable` requests read-write access. If `size_out` is non-NULL,
// receives the backing object's byte size. Returns a close-on-exec fd >= 0, or -1 with errno
// (ENOTSUP where named POSIX shm is unavailable).
int hw_sys_shm_open(const char *name, size_t size_bytes, int create, int writable, int *created_out, size_t *size_out);

// Unlink a named shared-memory object created by hw_sys_shm_open. Existing mappings stay valid
// until closed. Returns 0 on success, -1 with errno (ENOTSUP where unsupported).
int hw_sys_shm_unlink(const char *name);

// Map `size_bytes` from `fd` (MAP_SHARED when fd >= 0) or an anonymous private mapping (when
// fd < 0). `writable` requests read-write protection; otherwise read-only. Returns the mapped
// base pointer, or NULL with errno on failure.
void *hw_sys_shm_map(int fd, size_t size_bytes, int writable);

// Unmap a region returned by hw_sys_shm_map.
void hw_sys_shm_unmap(void *base, size_t size_bytes);

// Switch a mapped region to read-only protection (used by HW_SHM_SEAL_WRITE).
// Returns 0 on success, -1 with errno on failure.
int hw_sys_shm_protect_ro(void *base, size_t size_bytes);

// Apply kernel file seals (Linux F_ADD_SEALS) to a sealable descriptor when supported.
// `seal_flags` uses HW_SHM_SEAL_* bits (1=shrink, 2=grow, 4=write). Returns 0 on success, or -1
// with errno (ENOTSUP/EINVAL when the kernel or backing fd does not support seals).
int hw_sys_shm_seal_fd(int fd, uint32_t seal_flags);

// System memory page size in bytes (at least 4096).
size_t hw_sys_page_size(void);

// Allocate `size` bytes aligned to `alignment` (power of two >= sizeof(void *)).
// Must be released with hw_sys_aligned_free() (on Windows _aligned_malloc cannot be passed to free()).
void *hw_sys_aligned_alloc(size_t alignment, size_t size);
void hw_sys_aligned_free(void *ptr);

#endif
