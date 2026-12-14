/*
 * server/knet_bridge.h implementation: KrunkNative KNET_CONNECT_RESPONSE verified client IP
 * injection, loopback port-range allowlist, and same-address-space local UDP dispatch.
 */
#include "knet_bridge.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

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

	if (!fn) return 0;

	uint8_t rewritten[HW_KNET_CONNECT_REWRITTEN_MAX];
	size_t rewritten_len = 0;
	int rw = hw_knet_rewrite_connect(data, len, client_ip, rewritten, sizeof(rewritten), &rewritten_len);
	if (rw < 0) return -1;

	if (rw == 1)
		fn(conn_id, stream_id, target_port, client_ip, rewritten, rewritten_len, ud);
	else
		fn(conn_id, stream_id, target_port, client_ip, data, len, ud);
	return 1;
}
