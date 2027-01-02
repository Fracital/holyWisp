/*
 * apps/vault_api.c - Bitwarden / Vaultwarden 1.37.1 vault API endpoints:
 *   - GET  /alive, /api/now
 *   - GET  /api/sync (?excludeDomains=true)
 *   - CRUD /api/ciphers, /api/ciphers/create, /api/ciphers/{id}, /api/ciphers/{id}/details,
 *          /api/ciphers/{id}/delete, /api/ciphers/{id}/restore, /api/ciphers/import
 *   - CRUD /api/folders, /api/folders/{id}, /api/folders/{id}/delete
 *   - CRUD /api/sends, /api/sends/{id}, POST /api/sends/access/{accessId}
 */
#include "vault_internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

// ---- Small local helpers ----------------------------------------------------------------------

static int buf_append_lit(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static const char *col_text_or_null(vault_state *st, sqlite3_stmt *stmt, int col) {
	if (st->sql.column_type(stmt, col) == HW_SQLITE_NULL) return NULL;
	return (const char *)st->sql.column_text(stmt, col);
}

static int valid_id_segment(const char *s, size_t len) {
	if (!s || len == 0 || len >= 64) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!isalnum(c) && c != '-' && c != '_') return 0;
	}
	return 1;
}

static void iso8601_to_sqlite(const char *iso, char out[32]) {
	out[0] = '\0';
	if (!iso || !*iso) return;
	size_t o = 0;
	for (const char *p = iso; *p && o + 1 < 32; p++) {
		if (*p == 'T' || *p == 't') {
			out[o++] = ' ';
		} else if (*p == 'Z' || *p == 'z' || *p == '+') {
			break;
		} else {
			out[o++] = *p;
		}
	}
	out[o] = '\0';
}

static int query_has_true(const char *query, const char *key) {
	if (!query || !key) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		if (*p == '?') p++;
		const char *amp = strchr(p, '&');
		const char *end = amp ? amp : p + strlen(p);
		const char *eq = strchr(p, '=');
		if (eq && eq < end && (size_t)(eq - p) == klen && strncasecmp(p, key, klen) == 0) {
			size_t vlen = (size_t)(end - (eq + 1));
			if ((vlen == 4 && strncasecmp(eq + 1, "true", 4) == 0) || (vlen == 1 && eq[1] == '1')) return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static const int8_t VAULT_API_HEX_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int query_get_param_api(const char *query, const char *key, char *out, size_t out_cap) {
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
					int hi = VAULT_API_HEX_VAL[(unsigned char)v[1]];
					int lo = VAULT_API_HEX_VAL[(unsigned char)v[2]];
					if ((hi | lo) >= 0) {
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

static size_t fmt_u64_str(char out[24], uint64_t uv) {
	char tmp[24];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (uv % 10u));
		uv /= 10u;
	} while (uv != 0);
	for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1u - i];
	out[n] = '\0';
	return n;
}

static int fmt_path2(char *out, size_t cap, const char *a, const char *b) {
	size_t alen = strlen(a);
	size_t blen = strlen(b);
	if (alen + 1u + blen + 1u > cap) return -1;
	memcpy(out, a, alen);
	out[alen] = '/';
	memcpy(out + alen + 1u, b, blen);
	out[alen + 1u + blen] = '\0';
	return (int)(alen + 1u + blen);
}

static int fmt_path3(char *out, size_t cap, const char *a, const char *b, const char *c) {
	size_t alen = strlen(a);
	size_t blen = strlen(b);
	size_t clen = strlen(c);
	if (alen + 1u + blen + 1u + clen + 1u > cap) return -1;
	size_t pos = 0;
	memcpy(out + pos, a, alen);
	pos += alen;
	out[pos++] = '/';
	memcpy(out + pos, b, blen);
	pos += blen;
	out[pos++] = '/';
	memcpy(out + pos, c, clen);
	pos += clen;
	out[pos] = '\0';
	return (int)pos;
}

static int fmt_scoped_url(char *out, size_t cap, const char *origin, const char *scope, size_t scope_len,
                          const char *a, const char *b) {
	size_t olen = (origin && origin[0]) ? strlen(origin) : 0;
	size_t alen = strlen(a);
	size_t blen = strlen(b);
	if (olen + scope_len + alen + 1u + blen + 1u > cap) return -1;
	size_t pos = 0;
	if (olen > 0) {
		memcpy(out + pos, origin, olen);
		pos += olen;
	}
	memcpy(out + pos, scope, scope_len);
	pos += scope_len;
	memcpy(out + pos, a, alen);
	pos += alen;
	out[pos++] = '/';
	memcpy(out + pos, b, blen);
	pos += blen;
	out[pos] = '\0';
	return (int)pos;
}

static void format_size_name(int64_t bytes, char out[32]) {
	if (bytes < 0) bytes = 0;
	if (bytes < 1024) {
		size_t n = fmt_u64_str(out, (uint64_t)bytes);
		memcpy(out + n, " Bytes", 7);
	} else if (bytes < 1024LL * 1024LL) {
		snprintf(out, 32, "%.2f KB", (double)bytes / 1024.0);
	} else if (bytes < 1024LL * 1024LL * 1024LL) {
		snprintf(out, 32, "%.2f MB", (double)bytes / (1024.0 * 1024.0));
	} else {
		snprintf(out, 32, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
	}
}

static int random_hex32(char out[33]) {
	uint8_t raw[16];
	if (vault_random_bytes(raw, sizeof(raw)) != 0) return -1;
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < 16; i++) {
		out[i * 2] = hex[(raw[i] >> 4) & 0x0fu];
		out[i * 2 + 1] = hex[raw[i] & 0x0fu];
	}
	out[32] = '\0';
	return 0;
}

static int ensure_dir(const char *path) {
	if (mkdir(path, 0750) != 0 && errno != EEXIST) return -1;
	return 0;
}

static const uint8_t *find_bytes(const uint8_t *hay, size_t hay_len, const uint8_t *needle, size_t needle_len) {
	if (!hay || !needle || needle_len == 0 || hay_len < needle_len) return NULL;
	const uint8_t *p = hay;
	const uint8_t *limit = hay + (hay_len - needle_len) + 1;
	while (p < limit) {
		const uint8_t *hit = memchr(p, needle[0], (size_t)(limit - p));
		if (!hit) return NULL;
		if (needle_len == 1 || memcmp(hit + 1, needle + 1, needle_len - 1) == 0) return hit;
		p = hit + 1;
	}
	return NULL;
}

static int hdr_contains_ci(const char *hdr, size_t hdr_len, const char *needle) {
	size_t nlen = strlen(needle);
	if (nlen == 0 || hdr_len < nlen) return 0;
	unsigned char f0 = (unsigned char)needle[0];
	unsigned char fl = (f0 >= 'A' && f0 <= 'Z') ? (unsigned char)(f0 + 32) : f0;
	for (size_t i = 0; i + nlen <= hdr_len; i++) {
		unsigned char c = (unsigned char)hdr[i];
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
		if (c == fl && strncasecmp(hdr + i, needle, nlen) == 0) return 1;
	}
	return 0;
}

// Extract multipart/form-data `data` part (or raw body fallback when not multipart).
static int parse_upload_body(const hw_app_http_req *req, const uint8_t **data_out, size_t *len_out) {
	*data_out = NULL;
	*len_out = 0;
	if (!req) return -1;

	const char *ct = vault_req_hdr(req, "Content-Type");
	if (!ct || !hdr_contains_ci(ct, strlen(ct), "multipart/form-data")) {
		*data_out = req->body;
		*len_out = req->body_len;
		return 0;
	}
	if (!req->body || req->body_len == 0) return -1;

	// Find boundary=... in Content-Type
	const char *bpos = NULL;
	size_t ct_len = strlen(ct);
	for (size_t i = 0; i + 9 <= ct_len; i++) {
		unsigned char c = (unsigned char)ct[i];
		if ((c == 'b' || c == 'B') && strncasecmp(ct + i, "boundary=", 9) == 0) {
			bpos = ct + i + 9;
			break;
		}
	}
	if (!bpos || !*bpos) return -1;

	char boundary[128];
	size_t blen = 0;
	if (*bpos == '"') {
		bpos++;
		while (*bpos && *bpos != '"' && blen + 1 < sizeof(boundary)) {
			boundary[blen++] = *bpos++;
		}
	} else {
		while (*bpos && *bpos != ';' && !isspace((unsigned char)*bpos) && blen + 1 < sizeof(boundary)) {
			boundary[blen++] = *bpos++;
		}
	}
	boundary[blen] = '\0';
	if (blen == 0) return -1;

	char delim[132];
	if (blen + 3 > sizeof(delim)) return -1;
	delim[0] = '-';
	delim[1] = '-';
	memcpy(delim + 2, boundary, blen + 1);
	size_t dlen = blen + 2;

	const uint8_t *cur = req->body;
	const uint8_t *end = req->body + req->body_len;

	while (cur < end) {
		const uint8_t *hit = find_bytes(cur, (size_t)(end - cur), (const uint8_t *)delim, dlen);
		if (!hit) break;
		const uint8_t *after = hit + dlen;
		if (after + 2 <= end && after[0] == '-' && after[1] == '-') break;
		if (after + 2 <= end && after[0] == '\r' && after[1] == '\n') {
			after += 2;
		} else if (after + 1 <= end && after[0] == '\n') {
			after += 1;
		} else {
			cur = after;
			continue;
		}

		// Find header/body boundary (\r\n\r\n or \n\n)
		const uint8_t *sep = find_bytes(after, (size_t)(end - after), (const uint8_t *)"\r\n\r\n", 4);
		size_t sep_len = 4;
		if (!sep) {
			sep = find_bytes(after, (size_t)(end - after), (const uint8_t *)"\n\n", 2);
			sep_len = 2;
		}
		if (!sep) break;

		const char *part_hdr = (const char *)after;
		size_t part_hdr_len = (size_t)(sep - after);
		const uint8_t *part_body = sep + sep_len;

		const uint8_t *next_delim = find_bytes(part_body, (size_t)(end - part_body), (const uint8_t *)delim, dlen);
		if (!next_delim) break;

		const uint8_t *part_end = next_delim;
		if (part_end >= part_body + 2 && part_end[-2] == '\r' && part_end[-1] == '\n') {
			part_end -= 2;
		} else if (part_end >= part_body + 1 && part_end[-1] == '\n') {
			part_end -= 1;
		}

		if (hdr_contains_ci(part_hdr, part_hdr_len, "name=\"data\"") ||
		    hdr_contains_ci(part_hdr, part_hdr_len, "name=data")) {
			*data_out = part_body;
			*len_out = (size_t)(part_end - part_body);
			return 0;
		}
		cur = next_delim;
	}
	return -1;
}

static int write_binary_file(const char *base_dir, const char *sub_id, const char *file_id, const uint8_t *data,
                             size_t len) {
	if (ensure_dir(base_dir) != 0) return -1;
	char sub_dir[800];
	int sn = fmt_path2(sub_dir, sizeof(sub_dir), base_dir, sub_id);
	if (sn < 0) return -1;
	if (ensure_dir(sub_dir) != 0) return -1;

	char fpath[1024];
	int fn = fmt_path2(fpath, sizeof(fpath), sub_dir, file_id);
	if (fn < 0) return -1;

	int fd = open(fpath, O_WRONLY | O_CREAT | O_TRUNC, 0640);
	if (fd < 0) return -1;

	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		off += (size_t)w;
	}
	if (close(fd) != 0) return -1;
	return 0;
}

static int read_binary_file_resp(const char *fpath, hw_app_http_resp *resp) {
	int fd = open(fpath, O_RDONLY);
	if (fd < 0) {
		if (errno == ENOENT) {
			return vault_resp_err(resp, 404, "File not found") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 500, "Failed to open file") == 0 ? 1 : -1;
	}
	struct stat sb;
	if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 || sb.st_size > 512LL * 1024LL * 1024LL) {
		close(fd);
		return vault_resp_err(resp, 404, "File not found") == 0 ? 1 : -1;
	}
	size_t fsize = (size_t)sb.st_size;
	uint8_t *buf = fsize > 0 ? malloc(fsize) : NULL;
	if (fsize > 0 && !buf) {
		close(fd);
		return -1;
	}
	size_t off = 0;
	while (off < fsize) {
		ssize_t r = read(fd, buf + off, fsize - off);
		if (r < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return vault_resp_err(resp, 500, "Failed to read file") == 0 ? 1 : -1;
		}
		if (r == 0) break;
		off += (size_t)r;
	}
	close(fd);

	resp->status = 200;
	memcpy(resp->content_type, "application/octet-stream", 25);
	int rc = 0;
	if (off > 0) {
		rc = hw_app_http_resp_set_body(resp, buf, off);
	} else {
		resp->body_len = 0;
	}
	free(buf);
	return rc == 0 ? 1 : -1;
}

static void unlink_cipher_attachments_locked(vault_state *st, const char *cipher_id) {
	if (!valid_id_segment(cipher_id, strlen(cipher_id))) return;
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT id FROM attachments WHERE cipher_uuid = ?1", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *aid = col_text_or_null(st, stmt, 0);
			if (aid && valid_id_segment(aid, strlen(aid))) {
				char fpath[900];
				if (fmt_path3(fpath, sizeof(fpath), st->attachments_dir, cipher_id, aid) > 0) (void)unlink(fpath);
			}
		}
		st->sql.finalize(stmt);
	}
	char dir_path[800];
	if (fmt_path2(dir_path, sizeof(dir_path), st->attachments_dir, cipher_id) > 0) (void)rmdir(dir_path);
}

static void unlink_send_file(const vault_state *st, const char *send_id, const char *data_json) {
	if (!send_id || !valid_id_segment(send_id, strlen(send_id)) || !data_json || !*data_json) return;
	char fid[64] = "";
	if (vault_json_get_str(data_json, strlen(data_json), "id", fid, sizeof(fid)) == 0 &&
	    valid_id_segment(fid, strlen(fid))) {
		char dir_path[800];
		if (fmt_path3(dir_path, sizeof(dir_path), st->data_dir, "sends", send_id) > 0) {
			char fpath[900];
			if (fmt_path2(fpath, sizeof(fpath), dir_path, fid) > 0) (void)unlink(fpath);
			(void)rmdir(dir_path);
		}
	}
}

static int build_attachment_json(const vault_state *st, hw_buf *out, const char *cid, const char *aid,
                                 const char *file_name, int64_t file_size, const char *akey) {
	char url[512];
	if (fmt_scoped_url(url, sizeof(url), st ? st->domain_origin : NULL, "/attachments/", 13u, cid, aid) < 0) {
		url[0] = '\0';
	}
	char size_str[32];
	{
		uint64_t uv = (uint64_t)(file_size >= 0 ? file_size : 0);
		char tmp[24];
		size_t n = 0;
		do {
			tmp[n++] = (char)('0' + (uv % 10u));
			uv /= 10u;
		} while (uv != 0);
		for (size_t i = 0; i < n; i++) size_str[i] = tmp[n - 1u - i];
		size_str[n] = '\0';
	}
	char size_name[32];
	format_size_name(file_size, size_name);

	if (buf_append_lit(out, "{") != 0) return -1;
	if (vault_json_kv_str(out, "id", aid ? aid : "", 0) != 0) return -1;
	if (vault_json_kv_str(out, "url", url, 1) != 0) return -1;
	if (vault_json_kv_str(out, "fileName", file_name ? file_name : "", 1) != 0) return -1;
	if (vault_json_kv_str(out, "size", size_str, 1) != 0) return -1;
	if (vault_json_kv_str(out, "sizeName", size_name, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "key", (akey && *akey) ? akey : NULL, 1) != 0) return -1;
	if (vault_json_kv_str(out, "object", "attachment", 1) != 0) return -1;
	return buf_append_lit(out, "}");
}

// Convert UUID string ("xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx") -> 22-char base64url accessId.
static int uuid_to_access_id(const char *uuid, char out[32]) {
	if (!uuid) return -1;
	uint8_t raw[16];
	size_t ri = 0;
	int hi = -1;
	for (const char *p = uuid; *p && ri < 16; p++) {
		if (*p == '-') continue;
		int v = VAULT_API_HEX_VAL[(unsigned char)*p];
		if (v < 0) return -1;
		if (hi < 0) {
			hi = v;
		} else {
			raw[ri++] = (uint8_t)((hi << 4) | v);
			hi = -1;
		}
	}
	if (ri != 16 || hi >= 0) return -1;
	return vault_b64url_encode(raw, 16, out, 32) > 0 ? 0 : -1;
}

// Convert 22-char base64url accessId -> UUID string ("xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx").
static int access_id_to_uuid(const char *access_id, char out[37]) {
	if (!access_id || !*access_id) return -1;
	uint8_t raw[24];
	size_t raw_len = 0;
	if (vault_b64url_decode(access_id, strlen(access_id), raw, sizeof(raw), &raw_len) != 0 || raw_len != 16) {
		return -1;
	}
	static const char hex[] = "0123456789abcdef";
	size_t j = 0;
	for (size_t i = 0; i < 16; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10) out[j++] = '-';
		out[j++] = hex[raw[i] >> 4];
		out[j++] = hex[raw[i] & 0x0fu];
	}
	out[36] = '\0';
	return 0;
}

static void touch_user_updated_locked(vault_state *st, const char *user_uuid, const char *now_sql) {
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "UPDATE users SET updated_at = ?1 WHERE uuid = ?2", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);
		(void)st->sql.step(stmt);
		st->sql.finalize(stmt);
	}
}

// ---- Minimal JSON array element iterator (for /api/ciphers/import) ----------------------------

static const char *skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

// Advance `*pos` past one JSON value (object, array, string, primitive) and return its [elem_start, elem_end).
static int json_array_next(const char **pos, const char *end, const char **elem_start, size_t *elem_len) {
	const char *p = skip_ws(*pos, end);
	if (p >= end || *p == ']') return 0;
	if (*p == ',') p = skip_ws(p + 1, end);
	if (p >= end || *p == ']') return 0;

	const char *start = p;
	int depth = 0;
	int in_str = 0;
	while (p < end) {
		char c = *p;
		if (in_str) {
			if (c == '\\' && p + 1 < end) {
				p += 2;
				continue;
			}
			if (c == '"') in_str = 0;
			p++;
			continue;
		}
		if (c == '"') {
			in_str = 1;
			p++;
			continue;
		}
		if (c == '{' || c == '[') {
			depth++;
			p++;
			continue;
		}
		if (c == '}' || c == ']') {
			if (depth == 0) break;
			depth--;
			p++;
			if (depth == 0) break;
			continue;
		}
		if (depth == 0 && (c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n')) break;
		p++;
	}
	*elem_start = start;
	*elem_len = (size_t)(p - start);
	*pos = p;
	return *elem_len > 0 ? 1 : 0;
}

// ---- Cipher JSON serializer -------------------------------------------------------------------

#define CIPHER_SELECT_COLS_ARCHIVES                                                                     \
	"SELECT c.uuid, c.created_at, c.updated_at, c.user_uuid, c.organization_uuid, "                     \
	"c.atype, c.name, c.notes, c.fields, c.data, c.password_history, c.deleted_at, c.reprompt, c.key, " \
	"(SELECT fc.folder_uuid FROM folders_ciphers fc JOIN folders f ON f.uuid = fc.folder_uuid "         \
	"WHERE fc.cipher_uuid = c.uuid AND f.user_uuid = ?1 LIMIT 1) AS folder_uuid, "                      \
	"CASE WHEN fav.cipher_uuid IS NOT NULL THEN 1 ELSE 0 END AS is_fav, "                               \
	"a.archived_at AS archived_at "                                                                     \
	"FROM ciphers c "                                                                                   \
	"LEFT JOIN favorites fav ON fav.cipher_uuid = c.uuid AND fav.user_uuid = ?1 "                       \
	"LEFT JOIN archives a ON a.cipher_uuid = c.uuid AND a.user_uuid = ?1 "

#define CIPHER_SELECT_COLS_NO_ARCHIVES                                                                  \
	"SELECT c.uuid, c.created_at, c.updated_at, c.user_uuid, c.organization_uuid, "                     \
	"c.atype, c.name, c.notes, c.fields, c.data, c.password_history, c.deleted_at, c.reprompt, c.key, " \
	"(SELECT fc.folder_uuid FROM folders_ciphers fc JOIN folders f ON f.uuid = fc.folder_uuid "         \
	"WHERE fc.cipher_uuid = c.uuid AND f.user_uuid = ?1 LIMIT 1) AS folder_uuid, "                      \
	"CASE WHEN fav.cipher_uuid IS NOT NULL THEN 1 ELSE 0 END AS is_fav, "                               \
	"NULL AS archived_at "                                                                              \
	"FROM ciphers c "                                                                                   \
	"LEFT JOIN favorites fav ON fav.cipher_uuid = c.uuid AND fav.user_uuid = ?1 "

#define CIPHER_VISIBLE_WHERE                                                                                     \
	"WHERE (c.user_uuid = ?1 OR (c.organization_uuid IS NOT NULL AND EXISTS ("                                   \
	"SELECT 1 FROM users_organizations uo WHERE uo.org_uuid = c.organization_uuid AND uo.user_uuid = ?1 "        \
	"AND uo.status = 2 AND (uo.access_all = 1 OR uo.atype IN (0,1) OR EXISTS ("                                  \
	"SELECT 1 FROM ciphers_collections cc JOIN users_collections uc ON uc.collection_uuid = cc.collection_uuid " \
	"WHERE cc.cipher_uuid = c.uuid AND uc.user_uuid = ?1)))))"

static int prepare_cipher_select_locked(vault_state *st, const char *where_clause, sqlite3_stmt **stmt_out) {
	static const char pfx_arch[] = CIPHER_SELECT_COLS_ARCHIVES;
	static const char pfx_no_arch[] = CIPHER_SELECT_COLS_NO_ARCHIVES;
	char sql[2048];
	size_t wlen = strlen(where_clause);
	if (sizeof(pfx_arch) - 1u + wlen + 1u > sizeof(sql)) return -1;
	memcpy(sql, pfx_arch, sizeof(pfx_arch) - 1u);
	memcpy(sql + sizeof(pfx_arch) - 1u, where_clause, wlen + 1u);
	if (st->sql.prepare_v2(st->db, sql, -1, stmt_out, NULL) == HW_SQLITE_OK) return 0;
	if (sizeof(pfx_no_arch) - 1u + wlen + 1u > sizeof(sql)) return -1;
	memcpy(sql, pfx_no_arch, sizeof(pfx_no_arch) - 1u);
	memcpy(sql + sizeof(pfx_no_arch) - 1u, where_clause, wlen + 1u);
	return st->sql.prepare_v2(st->db, sql, -1, stmt_out, NULL) == HW_SQLITE_OK ? 0 : -1;
}

static int append_filtered_pw_history(hw_buf *out, const char *pw_hist) {
	if (!pw_hist || !*pw_hist) return buf_append_lit(out, "null");
	const char *end = pw_hist + strlen(pw_hist);
	const char *p = skip_ws(pw_hist, end);
	if (p >= end || *p != '[') return buf_append_lit(out, "null");
	p++;

	size_t count = 0;
	const char *elem = NULL;
	size_t elen = 0;
	while (json_array_next(&p, end, &elem, &elen)) {
		char *pw = NULL;
		int rc = vault_json_get_str_alloc(elem, elen, "password", &pw, NULL);
		free(pw);
		if (rc != 0) continue;

		char *copy = malloc(elen + 1);
		if (!copy) return -1;
		memcpy(copy, elem, elen);
		copy[elen] = '\0';

		if (buf_append_lit(out, count == 0 ? "[" : ",") != 0 || vault_json_append_camel(out, copy) != 0) {
			free(copy);
			return -1;
		}
		free(copy);
		count++;
	}
	if (count == 0) return buf_append_lit(out, "null");
	return buf_append_lit(out, "]");
}

// Scan top-level keys of a JSON object `{...}` to locate `target_key` (case-insensitive) and count total keys.
static int json_obj_find_key_span(const char *obj, size_t olen, const char *target_key, size_t *vstart_out,
                                  size_t *vend_out, size_t *key_count_out) {
	if (vstart_out) *vstart_out = 0;
	if (vend_out) *vend_out = 0;
	if (key_count_out) *key_count_out = 0;
	if (!obj || olen < 2 || obj[0] != '{' || obj[olen - 1] != '}') return 0;

	size_t tlen = target_key ? strlen(target_key) : 0;
	int found = 0;
	size_t count = 0;
	size_t pos = 1;

	while (pos < olen - 1) {
		while (pos < olen - 1 &&
		       (obj[pos] == ' ' || obj[pos] == '\t' || obj[pos] == '\r' || obj[pos] == '\n' || obj[pos] == ',')) {
			pos++;
		}
		if (pos >= olen - 1 || obj[pos] != '"') break;
		size_t kstart = pos + 1;
		pos++;
		while (pos < olen - 1) {
			if (obj[pos] == '\\' && pos + 1 < olen - 1) {
				pos += 2;
				continue;
			}
			if (obj[pos] == '"') break;
			pos++;
		}
		if (pos >= olen - 1) break;
		size_t klen = pos - kstart;
		pos++;
		while (pos < olen - 1 && (obj[pos] == ' ' || obj[pos] == '\t' || obj[pos] == '\r' || obj[pos] == '\n')) pos++;
		if (pos >= olen - 1 || obj[pos] != ':') break;
		pos++;
		while (pos < olen - 1 && (obj[pos] == ' ' || obj[pos] == '\t' || obj[pos] == '\r' || obj[pos] == '\n')) pos++;

		size_t vstart = pos;
		int depth = 0;
		int in_str = 0;
		while (pos < olen - 1) {
			char c = obj[pos];
			if (in_str) {
				if (c == '\\' && pos + 1 < olen - 1) {
					pos += 2;
					continue;
				}
				if (c == '"') in_str = 0;
				pos++;
				continue;
			}
			if (c == '"') {
				in_str = 1;
				pos++;
				continue;
			}
			if (c == '{' || c == '[') {
				depth++;
				pos++;
				continue;
			}
			if (c == '}' || c == ']') {
				if (depth == 0) break;
				depth--;
				pos++;
				if (depth == 0) break;
				continue;
			}
			if (depth == 0 && (c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n')) break;
			pos++;
		}
		size_t vend = pos;
		count++;
		if (!found && target_key && klen == tlen && strncasecmp(obj + kstart, target_key, tlen) == 0) {
			if (vstart_out) *vstart_out = vstart;
			if (vend_out) *vend_out = vend;
			found = 1;
		}
	}
	if (key_count_out) *key_count_out = count;
	return found;
}

static int append_fido2_cred_elem(hw_buf *out, const char *elem, size_t elen, const char *fallback_iso) {
	if (elen < 2 || elem[0] != '{' || elem[elen - 1] != '}') {
		return hw_buf_append(out, elem, elen);
	}
	char *existing_cd = NULL;
	int cd_rc = vault_json_get_str_alloc(elem, elen, "creationDate", &existing_cd, NULL);
	int valid_cd = (cd_rc == 0 && existing_cd && existing_cd[0] != '\0');
	free(existing_cd);
	if (valid_cd) {
		return hw_buf_append(out, elem, elen);
	}

	const char *iso = (fallback_iso && fallback_iso[0]) ? fallback_iso : "1970-01-01T00:00:00.000000Z";
	size_t val_start = 0;
	size_t val_end = 0;
	size_t key_count = 0;
	if (json_obj_find_key_span(elem, elen, "creationDate", &val_start, &val_end, &key_count)) {
		if (hw_buf_append(out, elem, val_start) != 0 || vault_json_str(out, iso) != 0 ||
		    hw_buf_append(out, elem + val_end, elen - val_end) != 0) {
			return -1;
		}
		return 0;
	}
	if (hw_buf_append(out, elem, elen - 1) != 0 ||
	    vault_json_kv_str(out, "creationDate", iso, key_count > 0 ? 1 : 0) != 0 || buf_append_lit(out, "}") != 0) {
		return -1;
	}
	return 0;
}

static int append_login_json(hw_buf *out, const char *d, const char *fallback_iso) {
	static const char fallback[] =
	    "{\"uris\":null,\"uri\":null,\"username\":null,\"password\":null,\"totp\":null,\"fido2Credentials\":null}";
	if (!d || !*d) return buf_append_lit(out, fallback);

	size_t dlen = strlen(d);
	const char *p = skip_ws(d, d + dlen);
	if (p >= d + dlen || *p != '{') return buf_append_lit(out, fallback);

	hw_buf lbuf;
	hw_buf_init(&lbuf);
	if (vault_json_append_camel(&lbuf, d) != 0) {
		hw_buf_free(&lbuf);
		return -1;
	}
	const char *lb = (const char *)hw_buf_head(&lbuf);
	size_t llen = hw_buf_avail(&lbuf);
	if (llen < 2 || lb[0] != '{' || lb[llen - 1] != '}') {
		hw_buf_free(&lbuf);
		return buf_append_lit(out, fallback);
	}

	// Synthesize legacy top-level "uri" from uris[0].uri when absent or null.
	char *synth_uri = NULL;
	char *existing_uri = NULL;
	int uri_rc = vault_json_get_str_alloc(lb, llen, "uri", &existing_uri, NULL);
	free(existing_uri);
	if (uri_rc == 1) {
		size_t uris_len = 0;
		char *uris_raw = vault_json_get_raw(lb, llen, "uris", &uris_len);
		if (uris_raw && uris_len >= 2 && uris_raw[0] == '[') {
			const char *up = uris_raw + 1;
			const char *uend = uris_raw + uris_len;
			const char *elem = NULL;
			size_t elen = 0;
			if (json_array_next(&up, uend, &elem, &elen)) {
				char *first_uri = NULL;
				if (vault_json_get_str_alloc(elem, elen, "uri", &first_uri, NULL) == 0 && first_uri) {
					synth_uri = first_uri;
				} else {
					free(first_uri);
				}
			}
		}
		free(uris_raw);
	}

	hw_buf sbuf;
	hw_buf_init(&sbuf);
	int rc = 0;
	const char *sb = lb;
	size_t slen = llen;

	if (synth_uri) {
		size_t u_vs = 0;
		size_t u_ve = 0;
		size_t u_kcnt = 0;
		if (json_obj_find_key_span(lb, llen, "uri", &u_vs, &u_ve, &u_kcnt) && u_ve - u_vs == 4 &&
		    memcmp(lb + u_vs, "null", 4) == 0) {
			if (hw_buf_append(&sbuf, lb, u_vs) != 0 || vault_json_str(&sbuf, synth_uri) != 0 ||
			    hw_buf_append(&sbuf, lb + u_ve, llen - u_ve) != 0) {
				rc = -1;
			}
		} else {
			if (hw_buf_append(&sbuf, lb, llen - 1) != 0 ||
			    vault_json_kv_str(&sbuf, "uri", synth_uri, u_kcnt > 0 ? 1 : 0) != 0 ||
			    buf_append_lit(&sbuf, "}") != 0) {
				rc = -1;
			}
		}
		sb = (const char *)hw_buf_head(&sbuf);
		slen = hw_buf_avail(&sbuf);
	}
	free(synth_uri);

	if (rc == 0) {
		size_t f_vs = 0;
		size_t f_ve = 0;
		size_t s_kcnt = 0;
		if (!json_obj_find_key_span(sb, slen, "fido2Credentials", &f_vs, &f_ve, &s_kcnt)) {
			const char *suffix = s_kcnt > 0 ? ",\"fido2Credentials\":null}" : "\"fido2Credentials\":null}";
			if (hw_buf_append(out, sb, slen - 1) != 0 || buf_append_lit(out, suffix) != 0) {
				rc = -1;
			}
		} else if (f_ve - f_vs >= 2 && sb[f_vs] == '[' && sb[f_ve - 1] == ']') {
			if (hw_buf_append(out, sb, f_vs) != 0 || buf_append_lit(out, "[") != 0) {
				rc = -1;
			} else {
				const char *ap = sb + f_vs + 1;
				const char *aend = sb + f_ve;
				const char *felem = NULL;
				size_t felen = 0;
				size_t fidx = 0;
				while (rc == 0 && json_array_next(&ap, aend, &felem, &felen)) {
					if (fidx > 0 && buf_append_lit(out, ",") != 0) {
						rc = -1;
						break;
					}
					if (append_fido2_cred_elem(out, felem, felen, fallback_iso) != 0) {
						rc = -1;
						break;
					}
					fidx++;
				}
				if (rc == 0 && (buf_append_lit(out, "]") != 0 || hw_buf_append(out, sb + f_ve, slen - f_ve) != 0)) {
					rc = -1;
				}
			}
		} else {
			rc = hw_buf_append(out, sb, slen);
		}
	}

	hw_buf_free(&sbuf);
	hw_buf_free(&lbuf);
	return rc;
}

static int vault_build_cipher_json(vault_state *st, sqlite3_stmt *stmt, const char *user_uuid, hw_buf *out) {
	const char *uuid = col_text_or_null(st, stmt, 0);
	const char *created_at = col_text_or_null(st, stmt, 1);
	const char *updated_at = col_text_or_null(st, stmt, 2);
	const char *org_uuid = col_text_or_null(st, stmt, 4);
	int atype = st->sql.column_int(stmt, 5);
	const char *name = col_text_or_null(st, stmt, 6);
	const char *notes = col_text_or_null(st, stmt, 7);
	const char *fields = col_text_or_null(st, stmt, 8);
	const char *data = col_text_or_null(st, stmt, 9);
	const char *pw_hist = col_text_or_null(st, stmt, 10);
	const char *deleted_at = col_text_or_null(st, stmt, 11);
	int reprompt = st->sql.column_type(stmt, 12) == HW_SQLITE_NULL ? 0 : st->sql.column_int(stmt, 12);
	const char *key = col_text_or_null(st, stmt, 13);
	const char *folder_uuid = col_text_or_null(st, stmt, 14);
	int favorite = (st->sql.column_type(stmt, 15) != HW_SQLITE_NULL && st->sql.column_int(stmt, 15) != 0) ? 1 : 0;
	const char *archived_at = col_text_or_null(st, stmt, 16);

	int can_edit = 1;
	int can_view_pw = 1;
	int has_org = (org_uuid && *org_uuid);
	if (has_org && uuid && user_uuid) {
		can_edit = 0;
		can_view_pw = 0;
		(void)vault_org_cipher_access_locked(st, user_uuid, org_uuid, uuid, &can_edit, &can_view_pw);
	}

	char created_iso[40] = "";
	char updated_iso[40] = "";
	char deleted_iso[40] = "";
	char archived_iso[40] = "";
	if (created_at) vault_sqlite_to_iso8601(created_at, created_iso);
	if (updated_at) vault_sqlite_to_iso8601(updated_at, updated_iso);
	if (deleted_at && *deleted_at) vault_sqlite_to_iso8601(deleted_at, deleted_iso);
	if (archived_at && *archived_at) vault_sqlite_to_iso8601(archived_at, archived_iso);

	if (buf_append_lit(out, "{") != 0) return -1;
	if (vault_json_kv_str(out, "object", "cipherDetails", 0) != 0) return -1;
	if (vault_json_kv_str(out, "id", uuid ? uuid : "", 1) != 0) return -1;
	if (vault_json_kv_int(out, "type", atype, 1) != 0) return -1;
	if (vault_json_kv_str(out, "creationDate", created_iso, 1) != 0) return -1;
	if (vault_json_kv_str(out, "revisionDate", updated_iso, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "deletedDate", deleted_iso[0] ? deleted_iso : NULL, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "archivedDate", archived_iso[0] ? archived_iso : NULL, 1) != 0) return -1;
	if (vault_json_kv_int(out, "reprompt", reprompt, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "organizationId", has_org ? org_uuid : NULL, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "folderId", (folder_uuid && *folder_uuid) ? folder_uuid : NULL, 1) != 0)
		return -1;
	if (vault_json_kv_bool(out, "favorite", favorite, 1) != 0) return -1;
	if (vault_json_kv_bool(out, "edit", can_edit, 1) != 0) return -1;
	if (vault_json_kv_bool(out, "viewPassword", can_view_pw, 1) != 0) return -1;
	if (buf_append_lit(out, ",\"permissions\":{") != 0 || vault_json_kv_bool(out, "delete", can_edit, 0) != 0 ||
	    vault_json_kv_bool(out, "restore", can_edit, 1) != 0 || buf_append_lit(out, "}") != 0) {
		return -1;
	}
	if (vault_json_kv_str_or_null(out, "key", (key && *key) ? key : NULL, 1) != 0) return -1;
	// Attachments
	{
		sqlite3_stmt *astmt = NULL;
		int att_count = 0;
		if (uuid &&
		    st->sql.prepare_v2(st->db, "SELECT id, file_name, file_size, akey FROM attachments WHERE cipher_uuid = ?1",
		                       -1, &astmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(astmt, 1, uuid, -1, HW_SQLITE_TRANSIENT);
			while (st->sql.step(astmt) == HW_SQLITE_ROW) {
				const char *aid = col_text_or_null(st, astmt, 0);
				const char *fname = col_text_or_null(st, astmt, 1);
				int64_t fsize = st->sql.column_int64(astmt, 2);
				const char *akey = col_text_or_null(st, astmt, 3);
				if (att_count == 0) {
					if (buf_append_lit(out, ",\"attachments\":[") != 0) {
						st->sql.finalize(astmt);
						return -1;
					}
				} else {
					if (buf_append_lit(out, ",") != 0) {
						st->sql.finalize(astmt);
						return -1;
					}
				}
				if (build_attachment_json(st, out, uuid, aid, fname, fsize, akey) != 0) {
					st->sql.finalize(astmt);
					return -1;
				}
				att_count++;
			}
			st->sql.finalize(astmt);
		}
		if (att_count > 0) {
			if (buf_append_lit(out, "]") != 0) return -1;
		} else {
			if (buf_append_lit(out, ",\"attachments\":null") != 0) return -1;
		}
	}
	if (vault_json_kv_bool(out, "organizationUseTotp", 1, 1) != 0) return -1;
	if (has_org && uuid) {
		if (buf_append_lit(out, ",\"collectionIds\":[") != 0 ||
		    vault_org_append_cipher_cols_locked(st, uuid, out) != 0 || buf_append_lit(out, "]") != 0) {
			return -1;
		}
	} else {
		if (buf_append_lit(out, ",\"collectionIds\":[]") != 0) return -1;
	}
	if (vault_json_kv_str(out, "name", name ? name : "", 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "notes", notes, 1) != 0) return -1;

	if (buf_append_lit(out, ",\"fields\":") != 0) return -1;
	if (fields && *fields && strcmp(fields, "null") != 0) {
		if (vault_json_append_camel(out, fields) != 0) return -1;
	} else {
		if (buf_append_lit(out, "null") != 0) return -1;
	}
	if (buf_append_lit(out, ",\"passwordHistory\":") != 0) return -1;
	if (append_filtered_pw_history(out, pw_hist) != 0) return -1;

	const char *d = (data && *data && strcmp(data, "null") != 0) ? data : NULL;
	static const char *const slot_names[5] = {"login", "secureNote", "card", "identity", "sshKey"};
	for (int t = 1; t <= 5; t++) {
		if (buf_append_lit(out, ",\"") != 0 || buf_append_lit(out, slot_names[t - 1]) != 0 ||
		    buf_append_lit(out, "\":") != 0) {
			return -1;
		}
		if (atype == t) {
			if (t == 1) {
				if (append_login_json(out, d, created_iso[0] ? created_iso : updated_iso) != 0) return -1;
			} else if (t == 2) {
				int64_t note_type = 0;
				if (d) (void)vault_json_get_int(d, strlen(d), "type", &note_type);
				if (buf_append_lit(out, "{") != 0 || vault_json_kv_int(out, "type", note_type, 0) != 0 ||
				    buf_append_lit(out, "}") != 0) {
					return -1;
				}
			} else if (d) {
				if (vault_json_append_camel(out, d) != 0) return -1;
			} else {
				if (buf_append_lit(out, "{}") != 0) return -1;
			}
		} else {
			if (buf_append_lit(out, "null") != 0) return -1;
		}
	}

	return buf_append_lit(out, "}");
}

// ---- Folder & Send JSON serializers -----------------------------------------------------------

static int build_folder_json(vault_state *st, sqlite3_stmt *stmt, hw_buf *out) {
	const char *uuid = col_text_or_null(st, stmt, 0);
	const char *name = col_text_or_null(st, stmt, 1);
	const char *updated_at = col_text_or_null(st, stmt, 2);
	char rev_iso[40] = "";
	if (updated_at) vault_sqlite_to_iso8601(updated_at, rev_iso);

	if (buf_append_lit(out, "{") != 0) return -1;
	if (vault_json_kv_str(out, "id", uuid ? uuid : "", 0) != 0) return -1;
	if (vault_json_kv_str(out, "name", name ? name : "", 1) != 0) return -1;
	if (vault_json_kv_str(out, "revisionDate", rev_iso, 1) != 0) return -1;
	if (vault_json_kv_str(out, "object", "folder", 1) != 0) return -1;
	return buf_append_lit(out, "}");
}

#define SEND_SELECT_COLS                                                                           \
	"SELECT uuid, atype, name, notes, data, akey, password_hash, max_access_count, access_count, " \
	"creation_date, revision_date, expiration_date, deletion_date, disabled, hide_email "          \
	"FROM sends "

static int build_send_json(vault_state *st, sqlite3_stmt *stmt, hw_buf *out) {
	const char *uuid = col_text_or_null(st, stmt, 0);
	int atype = st->sql.column_int(stmt, 1);
	const char *name = col_text_or_null(st, stmt, 2);
	const char *notes = col_text_or_null(st, stmt, 3);
	const char *data = col_text_or_null(st, stmt, 4);
	const char *akey = col_text_or_null(st, stmt, 5);
	int has_pw = (st->sql.column_type(stmt, 6) != HW_SQLITE_NULL && st->sql.column_bytes(stmt, 6) > 0);
	int has_max = (st->sql.column_type(stmt, 7) != HW_SQLITE_NULL);
	int max_access = has_max ? st->sql.column_int(stmt, 7) : 0;
	int access_count = st->sql.column_int(stmt, 8);
	const char *rev_at = col_text_or_null(st, stmt, 10);
	const char *exp_at = col_text_or_null(st, stmt, 11);
	const char *del_at = col_text_or_null(st, stmt, 12);
	int disabled = st->sql.column_int(stmt, 13) != 0;
	int hide_email = (st->sql.column_type(stmt, 14) != HW_SQLITE_NULL && st->sql.column_int(stmt, 14) != 0);

	char access_id[32] = "";
	if (!uuid || uuid_to_access_id(uuid, access_id) != 0) {
		snprintf(access_id, sizeof(access_id), "%s", uuid ? uuid : "");
	}
	char rev_iso[40] = "";
	char exp_iso[40] = "";
	char del_iso[40] = "";
	if (rev_at) vault_sqlite_to_iso8601(rev_at, rev_iso);
	if (exp_at && *exp_at) vault_sqlite_to_iso8601(exp_at, exp_iso);
	if (del_at && *del_at) vault_sqlite_to_iso8601(del_at, del_iso);

	if (buf_append_lit(out, "{") != 0) return -1;
	if (vault_json_kv_str(out, "id", uuid ? uuid : "", 0) != 0) return -1;
	if (vault_json_kv_str(out, "accessId", access_id, 1) != 0) return -1;
	if (vault_json_kv_int(out, "type", atype, 1) != 0) return -1;
	if (vault_json_kv_str(out, "name", name ? name : "", 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "notes", notes, 1) != 0) return -1;
	if (vault_json_kv_str(out, "key", akey ? akey : "", 1) != 0) return -1;
	if (has_max) {
		if (vault_json_kv_int(out, "maxAccessCount", max_access, 1) != 0) return -1;
	} else {
		if (buf_append_lit(out, ",\"maxAccessCount\":null") != 0) return -1;
	}
	if (vault_json_kv_int(out, "accessCount", access_count, 1) != 0) return -1;
	if (vault_json_kv_str(out, "revisionDate", rev_iso, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "expirationDate", exp_iso[0] ? exp_iso : NULL, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "deletionDate", del_iso[0] ? del_iso : NULL, 1) != 0) return -1;
	if (vault_json_kv_str_or_null(out, "password", has_pw ? "1" : NULL, 1) != 0) return -1;
	if (vault_json_kv_bool(out, "disabled", disabled, 1) != 0) return -1;
	if (vault_json_kv_bool(out, "hideEmail", hide_email, 1) != 0) return -1;

	const char *d = (data && *data && strcmp(data, "null") != 0) ? data : NULL;
	if (buf_append_lit(out, ",\"text\":") != 0) return -1;
	if (atype == 0 && d) {
		if (vault_json_append_camel(out, d) != 0) return -1;
	} else {
		if (buf_append_lit(out, "null") != 0) return -1;
	}
	if (buf_append_lit(out, ",\"file\":") != 0) return -1;
	if (atype == 1 && d) {
		if (vault_json_append_camel(out, d) != 0) return -1;
	} else {
		if (buf_append_lit(out, "null") != 0) return -1;
	}
	if (buf_append_lit(out, ",\"object\":\"send\"}") != 0) return -1;
	return 0;
}

#define VAULT_IMPORT_MAX_ITEMS 10000u

typedef struct id_list {
	char (*items)[64];
	size_t count;
	size_t cap;
} id_list;

static int id_list_push(id_list *l, const char *id, size_t len) {
	if (len == 0 || len >= 64) return -1;
	if (l->count >= l->cap) {
		if (l->cap > SIZE_MAX / 2 / sizeof(*l->items)) return -1;
		size_t ncap = l->cap ? l->cap * 2 : 16;
		char(*ni)[64] = realloc(l->items, ncap * sizeof(*ni));
		if (!ni) return -1;
		l->items = ni;
		l->cap = ncap;
	}
	memcpy(l->items[l->count], id, len);
	l->items[l->count][len] = '\0';
	l->count++;
	return 0;
}

static int id_list_push_unique(id_list *l, const char *id) {
	if (!id || !id[0]) return 0;
	for (size_t i = 0; i < l->count; i++) {
		if (strcmp(l->items[i], id) == 0) return 0;
	}
	return id_list_push(l, id, strlen(id));
}

static int parse_optional_id_array(const char *json, size_t len, const char *key, id_list *out, int *found_out) {
	memset(out, 0, sizeof(*out));
	if (found_out) *found_out = 0;
	if (!json || len == 0) return 0;

	size_t raw_len = 0;
	char *raw = vault_json_get_raw(json, len, key, &raw_len);
	if (!raw) return 0;
	if (raw_len == 4 && memcmp(raw, "null", 4) == 0) {
		free(raw);
		return 0;
	}
	if (raw_len < 2 || raw[0] != '[') {
		free(raw);
		return -1;
	}
	if (found_out) *found_out = 1;

	const char *p = raw + 1;
	const char *end = raw + raw_len;
	const char *elem = NULL;
	size_t elen = 0;
	while (json_array_next(&p, end, &elem, &elen)) {
		if (out->count >= VAULT_IMPORT_MAX_ITEMS || elen < 2 || elem[0] != '"' || elem[elen - 1] != '"' ||
		    !valid_id_segment(elem + 1, elen - 2) || id_list_push(out, elem + 1, elen - 2) != 0) {
			free(raw);
			free(out->items);
			memset(out, 0, sizeof(*out));
			return -1;
		}
	}
	free(raw);
	return 0;
}

// ---- Cipher write helpers (used by create, update, import) ------------------------------------

typedef struct cipher_input {
	int64_t atype;
	char *name;
	int has_notes;
	char *notes;
	int has_folder_id;
	char folder_id[64];
	int has_org_id;
	char org_id[64];
	int favorite;
	int64_t reprompt;
	int has_key;
	char *key;
	char *fields;
	char *pw_history;
	char *data;
} cipher_input;

static void cipher_input_free(cipher_input *in) {
	if (!in) return;
	free(in->name);
	free(in->notes);
	free(in->key);
	free(in->fields);
	free(in->pw_history);
	free(in->data);
	memset(in, 0, sizeof(*in));
}

static int parse_cipher_input(const char *json, size_t len, cipher_input *in) {
	memset(in, 0, sizeof(*in));
	if (!json || len == 0) return -1;

	if (vault_json_get_int(json, len, "type", &in->atype) != 0 || in->atype < 1 || in->atype > 5) {
		in->atype = 1;
	}
	int nrc = vault_json_get_str_alloc(json, len, "name", &in->name, NULL);
	if (nrc < 0) {
		cipher_input_free(in);
		return -1;
	}
	if (nrc != 0 || !in->name) {
		in->name = strdup("");
		if (!in->name) {
			cipher_input_free(in);
			return -1;
		}
	}
	int notes_rc = vault_json_get_str_alloc(json, len, "notes", &in->notes, NULL);
	if (notes_rc < 0) {
		cipher_input_free(in);
		return -1;
	}
	if (notes_rc == 0 && in->notes && in->notes[0]) {
		in->has_notes = 1;
	}
	if (vault_json_get_str(json, len, "folderId", in->folder_id, sizeof(in->folder_id)) == 0 && in->folder_id[0]) {
		in->has_folder_id = 1;
	}
	if (vault_json_get_str(json, len, "organizationId", in->org_id, sizeof(in->org_id)) == 0 && in->org_id[0]) {
		in->has_org_id = 1;
	}
	(void)vault_json_get_bool(json, len, "favorite", &in->favorite);
	(void)vault_json_get_int(json, len, "reprompt", &in->reprompt);
	int key_rc = vault_json_get_str_alloc(json, len, "key", &in->key, NULL);
	if (key_rc < 0) {
		cipher_input_free(in);
		return -1;
	}
	if (key_rc == 0 && in->key && in->key[0]) {
		in->has_key = 1;
	}

	size_t flen = 0;
	in->fields = vault_json_get_raw(json, len, "fields", &flen);
	if (in->fields && (flen == 0 || strcmp(in->fields, "null") == 0)) {
		free(in->fields);
		in->fields = NULL;
	}
	size_t plen = 0;
	in->pw_history = vault_json_get_raw(json, len, "passwordHistory", &plen);
	if (in->pw_history && (plen == 0 || strcmp(in->pw_history, "null") == 0)) {
		free(in->pw_history);
		in->pw_history = NULL;
	}

	static const char *const type_keys[5] = {"login", "secureNote", "card", "identity", "sshKey"};
	size_t dlen = 0;
	in->data = vault_json_get_raw(json, len, type_keys[in->atype - 1], &dlen);
	if (!in->data || dlen == 0 || strcmp(in->data, "null") == 0) {
		free(in->data);
		const char *def = (in->atype == 2) ? "{\"type\":0}" : "{}";
		in->data = strdup(def);
		if (!in->data) {
			cipher_input_free(in);
			return -1;
		}
	}
	return 0;
}

static void sync_cipher_links_locked(vault_state *st, const char *user_uuid, const char *cipher_uuid,
                                     const cipher_input *in) {
	sqlite3_stmt *stmt = NULL;
	if (in->favorite) {
		if (st->sql.prepare_v2(st->db, "INSERT OR IGNORE INTO favorites (user_uuid, cipher_uuid) VALUES (?1, ?2)", -1,
		                       &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, cipher_uuid, -1, HW_SQLITE_TRANSIENT);
			(void)st->sql.step(stmt);
			st->sql.finalize(stmt);
		}
	} else {
		if (st->sql.prepare_v2(st->db, "DELETE FROM favorites WHERE user_uuid = ?1 AND cipher_uuid = ?2", -1, &stmt,
		                       NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, cipher_uuid, -1, HW_SQLITE_TRANSIENT);
			(void)st->sql.step(stmt);
			st->sql.finalize(stmt);
		}
	}

	stmt = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "DELETE FROM folders_ciphers WHERE cipher_uuid = ?1 AND "
	                       "folder_uuid IN (SELECT uuid FROM folders WHERE user_uuid = ?2)",
	                       -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, cipher_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);
		(void)st->sql.step(stmt);
		st->sql.finalize(stmt);
	}
	if (in->has_folder_id) {
		stmt = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "INSERT OR IGNORE INTO folders_ciphers (cipher_uuid, folder_uuid) "
		                       "SELECT ?1, uuid FROM folders WHERE uuid = ?2 AND user_uuid = ?3",
		                       -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, cipher_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, in->folder_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, user_uuid, -1, HW_SQLITE_TRANSIENT);
			(void)st->sql.step(stmt);
			st->sql.finalize(stmt);
		}
	}
}

static int insert_cipher_locked(vault_state *st, const char *user_uuid, const char *org_uuid, const cipher_input *in,
                                const char *now_sql, char uuid_out[37]) {
	vault_uuid_v4(uuid_out);
	sqlite3_stmt *stmt = NULL;
	const char *sql =
	    "INSERT INTO ciphers (uuid, created_at, updated_at, user_uuid, organization_uuid, atype, name, notes, fields, "
	    "data, password_history, deleted_at, reprompt, key) "
	    "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, NULL, ?12, ?13)";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) return -1;

	st->sql.bind_text(stmt, 1, uuid_out, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 2, now_sql, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 3, now_sql, -1, HW_SQLITE_TRANSIENT);
	if (org_uuid && *org_uuid) {
		st->sql.bind_null(stmt, 4);
		st->sql.bind_text(stmt, 5, org_uuid, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_text(stmt, 4, user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_null(stmt, 5);
	}
	st->sql.bind_int(stmt, 6, (int)in->atype);
	st->sql.bind_text(stmt, 7, in->name, -1, HW_SQLITE_TRANSIENT);
	if (in->has_notes) {
		st->sql.bind_text(stmt, 8, in->notes, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 8);
	}
	if (in->fields) {
		st->sql.bind_text(stmt, 9, in->fields, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 9);
	}
	st->sql.bind_text(stmt, 10, in->data ? in->data : "{}", -1, HW_SQLITE_TRANSIENT);
	if (in->pw_history) {
		st->sql.bind_text(stmt, 11, in->pw_history, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 11);
	}
	st->sql.bind_int(stmt, 12, (int)in->reprompt);
	if (in->has_key) {
		st->sql.bind_text(stmt, 13, in->key, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 13);
	}

	int rc = st->sql.step(stmt);
	st->sql.finalize(stmt);
	if (rc != HW_SQLITE_DONE) return -1;

	sync_cipher_links_locked(st, user_uuid, uuid_out, in);
	return 0;
}

static int fetch_single_cipher_json_locked(vault_state *st, const char *user_uuid, const char *cipher_uuid,
                                           hw_buf *out) {
	sqlite3_stmt *stmt = NULL;
	if (prepare_cipher_select_locked(st, "WHERE c.uuid = ?2", &stmt) != 0) return -1;
	st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 2, cipher_uuid, -1, HW_SQLITE_TRANSIENT);
	int rc = st->sql.step(stmt);
	if (rc != HW_SQLITE_ROW) {
		st->sql.finalize(stmt);
		return 0; // not found
	}
	const char *c_user_uuid = col_text_or_null(st, stmt, 3);
	const char *c_org_uuid = col_text_or_null(st, stmt, 4);
	if (c_org_uuid && *c_org_uuid) {
		int can_edit = 0;
		int can_view_pw = 0;
		if (vault_org_cipher_access_locked(st, user_uuid, c_org_uuid, cipher_uuid, &can_edit, &can_view_pw) != 0) {
			st->sql.finalize(stmt);
			return 0;
		}
	} else if (!c_user_uuid || strcmp(c_user_uuid, user_uuid) != 0) {
		st->sql.finalize(stmt);
		return 0;
	}
	int brc = vault_build_cipher_json(st, stmt, user_uuid, out);
	st->sql.finalize(stmt);
	return brc == 0 ? 1 : -1;
}

static int check_cipher_access_locked(vault_state *st, const char *user_uuid, const char *cipher_id, int require_edit,
                                      char org_uuid_out[64]) {
	if (org_uuid_out) org_uuid_out[0] = '\0';
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT user_uuid, organization_uuid FROM ciphers WHERE uuid = ?1", -1, &stmt,
	                       NULL) != HW_SQLITE_OK) {
		return -1;
	}
	st->sql.bind_text(stmt, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
	if (st->sql.step(stmt) != HW_SQLITE_ROW) {
		st->sql.finalize(stmt);
		return -1;
	}
	char row_user[64] = "";
	char row_org[64] = "";
	const char *cu = col_text_or_null(st, stmt, 0);
	const char *co = col_text_or_null(st, stmt, 1);
	if (cu) snprintf(row_user, sizeof(row_user), "%s", cu);
	if (co) snprintf(row_org, sizeof(row_org), "%s", co);
	st->sql.finalize(stmt);

	if (row_user[0] && strcmp(row_user, user_uuid) == 0) {
		return 0;
	}
	if (row_org[0]) {
		int can_edit = 0;
		int can_view_pw = 0;
		if (vault_org_cipher_access_locked(st, user_uuid, row_org, cipher_id, &can_edit, &can_view_pw) != 0) {
			return -2;
		}
		if (require_edit && !can_edit) {
			return -2;
		}
		if (org_uuid_out) snprintf(org_uuid_out, 64, "%s", row_org);
		return 0;
	}
	return -1;
}

// ---- GET /api/sync ----------------------------------------------------------------------------

static int handle_sync(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                       const vault_claims *claims) {
	int exclude_domains = query_has_true(req->query, "excludeDomains");

	hw_buf profile_buf;
	hw_buf_init(&profile_buf);
	if (vault_build_profile_json(st, claims->user_uuid, &profile_buf) != 0) {
		hw_buf_free(&profile_buf);
		return vault_resp_err(resp, 404, "User not found") == 0 ? 1 : -1;
	}

	hw_buf dec_buf;
	hw_buf_init(&dec_buf);
	if (vault_build_user_decryption_json(st, claims->user_uuid, &dec_buf) != 0) {
		hw_buf_free(&profile_buf);
		hw_buf_free(&dec_buf);
		return -1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"profile\":") != 0 ||
	    hw_buf_append(&out, hw_buf_head(&profile_buf), hw_buf_avail(&profile_buf)) != 0) {
		goto fail;
	}
	hw_buf_free(&profile_buf);

	pthread_mutex_lock(&st->db_mu);

	// Folders
	if (buf_append_lit(&out, ",\"folders\":[") != 0) goto fail_locked;
	{
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "SELECT uuid, name, updated_at FROM folders WHERE user_uuid = ?1 ORDER BY created_at",
		                       -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			int first = 1;
			while (st->sql.step(stmt) == HW_SQLITE_ROW) {
				if (!first && buf_append_lit(&out, ",") != 0) {
					st->sql.finalize(stmt);
					goto fail_locked;
				}
				first = 0;
				if (build_folder_json(st, stmt, &out) != 0) {
					st->sql.finalize(stmt);
					goto fail_locked;
				}
			}
			st->sql.finalize(stmt);
		}
	}
	if (buf_append_lit(&out, "],\"collections\":[") != 0 ||
	    vault_org_append_sync_collections_locked(st, claims->user_uuid, &out) != 0 ||
	    buf_append_lit(&out, "],\"policies\":[],\"policiesNew\":[],\"ciphers\":[") != 0) {
		goto fail_locked;
	}

	// Ciphers
	{
		sqlite3_stmt *stmt = NULL;
		if (prepare_cipher_select_locked(st, CIPHER_VISIBLE_WHERE " ORDER BY c.created_at", &stmt) == 0) {
			st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			int first = 1;
			while (st->sql.step(stmt) == HW_SQLITE_ROW) {
				if (!first && buf_append_lit(&out, ",") != 0) {
					st->sql.finalize(stmt);
					goto fail_locked;
				}
				first = 0;
				if (vault_build_cipher_json(st, stmt, claims->user_uuid, &out) != 0) {
					st->sql.finalize(stmt);
					goto fail_locked;
				}
			}
			st->sql.finalize(stmt);
		}
	}
	if (buf_append_lit(&out, "],\"domains\":") != 0) goto fail_locked;

	// Domains
	if (exclude_domains) {
		if (buf_append_lit(&out, "null") != 0) goto fail_locked;
	} else {
		if (vault_append_domains_json_locked(st, claims->user_uuid, &out) != 0) goto fail_locked;
	}

	// Sends
	if (buf_append_lit(&out, ",\"sends\":[") != 0) goto fail_locked;
	{
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, SEND_SELECT_COLS "WHERE user_uuid = ?1 ORDER BY creation_date", -1, &stmt,
		                       NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			int first = 1;
			while (st->sql.step(stmt) == HW_SQLITE_ROW) {
				if (!first && buf_append_lit(&out, ",") != 0) {
					st->sql.finalize(stmt);
					goto fail_locked;
				}
				first = 0;
				if (build_send_json(st, stmt, &out) != 0) {
					st->sql.finalize(stmt);
					goto fail_locked;
				}
			}
			st->sql.finalize(stmt);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (buf_append_lit(&out, "],\"userDecryption\":") != 0 ||
	    hw_buf_append(&out, hw_buf_head(&dec_buf), hw_buf_avail(&dec_buf)) != 0 ||
	    buf_append_lit(&out, ",\"object\":\"sync\"}") != 0) {
		goto fail;
	}
	hw_buf_free(&dec_buf);

	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;

fail_locked:
	pthread_mutex_unlock(&st->db_mu);
fail:
	hw_buf_free(&profile_buf);
	hw_buf_free(&dec_buf);
	hw_buf_free(&out);
	return -1;
}

// ---- Ciphers CRUD & Import --------------------------------------------------------------------

static int handle_ciphers_list(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims) {
	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (prepare_cipher_select_locked(st, CIPHER_VISIBLE_WHERE " ORDER BY c.created_at", &stmt) == 0) {
		st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		int first = 1;
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			if (!first && buf_append_lit(&out, ",") != 0) {
				st->sql.finalize(stmt);
				pthread_mutex_unlock(&st->db_mu);
				hw_buf_free(&out);
				return -1;
			}
			first = 0;
			if (vault_build_cipher_json(st, stmt, claims->user_uuid, &out) != 0) {
				st->sql.finalize(stmt);
				pthread_mutex_unlock(&st->db_mu);
				hw_buf_free(&out);
				return -1;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (buf_append_lit(&out, "],\"object\":\"list\",\"continuationToken\":null}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_cipher_get(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                             const char *cipher_id) {
	hw_buf out;
	hw_buf_init(&out);
	pthread_mutex_lock(&st->db_mu);
	int r = fetch_single_cipher_json_locked(st, claims->user_uuid, cipher_id, &out);
	pthread_mutex_unlock(&st->db_mu);
	if (r < 0) {
		hw_buf_free(&out);
		return -1;
	}
	if (r == 0) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_cipher_create(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                const vault_claims *claims, int wrapped) {
	const char *raw_body = (const char *)req->body;
	size_t raw_blen = req->body_len;
	const char *body = raw_body;
	size_t blen = raw_blen;
	char *inner = NULL;
	if (wrapped && body && blen > 0) {
		size_t ilen = 0;
		inner = vault_json_get_raw(body, blen, "cipher", &ilen);
		if (inner && ilen > 0 && inner[0] == '{') {
			body = inner;
			blen = ilen;
		}
	}

	cipher_input in;
	if (parse_cipher_input(body, blen, &in) != 0) {
		free(inner);
		return vault_resp_err(resp, 400, "Invalid cipher payload") == 0 ? 1 : -1;
	}

	id_list col_ids;
	memset(&col_ids, 0, sizeof(col_ids));
	const char **col_ptrs = NULL;
	if (in.has_org_id) {
		if (!valid_id_segment(in.org_id, strlen(in.org_id))) {
			free(inner);
			cipher_input_free(&in);
			return vault_resp_err(resp, 400, "Invalid organizationId") == 0 ? 1 : -1;
		}
		int cols_found = 0;
		if (parse_optional_id_array(raw_body, raw_blen, "collectionIds", &col_ids, &cols_found) != 0) {
			free(inner);
			cipher_input_free(&in);
			return vault_resp_err(resp, 400, "Invalid collectionIds") == 0 ? 1 : -1;
		}
		if (!cols_found && inner && parse_optional_id_array(body, blen, "collectionIds", &col_ids, &cols_found) != 0) {
			free(inner);
			cipher_input_free(&in);
			return vault_resp_err(resp, 400, "Invalid collectionIds") == 0 ? 1 : -1;
		}
		if (col_ids.count > 0) {
			col_ptrs = malloc(col_ids.count * sizeof(*col_ptrs));
			if (!col_ptrs) {
				free(col_ids.items);
				free(inner);
				cipher_input_free(&in);
				return -1;
			}
			for (size_t i = 0; i < col_ids.count; i++) {
				col_ptrs[i] = col_ids.items[i];
			}
		}
	}
	free(inner);

	char now_sql[32];
	vault_now_sqlite(now_sql);
	char new_uuid[37];
	hw_buf out;
	hw_buf_init(&out);
	int is_org = in.has_org_id;
	char org_id_copy[64] = "";
	if (is_org) snprintf(org_id_copy, sizeof(org_id_copy), "%s", in.org_id);

	int forbidden = 0;
	pthread_mutex_lock(&st->db_mu);
	int irc = -1;
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		if (is_org && vault_org_can_write_locked(st, claims->user_uuid, in.org_id, col_ptrs, col_ids.count) != 0) {
			forbidden = 1;
			irc = -1;
		} else {
			irc = insert_cipher_locked(st, claims->user_uuid, is_org ? in.org_id : NULL, &in, now_sql, new_uuid);
		}
		if (irc == 0 && is_org && col_ids.count > 0) {
			sqlite3_stmt *cc = NULL;
			if (st->sql.prepare_v2(
			        st->db, "INSERT OR IGNORE INTO ciphers_collections (cipher_uuid, collection_uuid) VALUES (?1, ?2)",
			        -1, &cc, NULL) != HW_SQLITE_OK) {
				irc = -1;
			} else {
				for (size_t i = 0; i < col_ids.count; i++) {
					st->sql.reset(cc);
					st->sql.clear_bindings(cc);
					st->sql.bind_text(cc, 1, new_uuid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(cc, 2, col_ids.items[i], -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(cc) != HW_SQLITE_DONE) {
						irc = -1;
						break;
					}
				}
				st->sql.finalize(cc);
			}
		}
		if (irc == 0) {
			touch_user_updated_locked(st, claims->user_uuid, now_sql);
			irc = (fetch_single_cipher_json_locked(st, claims->user_uuid, new_uuid, &out) == 1) ? 0 : -1;
		}
		if (irc == 0 && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
			irc = -1;
		}
		if (irc != 0) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	free(col_ptrs);
	free(col_ids.items);
	cipher_input_free(&in);

	if (forbidden) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 403, "You do not have permission to write to this organization") == 0 ? 1 : -1;
	}
	if (irc != 0) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Failed to save cipher") == 0 ? 1 : -1;
	}
	if (is_org) {
		vault_ws_notify_org(st, org_id_copy, claims->device_uuid, VAULT_UPD_CIPHER_CREATE, new_uuid);
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_CREATE, new_uuid);
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_cipher_update(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                const vault_claims *claims, const char *cipher_id) {
	cipher_input in;
	if (parse_cipher_input((const char *)req->body, req->body_len, &in) != 0) {
		return vault_resp_err(resp, 400, "Invalid cipher payload") == 0 ? 1 : -1;
	}

	char last_known_iso[64] = "";
	int64_t client_ms = 0;
	if (req->body && req->body_len > 0 &&
	    vault_json_get_str((const char *)req->body, req->body_len, "lastKnownRevisionDate", last_known_iso,
	                       sizeof(last_known_iso)) == 0 &&
	    last_known_iso[0]) {
		char last_known_sql[32];
		iso8601_to_sqlite(last_known_iso, last_known_sql);
		client_ms = vault_sqlite_to_epoch_ms(last_known_sql);
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		cipher_input_free(&in);
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Database transaction error") == 0 ? 1 : -1;
	}

	char existing_user[64] = "";
	char existing_org[64] = "";
	int64_t db_ms = 0;
	int exists = 0;
	{
		sqlite3_stmt *chk = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT user_uuid, organization_uuid, updated_at FROM ciphers WHERE uuid = ?1",
		                       -1, &chk, NULL) != HW_SQLITE_OK) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			pthread_mutex_unlock(&st->db_mu);
			cipher_input_free(&in);
			hw_buf_free(&out);
			return -1;
		}
		st->sql.bind_text(chk, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(chk) == HW_SQLITE_ROW) {
			exists = 1;
			const char *eu = col_text_or_null(st, chk, 0);
			const char *eo = col_text_or_null(st, chk, 1);
			const char *db_updated = col_text_or_null(st, chk, 2);
			if (eu) snprintf(existing_user, sizeof(existing_user), "%s", eu);
			if (eo) snprintf(existing_org, sizeof(existing_org), "%s", eo);
			if (db_updated) db_ms = vault_sqlite_to_epoch_ms(db_updated);
		}
		st->sql.finalize(chk);
	}

	if (!exists) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		pthread_mutex_unlock(&st->db_mu);
		cipher_input_free(&in);
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}

	int is_org = (existing_org[0] != '\0');
	if (is_org) {
		int can_edit = 0;
		int can_view_pw = 0;
		if (vault_org_cipher_access_locked(st, claims->user_uuid, existing_org, cipher_id, &can_edit, &can_view_pw) !=
		    0) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			pthread_mutex_unlock(&st->db_mu);
			cipher_input_free(&in);
			hw_buf_free(&out);
			return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
		}
		if (!can_edit) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			pthread_mutex_unlock(&st->db_mu);
			cipher_input_free(&in);
			hw_buf_free(&out);
			return vault_resp_err(resp, 403, "You do not have permission to edit this cipher") == 0 ? 1 : -1;
		}
	} else {
		if (strcmp(existing_user, claims->user_uuid) != 0) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			pthread_mutex_unlock(&st->db_mu);
			cipher_input_free(&in);
			hw_buf_free(&out);
			return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
		}
		if (in.has_org_id) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			pthread_mutex_unlock(&st->db_mu);
			cipher_input_free(&in);
			hw_buf_free(&out);
			return vault_resp_err(resp, 400, "Cannot change cipher organization via update") == 0 ? 1 : -1;
		}
	}

	if (client_ms > 0 && db_ms > client_ms + 1000) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		pthread_mutex_unlock(&st->db_mu);
		cipher_input_free(&in);
		hw_buf_free(&out);
		return vault_resp_err(
		           resp, 400,
		           "The cipher you are updating is out of date. Please save your work, sync your vault, and try again.") ==
		               0
		           ? 1
		           : -1;
	}

	sqlite3_stmt *stmt = NULL;
	const char *sql = is_org ? "UPDATE ciphers SET updated_at = ?1, organization_uuid = ?2, atype = ?3, name = ?4, "
	                           "notes = ?5, fields = ?6, data = ?7, password_history = ?8, reprompt = ?9, key = ?10 "
	                           "WHERE uuid = ?11 AND organization_uuid = ?2"
	                         : "UPDATE ciphers SET updated_at = ?1, organization_uuid = ?2, atype = ?3, name = ?4, "
	                           "notes = ?5, fields = ?6, data = ?7, password_history = ?8, reprompt = ?9, key = ?10 "
	                           "WHERE uuid = ?11 AND user_uuid = ?12";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		pthread_mutex_unlock(&st->db_mu);
		cipher_input_free(&in);
		hw_buf_free(&out);
		return -1;
	}
	st->sql.bind_text(stmt, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
	if (is_org) {
		st->sql.bind_text(stmt, 2, existing_org, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 2);
	}
	st->sql.bind_int(stmt, 3, (int)in.atype);
	st->sql.bind_text(stmt, 4, in.name, -1, HW_SQLITE_TRANSIENT);
	if (in.has_notes) {
		st->sql.bind_text(stmt, 5, in.notes, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 5);
	}
	if (in.fields) {
		st->sql.bind_text(stmt, 6, in.fields, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 6);
	}
	st->sql.bind_text(stmt, 7, in.data ? in.data : "{}", -1, HW_SQLITE_TRANSIENT);
	if (in.pw_history) {
		st->sql.bind_text(stmt, 8, in.pw_history, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 8);
	}
	st->sql.bind_int(stmt, 9, (int)in.reprompt);
	if (in.has_key) {
		st->sql.bind_text(stmt, 10, in.key, -1, HW_SQLITE_TRANSIENT);
	} else {
		st->sql.bind_null(stmt, 10);
	}
	st->sql.bind_text(stmt, 11, cipher_id, -1, HW_SQLITE_TRANSIENT);
	if (!is_org) {
		st->sql.bind_text(stmt, 12, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
	}

	int rc = st->sql.step(stmt);
	int changed = st->sql.changes(st->db);
	st->sql.finalize(stmt);

	if (rc != HW_SQLITE_DONE || changed == 0) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		pthread_mutex_unlock(&st->db_mu);
		cipher_input_free(&in);
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}

	sync_cipher_links_locked(st, claims->user_uuid, cipher_id, &in);
	touch_user_updated_locked(st, claims->user_uuid, now_sql);
	int fr = fetch_single_cipher_json_locked(st, claims->user_uuid, cipher_id, &out);
	if (fr == 1 && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
		fr = -1;
	}
	if (fr != 1) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);
	cipher_input_free(&in);

	if (fr != 1) {
		hw_buf_free(&out);
		return -1;
	}
	if (is_org) {
		vault_ws_notify_org(st, existing_org, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	}
	int r = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return r == 0 ? 1 : -1;
}

static int handle_cipher_soft_delete(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                     const char *cipher_id) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	char org_uuid[64] = "";

	pthread_mutex_lock(&st->db_mu);
	int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 1, org_uuid);
	if (acc != 0) {
		pthread_mutex_unlock(&st->db_mu);
		if (acc == -2) {
			return vault_resp_err(resp, 403, "You do not have permission to delete this cipher") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET deleted_at = ?1, updated_at = ?1 WHERE uuid = ?2", -1, &stmt,
	                       NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		return -1;
	}
	st->sql.bind_text(stmt, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
	int rc = st->sql.step(stmt);
	int changed = st->sql.changes(st->db);
	st->sql.finalize(stmt);
	if (rc == HW_SQLITE_DONE && changed > 0) touch_user_updated_locked(st, claims->user_uuid, now_sql);
	pthread_mutex_unlock(&st->db_mu);

	if (rc != HW_SQLITE_DONE || changed == 0) {
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	if (org_uuid[0]) {
		vault_ws_notify_org(st, org_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static void exec_delete_by_cipher_locked(vault_state *st, const char *sql, const char *cipher_id) {
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
		(void)st->sql.step(stmt);
		st->sql.finalize(stmt);
	}
}

static int handle_cipher_hard_delete(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                     const char *cipher_id) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	char org_uuid[64] = "";

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		return vault_resp_err(resp, 500, "Database transaction error") == 0 ? 1 : -1;
	}
	// Verify ownership or org edit access before removing dependent rows.
	int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 1, org_uuid);
	if (acc != 0) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		pthread_mutex_unlock(&st->db_mu);
		if (acc == -2) {
			return vault_resp_err(resp, 403, "You do not have permission to delete this cipher") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}

	exec_delete_by_cipher_locked(st, "DELETE FROM favorites WHERE cipher_uuid = ?1", cipher_id);
	exec_delete_by_cipher_locked(st, "DELETE FROM folders_ciphers WHERE cipher_uuid = ?1", cipher_id);
	exec_delete_by_cipher_locked(st, "DELETE FROM ciphers_collections WHERE cipher_uuid = ?1", cipher_id);
	exec_delete_by_cipher_locked(st, "DELETE FROM archives WHERE cipher_uuid = ?1", cipher_id);
	unlink_cipher_attachments_locked(st, cipher_id);
	exec_delete_by_cipher_locked(st, "DELETE FROM attachments WHERE cipher_uuid = ?1", cipher_id);

	int tx_ok = 0;
	sqlite3_stmt *del = NULL;
	if (st->sql.prepare_v2(st->db, "DELETE FROM ciphers WHERE uuid = ?1", -1, &del, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(del, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(del) == HW_SQLITE_DONE) tx_ok = 1;
		st->sql.finalize(del);
	}
	if (tx_ok) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
	}
	if (!tx_ok) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!tx_ok) return vault_resp_err(resp, 500, "Failed to delete cipher") == 0 ? 1 : -1;
	if (org_uuid[0]) {
		vault_ws_notify_org(st, org_uuid, claims->device_uuid, VAULT_UPD_CIPHER_DELETE, cipher_id);
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_DELETE, cipher_id);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_cipher_restore(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                 const char *cipher_id) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	char org_uuid[64] = "";
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&st->db_mu);
	int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 1, org_uuid);
	if (acc != 0) {
		pthread_mutex_unlock(&st->db_mu);
		hw_buf_free(&out);
		if (acc == -2) {
			return vault_resp_err(resp, 403, "You do not have permission to restore this cipher") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET deleted_at = NULL, updated_at = ?1 WHERE uuid = ?2", -1, &stmt,
	                       NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		hw_buf_free(&out);
		return -1;
	}
	st->sql.bind_text(stmt, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
	int rc = st->sql.step(stmt);
	int changed = st->sql.changes(st->db);
	st->sql.finalize(stmt);

	int fr = 0;
	if (rc == HW_SQLITE_DONE && changed > 0) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		fr = fetch_single_cipher_json_locked(st, claims->user_uuid, cipher_id, &out);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (rc != HW_SQLITE_DONE || changed == 0 || fr != 1) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	if (org_uuid[0]) {
		vault_ws_notify_org(st, org_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	}
	int r = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return r == 0 ? 1 : -1;
}

typedef struct uuid_list {
	char (*items)[37];
	size_t count;
	size_t cap;
} uuid_list;

static int uuid_list_push(uuid_list *l, const char uuid[37]) {
	if (l->count >= l->cap) {
		if (l->cap > SIZE_MAX / 2 / sizeof(*l->items)) return -1;
		size_t ncap = l->cap ? l->cap * 2 : 16;
		char(*ni)[37] = realloc(l->items, ncap * sizeof(*ni));
		if (!ni) return -1;
		l->items = ni;
		l->cap = ncap;
	}
	memcpy(l->items[l->count++], uuid, 37);
	return 0;
}

static int parse_bulk_ids(const hw_app_http_req *req, id_list *out) {
	memset(out, 0, sizeof(*out));
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return -1;

	size_t ids_len = 0;
	char *ids_raw = vault_json_get_raw(body, blen, "ids", &ids_len);
	if (!ids_raw || ids_len < 2 || ids_raw[0] != '[') {
		free(ids_raw);
		return -1;
	}

	const char *p = ids_raw + 1;
	const char *end = ids_raw + ids_len;
	const char *elem = NULL;
	size_t elen = 0;
	while (json_array_next(&p, end, &elem, &elen)) {
		if (out->count >= VAULT_IMPORT_MAX_ITEMS) {
			free(ids_raw);
			free(out->items);
			memset(out, 0, sizeof(*out));
			return -1;
		}
		if (elen < 2 || elem[0] != '"' || elem[elen - 1] != '"' || !valid_id_segment(elem + 1, elen - 2)) {
			free(ids_raw);
			free(out->items);
			memset(out, 0, sizeof(*out));
			return -1;
		}
		if (id_list_push(out, elem + 1, elen - 2) != 0) {
			free(ids_raw);
			free(out->items);
			memset(out, 0, sizeof(*out));
			return -1;
		}
	}
	free(ids_raw);
	return 0;
}

static int handle_ciphers_bulk_soft_delete(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                           const vault_claims *claims) {
	id_list ids;
	if (parse_bulk_ids(req, &ids) != 0) {
		return vault_resp_err(resp, 400, "Invalid cipher ids") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	int tx_ok = 1;
	int any_changed = 0;
	int any_user_changed = 0;
	id_list notify_orgs = {NULL, 0, 0};

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET deleted_at = ?1, updated_at = ?1 WHERE uuid = ?2", -1, &stmt,
		                       NULL) != HW_SQLITE_OK) {
			tx_ok = 0;
		} else {
			for (size_t i = 0; i < ids.count; i++) {
				char org_uuid[64] = "";
				if (check_cipher_access_locked(st, claims->user_uuid, ids.items[i], 1, org_uuid) != 0) continue;
				st->sql.reset(stmt);
				st->sql.clear_bindings(stmt);
				st->sql.bind_text(stmt, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, ids.items[i], -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) {
					tx_ok = 0;
					break;
				}
				if (st->sql.changes(st->db) > 0) {
					any_changed = 1;
					if (org_uuid[0]) {
						(void)id_list_push_unique(&notify_orgs, org_uuid);
					} else {
						any_user_changed = 1;
					}
				}
			}
			st->sql.finalize(stmt);
		}
		if (tx_ok) {
			if (any_changed) touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		}
		if (!tx_ok) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	free(ids.items);

	if (!tx_ok) {
		free(notify_orgs.items);
		return vault_resp_err(resp, 500, "Failed to delete ciphers") == 0 ? 1 : -1;
	}
	for (size_t i = 0; i < notify_orgs.count; i++) {
		vault_ws_notify_org(st, notify_orgs.items[i], claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	}
	free(notify_orgs.items);
	if (any_user_changed) {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_ciphers_bulk_hard_delete(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                           const vault_claims *claims) {
	id_list ids;
	if (parse_bulk_ids(req, &ids) != 0) {
		return vault_resp_err(resp, 400, "Invalid cipher ids") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	int tx_ok = 1;
	int any_changed = 0;
	int any_user_changed = 0;
	id_list notify_orgs = {NULL, 0, 0};

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		for (size_t i = 0; i < ids.count; i++) {
			char org_uuid[64] = "";
			if (check_cipher_access_locked(st, claims->user_uuid, ids.items[i], 1, org_uuid) != 0) continue;

			exec_delete_by_cipher_locked(st, "DELETE FROM favorites WHERE cipher_uuid = ?1", ids.items[i]);
			exec_delete_by_cipher_locked(st, "DELETE FROM folders_ciphers WHERE cipher_uuid = ?1", ids.items[i]);
			exec_delete_by_cipher_locked(st, "DELETE FROM ciphers_collections WHERE cipher_uuid = ?1", ids.items[i]);
			exec_delete_by_cipher_locked(st, "DELETE FROM archives WHERE cipher_uuid = ?1", ids.items[i]);
			unlink_cipher_attachments_locked(st, ids.items[i]);
			exec_delete_by_cipher_locked(st, "DELETE FROM attachments WHERE cipher_uuid = ?1", ids.items[i]);

			sqlite3_stmt *del = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM ciphers WHERE uuid = ?1", -1, &del, NULL) != HW_SQLITE_OK) {
				tx_ok = 0;
				break;
			}
			st->sql.bind_text(del, 1, ids.items[i], -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(del) != HW_SQLITE_DONE) {
				st->sql.finalize(del);
				tx_ok = 0;
				break;
			}
			if (st->sql.changes(st->db) > 0) {
				any_changed = 1;
				if (org_uuid[0]) {
					(void)id_list_push_unique(&notify_orgs, org_uuid);
				} else {
					any_user_changed = 1;
				}
			}
			st->sql.finalize(del);
		}
		if (tx_ok) {
			if (any_changed) touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		}
		if (!tx_ok) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	free(ids.items);

	if (!tx_ok) {
		free(notify_orgs.items);
		return vault_resp_err(resp, 500, "Failed to delete ciphers") == 0 ? 1 : -1;
	}
	for (size_t i = 0; i < notify_orgs.count; i++) {
		vault_ws_notify_org(st, notify_orgs.items[i], claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	}
	free(notify_orgs.items);
	if (any_user_changed) {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_ciphers_bulk_restore(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       const vault_claims *claims) {
	id_list ids;
	if (parse_bulk_ids(req, &ids) != 0) {
		return vault_resp_err(resp, 400, "Invalid cipher ids") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		free(ids.items);
		return -1;
	}

	int tx_ok = 1;
	int any_changed = 0;
	int any_user_changed = 0;
	int first = 1;
	id_list notify_orgs = {NULL, 0, 0};

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET deleted_at = NULL, updated_at = ?1 WHERE uuid = ?2", -1,
		                       &stmt, NULL) != HW_SQLITE_OK) {
			tx_ok = 0;
		} else {
			for (size_t i = 0; i < ids.count; i++) {
				char org_uuid[64] = "";
				if (check_cipher_access_locked(st, claims->user_uuid, ids.items[i], 1, org_uuid) != 0) continue;
				st->sql.reset(stmt);
				st->sql.clear_bindings(stmt);
				st->sql.bind_text(stmt, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, ids.items[i], -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) {
					tx_ok = 0;
					break;
				}
				if (st->sql.changes(st->db) > 0) {
					any_changed = 1;
					if (org_uuid[0]) {
						(void)id_list_push_unique(&notify_orgs, org_uuid);
					} else {
						any_user_changed = 1;
					}
					if (!first && buf_append_lit(&out, ",") != 0) {
						tx_ok = 0;
						break;
					}
					first = 0;
					if (fetch_single_cipher_json_locked(st, claims->user_uuid, ids.items[i], &out) != 1) {
						tx_ok = 0;
						break;
					}
				}
			}
			st->sql.finalize(stmt);
		}
		if (tx_ok) {
			if (any_changed) touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		}
		if (!tx_ok) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	free(ids.items);

	if (!tx_ok || buf_append_lit(&out, "],\"object\":\"list\",\"continuationToken\":null}") != 0) {
		free(notify_orgs.items);
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Failed to restore ciphers") == 0 ? 1 : -1;
	}
	for (size_t i = 0; i < notify_orgs.count; i++) {
		vault_ws_notify_org(st, notify_orgs.items[i], claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	}
	free(notify_orgs.items);
	if (any_user_changed) {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_ciphers_move(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                               const vault_claims *claims) {
	id_list ids;
	if (parse_bulk_ids(req, &ids) != 0) {
		return vault_resp_err(resp, 400, "Invalid cipher ids") == 0 ? 1 : -1;
	}
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	char folder_id[64] = "";
	int has_folder = (vault_json_get_str(body, blen, "folderId", folder_id, sizeof(folder_id)) == 0 && folder_id[0]);
	if (has_folder && !valid_id_segment(folder_id, strlen(folder_id))) {
		free(ids.items);
		return vault_resp_err(resp, 400, "Invalid folderId") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	int tx_ok = 1;
	int folder_missing = 0;
	int any_changed = 0;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		if (has_folder) {
			sqlite3_stmt *fchk = NULL;
			int fowned = 0;
			if (st->sql.prepare_v2(st->db, "SELECT 1 FROM folders WHERE uuid = ?1 AND user_uuid = ?2", -1, &fchk,
			                       NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(fchk, 1, folder_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(fchk, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
				fowned = (st->sql.step(fchk) == HW_SQLITE_ROW);
				st->sql.finalize(fchk);
			}
			if (!fowned) {
				folder_missing = 1;
				tx_ok = 0;
			}
		}

		for (size_t i = 0; tx_ok && i < ids.count; i++) {
			if (check_cipher_access_locked(st, claims->user_uuid, ids.items[i], 0, NULL) != 0) continue;

			sqlite3_stmt *del = NULL;
			if (st->sql.prepare_v2(st->db,
			                       "DELETE FROM folders_ciphers WHERE cipher_uuid = ?1 AND "
			                       "folder_uuid IN (SELECT uuid FROM folders WHERE user_uuid = ?2)",
			                       -1, &del, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(del, 1, ids.items[i], -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(del, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
				(void)st->sql.step(del);
				st->sql.finalize(del);
			}
			if (has_folder) {
				sqlite3_stmt *ins = NULL;
				if (st->sql.prepare_v2(
				        st->db, "INSERT OR IGNORE INTO folders_ciphers (cipher_uuid, folder_uuid) VALUES (?1, ?2)", -1,
				        &ins, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(ins, 1, ids.items[i], -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(ins, 2, folder_id, -1, HW_SQLITE_TRANSIENT);
					(void)st->sql.step(ins);
					st->sql.finalize(ins);
				}
			}
			sqlite3_stmt *upd = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET updated_at = ?1 WHERE uuid = ?2 AND user_uuid = ?3", -1,
			                       &upd, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(upd, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 2, ids.items[i], -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 3, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
				(void)st->sql.step(upd);
				st->sql.finalize(upd);
			}
			any_changed = 1;
		}
		if (tx_ok) {
			if (any_changed) touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		}
		if (!tx_ok) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	free(ids.items);

	if (folder_missing) return vault_resp_err(resp, 404, "Folder not found") == 0 ? 1 : -1;
	if (!tx_ok) return vault_resp_err(resp, 500, "Failed to move ciphers") == 0 ? 1 : -1;
	if (any_changed) vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_ciphers_purge(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                const vault_claims *claims) {
	if (!req->body || req->body_len == 0) {
		return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;
	}
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;

	char org_id[64] = "";
	if (vault_json_get_str(body, blen, "organizationId", org_id, sizeof(org_id)) == 0 && org_id[0]) {
		return vault_resp_err(resp, 400, "Organization purge is not supported") == 0 ? 1 : -1;
	}

	char pw_hash[512] = "";
	if (vault_json_get_str(body, blen, "masterPasswordHash", pw_hash, sizeof(pw_hash)) != 0 || !pw_hash[0] ||
	    !vault_verify_user_password(st, claims->user_uuid, pw_hash)) {
		return vault_resp_err(resp, 400, "Invalid password") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	int tx_ok = 1;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		// Unlink attachment files for all personal ciphers first.
		sqlite3_stmt *q = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT uuid FROM ciphers WHERE user_uuid = ?1 AND organization_uuid IS NULL",
		                       -1, &q, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(q, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			while (st->sql.step(q) == HW_SQLITE_ROW) {
				const char *cid = col_text_or_null(st, q, 0);
				if (cid) unlink_cipher_attachments_locked(st, cid);
			}
			st->sql.finalize(q);
		}

		static const char *const del_sqls[] = {
		    "DELETE FROM attachments WHERE cipher_uuid IN "
		    "(SELECT uuid FROM ciphers WHERE user_uuid = ?1 AND organization_uuid IS NULL)",
		    "DELETE FROM favorites WHERE user_uuid = ?1",
		    "DELETE FROM archives WHERE user_uuid = ?1",
		    "DELETE FROM folders_ciphers WHERE folder_uuid IN (SELECT uuid FROM folders WHERE user_uuid = ?1) "
		    "OR cipher_uuid IN (SELECT uuid FROM ciphers WHERE user_uuid = ?1 AND organization_uuid IS NULL)",
		    "DELETE FROM ciphers_collections WHERE cipher_uuid IN "
		    "(SELECT uuid FROM ciphers WHERE user_uuid = ?1 AND organization_uuid IS NULL)",
		    "DELETE FROM ciphers WHERE user_uuid = ?1 AND organization_uuid IS NULL",
		    "DELETE FROM folders WHERE user_uuid = ?1",
		};
		for (size_t i = 0; i < sizeof(del_sqls) / sizeof(del_sqls[0]); i++) {
			sqlite3_stmt *ds = NULL;
			if (st->sql.prepare_v2(st->db, del_sqls[i], -1, &ds, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(ds, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(ds) != HW_SQLITE_DONE) tx_ok = 0;
				st->sql.finalize(ds);
			}
			if (!tx_ok) break;
		}
		if (tx_ok) {
			touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		}
		if (!tx_ok) {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!tx_ok) return vault_resp_err(resp, 500, "Failed to purge vault") == 0 ? 1 : -1;
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_cipher_partial(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 const vault_claims *claims, const char *cipher_id) {
	if (!req->body || req->body_len == 0) {
		return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;
	}
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;

	size_t rflen = 0;
	char *raw_folder = vault_json_get_raw(body, blen, "folderId", &rflen);
	int has_folder_key = (raw_folder != NULL);
	free(raw_folder);

	char folder_id[64] = "";
	int has_folder_val = 0;
	if (has_folder_key && vault_json_get_str(body, blen, "folderId", folder_id, sizeof(folder_id)) == 0 &&
	    folder_id[0]) {
		if (!valid_id_segment(folder_id, strlen(folder_id))) {
			return vault_resp_err(resp, 400, "Invalid folderId") == 0 ? 1 : -1;
		}
		has_folder_val = 1;
	}

	int fav = 0;
	int has_fav = (vault_json_get_bool(body, blen, "favorite", &fav) == 0);

	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);
	int access_err = 0;
	int tx_ok = 1;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 0, NULL);
		if (acc != 0) {
			access_err = acc;
			tx_ok = 0;
		} else {
			if (has_folder_key) {
				sqlite3_stmt *del = NULL;
				if (st->sql.prepare_v2(st->db,
				                       "DELETE FROM folders_ciphers WHERE cipher_uuid = ?1 AND "
				                       "folder_uuid IN (SELECT uuid FROM folders WHERE user_uuid = ?2)",
				                       -1, &del, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(del, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(del, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
					(void)st->sql.step(del);
					st->sql.finalize(del);
				}
				if (has_folder_val) {
					sqlite3_stmt *ins = NULL;
					if (st->sql.prepare_v2(st->db,
					                       "INSERT OR IGNORE INTO folders_ciphers (cipher_uuid, folder_uuid) "
					                       "SELECT ?1, uuid FROM folders WHERE uuid = ?2 AND user_uuid = ?3",
					                       -1, &ins, NULL) == HW_SQLITE_OK) {
						st->sql.bind_text(ins, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_text(ins, 2, folder_id, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_text(ins, 3, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
						(void)st->sql.step(ins);
						st->sql.finalize(ins);
					}
				}
			}
			if (has_fav) {
				sqlite3_stmt *fstmt = NULL;
				const char *fsql = fav ? "INSERT OR IGNORE INTO favorites (user_uuid, cipher_uuid) VALUES (?1, ?2)"
				                       : "DELETE FROM favorites WHERE user_uuid = ?1 AND cipher_uuid = ?2";
				if (st->sql.prepare_v2(st->db, fsql, -1, &fstmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(fstmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(fstmt, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
					(void)st->sql.step(fstmt);
					st->sql.finalize(fstmt);
				}
			}
			sqlite3_stmt *upd = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET updated_at = ?1 WHERE uuid = ?2 AND user_uuid = ?3", -1,
			                       &upd, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(upd, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 3, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
				(void)st->sql.step(upd);
				st->sql.finalize(upd);
			}
			touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (fetch_single_cipher_json_locked(st, claims->user_uuid, cipher_id, &out) != 1) {
				tx_ok = 0;
			}
		}
		if (tx_ok && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		if (!tx_ok) (void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (access_err != 0) {
		hw_buf_free(&out);
		if (access_err == -2) {
			return vault_resp_err(resp, 403, "You do not have permission to access this cipher") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	if (!tx_ok) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Failed to update cipher") == 0 ? 1 : -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_cipher_archive_single(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                        const char *cipher_id, int archive) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);
	int access_err = 0;
	int tx_ok = 1;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 0, NULL);
		if (acc != 0) {
			access_err = acc;
			tx_ok = 0;
		} else {
			sqlite3_stmt *astmt = NULL;
			if (archive) {
				if (st->sql.prepare_v2(
				        st->db,
				        "INSERT OR REPLACE INTO archives (cipher_uuid, user_uuid, archived_at) VALUES (?1, ?2, ?3)", -1,
				        &astmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(astmt, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(astmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(astmt, 3, now_sql, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(astmt) != HW_SQLITE_DONE) tx_ok = 0;
					st->sql.finalize(astmt);
				} else {
					tx_ok = 0;
				}
			} else {
				if (st->sql.prepare_v2(st->db, "DELETE FROM archives WHERE cipher_uuid = ?1 AND user_uuid = ?2", -1,
				                       &astmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(astmt, 1, cipher_id, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(astmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(astmt) != HW_SQLITE_DONE) tx_ok = 0;
					st->sql.finalize(astmt);
				} else {
					tx_ok = 0;
				}
			}
			if (tx_ok) {
				sqlite3_stmt *upd = NULL;
				if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET updated_at = ?1 WHERE uuid = ?2 AND user_uuid = ?3",
				                       -1, &upd, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(upd, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(upd, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(upd, 3, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
					(void)st->sql.step(upd);
					st->sql.finalize(upd);
				}
				touch_user_updated_locked(st, claims->user_uuid, now_sql);
				if (fetch_single_cipher_json_locked(st, claims->user_uuid, cipher_id, &out) != 1) tx_ok = 0;
			}
		}
		if (tx_ok && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		if (!tx_ok) (void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (access_err != 0) {
		hw_buf_free(&out);
		if (access_err == -2) {
			return vault_resp_err(resp, 403, "You do not have permission to access this cipher") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	if (!tx_ok) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Failed to update archive state") == 0 ? 1 : -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_ciphers_archive_bulk(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       const vault_claims *claims, int archive) {
	id_list ids;
	if (parse_bulk_ids(req, &ids) != 0) {
		return vault_resp_err(resp, 400, "Invalid cipher ids") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		free(ids.items);
		return -1;
	}

	int tx_ok = 1;
	int any_changed = 0;
	int first = 1;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		for (size_t i = 0; tx_ok && i < ids.count; i++) {
			if (check_cipher_access_locked(st, claims->user_uuid, ids.items[i], 0, NULL) != 0) continue;

			sqlite3_stmt *astmt = NULL;
			if (archive) {
				if (st->sql.prepare_v2(
				        st->db,
				        "INSERT OR REPLACE INTO archives (cipher_uuid, user_uuid, archived_at) VALUES (?1, ?2, ?3)", -1,
				        &astmt, NULL) != HW_SQLITE_OK) {
					tx_ok = 0;
					break;
				}
				st->sql.bind_text(astmt, 1, ids.items[i], -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(astmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(astmt, 3, now_sql, -1, HW_SQLITE_TRANSIENT);
			} else {
				if (st->sql.prepare_v2(st->db, "DELETE FROM archives WHERE cipher_uuid = ?1 AND user_uuid = ?2", -1,
				                       &astmt, NULL) != HW_SQLITE_OK) {
					tx_ok = 0;
					break;
				}
				st->sql.bind_text(astmt, 1, ids.items[i], -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(astmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			}
			if (st->sql.step(astmt) != HW_SQLITE_DONE) tx_ok = 0;
			st->sql.finalize(astmt);
			if (!tx_ok) break;

			sqlite3_stmt *upd = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET updated_at = ?1 WHERE uuid = ?2 AND user_uuid = ?3", -1,
			                       &upd, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(upd, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 2, ids.items[i], -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 3, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
				(void)st->sql.step(upd);
				st->sql.finalize(upd);
			}
			any_changed = 1;
			if (!first && buf_append_lit(&out, ",") != 0) {
				tx_ok = 0;
				break;
			}
			first = 0;
			if (fetch_single_cipher_json_locked(st, claims->user_uuid, ids.items[i], &out) != 1) {
				tx_ok = 0;
				break;
			}
		}
		if (tx_ok) {
			if (any_changed) touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		}
		if (!tx_ok) (void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);
	free(ids.items);

	if (!tx_ok || buf_append_lit(&out, "],\"object\":\"list\",\"continuationToken\":null}") != 0) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Failed to update archive state") == 0 ? 1 : -1;
	}
	if (any_changed) vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_CIPHERS, NULL);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

// ---- Cipher Attachments -----------------------------------------------------------------------

static int handle_attachment_create_v2(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       const vault_claims *claims, const char *cipher_id) {
	if (!req->body || req->body_len == 0) {
		return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;
	}
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;

	char *file_name = NULL;
	char *akey = NULL;
	int fn_rc = vault_json_get_str_alloc(body, blen, "fileName", &file_name, NULL);
	if (fn_rc != 0 || !file_name || !file_name[0]) {
		free(file_name);
		return vault_resp_err(resp, 400, "fileName is required") == 0 ? 1 : -1;
	}
	if (vault_json_get_str_alloc(body, blen, "key", &akey, NULL) < 0) {
		free(file_name);
		return -1;
	}
	int64_t file_size = 0;
	(void)vault_json_get_int(body, blen, "fileSize", &file_size);
	if (file_size < 0) file_size = 0;

	char aid[33];
	if (random_hex32(aid) != 0) {
		free(file_name);
		free(akey);
		return vault_resp_err(resp, 500, "Failed to generate attachment id") == 0 ? 1 : -1;
	}

	hw_buf cipher_buf;
	hw_buf_init(&cipher_buf);
	int access_err = 0;
	int tx_ok = 1;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 1, NULL);
		if (acc != 0) {
			access_err = acc;
			tx_ok = 0;
		} else {
			sqlite3_stmt *ins = NULL;
			if (st->sql.prepare_v2(
			        st->db,
			        "INSERT INTO attachments (id, cipher_uuid, file_name, file_size, akey) VALUES (?1, ?2, ?3, ?4, ?5)",
			        -1, &ins, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(ins, 1, aid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(ins, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(ins, 3, file_name, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_int64(ins, 4, file_size);
				if (akey && akey[0]) {
					st->sql.bind_text(ins, 5, akey, -1, HW_SQLITE_TRANSIENT);
				} else {
					st->sql.bind_null(ins, 5);
				}
				if (st->sql.step(ins) != HW_SQLITE_DONE) tx_ok = 0;
				st->sql.finalize(ins);
			} else {
				tx_ok = 0;
			}
			if (tx_ok && fetch_single_cipher_json_locked(st, claims->user_uuid, cipher_id, &cipher_buf) != 1) {
				tx_ok = 0;
			}
		}
		if (tx_ok && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		if (!tx_ok) (void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);
	free(file_name);
	free(akey);

	if (access_err != 0) {
		hw_buf_free(&cipher_buf);
		if (access_err == -2) {
			return vault_resp_err(resp, 403, "You do not have permission to edit this cipher") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	if (!tx_ok) {
		hw_buf_free(&cipher_buf);
		return vault_resp_err(resp, 500, "Failed to create attachment") == 0 ? 1 : -1;
	}

	char upload_url[256];
	snprintf(upload_url, sizeof(upload_url), "/ciphers/%s/attachment/%s", cipher_id, aid);

	hw_buf out;
	hw_buf_init(&out);
	int ok = (buf_append_lit(&out, "{") == 0 && vault_json_kv_str(&out, "attachmentId", aid, 0) == 0 &&
	          vault_json_kv_str(&out, "url", upload_url, 1) == 0 &&
	          vault_json_kv_int(&out, "fileUploadType", 0, 1) == 0 &&
	          buf_append_lit(&out, ",\"cipherResponse\":") == 0 &&
	          hw_buf_append(&out, hw_buf_head(&cipher_buf), hw_buf_avail(&cipher_buf)) == 0 &&
	          buf_append_lit(&out, ",\"cipherMiniResponse\":") == 0 &&
	          hw_buf_append(&out, hw_buf_head(&cipher_buf), hw_buf_avail(&cipher_buf)) == 0 &&
	          vault_json_kv_str(&out, "object", "attachment-fileUpload", 1) == 0 && buf_append_lit(&out, "}") == 0);
	hw_buf_free(&cipher_buf);
	if (!ok) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_attachment_upload(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                    const vault_claims *claims, const char *cipher_id, const char *aid) {
	char org_uuid[64] = "";
	int att_exists = 0;
	pthread_mutex_lock(&st->db_mu);
	int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 1, org_uuid);
	if (acc == 0) {
		sqlite3_stmt *chk = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT 1 FROM attachments WHERE id = ?1 AND cipher_uuid = ?2", -1, &chk,
		                       NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(chk, 1, aid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(chk, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
			att_exists = (st->sql.step(chk) == HW_SQLITE_ROW);
			st->sql.finalize(chk);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	if (acc == -2) {
		return vault_resp_err(resp, 403, "You do not have permission to edit this cipher") == 0 ? 1 : -1;
	}
	if (acc != 0 || !att_exists) {
		return vault_resp_err(resp, 404, "Attachment doesn't exist") == 0 ? 1 : -1;
	}

	const uint8_t *fdata = NULL;
	size_t flen = 0;
	if (parse_upload_body(req, &fdata, &flen) != 0) {
		return vault_resp_err(resp, 400, "Invalid attachment upload payload") == 0 ? 1 : -1;
	}
	if (write_binary_file(st->attachments_dir, cipher_id, aid, fdata, flen) != 0) {
		return vault_resp_err(resp, 500, "Failed to write attachment") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		sqlite3_stmt *u1 = NULL;
		if (st->sql.prepare_v2(st->db, "UPDATE attachments SET file_size = ?1 WHERE id = ?2 AND cipher_uuid = ?3", -1,
		                       &u1, NULL) == HW_SQLITE_OK) {
			st->sql.bind_int64(u1, 1, (int64_t)flen);
			st->sql.bind_text(u1, 2, aid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(u1, 3, cipher_id, -1, HW_SQLITE_TRANSIENT);
			(void)st->sql.step(u1);
			st->sql.finalize(u1);
		}
		sqlite3_stmt *u2 = NULL;
		if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET updated_at = ?1 WHERE uuid = ?2", -1, &u2, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(u2, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(u2, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
			(void)st->sql.step(u2);
			st->sql.finalize(u2);
		}
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		(void)st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (org_uuid[0]) {
		vault_ws_notify_org(st, org_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_attachment_get(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                 const char *cipher_id, const char *aid) {
	hw_buf out;
	hw_buf_init(&out);
	int found = 0;

	pthread_mutex_lock(&st->db_mu);
	int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 0, NULL);
	if (acc == 0) {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "SELECT id, file_name, file_size, akey FROM attachments "
		                       "WHERE id = ?1 AND cipher_uuid = ?2",
		                       -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, aid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				const char *id_col = col_text_or_null(st, stmt, 0);
				const char *fname = col_text_or_null(st, stmt, 1);
				int64_t fsize = st->sql.column_int64(stmt, 2);
				const char *akey = col_text_or_null(st, stmt, 3);
				if (build_attachment_json(st, &out, cipher_id, id_col, fname, fsize, akey) == 0) found = 1;
			}
			st->sql.finalize(stmt);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (acc == -2) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 403, "You do not have permission to access this cipher") == 0 ? 1 : -1;
	}
	if (acc != 0 || !found) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Attachment doesn't exist") == 0 ? 1 : -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_attachment_download(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      const char *cipher_id, const char *aid) {
	vault_claims claims;
	memset(&claims, 0, sizeof(claims));
	int authed = (vault_jwt_verify_request(st, req, &claims) == 0);
	if (!authed && req->query && req->query[0]) {
		char tok[4096] = "";
		if (query_get_param_api(req->query, "token", tok, sizeof(tok)) == 0 && tok[0]) {
			authed = (vault_jwt_verify_token(st, tok, &claims) == 0);
		}
	}
	if (!authed) {
		return vault_resp_err(resp, 401, "Unauthorized") == 0 ? 1 : -1;
	}

	int att_exists = 0;
	pthread_mutex_lock(&st->db_mu);
	int acc = check_cipher_access_locked(st, claims.user_uuid, cipher_id, 0, NULL);
	if (acc == 0) {
		sqlite3_stmt *chk = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT 1 FROM attachments WHERE id = ?1 AND cipher_uuid = ?2", -1, &chk,
		                       NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(chk, 1, aid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(chk, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
			att_exists = (st->sql.step(chk) == HW_SQLITE_ROW);
			st->sql.finalize(chk);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	if (acc == -2) {
		return vault_resp_err(resp, 403, "You do not have permission to access this cipher") == 0 ? 1 : -1;
	}
	if (acc != 0 || !att_exists) {
		return vault_resp_err(resp, 404, "Attachment doesn't exist") == 0 ? 1 : -1;
	}

	char fpath[900];
	if (fmt_path3(fpath, sizeof(fpath), st->attachments_dir, cipher_id, aid) < 0) {
		return vault_resp_err(resp, 400, "Invalid attachment path") == 0 ? 1 : -1;
	}
	return read_binary_file_resp(fpath, resp);
}

static int handle_attachment_delete(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                    const char *cipher_id, const char *aid) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	char org_uuid[64] = "";
	int deleted = 0;
	int access_err = 0;
	int tx_ok = 1;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		tx_ok = 0;
	} else {
		int acc = check_cipher_access_locked(st, claims->user_uuid, cipher_id, 1, org_uuid);
		if (acc != 0) {
			access_err = acc;
			tx_ok = 0;
		} else {
			sqlite3_stmt *del = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM attachments WHERE id = ?1 AND cipher_uuid = ?2", -1, &del,
			                       NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(del, 1, aid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(del, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(del) == HW_SQLITE_DONE) deleted = st->sql.changes(st->db);
				st->sql.finalize(del);
			}
			if (deleted > 0) {
				sqlite3_stmt *upd = NULL;
				if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET updated_at = ?1 WHERE uuid = ?2", -1, &upd, NULL) ==
				    HW_SQLITE_OK) {
					st->sql.bind_text(upd, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(upd, 2, cipher_id, -1, HW_SQLITE_TRANSIENT);
					(void)st->sql.step(upd);
					st->sql.finalize(upd);
				}
				touch_user_updated_locked(st, claims->user_uuid, now_sql);
			}
		}
		if (tx_ok && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
		if (!tx_ok) (void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (access_err != 0) {
		if (access_err == -2) {
			return vault_resp_err(resp, 403, "You do not have permission to edit this cipher") == 0 ? 1 : -1;
		}
		return vault_resp_err(resp, 404, "Cipher doesn't exist") == 0 ? 1 : -1;
	}
	if (!tx_ok) return vault_resp_err(resp, 500, "Failed to delete attachment") == 0 ? 1 : -1;
	if (deleted == 0) return vault_resp_err(resp, 404, "Attachment doesn't exist") == 0 ? 1 : -1;

	char fpath[900];
	if (fmt_path3(fpath, sizeof(fpath), st->attachments_dir, cipher_id, aid) > 0) (void)unlink(fpath);

	if (org_uuid[0]) {
		vault_ws_notify_org(st, org_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cipher_id);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int json_raw_is_null_or_array(const char *raw, size_t len) {
	if (!raw) return 1;
	if (len == 4 && memcmp(raw, "null", 4) == 0) return 1;
	return (len >= 2 && raw[0] == '[' && raw[len - 1] == ']');
}

static int handle_ciphers_import(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 const vault_claims *claims) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) {
		return vault_resp_err(resp, 400, "Empty import body") == 0 ? 1 : -1;
	}
	const char *bp = skip_ws(body, body + blen);
	if (bp >= body + blen || *bp != '{') {
		return vault_resp_err(resp, 400, "Invalid import payload") == 0 ? 1 : -1;
	}

	size_t folders_len = 0;
	char *folders_raw = vault_json_get_raw(body, blen, "folders", &folders_len);
	size_t ciphers_len = 0;
	char *ciphers_raw = vault_json_get_raw(body, blen, "ciphers", &ciphers_len);
	size_t rels_len = 0;
	char *rels_raw = vault_json_get_raw(body, blen, "folderRelationships", &rels_len);

	if (!json_raw_is_null_or_array(folders_raw, folders_len) || !json_raw_is_null_or_array(ciphers_raw, ciphers_len) ||
	    !json_raw_is_null_or_array(rels_raw, rels_len)) {
		free(folders_raw);
		free(ciphers_raw);
		free(rels_raw);
		return vault_resp_err(resp, 400, "Invalid import payload") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);

	uuid_list folder_ids = {NULL, 0, 0};
	uuid_list cipher_ids = {NULL, 0, 0};
	int tx_ok = 1;
	const char *bad_msg = NULL;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		free(folders_raw);
		free(ciphers_raw);
		free(rels_raw);
		return vault_resp_err(resp, 500, "Database transaction error") == 0 ? 1 : -1;
	}

	// 1. Import folders
	if (folders_raw && folders_len >= 2 && folders_raw[0] == '[') {
		const char *p = folders_raw + 1;
		const char *end = folders_raw + folders_len;
		const char *elem = NULL;
		size_t elen = 0;
		while (tx_ok && json_array_next(&p, end, &elem, &elen)) {
			if (folder_ids.count >= VAULT_IMPORT_MAX_ITEMS) {
				bad_msg = "Import exceeds maximum item limit";
				tx_ok = 0;
				break;
			}
			char *fname = NULL;
			if (elen < 2 || elem[0] != '{' || vault_json_get_str_alloc(elem, elen, "name", &fname, NULL) != 0 ||
			    !fname) {
				free(fname);
				bad_msg = "Invalid folder in import payload";
				tx_ok = 0;
				break;
			}
			char fuuid[37];
			vault_uuid_v4(fuuid);
			sqlite3_stmt *stmt = NULL;
			if (st->sql.prepare_v2(
			        st->db,
			        "INSERT INTO folders (uuid, created_at, updated_at, user_uuid, name) VALUES (?1, ?2, ?3, ?4, ?5)",
			        -1, &stmt, NULL) != HW_SQLITE_OK) {
				free(fname);
				tx_ok = 0;
				break;
			}
			st->sql.bind_text(stmt, 1, fuuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, now_sql, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, now_sql, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 4, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 5, fname, -1, HW_SQLITE_TRANSIENT);
			free(fname);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) tx_ok = 0;
			st->sql.finalize(stmt);
			if (tx_ok && uuid_list_push(&folder_ids, fuuid) != 0) tx_ok = 0;
		}
	}

	// 2. Import ciphers
	if (tx_ok && ciphers_raw && ciphers_len >= 2 && ciphers_raw[0] == '[') {
		const char *p = ciphers_raw + 1;
		const char *end = ciphers_raw + ciphers_len;
		const char *elem = NULL;
		size_t elen = 0;
		while (tx_ok && json_array_next(&p, end, &elem, &elen)) {
			if (cipher_ids.count >= VAULT_IMPORT_MAX_ITEMS) {
				bad_msg = "Import exceeds maximum item limit";
				tx_ok = 0;
				break;
			}
			cipher_input in;
			if (elen < 2 || elem[0] != '{' || parse_cipher_input(elem, elen, &in) != 0) {
				bad_msg = "Invalid cipher in import payload";
				tx_ok = 0;
				break;
			}
			char cuuid[37];
			if (insert_cipher_locked(st, claims->user_uuid, NULL, &in, now_sql, cuuid) != 0) {
				tx_ok = 0;
			}
			cipher_input_free(&in);
			if (tx_ok && uuid_list_push(&cipher_ids, cuuid) != 0) tx_ok = 0;
		}
	}

	// 3. Apply folderRelationships: [{"key": cipher_idx, "value": folder_idx}, ...]
	if (tx_ok && rels_raw && rels_len >= 2 && rels_raw[0] == '[') {
		const char *p = rels_raw + 1;
		const char *end = rels_raw + rels_len;
		const char *elem = NULL;
		size_t elen = 0;
		while (tx_ok && json_array_next(&p, end, &elem, &elen)) {
			int64_t cidx = -1;
			int64_t fidx = -1;
			if (vault_json_get_int(elem, elen, "key", &cidx) == 0 &&
			    vault_json_get_int(elem, elen, "value", &fidx) == 0 && cidx >= 0 && (size_t)cidx < cipher_ids.count &&
			    fidx >= 0 && (size_t)fidx < folder_ids.count) {
				sqlite3_stmt *stmt = NULL;
				if (st->sql.prepare_v2(
				        st->db, "INSERT OR IGNORE INTO folders_ciphers (cipher_uuid, folder_uuid) VALUES (?1, ?2)", -1,
				        &stmt, NULL) != HW_SQLITE_OK) {
					tx_ok = 0;
					break;
				}
				st->sql.bind_text(stmt, 1, cipher_ids.items[cidx], -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, folder_ids.items[fidx], -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) tx_ok = 0;
				st->sql.finalize(stmt);
				if (!tx_ok) break;
			}
		}
	}

	if (tx_ok) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
	}
	if (!tx_ok) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);

	free(folder_ids.items);
	free(cipher_ids.items);
	free(folders_raw);
	free(ciphers_raw);
	free(rels_raw);

	if (!tx_ok) {
		if (bad_msg) return vault_resp_err(resp, 400, bad_msg) == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Import failed") == 0 ? 1 : -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

// ---- Folders CRUD -----------------------------------------------------------------------------

static int handle_folders_list(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims) {
	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "SELECT uuid, name, updated_at FROM folders WHERE user_uuid = ?1 ORDER BY created_at", -1,
	                       &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		int first = 1;
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			if (!first && buf_append_lit(&out, ",") != 0) {
				st->sql.finalize(stmt);
				pthread_mutex_unlock(&st->db_mu);
				hw_buf_free(&out);
				return -1;
			}
			first = 0;
			if (build_folder_json(st, stmt, &out) != 0) {
				st->sql.finalize(stmt);
				pthread_mutex_unlock(&st->db_mu);
				hw_buf_free(&out);
				return -1;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (buf_append_lit(&out, "],\"object\":\"list\",\"continuationToken\":null}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_folder_get(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                             const char *folder_id) {
	hw_buf out;
	hw_buf_init(&out);
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	int found = 0;
	if (st->sql.prepare_v2(st->db, "SELECT uuid, name, updated_at FROM folders WHERE uuid = ?1 AND user_uuid = ?2", -1,
	                       &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, folder_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			if (build_folder_json(st, stmt, &out) == 0) found = 1;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!found) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Folder not found") == 0 ? 1 : -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_folder_create(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                const vault_claims *claims) {
	char name[2048] = "";
	if (!req->body || vault_json_get_str((const char *)req->body, req->body_len, "name", name, sizeof(name)) != 0 ||
	    !name[0]) {
		return vault_resp_err(resp, 400, "Folder name is required") == 0 ? 1 : -1;
	}

	char fuuid[37];
	vault_uuid_v4(fuuid);
	char now_sql[32];
	vault_now_sqlite(now_sql);
	char rev_iso[40];
	vault_sqlite_to_iso8601(now_sql, rev_iso);

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	int ok = 0;
	if (st->sql.prepare_v2(
	        st->db, "INSERT INTO folders (uuid, created_at, updated_at, user_uuid, name) VALUES (?1, ?2, ?3, ?4, ?5)",
	        -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, fuuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, now_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 3, now_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 4, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 5, name, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) ok = 1;
		st->sql.finalize(stmt);
	}
	if (ok) touch_user_updated_locked(st, claims->user_uuid, now_sql);
	pthread_mutex_unlock(&st->db_mu);

	if (!ok) return vault_resp_err(resp, 500, "Failed to create folder") == 0 ? 1 : -1;

	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", fuuid, 0) != 0 ||
	    vault_json_kv_str(&out, "name", name, 1) != 0 || vault_json_kv_str(&out, "revisionDate", rev_iso, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "folder", 1) != 0 || buf_append_lit(&out, "}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_FOLDER_CREATE, fuuid);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_folder_update(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                const vault_claims *claims, const char *folder_id) {
	char name[2048] = "";
	if (!req->body || vault_json_get_str((const char *)req->body, req->body_len, "name", name, sizeof(name)) != 0 ||
	    !name[0]) {
		return vault_resp_err(resp, 400, "Folder name is required") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	char rev_iso[40];
	vault_sqlite_to_iso8601(now_sql, rev_iso);

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	int changed = 0;
	if (st->sql.prepare_v2(st->db, "UPDATE folders SET name = ?1, updated_at = ?2 WHERE uuid = ?3 AND user_uuid = ?4",
	                       -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, name, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, now_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 3, folder_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 4, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) changed = st->sql.changes(st->db);
		st->sql.finalize(stmt);
	}
	if (changed > 0) touch_user_updated_locked(st, claims->user_uuid, now_sql);
	pthread_mutex_unlock(&st->db_mu);

	if (changed == 0) return vault_resp_err(resp, 404, "Folder not found") == 0 ? 1 : -1;

	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", folder_id, 0) != 0 ||
	    vault_json_kv_str(&out, "name", name, 1) != 0 || vault_json_kv_str(&out, "revisionDate", rev_iso, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "folder", 1) != 0 || buf_append_lit(&out, "}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_FOLDER_UPDATE, folder_id);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_folder_delete(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                const char *folder_id) {
	char now_sql[32];
	vault_now_sqlite(now_sql);

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		return vault_resp_err(resp, 500, "Database transaction error") == 0 ? 1 : -1;
	}

	sqlite3_stmt *chk = NULL;
	int owned = 0;
	if (st->sql.prepare_v2(st->db, "SELECT 1 FROM folders WHERE uuid = ?1 AND user_uuid = ?2", -1, &chk, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(chk, 1, folder_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(chk, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		owned = (st->sql.step(chk) == HW_SQLITE_ROW);
		st->sql.finalize(chk);
	}
	if (!owned) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		pthread_mutex_unlock(&st->db_mu);
		return vault_resp_err(resp, 404, "Folder not found") == 0 ? 1 : -1;
	}

	int tx_ok = 0;
	sqlite3_stmt *fc = NULL;
	if (st->sql.prepare_v2(st->db, "DELETE FROM folders_ciphers WHERE folder_uuid = ?1", -1, &fc, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(fc, 1, folder_id, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(fc) == HW_SQLITE_DONE) tx_ok = 1;
		st->sql.finalize(fc);
	}

	int changed = 0;
	if (tx_ok) {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "DELETE FROM folders WHERE uuid = ?1 AND user_uuid = ?2", -1, &stmt, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, folder_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_DONE) {
				changed = st->sql.changes(st->db);
			} else {
				tx_ok = 0;
			}
			st->sql.finalize(stmt);
		} else {
			tx_ok = 0;
		}
	}

	if (tx_ok && changed > 0) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) tx_ok = 0;
	}
	if (!tx_ok || changed == 0) {
		(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!tx_ok) return vault_resp_err(resp, 500, "Failed to delete folder") == 0 ? 1 : -1;
	if (changed == 0) return vault_resp_err(resp, 404, "Folder not found") == 0 ? 1 : -1;
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_FOLDER_DELETE, folder_id);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

// ---- Sends CRUD & Public Access ---------------------------------------------------------------

static int handle_sends_list(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims) {
	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, SEND_SELECT_COLS "WHERE user_uuid = ?1 ORDER BY creation_date", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		int first = 1;
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			if (!first && buf_append_lit(&out, ",") != 0) {
				st->sql.finalize(stmt);
				pthread_mutex_unlock(&st->db_mu);
				hw_buf_free(&out);
				return -1;
			}
			first = 0;
			if (build_send_json(st, stmt, &out) != 0) {
				st->sql.finalize(stmt);
				pthread_mutex_unlock(&st->db_mu);
				hw_buf_free(&out);
				return -1;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (buf_append_lit(&out, "],\"object\":\"list\",\"continuationToken\":null}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int fetch_single_send_json_locked(vault_state *st, const char *user_uuid, const char *send_id, hw_buf *out) {
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, SEND_SELECT_COLS "WHERE uuid = ?1 AND user_uuid = ?2", -1, &stmt, NULL) !=
	    HW_SQLITE_OK) {
		return -1;
	}
	st->sql.bind_text(stmt, 1, send_id, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);
	int rc = st->sql.step(stmt);
	if (rc != HW_SQLITE_ROW) {
		st->sql.finalize(stmt);
		return 0;
	}
	int brc = build_send_json(st, stmt, out);
	st->sql.finalize(stmt);
	return brc == 0 ? 1 : -1;
}

static int handle_send_get(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims, const char *send_id) {
	hw_buf out;
	hw_buf_init(&out);
	pthread_mutex_lock(&st->db_mu);
	int r = fetch_single_send_json_locked(st, claims->user_uuid, send_id, &out);
	pthread_mutex_unlock(&st->db_mu);
	if (r < 0) {
		hw_buf_free(&out);
		return -1;
	}
	if (r == 0) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Send not found") == 0 ? 1 : -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_send_create(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                              const vault_claims *claims) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Empty send body") == 0 ? 1 : -1;

	int64_t atype = 0;
	(void)vault_json_get_int(body, blen, "type", &atype);

	char *name = NULL;
	char *notes = NULL;
	char *akey = NULL;
	if (vault_json_get_str_alloc(body, blen, "name", &name, NULL) < 0 ||
	    vault_json_get_str_alloc(body, blen, "notes", &notes, NULL) < 0 ||
	    vault_json_get_str_alloc(body, blen, "key", &akey, NULL) < 0) {
		free(name);
		free(notes);
		free(akey);
		return -1;
	}
	int has_notes = (notes != NULL && notes[0] != '\0');

	char pw[512] = "";
	int has_pw = (vault_json_get_str(body, blen, "password", pw, sizeof(pw)) == 0 && pw[0]);
	uint8_t pw_salt[32];
	uint8_t pw_hash[32];
	uint32_t pw_iter = 100000;
	if (has_pw) {
		if (vault_random_bytes(pw_salt, sizeof(pw_salt)) != 0) {
			free(name);
			free(notes);
			free(akey);
			return vault_resp_err(resp, 500, "Failed to generate password salt") == 0 ? 1 : -1;
		}
		if (vault_pbkdf2_sha256(pw, strlen(pw), pw_salt, sizeof(pw_salt), pw_iter, pw_hash) != 0) {
			free(name);
			free(notes);
			free(akey);
			return vault_resp_err(resp, 500, "Failed to hash send password") == 0 ? 1 : -1;
		}
	}

	int64_t max_access = 0;
	int has_max = (vault_json_get_int(body, blen, "maxAccessCount", &max_access) == 0 && max_access > 0);
	int disabled = 0;
	(void)vault_json_get_bool(body, blen, "disabled", &disabled);
	int hide_email = 0;
	(void)vault_json_get_bool(body, blen, "hideEmail", &hide_email);

	char exp_iso[64] = "";
	char exp_sql[32] = "";
	if (vault_json_get_str(body, blen, "expirationDate", exp_iso, sizeof(exp_iso)) == 0 && exp_iso[0]) {
		iso8601_to_sqlite(exp_iso, exp_sql);
	}
	char del_iso[64] = "";
	char del_sql[32] = "";
	if (vault_json_get_str(body, blen, "deletionDate", del_iso, sizeof(del_iso)) == 0 && del_iso[0]) {
		iso8601_to_sqlite(del_iso, del_sql);
	}

	size_t dlen = 0;
	char *data = vault_json_get_raw(body, blen, (atype == 1) ? "file" : "text", &dlen);
	if (!data || dlen == 0 || strcmp(data, "null") == 0) {
		free(data);
		data = strdup("{}");
		if (!data) {
			free(name);
			free(notes);
			free(akey);
			return -1;
		}
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	if (!del_sql[0]) {
		// Default deletionDate: 7 days from now.
		time_t t = time(NULL) + 7 * 86400;
		struct tm g;
		gmtime_r(&t, &g);
		strftime(del_sql, sizeof(del_sql), "%Y-%m-%d %H:%M:%S.000000", &g);
	}

	char suuid[37];
	vault_uuid_v4(suuid);
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "INSERT INTO sends (uuid, user_uuid, organization_uuid, name, notes, atype, data, akey, "
	                  "password_hash, password_salt, password_iter, max_access_count, access_count, "
	                  "creation_date, revision_date, expiration_date, deletion_date, disabled, hide_email) "
	                  "VALUES (?1, ?2, NULL, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, 0, ?12, ?12, ?13, ?14, ?15, ?16)";
	int ok = 0;
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, suuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 3, name ? name : "", -1, HW_SQLITE_TRANSIENT);
		if (has_notes) {
			st->sql.bind_text(stmt, 4, notes, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 4);
		}
		st->sql.bind_int(stmt, 5, (int)atype);
		st->sql.bind_text(stmt, 6, data, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 7, akey ? akey : "", -1, HW_SQLITE_TRANSIENT);
		if (has_pw) {
			st->sql.bind_blob(stmt, 8, pw_hash, (int)sizeof(pw_hash), HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(stmt, 9, pw_salt, (int)sizeof(pw_salt), HW_SQLITE_TRANSIENT);
			st->sql.bind_int(stmt, 10, (int)pw_iter);
		} else {
			st->sql.bind_null(stmt, 8);
			st->sql.bind_null(stmt, 9);
			st->sql.bind_null(stmt, 10);
		}
		if (has_max) {
			st->sql.bind_int(stmt, 11, (int)max_access);
		} else {
			st->sql.bind_null(stmt, 11);
		}
		st->sql.bind_text(stmt, 12, now_sql, -1, HW_SQLITE_TRANSIENT);
		if (exp_sql[0]) {
			st->sql.bind_text(stmt, 13, exp_sql, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 13);
		}
		st->sql.bind_text(stmt, 14, del_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int(stmt, 15, disabled);
		st->sql.bind_int(stmt, 16, hide_email);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) ok = 1;
		st->sql.finalize(stmt);
	}
	if (ok) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		if (fetch_single_send_json_locked(st, claims->user_uuid, suuid, &out) != 1) ok = 0;
	}
	pthread_mutex_unlock(&st->db_mu);
	free(data);
	free(name);
	free(notes);
	free(akey);

	if (!ok) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Failed to create send") == 0 ? 1 : -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SEND_CREATE, suuid);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_send_update(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                              const vault_claims *claims, const char *send_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Empty send body") == 0 ? 1 : -1;

	int64_t atype = 0;
	(void)vault_json_get_int(body, blen, "type", &atype);

	char *name = NULL;
	char *notes = NULL;
	char *akey = NULL;
	if (vault_json_get_str_alloc(body, blen, "name", &name, NULL) < 0 ||
	    vault_json_get_str_alloc(body, blen, "notes", &notes, NULL) < 0 ||
	    vault_json_get_str_alloc(body, blen, "key", &akey, NULL) < 0) {
		free(name);
		free(notes);
		free(akey);
		return -1;
	}
	int has_notes = (notes != NULL && notes[0] != '\0');

	char pw[512] = "";
	int has_new_pw = (vault_json_get_str(body, blen, "password", pw, sizeof(pw)) == 0 && pw[0]);
	uint8_t pw_salt[32];
	uint8_t pw_hash[32];
	uint32_t pw_iter = 100000;
	if (has_new_pw) {
		if (vault_random_bytes(pw_salt, sizeof(pw_salt)) != 0 ||
		    vault_pbkdf2_sha256(pw, strlen(pw), pw_salt, sizeof(pw_salt), pw_iter, pw_hash) != 0) {
			free(name);
			free(notes);
			free(akey);
			return vault_resp_err(resp, 500, "Failed to hash send password") == 0 ? 1 : -1;
		}
	}

	int64_t max_access = 0;
	int has_max = (vault_json_get_int(body, blen, "maxAccessCount", &max_access) == 0 && max_access > 0);
	int disabled = 0;
	(void)vault_json_get_bool(body, blen, "disabled", &disabled);
	int hide_email = 0;
	(void)vault_json_get_bool(body, blen, "hideEmail", &hide_email);

	char exp_iso[64] = "";
	char exp_sql[32] = "";
	if (vault_json_get_str(body, blen, "expirationDate", exp_iso, sizeof(exp_iso)) == 0 && exp_iso[0]) {
		iso8601_to_sqlite(exp_iso, exp_sql);
	}
	char del_iso[64] = "";
	char del_sql[32] = "";
	if (vault_json_get_str(body, blen, "deletionDate", del_iso, sizeof(del_iso)) == 0 && del_iso[0]) {
		iso8601_to_sqlite(del_iso, del_sql);
	}

	size_t dlen = 0;
	char *data = vault_json_get_raw(body, blen, (atype == 1) ? "file" : "text", &dlen);
	if (!data || dlen == 0 || strcmp(data, "null") == 0) {
		free(data);
		data = strdup("{}");
		if (!data) {
			free(name);
			free(notes);
			free(akey);
			return -1;
		}
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "UPDATE sends SET name = ?1, notes = ?2, data = ?3, akey = ?4, max_access_count = ?5, "
	                  "revision_date = ?6, expiration_date = ?7, deletion_date = COALESCE(?8, deletion_date), "
	                  "disabled = ?9, hide_email = ?10 WHERE uuid = ?11 AND user_uuid = ?12";
	int changed = 0;
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, name ? name : "", -1, HW_SQLITE_TRANSIENT);
		if (has_notes) {
			st->sql.bind_text(stmt, 2, notes, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 2);
		}
		st->sql.bind_text(stmt, 3, data, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 4, akey ? akey : "", -1, HW_SQLITE_TRANSIENT);
		if (has_max) {
			st->sql.bind_int(stmt, 5, (int)max_access);
		} else {
			st->sql.bind_null(stmt, 5);
		}
		st->sql.bind_text(stmt, 6, now_sql, -1, HW_SQLITE_TRANSIENT);
		if (exp_sql[0]) {
			st->sql.bind_text(stmt, 7, exp_sql, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 7);
		}
		if (del_sql[0]) {
			st->sql.bind_text(stmt, 8, del_sql, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 8);
		}
		st->sql.bind_int(stmt, 9, disabled);
		st->sql.bind_int(stmt, 10, hide_email);
		st->sql.bind_text(stmt, 11, send_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 12, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) changed = st->sql.changes(st->db);
		st->sql.finalize(stmt);
	}
	if (changed > 0 && has_new_pw) {
		sqlite3_stmt *pstmt = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "UPDATE sends SET password_hash = ?1, password_salt = ?2, password_iter = ?3 "
		                       "WHERE uuid = ?4 AND user_uuid = ?5",
		                       -1, &pstmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_blob(pstmt, 1, pw_hash, (int)sizeof(pw_hash), HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(pstmt, 2, pw_salt, (int)sizeof(pw_salt), HW_SQLITE_TRANSIENT);
			st->sql.bind_int(pstmt, 3, (int)pw_iter);
			st->sql.bind_text(pstmt, 4, send_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(pstmt, 5, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			(void)st->sql.step(pstmt);
			st->sql.finalize(pstmt);
		}
	}
	int fr = 0;
	if (changed > 0) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		fr = fetch_single_send_json_locked(st, claims->user_uuid, send_id, &out);
	}
	pthread_mutex_unlock(&st->db_mu);
	free(data);
	free(name);
	free(notes);
	free(akey);

	if (changed == 0 || fr != 1) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Send not found") == 0 ? 1 : -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SEND_UPDATE, send_id);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_send_remove_password(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                       const char *send_id) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	int changed = 0;
	if (st->sql.prepare_v2(st->db,
	                       "UPDATE sends SET password_hash = NULL, password_salt = NULL, password_iter = NULL, "
	                       "revision_date = ?1 WHERE uuid = ?2 AND user_uuid = ?3",
	                       -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, send_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 3, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) changed = st->sql.changes(st->db);
		st->sql.finalize(stmt);
	}
	int fr = 0;
	if (changed > 0) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		fr = fetch_single_send_json_locked(st, claims->user_uuid, send_id, &out);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (changed == 0 || fr != 1) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 404, "Send not found") == 0 ? 1 : -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SEND_UPDATE, send_id);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_send_delete(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                              const char *send_id) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	int atype = 0;
	char *data_copy = NULL;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *q = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT atype, data FROM sends WHERE uuid = ?1 AND user_uuid = ?2", -1, &q, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(q, 1, send_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(q, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(q) == HW_SQLITE_ROW) {
			atype = st->sql.column_int(q, 0);
			const char *d = col_text_or_null(st, q, 1);
			if (d && *d) data_copy = strdup(d);
		}
		st->sql.finalize(q);
	}

	sqlite3_stmt *stmt = NULL;
	int changed = 0;
	if (st->sql.prepare_v2(st->db, "DELETE FROM sends WHERE uuid = ?1 AND user_uuid = ?2", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, send_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) changed = st->sql.changes(st->db);
		st->sql.finalize(stmt);
	}
	if (changed > 0) touch_user_updated_locked(st, claims->user_uuid, now_sql);
	pthread_mutex_unlock(&st->db_mu);

	if (changed > 0 && atype == 1 && data_copy) {
		unlink_send_file(st, send_id, data_copy);
	}
	free(data_copy);

	if (changed == 0) return vault_resp_err(resp, 404, "Send not found") == 0 ? 1 : -1;
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SEND_DELETE, send_id);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_send_file_create_v2(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      const vault_claims *claims) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Empty send body") == 0 ? 1 : -1;

	char *name = NULL;
	char *notes = NULL;
	char *akey = NULL;
	if (vault_json_get_str_alloc(body, blen, "name", &name, NULL) < 0 ||
	    vault_json_get_str_alloc(body, blen, "notes", &notes, NULL) < 0 ||
	    vault_json_get_str_alloc(body, blen, "key", &akey, NULL) < 0) {
		free(name);
		free(notes);
		free(akey);
		return -1;
	}
	int has_notes = (notes != NULL && notes[0] != '\0');

	int64_t file_len = 0;
	(void)vault_json_get_int(body, blen, "fileLength", &file_len);
	if (file_len < 0) file_len = 0;

	char *file_name = NULL;
	size_t fobj_len = 0;
	char *fobj = vault_json_get_raw(body, blen, "file", &fobj_len);
	if (fobj && fobj_len > 0) {
		(void)vault_json_get_str_alloc(fobj, fobj_len, "fileName", &file_name, NULL);
		if (file_len == 0) {
			int64_t fsz = 0;
			if (vault_json_get_int(fobj, fobj_len, "size", &fsz) == 0 && fsz > 0) file_len = fsz;
		}
	}
	free(fobj);

	char pw[512] = "";
	int has_pw = (vault_json_get_str(body, blen, "password", pw, sizeof(pw)) == 0 && pw[0]);
	uint8_t pw_salt[32];
	uint8_t pw_hash[32];
	uint32_t pw_iter = 100000;
	if (has_pw) {
		if (vault_random_bytes(pw_salt, sizeof(pw_salt)) != 0 ||
		    vault_pbkdf2_sha256(pw, strlen(pw), pw_salt, sizeof(pw_salt), pw_iter, pw_hash) != 0) {
			free(name);
			free(notes);
			free(akey);
			free(file_name);
			return vault_resp_err(resp, 500, "Failed to hash send password") == 0 ? 1 : -1;
		}
	}

	int64_t max_access = 0;
	int has_max = (vault_json_get_int(body, blen, "maxAccessCount", &max_access) == 0 && max_access > 0);
	int disabled = 0;
	(void)vault_json_get_bool(body, blen, "disabled", &disabled);
	int hide_email = 0;
	(void)vault_json_get_bool(body, blen, "hideEmail", &hide_email);

	char exp_iso[64] = "";
	char exp_sql[32] = "";
	if (vault_json_get_str(body, blen, "expirationDate", exp_iso, sizeof(exp_iso)) == 0 && exp_iso[0]) {
		iso8601_to_sqlite(exp_iso, exp_sql);
	}
	char del_iso[64] = "";
	char del_sql[32] = "";
	if (vault_json_get_str(body, blen, "deletionDate", del_iso, sizeof(del_iso)) == 0 && del_iso[0]) {
		iso8601_to_sqlite(del_iso, del_sql);
	}
	char now_sql[32];
	vault_now_sqlite(now_sql);
	if (!del_sql[0]) {
		time_t t = time(NULL) + 7 * 86400;
		struct tm g;
		gmtime_r(&t, &g);
		strftime(del_sql, sizeof(del_sql), "%Y-%m-%d %H:%M:%S.000000", &g);
	}

	char suuid[37];
	vault_uuid_v4(suuid);
	char fid[33];
	if (random_hex32(fid) != 0) {
		free(name);
		free(notes);
		free(akey);
		free(file_name);
		return vault_resp_err(resp, 500, "Failed to generate file id") == 0 ? 1 : -1;
	}

	char size_str[24];
	fmt_u64_str(size_str, (uint64_t)(file_len >= 0 ? file_len : 0));
	char size_name[32];
	format_size_name(file_len, size_name);

	hw_buf fdata_json;
	hw_buf_init(&fdata_json);
	int fjson_ok = (buf_append_lit(&fdata_json, "{") == 0 && vault_json_kv_str(&fdata_json, "id", fid, 0) == 0 &&
	                vault_json_kv_str(&fdata_json, "fileName", file_name ? file_name : "", 1) == 0 &&
	                vault_json_kv_str(&fdata_json, "size", size_str, 1) == 0 &&
	                vault_json_kv_str(&fdata_json, "sizeName", size_name, 1) == 0 &&
	                buf_append_lit(&fdata_json, "}") == 0 && hw_buf_append_u8(&fdata_json, 0) == 0);
	free(file_name);
	if (!fjson_ok) {
		hw_buf_free(&fdata_json);
		free(name);
		free(notes);
		free(akey);
		return -1;
	}

	hw_buf send_json;
	hw_buf_init(&send_json);
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "INSERT INTO sends (uuid, user_uuid, organization_uuid, name, notes, atype, data, akey, "
	                  "password_hash, password_salt, password_iter, max_access_count, access_count, "
	                  "creation_date, revision_date, expiration_date, deletion_date, disabled, hide_email) "
	                  "VALUES (?1, ?2, NULL, ?3, ?4, 1, ?5, ?6, ?7, ?8, ?9, ?10, 0, ?11, ?11, ?12, ?13, ?14, ?15)";
	int ok = 0;
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, suuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 3, name ? name : "", -1, HW_SQLITE_TRANSIENT);
		if (has_notes) {
			st->sql.bind_text(stmt, 4, notes, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 4);
		}
		st->sql.bind_text(stmt, 5, (const char *)hw_buf_head(&fdata_json), -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 6, akey ? akey : "", -1, HW_SQLITE_TRANSIENT);
		if (has_pw) {
			st->sql.bind_blob(stmt, 7, pw_hash, (int)sizeof(pw_hash), HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(stmt, 8, pw_salt, (int)sizeof(pw_salt), HW_SQLITE_TRANSIENT);
			st->sql.bind_int(stmt, 9, (int)pw_iter);
		} else {
			st->sql.bind_null(stmt, 7);
			st->sql.bind_null(stmt, 8);
			st->sql.bind_null(stmt, 9);
		}
		if (has_max) {
			st->sql.bind_int(stmt, 10, (int)max_access);
		} else {
			st->sql.bind_null(stmt, 10);
		}
		st->sql.bind_text(stmt, 11, now_sql, -1, HW_SQLITE_TRANSIENT);
		if (exp_sql[0]) {
			st->sql.bind_text(stmt, 12, exp_sql, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 12);
		}
		st->sql.bind_text(stmt, 13, del_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int(stmt, 14, disabled);
		st->sql.bind_int(stmt, 15, hide_email);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) ok = 1;
		st->sql.finalize(stmt);
	}
	if (ok) {
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		if (fetch_single_send_json_locked(st, claims->user_uuid, suuid, &send_json) != 1) ok = 0;
	}
	pthread_mutex_unlock(&st->db_mu);
	hw_buf_free(&fdata_json);
	free(name);
	free(notes);
	free(akey);

	if (!ok) {
		hw_buf_free(&send_json);
		return vault_resp_err(resp, 500, "Failed to create file send") == 0 ? 1 : -1;
	}

	char upload_url[256];
	snprintf(upload_url, sizeof(upload_url), "/sends/%s/file/%s", suuid, fid);

	hw_buf out;
	hw_buf_init(&out);
	int wrap_ok = (buf_append_lit(&out, "{") == 0 && vault_json_kv_int(&out, "fileUploadType", 0, 0) == 0 &&
	               vault_json_kv_str(&out, "url", upload_url, 1) == 0 &&
	               buf_append_lit(&out, ",\"sendResponse\":") == 0 &&
	               hw_buf_append(&out, hw_buf_head(&send_json), hw_buf_avail(&send_json)) == 0 &&
	               vault_json_kv_str(&out, "object", "send-fileUpload", 1) == 0 && buf_append_lit(&out, "}") == 0);
	hw_buf_free(&send_json);
	if (!wrap_ok) {
		hw_buf_free(&out);
		return -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SEND_CREATE, suuid);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_send_file_upload(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   const vault_claims *claims, const char *send_id, const char *fid) {
	char *existing_data = NULL;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *chk = NULL;
	int owned = 0;
	if (st->sql.prepare_v2(st->db, "SELECT data FROM sends WHERE uuid = ?1 AND user_uuid = ?2 AND atype = 1", -1, &chk,
	                       NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(chk, 1, send_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(chk, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(chk) == HW_SQLITE_ROW) {
			owned = 1;
			const char *d = col_text_or_null(st, chk, 0);
			if (d && *d) existing_data = strdup(d);
		}
		st->sql.finalize(chk);
	}
	pthread_mutex_unlock(&st->db_mu);
	if (!owned) {
		free(existing_data);
		return vault_resp_err(resp, 404, "Send not found") == 0 ? 1 : -1;
	}

	const uint8_t *fdata = NULL;
	size_t flen = 0;
	if (parse_upload_body(req, &fdata, &flen) != 0) {
		free(existing_data);
		return vault_resp_err(resp, 400, "Invalid send file upload payload") == 0 ? 1 : -1;
	}

	char sends_dir[640];
	if (fmt_path2(sends_dir, sizeof(sends_dir), st->data_dir, "sends") < 0 ||
	    write_binary_file(sends_dir, send_id, fid, fdata, flen) != 0) {
		free(existing_data);
		return vault_resp_err(resp, 500, "Failed to write send file") == 0 ? 1 : -1;
	}

	char *orig_fname = NULL;
	if (existing_data) {
		(void)vault_json_get_str_alloc(existing_data, strlen(existing_data), "fileName", &orig_fname, NULL);
	}
	free(existing_data);

	char size_str[24];
	fmt_u64_str(size_str, (uint64_t)flen);
	char size_name[32];
	format_size_name((int64_t)flen, size_name);

	hw_buf fdata_json;
	hw_buf_init(&fdata_json);
	int fjson_ok = (buf_append_lit(&fdata_json, "{") == 0 && vault_json_kv_str(&fdata_json, "id", fid, 0) == 0 &&
	                vault_json_kv_str(&fdata_json, "fileName", orig_fname ? orig_fname : "", 1) == 0 &&
	                vault_json_kv_str(&fdata_json, "size", size_str, 1) == 0 &&
	                vault_json_kv_str(&fdata_json, "sizeName", size_name, 1) == 0 &&
	                buf_append_lit(&fdata_json, "}") == 0 && hw_buf_append_u8(&fdata_json, 0) == 0);
	free(orig_fname);

	char now_sql[32];
	vault_now_sqlite(now_sql);
	if (fjson_ok) {
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *upd = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "UPDATE sends SET data = ?1, revision_date = ?2 WHERE uuid = ?3 AND user_uuid = ?4", -1,
		                       &upd, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(upd, 1, (const char *)hw_buf_head(&fdata_json), -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(upd, 2, now_sql, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(upd, 3, send_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(upd, 4, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			(void)st->sql.step(upd);
			st->sql.finalize(upd);
		}
		touch_user_updated_locked(st, claims->user_uuid, now_sql);
		pthread_mutex_unlock(&st->db_mu);
	}
	hw_buf_free(&fdata_json);

	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SEND_UPDATE, send_id);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_send_access(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                              const char *access_id) {
	char send_uuid[64] = "";
	if (access_id_to_uuid(access_id, send_uuid) != 0) {
		snprintf(send_uuid, sizeof(send_uuid), "%s", access_id);
	}

	char rl_key[128];
	snprintf(rl_key, sizeof(rl_key), "send:%.48s:%.48s",
	         (req->client_ip && req->client_ip[0]) ? req->client_ip : "unknown", send_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, rl_key, 0, &retry_after)) {
		return vault_resp_err(resp, 429, "Too many requests") == 0 ? 1 : -1;
	}

	int64_t now_ms = (int64_t)time(NULL) * 1000LL;
	int status_err = 0;
	const char *err_msg = NULL;

	char uuid_copy[64] = "";
	int atype = 0;
	char *name_copy = NULL;
	char *data_copy = NULL;
	int need_pw = 0;
	uint8_t pw_hash_copy[32];
	uint8_t pw_salt_copy[128];
	size_t pw_salt_len = 0;
	uint32_t pw_iters = 100000u;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "SELECT uuid, atype, name, data, password_hash, password_salt, password_iter, "
	                  "max_access_count, access_count, expiration_date, deletion_date, disabled "
	                  "FROM sends WHERE uuid = ?1";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		return -1;
	}
	st->sql.bind_text(stmt, 1, send_uuid, -1, HW_SQLITE_TRANSIENT);
	if (st->sql.step(stmt) != HW_SQLITE_ROW) {
		st->sql.finalize(stmt);
		pthread_mutex_unlock(&st->db_mu);
		return vault_resp_err(resp, 404, "Send not found") == 0 ? 1 : -1;
	}

	const char *uuid = col_text_or_null(st, stmt, 0);
	atype = st->sql.column_int(stmt, 1);
	const char *name = col_text_or_null(st, stmt, 2);
	const char *data = col_text_or_null(st, stmt, 3);
	int pw_col_type = st->sql.column_type(stmt, 4);
	const void *pw_hash = st->sql.column_blob(stmt, 4);
	int pw_hash_len = st->sql.column_bytes(stmt, 4);
	const void *pw_salt = st->sql.column_blob(stmt, 5);
	int pw_salt_bytes = st->sql.column_bytes(stmt, 5);
	int pw_iter = st->sql.column_int(stmt, 6);
	int has_max = (st->sql.column_type(stmt, 7) != HW_SQLITE_NULL);
	int max_access = has_max ? st->sql.column_int(stmt, 7) : 0;
	int access_count = st->sql.column_int(stmt, 8);
	const char *exp_at = col_text_or_null(st, stmt, 9);
	const char *del_at = col_text_or_null(st, stmt, 10);
	int disabled = st->sql.column_int(stmt, 11) != 0;

	if (disabled) {
		status_err = 404;
		err_msg = "Send not found";
	} else if (exp_at && *exp_at && vault_sqlite_to_epoch_ms(exp_at) <= now_ms) {
		status_err = 404;
		err_msg = "Send has expired";
	} else if (del_at && *del_at && vault_sqlite_to_epoch_ms(del_at) <= now_ms) {
		status_err = 404;
		err_msg = "Send has expired";
	} else if (has_max && access_count >= max_access) {
		status_err = 404;
		err_msg = "Send max access count reached";
	} else {
		if (uuid) snprintf(uuid_copy, sizeof(uuid_copy), "%s", uuid);
		if (name) {
			name_copy = strdup(name);
			if (!name_copy) status_err = 500;
		}
		if (status_err == 0 && data && *data && strcmp(data, "null") != 0) {
			data_copy = strdup(data);
			if (!data_copy) status_err = 500;
		}
		// Fail CLOSED whenever password_hash column is non-NULL.
		if (status_err == 0 && pw_col_type != HW_SQLITE_NULL) {
			need_pw = 1;
			if (!pw_hash || pw_hash_len != 32 || !pw_salt || pw_salt_bytes <= 0 ||
			    (size_t)pw_salt_bytes > sizeof(pw_salt_copy)) {
				status_err = 401;
				err_msg = "Invalid password";
			} else {
				memcpy(pw_hash_copy, pw_hash, 32);
				memcpy(pw_salt_copy, pw_salt, (size_t)pw_salt_bytes);
				pw_salt_len = (size_t)pw_salt_bytes;
				pw_iters = pw_iter > 0 ? (uint32_t)pw_iter : 100000u;
			}
		}
	}
	st->sql.finalize(stmt);
	pthread_mutex_unlock(&st->db_mu);

	if (status_err == 0 && need_pw) {
		char provided[512] = "";
		if (!req->body ||
		    vault_json_get_str((const char *)req->body, req->body_len, "password", provided, sizeof(provided)) != 0 ||
		    !provided[0]) {
			status_err = 401;
			err_msg = "Password not provided";
		} else {
			uint8_t calc[32];
			if (vault_pbkdf2_sha256(provided, strlen(provided), pw_salt_copy, pw_salt_len, pw_iters, calc) != 0 ||
			    !vault_ct_equal(calc, pw_hash_copy, 32)) {
				(void)vault_auth_rate_check(st, rl_key, 1, &retry_after);
				status_err = 401;
				err_msg = "Invalid password";
			}
		}
	}

	if (status_err == 0) {
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *upd = NULL;
		int updated = 0;
		const char *upd_sql = "UPDATE sends SET access_count = access_count + 1 "
		                      "WHERE uuid = ?1 AND disabled = 0 "
		                      "AND (max_access_count IS NULL OR access_count < max_access_count)";
		if (st->sql.prepare_v2(st->db, upd_sql, -1, &upd, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(upd, 1, send_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(upd) == HW_SQLITE_DONE && st->sql.changes(st->db) == 1) {
				updated = 1;
			}
			st->sql.finalize(upd);
		}
		pthread_mutex_unlock(&st->db_mu);
		if (!updated) {
			status_err = 404;
			err_msg = "Send max access count reached";
		}
	}

	if (status_err != 0) {
		free(name_copy);
		free(data_copy);
		if (status_err == 500) return -1;
		return vault_resp_err(resp, status_err, err_msg) == 0 ? 1 : -1;
	}

	hw_buf out;
	hw_buf_init(&out);
	int ok = 1;
	ok = ok && (buf_append_lit(&out, "{") == 0);
	ok = ok && (vault_json_kv_str(&out, "id", uuid_copy, 0) == 0);
	ok = ok && (vault_json_kv_int(&out, "type", atype, 1) == 0);
	ok = ok && (vault_json_kv_str(&out, "name", name_copy ? name_copy : "", 1) == 0);
	ok = ok && (buf_append_lit(&out, ",\"text\":") == 0);
	if (ok && atype == 0 && data_copy) {
		ok = (vault_json_append_camel(&out, data_copy) == 0);
	} else if (ok) {
		ok = (buf_append_lit(&out, "null") == 0);
	}
	ok = ok && (buf_append_lit(&out, ",\"file\":") == 0);
	if (ok && atype == 1 && data_copy) {
		ok = (vault_json_append_camel(&out, data_copy) == 0);
	} else if (ok) {
		ok = (buf_append_lit(&out, "null") == 0);
	}
	ok = ok && (buf_append_lit(&out, ",\"creatorIdentifier\":null,\"object\":\"send-access\"}") == 0);
	free(name_copy);
	free(data_copy);

	if (!ok) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_send_access_file(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   const char *id_or_access, const char *fid) {
	char send_uuid[64] = "";
	if (access_id_to_uuid(id_or_access, send_uuid) != 0) {
		snprintf(send_uuid, sizeof(send_uuid), "%s", id_or_access);
	}

	char rl_key[128];
	snprintf(rl_key, sizeof(rl_key), "send:%.48s:%.48s",
	         (req->client_ip && req->client_ip[0]) ? req->client_ip : "unknown", send_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, rl_key, 0, &retry_after)) {
		return vault_resp_err(resp, 429, "Too many requests") == 0 ? 1 : -1;
	}

	int64_t now_ms = (int64_t)time(NULL) * 1000LL;
	int status_err = 0;
	const char *err_msg = NULL;
	int need_pw = 0;
	uint8_t pw_hash_copy[32];
	uint8_t pw_salt_copy[128];
	size_t pw_salt_len = 0;
	uint32_t pw_iters = 100000u;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "SELECT atype, password_hash, password_salt, password_iter, "
	                  "max_access_count, access_count, expiration_date, deletion_date, disabled "
	                  "FROM sends WHERE uuid = ?1";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) {
		pthread_mutex_unlock(&st->db_mu);
		return -1;
	}
	st->sql.bind_text(stmt, 1, send_uuid, -1, HW_SQLITE_TRANSIENT);
	if (st->sql.step(stmt) != HW_SQLITE_ROW) {
		st->sql.finalize(stmt);
		pthread_mutex_unlock(&st->db_mu);
		return vault_resp_err(resp, 404, "Send not found") == 0 ? 1 : -1;
	}

	int atype = st->sql.column_int(stmt, 0);
	int pw_col_type = st->sql.column_type(stmt, 1);
	const void *pw_hash = st->sql.column_blob(stmt, 1);
	int pw_hash_len = st->sql.column_bytes(stmt, 1);
	const void *pw_salt = st->sql.column_blob(stmt, 2);
	int pw_salt_bytes = st->sql.column_bytes(stmt, 2);
	int pw_iter = st->sql.column_int(stmt, 3);
	int has_max = (st->sql.column_type(stmt, 4) != HW_SQLITE_NULL);
	int max_access = has_max ? st->sql.column_int(stmt, 4) : 0;
	int access_count = st->sql.column_int(stmt, 5);
	const char *exp_at = col_text_or_null(st, stmt, 6);
	const char *del_at = col_text_or_null(st, stmt, 7);
	int disabled = st->sql.column_int(stmt, 8) != 0;

	if (disabled || atype != 1) {
		status_err = 404;
		err_msg = "Send not found";
	} else if (exp_at && *exp_at && vault_sqlite_to_epoch_ms(exp_at) <= now_ms) {
		status_err = 404;
		err_msg = "Send has expired";
	} else if (del_at && *del_at && vault_sqlite_to_epoch_ms(del_at) <= now_ms) {
		status_err = 404;
		err_msg = "Send has expired";
	} else if (has_max && access_count > max_access) {
		status_err = 404;
		err_msg = "Send max access count reached";
	} else if (pw_col_type != HW_SQLITE_NULL) {
		need_pw = 1;
		if (!pw_hash || pw_hash_len != 32 || !pw_salt || pw_salt_bytes <= 0 ||
		    (size_t)pw_salt_bytes > sizeof(pw_salt_copy)) {
			status_err = 401;
			err_msg = "Invalid password";
		} else {
			memcpy(pw_hash_copy, pw_hash, 32);
			memcpy(pw_salt_copy, pw_salt, (size_t)pw_salt_bytes);
			pw_salt_len = (size_t)pw_salt_bytes;
			pw_iters = pw_iter > 0 ? (uint32_t)pw_iter : 100000u;
		}
	}
	st->sql.finalize(stmt);
	pthread_mutex_unlock(&st->db_mu);

	if (status_err == 0 && need_pw) {
		char provided[512] = "";
		if (!req->body ||
		    vault_json_get_str((const char *)req->body, req->body_len, "password", provided, sizeof(provided)) != 0 ||
		    !provided[0]) {
			status_err = 401;
			err_msg = "Password not provided";
		} else {
			uint8_t calc[32];
			if (vault_pbkdf2_sha256(provided, strlen(provided), pw_salt_copy, pw_salt_len, pw_iters, calc) != 0 ||
			    !vault_ct_equal(calc, pw_hash_copy, 32)) {
				(void)vault_auth_rate_check(st, rl_key, 1, &retry_after);
				status_err = 401;
				err_msg = "Invalid password";
			}
		}
	}
	if (status_err != 0) {
		return vault_resp_err(resp, status_err, err_msg) == 0 ? 1 : -1;
	}

	char url[512];
	if (fmt_scoped_url(url, sizeof(url), st->domain_origin, "/sends/", 7u, send_uuid, fid) < 0) {
		url[0] = '\0';
	}

	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", fid, 0) != 0 ||
	    vault_json_kv_str(&out, "url", url, 1) != 0 || vault_json_kv_str(&out, "object", "send-fileDownload", 1) != 0 ||
	    buf_append_lit(&out, "}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_send_file_download(vault_state *st, hw_app_http_resp *resp, const char *id_or_access,
                                     const char *fid) {
	char send_uuid[64] = "";
	if (access_id_to_uuid(id_or_access, send_uuid) != 0) {
		snprintf(send_uuid, sizeof(send_uuid), "%s", id_or_access);
	}
	if (!valid_id_segment(send_uuid, strlen(send_uuid))) {
		return vault_resp_err(resp, 400, "Invalid send id") == 0 ? 1 : -1;
	}

	int64_t now_ms = (int64_t)time(NULL) * 1000LL;
	int valid = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT atype, expiration_date, deletion_date, disabled FROM sends WHERE uuid = ?1",
	                       -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, send_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			int atype = st->sql.column_int(stmt, 0);
			const char *exp_at = col_text_or_null(st, stmt, 1);
			const char *del_at = col_text_or_null(st, stmt, 2);
			int disabled = st->sql.column_int(stmt, 3) != 0;
			if (!disabled && atype == 1 && (!exp_at || !*exp_at || vault_sqlite_to_epoch_ms(exp_at) > now_ms) &&
			    (!del_at || !*del_at || vault_sqlite_to_epoch_ms(del_at) > now_ms)) {
				valid = 1;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	if (!valid) {
		return vault_resp_err(resp, 404, "Send file not found") == 0 ? 1 : -1;
	}

	char fpath[900];
	int fn = snprintf(fpath, sizeof(fpath), "%s/sends/%s/%s", st->data_dir, send_uuid, fid);
	if (fn < 0 || (size_t)fn >= sizeof(fpath)) {
		return vault_resp_err(resp, 400, "Invalid send file path") == 0 ? 1 : -1;
	}
	return read_binary_file_resp(fpath, resp);
}

// ---- Route dispatcher -------------------------------------------------------------------------

int vault_handle_api_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!st || !req || !req->path || !req->method || !resp) return 0;
	const char *p = req->path;
	const char *m = req->method;

	// Unauthenticated health/time endpoints
	if (strcmp(m, "GET") == 0 && (strcmp(p, "/alive") == 0 || strcmp(p, "/api/now") == 0)) {
		char now_sql[32];
		char iso[40];
		vault_now_sqlite(now_sql);
		vault_sqlite_to_iso8601(now_sql, iso);
		char json[64];
		int n = snprintf(json, sizeof(json), "\"%s\"", iso);
		if (n < 0 || (size_t)n >= sizeof(json)) return -1;
		return vault_resp_json(resp, 200, json, (size_t)n) == 0 ? 1 : -1;
	}

	// Attachment binary download: GET /attachments/{cid}/{aid} (supports ?token=<jwt> or Bearer JWT)
	if (strcmp(m, "GET") == 0 && strncmp(p, "/attachments/", 13) == 0) {
		const char *rest = p + 13;
		const char *slash = strchr(rest, '/');
		if (!slash || strchr(slash + 1, '/') != NULL) {
			return vault_resp_err(resp, 400, "Invalid attachment path") == 0 ? 1 : -1;
		}
		size_t cid_len = (size_t)(slash - rest);
		const char *aid = slash + 1;
		size_t aid_len = strlen(aid);
		if (!valid_id_segment(rest, cid_len) || !valid_id_segment(aid, aid_len)) {
			return vault_resp_err(resp, 400, "Invalid attachment id") == 0 ? 1 : -1;
		}
		char cid[64];
		memcpy(cid, rest, cid_len);
		cid[cid_len] = '\0';
		return handle_attachment_download(st, req, resp, cid, aid);
	}

	// Send file binary download: GET /sends/{id}/{fid}
	if (strcmp(m, "GET") == 0 && strncmp(p, "/sends/", 7) == 0) {
		const char *rest = p + 7;
		const char *slash = strchr(rest, '/');
		if (slash && strchr(slash + 1, '/') == NULL) {
			size_t sid_len = (size_t)(slash - rest);
			const char *fid = slash + 1;
			size_t fid_len = strlen(fid);
			if (!valid_id_segment(rest, sid_len) || !valid_id_segment(fid, fid_len)) {
				return vault_resp_err(resp, 400, "Invalid send file path") == 0 ? 1 : -1;
			}
			char sid[64];
			memcpy(sid, rest, sid_len);
			sid[sid_len] = '\0';
			return handle_send_file_download(st, resp, sid, fid);
		}
	}

	// Unauthenticated Send access: POST /api/sends/access/{accessId}
	if (strcmp(m, "POST") == 0 && strncmp(p, "/api/sends/access/", 18) == 0) {
		const char *aid = p + 18;
		size_t alen = strlen(aid);
		if (!valid_id_segment(aid, alen)) {
			return vault_resp_err(resp, 400, "Invalid accessId") == 0 ? 1 : -1;
		}
		return handle_send_access(st, req, resp, aid);
	}

	// Unauthenticated Send file access: POST /api/sends/{id}/access/file/{fid}
	if (strcmp(m, "POST") == 0 && strncmp(p, "/api/sends/", 11) == 0) {
		const char *rest = p + 11;
		const char *slash = strchr(rest, '/');
		if (slash && strncmp(slash, "/access/file/", 13) == 0) {
			size_t sid_len = (size_t)(slash - rest);
			const char *fid = slash + 13;
			size_t fid_len = strlen(fid);
			if (!valid_id_segment(rest, sid_len) || !valid_id_segment(fid, fid_len)) {
				return vault_resp_err(resp, 400, "Invalid send file access path") == 0 ? 1 : -1;
			}
			char sid[64];
			memcpy(sid, rest, sid_len);
			sid[sid_len] = '\0';
			return handle_send_access_file(st, req, resp, sid, fid);
		}
	}

	// All remaining /api/* endpoints handled here require Bearer JWT authentication.
	int is_sync = (strcmp(p, "/api/sync") == 0);
	int is_ciphers = (strcmp(p, "/api/ciphers") == 0 || strncmp(p, "/api/ciphers/", 13) == 0);
	int is_folders = (strcmp(p, "/api/folders") == 0 || strncmp(p, "/api/folders/", 13) == 0);
	int is_sends = (strcmp(p, "/api/sends") == 0 || strncmp(p, "/api/sends/", 11) == 0);
	if (!is_sync && !is_ciphers && !is_folders && !is_sends) return 0;

	vault_claims claims;
	memset(&claims, 0, sizeof(claims));
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		return vault_resp_err(resp, 401, "Unauthorized") == 0 ? 1 : -1;
	}

	if (is_sync) {
		if (strcmp(m, "GET") != 0) return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		return handle_sync(st, req, resp, &claims);
	}

	if (is_ciphers) {
		if (strcmp(p, "/api/ciphers") == 0) {
			if (strcmp(m, "GET") == 0) return handle_ciphers_list(st, resp, &claims);
			if (strcmp(m, "POST") == 0) return handle_cipher_create(st, req, resp, &claims, 0);
			if (strcmp(m, "DELETE") == 0) return handle_ciphers_bulk_hard_delete(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/create") == 0) {
			if (strcmp(m, "POST") == 0) return handle_cipher_create(st, req, resp, &claims, 1);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/delete") == 0) {
			if (strcmp(m, "PUT") == 0) return handle_ciphers_bulk_soft_delete(st, req, resp, &claims);
			if (strcmp(m, "POST") == 0) return handle_ciphers_bulk_hard_delete(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/restore") == 0) {
			if (strcmp(m, "PUT") == 0) return handle_ciphers_bulk_restore(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/import") == 0) {
			if (strcmp(m, "POST") == 0) return handle_ciphers_import(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/move") == 0) {
			if (strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) {
				return handle_ciphers_move(st, req, resp, &claims);
			}
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/purge") == 0) {
			if (strcmp(m, "POST") == 0) return handle_ciphers_purge(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/archive") == 0) {
			if (strcmp(m, "PUT") == 0) return handle_ciphers_archive_bulk(st, req, resp, &claims, 1);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/ciphers/unarchive") == 0) {
			if (strcmp(m, "PUT") == 0) return handle_ciphers_archive_bulk(st, req, resp, &claims, 0);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}

		// /api/ciphers/{id}[/{sub}]
		const char *rest = p + 13;
		const char *slash = strchr(rest, '/');
		size_t id_len = slash ? (size_t)(slash - rest) : strlen(rest);
		if (!valid_id_segment(rest, id_len)) {
			return vault_resp_err(resp, 400, "Invalid cipher id") == 0 ? 1 : -1;
		}
		char cid[64];
		memcpy(cid, rest, id_len);
		cid[id_len] = '\0';

		if (!slash) {
			if (strcmp(m, "GET") == 0) return handle_cipher_get(st, resp, &claims, cid);
			if (strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) {
				return handle_cipher_update(st, req, resp, &claims, cid);
			}
			if (strcmp(m, "DELETE") == 0) return handle_cipher_hard_delete(st, resp, &claims, cid);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		const char *sub = slash + 1;
		if (strcmp(sub, "details") == 0 && strcmp(m, "GET") == 0) {
			return handle_cipher_get(st, resp, &claims, cid);
		}
		if (strcmp(sub, "delete") == 0) {
			if (strcmp(m, "PUT") == 0) return handle_cipher_soft_delete(st, resp, &claims, cid);
			if (strcmp(m, "POST") == 0) return handle_cipher_hard_delete(st, resp, &claims, cid);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(sub, "restore") == 0 && strcmp(m, "PUT") == 0) {
			return handle_cipher_restore(st, resp, &claims, cid);
		}
		if (strcmp(sub, "partial") == 0 && strcmp(m, "PUT") == 0) {
			return handle_cipher_partial(st, req, resp, &claims, cid);
		}
		if (strcmp(sub, "archive") == 0 && strcmp(m, "PUT") == 0) {
			return handle_cipher_archive_single(st, resp, &claims, cid, 1);
		}
		if (strcmp(sub, "unarchive") == 0 && strcmp(m, "PUT") == 0) {
			return handle_cipher_archive_single(st, resp, &claims, cid, 0);
		}
		if (strncmp(sub, "attachment/", 11) == 0) {
			const char *arest = sub + 11;
			if (strcmp(arest, "v2") == 0) {
				if (strcmp(m, "POST") == 0) return handle_attachment_create_v2(st, req, resp, &claims, cid);
				return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
			}
			const char *aslash = strchr(arest, '/');
			size_t aid_len = aslash ? (size_t)(aslash - arest) : strlen(arest);
			if (!valid_id_segment(arest, aid_len)) {
				return vault_resp_err(resp, 400, "Invalid attachment id") == 0 ? 1 : -1;
			}
			char aid[64];
			memcpy(aid, arest, aid_len);
			aid[aid_len] = '\0';
			if (!aslash) {
				if (strcmp(m, "GET") == 0) return handle_attachment_get(st, resp, &claims, cid, aid);
				if (strcmp(m, "POST") == 0) return handle_attachment_upload(st, req, resp, &claims, cid, aid);
				if (strcmp(m, "DELETE") == 0) return handle_attachment_delete(st, resp, &claims, cid, aid);
				return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
			}
			if (strcmp(aslash + 1, "delete") == 0 && strcmp(m, "POST") == 0) {
				return handle_attachment_delete(st, resp, &claims, cid, aid);
			}
			return 0;
		}
		return 0;
	}

	if (is_folders) {
		if (strcmp(p, "/api/folders") == 0) {
			if (strcmp(m, "GET") == 0) return handle_folders_list(st, resp, &claims);
			if (strcmp(m, "POST") == 0) return handle_folder_create(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		const char *rest = p + 13;
		const char *slash = strchr(rest, '/');
		size_t id_len = slash ? (size_t)(slash - rest) : strlen(rest);
		if (!valid_id_segment(rest, id_len)) {
			return vault_resp_err(resp, 400, "Invalid folder id") == 0 ? 1 : -1;
		}
		char fid[64];
		memcpy(fid, rest, id_len);
		fid[id_len] = '\0';

		if (!slash) {
			if (strcmp(m, "GET") == 0) return handle_folder_get(st, resp, &claims, fid);
			if (strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) {
				return handle_folder_update(st, req, resp, &claims, fid);
			}
			if (strcmp(m, "DELETE") == 0) return handle_folder_delete(st, resp, &claims, fid);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(slash + 1, "delete") == 0 && strcmp(m, "POST") == 0) {
			return handle_folder_delete(st, resp, &claims, fid);
		}
		return 0;
	}

	if (is_sends) {
		if (strcmp(p, "/api/sends") == 0) {
			if (strcmp(m, "GET") == 0) return handle_sends_list(st, resp, &claims);
			if (strcmp(m, "POST") == 0) return handle_send_create(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(p, "/api/sends/file/v2") == 0) {
			if (strcmp(m, "POST") == 0) return handle_send_file_create_v2(st, req, resp, &claims);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		const char *rest = p + 11;
		const char *slash = strchr(rest, '/');
		size_t id_len = slash ? (size_t)(slash - rest) : strlen(rest);
		if (!valid_id_segment(rest, id_len)) {
			return vault_resp_err(resp, 400, "Invalid send id") == 0 ? 1 : -1;
		}
		char sid[64];
		memcpy(sid, rest, id_len);
		sid[id_len] = '\0';

		if (!slash) {
			if (strcmp(m, "GET") == 0) return handle_send_get(st, resp, &claims, sid);
			if (strcmp(m, "PUT") == 0) return handle_send_update(st, req, resp, &claims, sid);
			if (strcmp(m, "DELETE") == 0) return handle_send_delete(st, resp, &claims, sid);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		const char *sub = slash + 1;
		if (strcmp(sub, "remove-password") == 0) {
			if (strcmp(m, "PUT") == 0) return handle_send_remove_password(st, resp, &claims, sid);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strncmp(sub, "file/", 5) == 0) {
			const char *fid = sub + 5;
			size_t fid_len = strlen(fid);
			if (!valid_id_segment(fid, fid_len)) {
				return vault_resp_err(resp, 400, "Invalid send file id") == 0 ? 1 : -1;
			}
			if (strcmp(m, "POST") == 0) return handle_send_file_upload(st, req, resp, &claims, sid, fid);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		return 0;
	}

	return 0;
}
