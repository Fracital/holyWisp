/*
 * server/cf_ips.c - Cloudflare edge IP ranges and generalized reverse proxy real-IP resolution.
 */
#include "cf_ips.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <arpa/inet.h>
#include <netinet/in.h>

// Cloudflare IPv4 (15) and IPv6 (7) ranges from ergin/nginx-cloudflare-real-ip.
static const hw_cidr CF_DEFAULT_CIDRS[HW_CF_DEFAULT_COUNT] = {
    // IPv4
    {AF_INET, {173, 245, 48, 0}, 20},
    {AF_INET, {103, 21, 244, 0}, 22},
    {AF_INET, {103, 22, 200, 0}, 22},
    {AF_INET, {103, 31, 4, 0}, 22},
    {AF_INET, {141, 101, 64, 0}, 18},
    {AF_INET, {108, 162, 192, 0}, 18},
    {AF_INET, {190, 93, 240, 0}, 20},
    {AF_INET, {188, 114, 96, 0}, 20},
    {AF_INET, {197, 234, 240, 0}, 22},
    {AF_INET, {198, 41, 128, 0}, 17},
    {AF_INET, {162, 158, 0, 0}, 15},
    {AF_INET, {104, 16, 0, 0}, 13},
    {AF_INET, {104, 24, 0, 0}, 14},
    {AF_INET, {172, 64, 0, 0}, 13},
    {AF_INET, {131, 0, 72, 0}, 22},
    // IPv6
    {AF_INET6, {0x24, 0x00, 0xcb, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x26, 0x06, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x28, 0x03, 0xf8, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x24, 0x05, 0xb5, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x24, 0x05, 0x81, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x2a, 0x06, 0x98, 0xc0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 29},
    {AF_INET6, {0x2c, 0x0f, 0xf2, 0x48, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
};

static const hw_cidr LOCAL_PROXY_CIDRS[2] = {
    {AF_INET, {127, 0, 0, 1}, 32},
    {AF_INET6, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, 128},
};

#define CF_MAX_FILE_BYTES (256u * 1024u)
#define CF_MAX_CIDRS      4096

int hw_cf_is_cloudflare_ip(const struct sockaddr *peer) {
	if (!peer) return 0;
	return hw_cidr_any_contains(CF_DEFAULT_CIDRS, HW_CF_DEFAULT_COUNT, peer);
}

static hw_cf_cidr_snapshot *snapshot_new(const hw_cidr *cidrs, int count) {
	if (count <= 0) return NULL;
	hw_cf_cidr_snapshot *snap = malloc(sizeof(*snap));
	if (!snap) return NULL;
	snap->cidrs = malloc((size_t)count * sizeof(*snap->cidrs));
	if (!snap->cidrs) {
		free(snap);
		return NULL;
	}
	memcpy(snap->cidrs, cidrs, (size_t)count * sizeof(*snap->cidrs));
	snap->count = count;
	atomic_init(&snap->refcount, 1);
	return snap;
}

void hw_cf_cidr_snapshot_release(hw_cf_cidr_snapshot *snap) {
	if (!snap) return;
	if (atomic_fetch_sub_explicit(&snap->refcount, 1, memory_order_acq_rel) == 1) {
		free(snap->cidrs);
		free(snap);
	}
}

int hw_cf_cidr_set_init(hw_cf_cidr_set *set) {
	if (!set) {
		errno = EINVAL;
		return -1;
	}
	memset(set, 0, sizeof(*set));
	if (pthread_mutex_init(&set->lock, NULL) != 0) return -1;
	set->active = snapshot_new(CF_DEFAULT_CIDRS, HW_CF_DEFAULT_COUNT);
	if (!set->active) {
		pthread_mutex_destroy(&set->lock);
		errno = ENOMEM;
		return -1;
	}
	return 0;
}

void hw_cf_cidr_set_free(hw_cf_cidr_set *set) {
	if (!set) return;
	pthread_mutex_lock(&set->lock);
	hw_cf_cidr_snapshot *old = set->active;
	set->active = NULL;
	pthread_mutex_unlock(&set->lock);
	hw_cf_cidr_snapshot_release(old);
	pthread_mutex_destroy(&set->lock);
}

hw_cf_cidr_snapshot *hw_cf_cidr_set_acquire(hw_cf_cidr_set *set) {
	if (!set) return NULL;
	pthread_mutex_lock(&set->lock);
	hw_cf_cidr_snapshot *snap = set->active;
	if (snap) atomic_fetch_add_explicit(&snap->refcount, 1, memory_order_relaxed);
	pthread_mutex_unlock(&set->lock);
	return snap;
}

int hw_cf_cidr_set_contains(hw_cf_cidr_set *set, const struct sockaddr *peer) {
	if (!peer) return 0;
	if (!set) return hw_cf_is_cloudflare_ip(peer);
	hw_cf_cidr_snapshot *snap = hw_cf_cidr_set_acquire(set);
	if (!snap) return 0;
	int hit = hw_cidr_any_contains(snap->cidrs, snap->count, peer);
	hw_cf_cidr_snapshot_release(snap);
	return hit;
}

static int parse_cidr_lines(const char *text, int expected_family, hw_cidr **list, int *count, int *cap) {
	const char *p = text;
	while (*p) {
		const char *line_end = p;
		while (*line_end && *line_end != '\n' && *line_end != '\r') line_end++;
		const char *s = p;
		const char *e = line_end;
		while (s < e && (*s == ' ' || *s == '\t')) s++;
		while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
		if (s < e && *s != '#') {
			size_t len = (size_t)(e - s);
			char buf[64];
			if (len >= sizeof(buf)) {
				errno = EINVAL;
				return -1;
			}
			memcpy(buf, s, len);
			buf[len] = '\0';
			hw_cidr c;
			if (hw_cidr_parse(buf, &c) != 0) {
				errno = EINVAL;
				return -1;
			}
			if (expected_family != 0 && c.family != expected_family) {
				errno = EINVAL;
				return -1;
			}
			if (*count >= CF_MAX_CIDRS) {
				errno = E2BIG;
				return -1;
			}
			if (*count == *cap) {
				int new_cap = *cap == 0 ? 32 : *cap * 2;
				hw_cidr *grown = realloc(*list, (size_t)new_cap * sizeof(*grown));
				if (!grown) {
					errno = ENOMEM;
					return -1;
				}
				*list = grown;
				*cap = new_cap;
			}
			(*list)[(*count)++] = c;
		}
		p = line_end;
		while (*p == '\r' || *p == '\n') p++;
	}
	return 0;
}

int hw_cf_load_cidrs_text(hw_cf_cidr_set *set, const char *v4_text, const char *v6_text) {
	if (!set || (!v4_text && !v6_text)) {
		errno = EINVAL;
		return -1;
	}
	hw_cidr *list = NULL;
	int count = 0;
	int cap = 0;
	if (v4_text && parse_cidr_lines(v4_text, AF_INET, &list, &count, &cap) != 0) goto fail;
	if (v6_text && parse_cidr_lines(v6_text, AF_INET6, &list, &count, &cap) != 0) goto fail;
	if (count == 0) {
		errno = EINVAL;
		goto fail;
	}
	hw_cf_cidr_snapshot *next = snapshot_new(list, count);
	free(list);
	list = NULL;
	if (!next) {
		errno = ENOMEM;
		return -1;
	}
	pthread_mutex_lock(&set->lock);
	hw_cf_cidr_snapshot *old = set->active;
	set->active = next;
	pthread_mutex_unlock(&set->lock);
	hw_cf_cidr_snapshot_release(old);
	return 0;

fail:
	free(list);
	return -1;
}

static char *read_text_file(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0 || (size_t)sz > CF_MAX_FILE_BYTES) {
		fclose(f);
		errno = EFBIG;
		return NULL;
	}
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		errno = ENOMEM;
		return NULL;
	}
	size_t nread = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
	int err = ferror(f);
	fclose(f);
	if (err || nread != (size_t)sz) {
		free(buf);
		errno = EIO;
		return NULL;
	}
	buf[sz] = '\0';
	return buf;
}

int hw_cf_load_cidrs_file(hw_cf_cidr_set *set, const char *v4_path, const char *v6_path) {
	if (!set || (!v4_path && !v6_path)) {
		errno = EINVAL;
		return -1;
	}
	char *v4_text = NULL;
	char *v6_text = NULL;
	int rc = -1;
	if (v4_path) {
		v4_text = read_text_file(v4_path);
		if (!v4_text) goto fail;
	}
	if (v6_path) {
		v6_text = read_text_file(v6_path);
		if (!v6_text) goto fail;
	}
	rc = hw_cf_load_cidrs_text(set, v4_text, v6_text);

fail:
	free(v4_text);
	free(v6_text);
	return rc;
}

// Parse a single IP token strictly via inet_pton, rejecting control chars and CRLF injection.
// When allow_port is non-zero, also accepts "ipv4:port", "[ipv6]", and "[ipv6]:port".
static int parse_ip_token(const char *tok, size_t len, int allow_port, struct sockaddr_storage *out) {
	while (len > 0 && (tok[0] == ' ' || tok[0] == '\t')) {
		tok++;
		len--;
	}
	while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) len--;
	if (len == 0 || len >= HW_IP_STR_LEN + 8) return -1;

	char buf[HW_IP_STR_LEN + 8];
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)tok[i];
		if (ch < 0x21 || ch >= 0x7f) return -1;
		buf[i] = (char)ch;
	}
	buf[len] = '\0';

	if (allow_port) {
		char *port = NULL;
		if (buf[0] == '[') {
			char *close = strchr(buf, ']');
			if (!close) return -1;
			if (close[1] == ':') {
				port = close + 2;
			} else if (close[1] != '\0') {
				return -1;
			}
			*close = '\0';
			memmove(buf, buf + 1, (size_t)(close - buf));
		} else {
			char *colon = strchr(buf, ':');
			if (colon && !strchr(colon + 1, ':')) {
				*colon = '\0';
				port = colon + 1;
			}
		}
		if (port) {
			size_t digits = strspn(port, "0123456789");
			if (digits == 0 || digits > 5 || port[digits] != '\0' || strtol(port, NULL, 10) > 65535) return -1;
		}
	}

	memset(out, 0, sizeof(*out));
	struct sockaddr_in *s4 = (struct sockaddr_in *)out;
	if (inet_pton(AF_INET, buf, &s4->sin_addr) == 1) {
		s4->sin_family = AF_INET;
		return 0;
	}
	struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)out;
	if (inet_pton(AF_INET6, buf, &s6->sin6_addr) == 1) {
		s6->sin6_family = AF_INET6;
		return 0;
	}
	return -1;
}

static int is_peer_cloudflare(const hw_real_ip_cfg *cfg, const struct sockaddr *sa) {
	if (!cfg || !cfg->trust_cloudflare) return 0;
	return hw_cf_cidr_set_contains(cfg->cf_cidrs, sa);
}

static int is_peer_trusted_proxy(const hw_real_ip_cfg *cfg, const struct sockaddr *sa) {
	if (!cfg) return 0;
	if (cfg->trusted_proxies && cfg->trusted_proxy_count > 0 &&
	    hw_cidr_any_contains(cfg->trusted_proxies, cfg->trusted_proxy_count, sa)) {
		return 1;
	}
	if (cfg->trust_local && hw_cidr_any_contains(LOCAL_PROXY_CIDRS, 2, sa)) return 1;
	return 0;
}

static int is_any_trusted_hop(const hw_real_ip_cfg *cfg, const struct sockaddr *sa) {
	return is_peer_cloudflare(cfg, sa) || is_peer_trusted_proxy(cfg, sa);
}

// Extract a single-IP header (CF-Connecting-IP, True-Client-IP, X-Real-IP).
// Returns 1 if found and valid (formatted into out), 0 if absent, -1 if present but invalid/cut.
static int extract_single_ip_header(const hw_http_request *req, const char *name, char out[HW_IP_STR_LEN]) {
	const char *values[HW_HTTP_MAX_HEADERS];
	int cut = 0;
	int n = hw_http_header_all(req, name, values, HW_HTTP_MAX_HEADERS, &cut);
	if (n <= 0) return 0;
	if (cut || n > HW_HTTP_MAX_HEADERS) return -1;
	// Use the last instance appended by the nearest proxy; reject if invalid.
	const char *val = values[n - 1];
	struct sockaddr_storage ss;
	if (parse_ip_token(val, strlen(val), 0, &ss) != 0) return -1;
	hw_addr_ip_str((const struct sockaddr *)&ss, out, HW_IP_STR_LEN);
	return 1;
}

// Walk X-Forwarded-For right-to-left across all header instances, skipping trusted proxies.
// Returns 1 if a valid client IP was found, 0 if absent or only trusted proxies, -1 if invalid/cut.
static int extract_xff_right_to_left(const hw_real_ip_cfg *cfg, const hw_http_request *req, char out[HW_IP_STR_LEN]) {
	const char *values[HW_HTTP_MAX_HEADERS];
	int cut = 0;
	int n = hw_http_header_all(req, "X-Forwarded-For", values, HW_HTTP_MAX_HEADERS, &cut);
	if (n <= 0) return 0;
	if (cut || n > HW_HTTP_MAX_HEADERS) return -1;

	for (int i = n - 1; i >= 0; i--) {
		const char *v = values[i];
		const char *end = v + strlen(v);
		for (;;) {
			const char *start = end;
			while (start > v && start[-1] != ',') start--;
			struct sockaddr_storage ss;
			if (parse_ip_token(start, (size_t)(end - start), 1, &ss) != 0) return -1;
			if (!is_any_trusted_hop(cfg, (const struct sockaddr *)&ss)) {
				hw_addr_ip_str((const struct sockaddr *)&ss, out, HW_IP_STR_LEN);
				return 1;
			}
			if (start == v) break;
			end = start - 1;
		}
	}
	return 0;
}

static int copy_ip_out(const char *src, char *out_ip, size_t out_cap) {
	size_t n = strlen(src);
	if (n + 1 > out_cap) {
		errno = ENOSPC;
		return -1;
	}
	memcpy(out_ip, src, n + 1);
	return 0;
}

int hw_real_ip_resolve(const hw_real_ip_cfg *cfg, const struct sockaddr *peer, const hw_http_request *req, char *out_ip,
                       size_t out_cap) {
	if (!peer || !out_ip || out_cap == 0) {
		errno = EINVAL;
		return -1;
	}
	char peer_ip[HW_IP_STR_LEN];
	hw_addr_ip_str(peer, peer_ip, sizeof(peer_ip));

	if (!cfg || !req) {
		return copy_ip_out(peer_ip, out_ip, out_cap) == 0 ? 0 : -1;
	}

	char resolved[HW_IP_STR_LEN];
	if (is_peer_cloudflare(cfg, peer)) {
		int r = extract_single_ip_header(req, "CF-Connecting-IP", resolved);
		if (r == 1) return copy_ip_out(resolved, out_ip, out_cap) == 0 ? 1 : -1;
		if (r == -1) return copy_ip_out(peer_ip, out_ip, out_cap) == 0 ? 0 : -1;

		r = extract_single_ip_header(req, "True-Client-IP", resolved);
		if (r == 1) return copy_ip_out(resolved, out_ip, out_cap) == 0 ? 1 : -1;
		if (r == -1) return copy_ip_out(peer_ip, out_ip, out_cap) == 0 ? 0 : -1;

		r = extract_xff_right_to_left(cfg, req, resolved);
		if (r == 1) return copy_ip_out(resolved, out_ip, out_cap) == 0 ? 1 : -1;
		return copy_ip_out(peer_ip, out_ip, out_cap) == 0 ? 0 : -1;
	}

	if (is_peer_trusted_proxy(cfg, peer)) {
		const char *hdr = (cfg->real_ip_header && cfg->real_ip_header[0]) ? cfg->real_ip_header : "X-Real-IP";
		int r = 0;
		if (strcasecmp(hdr, "X-Forwarded-For") != 0) {
			r = extract_single_ip_header(req, hdr, resolved);
			if (r == 1) return copy_ip_out(resolved, out_ip, out_cap) == 0 ? 1 : -1;
			if (r == -1) return copy_ip_out(peer_ip, out_ip, out_cap) == 0 ? 0 : -1;
		}
		r = extract_xff_right_to_left(cfg, req, resolved);
		if (r == 1) return copy_ip_out(resolved, out_ip, out_cap) == 0 ? 1 : -1;
		return copy_ip_out(peer_ip, out_ip, out_cap) == 0 ? 0 : -1;
	}

	return copy_ip_out(peer_ip, out_ip, out_cap) == 0 ? 0 : -1;
}
