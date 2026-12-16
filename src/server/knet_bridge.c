/*
 * server/knet_bridge.h implementation: KrunkNative KNET_CONNECT_RESPONSE verified client IP
 * injection, loopback port-range allowlist, and same-address-space local UDP dispatch.
 */
#include "knet_bridge.h"

#include "holywisp/sys.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

int hw_knet_rewrite_connect(const uint8_t *in, size_t in_len, const char *client_ip, uint8_t *out, size_t out_cap,
                            size_t *out_len) {
	if (!in || in_len < HW_KNET_CONNECT_BASE_LEN || in[0] != HW_KNET_CONNECT_RESPONSE) return 0;

	if (!client_ip || !out || !out_len) return -1;

	size_t ip_len = strlen(client_ip);
	if (ip_len == 0 || ip_len > HW_KNET_FORWARDED_MAX) return -1;

	size_t needed = HW_KNET_CONNECT_BASE_LEN + 1 + ip_len;
	if (out_cap < needed) return -1;

	// Preserve [type=0x03][salt 4B][cookie 8B] and replace any client-supplied forwarded IP.
	if (out != in) memmove(out, in, HW_KNET_CONNECT_BASE_LEN);
	out[HW_KNET_CONNECT_BASE_LEN] = (uint8_t)ip_len;
	// NOLINTNEXTLINE(bugprone-not-null-terminated-result) -- length-prefixed wire field, not NUL-terminated
	memcpy(out + HW_KNET_CONNECT_BASE_LEN + 1, client_ip, ip_len);
	*out_len = needed;
	return 1;
}

static int parse_u16_strict(const char *s, size_t n, uint16_t *out) {
	if (n == 0 || n > 5) return -1;
	unsigned long val = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		val = val * 10 + (unsigned long)(s[i] - '0');
		if (val > 65535) return -1;
	}
	if (val == 0) return -1;
	*out = (uint16_t)val;
	return 0;
}

int hw_knet_parse_port_range(const char *spec, hw_knet_port_range *out) {
	if (!spec || !*spec || !out) return -1;
	const char *dash = strchr(spec, '-');
	uint16_t lo = 0;
	uint16_t hi = 0;
	if (!dash) {
		if (parse_u16_strict(spec, strlen(spec), &lo) != 0) return -1;
		hi = lo;
	} else {
		size_t left_len = (size_t)(dash - spec);
		const char *right = dash + 1;
		if (parse_u16_strict(spec, left_len, &lo) != 0) return -1;
		if (parse_u16_strict(right, strlen(right), &hi) != 0) return -1;
		if (lo > hi) return -1;
	}
	out->lo = lo;
	out->hi = hi;
	return 0;
}

int hw_knet_port_allowed(uint16_t port, const hw_knet_port_range *ranges, size_t count) {
	if (!ranges || count == 0 || port == 0) return 0;
	for (size_t i = 0; i < count; i++) {
		if (port >= ranges[i].lo && port <= ranges[i].hi) return 1;
	}
	return 0;
}

void hw_knet_bridge_init(hw_knet_bridge *b) {
	memset(b, 0, sizeof(*b));
	pthread_mutex_init(&b->mu, NULL);
}

void hw_knet_bridge_free(hw_knet_bridge *b) {
	if (!b) return;
	pthread_mutex_destroy(&b->mu);
	memset(b, 0, sizeof(*b));
}

int hw_knet_bridge_allow_range(hw_knet_bridge *b, uint16_t lo, uint16_t hi) {
	if (!b || lo == 0 || lo > hi) return -1;
	pthread_mutex_lock(&b->mu);
	if (b->range_count >= HW_KNET_MAX_PORT_RANGES) {
		pthread_mutex_unlock(&b->mu);
		return -1;
	}
	b->ranges[b->range_count].lo = lo;
	b->ranges[b->range_count].hi = hi;
	b->range_count++;
	pthread_mutex_unlock(&b->mu);
	return 0;
}

int hw_knet_bridge_port_allowed(hw_knet_bridge *b, uint16_t port) {
	if (!b) return 0;
	pthread_mutex_lock(&b->mu);
	int ok = hw_knet_port_allowed(port, b->ranges, b->range_count);
	pthread_mutex_unlock(&b->mu);
	return ok;
}

int hw_knet_bridge_register(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn, void *ud) {
	if (!b || !fn || lo == 0 || lo > hi) return -1;
	pthread_mutex_lock(&b->mu);
	if (b->handler_count >= HW_KNET_MAX_HANDLERS) {
		pthread_mutex_unlock(&b->mu);
		return -1;
	}
	b->handlers[b->handler_count].lo = lo;
	b->handlers[b->handler_count].hi = hi;
	b->handlers[b->handler_count].fn = fn;
	b->handlers[b->handler_count].ud = ud;
	b->handler_count++;
	pthread_mutex_unlock(&b->mu);
	return 0;
}

int hw_knet_bridge_unregister(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn) {
	if (!b || !fn) return 0;
	pthread_mutex_lock(&b->mu);
	for (size_t i = 0; i < b->handler_count; i++) {
		if (b->handlers[i].lo == lo && b->handlers[i].hi == hi && b->handlers[i].fn == fn) {
			size_t tail = b->handler_count - i - 1;
			if (tail > 0) memmove(&b->handlers[i], &b->handlers[i + 1], tail * sizeof(b->handlers[0]));
			b->handler_count--;
			pthread_mutex_unlock(&b->mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&b->mu);
	return 0;
}

#define HW_KNET_MAX_CONN_TX 4096

typedef struct hw_knet_conn_tx_slot {
	uint64_t conn_id;
	hw_knet_conn_tx_fn fn;
	void *ud;
	int in_flight;
	int closing;
} hw_knet_conn_tx_slot;

static pthread_once_t g_knet_once = PTHREAD_ONCE_INIT;
static hw_knet_bridge g_knet_global;
static pthread_mutex_t g_knet_tx_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_knet_tx_cv = PTHREAD_COND_INITIALIZER;
static hw_knet_conn_tx_slot g_knet_tx[HW_KNET_MAX_CONN_TX];
static size_t g_knet_tx_count = 0;

static void init_global_knet_bridge(void) {
	hw_knet_bridge_init(&g_knet_global);
}

hw_knet_bridge *hw_knet_bridge_global(void) {
	pthread_once(&g_knet_once, init_global_knet_bridge);
	return &g_knet_global;
}

int hw_knet_bridge_bind_conn_tx(uint64_t conn_id, hw_knet_conn_tx_fn tx_fn, void *ud) {
	if (conn_id == 0 || !tx_fn) return -1;
	pthread_mutex_lock(&g_knet_tx_mu);
	for (size_t i = 0; i < g_knet_tx_count; i++) {
		if (g_knet_tx[i].conn_id == conn_id && !g_knet_tx[i].closing) {
			g_knet_tx[i].fn = tx_fn;
			g_knet_tx[i].ud = ud;
			pthread_mutex_unlock(&g_knet_tx_mu);
			return 0;
		}
	}
	if (g_knet_tx_count >= HW_KNET_MAX_CONN_TX) {
		pthread_mutex_unlock(&g_knet_tx_mu);
		return -1;
	}
	hw_knet_conn_tx_slot *sl = &g_knet_tx[g_knet_tx_count++];
	sl->conn_id = conn_id;
	sl->fn = tx_fn;
	sl->ud = ud;
	sl->in_flight = 0;
	sl->closing = 0;
	pthread_mutex_unlock(&g_knet_tx_mu);
	return 0;
}

void hw_knet_bridge_unbind_conn_tx(uint64_t conn_id) {
	if (conn_id == 0) return;
	pthread_mutex_lock(&g_knet_tx_mu);
	for (size_t i = 0; i < g_knet_tx_count; i++) {
		if (g_knet_tx[i].conn_id == conn_id) {
			g_knet_tx[i].closing = 1;
			// Wait for any in-flight send_to_conn callback to finish before caller frees ud (zero UAF).
			while (g_knet_tx[i].in_flight > 0) {
				pthread_cond_wait(&g_knet_tx_cv, &g_knet_tx_mu);
				// Re-find slot index in case another unbind compacted the array while waiting.
				for (i = 0; i < g_knet_tx_count; i++) {
					if (g_knet_tx[i].conn_id == conn_id) break;
				}
				if (i >= g_knet_tx_count) {
					pthread_mutex_unlock(&g_knet_tx_mu);
					return;
				}
			}
			g_knet_tx[i] = g_knet_tx[g_knet_tx_count - 1];
			g_knet_tx_count--;
			break;
		}
	}
	pthread_mutex_unlock(&g_knet_tx_mu);
}

int hw_knet_bridge_send_to_conn(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len) {
	if (conn_id == 0 || !data || len == 0) return -1;
	hw_knet_conn_tx_fn fn = NULL;
	void *ud = NULL;
	pthread_mutex_lock(&g_knet_tx_mu);
	for (size_t i = 0; i < g_knet_tx_count; i++) {
		if (g_knet_tx[i].conn_id == conn_id && !g_knet_tx[i].closing) {
			fn = g_knet_tx[i].fn;
			ud = g_knet_tx[i].ud;
			g_knet_tx[i].in_flight++;
			break;
		}
	}
	pthread_mutex_unlock(&g_knet_tx_mu);
	if (!fn) return -1;
	int rc = fn(conn_id, stream_id, data, len, ud);
	pthread_mutex_lock(&g_knet_tx_mu);
	for (size_t i = 0; i < g_knet_tx_count; i++) {
		if (g_knet_tx[i].conn_id == conn_id) {
			if (g_knet_tx[i].in_flight > 0) g_knet_tx[i].in_flight--;
			if (g_knet_tx[i].closing && g_knet_tx[i].in_flight == 0) pthread_cond_broadcast(&g_knet_tx_cv);
			break;
		}
	}
	pthread_mutex_unlock(&g_knet_tx_mu);
	return rc;
}

int hw_knet_bridge_dispatch(hw_knet_bridge *b, uint64_t conn_id, uint32_t stream_id, uint16_t target_port,
                            const char *client_ip, const uint8_t *data, size_t len) {
	if (!b || !data || target_port == 0) return 0;

	hw_knet_local_udp_fn fn = NULL;
	void *ud = NULL;

	pthread_mutex_lock(&b->mu);
	if (!hw_knet_port_allowed(target_port, b->ranges, b->range_count)) {
		pthread_mutex_unlock(&b->mu);
		return 0;
	}
	for (size_t i = 0; i < b->handler_count; i++) {
		if (target_port >= b->handlers[i].lo && target_port <= b->handlers[i].hi) {
			fn = b->handlers[i].fn;
			ud = b->handlers[i].ud;
			break;
		}
	}
	pthread_mutex_unlock(&b->mu);

	// Fall back to process-wide global bridge (e.g. libkrunknative_hw.so) after b's port allowlist passed.
	if (!fn) {
		hw_knet_bridge *gb = hw_knet_bridge_global();
		if (gb != b) {
			pthread_mutex_lock(&gb->mu);
			for (size_t i = 0; i < gb->handler_count; i++) {
				if (target_port >= gb->handlers[i].lo && target_port <= gb->handlers[i].hi) {
					fn = gb->handlers[i].fn;
					ud = gb->handlers[i].ud;
					break;
				}
			}
			pthread_mutex_unlock(&gb->mu);
		}
	}

	if (!fn) return 0;

	uint8_t rewritten[HW_KNET_CONNECT_REWRITTEN_MAX];
	size_t rewritten_len = 0;
	int rw = hw_knet_rewrite_connect(data, len, client_ip, rewritten, sizeof(rewritten), &rewritten_len);
	if (rw < 0) return -1;

	if (rw == 1) {
		fn(conn_id, stream_id, target_port, client_ip, rewritten, rewritten_len, ud);
	} else {
		fn(conn_id, stream_id, target_port, client_ip, data, len, ud);
	}
	return 1;
}

// ---- Zero-overhead raw UDP datagram mode (`krunk_raw_udp` / `/knet/`) -------------------------

int hw_knet_parse_port_query(const char *path_or_query, uint16_t *port_out) {
	if (!path_or_query || !port_out) return -1;
	const char *q = strchr(path_or_query, '?');
	const char *p = q ? q + 1 : path_or_query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		if (seg_len > 5 && strncmp(p, "port=", 5) == 0) {
			return parse_u16_strict(p + 5, seg_len - 5, port_out);
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

static int knet_connect_loopback_udp(int fd, const char *host, uint16_t port) {
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	const char *h = (host && *host) ? host : "127.0.0.1";
	if (inet_pton(AF_INET, h, &sin.sin_addr) != 1) {
		errno = EINVAL;
		return -1;
	}
	return hw_sys_connect(fd, (const struct sockaddr *)&sin, sizeof(sin));
}

int hw_knet_raw_session_init(hw_knet_raw_session *s, hw_knet_bridge *bridge, const char *target_host,
                             uint16_t initial_port, const char *client_ip, uint64_t conn_id) {
	if (!s || !bridge || !client_ip || !*client_ip || strlen(client_ip) > HW_KNET_FORWARDED_MAX) {
		errno = EINVAL;
		return -1;
	}
	memset(s, 0, sizeof(*s));
	s->udp_fd = -1;

	// Fail closed: reject any port outside the bridge's allowlist before opening a socket.
	if (!hw_knet_bridge_port_allowed(bridge, initial_port)) {
		errno = EACCES;
		return -1;
	}

	int fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 1);
	if (fd < 0) return -1;

	const char *host = (target_host && *target_host) ? target_host : "127.0.0.1";
	if (knet_connect_loopback_udp(fd, host, initial_port) != 0) {
		int saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}

	s->bridge = bridge;
	s->udp_fd = fd;
	s->target_port = initial_port;
	s->conn_id = conn_id;
	snprintf(s->target_host, sizeof(s->target_host), "%s", host);
	snprintf(s->client_ip, sizeof(s->client_ip), "%s", client_ip);
	return 0;
}

int hw_knet_raw_on_client_datagram(hw_knet_raw_session *s, const uint8_t *pkt, size_t len) {
	if (!s || !s->bridge || !pkt || len == 0) {
		errno = EINVAL;
		return -1;
	}
	if (!hw_knet_bridge_port_allowed(s->bridge, s->target_port)) {
		errno = EACCES;
		return -1;
	}

	// Same-address-space in-process hook first (zero loopback socket copy).
	int disp = hw_knet_bridge_dispatch(s->bridge, s->conn_id, 0, s->target_port, s->client_ip, pkt, len);
	if (disp < 0) return -1;
	if (disp == 1) {
		s->pkts_in++;
		return 0;
	}

	if (s->udp_fd < 0) {
		errno = EBADF;
		return -1;
	}

	// Rewrite KNET_CONNECT_RESPONSE with verified client IP before sending over loopback UDP.
	uint8_t rewritten[HW_KNET_CONNECT_REWRITTEN_MAX];
	size_t rewritten_len = 0;
	int rw = hw_knet_rewrite_connect(pkt, len, s->client_ip, rewritten, sizeof(rewritten), &rewritten_len);
	if (rw < 0) return -1;

	const uint8_t *send_buf = (rw == 1) ? rewritten : pkt;
	size_t send_len = (rw == 1) ? rewritten_len : len;
	ssize_t n = hw_sys_send(s->udp_fd, send_buf, send_len, HW_MSG_NOSIGNAL);
	if (n < 0) return -1;
	s->pkts_in++;
	return 0;
}

int hw_knet_raw_on_control(hw_knet_raw_session *s, const uint8_t *ctrl, size_t len) {
	if (!s || !s->bridge || !ctrl || len != 2) {
		errno = EINVAL;
		return -1;
	}
	uint16_t new_port = (uint16_t)((uint16_t)ctrl[0] | ((uint16_t)ctrl[1] << 8));
	if (!hw_knet_bridge_port_allowed(s->bridge, new_port)) {
		errno = EACCES;
		return -1;
	}
	if (new_port == s->target_port) return 0;

	if (s->udp_fd >= 0 && knet_connect_loopback_udp(s->udp_fd, s->target_host, new_port) != 0) {
		return -1;
	}
	s->target_port = new_port;
	s->switches++;
	return 0;
}

ssize_t hw_knet_raw_recv_server_datagram(hw_knet_raw_session *s, uint8_t *out, size_t cap) {
	if (!s || s->udp_fd < 0 || !out || cap == 0) {
		errno = EINVAL;
		return -1;
	}
	ssize_t n = hw_sys_recv(s->udp_fd, out, cap, MSG_DONTWAIT);
	if (n > 0) {
		s->pkts_out++;
		return n;
	}
	if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
	return -1;
}

void hw_knet_raw_session_free(hw_knet_raw_session *s) {
	if (!s) return;
	if (s->udp_fd >= 0) {
		close(s->udp_fd);
		s->udp_fd = -1;
	}
	s->bridge = NULL;
	s->target_port = 0;
}
