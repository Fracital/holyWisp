/*
 * holywisp-nano: freestanding zero-dependency static x86-64 Linux Wisp v1
 * WebSocket TCP relay using raw Linux syscalls and epoll.
 */
#include <stddef.h>
#include <stdint.h>

extern long sys_syscall0(long nr);
extern long sys_syscall1(long nr, long a1);
extern long sys_syscall2(long nr, long a1, long a2);
extern long sys_syscall3(long nr, long a1, long a2, long a3);
extern long sys_syscall4(long nr, long a1, long a2, long a3, long a4);
extern long sys_syscall5(long nr, long a1, long a2, long a3, long a4, long a5);
extern long sys_syscall6(long nr, long a1, long a2, long a3, long a4, long a5, long a6);

extern void *nano_memcpy(void *dst, const void *src, size_t n);
extern void *nano_memset(void *dst, int c, size_t n);
extern void *nano_memmove(void *dst, const void *src, size_t n);

/* Linux x86-64 syscall numbers. */
#define SYS_read          0
#define SYS_write         1
#define SYS_close         3
#define SYS_rt_sigaction  13
#define SYS_ioctl         16
#define SYS_socket        41
#define SYS_connect       42
#define SYS_sendto        44
#define SYS_bind          49
#define SYS_listen        50
#define SYS_setsockopt    54
#define SYS_getsockopt    55
#define SYS_epoll_wait    232
#define SYS_epoll_ctl     233
#define SYS_splice        275
#define SYS_accept4       288
#define SYS_epoll_create1 291
#define SYS_pipe2         293

/* Linux socket, epoll, signal, and errno constants. */
#define AF_INET           2
#define SOCK_STREAM       1
#define SOCK_NONBLOCK     0x800
#define SOCK_CLOEXEC      0x80000
#define O_NONBLOCK        0x800
#define O_CLOEXEC         0x80000
#define FIONREAD          0x541B
#define SPLICE_F_MOVE     1U
#define SPLICE_F_NONBLOCK 2U
#define SPLICE_THRESH     1024U
#define SPLICE_MAX        65530U
#define SOL_SOCKET     1
#define SO_REUSEADDR   2
#define SO_ERROR       4
#define IPPROTO_TCP    6
#define TCP_NODELAY    1
#define MSG_NOSIGNAL   0x4000

#define EPOLL_CLOEXEC  0x80000
#define EPOLL_CTL_ADD  1
#define EPOLL_CTL_DEL  2
#define EPOLL_CTL_MOD  3
#define EPOLLIN        0x001U
#define EPOLLOUT       0x004U
#define EPOLLERR       0x008U
#define EPOLLHUP       0x010U
#define EPOLLRDHUP     0x2000U

#define SIGPIPE        13
#define EINTR          4
#define EAGAIN         11
#define ECONNREFUSED   111
#define EINPROGRESS    115

/* Protocol constants. */
#define WISP_CONNECT       0x01
#define WISP_DATA          0x02
#define WISP_CONTINUE      0x03
#define WISP_CLOSE         0x04
#define WISP_STREAM_TCP    0x01
#define WISP_INIT_WINDOW   127U

#define WISP_CLOSE_EOF     0x02
#define WISP_CLOSE_ERR     0x03
#define WISP_CLOSE_INVALID 0x41
#define WISP_CLOSE_UNREACH 0x42
#define WISP_CLOSE_REFUSED 0x44

/* Compact static pools sized for low VmRSS (< 256 KiB active). */
#define MAX_CONNS        16
#define MAX_STREAMS      32
#define MAX_EVENTS       32
#define HTTP_RX_CAP      4096
#define CONN_TX_CAP      24576
#define STREAM_OUT_CAP   24576
#define CTRL_BUF_CAP     512
#define RELAY_CHUNK_CAP  16384
#define LISTEN_BACKLOG   64

#define TAG_LISTEN       1U
#define TAG_CLIENT       2U
#define TAG_REMOTE       3U

#define MAKE_TAG(kind, idx) (((uint64_t)(kind) << 32) | (uint32_t)(idx))
#define TAG_KIND(tag)       ((uint32_t)((tag) >> 32))
#define TAG_IDX(tag)        ((uint32_t)((tag) & 0xffffffffU))

struct k_sockaddr_in {
	uint16_t sin_family;
	uint16_t sin_port;
	uint32_t sin_addr;
	uint8_t sin_zero[8];
};

struct k_epoll_event {
	uint32_t events;
	uint64_t data;
} __attribute__((packed));

struct k_sigaction {
	void (*handler)(int);
	unsigned long flags;
	void (*restorer)(void);
	unsigned long mask;
};

enum conn_state {
	CONN_FREE = 0,
	CONN_HTTP,
	CONN_WS,
	CONN_CLOSING
};

enum ws_phase {
	WS_HDR0 = 0,
	WS_HDR_LEN,
	WS_HDR_MASK,
	WS_PAYLOAD
};

enum stream_state {
	STREAM_FREE = 0,
	STREAM_CONNECTING,
	STREAM_OPEN
};

struct stream {
	uint8_t state;
	uint8_t continue_pending;
	uint16_t conn_idx;
	int fd;
	uint32_t id;
	uint32_t remaining;
	uint32_t out_off;
	uint32_t out_len;
	uint32_t ep_events;
	uint8_t out_buf[STREAM_OUT_CAP];
};

struct conn {
	uint8_t state;
	uint8_t ws_phase;
	uint8_t ws_opcode;
	uint8_t ws_fin;
	uint8_t ws_masked;
	uint8_t ws_in_data;
	uint8_t ws_need;
	uint8_t ws_have;
	uint8_t ws_mask[4];
	uint8_t ws_hdr[8];
	uint8_t ws_hdr_got;
	uint8_t wisp_type;
	uint8_t wisp_hdr[5];
	uint8_t wisp_hdr_got;
	uint8_t ctrl_len_overflow;
	int fd;
	int pipe_fd[2];
	uint8_t splice_hdr[9];
	uint8_t splice_hdr_off;
	uint8_t splice_hdr_len;
	uint32_t splice_rem;
	uint32_t ep_events;
	uint32_t http_len;
	uint64_t ws_rem;
	uint64_t ws_pos;
	uint32_t wisp_stream_id;
	uint32_t ctrl_len;
	uint32_t tx_off;
	uint32_t tx_len;
	uint8_t http_buf[HTTP_RX_CAP];
	uint8_t ctrl_buf[CTRL_BUF_CAP];
	uint8_t tx_buf[CONN_TX_CAP];
};

static int g_epfd;
static struct conn g_conns[MAX_CONNS];
static struct stream g_streams[MAX_STREAMS];
static uint8_t g_io_buf[RELAY_CHUNK_CAP];

/* Raw syscall wrappers. */
static inline long sys_read(int fd, void *buf, size_t len) {
	return sys_syscall3(SYS_read, fd, (long)buf, (long)len);
}

static inline long sys_write(int fd, const void *buf, size_t len) {
	return sys_syscall3(SYS_write, fd, (long)buf, (long)len);
}

static inline long sys_sendto(int fd, const void *buf, size_t len, int flags) {
	return sys_syscall6(SYS_sendto, fd, (long)buf, (long)len, flags, 0, 0);
}

static inline long sys_close(int fd) {
	return sys_syscall1(SYS_close, fd);
}

static inline long sys_socket(int domain, int type, int proto) {
	return sys_syscall3(SYS_socket, domain, type, proto);
}

static inline long sys_connect(int fd, const struct k_sockaddr_in *addr, uint32_t len) {
	return sys_syscall3(SYS_connect, fd, (long)addr, len);
}

static inline long sys_bind(int fd, const struct k_sockaddr_in *addr, uint32_t len) {
	return sys_syscall3(SYS_bind, fd, (long)addr, len);
}

static inline long sys_listen(int fd, int backlog) {
	return sys_syscall2(SYS_listen, fd, backlog);
}

static inline long sys_setsockopt(int fd, int level, int opt, const void *val, uint32_t len) {
	return sys_syscall5(SYS_setsockopt, fd, level, opt, (long)val, len);
}

static inline long sys_getsockopt(int fd, int level, int opt, void *val, uint32_t *len) {
	return sys_syscall5(SYS_getsockopt, fd, level, opt, (long)val, (long)len);
}

static inline long sys_accept4(int fd, struct k_sockaddr_in *addr, uint32_t *len, int flags) {
	return sys_syscall4(SYS_accept4, fd, (long)addr, (long)len, flags);
}

static inline long sys_epoll_create1(int flags) {
	return sys_syscall1(SYS_epoll_create1, flags);
}

static inline long sys_epoll_ctl(int epfd, int op, int fd, struct k_epoll_event *ev) {
	return sys_syscall4(SYS_epoll_ctl, epfd, op, fd, (long)ev);
}

static inline long sys_epoll_wait(int epfd, struct k_epoll_event *evs, int maxevs, int timeout) {
	return sys_syscall4(SYS_epoll_wait, epfd, (long)evs, maxevs, timeout);
}

static inline long sys_rt_sigaction(int sig, const struct k_sigaction *act, struct k_sigaction *oldact, size_t sigsetsize) {
	return sys_syscall4(SYS_rt_sigaction, sig, (long)act, (long)oldact, (long)sigsetsize);
}

static inline long sys_ioctl(int fd, unsigned long req, void *arg) {
	return sys_syscall3(SYS_ioctl, fd, (long)req, (long)arg);
}

static inline long sys_pipe2(int fds[2], int flags) {
	return sys_syscall2(SYS_pipe2, (long)fds, flags);
}

static inline long sys_splice(int fd_in, long *off_in, int fd_out, long *off_out, size_t len, unsigned flags) {
	return sys_syscall6(SYS_splice, fd_in, (long)off_in, fd_out, (long)off_out, (long)len, flags);
}

static inline int conn_splice_busy(const struct conn *c) {
	return c->splice_hdr_off < c->splice_hdr_len || c->splice_rem > 0;
}

/* Tiny string and byte-order helpers. */
static size_t nano_strlen(const char *s) {
	size_t n = 0;
	while (s[n]) n++;
	return n;
}

static int nano_streq(const char *a, const char *b) {
	while (*a && *b) {
		if (*a != *b) return 0;
		a++;
		b++;
	}
	return *a == *b;
}

static int nano_starts_with(const char *s, const char *prefix, const char **rest) {
	while (*prefix) {
		if (*s != *prefix) return 0;
		s++;
		prefix++;
	}
	if (rest) *rest = s;
	return 1;
}

static uint8_t ascii_lower(uint8_t c) {
	if (c >= 'A' && c <= 'Z') return (uint8_t)(c + ('a' - 'A'));
	return c;
}

static int mem_eq_ci(const char *a, const char *b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (ascii_lower((uint8_t)a[i]) != ascii_lower((uint8_t)b[i])) return 0;
	}
	return 1;
}

static int contains_ci(const char *hay, size_t hay_len, const char *needle) {
	size_t nlen = nano_strlen(needle);
	if (nlen == 0 || hay_len < nlen) return 0;
	for (size_t i = 0; i + nlen <= hay_len; i++) {
		if (mem_eq_ci(hay + i, needle, nlen)) return 1;
	}
	return 0;
}

static uint16_t htons16(uint16_t v) {
	return (uint16_t)((v >> 8) | (v << 8));
}

static uint16_t le16(const uint8_t *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xffU);
	p[1] = (uint8_t)((v >> 8) & 0xffU);
	p[2] = (uint8_t)((v >> 16) & 0xffU);
	p[3] = (uint8_t)((v >> 24) & 0xffU);
}

static void write_all_fd(int fd, const char *s) {
	size_t len = nano_strlen(s);
	size_t off = 0;
	while (off < len) {
		long n = sys_write(fd, s + off, len - off);
		if (n == -EINTR) continue;
		if (n <= 0) break;
		off += (size_t)n;
	}
}

static int parse_u16(const char *s, uint16_t *out) {
	uint32_t v = 0;
	if (!*s) return -1;
	while (*s) {
		if (*s < '0' || *s > '9') return -1;
		v = v * 10U + (uint32_t)(*s - '0');
		if (v > 65535U) return -1;
		s++;
	}
	*out = (uint16_t)v;
	return 0;
}

static int parse_ipv4_n(const char *s, size_t len, uint32_t *out_net) {
	if (len == 9 && mem_eq_ci(s, "localhost", 9)) {
		uint8_t b[4] = {127, 0, 0, 1};
		nano_memcpy(out_net, b, 4);
		return 0;
	}
	uint8_t octets[4];
	size_t i = 0;
	for (int k = 0; k < 4; k++) {
		if (i >= len || s[i] < '0' || s[i] > '9') return -1;
		uint32_t v = 0;
		size_t digits = 0;
		while (i < len && s[i] >= '0' && s[i] <= '9') {
			v = v * 10U + (uint32_t)(s[i] - '0');
			if (v > 255U || ++digits > 3) return -1;
			i++;
		}
		octets[k] = (uint8_t)v;
		if (k < 3) {
			if (i >= len || s[i] != '.') return -1;
			i++;
		}
	}
	if (i != len) return -1;
	nano_memcpy(out_net, octets, 4);
	return 0;
}

/* Compact SHA-1 + Base64 for RFC 6455 Sec-WebSocket-Accept. */
static uint32_t rotl32(uint32_t x, uint32_t n) {
	return (x << n) | (x >> (32U - n));
}

static void sha1_block(uint32_t h[5], const uint8_t block[64]) {
	uint32_t w[80];
	for (int i = 0; i < 16; i++) {
		w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
		       ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
	}
	for (int i = 16; i < 80; i++) {
		w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	}
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
	for (int i = 0; i < 80; i++) {
		uint32_t f, k;
		if (i < 20) {
			f = (b & c) | ((~b) & d);
			k = 0x5A827999U;
		} else if (i < 40) {
			f = b ^ c ^ d;
			k = 0x6ED9EBA1U;
		} else if (i < 60) {
			f = (b & c) | (b & d) | (c & d);
			k = 0x8F1BBCDCU;
		} else {
			f = b ^ c ^ d;
			k = 0xCA62C1D6U;
		}
		uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
		e = d;
		d = c;
		c = rotl32(b, 30);
		b = a;
		a = tmp;
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
}

static void sha1_compute(const uint8_t *data, size_t len, uint8_t out[20]) {
	uint32_t h[5] = {0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
	uint8_t blk[64];
	size_t off = 0;
	while (off + 64 <= len) {
		sha1_block(h, data + off);
		off += 64;
	}
	size_t rem = len - off;
	nano_memset(blk, 0, 64);
	if (rem > 0) nano_memcpy(blk, data + off, rem);
	blk[rem] = 0x80;
	if (rem > 55) {
		sha1_block(h, blk);
		nano_memset(blk, 0, 64);
	}
	uint64_t bits = (uint64_t)len * 8ULL;
	for (int i = 0; i < 8; i++) blk[63 - i] = (uint8_t)((bits >> (i * 8)) & 0xffU);
	sha1_block(h, blk);
	for (int i = 0; i < 5; i++) {
		out[i * 4] = (uint8_t)((h[i] >> 24) & 0xffU);
		out[i * 4 + 1] = (uint8_t)((h[i] >> 16) & 0xffU);
		out[i * 4 + 2] = (uint8_t)((h[i] >> 8) & 0xffU);
		out[i * 4 + 3] = (uint8_t)(h[i] & 0xffU);
	}
}

static size_t base64_encode(const uint8_t *in, size_t len, char *out) {
	static const char alpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i = 0, o = 0;
	while (i + 3 <= len) {
		uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
		out[o++] = alpha[(v >> 18) & 63];
		out[o++] = alpha[(v >> 12) & 63];
		out[o++] = alpha[(v >> 6) & 63];
		out[o++] = alpha[v & 63];
		i += 3;
	}
	if (len - i == 2) {
		uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8);
		out[o++] = alpha[(v >> 18) & 63];
		out[o++] = alpha[(v >> 12) & 63];
		out[o++] = alpha[(v >> 6) & 63];
		out[o++] = '=';
	} else if (len - i == 1) {
		uint32_t v = (uint32_t)in[i] << 16;
		out[o++] = alpha[(v >> 18) & 63];
		out[o++] = alpha[(v >> 12) & 63];
		out[o++] = '=';
		out[o++] = '=';
	}
	out[o] = '\0';
	return o;
}

/* Epoll registration helper. */
static void epoll_set(int fd, uint64_t tag, uint32_t *cur, uint32_t want) {
	if (*cur == want) return;
	struct k_epoll_event ev;
	ev.events = want;
	ev.data = tag;
	int op = (*cur == 0) ? EPOLL_CTL_ADD : (want == 0 ? EPOLL_CTL_DEL : EPOLL_CTL_MOD);
	sys_epoll_ctl(g_epfd, op, fd, want == 0 ? NULL : &ev);
	*cur = want;
}

static void conn_update_epoll(uint32_t ci);
static void stream_update_epoll(uint32_t si);
static void stream_close(uint32_t si, int notify_client, uint8_t reason);
static void conn_close(uint32_t ci);

static void compact_buf(uint8_t *buf, uint32_t *off, uint32_t *len) {
	if (*off == 0) return;
	if (*off >= *len) {
		*off = 0;
		*len = 0;
		return;
	}
	uint32_t rem = *len - *off;
	nano_memmove(buf, buf + *off, rem);
	*off = 0;
	*len = rem;
}

static int conn_tx_queue(struct conn *c, const uint8_t *data, size_t len) {
	if (c->tx_len > CONN_TX_CAP || c->tx_off > c->tx_len) return -1;
	uint32_t rem = c->tx_len - c->tx_off;
	if (CONN_TX_CAP - rem < len) return -1;
	if (CONN_TX_CAP - c->tx_len < len) compact_buf(c->tx_buf, &c->tx_off, &c->tx_len);
	nano_memcpy(c->tx_buf + c->tx_len, data, len);
	c->tx_len += (uint32_t)len;
	return 0;
}

static size_t conn_tx_free(const struct conn *c) {
	uint32_t rem = c->tx_len - c->tx_off;
	return CONN_TX_CAP - rem;
}

static int conn_send_ws_frame(uint32_t ci, uint8_t opcode, const uint8_t *payload, size_t len) {
	struct conn *c = &g_conns[ci];
	uint8_t hdr[10];
	size_t hlen = 2;
	hdr[0] = (uint8_t)(0x80U | (opcode & 0x0fU));
	if (len < 126) {
		hdr[1] = (uint8_t)len;
	} else if (len <= 65535) {
		hdr[1] = 126;
		hdr[2] = (uint8_t)((len >> 8) & 0xffU);
		hdr[3] = (uint8_t)(len & 0xffU);
		hlen = 4;
	} else {
		hdr[1] = 127;
		for (int i = 0; i < 8; i++) hdr[9 - i] = (uint8_t)((len >> (i * 8)) & 0xffU);
		hlen = 10;
	}
	if (conn_tx_free(c) < hlen + len) return -1;
	conn_tx_queue(c, hdr, hlen);
	if (len > 0) conn_tx_queue(c, payload, len);
	conn_update_epoll(ci);
	return 0;
}

static size_t write_wisp_hdr(uint8_t hdr[15], uint8_t type, uint32_t stream_id, size_t len) {
	size_t wlen = 5 + len;
	size_t hlen = 2;
	hdr[0] = 0x82;
	if (wlen < 126) {
		hdr[1] = (uint8_t)wlen;
	} else if (wlen <= 65535) {
		hdr[1] = 126;
		hdr[2] = (uint8_t)((wlen >> 8) & 0xffU);
		hdr[3] = (uint8_t)(wlen & 0xffU);
		hlen = 4;
	} else {
		hdr[1] = 127;
		for (int i = 0; i < 8; i++) hdr[9 - i] = (uint8_t)((wlen >> (i * 8)) & 0xffU);
		hlen = 10;
	}
	hdr[hlen] = type;
	put_le32(hdr + hlen + 1, stream_id);
	return hlen + 5;
}

static int conn_send_wisp_packet(uint32_t ci, uint8_t type, uint32_t stream_id, const uint8_t *payload, size_t len) {
	struct conn *c = &g_conns[ci];
	uint8_t hdr[15];
	size_t thlen = write_wisp_hdr(hdr, type, stream_id, len);
	if (conn_tx_free(c) < thlen + len) return -1;
	conn_tx_queue(c, hdr, thlen);
	if (len > 0) conn_tx_queue(c, payload, len);
	conn_update_epoll(ci);
	return 0;
}

static void conn_send_ws_close(uint32_t ci, uint16_t code) {
	struct conn *c = &g_conns[ci];
	uint8_t p[2] = {(uint8_t)(code >> 8), (uint8_t)(code & 0xffU)};
	conn_send_ws_frame(ci, 0x08, p, 2);
	c->state = CONN_CLOSING;
	conn_update_epoll(ci);
}

static void conn_send_continue(uint32_t ci, uint32_t stream_id, uint32_t rem) {
	uint8_t p[4];
	put_le32(p, rem);
	conn_send_wisp_packet(ci, WISP_CONTINUE, stream_id, p, 4);
}

static void conn_send_wisp_close(uint32_t ci, uint32_t stream_id, uint8_t reason) {
	conn_send_wisp_packet(ci, WISP_CLOSE, stream_id, &reason, 1);
}

static void conn_update_epoll(uint32_t ci) {
	struct conn *c = &g_conns[ci];
	if (c->state == CONN_FREE) return;
	uint32_t want = EPOLLRDHUP;
	if (c->state != CONN_CLOSING) want |= EPOLLIN;
	if (c->tx_len > c->tx_off || conn_splice_busy(c)) want |= EPOLLOUT;
	epoll_set(c->fd, MAKE_TAG(TAG_CLIENT, ci), &c->ep_events, want);
}

static void stream_update_epoll(uint32_t si) {
	struct stream *s = &g_streams[si];
	if (s->state == STREAM_FREE) return;
	struct conn *c = &g_conns[s->conn_idx];
	uint32_t want = EPOLLRDHUP;
	if (s->state == STREAM_CONNECTING) {
		want |= EPOLLOUT;
	} else {
		/* Pause remote reads while a splice frame is in flight or client tx buffer is full. */
		if (c->state == CONN_WS && !conn_splice_busy(c) && conn_tx_free(c) >= 1024) want |= EPOLLIN;
		if (s->out_len > s->out_off) want |= EPOLLOUT;
	}
	epoll_set(s->fd, MAKE_TAG(TAG_REMOTE, si), &s->ep_events, want);
}

static void conn_update_all_streams(uint32_t ci) {
	for (uint32_t i = 0; i < MAX_STREAMS; i++) {
		if (g_streams[i].state != STREAM_FREE && g_streams[i].conn_idx == ci) {
			stream_update_epoll(i);
		}
	}
}

static void stream_close(uint32_t si, int notify_client, uint8_t reason) {
	struct stream *s = &g_streams[si];
	if (s->state == STREAM_FREE) return;
	uint32_t ci = s->conn_idx;
	uint32_t id = s->id;
	epoll_set(s->fd, MAKE_TAG(TAG_REMOTE, si), &s->ep_events, 0);
	sys_close(s->fd);
	s->fd = -1;
	s->state = STREAM_FREE;
	s->out_off = 0;
	s->out_len = 0;
	s->continue_pending = 0;
	if (notify_client && g_conns[ci].state == CONN_WS) {
		conn_send_wisp_close(ci, id, reason);
	}
}

static void conn_close(uint32_t ci) {
	struct conn *c = &g_conns[ci];
	if (c->state == CONN_FREE) return;
	for (uint32_t i = 0; i < MAX_STREAMS; i++) {
		if (g_streams[i].state != STREAM_FREE && g_streams[i].conn_idx == ci) {
			stream_close(i, 0, 0);
		}
	}
	epoll_set(c->fd, MAKE_TAG(TAG_CLIENT, ci), &c->ep_events, 0);
	sys_close(c->fd);
	if (c->pipe_fd[0] >= 0) sys_close(c->pipe_fd[0]);
	if (c->pipe_fd[1] >= 0) sys_close(c->pipe_fd[1]);
	c->pipe_fd[0] = -1;
	c->pipe_fd[1] = -1;
	c->splice_hdr_off = 0;
	c->splice_hdr_len = 0;
	c->splice_rem = 0;
	c->fd = -1;
	c->state = CONN_FREE;
	c->tx_off = 0;
	c->tx_len = 0;
	c->http_len = 0;
}

static int find_stream(uint32_t ci, uint32_t stream_id) {
	for (int i = 0; i < MAX_STREAMS; i++) {
		if (g_streams[i].state != STREAM_FREE && g_streams[i].conn_idx == ci && g_streams[i].id == stream_id) {
			return i;
		}
	}
	return -1;
}

static void stream_flush_out(uint32_t si) {
	struct stream *s = &g_streams[si];
	while (s->state == STREAM_OPEN && s->out_len > s->out_off) {
		long n = sys_sendto(s->fd, s->out_buf + s->out_off, s->out_len - s->out_off, MSG_NOSIGNAL);
		if (n == -EINTR) continue;
		if (n == -EAGAIN) break;
		if (n <= 0) {
			stream_close(si, 1, WISP_CLOSE_ERR);
			return;
		}
		s->out_off += (uint32_t)n;
	}
	if (s->out_off == s->out_len) {
		s->out_off = 0;
		s->out_len = 0;
		if (s->state == STREAM_OPEN && s->continue_pending) {
			s->continue_pending = 0;
			s->remaining = WISP_INIT_WINDOW;
			conn_send_continue(s->conn_idx, s->id, WISP_INIT_WINDOW);
		}
	}
	stream_update_epoll(si);
}

static void stream_write_data(uint32_t si, const uint8_t *data, size_t len) {
	struct stream *s = &g_streams[si];
	if (s->state == STREAM_FREE || len == 0) return;

	size_t off = 0;
	if (s->state == STREAM_OPEN && s->out_len == s->out_off) {
		while (off < len) {
			long n = sys_sendto(s->fd, data + off, len - off, MSG_NOSIGNAL);
			if (n == -EINTR) continue;
			if (n == -EAGAIN) break;
			if (n <= 0) {
				stream_close(si, 1, WISP_CLOSE_ERR);
				return;
			}
			off += (size_t)n;
		}
	}
	if (off < len) {
		size_t need = len - off;
		uint32_t rem = s->out_len - s->out_off;
		if (STREAM_OUT_CAP - rem < need) {
			stream_close(si, 1, WISP_CLOSE_ERR);
			return;
		}
		if (STREAM_OUT_CAP - s->out_len < need) compact_buf(s->out_buf, &s->out_off, &s->out_len);
		nano_memcpy(s->out_buf + s->out_len, data + off, need);
		s->out_len += (uint32_t)need;
		stream_update_epoll(si);
	}
}

static void conn_flush_tx(uint32_t ci) {
	struct conn *c = &g_conns[ci];
	/* Drain any in-flight zero-copy WS frame header and pipe payload before tx_buf. */
	while (c->state != CONN_FREE && c->splice_hdr_off < c->splice_hdr_len) {
		long n = sys_sendto(c->fd, c->splice_hdr + c->splice_hdr_off,
		                    (size_t)(c->splice_hdr_len - c->splice_hdr_off), MSG_NOSIGNAL);
		if (n == -EINTR) continue;
		if (n == -EAGAIN) goto update;
		if (n <= 0) {
			conn_close(ci);
			return;
		}
		c->splice_hdr_off = (uint8_t)(c->splice_hdr_off + (uint8_t)n);
	}
	if (c->splice_hdr_off == c->splice_hdr_len) {
		c->splice_hdr_off = 0;
		c->splice_hdr_len = 0;
	}
	while (c->state != CONN_FREE && c->splice_rem > 0) {
		long n = sys_splice(c->pipe_fd[0], NULL, c->fd, NULL, c->splice_rem, SPLICE_F_MOVE | SPLICE_F_NONBLOCK);
		if (n == -EINTR) continue;
		if (n == -EAGAIN) goto update;
		if (n <= 0) {
			conn_close(ci);
			return;
		}
		c->splice_rem -= (uint32_t)n;
	}
	while (c->state != CONN_FREE && c->tx_len > c->tx_off) {
		long n = sys_sendto(c->fd, c->tx_buf + c->tx_off, c->tx_len - c->tx_off, MSG_NOSIGNAL);
		if (n == -EINTR) continue;
		if (n == -EAGAIN) break;
		if (n <= 0) {
			conn_close(ci);
			return;
		}
		c->tx_off += (uint32_t)n;
	}
	if (c->state == CONN_FREE) return;
	if (c->tx_off == c->tx_len) {
		c->tx_off = 0;
		c->tx_len = 0;
		if (c->state == CONN_CLOSING && !conn_splice_busy(c)) {
			conn_close(ci);
			return;
		}
	}
update:
	conn_update_epoll(ci);
	if (c->state == CONN_WS) conn_update_all_streams(ci);
}

/* Zero-copy TCP -> pipe -> WS unmasked frame relay for bulk payloads (>= SPLICE_THRESH).
 * Returns 1 if spliced, 0 on EOF, 2 on EAGAIN, -1 to fall back to read(). */
static int stream_try_splice(uint32_t si, size_t avail) {
	struct stream *s = &g_streams[si];
	struct conn *c = &g_conns[s->conn_idx];
	if (c->pipe_fd[0] < 0) {
		if (sys_pipe2(c->pipe_fd, O_NONBLOCK | O_CLOEXEC) < 0) {
			c->pipe_fd[0] = -1;
			c->pipe_fd[1] = -1;
			return -1;
		}
	}
	size_t take = avail > SPLICE_MAX ? SPLICE_MAX : avail;
	long n;
	do {
		n = sys_splice(s->fd, NULL, c->pipe_fd[1], NULL, take, SPLICE_F_MOVE | SPLICE_F_NONBLOCK);
	} while (n == -EINTR);
	if (n == 0) return 0;
	if (n == -EAGAIN) return 2;
	if (n < 0) return -1;

	uint8_t tmp[15];
	size_t thlen = write_wisp_hdr(tmp, WISP_DATA, s->id, (size_t)n);
	nano_memcpy(c->splice_hdr, tmp, thlen);
	c->splice_hdr_off = 0;
	c->splice_hdr_len = (uint8_t)thlen;
	c->splice_rem = (uint32_t)n;
	conn_flush_tx(s->conn_idx);
	return 1;
}

static void handle_wisp_connect(uint32_t ci, uint32_t stream_id, const uint8_t *p, size_t len) {
	if (stream_id == 0) return;
	int existing = find_stream(ci, stream_id);
	if (existing >= 0) {
		stream_close((uint32_t)existing, 1, WISP_CLOSE_INVALID);
		return;
	}
	if (len < 3) {
		conn_send_wisp_close(ci, stream_id, WISP_CLOSE_INVALID);
		return;
	}
	uint8_t stype = p[0];
	uint16_t port = le16(p + 1);
	const char *host = (const char *)(p + 3);
	size_t host_len = len - 3;
	if (stype != WISP_STREAM_TCP || port == 0 || host_len == 0) {
		conn_send_wisp_close(ci, stream_id, WISP_CLOSE_INVALID);
		return;
	}
	uint32_t ip_net = 0;
	if (parse_ipv4_n(host, host_len, &ip_net) != 0) {
		conn_send_wisp_close(ci, stream_id, WISP_CLOSE_UNREACH);
		return;
	}
	int slot = -1;
	for (int i = 0; i < MAX_STREAMS; i++) {
		if (g_streams[i].state == STREAM_FREE) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		conn_send_wisp_close(ci, stream_id, WISP_CLOSE_ERR);
		return;
	}
	long fd = sys_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		conn_send_wisp_close(ci, stream_id, WISP_CLOSE_ERR);
		return;
	}
	int one = 1;
	sys_setsockopt((int)fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	struct k_sockaddr_in addr;
	nano_memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons16(port);
	addr.sin_addr = ip_net;

	long rc = sys_connect((int)fd, &addr, sizeof(addr));
	if (rc < 0 && rc != -EINPROGRESS) {
		sys_close((int)fd);
		uint8_t reason = (rc == -ECONNREFUSED) ? WISP_CLOSE_REFUSED : WISP_CLOSE_ERR;
		conn_send_wisp_close(ci, stream_id, reason);
		return;
	}
	struct stream *s = &g_streams[slot];
	s->state = (rc == 0) ? STREAM_OPEN : STREAM_CONNECTING;
	s->continue_pending = 0;
	s->conn_idx = (uint16_t)ci;
	s->fd = (int)fd;
	s->id = stream_id;
	s->remaining = WISP_INIT_WINDOW;
	s->out_off = 0;
	s->out_len = 0;
	s->ep_events = 0;
	stream_update_epoll((uint32_t)slot);
}

static void handle_wisp_control_end(uint32_t ci) {
	struct conn *c = &g_conns[ci];
	if (c->wisp_hdr_got < 5) return;
	uint8_t type = c->wisp_type;
	uint32_t sid = c->wisp_stream_id;
	if (type == WISP_CONNECT) {
		if (c->ctrl_len_overflow) {
			if (sid != 0) conn_send_wisp_close(ci, sid, WISP_CLOSE_INVALID);
		} else {
			handle_wisp_connect(ci, sid, c->ctrl_buf, c->ctrl_len);
		}
	} else if (type == WISP_CLOSE) {
		if (sid == 0) {
			conn_send_ws_close(ci, 1000);
		} else {
			int si = find_stream(ci, sid);
			if (si >= 0) stream_close((uint32_t)si, 0, 0);
		}
	} else if (type == WISP_DATA) {
		if (sid != 0) {
			int si = find_stream(ci, sid);
			if (si >= 0) {
				struct stream *s = &g_streams[si];
				if (s->remaining > 0) s->remaining--;
				if (s->remaining == 0) {
					if (s->out_len == s->out_off) {
						s->remaining = WISP_INIT_WINDOW;
						conn_send_continue(ci, sid, WISP_INIT_WINDOW);
					} else {
						s->continue_pending = 1;
					}
				}
			}
		}
	}
}

static void ws_consume_payload(uint32_t ci, const uint8_t *raw, size_t n) {
	struct conn *c = &g_conns[ci];
	if (c->ws_opcode & 0x08U) {
		for (size_t i = 0; i < n; i++) {
			uint8_t b = (uint8_t)(raw[i] ^ c->ws_mask[(c->ws_pos + i) & 3U]);
			if (c->ctrl_len < CTRL_BUF_CAP) c->ctrl_buf[c->ctrl_len++] = b;
		}
		c->ws_pos += n;
		return;
	}
	/* Streamed Wisp binary payload: parse 5-byte header, then stream DATA directly. */
	size_t i = 0;
	while (i < n && c->wisp_hdr_got < 5) {
		uint8_t b = (uint8_t)(raw[i] ^ c->ws_mask[(c->ws_pos + i) & 3U]);
		c->wisp_hdr[c->wisp_hdr_got++] = b;
		i++;
		if (c->wisp_hdr_got == 5) {
			c->wisp_type = c->wisp_hdr[0];
			c->wisp_stream_id = le32(c->wisp_hdr + 1);
			c->ctrl_len = 0;
			c->ctrl_len_overflow = 0;
		}
	}
	if (i < n) {
		size_t chunk = n - i;
		if (c->wisp_type == WISP_DATA && c->wisp_stream_id != 0) {
			uint8_t tmp[2048];
			while (chunk > 0) {
				size_t take = chunk > sizeof(tmp) ? sizeof(tmp) : chunk;
				for (size_t k = 0; k < take; k++) {
					tmp[k] = (uint8_t)(raw[i + k] ^ c->ws_mask[(c->ws_pos + i + k) & 3U]);
				}
				int si = find_stream(ci, c->wisp_stream_id);
				if (si >= 0) stream_write_data((uint32_t)si, tmp, take);
				i += take;
				chunk -= take;
			}
		} else {
			for (size_t k = 0; k < chunk; k++) {
				uint8_t b = (uint8_t)(raw[i + k] ^ c->ws_mask[(c->ws_pos + i + k) & 3U]);
				if (c->ctrl_len < CTRL_BUF_CAP) {
					c->ctrl_buf[c->ctrl_len++] = b;
				} else {
					c->ctrl_len_overflow = 1;
				}
			}
		}
	}
	c->ws_pos += n;
}

static void ws_finish_frame(uint32_t ci) {
	struct conn *c = &g_conns[ci];
	if (c->ws_opcode == 0x08) {
		conn_send_ws_frame(ci, 0x08, c->ctrl_buf, c->ctrl_len);
		c->state = CONN_CLOSING;
		conn_update_epoll(ci);
	} else if (c->ws_opcode == 0x09) {
		conn_send_ws_frame(ci, 0x0A, c->ctrl_buf, c->ctrl_len);
	} else if (c->ws_opcode == 0x0A) {
		/* Ignore pong. */
	} else if (c->ws_fin) {
		handle_wisp_control_end(ci);
		c->ws_in_data = 0;
		c->wisp_hdr_got = 0;
	}
	c->ws_phase = WS_HDR0;
	c->ctrl_len = 0;
}

static void ws_feed(uint32_t ci, const uint8_t *buf, size_t len) {
	struct conn *c = &g_conns[ci];
	size_t off = 0;
	while (off < len && c->state == CONN_WS) {
		uint8_t b = buf[off];
		switch (c->ws_phase) {
		case WS_HDR0: {
			c->ws_fin = (uint8_t)((b >> 7) & 1U);
			if (b & 0x70U) {
				conn_send_ws_close(ci, 1002);
				return;
			}
			uint8_t op = (uint8_t)(b & 0x0fU);
			if (op & 0x08U) {
				if (!c->ws_fin) {
					conn_send_ws_close(ci, 1002);
					return;
				}
				c->ctrl_len = 0;
			} else if (op == 0x01) {
				conn_send_ws_close(ci, 1003);
				return;
			} else if (op == 0x02) {
				if (c->ws_in_data) {
					conn_send_ws_close(ci, 1002);
					return;
				}
				c->ws_in_data = 1;
				c->wisp_hdr_got = 0;
				c->ctrl_len = 0;
			} else if (op == 0x00) {
				if (!c->ws_in_data) {
					conn_send_ws_close(ci, 1002);
					return;
				}
			} else {
				conn_send_ws_close(ci, 1002);
				return;
			}
			c->ws_opcode = op;
			c->ws_phase = WS_HDR_LEN;
			c->ws_hdr_got = 0;
			c->ws_have = 0;
			c->ws_need = 0;
			off++;
			break;
		}
		case WS_HDR_LEN:
			if (c->ws_need == 0) {
				c->ws_masked = (uint8_t)((b >> 7) & 1U);
				if (!c->ws_masked) {
					conn_send_ws_close(ci, 1002);
					return;
				}
				uint8_t code = (uint8_t)(b & 0x7fU);
				if ((c->ws_opcode & 0x08U) && code > 125) {
					conn_send_ws_close(ci, 1002);
					return;
				}
				off++;
				if (code < 126) {
					c->ws_rem = code;
					c->ws_phase = WS_HDR_MASK;
					c->ws_have = 0;
				} else {
					c->ws_need = (code == 126) ? 2 : 8;
					c->ws_hdr_got = 0;
				}
			} else {
				c->ws_hdr[c->ws_hdr_got++] = b;
				off++;
				if (c->ws_hdr_got == c->ws_need) {
					uint64_t plen = 0;
					for (uint8_t i = 0; i < c->ws_need; i++) plen = (plen << 8) | c->ws_hdr[i];
					c->ws_rem = plen;
					c->ws_phase = WS_HDR_MASK;
					c->ws_have = 0;
				}
			}
			break;
		case WS_HDR_MASK:
			c->ws_mask[c->ws_have++] = b;
			off++;
			if (c->ws_have == 4) {
				c->ws_pos = 0;
				if (c->ws_rem == 0) {
					ws_finish_frame(ci);
				} else {
					c->ws_phase = WS_PAYLOAD;
				}
			}
			break;
		case WS_PAYLOAD: {
			size_t avail = len - off;
			size_t take = (avail < c->ws_rem) ? avail : (size_t)c->ws_rem;
			ws_consume_payload(ci, buf + off, take);
			off += take;
			c->ws_rem -= take;
			if (c->ws_rem == 0) ws_finish_frame(ci);
			break;
		}
		}
	}
}

static size_t find_header_end(const uint8_t *buf, size_t len) {
	if (len < 4) return 0;
	for (size_t i = 0; i + 4 <= len; i++) {
		if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
			return i + 4;
		}
	}
	return 0;
}

static void handle_http(uint32_t ci) {
	struct conn *c = &g_conns[ci];
	size_t head_end = find_header_end(c->http_buf, c->http_len);
	if (head_end == 0) {
		if (c->http_len >= HTTP_RX_CAP) {
			static const char bad_req[] = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			conn_tx_queue(c, (const uint8_t *)bad_req, sizeof(bad_req) - 1);
			c->state = CONN_CLOSING;
			conn_update_epoll(ci);
		}
		return;
	}

	const char *req = (const char *)c->http_buf;
	size_t line_end = 0;
	while (line_end + 1 < head_end && !(req[line_end] == '\r' && req[line_end + 1] == '\n')) line_end++;
	if (line_end < 14 || !mem_eq_ci(req, "GET ", 4)) {
		static const char bad_req[] = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
		conn_tx_queue(c, (const uint8_t *)bad_req, sizeof(bad_req) - 1);
		c->state = CONN_CLOSING;
		conn_update_epoll(ci);
		return;
	}
	size_t path_start = 4;
	size_t path_end = path_start;
	while (path_end < line_end && req[path_end] != ' ') path_end++;
	size_t path_len = path_end - path_start;

	int is_upgrade = 0;
	const char *ws_key = NULL;
	size_t ws_key_len = 0;

	size_t pos = line_end + 2;
	while (pos + 2 <= head_end) {
		size_t nl = pos;
		while (nl + 1 < head_end && !(req[nl] == '\r' && req[nl + 1] == '\n')) nl++;
		if (nl == pos) break;
		size_t colon = pos;
		while (colon < nl && req[colon] != ':') colon++;
		if (colon < nl) {
			const char *name = req + pos;
			size_t nlen = colon - pos;
			const char *val = req + colon + 1;
			size_t vlen = nl - (colon + 1);
			while (vlen > 0 && (*val == ' ' || *val == '\t')) {
				val++;
				vlen--;
			}
			while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) vlen--;
			if (nlen == 7 && mem_eq_ci(name, "upgrade", 7) && contains_ci(val, vlen, "websocket")) {
				is_upgrade = 1;
			} else if (nlen == 17 && mem_eq_ci(name, "sec-websocket-key", 17)) {
				ws_key = val;
				ws_key_len = vlen;
			}
		}
		pos = nl + 2;
	}

	if (is_upgrade && ws_key && ws_key_len > 0 && ws_key_len <= 128) {
		static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
		uint8_t combined[128 + 36];
		nano_memcpy(combined, ws_key, ws_key_len);
		nano_memcpy(combined + ws_key_len, guid, 36);
		uint8_t digest[20];
		sha1_compute(combined, ws_key_len + 36, digest);
		char accept[32];
		size_t alen = base64_encode(digest, 20, accept);

		static const char p1[] =
		    "HTTP/1.1 101 Switching Protocols\r\n"
		    "Upgrade: websocket\r\n"
		    "Connection: Upgrade\r\n"
		    "Sec-WebSocket-Accept: ";
		static const char p2[] = "\r\n\r\n";
		conn_tx_queue(c, (const uint8_t *)p1, sizeof(p1) - 1);
		conn_tx_queue(c, (const uint8_t *)accept, alen);
		conn_tx_queue(c, (const uint8_t *)p2, sizeof(p2) - 1);

		c->state = CONN_WS;
		c->ws_phase = WS_HDR0;
		c->ws_in_data = 0;
		c->wisp_hdr_got = 0;
		c->ctrl_len = 0;
		conn_send_continue(ci, 0, WISP_INIT_WINDOW);

		if (c->http_len > head_end) {
			uint8_t leftover[HTTP_RX_CAP];
			size_t left = c->http_len - head_end;
			nano_memcpy(leftover, c->http_buf + head_end, left);
			c->http_len = 0;
			ws_feed(ci, leftover, left);
		} else {
			c->http_len = 0;
		}
		conn_flush_tx(ci);
		return;
	}

	if (path_len == 7 && mem_eq_ci(req + path_start, "/health", 7)) {
		static const char resp[] =
		    "HTTP/1.1 200 OK\r\n"
		    "Content-Type: application/json\r\n"
		    "Content-Length: 40\r\n"
		    "Connection: close\r\n"
		    "\r\n"
		    "{\"status\":\"ok\",\"engine\":\"holywisp-nano\"}";
		conn_tx_queue(c, (const uint8_t *)resp, sizeof(resp) - 1);
	} else {
		static const char resp404[] =
		    "HTTP/1.1 404 Not Found\r\n"
		    "Content-Length: 0\r\n"
		    "Connection: close\r\n"
		    "\r\n";
		conn_tx_queue(c, (const uint8_t *)resp404, sizeof(resp404) - 1);
	}
	c->state = CONN_CLOSING;
	conn_update_epoll(ci);
	conn_flush_tx(ci);
}

static void on_client_event(uint32_t ci, uint32_t ev) {
	struct conn *c = &g_conns[ci];
	if (c->state == CONN_FREE) return;
	if (ev & EPOLLERR) {
		conn_close(ci);
		return;
	}
	if (ev & EPOLLOUT) {
		conn_flush_tx(ci);
		if (c->state == CONN_FREE) return;
	}
	if (ev & EPOLLIN) {
		if (c->state == CONN_HTTP) {
			size_t space = HTTP_RX_CAP - c->http_len;
			if (space > 0) {
				long n = sys_read(c->fd, c->http_buf + c->http_len, space);
				if (n == -EAGAIN || n == -EINTR) return;
				if (n <= 0) {
					conn_close(ci);
					return;
				}
				c->http_len += (uint32_t)n;
				handle_http(ci);
				if (c->state == CONN_FREE) return;
			}
		} else if (c->state == CONN_WS) {
			for (;;) {
				long n = sys_read(c->fd, g_io_buf, sizeof(g_io_buf));
				if (n == -EINTR) continue;
				if (n == -EAGAIN) break;
				if (n <= 0) {
					conn_close(ci);
					return;
				}
				ws_feed(ci, g_io_buf, (size_t)n);
				if (c->state != CONN_WS) break;
			}
			if (c->state != CONN_FREE && (c->tx_len > c->tx_off || conn_splice_busy(c))) conn_flush_tx(ci);
		}
	}
	if (c->state != CONN_FREE && (ev & (EPOLLHUP | EPOLLRDHUP))) {
		if (c->tx_len == c->tx_off && !conn_splice_busy(c)) conn_close(ci);
	}
}

static void on_remote_event(uint32_t si, uint32_t ev) {
	struct stream *s = &g_streams[si];
	if (s->state == STREAM_FREE) return;
	if (s->state == STREAM_CONNECTING) {
		if (ev & (EPOLLOUT | EPOLLERR | EPOLLHUP | EPOLLRDHUP)) {
			int err = 0;
			uint32_t elen = sizeof(err);
			long rc = sys_getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &err, &elen);
			if (rc < 0 || err != 0) {
				uint8_t reason = (err == ECONNREFUSED) ? WISP_CLOSE_REFUSED : WISP_CLOSE_ERR;
				stream_close(si, 1, reason);
				return;
			}
			s->state = STREAM_OPEN;
			stream_flush_out(si);
			if (s->state != STREAM_FREE) stream_update_epoll(si);
		}
		return;
	}
	if (ev & EPOLLERR) {
		stream_close(si, 1, WISP_CLOSE_ERR);
		return;
	}
	if (ev & EPOLLOUT) {
		stream_flush_out(si);
		if (s->state == STREAM_FREE) return;
	}
	if (ev & EPOLLIN) {
		uint32_t ci = s->conn_idx;
		struct conn *c = &g_conns[ci];
		if (c->state != CONN_WS) {
			stream_close(si, 0, 0);
			return;
		}
		while (s->state == STREAM_OPEN && c->state == CONN_WS && !conn_splice_busy(c)) {
			if (c->tx_len == c->tx_off) {
				int avail = 0;
				if (sys_ioctl(s->fd, FIONREAD, &avail) == 0 && (unsigned)avail >= SPLICE_THRESH) {
					int sr = stream_try_splice(si, (size_t)avail);
					if (sr == 0) {
						stream_close(si, 1, WISP_CLOSE_EOF);
						return;
					}
					if (sr == 2) break;
					if (sr == 1) continue;
				}
			}
			size_t free_b = conn_tx_free(c);
			if (free_b <= 15) {
				stream_update_epoll(si);
				break;
			}
			size_t max_payload = free_b - 15;
			if (max_payload > sizeof(g_io_buf)) max_payload = sizeof(g_io_buf);
			long n = sys_read(s->fd, g_io_buf, max_payload);
			if (n == -EINTR) continue;
			if (n == -EAGAIN) break;
			if (n == 0) {
				stream_close(si, 1, WISP_CLOSE_EOF);
				return;
			}
			if (n < 0) {
				stream_close(si, 1, WISP_CLOSE_ERR);
				return;
			}
			conn_send_wisp_packet(ci, WISP_DATA, s->id, g_io_buf, (size_t)n);
			conn_flush_tx(ci);
		}
	}
	if (s->state != STREAM_FREE && (ev & (EPOLLHUP | EPOLLRDHUP)) && (s->ep_events & EPOLLIN)) {
		stream_close(si, 1, WISP_CLOSE_EOF);
	}
}

static void on_accept(int lfd) {
	for (;;) {
		long cfd = sys_accept4(lfd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (cfd == -EINTR) continue;
		if (cfd < 0) break;
		int slot = -1;
		for (int i = 0; i < MAX_CONNS; i++) {
			if (g_conns[i].state == CONN_FREE) {
				slot = i;
				break;
			}
		}
		if (slot < 0) {
			sys_close((int)cfd);
			continue;
		}
		int one = 1;
		sys_setsockopt((int)cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		struct conn *c = &g_conns[slot];
		c->state = CONN_HTTP;
		c->fd = (int)cfd;
		c->pipe_fd[0] = -1;
		c->pipe_fd[1] = -1;
		c->splice_hdr_off = 0;
		c->splice_hdr_len = 0;
		c->splice_rem = 0;
		c->ep_events = 0;
		c->http_len = 0;
		c->tx_off = 0;
		c->tx_len = 0;
		c->ws_in_data = 0;
		c->wisp_hdr_got = 0;
		c->ctrl_len = 0;
		conn_update_epoll((uint32_t)slot);
	}
}

int nano_main(int argc, char **argv, char **envp);

int nano_main(int argc, char **argv, char **envp) {
	(void)envp;
	uint16_t port = 8080;
	uint32_t bind_ip = 0;
	parse_ipv4_n("127.0.0.1", 9, &bind_ip);

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		const char *rest = NULL;
		if (nano_streq(a, "-h") || nano_streq(a, "--help")) {
			write_all_fd(1, "usage: holywisp-nano [--bind IP] [--port N | -p N]\n");
			return 0;
		} else if (nano_streq(a, "-p") || nano_streq(a, "--port")) {
			if (i + 1 >= argc || parse_u16(argv[++i], &port) != 0 || port == 0) {
				write_all_fd(2, "holywisp-nano: invalid --port\n");
				return 2;
			}
		} else if (nano_starts_with(a, "--port=", &rest)) {
			if (parse_u16(rest, &port) != 0 || port == 0) {
				write_all_fd(2, "holywisp-nano: invalid --port\n");
				return 2;
			}
		} else if (nano_streq(a, "-b") || nano_streq(a, "--bind")) {
			if (i + 1 >= argc) {
				write_all_fd(2, "holywisp-nano: missing --bind\n");
				return 2;
			}
			const char *ip = argv[++i];
			if (parse_ipv4_n(ip, nano_strlen(ip), &bind_ip) != 0) {
				write_all_fd(2, "holywisp-nano: invalid --bind\n");
				return 2;
			}
		} else if (nano_starts_with(a, "--bind=", &rest)) {
			if (parse_ipv4_n(rest, nano_strlen(rest), &bind_ip) != 0) {
				write_all_fd(2, "holywisp-nano: invalid --bind\n");
				return 2;
			}
		} else {
			write_all_fd(2, "holywisp-nano: unknown option\n");
			return 2;
		}
	}

	struct k_sigaction sa;
	nano_memset(&sa, 0, sizeof(sa));
	sa.handler = (void (*)(int))1; /* SIG_IGN */
	sys_rt_sigaction(SIGPIPE, &sa, NULL, 8);

	long lfd = sys_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (lfd < 0) {
		write_all_fd(2, "holywisp-nano: socket failed\n");
		return 1;
	}
	int one = 1;
	sys_setsockopt((int)lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	sys_setsockopt((int)lfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	struct k_sockaddr_in addr;
	nano_memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons16(port);
	addr.sin_addr = bind_ip;

	if (sys_bind((int)lfd, &addr, sizeof(addr)) < 0) {
		write_all_fd(2, "holywisp-nano: bind failed\n");
		sys_close((int)lfd);
		return 1;
	}
	if (sys_listen((int)lfd, LISTEN_BACKLOG) < 0) {
		write_all_fd(2, "holywisp-nano: listen failed\n");
		sys_close((int)lfd);
		return 1;
	}

	long ep = sys_epoll_create1(EPOLL_CLOEXEC);
	if (ep < 0) {
		write_all_fd(2, "holywisp-nano: epoll_create1 failed\n");
		sys_close((int)lfd);
		return 1;
	}
	g_epfd = (int)ep;

	struct k_epoll_event lev;
	lev.events = EPOLLIN;
	lev.data = MAKE_TAG(TAG_LISTEN, 0);
	if (sys_epoll_ctl(g_epfd, EPOLL_CTL_ADD, (int)lfd, &lev) < 0) {
		write_all_fd(2, "holywisp-nano: epoll_ctl failed\n");
		return 1;
	}

	struct k_epoll_event evs[MAX_EVENTS];
	for (;;) {
		long n = sys_epoll_wait(g_epfd, evs, MAX_EVENTS, -1);
		if (n == -EINTR) continue;
		if (n < 0) break;
		for (long i = 0; i < n; i++) {
			uint32_t kind = TAG_KIND(evs[i].data);
			uint32_t idx = TAG_IDX(evs[i].data);
			if (kind == TAG_LISTEN) {
				on_accept((int)lfd);
			} else if (kind == TAG_CLIENT) {
				on_client_event(idx, evs[i].events);
			} else if (kind == TAG_REMOTE) {
				on_remote_event(idx, evs[i].events);
			}
		}
	}
	return 0;
}
