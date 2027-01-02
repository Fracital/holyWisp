/*
 * apps/vault.c - Native C11 Bitwarden / Vaultwarden 1.37.1 compatible server (`use vault <data_dir>;`).
 *
 * Provides HTTP routing, CORS preflight, SignalR /notifications/hub negotiate and WebSocket
 * MessagePack push notifications, and wires vault_db / vault_auth / vault_api into holyWisp's
 * first-party app module ABI.
 */
#include "holywisp/log.h"
#include "holywisp/net.h"

#include "vault_internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#if defined(HW_HAVE_OPENSSL)
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

// ---- HTTP header / origin / response helpers --------------------------------------------------

static void vault_add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line) return;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

const char *vault_req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static size_t strip_default_port_len(const char *proto, const char *host, size_t hlen) {
	while (hlen > 0 && (host[hlen - 1] == '/' || isspace((unsigned char)host[hlen - 1]))) hlen--;
	if (hlen == 0 || !proto) return hlen;

	size_t host_part_len = hlen;
	const char *port = NULL;
	size_t port_len = 0;

	if (host[0] == '[') {
		const char *rb = memchr(host, ']', hlen);
		if (rb) {
			size_t rb_idx = (size_t)(rb - host);
			if (rb_idx + 1 < hlen && host[rb_idx + 1] == ':') {
				host_part_len = rb_idx + 1;
				port = host + rb_idx + 2;
				port_len = hlen - (rb_idx + 2);
			}
		}
	} else {
		const char *first_colon = memchr(host, ':', hlen);
		if (first_colon) {
			size_t c_idx = (size_t)(first_colon - host);
			if (memchr(first_colon + 1, ':', hlen - (c_idx + 1)) == NULL) {
				host_part_len = c_idx;
				port = first_colon + 1;
				port_len = hlen - (c_idx + 1);
			}
		}
	}

	if (port && port_len > 0) {
		if (strcasecmp(proto, "https") == 0 && port_len == 3 && memcmp(port, "443", 3) == 0) {
			return host_part_len;
		}
		if (strcasecmp(proto, "http") == 0 && port_len == 2 && memcmp(port, "80", 2) == 0) {
			return host_part_len;
		}
	}
	return hlen;
}

void vault_normalize_origin_token(const char *in, size_t in_len, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return;
	out[0] = '\0';
	if (!in || in_len == 0) return;

	size_t s = 0;
	while (s < in_len && isspace((unsigned char)in[s])) s++;
	size_t e = in_len;
	while (e > s && isspace((unsigned char)in[e - 1])) e--;
	if (e <= s) return;

	const char *tok = in + s;
	size_t tlen = e - s;

	if (tlen >= 21 && strncasecmp(tok, "android:apk-key-hash:", 21) == 0) {
		static const char pfx[] = "android:apk-key-hash:";
		if (out_cap <= sizeof(pfx)) return;
		memcpy(out, pfx, sizeof(pfx) - 1);
		size_t o = sizeof(pfx) - 1;
		for (size_t i = 21; i < tlen && o + 1 < out_cap; i++) {
			char c = tok[i];
			if (isspace((unsigned char)c)) continue;
			if (c == '+') {
				c = '-';
			} else if (c == '/') {
				c = '_';
			}
			out[o++] = c;
		}
		while (o > sizeof(pfx) - 1 && out[o - 1] == '=') o--;
		if (o == sizeof(pfx) - 1) {
			out[0] = '\0';
			return;
		}
		out[o] = '\0';
		return;
	}

	while (tlen > 0 && tok[tlen - 1] == '/') tlen--;
	if (tlen > 8 && strncasecmp(tok, "https://", 8) == 0) {
		size_t hlen = strip_default_port_len("https", tok + 8, tlen - 8);
		snprintf(out, out_cap, "https://%.*s", (int)hlen, tok + 8);
		return;
	}
	if (tlen > 7 && strncasecmp(tok, "http://", 7) == 0) {
		size_t hlen = strip_default_port_len("http", tok + 7, tlen - 7);
		snprintf(out, out_cap, "http://%.*s", (int)hlen, tok + 7);
		return;
	}
	if (tlen >= out_cap) tlen = out_cap - 1;
	memcpy(out, tok, tlen);
	out[tlen] = '\0';
}

void vault_req_origin(const vault_state *st, const hw_app_http_req *req, char out[256]) {
	if (!out) return;
	if (st && st->domain_origin[0]) {
		vault_normalize_origin_token(st->domain_origin, strlen(st->domain_origin), out, 256);
		return;
	}
	const char *host = vault_req_hdr(req, "Host");
	if ((!host || !*host) && req && req->host && req->host[0]) host = req->host;
	if (!host || !*host) host = "localhost";
	while (*host && isspace((unsigned char)*host)) host++;

	const char *hdr_proto = vault_req_hdr(req, "X-Forwarded-Proto");
	const char *proto = NULL;
	if (hdr_proto && strcasecmp(hdr_proto, "http") == 0) {
		proto = "http";
	} else if (hdr_proto && strcasecmp(hdr_proto, "https") == 0) {
		proto = "https";
	} else if (strncmp(host, "127.0.0.1", 9) == 0 || strncmp(host, "localhost", 9) == 0 ||
	           strncmp(host, "[::1]", 5) == 0) {
		proto = "http";
	} else {
		proto = "https";
	}
	size_t hlen = strip_default_port_len(proto, host, strlen(host));
	if (hlen > 240) hlen = 240;
	snprintf(out, 256, "%s://%.*s", proto, (int)hlen, host);
}

int vault_resp_json(hw_app_http_resp *resp, int status, const char *json, size_t len) {
	if (!resp) return -1;
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	if (json && len > 0) {
		if (hw_app_http_resp_set_body(resp, json, len) != 0) return -1;
	} else {
		resp->body_len = 0;
	}
	return 0;
}

int vault_resp_err(hw_app_http_resp *resp, int status, const char *message) {
	if (!resp) return -1;
	const char *msg = message ? message : "An error has occurred.";
	hw_buf b;
	hw_buf_init(&b);
	static const char tail[] = "]},\"exceptionMessage\":null,\"exceptionStackTrace\":null,"
	                           "\"innerExceptionMessage\":null,\"object\":\"error\"}";
	if (hw_buf_append(&b, "{\"message\":", 11) != 0 || vault_json_str(&b, msg) != 0 ||
	    hw_buf_append(&b, ",\"validationErrors\":{\"\": [", 26) != 0 || vault_json_str(&b, msg) != 0 ||
	    hw_buf_append(&b, tail, sizeof(tail) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = vault_resp_json(resp, status, (const char *)hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc;
}

static int vault_origin_valid(const char *origin) {
	if (!origin || !*origin) return 0;
	size_t len = 0;
	for (const unsigned char *p = (const unsigned char *)origin; *p; p++) {
		if (*p < 0x21u || *p > 0x7eu) return 0;
		len++;
		if (len > 512) return 0;
	}
	return len > 0;
}

int vault_origin_in_cors_list(const vault_state *st, const char *origin) {
	if (!st || !st->cors_origins[0] || !origin || !*origin) return 0;

	const char *os = origin;
	while (*os && isspace((unsigned char)*os)) os++;
	size_t olen = strlen(os);
	while (olen > 0 && isspace((unsigned char)os[olen - 1])) olen--;
	while (olen > 0 && os[olen - 1] == '/') olen--;
	if (olen == 0) return 0;

	const char *p = st->cors_origins;
	while (*p) {
		const char *comma = strchr(p, ',');
		const char *end = comma ? comma : p + strlen(p);
		const char *es = p;
		while (es < end && isspace((unsigned char)*es)) es++;
		size_t elen = (size_t)(end - es);
		while (elen > 0 && isspace((unsigned char)es[elen - 1])) elen--;
		while (elen > 0 && es[elen - 1] == '/') elen--;
		if (elen == olen && strncasecmp(es, os, olen) == 0) {
			return 1;
		}
		if (!comma) break;
		p = comma + 1;
	}
	return 0;
}

static void vault_apply_std_headers(const vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *origin = vault_req_hdr(req, "Origin");
	if (vault_origin_valid(origin)) {
		int allow_creds = 0;
		if (strcasecmp(origin, "null") != 0) {
			char expected[256];
			expected[0] = '\0';
			vault_req_origin(st, req, expected);
			if ((expected[0] && strcasecmp(origin, expected) == 0) || strncmp(origin, "chrome-extension://", 19) == 0 ||
			    strncmp(origin, "moz-extension://", 16) == 0 || strncmp(origin, "safari-web-extension://", 23) == 0 ||
			    strncmp(origin, "app://", 6) == 0 || strncmp(origin, "file://", 7) == 0 ||
			    vault_origin_in_cors_list(st, origin)) {
				allow_creds = 1;
			}
		}
		if (allow_creds) {
			char hdr[HW_APP_MAX_HDR_LINE];
			snprintf(hdr, sizeof(hdr), "Access-Control-Allow-Origin: %s", origin);
			vault_add_hdr(resp, hdr);
			vault_add_hdr(resp, "Access-Control-Allow-Credentials: true");
			vault_add_hdr(resp, "Vary: Origin");
		} else if (st && st->cors_origins[0]) {
			vault_add_hdr(resp, "Access-Control-Allow-Origin: *");
			vault_add_hdr(resp, "Vary: Origin");
		} else {
			char hdr[HW_APP_MAX_HDR_LINE];
			snprintf(hdr, sizeof(hdr), "Access-Control-Allow-Origin: %s", origin);
			vault_add_hdr(resp, hdr);
			vault_add_hdr(resp, "Vary: Origin");
		}
	} else {
		vault_add_hdr(resp, "Access-Control-Allow-Origin: *");
	}
}

// ---- Per-IP / per-email auth rate limiter -----------------------------------------------------

int vault_auth_rate_check(vault_state *st, const char *key, int record_fail, int *retry_after_out) {
	if (retry_after_out) *retry_after_out = 0;
	if (!st || !key || !*key) return 0;

	const int64_t window_sec = 60;
	const int max_fails = 15;
	int64_t now = (int64_t)time(NULL);
	int blocked = 0;
	int retry_after = 0;

	pthread_mutex_lock(&st->rl_mu);
	vault_rl_slot *match = NULL;
	vault_rl_slot *empty = NULL;
	vault_rl_slot *expired = NULL;
	vault_rl_slot *oldest = &st->rl_slots[0];
	vault_rl_slot *oldest_unblocked = NULL;

	for (size_t i = 0; i < VAULT_MAX_RL_SLOTS; i++) {
		vault_rl_slot *s = &st->rl_slots[i];
		if (s->key[0] == '\0') {
			if (!empty) empty = s;
			continue;
		}
		if (strcmp(s->key, key) == 0) {
			match = s;
			break;
		}
		if (now < s->window_start || now - s->window_start >= window_sec) {
			if (!expired) expired = s;
		}
		if (s->window_start < oldest->window_start) {
			oldest = s;
		}
		if (s->fails < max_fails && (!oldest_unblocked || s->window_start < oldest_unblocked->window_start)) {
			oldest_unblocked = s;
		}
	}

	if (record_fail < 0) {
		if (match) memset(match, 0, sizeof(*match));
	} else if (match) {
		if (now < match->window_start || now - match->window_start >= window_sec) {
			match->window_start = now;
			match->fails = 0;
		}
		if (record_fail > 0) match->fails++;
		if (match->fails >= max_fails) {
			int64_t rem = window_sec - (now - match->window_start);
			if (rem < 1) rem = 1;
			blocked = 1;
			retry_after = (int)rem;
		}
	} else if (record_fail > 0) {
		vault_rl_slot *dst = empty ? empty : (expired ? expired : (oldest_unblocked ? oldest_unblocked : oldest));
		memset(dst, 0, sizeof(*dst));
		snprintf(dst->key, sizeof(dst->key), "%s", key);
		dst->window_start = now;
		dst->fails = 1;
	}
	pthread_mutex_unlock(&st->rl_mu);

	if (retry_after_out) *retry_after_out = retry_after;
	return blocked;
}

// ---- SignalR MessagePack encoder & WS push broadcaster ----------------------------------------

static int mp_write_varint(hw_buf *b, size_t val) {
	do {
		uint8_t byte = (uint8_t)(val & 0x7fu);
		val >>= 7;
		if (val > 0) byte |= 0x80u;
		if (hw_buf_append_u8(b, byte) != 0) return -1;
	} while (val > 0);
	return 0;
}

static int mp_write_str(hw_buf *b, const char *s) {
	if (!s || !*s) {
		return hw_buf_append_u8(b, 0xc0u); // nil
	}
	size_t n = strlen(s);
	if (n <= 31) {
		if (hw_buf_append_u8(b, (uint8_t)(0xa0u | n)) != 0) return -1;
	} else if (n <= 255) {
		uint8_t hdr[2] = {0xd9u, (uint8_t)n};
		if (hw_buf_append(b, hdr, 2) != 0) return -1;
	} else if (n <= 65535) {
		uint8_t hdr[3] = {0xdau, (uint8_t)(n >> 8), (uint8_t)(n & 0xffu)};
		if (hw_buf_append(b, hdr, 3) != 0) return -1;
	} else {
		return -1;
	}
	return hw_buf_append(b, s, n);
}

static int mp_write_int(hw_buf *b, int v) {
	if (v >= 0 && v <= 127) {
		return hw_buf_append_u8(b, (uint8_t)v);
	}
	if (v >= -32 && v < 0) {
		return hw_buf_append_u8(b, (uint8_t)(0xe0u | ((unsigned)v & 0x1fu)));
	}
	uint32_t u = (uint32_t)v;
	uint8_t hdr[5] = {0xd2u, (uint8_t)(u >> 24), (uint8_t)(u >> 16), (uint8_t)(u >> 8), (uint8_t)u};
	return hw_buf_append(b, hdr, 5);
}

static int vault_ws_build_notify_frames(const char *user_uuid, const char *device_uuid, int update_type,
                                        const char *entity_id, const char *org_uuid, hw_buf *mp_frame,
                                        hw_buf *json_frame) {
	hw_buf_init(mp_frame);
	hw_buf_init(json_frame);

	char now_sql[32];
	char now_iso[40];
	vault_now_sqlite(now_sql);
	vault_sqlite_to_iso8601(now_sql, now_iso);

	// SignalR MessagePack Invocation:
	// [1, {}, nil, "ReceiveMessage", [{"ContextId": device_uuid, "Type": update_type,
	//   "Payload": {"Id": entity_id, "UserId": user_uuid, "OrganizationId": org_uuid, "RevisionDate": now_iso}}]]
	hw_buf mp;
	hw_buf_init(&mp);
	int ok = 1;
	ok = ok && (hw_buf_append_u8(&mp, 0x95u) == 0); // array(5)
	ok = ok && (hw_buf_append_u8(&mp, 0x01u) == 0); // 1 = Invocation
	ok = ok && (hw_buf_append_u8(&mp, 0x80u) == 0); // {} headers
	ok = ok && (hw_buf_append_u8(&mp, 0xc0u) == 0); // nil invocationId
	ok = ok && (mp_write_str(&mp, "ReceiveMessage") == 0);
	ok = ok && (hw_buf_append_u8(&mp, 0x91u) == 0); // arguments array(1)
	ok = ok && (hw_buf_append_u8(&mp, 0x83u) == 0); // map(3)
	ok = ok && (mp_write_str(&mp, "ContextId") == 0);
	ok = ok && (mp_write_str(&mp, device_uuid) == 0);
	ok = ok && (mp_write_str(&mp, "Type") == 0);
	ok = ok && (mp_write_int(&mp, update_type) == 0);
	ok = ok && (mp_write_str(&mp, "Payload") == 0);
	ok = ok && (hw_buf_append_u8(&mp, 0x84u) == 0); // map(4)
	ok = ok && (mp_write_str(&mp, "Id") == 0);
	ok = ok && (mp_write_str(&mp, entity_id) == 0);
	ok = ok && (mp_write_str(&mp, "UserId") == 0);
	ok = ok && (mp_write_str(&mp, user_uuid) == 0);
	ok = ok && (mp_write_str(&mp, "OrganizationId") == 0);
	ok = ok && (mp_write_str(&mp, org_uuid) == 0);
	ok = ok && (mp_write_str(&mp, "RevisionDate") == 0);
	ok = ok && (mp_write_str(&mp, now_iso) == 0);
	if (!ok || mp_write_varint(mp_frame, hw_buf_avail(&mp)) != 0 ||
	    hw_buf_append(mp_frame, hw_buf_head(&mp), hw_buf_avail(&mp)) != 0) {
		hw_buf_free(&mp);
		hw_buf_free(mp_frame);
		return -1;
	}
	hw_buf_free(&mp);

	// SignalR JSON Invocation (terminated by 0x1e record separator).
	static const char k_jhead[] = "{\"type\":1,\"target\":\"ReceiveMessage\",\"arguments\":[{";
	static const char k_jpay[] = ",\"Payload\":{";
	static const char k_jtail[] = "}}]}\x1e";
	int jok = 1;
	jok = jok && (hw_buf_append(json_frame, k_jhead, sizeof(k_jhead) - 1) == 0);
	jok = jok && (vault_json_kv_str_or_null(json_frame, "ContextId", (device_uuid && *device_uuid) ? device_uuid : NULL,
	                                        0) == 0);
	jok = jok && (vault_json_kv_int(json_frame, "Type", update_type, 1) == 0);
	jok = jok && (hw_buf_append(json_frame, k_jpay, sizeof(k_jpay) - 1) == 0);
	jok = jok && (vault_json_kv_str_or_null(json_frame, "Id", (entity_id && *entity_id) ? entity_id : NULL, 0) == 0);
	jok = jok &&
	      (vault_json_kv_str_or_null(json_frame, "UserId", (user_uuid && *user_uuid) ? user_uuid : NULL, 1) == 0);
	jok = jok &&
	      (vault_json_kv_str_or_null(json_frame, "OrganizationId", (org_uuid && *org_uuid) ? org_uuid : NULL, 1) == 0);
	jok = jok && (vault_json_kv_str(json_frame, "RevisionDate", now_iso, 1) == 0);
	jok = jok && (hw_buf_append(json_frame, k_jtail, sizeof(k_jtail) - 1) == 0);
	if (!jok) {
		hw_buf_free(mp_frame);
		hw_buf_free(json_frame);
		return -1;
	}
	return 0;
}

void vault_ws_notify_user(vault_state *st, const char *user_uuid, const char *device_uuid, int update_type,
                          const char *entity_id) {
	if (!st || !user_uuid || !*user_uuid) return;

	hw_buf frame;
	hw_buf jf;
	if (vault_ws_build_notify_frames(user_uuid, device_uuid, update_type, entity_id, NULL, &frame, &jf) != 0) {
		return;
	}

	const uint8_t *mp_data = hw_buf_head(&frame);
	size_t mp_len = hw_buf_avail(&frame);
	const uint8_t *j_data = hw_buf_head(&jf);
	size_t j_len = hw_buf_avail(&jf);
	int64_t now = (int64_t)time(NULL);

	pthread_mutex_lock(&st->ws_mu);
	for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
		vault_ws_peer *p = &st->ws_peers[i];
		if (!p->active || strcmp(p->user_uuid, user_uuid) != 0) continue;
		if (p->exp > 0 && p->exp < now) {
			hw_app_ws_conn *c = p->conn;
			memset(p, 0, sizeof(*p));
			if (c && c->close) c->close(c, 1008, "Token expired");
			continue;
		}
		if (!p->handshake_done || !p->conn || !p->conn->send) continue;
		if (p->is_msgpack) {
			(void)p->conn->send(p->conn, HW_APP_WS_BINARY, mp_data, mp_len);
		} else {
			(void)p->conn->send(p->conn, HW_APP_WS_TEXT, j_data, j_len);
		}
	}
	pthread_mutex_unlock(&st->ws_mu);

	hw_buf_free(&frame);
	hw_buf_free(&jf);
}

void vault_ws_notify_org(vault_state *st, const char *org_uuid, const char *device_uuid, int update_type,
                         const char *entity_id) {
	if (!st || !org_uuid || !*org_uuid || !st->db) return;

	char(*members)[64] = NULL;
	size_t n_members = 0;
	size_t cap_members = 0;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT user_uuid FROM users_organizations WHERE org_uuid = ?1 AND status = 2", -1,
	                       &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, org_uuid, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const unsigned char *u = st->sql.column_text(stmt, 0);
			if (u && *u) {
				if (n_members == cap_members) {
					size_t new_cap = cap_members ? cap_members * 2 : 64;
					if (new_cap < cap_members || new_cap > SIZE_MAX / sizeof(*members)) break;
					char(*grown)[64] = realloc(members, new_cap * sizeof(*members));
					if (!grown) break;
					members = grown;
					cap_members = new_cap;
				}
				snprintf(members[n_members], sizeof(members[n_members]), "%s", (const char *)u);
				n_members++;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (n_members == 0) {
		free(members);
		return;
	}

	hw_buf frame;
	hw_buf jf;
	if (vault_ws_build_notify_frames(NULL, device_uuid, update_type, entity_id, org_uuid, &frame, &jf) != 0) {
		free(members);
		return;
	}

	const uint8_t *mp_data = hw_buf_head(&frame);
	size_t mp_len = hw_buf_avail(&frame);
	const uint8_t *j_data = hw_buf_head(&jf);
	size_t j_len = hw_buf_avail(&jf);
	int64_t now = (int64_t)time(NULL);

	pthread_mutex_lock(&st->ws_mu);
	for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
		vault_ws_peer *p = &st->ws_peers[i];
		if (!p->active) continue;
		int is_member = 0;
		for (size_t m = 0; m < n_members; m++) {
			if (strcmp(p->user_uuid, members[m]) == 0) {
				is_member = 1;
				break;
			}
		}
		if (!is_member) continue;
		if (p->exp > 0 && p->exp < now) {
			hw_app_ws_conn *c = p->conn;
			memset(p, 0, sizeof(*p));
			if (c && c->close) c->close(c, 1008, "Token expired");
			continue;
		}
		if (!p->handshake_done || !p->conn || !p->conn->send) continue;
		if (p->is_msgpack) {
			(void)p->conn->send(p->conn, HW_APP_WS_BINARY, mp_data, mp_len);
		} else {
			(void)p->conn->send(p->conn, HW_APP_WS_TEXT, j_data, j_len);
		}
	}
	pthread_mutex_unlock(&st->ws_mu);

	hw_buf_free(&frame);
	hw_buf_free(&jf);
	free(members);
}

void vault_ws_close_user(vault_state *st, const char *user_uuid) {
	if (!st || !user_uuid || !*user_uuid) return;
	pthread_mutex_lock(&st->ws_mu);
	for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
		vault_ws_peer *p = &st->ws_peers[i];
		if (!p->active || strcmp(p->user_uuid, user_uuid) != 0) continue;
		hw_app_ws_conn *c = p->conn;
		memset(p, 0, sizeof(*p));
		if (c && c->close) {
			c->close(c, 1008, "Session invalidated");
		}
	}
	pthread_mutex_unlock(&st->ws_mu);
}

// ---- Query parameter extraction for WS access_token -------------------------------------------

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int query_get_param(const char *query, const char *key, char *out, size_t out_cap) {
	if (!query || !key || !out || out_cap == 0) return -1;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		if (*p == '?') p++;
		const char *eq = strchr(p, '=');
		const char *amp = strchr(p, '&');
		const char *end = amp ? amp : p + strlen(p);
		if (eq && eq < end && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
			const char *v = eq + 1;
			size_t o = 0;
			while (v < end && o + 1 < out_cap) {
				if (*v == '%' && v + 2 < end) {
					int hi = hex_val(v[1]);
					int lo = hex_val(v[2]);
					if (hi >= 0 && lo >= 0) {
						out[o++] = (char)((hi << 4) | lo);
						v += 3;
						continue;
					}
				} else if (*v == '+') {
					out[o++] = ' ';
					v++;
					continue;
				}
				out[o++] = *v++;
			}
			out[o] = '\0';
			return 0;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

// ---- Lifecycle: init / destroy ----------------------------------------------------------------

static void *vault_icon_worker(void *arg);

static int env_truthy(const char *val) {
	if (!val || !*val) return 0;
	return strcmp(val, "1") == 0 || strcasecmp(val, "true") == 0 || strcasecmp(val, "yes") == 0;
}

static int env_falsy(const char *val) {
	if (!val || !*val) return 0;
	return strcmp(val, "0") == 0 || strcasecmp(val, "false") == 0 || strcasecmp(val, "no") == 0;
}

static void append_csv_unique(char *dst, size_t dst_cap, const char *item) {
	if (!dst || dst_cap == 0 || !item || !item[0]) return;
	size_t ilen = strlen(item);
	const char *p = dst;
	while (*p) {
		const char *comma = strchr(p, ',');
		size_t elen = comma ? (size_t)(comma - p) : strlen(p);
		if (elen == ilen && memcmp(p, item, ilen) == 0) return;
		if (!comma) break;
		p = comma + 1;
	}
	size_t cur = strlen(dst);
	size_t need = cur + (cur > 0 ? 1 : 0) + ilen + 1;
	if (need > dst_cap) return;
	if (cur > 0) dst[cur++] = ',';
	memcpy(dst + cur, item, ilen + 1);
}

static void vault_add_extra_origins_csv(vault_state *st, const char *csv) {
	if (!st || !csv || !csv[0]) return;
	const char *p = csv;
	while (*p) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		char norm[256];
		vault_normalize_origin_token(p, len, norm, sizeof(norm));
		if (norm[0]) {
			append_csv_unique(st->extra_origins, sizeof(st->extra_origins), norm);
		}
		if (!comma) break;
		p = comma + 1;
	}
}

static int valid_android_pkg_name(const char *pkg, size_t len) {
	if (!pkg || len < 3 || len >= 128) return 0;
	if (!isalpha((unsigned char)pkg[0])) return 0;
	int has_dot = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)pkg[i];
		if (c == '.') {
			if (i == 0 || i + 1 == len || pkg[i - 1] == '.') return 0;
			has_dot = 1;
		} else if (!isalnum(c) && c != '_') {
			return 0;
		}
	}
	return has_dot;
}

static void vault_add_apk_sha256_item(vault_state *st, const char *raw, size_t raw_len) {
	if (!st || !raw || raw_len == 0) return;
	size_t s = 0;
	while (s < raw_len && isspace((unsigned char)raw[s])) s++;
	size_t e = raw_len;
	while (e > s && isspace((unsigned char)raw[e - 1])) e--;
	if (e <= s) return;

	const char *item = raw + s;
	size_t len = e - s;

	char pkg[128];
	const char *fp_str = item;
	size_t fp_len = len;

	const char *colon = memchr(item, ':', len);
	if (colon) {
		size_t cpos = (size_t)(colon - item);
		if (cpos != 2 || hex_val(item[0]) < 0 || hex_val(item[1]) < 0) {
			if (!valid_android_pkg_name(item, cpos)) return;
			memcpy(pkg, item, cpos);
			pkg[cpos] = '\0';
			fp_str = colon + 1;
			fp_len = len - (cpos + 1);
		} else {
			snprintf(pkg, sizeof(pkg), "com.x8bit.bitwarden");
		}
	} else {
		snprintf(pkg, sizeof(pkg), "com.x8bit.bitwarden");
	}

	uint8_t digest[32];
	size_t fi = 0;
	for (size_t b = 0; b < 32; b++) {
		if (b > 0 && fi < fp_len && (fp_str[fi] == ':' || fp_str[fi] == '-')) fi++;
		if (fi + 2 > fp_len) return;
		int hi = hex_val(fp_str[fi]);
		int lo = hex_val(fp_str[fi + 1]);
		if (hi < 0 || lo < 0) return;
		digest[b] = (uint8_t)((hi << 4) | lo);
		fi += 2;
	}
	if (fi != fp_len) return;

	static const char uhex[] = "0123456789ABCDEF";
	char fp_upper[96];
	size_t o = 0;
	for (size_t b = 0; b < 32; b++) {
		if (b > 0) fp_upper[o++] = ':';
		fp_upper[o++] = uhex[(digest[b] >> 4) & 0x0fu];
		fp_upper[o++] = uhex[digest[b] & 0x0fu];
	}
	fp_upper[o] = '\0';

	char b64[64];
	if (vault_b64url_encode(digest, sizeof(digest), b64, sizeof(b64)) == 0) return;

	char apk_origin[128];
	snprintf(apk_origin, sizeof(apk_origin), "android:apk-key-hash:%s", b64);
	append_csv_unique(st->extra_origins, sizeof(st->extra_origins), apk_origin);

	char al_entry[256];
	snprintf(al_entry, sizeof(al_entry), "%s|%s", pkg, fp_upper);
	append_csv_unique(st->android_assetlinks_extra, sizeof(st->android_assetlinks_extra), al_entry);
}

static void vault_add_apk_sha256_csv(vault_state *st, const char *csv) {
	if (!st || !csv || !csv[0]) return;
	const char *p = csv;
	while (*p) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		vault_add_apk_sha256_item(st, p, len);
		if (!comma) break;
		p = comma + 1;
	}
}

static void *vault_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	vault_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->db_mu, NULL);
	pthread_mutex_init(&st->jwt_mu, NULL);
	pthread_mutex_init(&st->rl_mu, NULL);
	pthread_mutex_init(&st->wa_mu, NULL);
	pthread_mutex_init(&st->icon_fetcher.mu, NULL);
	pthread_cond_init(&st->icon_fetcher.cv, NULL);
	{
		pthread_mutexattr_t ws_attr;
		pthread_mutexattr_init(&ws_attr);
		pthread_mutexattr_settype(&ws_attr, PTHREAD_MUTEX_RECURSIVE);
		pthread_mutex_init(&st->ws_mu, &ws_attr);
		pthread_mutexattr_destroy(&ws_attr);
	}
	st->started_sec = (int64_t)time(NULL);

	vault_add_extra_origins_csv(st, getenv("PASSKEY_LOGIN_EXTRA_ORIGINS"));
	vault_add_extra_origins_csv(st, getenv("VAULT_EXTRA_ORIGINS"));
	vault_add_apk_sha256_csv(st, getenv("VAULT_ANDROID_APK_SHA256"));

	const char *dir = NULL;
	char dir_buf[512] = {0};
	int reg_override = -1;  // -1 = inherit env (legacy) or allow (multi-tenant), 0 = allow_register, 1 = no_register
	int icon_override = -1; // -1 = default/env, 0 = no_fetch_icons, 1 = fetch_icons
	int has_arg = (host && host->arg && host->arg[0] != '\0');

	if (has_arg) {
		char arg_copy[2048];
		snprintf(arg_copy, sizeof(arg_copy), "%s", host->arg);
		char *saveptr = NULL;
		for (char *tok = strtok_r(arg_copy, " \t", &saveptr); tok; tok = strtok_r(NULL, " \t", &saveptr)) {
			if (strcmp(tok, "no_register") == 0 || strcmp(tok, "disable_registration") == 0) {
				reg_override = 1;
			} else if (strcmp(tok, "allow_register") == 0 || strcmp(tok, "enable_registration") == 0) {
				reg_override = 0;
			} else if (strcmp(tok, "no_fetch_icons") == 0) {
				icon_override = 0;
			} else if (strcmp(tok, "fetch_icons") == 0) {
				icon_override = 1;
			} else if (strncmp(tok, "namespace=", 10) == 0) {
				snprintf(st->account_namespace, sizeof(st->account_namespace), "%s", tok + 10);
			} else if (strncmp(tok, "cors_origins=", 13) == 0) {
				snprintf(st->cors_origins, sizeof(st->cors_origins), "%s", tok + 13);
			} else if (strncmp(tok, "extra_origins=", 14) == 0) {
				vault_add_extra_origins_csv(st, tok + 14);
			} else if (strncmp(tok, "apk_sha256=", 11) == 0) {
				vault_add_apk_sha256_csv(st, tok + 11);
			} else if (strncmp(tok, "domain=", 7) == 0) {
				vault_normalize_origin_token(tok + 7, strlen(tok + 7), st->domain_origin, sizeof(st->domain_origin));
			} else if (!dir_buf[0]) {
				snprintf(dir_buf, sizeof(dir_buf), "%s", tok);
				dir = dir_buf;
			}
		}
	}
	if (!dir || !*dir) dir = getenv("VAULT_DATA_DIR");
	if (!dir || !*dir) dir = "/var/lib/vaultwarden/data";

	size_t dlen = strlen(dir);
	while (dlen > 1 && dir[dlen - 1] == '/') dlen--;
	if (dlen >= sizeof(st->data_dir)) dlen = sizeof(st->data_dir) - 1;
	memcpy(st->data_dir, dir, dlen);
	st->data_dir[dlen] = '\0';

	if (mkdir(st->data_dir, 0750) != 0 && errno != EEXIST) {
		if (err && err_cap) snprintf(err, err_cap, "mkdir %s: %s", st->data_dir, strerror(errno));
		goto fail;
	}

	snprintf(st->db_path, sizeof(st->db_path), "%s/db.sqlite3", st->data_dir);
	snprintf(st->rsa_key_path, sizeof(st->rsa_key_path), "%s/rsa_key.pem", st->data_dir);
	snprintf(st->attachments_dir, sizeof(st->attachments_dir), "%s/attachments", st->data_dir);
	snprintf(st->icon_fetcher.cache_dir, sizeof(st->icon_fetcher.cache_dir), "%s/icon_cache", st->data_dir);
	(void)mkdir(st->icon_fetcher.cache_dir, 0750);

	if (icon_override >= 0) {
		st->icon_fetcher.enabled = icon_override;
	} else {
		st->icon_fetcher.enabled = env_falsy(getenv("VAULT_FETCH_ICONS")) ? 0 : 1;
	}

	// Only fall back to process env vars in single-instance legacy mode (`use vault;` with no args)
	// so multi-tenant vhosts never inherit another instance's VAULT_DOMAIN or registration flags.
	if (!has_arg) {
		if (!st->domain_origin[0]) {
			const char *dom = getenv("VAULT_DOMAIN");
			if (dom && *dom) {
				size_t n = strlen(dom);
				while (n > 0 && dom[n - 1] == '/') n--;
				if (n >= sizeof(st->domain_origin)) n = sizeof(st->domain_origin) - 1;
				memcpy(st->domain_origin, dom, n);
				st->domain_origin[n] = '\0';
			}
		}
		if (!st->account_namespace[0]) {
			const char *ns = getenv("VAULT_NAMESPACE");
			if (ns && *ns) {
				snprintf(st->account_namespace, sizeof(st->account_namespace), "%s", ns);
			}
		}
		st->disable_registration = reg_override >= 0 ? reg_override : env_truthy(getenv("VAULT_DISABLE_REGISTRATION"));
	} else {
		st->disable_registration = reg_override > 0 ? 1 : 0;
	}

	if (vault_db_open(st, err, err_cap) != 0) goto fail;
	if (vault_db_init_schema(st, err, err_cap) != 0) goto fail;
	if (vault_rsa_load_or_create(st, err, err_cap) != 0) goto fail;

	if (st->icon_fetcher.enabled) {
		if (pthread_create(&st->icon_fetcher.tid, NULL, vault_icon_worker, st) == 0) {
			st->icon_fetcher.running = 1;
		} else {
			st->icon_fetcher.enabled = 0;
		}
	}
	return st;

fail:
	vault_rsa_free(st);
	vault_db_close(st);
	pthread_cond_destroy(&st->icon_fetcher.cv);
	pthread_mutex_destroy(&st->icon_fetcher.mu);
	pthread_mutex_destroy(&st->wa_mu);
	pthread_mutex_destroy(&st->rl_mu);
	pthread_mutex_destroy(&st->ws_mu);
	pthread_mutex_destroy(&st->jwt_mu);
	pthread_mutex_destroy(&st->db_mu);
	free(st);
	return NULL;
}

static void vault_destroy(void *state) {
	vault_state *st = state;
	if (!st) return;
	if (st->icon_fetcher.running) {
		pthread_mutex_lock(&st->icon_fetcher.mu);
		st->icon_fetcher.stop = 1;
		pthread_cond_signal(&st->icon_fetcher.cv);
		pthread_mutex_unlock(&st->icon_fetcher.mu);
		pthread_join(st->icon_fetcher.tid, NULL);
		st->icon_fetcher.running = 0;
	}
	pthread_cond_destroy(&st->icon_fetcher.cv);
	pthread_mutex_destroy(&st->icon_fetcher.mu);
	vault_rsa_free(st);
	vault_db_close(st);
	pthread_mutex_destroy(&st->wa_mu);
	pthread_mutex_destroy(&st->rl_mu);
	pthread_mutex_destroy(&st->ws_mu);
	pthread_mutex_destroy(&st->jwt_mu);
	pthread_mutex_destroy(&st->db_mu);
	free(st);
}

// ---- HTTP dispatch ----------------------------------------------------------------------------

static int vault_handle_negotiate(const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (strcmp(req->method, "POST") != 0) {
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	char conn_uuid[37];
	vault_uuid_v4(conn_uuid);
	uint8_t rnd[16];
	if (vault_random_bytes(rnd, sizeof(rnd)) != 0) {
		return vault_resp_err(resp, 500, "Failed to generate connection token") == 0 ? 1 : -1;
	}
	char tok[32];
	(void)vault_b64url_encode(rnd, sizeof(rnd), tok, sizeof(tok));

	char json[384];
	int n = snprintf(json, sizeof(json),
	                 "{\"negotiateVersion\":1,\"connectionId\":\"%s\",\"connectionToken\":\"%s\","
	                 "\"availableTransports\":[{\"transport\":\"WebSockets\","
	                 "\"transferFormats\":[\"Text\",\"Binary\"]}]}",
	                 conn_uuid, tok);
	if (n < 0 || (size_t)n >= sizeof(json)) return -1;
	return vault_resp_json(resp, 200, json, (size_t)n) == 0 ? 1 : -1;
}

// Serves the Vaultwarden Web Vault compatibility stylesheet so SSO/unsupported
// elements (and the signup link when registration is disabled) are hidden cleanly and the
// hidden .vw-email-sso input does not overlap "Remember email" or trigger autofocus loops.
static int vault_handle_css(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	static const char k_base_css[] = ".vw-hide,head,"
	                                 "bit-nav-item[route=\"settings/subscription\"],"
	                                 "a[href$=\"/settings/sponsored-families\"],"
	                                 ".vw-email-sso,.vw-sso-login,"
	                                 "app-organization-plans>form>bit-section:nth-child(2),"
	                                 "app-user-layout app-danger-zone button:nth-child(1),"
	                                 "bit-nav-logo bit-nav-item .bwi-shield,"
	                                 ".providers-2fa-1,.providers-2fa-3,"
	                                 "bit-nav-item[route=\"settings/emergency-access\"]"
	                                 "{display:none !important;}\n"
	                                 "bit-nav-logo bit-nav-item a:before{"
	                                 "content:\"\";background-image:url(\"../images/icon-white.svg\");"
	                                 "background-repeat:no-repeat;background-position:center center;"
	                                 "height:32px;display:block;}\n";
	static const char k_noreg_css[] = "app-root a[routerlink=\"/signup\"],.vw-signup-link{display:none !important;}\n";

	char inv_code[128] = {0};
	int has_valid_invite = 0;
	if (st->disable_registration && vault_invite_extract_cookie(req, inv_code) == 0 &&
	    vault_invite_peek_valid(st, inv_code, NULL, NULL) == 0) {
		has_valid_invite = 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, k_base_css, sizeof(k_base_css) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	if (st->disable_registration && !has_valid_invite && hw_buf_append(&b, k_noreg_css, sizeof(k_noreg_css) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "text/css; charset=utf-8", sizeof("text/css; charset=utf-8"));
	if (has_valid_invite) {
		vault_add_hdr(resp, "Cache-Control: private, no-store");
	} else {
		vault_add_hdr(resp, "Cache-Control: public, max-age=300");
	}
	int rc = hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

// Embedded 16x16 neutral globe PNG served for /icons/<domain>/icon.png (zero SSRF).
static const uint8_t k_default_icon_png[145] = {
    0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au, 0x00u, 0x00u, 0x00u, 0x0du, 0x49u, 0x48u, 0x44u,
    0x52u, 0x00u, 0x00u, 0x00u, 0x10u, 0x00u, 0x00u, 0x00u, 0x10u, 0x08u, 0x06u, 0x00u, 0x00u, 0x00u, 0x1fu,
    0xf3u, 0xffu, 0x61u, 0x00u, 0x00u, 0x00u, 0x58u, 0x49u, 0x44u, 0x41u, 0x54u, 0x78u, 0xdau, 0x63u, 0x60u,
    0xa0u, 0x05u, 0x48u, 0x29u, 0xe9u, 0xfeu, 0x8fu, 0x0du, 0x13u, 0xadu, 0x71u, 0xcau, 0xe2u, 0x1du, 0x58u,
    0x31u, 0x5eu, 0x83u, 0x90u, 0x35u, 0x3eu, 0x7au, 0xf1u, 0x01u, 0x43u, 0x33u, 0xb2u, 0x18u, 0x56u, 0x43u,
    0x60u, 0x06u, 0x80u, 0x14u, 0xc2u, 0x14u, 0x23u, 0xbbu, 0x08u, 0x5du, 0x1cu, 0xa7u, 0x66u, 0x74u, 0xe7u,
    0xa2u, 0x7bu, 0x0bu, 0xabu, 0x21u, 0x30u, 0x05u, 0xb8u, 0x02u, 0x0fu, 0x9bu, 0x61u, 0x58u, 0x0du, 0xa0u,
    0xd8u, 0x05u, 0x43u, 0xd8u, 0x0bu, 0x14u, 0x47u, 0x23u, 0x55u, 0x12u, 0x12u, 0xc5u, 0x49u, 0x99u, 0x2au,
    0x99u, 0x89u, 0x1cu, 0x00u, 0x00u, 0x0bu, 0xd3u, 0xc4u, 0xa4u, 0x95u, 0x44u, 0x48u, 0xe7u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x49u, 0x45u, 0x4eu, 0x44u, 0xaeu, 0x42u, 0x60u, 0x82u,
};

#define VAULT_ICON_MAX_BYTES    (256u * 1024u)
#define VAULT_ICON_HIT_TTL_SEC  (7 * 24 * 3600)
#define VAULT_ICON_MISS_TTL_SEC (24 * 3600)

static const char *vault_icon_detect_mime(const uint8_t *data, size_t len) {
	if (!data || len < 4) return NULL;
	if (len >= 8 && data[0] == 0x89u && data[1] == 0x50u && data[2] == 0x4eu && data[3] == 0x47u && data[4] == 0x0du &&
	    data[5] == 0x0au && data[6] == 0x1au && data[7] == 0x0au) {
		return "image/png";
	}
	if (data[0] == 0x00u && data[1] == 0x00u && data[2] == 0x01u && data[3] == 0x00u) {
		return "image/x-icon";
	}
	if (data[0] == 0xffu && data[1] == 0xd8u && data[2] == 0xffu) {
		return "image/jpeg";
	}
	if (len >= 6 && data[0] == 'G' && data[1] == 'I' && data[2] == 'F' && data[3] == '8' &&
	    (data[4] == '7' || data[4] == '9') && data[5] == 'a') {
		return "image/gif";
	}
	if (len >= 12 && data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F' && data[8] == 'W' &&
	    data[9] == 'E' && data[10] == 'B' && data[11] == 'P') {
		return "image/webp";
	}
	return NULL;
}

static int vault_icon_domain_valid(const char *dom, size_t len) {
	if (!dom || len < 1 || len > 253) return 0;
	if (dom[0] == '.' || dom[len - 1] == '.' || dom[0] == '-' || dom[len - 1] == '-') return 0;

	size_t label_len = 0;
	int has_dot = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)dom[i];
		if (c == '.') {
			if (label_len == 0 || dom[i - 1] == '-') return 0;
			label_len = 0;
			has_dot = 1;
		} else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
			if (c == '-' && label_len == 0) return 0;
			label_len++;
			if (label_len > 63) return 0;
		} else {
			return 0;
		}
	}
	if (!has_dot || label_len == 0) return 0;

	char buf[256];
	memcpy(buf, dom, len);
	buf[len] = '\0';

	struct sockaddr_storage ss;
	socklen_t slen = 0;
	if (hw_addr_parse(buf, 80, &ss, &slen) != 0) return 0;
	return 1;
}

static void vault_icon_touch_miss(const char *cache_dir, const char *dom) {
	char path[1024];
	int n = snprintf(path, sizeof(path), "%s/%s.miss", cache_dir, dom);
	if (n < 0 || (size_t)n >= sizeof(path)) return;
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0640);
	if (fd >= 0) close(fd);
}

#if defined(HW_HAVE_OPENSSL)
static int vault_icon_ci_contains(const char *hay, size_t hay_len, const char *needle) {
	size_t nlen = strlen(needle);
	if (nlen == 0 || hay_len < nlen) return 0;
	for (size_t i = 0; i + nlen <= hay_len; i++) {
		if (strncasecmp(hay + i, needle, nlen) == 0) return 1;
	}
	return 0;
}

static int vault_icon_write_atomic(const char *cache_dir, const char *dom, const uint8_t *data, size_t len) {
	char tmp_path[1024];
	char dst_path[1024];
	char miss_path[1024];
	int nt = snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", cache_dir, dom);
	int nd = snprintf(dst_path, sizeof(dst_path), "%s/%s.icon", cache_dir, dom);
	int nm = snprintf(miss_path, sizeof(miss_path), "%s/%s.miss", cache_dir, dom);
	if (nt < 0 || (size_t)nt >= sizeof(tmp_path) || nd < 0 || (size_t)nd >= sizeof(dst_path)) return -1;

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0640);
	if (fd < 0) return -1;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			(void)unlink(tmp_path);
			return -1;
		}
		off += (size_t)w;
	}
	if (close(fd) != 0) {
		(void)unlink(tmp_path);
		return -1;
	}
	if (rename(tmp_path, dst_path) != 0) {
		(void)unlink(tmp_path);
		return -1;
	}
	if (nm > 0 && (size_t)nm < sizeof(miss_path)) {
		(void)unlink(miss_path);
	}
	return 0;
}

static int vault_icon_decode_chunked(const uint8_t *raw, size_t raw_len, hw_buf *out, size_t max_bytes) {
	size_t pos = 0;
	for (;;) {
		const uint8_t *line = raw + pos;
		size_t rem = raw_len - pos;
		const uint8_t *crlf = NULL;
		for (size_t i = 0; i + 1 < rem; i++) {
			if (line[i] == '\r' && line[i + 1] == '\n') {
				crlf = line + i;
				break;
			}
		}
		if (!crlf) return -1;

		size_t line_len = (size_t)(crlf - line);
		if (line_len == 0) return -1;

		size_t chunk_sz = 0;
		size_t digits = 0;
		for (size_t i = 0; i < line_len; i++) {
			char c = (char)line[i];
			if (c == ';' || c == ' ' || c == '\t') break;
			int hv = hex_val(c);
			if (hv < 0) return -1;
			if (chunk_sz > (max_bytes >> 4)) return -1;
			chunk_sz = (chunk_sz << 4) | (size_t)hv;
			digits++;
		}
		if (digits == 0) return -1;

		pos = (size_t)(crlf - raw) + 2;
		if (chunk_sz == 0) return 0;
		if (chunk_sz > raw_len - pos) return -1;
		if (hw_buf_avail(out) + chunk_sz > max_bytes) return -1;
		if (hw_buf_append(out, raw + pos, chunk_sz) != 0) return -1;
		pos += chunk_sz;
		if (pos + 2 > raw_len || raw[pos] != '\r' || raw[pos + 1] != '\n') return -1;
		pos += 2;
	}
}

static int vault_icon_parse_redirect(const char *loc, char host[256], char path[512]) {
	if (!loc || !*loc) return -1;
	while (*loc == ' ' || *loc == '\t') loc++;
	size_t len = strlen(loc);
	while (len > 0 && (loc[len - 1] == ' ' || loc[len - 1] == '\t' || loc[len - 1] == '\r' || loc[len - 1] == '\n')) {
		len--;
	}
	if (len == 0) return -1;

	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)loc[i];
		if (c < 0x21u || c > 0x7eu) return -1;
	}

	const char *authority = NULL;
	if (len > 8 && strncasecmp(loc, "https://", 8) == 0) {
		authority = loc + 8;
	} else if (len > 2 && loc[0] == '/' && loc[1] == '/') {
		authority = loc + 2;
	} else if (loc[0] == '/') {
		if (len >= 512) return -1;
		memcpy(path, loc, len);
		path[len] = '\0';
		char *hash = strchr(path, '#');
		if (hash) *hash = '\0';
		if (!path[0]) snprintf(path, 512, "/");
		return 0;
	} else {
		return -1;
	}

	const char *end = loc + len;
	const char *slash = memchr(authority, '/', (size_t)(end - authority));
	const char *qmark = memchr(authority, '?', (size_t)(end - authority));
	const char *hash_in = memchr(authority, '#', (size_t)(end - authority));
	const char *host_end = end;
	if (slash && slash < host_end) host_end = slash;
	if (qmark && qmark < host_end) host_end = qmark;
	if (hash_in && hash_in < host_end) host_end = hash_in;

	size_t hlen = (size_t)(host_end - authority);
	if (hlen == 0 || hlen > 253) return -1;
	if (memchr(authority, '@', hlen) != NULL || memchr(authority, ':', hlen) != NULL) return -1;

	for (size_t i = 0; i < hlen; i++) {
		host[i] = (char)tolower((unsigned char)authority[i]);
	}
	host[hlen] = '\0';

	if (host_end < end && *host_end != '#') {
		if (*host_end == '/') {
			size_t plen = (size_t)(end - host_end);
			if (plen >= 512) return -1;
			memcpy(path, host_end, plen);
			path[plen] = '\0';
		} else {
			size_t plen = (size_t)(end - host_end);
			if (plen + 1 >= 512) return -1;
			path[0] = '/';
			memcpy(path + 1, host_end, plen);
			path[plen + 1] = '\0';
		}
		char *hash = strchr(path, '#');
		if (hash) *hash = '\0';
		if (!path[0]) snprintf(path, 512, "/");
	} else {
		snprintf(path, 512, "/");
	}
	return 0;
}

#define VAULT_ICON_FETCH_TIMEOUT_MS 5000
#define VAULT_ICON_POLL_SLICE_MS    200

static int64_t vault_icon_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static int vault_icon_should_stop(vault_icon_fetcher *f) {
	pthread_mutex_lock(&f->mu);
	int stop = f->stop;
	pthread_mutex_unlock(&f->mu);
	return stop;
}

// Wait for fd readiness in 200 ms poll slices so shutdown and the 5 s fetch deadline abort promptly.
// Returns 1 when ready, 0 on stop or deadline expiry, -1 on poll error.
static int vault_icon_wait_fd(vault_icon_fetcher *f, int fd, short events, int64_t deadline_ms) {
	for (;;) {
		if (vault_icon_should_stop(f)) return 0;
		int64_t now_ms = vault_icon_now_ms();
		if (now_ms >= deadline_ms) return 0;
		int64_t rem = deadline_ms - now_ms;
		int slice = rem > VAULT_ICON_POLL_SLICE_MS ? VAULT_ICON_POLL_SLICE_MS : (int)rem;
		if (slice <= 0) slice = 1;

		struct pollfd pfd;
		pfd.fd = fd;
		pfd.events = events;
		pfd.revents = 0;
		int rc = poll(&pfd, 1, slice);
		if (rc > 0) {
			if (pfd.revents & POLLNVAL) return -1;
			return 1;
		}
		if (rc < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
	}
}

static int vault_icon_connect_nb(vault_icon_fetcher *f, const struct addrinfo *ai, int64_t deadline_ms) {
	if (vault_icon_should_stop(f) || vault_icon_now_ms() >= deadline_ms) return -1;

	int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
	if (fd < 0) return -1;
	(void)fcntl(fd, F_SETFD, FD_CLOEXEC);
	int flags = fcntl(fd, F_GETFL, 0);
	if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
		close(fd);
		return -1;
	}

	int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
	if (rc == 0) return fd;
	if (errno != EINPROGRESS && errno != EINTR) {
		close(fd);
		return -1;
	}

	if (vault_icon_wait_fd(f, fd, POLLOUT, deadline_ms) != 1) {
		close(fd);
		return -1;
	}

	int so_err = 0;
	socklen_t so_len = sizeof(so_err);
	if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0 || so_err != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int vault_icon_ssl_connect(vault_icon_fetcher *f, SSL *ssl, int fd, int64_t deadline_ms) {
	for (;;) {
		if (vault_icon_should_stop(f) || vault_icon_now_ms() >= deadline_ms) return -1;
		int rc = SSL_connect(ssl);
		if (rc == 1) return 0;
		int err = SSL_get_error(ssl, rc);
		if (err == SSL_ERROR_WANT_READ) {
			if (vault_icon_wait_fd(f, fd, POLLIN, deadline_ms) != 1) return -1;
		} else if (err == SSL_ERROR_WANT_WRITE) {
			if (vault_icon_wait_fd(f, fd, POLLOUT, deadline_ms) != 1) return -1;
		} else {
			return -1;
		}
	}
}

static int vault_icon_ssl_write_all(vault_icon_fetcher *f, SSL *ssl, int fd, const void *buf, size_t len,
                                    int64_t deadline_ms) {
	const uint8_t *p = (const uint8_t *)buf;
	size_t off = 0;
	while (off < len) {
		if (vault_icon_should_stop(f) || vault_icon_now_ms() >= deadline_ms) return -1;
		int w = SSL_write(ssl, p + off, (int)(len - off));
		if (w > 0) {
			off += (size_t)w;
			continue;
		}
		int err = SSL_get_error(ssl, w);
		if (err == SSL_ERROR_WANT_READ) {
			if (vault_icon_wait_fd(f, fd, POLLIN, deadline_ms) != 1) return -1;
		} else if (err == SSL_ERROR_WANT_WRITE) {
			if (vault_icon_wait_fd(f, fd, POLLOUT, deadline_ms) != 1) return -1;
		} else {
			return -1;
		}
	}
	return 0;
}

// Non-blocking SSL_read bounded by deadline_ms and f->stop.
// Returns > 0 bytes read, 0 on EOF, or -1 on error, timeout, or shutdown.
static int vault_icon_ssl_read(vault_icon_fetcher *f, SSL *ssl, int fd, void *buf, size_t cap, int64_t deadline_ms) {
	if (cap == 0) return 0;
	for (;;) {
		if (vault_icon_should_stop(f) || vault_icon_now_ms() >= deadline_ms) return -1;
		errno = 0;
		int r = SSL_read(ssl, buf, (int)cap);
		if (r > 0) return r;
		int err = SSL_get_error(ssl, r);
		if (err == SSL_ERROR_WANT_READ) {
			if (vault_icon_wait_fd(f, fd, POLLIN, deadline_ms) != 1) return -1;
		} else if (err == SSL_ERROR_WANT_WRITE) {
			if (vault_icon_wait_fd(f, fd, POLLOUT, deadline_ms) != 1) return -1;
		} else if (err == SSL_ERROR_ZERO_RETURN || (err == SSL_ERROR_SYSCALL && errno == 0)) {
			return 0;
		} else {
			return -1;
		}
	}
}

static void vault_icon_fetch_and_cache(vault_state *st, SSL_CTX *ctx, const char *dom) {
	if (!st || !ctx || !dom || !*dom) return;

	vault_icon_fetcher *f = &st->icon_fetcher;
	if (vault_icon_should_stop(f)) return;

	// Skip if already freshly cached on disk (hit or recent miss).
	{
		char cache_path[1024];
		struct stat sb;
		time_t now = time(NULL);
		int n = snprintf(cache_path, sizeof(cache_path), "%s/%s.icon", f->cache_dir, dom);
		if (n > 0 && (size_t)n < sizeof(cache_path) && stat(cache_path, &sb) == 0 && S_ISREG(sb.st_mode) &&
		    sb.st_size > 0 && (size_t)sb.st_size <= VAULT_ICON_MAX_BYTES && now >= sb.st_mtime &&
		    (now - sb.st_mtime) < VAULT_ICON_HIT_TTL_SEC) {
			return;
		}
		n = snprintf(cache_path, sizeof(cache_path), "%s/%s.miss", f->cache_dir, dom);
		if (n > 0 && (size_t)n < sizeof(cache_path) && stat(cache_path, &sb) == 0 && S_ISREG(sb.st_mode) &&
		    now >= sb.st_mtime && (now - sb.st_mtime) < VAULT_ICON_MISS_TTL_SEC) {
			return;
		}
	}

	int64_t deadline_ms = vault_icon_now_ms() + VAULT_ICON_FETCH_TIMEOUT_MS;
	char cur_host[256];
	char cur_path[512];
	snprintf(cur_host, sizeof(cur_host), "%s", dom);
	snprintf(cur_path, sizeof(cur_path), "/favicon.ico");

	for (int hop = 0; hop <= 3; hop++) {
		if (vault_icon_should_stop(f)) return;
		if (vault_icon_now_ms() >= deadline_ms) {
			vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}
		if (!vault_icon_domain_valid(cur_host, strlen(cur_host))) {
			vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		struct addrinfo hints;
		memset(&hints, 0, sizeof(hints));
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		struct addrinfo *res = NULL;
		if (getaddrinfo(cur_host, "443", &hints, &res) != 0 || !res) {
			if (!vault_icon_should_stop(f)) vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		if (vault_icon_should_stop(f)) {
			freeaddrinfo(res);
			return;
		}

		// Strict SSRF check: EVERY returned address must be public unicast.
		int all_public = 1;
		size_t addr_count = 0;
		for (const struct addrinfo *ai = res; ai; ai = ai->ai_next) {
			if (!ai->ai_addr || hw_addr_classify(ai->ai_addr) != HW_ADDR_PUBLIC) {
				all_public = 0;
				break;
			}
			addr_count++;
		}
		if (!all_public || addr_count == 0) {
			freeaddrinfo(res);
			vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		// Try up to 4 validated addresses until one connects (avoids IPv6-first failures on
		// IPv4-only hosts).
		int fd = -1;
		size_t tried = 0;
		for (const struct addrinfo *ai = res; ai && tried < 4; ai = ai->ai_next, tried++) {
			if (vault_icon_should_stop(f)) break;
			int64_t now_ms = vault_icon_now_ms();
			if (now_ms >= deadline_ms) break;
			int64_t attempt_deadline = deadline_ms;
			if (ai->ai_next && tried + 1 < 4 && now_ms + 2000 < attempt_deadline) {
				attempt_deadline = now_ms + 2000;
			}
			fd = vault_icon_connect_nb(f, ai, attempt_deadline);
			if (fd >= 0) break;
		}
		freeaddrinfo(res);
		if (fd < 0) {
			if (!vault_icon_should_stop(f)) vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		SSL *ssl = SSL_new(ctx);
		if (!ssl) {
			close(fd);
			vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}
		X509_VERIFY_PARAM *vparam = SSL_get0_param(ssl);
		X509_VERIFY_PARAM_set_hostflags(vparam, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
		if (SSL_set_tlsext_host_name(ssl, cur_host) != 1 || X509_VERIFY_PARAM_set1_host(vparam, cur_host, 0) != 1 ||
		    SSL_set_fd(ssl, fd) != 1) {
			SSL_free(ssl);
			close(fd);
			vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		if (vault_icon_ssl_connect(f, ssl, fd, deadline_ms) != 0) {
			SSL_free(ssl);
			close(fd);
			if (!vault_icon_should_stop(f)) vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		char req_buf[1024];
		int req_len = snprintf(req_buf, sizeof(req_buf),
		                       "GET %s HTTP/1.1\r\n"
		                       "Host: %s\r\n"
		                       "User-Agent: holyWisp/1.0\r\n"
		                       "Accept: image/*\r\n"
		                       "Connection: close\r\n\r\n",
		                       cur_path, cur_host);
		if (req_len < 0 || (size_t)req_len >= sizeof(req_buf)) {
			(void)SSL_shutdown(ssl);
			SSL_free(ssl);
			close(fd);
			vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		if (vault_icon_ssl_write_all(f, ssl, fd, req_buf, (size_t)req_len, deadline_ms) != 0) {
			(void)SSL_shutdown(ssl);
			SSL_free(ssl);
			close(fd);
			if (!vault_icon_should_stop(f)) vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		// Read HTTP response headers (up to 16 KiB).
		uint8_t hdr_buf[16384];
		size_t hdr_have = 0;
		size_t hdr_end = 0;
		int found_hdr_end = 0;
		while (hdr_have < sizeof(hdr_buf)) {
			int r = vault_icon_ssl_read(f, ssl, fd, hdr_buf + hdr_have, sizeof(hdr_buf) - hdr_have, deadline_ms);
			if (r <= 0) break;
			hdr_have += (size_t)r;
			for (size_t i = 0; i + 3 < hdr_have; i++) {
				if (hdr_buf[i] == '\r' && hdr_buf[i + 1] == '\n' && hdr_buf[i + 2] == '\r' && hdr_buf[i + 3] == '\n') {
					hdr_end = i;
					found_hdr_end = 1;
					break;
				}
			}
			if (found_hdr_end) break;
		}
		if (!found_hdr_end) {
			(void)SSL_shutdown(ssl);
			SSL_free(ssl);
			close(fd);
			if (!vault_icon_should_stop(f)) vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		// Parse status line.
		int status = 0;
		size_t line_end = 0;
		for (size_t i = 0; i + 1 < hdr_end; i++) {
			if (hdr_buf[i] == '\r' && hdr_buf[i + 1] == '\n') {
				line_end = i;
				break;
			}
		}
		if (line_end == 0) line_end = hdr_end;
		if (line_end >= 12 && strncasecmp((const char *)hdr_buf, "HTTP/1.", 7) == 0) {
			const char *sp = memchr(hdr_buf, ' ', line_end);
			if (sp && (size_t)(sp - (const char *)hdr_buf) + 4 <= line_end && isdigit((unsigned char)sp[1]) &&
			    isdigit((unsigned char)sp[2]) && isdigit((unsigned char)sp[3])) {
				status = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
			}
		}

		int is_chunked = 0;
		int oversize = 0;
		char location[768];
		location[0] = '\0';

		size_t pos = line_end + 2;
		while (pos < hdr_end) {
			size_t next = hdr_end;
			for (size_t i = pos; i + 1 < hdr_end; i++) {
				if (hdr_buf[i] == '\r' && hdr_buf[i + 1] == '\n') {
					next = i;
					break;
				}
			}
			const char *line = (const char *)(hdr_buf + pos);
			size_t llen = next - pos;
			const char *colon = memchr(line, ':', llen);
			if (colon) {
				size_t klen = (size_t)(colon - line);
				const char *val = colon + 1;
				size_t vlen = llen - klen - 1;
				while (vlen > 0 && (*val == ' ' || *val == '\t')) {
					val++;
					vlen--;
				}
				while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) vlen--;
				if (klen == 8 && strncasecmp(line, "Location", 8) == 0 && vlen > 0 && vlen < sizeof(location)) {
					memcpy(location, val, vlen);
					location[vlen] = '\0';
				} else if (klen == 17 && strncasecmp(line, "Transfer-Encoding", 17) == 0) {
					if (vault_icon_ci_contains(val, vlen, "chunked")) is_chunked = 1;
				} else if (klen == 14 && strncasecmp(line, "Content-Length", 14) == 0 && vlen > 0 && vlen < 20) {
					char cl_str[24];
					memcpy(cl_str, val, vlen);
					cl_str[vlen] = '\0';
					char *endp = NULL;
					unsigned long long cl = strtoull(cl_str, &endp, 10);
					if (endp && *endp == '\0' && cl > VAULT_ICON_MAX_BYTES) {
						oversize = 1;
					}
				}
			}
			pos = next + 2;
		}

		if (status == 301 || status == 302 || status == 307 || status == 308) {
			(void)SSL_shutdown(ssl);
			SSL_free(ssl);
			close(fd);
			if (hop == 3 || !location[0] || vault_icon_parse_redirect(location, cur_host, cur_path) != 0) {
				vault_icon_touch_miss(f->cache_dir, dom);
				return;
			}
			continue;
		}

		if (status != 200 || oversize) {
			(void)SSL_shutdown(ssl);
			SSL_free(ssl);
			close(fd);
			vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		size_t raw_limit = is_chunked ? (VAULT_ICON_MAX_BYTES + 16384u) : VAULT_ICON_MAX_BYTES;
		hw_buf raw_body;
		hw_buf_init(&raw_body);
		size_t body_start = hdr_end + 4;
		int read_ok = 1;
		if (hdr_have > body_start) {
			size_t init_len = hdr_have - body_start;
			if (init_len > raw_limit || hw_buf_append(&raw_body, hdr_buf + body_start, init_len) != 0) {
				read_ok = 0;
			}
		}
		while (read_ok) {
			uint8_t chunk[8192];
			int r = vault_icon_ssl_read(f, ssl, fd, chunk, sizeof(chunk), deadline_ms);
			if (r == 0) break;
			if (r < 0) {
				read_ok = 0;
				break;
			}
			if (hw_buf_avail(&raw_body) + (size_t)r > raw_limit) {
				read_ok = 0;
				break;
			}
			if (hw_buf_append(&raw_body, chunk, (size_t)r) != 0) {
				read_ok = 0;
				break;
			}
		}
		(void)SSL_shutdown(ssl);
		SSL_free(ssl);
		close(fd);

		if (!read_ok) {
			hw_buf_free(&raw_body);
			if (!vault_icon_should_stop(f)) vault_icon_touch_miss(f->cache_dir, dom);
			return;
		}

		hw_buf decoded;
		hw_buf_init(&decoded);
		const uint8_t *img_data = NULL;
		size_t img_len = 0;
		if (is_chunked) {
			if (vault_icon_decode_chunked(hw_buf_head(&raw_body), hw_buf_avail(&raw_body), &decoded,
			                              VAULT_ICON_MAX_BYTES) == 0) {
				img_data = hw_buf_head(&decoded);
				img_len = hw_buf_avail(&decoded);
			}
		} else {
			img_data = hw_buf_head(&raw_body);
			img_len = hw_buf_avail(&raw_body);
		}

		if (img_data && img_len > 0 && img_len <= VAULT_ICON_MAX_BYTES &&
		    vault_icon_detect_mime(img_data, img_len) != NULL &&
		    vault_icon_write_atomic(f->cache_dir, dom, img_data, img_len) == 0) {
			hw_buf_free(&decoded);
			hw_buf_free(&raw_body);
			return;
		}

		hw_buf_free(&decoded);
		hw_buf_free(&raw_body);
		vault_icon_touch_miss(f->cache_dir, dom);
		return;
	}
}
#endif

static void *vault_icon_worker(void *arg) {
	vault_state *st = arg;
	vault_icon_fetcher *f = &st->icon_fetcher;

#if defined(HW_HAVE_OPENSSL)
	SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
	if (ctx) {
		if (SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 || SSL_CTX_set_default_verify_paths(ctx) != 1) {
			SSL_CTX_free(ctx);
			ctx = NULL;
		} else {
			SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
		}
	}
#endif

	for (;;) {
		char dom[256];
		pthread_mutex_lock(&f->mu);
		while (!f->stop && f->count == 0) {
			pthread_cond_wait(&f->cv, &f->mu);
		}
		if (f->stop) {
			pthread_mutex_unlock(&f->mu);
			break;
		}
		snprintf(dom, sizeof(dom), "%s", f->queue[f->head]);
		f->head = (f->head + 1) % VAULT_ICON_QUEUE_CAP;
		f->count--;
		pthread_mutex_unlock(&f->mu);

#if defined(HW_HAVE_OPENSSL)
		if (ctx) {
			vault_icon_fetch_and_cache(st, ctx, dom);
		} else {
			vault_icon_touch_miss(f->cache_dir, dom);
		}
#else
		vault_icon_touch_miss(f->cache_dir, dom);
#endif
	}

#if defined(HW_HAVE_OPENSSL)
	if (ctx) SSL_CTX_free(ctx);
#endif
	return NULL;
}

static void vault_icon_enqueue(vault_state *st, const char *dom) {
	vault_icon_fetcher *f = &st->icon_fetcher;
	pthread_mutex_lock(&f->mu);
	if (!f->stop && f->count < VAULT_ICON_QUEUE_CAP) {
		int is_dup = 0;
		for (size_t i = 0; i < f->count; i++) {
			size_t idx = (f->head + i) % VAULT_ICON_QUEUE_CAP;
			if (strcmp(f->queue[idx], dom) == 0) {
				is_dup = 1;
				break;
			}
		}
		if (!is_dup) {
			size_t tail = (f->head + f->count) % VAULT_ICON_QUEUE_CAP;
			snprintf(f->queue[tail], sizeof(f->queue[tail]), "%s", dom);
			f->count++;
			pthread_cond_signal(&f->cv);
		}
	}
	pthread_mutex_unlock(&f->mu);
}

static int vault_handle_icon(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_apply_std_headers(st, req, resp);
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	const char *rest = req->path + 7; // after "/icons/"
	size_t rlen = strlen(rest);
	if (rlen <= 9 || strcmp(rest + rlen - 9, "/icon.png") != 0) {
		return vault_resp_err(resp, 404, "Not found") == 0 ? 1 : -1;
	}
	size_t dlen = rlen - 9;
	if (dlen < 1 || dlen > 253) {
		return vault_resp_err(resp, 400, "Invalid domain") == 0 ? 1 : -1;
	}
	char dom[256];
	for (size_t i = 0; i < dlen; i++) {
		dom[i] = (char)tolower((unsigned char)rest[i]);
	}
	dom[dlen] = '\0';
	if (!vault_icon_domain_valid(dom, dlen)) {
		return vault_resp_err(resp, 400, "Invalid domain") == 0 ? 1 : -1;
	}

	int is_head = (strcmp(req->method, "HEAD") == 0);
	time_t now = time(NULL);

	if (st->icon_fetcher.cache_dir[0]) {
		char path[1024];
		struct stat sb;
		int n = snprintf(path, sizeof(path), "%s/%s.icon", st->icon_fetcher.cache_dir, dom);
		if (n > 0 && (size_t)n < sizeof(path)) {
			int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
			if (fd >= 0) {
				if (fstat(fd, &sb) == 0 && S_ISREG(sb.st_mode) && sb.st_size > 0 &&
				    (size_t)sb.st_size <= VAULT_ICON_MAX_BYTES && now >= sb.st_mtime &&
				    (now - sb.st_mtime) < VAULT_ICON_HIT_TTL_SEC) {
					size_t sz = (size_t)sb.st_size;
					uint8_t *buf = malloc(sz);
					if (buf) {
						size_t got = 0;
						while (got < sz) {
							ssize_t r = read(fd, buf + got, sz - got);
							if (r < 0) {
								if (errno == EINTR) continue;
								got = 0;
								break;
							}
							if (r == 0) break;
							got += (size_t)r;
						}
						close(fd);
						fd = -1;
						const char *mime = (got == sz) ? vault_icon_detect_mime(buf, got) : NULL;
						if (mime) {
							resp->status = 200;
							snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
							vault_add_hdr(resp, "Cache-Control: public, max-age=604800");
							if (is_head) {
								resp->body_len = 0;
								free(buf);
								return 1;
							}
							int rc = hw_app_http_resp_set_body(resp, buf, got);
							free(buf);
							return rc == 0 ? 1 : -1;
						}
						free(buf);
					}
				}
				if (fd >= 0) close(fd);
			}
		}

		n = snprintf(path, sizeof(path), "%s/%s.miss", st->icon_fetcher.cache_dir, dom);
		if (n > 0 && (size_t)n < sizeof(path) && stat(path, &sb) == 0 && S_ISREG(sb.st_mode) && now >= sb.st_mtime &&
		    (now - sb.st_mtime) < VAULT_ICON_MISS_TTL_SEC) {
			resp->status = 200;
			memcpy(resp->content_type, "image/png", sizeof("image/png"));
			vault_add_hdr(resp, "Cache-Control: public, max-age=3600");
			if (is_head) {
				resp->body_len = 0;
				return 1;
			}
			return hw_app_http_resp_set_body(resp, k_default_icon_png, sizeof(k_default_icon_png)) == 0 ? 1 : -1;
		}
	}

	if (st->icon_fetcher.enabled && st->icon_fetcher.running) {
		vault_icon_enqueue(st, dom);
		vault_add_hdr(resp, "Cache-Control: public, max-age=60");
	} else {
		vault_add_hdr(resp, "Cache-Control: public, max-age=604800");
	}
	resp->status = 200;
	memcpy(resp->content_type, "image/png", sizeof("image/png"));
	if (is_head) {
		resp->body_len = 0;
		return 1;
	}
	return hw_app_http_resp_set_body(resp, k_default_icon_png, sizeof(k_default_icon_png)) == 0 ? 1 : -1;
}

// ---- Registration Invite Codes (/invite/<code> + holywisp vault-invite CLI) -------------------

static int vault_invite_code_valid_chars(const char *code) {
	if (!code || !*code) return 0;
	size_t n = strlen(code);
	if (n < 8 || n > 96) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)code[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
			return 0;
		}
	}
	return 1;
}

int vault_invite_extract_cookie(const hw_app_http_req *req, char out[128]) {
	if (out) out[0] = '\0';
	if (!req || !out) return -1;
	const char *cookie = vault_req_hdr(req, "Cookie");
	if (!cookie || !*cookie) return -1;
	static const char k_name[] = "hw_vault_invite=";
	const size_t nlen = sizeof(k_name) - 1;
	const char *p = cookie;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		if (strncmp(p, k_name, nlen) == 0) {
			p += nlen;
			const char *end = p;
			while (*end && *end != ';' && *end != ' ' && *end != '\t' && *end != '\r' && *end != '\n') end++;
			size_t len = (size_t)(end - p);
			if (len >= 8 && len < 128) {
				memcpy(out, p, len);
				out[len] = '\0';
				if (vault_invite_code_valid_chars(out)) return 0;
				out[0] = '\0';
			}
			return -1;
		}
		while (*p && *p != ';') p++;
	}
	return -1;
}

int vault_invite_peek_valid(vault_state *st, const char *code, char prefill_name[256], char prefill_email[256]) {
	if (prefill_name) prefill_name[0] = '\0';
	if (prefill_email) prefill_email[0] = '\0';
	if (!st || !st->db || !vault_invite_code_valid_chars(code)) return -1;

	int64_t now = (int64_t)time(NULL);
	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "SELECT prefill_name, prefill_email FROM hw_vault_invites "
	                  "WHERE code = ?1 AND uses < max_uses AND (expires_at = 0 OR expires_at > ?2)";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, code, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int64(stmt, 2, now);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const unsigned char *nm = st->sql.column_text(stmt, 0);
			const unsigned char *em = st->sql.column_text(stmt, 1);
			if (prefill_name && nm) snprintf(prefill_name, 256, "%s", (const char *)nm);
			if (prefill_email && em) snprintf(prefill_email, 256, "%s", (const char *)em);
			ok = 1;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	return ok ? 0 : -1;
}

int vault_invite_update_name(vault_state *st, const char *code, const char *name) {
	if (!st || !st->db || !vault_invite_code_valid_chars(code) || !name || !*name) return -1;
	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "UPDATE hw_vault_invites SET prefill_name = ?1 WHERE code = ?2 AND uses < max_uses";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, name, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, code, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) ok = 1;
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	return ok ? 0 : -1;
}

int vault_invite_consume_locked(vault_state *st, const char *code, char prefill_name[256]) {
	if (prefill_name) prefill_name[0] = '\0';
	if (!st || !st->db || !vault_invite_code_valid_chars(code)) return -1;
	int64_t now = (int64_t)time(NULL);
	if (prefill_name) {
		sqlite3_stmt *q = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "SELECT prefill_name FROM hw_vault_invites "
		                       "WHERE code = ?1 AND uses < max_uses AND (expires_at = 0 OR expires_at > ?2)",
		                       -1, &q, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(q, 1, code, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_int64(q, 2, now);
			if (st->sql.step(q) == HW_SQLITE_ROW) {
				const unsigned char *nm = st->sql.column_text(q, 0);
				if (nm) snprintf(prefill_name, 256, "%s", (const char *)nm);
			}
			st->sql.finalize(q);
		}
	}
	int consumed = 0;
	sqlite3_stmt *upd = NULL;
	const char *sql = "UPDATE hw_vault_invites SET uses = uses + 1 "
	                  "WHERE code = ?1 AND uses < max_uses AND (expires_at = 0 OR expires_at > ?2)";
	if (st->sql.prepare_v2(st->db, sql, -1, &upd, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(upd, 1, code, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int64(upd, 2, now);
		if (st->sql.step(upd) == HW_SQLITE_DONE && st->sql.changes(st->db) == 1) consumed = 1;
		st->sql.finalize(upd);
	}
	return consumed ? 0 : -1;
}

int vault_invite_handle_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!st || !req || !req->path || strncmp(req->path, "/invite/", 8) != 0) return 0;
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	const char *code = req->path + 8;
	char prefill_name[256] = {0};
	char prefill_email[256] = {0};
	int valid = (vault_invite_peek_valid(st, code, prefill_name, prefill_email) == 0);

	if (!valid) {
		vault_add_hdr(resp, "Cache-Control: private, no-store");
		return vault_resp_err(resp, 404, "This invite link is invalid, expired, or has already been used.") == 0 ? 1
		                                                                                                         : -1;
	}

	char origin[256];
	vault_req_origin(st, req, origin);
	int is_https = (strncmp(origin, "https://", 8) == 0);

	// Set the HttpOnly invite cookie and redirect straight into Bitwarden Web Vault's native
	// /#/signup screen so fonts, theme, layout, and WebCrypto are 100% genuine Bitwarden.
	char cookie_hdr[256];
	snprintf(cookie_hdr, sizeof(cookie_hdr),
	         "Set-Cookie: hw_vault_invite=%s; Path=/; HttpOnly; %sSameSite=Lax; Max-Age=3600", code,
	         is_https ? "Secure; " : "");
	vault_add_hdr(resp, cookie_hdr);

	char loc_hdr[512];
	if (prefill_email[0]) {
		snprintf(loc_hdr, sizeof(loc_hdr), "Location: /#/signup?email=%.255s", prefill_email);
	} else {
		snprintf(loc_hdr, sizeof(loc_hdr), "Location: /#/signup");
	}
	vault_add_hdr(resp, loc_hdr);
	vault_add_hdr(resp, "Cache-Control: private, no-store");
	resp->status = 302;
	memcpy(resp->content_type, "text/plain; charset=utf-8", sizeof("text/plain; charset=utf-8"));
	resp->body_len = 0;
	return 1;
}

int hw_vault_invite_cli(int argc, char **argv);

int hw_vault_invite_cli(int argc, char **argv) {
	const char *data_dir = "/var/lib/vaultwarden/data";
	const char *prefill_name = "";
	const char *prefill_email = "";
	const char *origin = "https://v.eli.gift";
	int max_uses = 1;
	int ttl_hours = 168; // 7 days default

	int i = 1;
	if (i < argc && argv[i][0] != '-') {
		data_dir = argv[i++];
	}
	for (; i < argc; i++) {
		if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
			prefill_name = argv[++i];
		} else if (strcmp(argv[i], "--email") == 0 && i + 1 < argc) {
			prefill_email = argv[++i];
		} else if (strcmp(argv[i], "--origin") == 0 && i + 1 < argc) {
			origin = argv[++i];
		} else if (strcmp(argv[i], "--uses") == 0 && i + 1 < argc) {
			max_uses = atoi(argv[++i]);
			if (max_uses < 1) max_uses = 1;
		} else if (strcmp(argv[i], "--ttl-hours") == 0 && i + 1 < argc) {
			ttl_hours = atoi(argv[++i]);
			if (ttl_hours < 0) ttl_hours = 0;
		} else {
			fprintf(stderr,
			        "usage: holywisp vault-invite [data_dir] [--name NAME] [--email EMAIL] [--uses N] [--ttl-hours H] "
			        "[--origin URL]\n");
			return 2;
		}
	}

	vault_state st;
	memset(&st, 0, sizeof(st));
	snprintf(st.data_dir, sizeof(st.data_dir), "%s", data_dir);
	snprintf(st.db_path, sizeof(st.db_path), "%s/db.sqlite3", st.data_dir);
	char err[256] = {0};
	if (vault_db_open(&st, err, sizeof(err)) != 0 || vault_db_init_schema(&st, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp vault-invite: %s\n", err[0] ? err : "failed to open vault database");
		vault_db_close(&st);
		return 1;
	}

	uint8_t rnd[18];
	if (vault_random_bytes(rnd, sizeof(rnd)) != 0) {
		fprintf(stderr, "holywisp vault-invite: random bytes failed\n");
		vault_db_close(&st);
		return 1;
	}
	char code[48] = {0};
	(void)vault_b64url_encode(rnd, sizeof(rnd), code, sizeof(code));
	char now_sql[32];
	vault_now_sqlite(now_sql);
	int64_t exp = ttl_hours > 0 ? ((int64_t)time(NULL) + (int64_t)ttl_hours * 3600) : 0;

	int saved = 0;
	sqlite3_stmt *stmt = NULL;
	const char *sql =
	    "INSERT INTO hw_vault_invites (code, prefill_name, prefill_email, max_uses, uses, expires_at, created_at) "
	    "VALUES (?1, ?2, ?3, ?4, 0, ?5, ?6)";
	if (st.sql.prepare_v2(st.db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st.sql.bind_text(stmt, 1, code, -1, HW_SQLITE_TRANSIENT);
		st.sql.bind_text(stmt, 2, prefill_name, -1, HW_SQLITE_TRANSIENT);
		st.sql.bind_text(stmt, 3, prefill_email, -1, HW_SQLITE_TRANSIENT);
		st.sql.bind_int(stmt, 4, max_uses);
		st.sql.bind_int64(stmt, 5, exp);
		st.sql.bind_text(stmt, 6, now_sql, -1, HW_SQLITE_TRANSIENT);
		if (st.sql.step(stmt) == HW_SQLITE_DONE) saved = 1;
		st.sql.finalize(stmt);
	}
	vault_db_close(&st);
	if (!saved) {
		fprintf(stderr, "holywisp vault-invite: failed to insert invite\n");
		return 1;
	}

	size_t olen = strlen(origin);
	while (olen > 0 && origin[olen - 1] == '/') olen--;
	printf("CODE=%s\nURL=%.*s/invite/%s\n", code, (int)olen, origin, code);
	return 0;
}

static int vault_handle_assetlinks(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	static const char k_base[] =
	    "[{\"relation\":[\"delegate_permission/common.handle_all_urls\","
	    "\"delegate_permission/common.get_login_creds\"],"
	    "\"target\":{\"namespace\":\"android_app\",\"package_name\":\"com.x8bit.bitwarden\","
	    "\"sha256_cert_fingerprints\":["
	    "\"24:E0:6C:04:C2:08:04:8F:19:F1:C9:93:B4:DD:A4:43:0E:A8:B0:6D:B8:37:5E:A0:E3:7B:83:46:96:B9:AC:3A\","
	    "\"DE:6E:C9:14:31:55:79:95:29:7B:F3:E6:5B:C8:03:49:BC:60:3A:04:70:81:60:61:8C:86:BC:99:94:17:1C:90\""
	    "]}},"
	    "{\"relation\":[\"delegate_permission/common.handle_all_urls\","
	    "\"delegate_permission/common.get_login_creds\"],"
	    "\"target\":{\"namespace\":\"android_app\",\"package_name\":\"com.x8bit.bitwarden.beta\","
	    "\"sha256_cert_fingerprints\":["
	    "\"24:E0:6C:04:C2:08:04:8F:19:F1:C9:93:B4:DD:A4:43:0E:A8:B0:6D:B8:37:5E:A0:E3:7B:83:46:96:B9:AC:3A\""
	    "]}},"
	    "{\"relation\":[\"delegate_permission/common.handle_all_urls\","
	    "\"delegate_permission/common.get_login_creds\"],"
	    "\"target\":{\"namespace\":\"android_app\",\"package_name\":\"com.x8bit.bitwarden.dev\","
	    "\"sha256_cert_fingerprints\":["
	    "\"24:E0:6C:04:C2:08:04:8F:19:F1:C9:93:B4:DD:A4:43:0E:A8:B0:6D:B8:37:5E:A0:E3:7B:83:46:96:B9:AC:3A\""
	    "]}}";
	static const char k_item_pfx[] = ",{\"relation\":[\"delegate_permission/common.handle_all_urls\","
	                                 "\"delegate_permission/common.get_login_creds\"],"
	                                 "\"target\":{\"namespace\":\"android_app\",\"package_name\":";
	static const char k_item_mid[] = ",\"sha256_cert_fingerprints\":[";
	static const char k_item_sfx[] = "]}}";

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, k_base, sizeof(k_base) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	if (st && st->android_assetlinks_extra[0]) {
		const char *p = st->android_assetlinks_extra;
		while (*p) {
			const char *comma = strchr(p, ',');
			size_t len = comma ? (size_t)(comma - p) : strlen(p);
			const char *bar = memchr(p, '|', len);
			if (bar && bar > p && (size_t)(bar - p) + 1 < len) {
				char pkg[128];
				char fp[128];
				size_t plen = (size_t)(bar - p);
				size_t flen = len - plen - 1;
				if (plen < sizeof(pkg) && flen < sizeof(fp)) {
					memcpy(pkg, p, plen);
					pkg[plen] = '\0';
					memcpy(fp, bar + 1, flen);
					fp[flen] = '\0';
					if (hw_buf_append(&b, k_item_pfx, sizeof(k_item_pfx) - 1) != 0 || vault_json_str(&b, pkg) != 0 ||
					    hw_buf_append(&b, k_item_mid, sizeof(k_item_mid) - 1) != 0 || vault_json_str(&b, fp) != 0 ||
					    hw_buf_append(&b, k_item_sfx, sizeof(k_item_sfx) - 1) != 0) {
						hw_buf_free(&b);
						return -1;
					}
				}
			}
			if (!comma) break;
			p = comma + 1;
		}
	}
	if (hw_buf_append_u8(&b, ']') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	vault_add_hdr(resp, "Cache-Control: public, max-age=3600");
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int vault_handle_app_id(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	char req_orig[256];
	vault_req_origin(st, req, req_orig);

	static const char k_head[] = "{\"trustedFacets\":[{\"version\":{\"major\":1,\"minor\":0},\"ids\":[";
	static const char k_std_ids[] = ",\"ios:bundle-id:com.8bit.bitwarden\","
	                                "\"android:apk-key-hash:dUGFzUzf3lmHSLBDBIv+WaFyZMI\","
	                                "\"android:apk-key-hash:JOBsBMIIBI8Z8cmTtN2kQw6osG24N16g43uDRpa5rDo\","
	                                "\"android:apk-key-hash:3m7JFDFVeZUpe_PmW8gDSbxgOgRwgWBhjIa8mZQXHJA\"";
	static const char k_tail[] = "]}]}";

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, k_head, sizeof(k_head) - 1) != 0 || vault_json_str(&b, req_orig) != 0 ||
	    hw_buf_append(&b, k_std_ids, sizeof(k_std_ids) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	if (st && st->extra_origins[0]) {
		const char *p = st->extra_origins;
		while (*p) {
			const char *comma = strchr(p, ',');
			size_t len = comma ? (size_t)(comma - p) : strlen(p);
			if (len > 0 && len < 256) {
				char extra_item[256];
				memcpy(extra_item, p, len);
				extra_item[len] = '\0';
				if (hw_buf_append_u8(&b, ',') != 0 || vault_json_str(&b, extra_item) != 0) {
					hw_buf_free(&b);
					return -1;
				}
			}
			if (!comma) break;
			p = comma + 1;
		}
	}
	if (hw_buf_append(&b, k_tail, sizeof(k_tail) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}

	resp->status = 200;
	memcpy(resp->content_type, "application/fido.trusted-apps+json", sizeof("application/fido.trusted-apps+json"));
	vault_add_hdr(resp, "Cache-Control: public, max-age=3600");
	int rc = hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int vault_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	if (strncmp(req->path, "/.well-known", 12) == 0 && (req->path[12] == '\0' || req->path[12] == '/')) {
		if (strcmp(req->path, "/.well-known/assetlinks.json") != 0) {
			return 0;
		}
		if (strcmp(req->method, "OPTIONS") != 0) {
			atomic_fetch_add(&st->requests, 1);
			vault_apply_std_headers(st, req, resp);
			return vault_handle_assetlinks(st, req, resp);
		}
	}

	if (strcmp(req->path, "/app-id.json") == 0 && strcmp(req->method, "OPTIONS") != 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		return vault_handle_app_id(st, req, resp);
	}

	if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/css/vaultwarden.css") == 0) {
		atomic_fetch_add(&st->requests, 1);
		return vault_handle_css(st, req, resp);
	}

	if (strncmp(req->path, "/invite/", 8) == 0) {
		atomic_fetch_add(&st->requests, 1);
		return vault_invite_handle_http(st, req, resp);
	}

	if (strcmp(req->method, "OPTIONS") == 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		vault_add_hdr(resp, "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, PATCH, OPTIONS");
		vault_add_hdr(resp, "Access-Control-Allow-Headers: Authorization, Content-Type, Bitwarden-Client-Name, "
		                    "Bitwarden-Client-Version, Device-Type, Auth-Email, Pragma, Cache-Control, "
		                    "X-Signalr-User-Agent, X-Requested-With, Accept");
		vault_add_hdr(resp, "Access-Control-Max-Age: 86400");
		resp->status = 204;
		return 1;
	}

	if (strncmp(req->path, "/icons/", 7) == 0) {
		atomic_fetch_add(&st->requests, 1);
		return vault_handle_icon(st, req, resp);
	}

	if (strcmp(req->path, "/notifications/hub/negotiate") == 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		return vault_handle_negotiate(req, resp);
	}

	int r = vault_handle_webauthn_http(st, req, resp);
	if (r != 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		return r;
	}

	r = vault_handle_org_http(st, req, resp);
	if (r != 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		return r;
	}

	r = vault_handle_auth_http(st, req, resp);
	if (r != 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		return r;
	}

	r = vault_handle_api_http(st, req, resp);
	if (r != 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		return r;
	}

	hw_log(HW_LOG_WARN, "vault", "unhandled %s %s", req->method, req->path);
	return 0;
}

// ---- WebSocket /notifications/hub handler -----------------------------------------------------

static int bytes_contain(const uint8_t *hay, size_t hay_len, const char *needle) {
	size_t nlen = strlen(needle);
	if (nlen == 0 || hay_len < nlen) return 0;
	for (size_t i = 0; i + nlen <= hay_len; i++) {
		if (memcmp(hay + i, needle, nlen) == 0) return 1;
	}
	return 0;
}

static int vault_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	vault_state *st = state;
	if (!st || !conn || !frame) return 0;
	if (!conn->path || strncmp(conn->path, "/notifications/hub", 18) != 0 ||
	    (conn->path[18] != '\0' && conn->path[18] != '/')) {
		if (frame->opcode == HW_APP_WS_OPEN) {
			if (conn->close) conn->close(conn, 1008, "Unsupported path");
			return 1;
		}
		return 0;
	}

	if (frame->opcode == HW_APP_WS_OPEN) {
		char token[4096];
		token[0] = '\0';
		if (conn->query && query_get_param(conn->query, "access_token", token, sizeof(token)) == 0 && token[0]) {
			// Got token from query string.
		} else if (conn->bearer_token && conn->bearer_token[0]) {
			snprintf(token, sizeof(token), "%s", conn->bearer_token);
		}
		vault_claims claims;
		memset(&claims, 0, sizeof(claims));
		if (!token[0] || vault_jwt_verify_token(st, token, &claims) != 0) {
			if (conn->close) conn->close(conn, 1008, "Unauthorized");
			return 1;
		}
		pthread_mutex_lock(&st->ws_mu);
		vault_ws_peer *slot = NULL;
		size_t user_peers = 0;
		for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
			if (st->ws_peers[i].active) {
				if (strcmp(st->ws_peers[i].user_uuid, claims.user_uuid) == 0) user_peers++;
			} else if (!slot) {
				slot = &st->ws_peers[i];
			}
		}
		if (user_peers >= 16) slot = NULL;
		if (slot) {
			memset(slot, 0, sizeof(*slot));
			slot->active = 1;
			slot->conn_id = conn->conn_id;
			snprintf(slot->user_uuid, sizeof(slot->user_uuid), "%s", claims.user_uuid);
			snprintf(slot->device_uuid, sizeof(slot->device_uuid), "%s", claims.device_uuid);
			snprintf(slot->sstamp, sizeof(slot->sstamp), "%s", claims.sstamp);
			slot->exp = claims.exp;
			slot->handshake_done = 0;
			slot->is_msgpack = 0;
			slot->conn = conn;
		}
		pthread_mutex_unlock(&st->ws_mu);
		if (!slot && conn->close) conn->close(conn, 1013, "Try Again Later");
		return 1;
	}

	if (frame->opcode == HW_APP_WS_TEXT || frame->opcode == HW_APP_WS_BINARY) {
		int send_ack = 0;
		int send_pong_mp = 0;
		int send_pong_json = 0;
		int close_expired = 0;
		int64_t now = (int64_t)time(NULL);
		pthread_mutex_lock(&st->ws_mu);
		vault_ws_peer *peer = NULL;
		for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
			if (st->ws_peers[i].active && st->ws_peers[i].conn_id == conn->conn_id) {
				peer = &st->ws_peers[i];
				break;
			}
		}
		if (peer && peer->exp > 0 && peer->exp < now) {
			memset(peer, 0, sizeof(*peer));
			close_expired = 1;
		} else if (peer && !peer->handshake_done) {
			if (frame->data && frame->len > 0) {
				const uint8_t *sep = memchr(frame->data, 0x1e, frame->len);
				if (sep) {
					size_t hlen = (size_t)(sep - frame->data);
					if (bytes_contain(frame->data, hlen, "\"protocol\"")) {
						if (bytes_contain(frame->data, hlen, "\"messagepack\"")) {
							peer->is_msgpack = 1;
							peer->handshake_done = 1;
							send_ack = 1;
						} else if (bytes_contain(frame->data, hlen, "\"json\"")) {
							peer->is_msgpack = 0;
							peer->handshake_done = 1;
							send_ack = 1;
						}
					}
				}
			}
		} else if (peer && peer->handshake_done && frame->data && frame->len > 0) {
			if (frame->len == 3 && frame->data[0] == 0x02u && frame->data[1] == 0x91u && frame->data[2] == 0x06u) {
				send_pong_mp = 1;
			} else if (memchr(frame->data, 0x1e, frame->len) != NULL &&
			           (bytes_contain(frame->data, frame->len, "\"type\":6") ||
			            bytes_contain(frame->data, frame->len, "\"type\": 6"))) {
				send_pong_json = 1;
			}
		}
		pthread_mutex_unlock(&st->ws_mu);
		if (close_expired) {
			if (conn->close) conn->close(conn, 1008, "Token expired");
		} else if (send_ack && conn->send) {
			static const uint8_t ack[3] = {0x7bu, 0x7du, 0x1eu};
			(void)conn->send(conn, HW_APP_WS_TEXT, ack, sizeof(ack));
		} else if (send_pong_mp && conn->send) {
			static const uint8_t mp_pong[3] = {0x02u, 0x91u, 0x06u};
			(void)conn->send(conn, HW_APP_WS_BINARY, mp_pong, sizeof(mp_pong));
		} else if (send_pong_json && conn->send) {
			static const uint8_t json_pong[] = "{\"type\":6}\x1e";
			(void)conn->send(conn, HW_APP_WS_TEXT, json_pong, sizeof(json_pong) - 1);
		}
		return 1;
	}

	if (frame->opcode == HW_APP_WS_CLOSE) {
		pthread_mutex_lock(&st->ws_mu);
		for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
			if (st->ws_peers[i].active && st->ws_peers[i].conn_id == conn->conn_id) {
				memset(&st->ws_peers[i], 0, sizeof(st->ws_peers[i]));
				break;
			}
		}
		pthread_mutex_unlock(&st->ws_mu);
		return 1;
	}

	return 1;
}

// ---- Module export ----------------------------------------------------------------------------

static const hw_app_module g_vault_mod = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "vault",
    .default_mounts = {"/identity", "/api", "/notifications", "/alive", "/sends", "/css/vaultwarden.css", "/icons",
                       "/attachments", "/invite", "/.well-known", "/app-id.json"},
    .default_mount_count = 11,
    .init = vault_init,
    .on_http = vault_on_http,
    .on_ws = vault_on_ws,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = vault_destroy,
};

const hw_app_module *hw_app_vault_v1(void) {
	return &g_vault_mod;
}
