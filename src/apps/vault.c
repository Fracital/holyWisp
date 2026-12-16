/*
 * apps/vault.c - Native C11 Bitwarden / Vaultwarden 1.37.1 compatible server (`use vault <data_dir>;`).
 *
 * Provides HTTP routing, CORS preflight, SignalR /notifications/hub negotiate and WebSocket
 * MessagePack push notifications, and wires vault_db / vault_auth / vault_api into holyWisp's
 * first-party app module ABI.
 */
#include "holywisp/log.h"

#include "vault_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <sys/stat.h>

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

void vault_req_origin(const vault_state *st, const hw_app_http_req *req, char out[256]) {
	if (!out) return;
	if (st && st->domain_origin[0]) {
		size_t n = strlen(st->domain_origin);
		while (n > 0 && st->domain_origin[n - 1] == '/') n--;
		if (n >= 256) n = 255;
		memcpy(out, st->domain_origin, n);
		out[n] = '\0';
		return;
	}
	const char *host = vault_req_hdr(req, "Host");
	if ((!host || !*host) && req && req->host && req->host[0]) host = req->host;
	if (!host || !*host) host = "localhost";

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
	snprintf(out, 256, "%s://%.240s", proto, host);
}

int vault_resp_json(hw_app_http_resp *resp, int status, const char *json, size_t len) {
	if (!resp) return -1;
	resp->status = status;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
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

static void vault_apply_std_headers(const vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	const char *origin = vault_req_hdr(req, "Origin");
	if (origin && *origin) {
		char hdr[HW_APP_MAX_HDR_LINE];
		snprintf(hdr, sizeof(hdr), "Access-Control-Allow-Origin: %.960s", origin);
		vault_add_hdr(resp, hdr);
		int allow_creds = 0;
		if (st && st->domain_origin[0] && strcasecmp(origin, st->domain_origin) == 0) {
			allow_creds = 1;
		} else if (strncmp(origin, "chrome-extension://", 19) == 0 || strncmp(origin, "moz-extension://", 16) == 0) {
			allow_creds = 1;
		}
		if (allow_creds) {
			vault_add_hdr(resp, "Access-Control-Allow-Credentials: true");
		}
		vault_add_hdr(resp, "Vary: Origin");
	} else {
		vault_add_hdr(resp, "Access-Control-Allow-Origin: *");
	}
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

void vault_ws_notify_user(vault_state *st, const char *user_uuid, const char *device_uuid, int update_type,
                          const char *entity_id) {
	if (!st || !user_uuid || !*user_uuid) return;

	// SignalR MessagePack Invocation:
	// [1, {}, nil, "ReceiveMessage", [{"ContextId": device_uuid, "Type": update_type,
	//   "Payload": {"Id": entity_id, "UserId": user_uuid}}]]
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
	ok = ok && (hw_buf_append_u8(&mp, 0x82u) == 0); // map(2)
	ok = ok && (mp_write_str(&mp, "Id") == 0);
	ok = ok && (mp_write_str(&mp, entity_id) == 0);
	ok = ok && (mp_write_str(&mp, "UserId") == 0);
	ok = ok && (mp_write_str(&mp, user_uuid) == 0);
	if (!ok) {
		hw_buf_free(&mp);
		return;
	}

	hw_buf frame;
	hw_buf_init(&frame);
	if (mp_write_varint(&frame, hw_buf_avail(&mp)) != 0 ||
	    hw_buf_append(&frame, hw_buf_head(&mp), hw_buf_avail(&mp)) != 0) {
		hw_buf_free(&mp);
		hw_buf_free(&frame);
		return;
	}
	hw_buf_free(&mp);

	const uint8_t *fdata = hw_buf_head(&frame);
	size_t flen = hw_buf_avail(&frame);

	pthread_mutex_lock(&st->ws_mu);
	for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
		vault_ws_peer *p = &st->ws_peers[i];
		if (!p->active || !p->handshake_done || !p->conn || !p->conn->send) continue;
		if (strcmp(p->user_uuid, user_uuid) != 0) continue;
		(void)p->conn->send(p->conn, HW_APP_WS_BINARY, fdata, flen);
	}
	pthread_mutex_unlock(&st->ws_mu);

	hw_buf_free(&frame);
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

static int env_truthy(const char *val) {
	if (!val || !*val) return 0;
	return strcmp(val, "1") == 0 || strcasecmp(val, "true") == 0 || strcasecmp(val, "yes") == 0;
}

static void *vault_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	vault_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->db_mu, NULL);
	pthread_mutex_init(&st->jwt_mu, NULL);
	{
		pthread_mutexattr_t ws_attr;
		pthread_mutexattr_init(&ws_attr);
		pthread_mutexattr_settype(&ws_attr, PTHREAD_MUTEX_RECURSIVE);
		pthread_mutex_init(&st->ws_mu, &ws_attr);
		pthread_mutexattr_destroy(&ws_attr);
	}
	st->started_sec = (int64_t)time(NULL);

	const char *dir = NULL;
	char dir_buf[512] = {0};
	int reg_override = -1; // -1 = inherit env, 0 = allow_register, 1 = no_register

	if (host && host->arg && host->arg[0]) {
		char arg_copy[512];
		snprintf(arg_copy, sizeof(arg_copy), "%s", host->arg);
		char *saveptr = NULL;
		for (char *tok = strtok_r(arg_copy, " \t", &saveptr); tok; tok = strtok_r(NULL, " \t", &saveptr)) {
			if (strcmp(tok, "no_register") == 0 || strcmp(tok, "disable_registration") == 0) {
				reg_override = 1;
			} else if (strcmp(tok, "allow_register") == 0 || strcmp(tok, "enable_registration") == 0) {
				reg_override = 0;
			} else if (strncmp(tok, "namespace=", 10) == 0) {
				snprintf(st->account_namespace, sizeof(st->account_namespace), "%s", tok + 10);
			} else if (strncmp(tok, "domain=", 7) == 0) {
				size_t n = strlen(tok + 7);
				while (n > 0 && tok[7 + n - 1] == '/') n--;
				if (n >= sizeof(st->domain_origin)) n = sizeof(st->domain_origin) - 1;
				memcpy(st->domain_origin, tok + 7, n);
				st->domain_origin[n] = '\0';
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

	if (vault_db_open(st, err, err_cap) != 0) goto fail;
	if (vault_db_init_schema(st, err, err_cap) != 0) goto fail;
	if (vault_rsa_load_or_create(st, err, err_cap) != 0) goto fail;
	return st;

fail:
	vault_rsa_free(st);
	vault_db_close(st);
	pthread_mutex_destroy(&st->ws_mu);
	pthread_mutex_destroy(&st->jwt_mu);
	pthread_mutex_destroy(&st->db_mu);
	free(st);
	return NULL;
}

static void vault_destroy(void *state) {
	vault_state *st = state;
	if (!st) return;
	vault_rsa_free(st);
	vault_db_close(st);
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

// Serves the Vaultwarden Web Vault compatibility stylesheet so SSO/passkey/unsupported
// elements (and the signup link when registration is disabled) are hidden cleanly and the
// hidden .vw-email-sso input does not overlap "Remember email" or trigger autofocus loops.
static int vault_handle_css(const vault_state *st, hw_app_http_resp *resp) {
	static const char k_base_css[] = ".vw-hide,head,"
	                                 "bit-nav-item[route=\"settings/subscription\"],"
	                                 "a[href$=\"/settings/sponsored-families\"],"
	                                 ".vw-email-sso,.vw-sso-login,.vw-passkey-login,.vw-or-text,.vw-other-login,"
	                                 "app-user-layout app-password-settings app-webauthn-login-settings,"
	                                 "bit-nav-item[route=\"settings/two-factor\"],a[href$=\"/settings/two-factor\"],"
	                                 "app-organization-plans>form>bit-section:nth-child(2),"
	                                 "app-security>app-two-factor-setup>form,"
	                                 "app-user-layout app-danger-zone button:nth-child(1),"
	                                 "bit-nav-logo bit-nav-item .bwi-shield,"
	                                 ".providers-2fa-1,.providers-2fa-3,.providers-2fa-7,"
	                                 "bit-nav-item[route=\"settings/emergency-access\"]"
	                                 "{display:none !important;}\n"
	                                 "bit-nav-logo bit-nav-item a:before{"
	                                 "content:\"\";background-image:url(\"../images/icon-white.svg\");"
	                                 "background-repeat:no-repeat;background-position:center center;"
	                                 "height:32px;display:block;}\n";
	static const char k_noreg_css[] = "app-root a[routerlink=\"/signup\"],.vw-signup-link{display:none !important;}\n";

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, k_base_css, sizeof(k_base_css) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	if (st->disable_registration && hw_buf_append(&b, k_noreg_css, sizeof(k_noreg_css) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "text/css; charset=utf-8");
	vault_add_hdr(resp, "Cache-Control: public, max-age=300");
	int rc = hw_app_http_resp_set_body(resp, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int vault_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/css/vaultwarden.css") == 0) {
		atomic_fetch_add(&st->requests, 1);
		return vault_handle_css(st, resp);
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

	if (strcmp(req->path, "/notifications/hub/negotiate") == 0) {
		atomic_fetch_add(&st->requests, 1);
		vault_apply_std_headers(st, req, resp);
		return vault_handle_negotiate(req, resp);
	}

	int r = vault_handle_auth_http(st, req, resp);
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

	hw_log(HW_LOG_WARN, "vault: unhandled %s %s", req->method, req->path);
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
	if (!conn->path || strncmp(conn->path, "/notifications/hub", 18) != 0) return 0;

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
			slot->handshake_done = 0;
			slot->conn = conn;
		}
		pthread_mutex_unlock(&st->ws_mu);
		if (!slot && conn->close) conn->close(conn, 1013, "Try Again Later");
		return 1;
	}

	if (frame->opcode == HW_APP_WS_TEXT || frame->opcode == HW_APP_WS_BINARY) {
		int send_ack = 0;
		int send_pong = 0;
		pthread_mutex_lock(&st->ws_mu);
		vault_ws_peer *peer = NULL;
		for (size_t i = 0; i < VAULT_MAX_WS_PEERS; i++) {
			if (st->ws_peers[i].active && st->ws_peers[i].conn_id == conn->conn_id) {
				peer = &st->ws_peers[i];
				break;
			}
		}
		if (peer && !peer->handshake_done) {
			if (frame->data && frame->len > 0 && frame->data[frame->len - 1] == 0x1eu &&
			    bytes_contain(frame->data, frame->len, "\"protocol\"")) {
				peer->handshake_done = 1;
				send_ack = 1;
			}
		} else if (peer && peer->handshake_done) {
			// Echo SignalR MessagePack ping [6] (len=2, 0x91, 0x06) to keep connection alive.
			if (frame->data && frame->len == 3 && frame->data[0] == 0x02u && frame->data[1] == 0x91u &&
			    frame->data[2] == 0x06u) {
				send_pong = 1;
			}
		}
		pthread_mutex_unlock(&st->ws_mu);
		if (send_ack && conn->send) {
			static const uint8_t ack[3] = {0x7bu, 0x7du, 0x1eu};
			(void)conn->send(conn, HW_APP_WS_BINARY, ack, sizeof(ack));
		} else if (send_pong && conn->send) {
			(void)conn->send(conn, HW_APP_WS_BINARY, frame->data, frame->len);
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
    .default_mounts = {"/identity", "/api", "/notifications", "/alive", "/sends", "/css/vaultwarden.css"},
    .default_mount_count = 6,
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
