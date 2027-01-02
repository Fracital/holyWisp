/*
 * apps/vault_org.c - Bitwarden / Vaultwarden 1.37.1 Organizations, Collections,
 * Organization Membership, and Cipher Sharing endpoints.
 */
#include "vault_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

// ---- Small local helpers ----------------------------------------------------------------------

static char *dup_str_org(const char *s) {
	if (!s) return NULL;
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (!p) return NULL;
	memcpy(p, s, n + 1);
	return p;
}

static void format_rl_ip_org(const hw_app_http_req *req, char out[128]) {
	const char *ip = (req && req->client_ip && req->client_ip[0]) ? req->client_ip : "unknown";
	snprintf(out, 128, "ip:%.120s", ip);
}

static int resp_rate_limited_org(hw_app_http_resp *resp, int retry_after) {
	if (retry_after < 1) retry_after = 60;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Retry-After: %d", retry_after);
	}
	return vault_resp_err(resp, 429, "Too many requests. Please try again later.") == 0 ? 1 : -1;
}

static int buf_append_lit(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static const char *col_text_or_null(vault_state *st, sqlite3_stmt *stmt, int col) {
	if (st->sql.column_type(stmt, col) == HW_SQLITE_NULL) return NULL;
	const unsigned char *t = st->sql.column_text(stmt, col);
	return t ? (const char *)t : NULL;
}

static int valid_id_segment(const char *s, size_t len) {
	if (!s || len == 0 || len >= 64) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!isalnum(c) && c != '-' && c != '_') return 0;
	}
	return 1;
}

static const int8_t VAULT_ORG_HEX_VAL[256] = {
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

static int query_get_param_ci(const char *query, const char *key, char *out, size_t out_cap) {
	if (!query || !key || !out || out_cap == 0) return -1;
	size_t klen = strlen(key);
	const char *p = query;
	unsigned char k0 = (unsigned char)tolower((unsigned char)key[0]);
	while (*p) {
		if (*p == '?') p++;
		const char *eq = strchr(p, '=');
		const char *amp = strchr(p, '&');
		const char *end = amp ? amp : p + strlen(p);
		if (eq && eq < end && (size_t)(eq - p) == klen && (klen == 0 || (unsigned char)tolower((unsigned char)*p) == k0) &&
		    strncasecmp(p, key, klen) == 0) {
			const char *v = eq + 1;
			size_t o = 0;
			while (v < end && o + 1 < out_cap) {
				if (*v == '%' && v + 2 < end) {
					int hi = VAULT_ORG_HEX_VAL[(unsigned char)v[1]];
					int lo = VAULT_ORG_HEX_VAL[(unsigned char)v[2]];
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

static const char *skip_ws_org(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static int json_array_next_org(const char **pos, const char *end, const char **elem_start, size_t *elem_len) {
	const char *p = skip_ws_org(*pos, end);
	if (p >= end || *p == ']') return 0;
	if (*p == ',') p = skip_ws_org(p + 1, end);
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

static int unescape_json_string_elem(const char *elem, size_t elen, char **out_str) {
	*out_str = NULL;
	if (!elem || elen < 2 || elem[0] != '"' || elem[elen - 1] != '"') return -1;
	// Wrap as {"v":<elem>} and delegate full RFC 8259 unescaping to vault_json_get_str_alloc.
	hw_buf tmp;
	hw_buf_init(&tmp);
	if (buf_append_lit(&tmp, "{\"v\":") != 0 || hw_buf_append(&tmp, elem, elen) != 0 ||
	    buf_append_lit(&tmp, "}") != 0) {
		hw_buf_free(&tmp);
		return -1;
	}
	int rc = vault_json_get_str_alloc((const char *)hw_buf_head(&tmp), hw_buf_avail(&tmp), "v", out_str, NULL);
	hw_buf_free(&tmp);
	return rc == 0 ? 0 : -1;
}

typedef struct str_list {
	char **items;
	size_t count;
	size_t cap;
} str_list;

static void str_list_free(str_list *l) {
	if (!l) return;
	for (size_t i = 0; i < l->count; i++) free(l->items[i]);
	free(l->items);
	l->items = NULL;
	l->count = 0;
	l->cap = 0;
}

static int str_list_push(str_list *l, char *owned_str) {
	if (l->count == l->cap) {
		size_t ncap = l->cap == 0 ? 8 : l->cap * 2;
		char **nitems = realloc(l->items, ncap * sizeof(*nitems));
		if (!nitems) {
			free(owned_str);
			return -1;
		}
		l->items = nitems;
		l->cap = ncap;
	}
	l->items[l->count++] = owned_str;
	return 0;
}

static int parse_json_str_array(const char *raw, size_t raw_len, str_list *out, size_t max_items, int validate_ids) {
	memset(out, 0, sizeof(*out));
	if (!raw || raw_len == 0) return 0;
	const char *end = raw + raw_len;
	const char *p = skip_ws_org(raw, end);
	if (p >= end || ((size_t)(end - p) == 4 && memcmp(p, "null", 4) == 0)) return 0;
	if (*p != '[') return -1;
	p++;

	const char *elem = NULL;
	size_t elen = 0;
	while (json_array_next_org(&p, end, &elem, &elen)) {
		if (out->count >= max_items) {
			str_list_free(out);
			return -1;
		}
		char *s = NULL;
		if (unescape_json_string_elem(elem, elen, &s) != 0 || !s) {
			str_list_free(out);
			return -1;
		}
		if (validate_ids && !valid_id_segment(s, strlen(s))) {
			free(s);
			str_list_free(out);
			return -1;
		}
		if (str_list_push(out, s) != 0) {
			str_list_free(out);
			return -1;
		}
	}
	return 0;
}

static int exec_sql_simple(vault_state *st, const char *sql, const char *p1) {
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) return -1;
	if (p1) st->sql.bind_text(stmt, 1, p1, -1, HW_SQLITE_TRANSIENT);
	int rc = st->sql.step(stmt);
	st->sql.finalize(stmt);
	return rc == HW_SQLITE_DONE ? 0 : -1;
}

// ---- Membership helper (caller holds st->db_mu) -----------------------------------------------

typedef struct org_membership {
	int found;
	int status;
	int atype;
	int access_all;
} org_membership;

static int get_org_membership_locked(vault_state *st, const char *user_uuid, const char *org_uuid,
                                     org_membership *out) {
	memset(out, 0, sizeof(*out));
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "SELECT status, atype, access_all FROM users_organizations "
	                       "WHERE user_uuid = ?1 AND org_uuid = ?2",
	                       -1, &stmt, NULL) != HW_SQLITE_OK) {
		return -1;
	}
	st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 2, org_uuid, -1, HW_SQLITE_TRANSIENT);
	if (st->sql.step(stmt) == HW_SQLITE_ROW) {
		out->found = 1;
		out->status = st->sql.column_int(stmt, 0);
		out->atype = st->sql.column_int(stmt, 1);
		out->access_all = st->sql.column_int(stmt, 2) != 0 ? 1 : 0;
	}
	st->sql.finalize(stmt);
	return 0;
}

static int is_confirmed_member(const org_membership *m) {
	return m->found && m->status == 2;
}

static int is_confirmed_admin(const org_membership *m) {
	return m->found && m->status == 2 && (m->atype == 0 || m->atype == 1);
}

static int is_confirmed_owner(const org_membership *m) {
	return m->found && m->status == 2 && m->atype == 0;
}

// ---- Exported locked helpers (caller holds st->db_mu) -----------------------------------------

int vault_org_append_profile_orgs_locked(vault_state *st, const char *user_uuid, hw_buf *out) {
	if (!st || !st->db || !user_uuid || !out) return -1;

	static const char k_perms[] = ",\"permissions\":{"
	                              "\"accessEventLogs\":false,"
	                              "\"accessImportExport\":false,"
	                              "\"accessReports\":false,"
	                              "\"createNewCollections\":false,"
	                              "\"editAnyCollection\":false,"
	                              "\"deleteAnyCollection\":false,"
	                              "\"manageGroups\":false,"
	                              "\"managePolicies\":false,"
	                              "\"manageSso\":false,"
	                              "\"manageUsers\":false,"
	                              "\"manageResetPassword\":false,"
	                              "\"manageScim\":false"
	                              "}";

	sqlite3_stmt *stmt = NULL;
	const char *sql = "SELECT o.uuid, o.name, uo.akey, uo.status, uo.atype "
	                  "FROM users_organizations uo "
	                  "JOIN organizations o ON o.uuid = uo.org_uuid "
	                  "WHERE uo.user_uuid = ?1 "
	                  "ORDER BY o.name";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) return -1;
	st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);

	int first = 1;
	int err = 0;
	while (st->sql.step(stmt) == HW_SQLITE_ROW) {
		const char *org_id = col_text_or_null(st, stmt, 0);
		const char *name = col_text_or_null(st, stmt, 1);
		const char *akey = col_text_or_null(st, stmt, 2);
		int status = st->sql.column_int(stmt, 3);
		int atype = st->sql.column_int(stmt, 4);

		if (!first && buf_append_lit(out, ",") != 0) {
			err = -1;
			break;
		}
		first = 0;

		if (buf_append_lit(out, "{") != 0 || vault_json_kv_str(out, "id", org_id ? org_id : "", 0) != 0 ||
		    vault_json_kv_str(out, "name", name ? name : "", 1) != 0 ||
		    vault_json_kv_bool(out, "useGroups", 0, 1) != 0 || vault_json_kv_bool(out, "useDirectory", 0, 1) != 0 ||
		    vault_json_kv_bool(out, "useEvents", 0, 1) != 0 || vault_json_kv_bool(out, "useTotp", 1, 1) != 0 ||
		    vault_json_kv_bool(out, "use2fa", 1, 1) != 0 || vault_json_kv_bool(out, "useApi", 0, 1) != 0 ||
		    vault_json_kv_bool(out, "usePolicies", 0, 1) != 0 || vault_json_kv_bool(out, "useSso", 0, 1) != 0 ||
		    vault_json_kv_bool(out, "selfHost", 1, 1) != 0 || vault_json_kv_bool(out, "usersGetPremium", 1, 1) != 0 ||
		    buf_append_lit(out, ",\"seats\":null,\"maxCollections\":null,\"maxStorageGb\":null") != 0 ||
		    vault_json_kv_str_or_null(out, "key", (akey && *akey) ? akey : NULL, 1) != 0 ||
		    vault_json_kv_int(out, "status", status, 1) != 0 || vault_json_kv_int(out, "type", atype, 1) != 0 ||
		    vault_json_kv_bool(out, "enabled", 1, 1) != 0 || buf_append_lit(out, k_perms) != 0 ||
		    vault_json_kv_str(out, "object", "profileOrganization", 1) != 0 || buf_append_lit(out, "}") != 0) {
			err = -1;
			break;
		}
	}
	st->sql.finalize(stmt);
	return err;
}

static int append_collection_details_obj(hw_buf *out, const char *col_id, const char *org_id, const char *name,
                                         const char *external_id, int read_only, int hide_passwords, int manage) {
	if (buf_append_lit(out, "{") != 0 || vault_json_kv_str(out, "id", col_id ? col_id : "", 0) != 0 ||
	    vault_json_kv_str(out, "organizationId", org_id ? org_id : "", 1) != 0 ||
	    vault_json_kv_str(out, "name", name ? name : "", 1) != 0 ||
	    vault_json_kv_str_or_null(out, "externalId", (external_id && *external_id) ? external_id : NULL, 1) != 0 ||
	    vault_json_kv_bool(out, "readOnly", read_only ? 1 : 0, 1) != 0 ||
	    vault_json_kv_bool(out, "hidePasswords", hide_passwords ? 1 : 0, 1) != 0 ||
	    vault_json_kv_bool(out, "manage", manage ? 1 : 0, 1) != 0 ||
	    vault_json_kv_str(out, "object", "collectionDetails", 1) != 0 || buf_append_lit(out, "}") != 0) {
		return -1;
	}
	return 0;
}

int vault_org_append_sync_collections_locked(vault_state *st, const char *user_uuid, hw_buf *out) {
	if (!st || !st->db || !user_uuid || !out) return -1;

	sqlite3_stmt *stmt = NULL;
	const char *sql =
	    "SELECT c.uuid, c.org_uuid, c.name, c.external_id, "
	    "CASE WHEN uo.atype IN (0, 1) OR uo.access_all = 1 THEN 0 ELSE COALESCE(uc.read_only, 0) END, "
	    "CASE WHEN uo.atype IN (0, 1) OR uo.access_all = 1 THEN 0 ELSE COALESCE(uc.hide_passwords, 0) END, "
	    "CASE WHEN uo.atype IN (0, 1) OR uo.access_all = 1 THEN 1 ELSE COALESCE(uc.manage, 0) END "
	    "FROM collections c "
	    "JOIN users_organizations uo ON uo.org_uuid = c.org_uuid AND uo.user_uuid = ?1 AND uo.status = 2 "
	    "LEFT JOIN users_collections uc ON uc.collection_uuid = c.uuid AND uc.user_uuid = ?1 "
	    "WHERE uo.access_all = 1 OR uo.atype IN (0, 1) OR uc.user_uuid IS NOT NULL "
	    "ORDER BY c.name";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) return -1;
	st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);

	int first = 1;
	int err = 0;
	while (st->sql.step(stmt) == HW_SQLITE_ROW) {
		const char *cid = col_text_or_null(st, stmt, 0);
		const char *oid = col_text_or_null(st, stmt, 1);
		const char *name = col_text_or_null(st, stmt, 2);
		const char *ext = col_text_or_null(st, stmt, 3);
		int read_only = st->sql.column_int(stmt, 4) != 0;
		int hide_pw = st->sql.column_int(stmt, 5) != 0;
		int manage = st->sql.column_int(stmt, 6) != 0;

		if (!first && buf_append_lit(out, ",") != 0) {
			err = -1;
			break;
		}
		first = 0;
		if (append_collection_details_obj(out, cid, oid, name, ext, read_only, hide_pw, manage) != 0) {
			err = -1;
			break;
		}
	}
	st->sql.finalize(stmt);
	return err;
}

int vault_org_append_cipher_cols_locked(vault_state *st, const char *cipher_uuid, hw_buf *out) {
	if (!st || !st->db || !cipher_uuid || !out) return -1;

	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "SELECT collection_uuid FROM ciphers_collections WHERE cipher_uuid = ?1 "
	                       "ORDER BY collection_uuid",
	                       -1, &stmt, NULL) != HW_SQLITE_OK) {
		return -1;
	}
	st->sql.bind_text(stmt, 1, cipher_uuid, -1, HW_SQLITE_TRANSIENT);

	int first = 1;
	int err = 0;
	while (st->sql.step(stmt) == HW_SQLITE_ROW) {
		const char *col_id = col_text_or_null(st, stmt, 0);
		if (!col_id || !*col_id) continue;
		if (!first && buf_append_lit(out, ",") != 0) {
			err = -1;
			break;
		}
		first = 0;
		if (vault_json_str(out, col_id) != 0) {
			err = -1;
			break;
		}
	}
	st->sql.finalize(stmt);
	return err;
}

int vault_org_cipher_access_locked(vault_state *st, const char *user_uuid, const char *org_uuid,
                                   const char *cipher_uuid, int *can_edit, int *can_view_pw) {
	if (can_edit) *can_edit = 0;
	if (can_view_pw) *can_view_pw = 0;
	if (!st || !st->db || !user_uuid || !org_uuid || !cipher_uuid) return -1;

	org_membership mem;
	if (get_org_membership_locked(st, user_uuid, org_uuid, &mem) != 0 || !is_confirmed_member(&mem)) {
		return -1;
	}
	if (mem.atype == 0 || mem.atype == 1 || mem.access_all) {
		if (can_edit) *can_edit = 1;
		if (can_view_pw) *can_view_pw = 1;
		return 0;
	}

	sqlite3_stmt *stmt = NULL;
	const char *sql = "SELECT uc.read_only, uc.hide_passwords "
	                  "FROM ciphers_collections cc "
	                  "JOIN users_collections uc ON uc.collection_uuid = cc.collection_uuid "
	                  "WHERE cc.cipher_uuid = ?1 AND uc.user_uuid = ?2";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) != HW_SQLITE_OK) return -1;
	st->sql.bind_text(stmt, 1, cipher_uuid, -1, HW_SQLITE_TRANSIENT);
	st->sql.bind_text(stmt, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);

	int found = 0;
	int edit = 0;
	int view_pw = 0;
	while (st->sql.step(stmt) == HW_SQLITE_ROW) {
		found = 1;
		if (st->sql.column_int(stmt, 0) == 0) edit = 1;
		if (st->sql.column_int(stmt, 1) == 0) view_pw = 1;
	}
	st->sql.finalize(stmt);
	if (!found) return -1;

	if (can_edit) *can_edit = edit;
	if (can_view_pw) *can_view_pw = view_pw;
	return 0;
}

int vault_org_can_write_locked(vault_state *st, const char *user_uuid, const char *org_uuid, const char *const *col_ids,
                               size_t col_count) {
	if (!st || !st->db || !user_uuid || !org_uuid || !*org_uuid) return -1;

	org_membership mem;
	if (get_org_membership_locked(st, user_uuid, org_uuid, &mem) != 0 || !is_confirmed_member(&mem)) {
		return -1;
	}
	int is_priv = (mem.atype == 0 || mem.atype == 1 || mem.access_all);
	if (col_count == 0) {
		return is_priv ? 0 : -1;
	}
	if (!col_ids) return -1;

	sqlite3_stmt *chk_col = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT 1 FROM collections WHERE uuid = ?1 AND org_uuid = ?2", -1, &chk_col, NULL) !=
	    HW_SQLITE_OK) {
		return -1;
	}

	sqlite3_stmt *chk_uc = NULL;
	if (!is_priv) {
		if (st->sql.prepare_v2(st->db,
		                       "SELECT read_only FROM users_collections WHERE user_uuid = ?1 AND collection_uuid = ?2",
		                       -1, &chk_uc, NULL) != HW_SQLITE_OK) {
			st->sql.finalize(chk_col);
			return -1;
		}
	}

	int allowed = 1;
	for (size_t i = 0; i < col_count; i++) {
		if (!col_ids[i] || !col_ids[i][0]) {
			allowed = 0;
			break;
		}
		st->sql.reset(chk_col);
		st->sql.clear_bindings(chk_col);
		st->sql.bind_text(chk_col, 1, col_ids[i], -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(chk_col, 2, org_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(chk_col) != HW_SQLITE_ROW) {
			allowed = 0;
			break;
		}
		if (!is_priv) {
			st->sql.reset(chk_uc);
			st->sql.clear_bindings(chk_uc);
			st->sql.bind_text(chk_uc, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(chk_uc, 2, col_ids[i], -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(chk_uc) != HW_SQLITE_ROW || st->sql.column_int(chk_uc, 0) != 0) {
				allowed = 0;
				break;
			}
		}
	}

	if (chk_uc) st->sql.finalize(chk_uc);
	st->sql.finalize(chk_col);
	return allowed ? 0 : -1;
}

// ---- Organization & Org-Cipher JSON builders --------------------------------------------------

static int append_org_json_locked(vault_state *st, const char *org_id, hw_buf *out) {
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(
	        st->db, "SELECT uuid, name, billing_email, public_key, private_key FROM organizations WHERE uuid = ?1", -1,
	        &stmt, NULL) != HW_SQLITE_OK) {
		return -1;
	}
	st->sql.bind_text(stmt, 1, org_id, -1, HW_SQLITE_TRANSIENT);
	if (st->sql.step(stmt) != HW_SQLITE_ROW) {
		st->sql.finalize(stmt);
		return 1; // not found
	}

	const char *uuid = col_text_or_null(st, stmt, 0);
	const char *name = col_text_or_null(st, stmt, 1);
	const char *billing = col_text_or_null(st, stmt, 2);
	const char *pub = col_text_or_null(st, stmt, 3);
	const char *priv = col_text_or_null(st, stmt, 4);
	int has_keys = (pub && *pub && priv && *priv) ? 1 : 0;

	int rc = 0;
	if (buf_append_lit(out, "{") != 0 || vault_json_kv_str(out, "id", uuid ? uuid : "", 0) != 0 ||
	    vault_json_kv_str(out, "name", name ? name : "", 1) != 0 ||
	    vault_json_kv_str(out, "billingEmail", billing ? billing : "", 1) != 0 ||
	    buf_append_lit(out, ",\"businessName\":null,\"businessAddress1\":null,\"businessAddress2\":null,"
	                        "\"businessAddress3\":null,\"businessCountry\":null,\"businessTaxNumber\":null") != 0 ||
	    vault_json_kv_int(out, "planType", 6, 1) != 0 ||
	    buf_append_lit(
	        out, ",\"seats\":null,\"maxAutoscaleSeats\":null,\"maxCollections\":null,\"maxStorageGb\":null") != 0 ||
	    vault_json_kv_bool(out, "usePolicies", 0, 1) != 0 || vault_json_kv_bool(out, "useSso", 0, 1) != 0 ||
	    vault_json_kv_bool(out, "useKeyConnector", 0, 1) != 0 || vault_json_kv_bool(out, "useScim", 0, 1) != 0 ||
	    vault_json_kv_bool(out, "useGroups", 0, 1) != 0 || vault_json_kv_bool(out, "useDirectory", 0, 1) != 0 ||
	    vault_json_kv_bool(out, "useEvents", 0, 1) != 0 || vault_json_kv_bool(out, "useTotp", 1, 1) != 0 ||
	    vault_json_kv_bool(out, "use2fa", 1, 1) != 0 || vault_json_kv_bool(out, "useApi", 0, 1) != 0 ||
	    vault_json_kv_bool(out, "useResetPassword", 0, 1) != 0 ||
	    vault_json_kv_bool(out, "useSecretsManager", 0, 1) != 0 || vault_json_kv_bool(out, "selfHost", 1, 1) != 0 ||
	    vault_json_kv_bool(out, "usersGetPremium", 1, 1) != 0 || vault_json_kv_bool(out, "enabled", 1, 1) != 0 ||
	    vault_json_kv_bool(out, "hasPublicAndPrivateKeys", has_keys, 1) != 0 ||
	    vault_json_kv_str(out, "object", "organization", 1) != 0 || buf_append_lit(out, "}") != 0) {
		rc = -1;
	}
	st->sql.finalize(stmt);
	return rc;
}

static int append_org_cipher_json_locked(vault_state *st, sqlite3_stmt *stmt, const char *obj_name, hw_buf *out) {
	// Columns: uuid, created_at, updated_at, organization_uuid, atype, name, notes, fields,
	//          data, password_history, deleted_at, reprompt, key
	const char *uuid = col_text_or_null(st, stmt, 0);
	const char *created_at = col_text_or_null(st, stmt, 1);
	const char *updated_at = col_text_or_null(st, stmt, 2);
	const char *org_uuid = col_text_or_null(st, stmt, 3);
	int atype = st->sql.column_int(stmt, 4);
	const char *name = col_text_or_null(st, stmt, 5);
	const char *notes = col_text_or_null(st, stmt, 6);
	const char *fields = col_text_or_null(st, stmt, 7);
	const char *data = col_text_or_null(st, stmt, 8);
	const char *pw_hist = col_text_or_null(st, stmt, 9);
	const char *deleted_at = col_text_or_null(st, stmt, 10);
	int reprompt = st->sql.column_type(stmt, 11) == HW_SQLITE_NULL ? 0 : st->sql.column_int(stmt, 11);
	const char *key = col_text_or_null(st, stmt, 12);

	char created_iso[40] = "";
	char updated_iso[40] = "";
	char deleted_iso[40] = "";
	if (created_at) vault_sqlite_to_iso8601(created_at, created_iso);
	if (updated_at) vault_sqlite_to_iso8601(updated_at, updated_iso);
	if (deleted_at && *deleted_at) vault_sqlite_to_iso8601(deleted_at, deleted_iso);

	if (buf_append_lit(out, "{") != 0 || vault_json_kv_str(out, "object", obj_name, 0) != 0 ||
	    vault_json_kv_str(out, "id", uuid ? uuid : "", 1) != 0 || vault_json_kv_int(out, "type", atype, 1) != 0 ||
	    vault_json_kv_str(out, "creationDate", created_iso, 1) != 0 ||
	    vault_json_kv_str(out, "revisionDate", updated_iso, 1) != 0 ||
	    vault_json_kv_str_or_null(out, "deletedDate", deleted_iso[0] ? deleted_iso : NULL, 1) != 0 ||
	    vault_json_kv_int(out, "reprompt", reprompt, 1) != 0 ||
	    vault_json_kv_str_or_null(out, "organizationId", (org_uuid && *org_uuid) ? org_uuid : NULL, 1) != 0 ||
	    vault_json_kv_str_or_null(out, "folderId", NULL, 1) != 0 || vault_json_kv_bool(out, "favorite", 0, 1) != 0 ||
	    vault_json_kv_bool(out, "edit", 1, 1) != 0 || vault_json_kv_bool(out, "viewPassword", 1, 1) != 0 ||
	    buf_append_lit(out, ",\"permissions\":{\"delete\":true,\"restore\":true}") != 0 ||
	    vault_json_kv_str_or_null(out, "key", (key && *key) ? key : NULL, 1) != 0 ||
	    buf_append_lit(out, ",\"attachments\":null") != 0 ||
	    vault_json_kv_bool(out, "organizationUseTotp", 1, 1) != 0 || buf_append_lit(out, ",\"collectionIds\":[") != 0) {
		return -1;
	}
	if (uuid && vault_org_append_cipher_cols_locked(st, uuid, out) != 0) return -1;
	if (buf_append_lit(out, "]") != 0 || vault_json_kv_str(out, "name", name ? name : "", 1) != 0 ||
	    vault_json_kv_str_or_null(out, "notes", notes, 1) != 0 || buf_append_lit(out, ",\"fields\":") != 0) {
		return -1;
	}
	if (fields && *fields && strcmp(fields, "null") != 0) {
		if (vault_json_append_camel(out, fields) != 0) return -1;
	} else if (buf_append_lit(out, "null") != 0) {
		return -1;
	}
	if (buf_append_lit(out, ",\"passwordHistory\":") != 0) return -1;
	if (pw_hist && *pw_hist && strcmp(pw_hist, "null") != 0) {
		if (vault_json_append_camel(out, pw_hist) != 0) return -1;
	} else if (buf_append_lit(out, "null") != 0) {
		return -1;
	}

	const char *d = (data && *data && strcmp(data, "null") != 0) ? data : NULL;
	static const char *const slot_names[5] = {"login", "secureNote", "card", "identity", "sshKey"};
	for (int t = 1; t <= 5; t++) {
		if (buf_append_lit(out, ",\"") != 0 || buf_append_lit(out, slot_names[t - 1]) != 0 ||
		    buf_append_lit(out, "\":") != 0) {
			return -1;
		}
		if (atype == t) {
			if (d) {
				if (vault_json_append_camel(out, d) != 0) return -1;
			} else if (t == 2) {
				if (buf_append_lit(out, "{\"type\":0}") != 0) return -1;
			} else if (buf_append_lit(out, "{}") != 0) {
				return -1;
			}
		} else if (buf_append_lit(out, "null") != 0) {
			return -1;
		}
	}
	return buf_append_lit(out, "}");
}

// ---- Collection user assignment helper (caller holds st->db_mu inside tx) ---------------------

static int apply_collection_users_locked(vault_state *st, const char *org_id, const char *col_id, const char *raw_users,
                                         size_t raw_len) {
	if (!raw_users || raw_len == 0) return 0;
	const char *end = raw_users + raw_len;
	const char *p = skip_ws_org(raw_users, end);
	if (p >= end || *p != '[') return 0;
	p++;

	sqlite3_stmt *lookup = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "SELECT user_uuid FROM users_organizations "
	                       "WHERE (uuid = ?1 OR user_uuid = ?1) AND org_uuid = ?2",
	                       -1, &lookup, NULL) != HW_SQLITE_OK) {
		return -1;
	}
	sqlite3_stmt *ins = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "INSERT OR REPLACE INTO users_collections "
	                       "(user_uuid, collection_uuid, read_only, hide_passwords, manage) "
	                       "VALUES (?1, ?2, ?3, ?4, ?5)",
	                       -1, &ins, NULL) != HW_SQLITE_OK) {
		st->sql.finalize(lookup);
		return -1;
	}

	const char *elem = NULL;
	size_t elen = 0;
	int err = 0;
	while (json_array_next_org(&p, end, &elem, &elen)) {
		char ref_id[64] = "";
		if (vault_json_get_str(elem, elen, "id", ref_id, sizeof(ref_id)) != 0 || !ref_id[0]) continue;
		int read_only = 0;
		int hide_pw = 0;
		int manage = 0;
		(void)vault_json_get_bool(elem, elen, "readOnly", &read_only);
		(void)vault_json_get_bool(elem, elen, "hidePasswords", &hide_pw);
		(void)vault_json_get_bool(elem, elen, "manage", &manage);

		st->sql.reset(lookup);
		st->sql.clear_bindings(lookup);
		st->sql.bind_text(lookup, 1, ref_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(lookup, 2, org_id, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(lookup) != HW_SQLITE_ROW) continue;
		const char *target_uid = col_text_or_null(st, lookup, 0);
		if (!target_uid || !*target_uid) continue;

		char uid_copy[64];
		snprintf(uid_copy, sizeof(uid_copy), "%s", target_uid);

		st->sql.reset(ins);
		st->sql.clear_bindings(ins);
		st->sql.bind_text(ins, 1, uid_copy, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(ins, 2, col_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int(ins, 3, read_only ? 1 : 0);
		st->sql.bind_int(ins, 4, hide_pw ? 1 : 0);
		st->sql.bind_int(ins, 5, manage ? 1 : 0);
		if (st->sql.step(ins) != HW_SQLITE_DONE) {
			err = -1;
			break;
		}
	}

	st->sql.finalize(ins);
	st->sql.finalize(lookup);
	return err;
}

// ---- Organization HTTP handlers ---------------------------------------------------------------

static int handle_org_create(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                             const vault_claims *claims) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	char *name = NULL;
	char *billing = NULL;
	char *akey = NULL;
	char *col_name = NULL;
	char *pub_key = NULL;
	char *priv_key = NULL;

	int nrc = vault_json_get_str_alloc(body, blen, "name", &name, NULL);
	int brc = vault_json_get_str_alloc(body, blen, "billingEmail", &billing, NULL);
	int krc = vault_json_get_str_alloc(body, blen, "key", &akey, NULL);
	int crc = vault_json_get_str_alloc(body, blen, "collectionName", &col_name, NULL);

	size_t keys_len = 0;
	char *keys_raw = vault_json_get_raw(body, blen, "keys", &keys_len);
	if (keys_raw && keys_len > 0 && keys_raw[0] == '{') {
		(void)vault_json_get_str_alloc(keys_raw, keys_len, "publicKey", &pub_key, NULL);
		(void)vault_json_get_str_alloc(keys_raw, keys_len, "encryptedPrivateKey", &priv_key, NULL);
	}
	free(keys_raw);

	if (nrc != 0 || !name || !*name || krc != 0 || !akey || !*akey) {
		free(name);
		free(billing);
		free(akey);
		free(col_name);
		free(pub_key);
		free(priv_key);
		return vault_resp_err(resp, 400, "Organization name and key are required") == 0 ? 1 : -1;
	}
	if (brc != 0 || !billing || !*billing) {
		free(billing);
		billing = strdup(claims->email[0] ? claims->email : "");
	}
	if (crc != 0 || !col_name || !*col_name) {
		free(col_name);
		col_name = strdup("Default Collection");
	}
	if (!billing || !col_name) {
		free(name);
		free(billing);
		free(akey);
		free(col_name);
		free(pub_key);
		free(priv_key);
		return -1;
	}

	char org_uuid[37];
	char uo_uuid[37];
	char col_uuid[37];
	char now_sql[32];
	vault_uuid_v4(org_uuid);
	vault_uuid_v4(uo_uuid);
	vault_uuid_v4(col_uuid);
	vault_now_sqlite(now_sql);

	hw_buf out;
	hw_buf_init(&out);
	int irc = -1;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		sqlite3_stmt *s1 = NULL;
		sqlite3_stmt *s2 = NULL;
		sqlite3_stmt *s3 = NULL;
		int ok = 1;

		if (st->sql.prepare_v2(st->db,
		                       "INSERT INTO organizations (uuid, name, billing_email, private_key, public_key) "
		                       "VALUES (?1, ?2, ?3, ?4, ?5)",
		                       -1, &s1, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(s1, 1, org_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(s1, 2, name, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(s1, 3, billing, -1, HW_SQLITE_TRANSIENT);
			if (priv_key && *priv_key) {
				st->sql.bind_text(s1, 4, priv_key, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(s1, 4);
			}
			if (pub_key && *pub_key) {
				st->sql.bind_text(s1, 5, pub_key, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(s1, 5);
			}
			if (st->sql.step(s1) != HW_SQLITE_DONE) ok = 0;
			st->sql.finalize(s1);
		} else {
			ok = 0;
		}

		if (ok && st->sql.prepare_v2(st->db,
		                             "INSERT INTO users_organizations "
		                             "(uuid, user_uuid, org_uuid, access_all, akey, status, atype) "
		                             "VALUES (?1, ?2, ?3, 1, ?4, 2, 0)",
		                             -1, &s2, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(s2, 1, uo_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(s2, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(s2, 3, org_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(s2, 4, akey, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(s2) != HW_SQLITE_DONE) ok = 0;
			st->sql.finalize(s2);
		} else {
			ok = 0;
		}

		if (ok && st->sql.prepare_v2(st->db,
		                             "INSERT INTO collections (uuid, org_uuid, name, external_id) "
		                             "VALUES (?1, ?2, ?3, NULL)",
		                             -1, &s3, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(s3, 1, col_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(s3, 2, org_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(s3, 3, col_name, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(s3) != HW_SQLITE_DONE) ok = 0;
			st->sql.finalize(s3);
		} else {
			ok = 0;
		}

		if (ok) {
			touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (append_org_json_locked(st, org_uuid, &out) != 0) ok = 0;
		}
		if (ok && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) == HW_SQLITE_OK) {
			irc = 0;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	free(name);
	free(billing);
	free(akey);
	free(col_name);
	free(pub_key);
	free(priv_key);

	if (irc != 0) {
		hw_buf_free(&out);
		return vault_resp_err(resp, 500, "Failed to create organization") == 0 ? 1 : -1;
	}
	vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_get(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims, const char *org_id) {
	hw_buf out;
	hw_buf_init(&out);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_member(&mem)) {
		status = 403;
	} else {
		int grc = append_org_json_locked(st, org_id, &out);
		if (grc == 1) {
			status = 404;
		} else if (grc != 0) {
			status = 500;
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 403) return vault_resp_err(resp, 403, "Access denied") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Organization not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to load organization") == 0 ? 1 : -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_update(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                             const vault_claims *claims, const char *org_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	char *name = NULL;
	char *billing = NULL;
	int nrc = vault_json_get_str_alloc(body, blen, "name", &name, NULL);
	int brc = vault_json_get_str_alloc(body, blen, "billingEmail", &billing, NULL);
	if (nrc < 0 || brc < 0) {
		free(name);
		free(billing);
		return vault_resp_err(resp, 400, "Invalid organization payload") == 0 ? 1 : -1;
	}

	hw_buf out;
	hw_buf_init(&out);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else {
		sqlite3_stmt *stmt = NULL;
		const char *sql = "UPDATE organizations SET "
		                  "name = COALESCE(?1, name), "
		                  "billing_email = COALESCE(?2, billing_email) "
		                  "WHERE uuid = ?3";
		if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			if (nrc == 0 && name && *name) {
				st->sql.bind_text(stmt, 1, name, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 1);
			}
			if (brc == 0 && billing) {
				st->sql.bind_text(stmt, 2, billing, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 2);
			}
			st->sql.bind_text(stmt, 3, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) status = 500;
			st->sql.finalize(stmt);
		} else {
			status = 500;
		}
		if (status == 200) {
			int grc = append_org_json_locked(st, org_id, &out);
			if (grc == 1) {
				status = 404;
			} else if (grc != 0) {
				status = 500;
			}
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	free(name);
	free(billing);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Organization not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to update organization") == 0 ? 1 : -1;
	}
	vault_ws_notify_org(st, org_id, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_delete(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                             const vault_claims *claims, const char *org_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	char pw_hash[512] = "";
	if (!body || blen == 0 || vault_json_get_str(body, blen, "masterPasswordHash", pw_hash, sizeof(pw_hash)) != 0 ||
	    !pw_hash[0]) {
		return vault_resp_err(resp, 400, "masterPasswordHash is required") == 0 ? 1 : -1;
	}

	// Verify caller is Owner before expensive PBKDF2 verification.
	int is_owner = 0;
	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) == 0 && is_confirmed_owner(&mem)) {
		is_owner = 1;
	}
	pthread_mutex_unlock(&st->db_mu);
	if (!is_owner) {
		return vault_resp_err(resp, 403, "Only an organization owner can delete the organization") == 0 ? 1 : -1;
	}

	char ip_key[128];
	char u_key[128];
	format_rl_ip_org(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims->user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		return resp_rate_limited_org(resp, retry_after);
	}

	if (!vault_verify_user_password(st, claims->user_uuid, pw_hash)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		return vault_resp_err(resp, 400, "Invalid master password") == 0 ? 1 : -1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);

	char now_sql[32];
	vault_now_sqlite(now_sql);
	int status = 200;
	str_list att_files;
	str_list att_ciphers;
	str_list members;
	memset(&att_files, 0, sizeof(att_files));
	memset(&att_ciphers, 0, sizeof(att_ciphers));
	memset(&members, 0, sizeof(members));

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		org_membership mem2;
		if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem2) != 0 || !is_confirmed_owner(&mem2)) {
			status = 403;
		} else {
			int ok = 1;

			// Collect attachment paths on disk before deleting attachment rows.
			sqlite3_stmt *asel = NULL;
			if (st->sql.prepare_v2(st->db,
			                       "SELECT cipher_uuid, id FROM attachments WHERE cipher_uuid IN "
			                       "(SELECT uuid FROM ciphers WHERE organization_uuid = ?1)",
			                       -1, &asel, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(asel, 1, org_id, -1, HW_SQLITE_TRANSIENT);
				while (st->sql.step(asel) == HW_SQLITE_ROW) {
					const char *cid_col = col_text_or_null(st, asel, 0);
					const char *aid_col = col_text_or_null(st, asel, 1);
					if (cid_col && aid_col && valid_id_segment(cid_col, strlen(cid_col)) &&
					    valid_id_segment(aid_col, strlen(aid_col))) {
						char fpath[900];
						int fn = snprintf(fpath, sizeof(fpath), "%s/%s/%s", st->attachments_dir, cid_col, aid_col);
						if (fn > 0 && (size_t)fn < sizeof(fpath)) {
							char *fdup = dup_str_org(fpath);
							if (!fdup || str_list_push(&att_files, fdup) != 0) {
								ok = 0;
								break;
							}
						}
						char *cdup = dup_str_org(cid_col);
						if (!cdup || str_list_push(&att_ciphers, cdup) != 0) {
							ok = 0;
							break;
						}
					}
				}
				st->sql.finalize(asel);
			} else {
				ok = 0;
			}

			// Collect confirmed member UUIDs before deleting membership rows.
			sqlite3_stmt *msel = NULL;
			if (ok && st->sql.prepare_v2(st->db,
			                             "SELECT user_uuid FROM users_organizations WHERE org_uuid = ?1 AND status = 2",
			                             -1, &msel, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(msel, 1, org_id, -1, HW_SQLITE_TRANSIENT);
				while (st->sql.step(msel) == HW_SQLITE_ROW) {
					const char *mu = col_text_or_null(st, msel, 0);
					if (mu && *mu) {
						char *mdup = dup_str_org(mu);
						if (!mdup || str_list_push(&members, mdup) != 0) {
							ok = 0;
							break;
						}
					}
				}
				st->sql.finalize(msel);
			} else if (ok) {
				ok = 0;
			}

			ok = ok && (exec_sql_simple(st,
			                            "DELETE FROM ciphers_collections WHERE collection_uuid IN "
			                            "(SELECT uuid FROM collections WHERE org_uuid = ?1) "
			                            "OR cipher_uuid IN (SELECT uuid FROM ciphers WHERE organization_uuid = ?1)",
			                            org_id) == 0);
			ok = ok && (exec_sql_simple(st,
			                            "DELETE FROM users_collections WHERE collection_uuid IN "
			                            "(SELECT uuid FROM collections WHERE org_uuid = ?1)",
			                            org_id) == 0);
			ok = ok && (exec_sql_simple(st,
			                            "DELETE FROM favorites WHERE cipher_uuid IN "
			                            "(SELECT uuid FROM ciphers WHERE organization_uuid = ?1)",
			                            org_id) == 0);
			ok = ok && (exec_sql_simple(st,
			                            "DELETE FROM archives WHERE cipher_uuid IN "
			                            "(SELECT uuid FROM ciphers WHERE organization_uuid = ?1)",
			                            org_id) == 0);
			ok = ok && (exec_sql_simple(st,
			                            "DELETE FROM folders_ciphers WHERE cipher_uuid IN "
			                            "(SELECT uuid FROM ciphers WHERE organization_uuid = ?1)",
			                            org_id) == 0);
			ok = ok && (exec_sql_simple(st,
			                            "DELETE FROM attachments WHERE cipher_uuid IN "
			                            "(SELECT uuid FROM ciphers WHERE organization_uuid = ?1)",
			                            org_id) == 0);
			ok = ok && (exec_sql_simple(st, "DELETE FROM ciphers WHERE organization_uuid = ?1", org_id) == 0);
			ok = ok && (exec_sql_simple(st, "DELETE FROM collections WHERE org_uuid = ?1", org_id) == 0);
			ok = ok && (exec_sql_simple(st, "DELETE FROM users_organizations WHERE org_uuid = ?1", org_id) == 0);
			ok = ok && (exec_sql_simple(st, "DELETE FROM organizations WHERE uuid = ?1", org_id) == 0);
			if (!ok) status = 500;
		}
		if (status == 200) {
			if (members.count > 0) {
				for (size_t i = 0; i < members.count; i++) {
					touch_user_updated_locked(st, members.items[i], now_sql);
				}
			} else {
				touch_user_updated_locked(st, claims->user_uuid, now_sql);
			}
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		str_list_free(&att_files);
		str_list_free(&att_ciphers);
		str_list_free(&members);
		if (status == 403) return vault_resp_err(resp, 403, "Owner required") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to delete organization") == 0 ? 1 : -1;
	}

	for (size_t i = 0; i < att_files.count; i++) {
		(void)unlink(att_files.items[i]);
	}
	for (size_t i = 0; i < att_ciphers.count; i++) {
		char dir_path[800];
		int dn = snprintf(dir_path, sizeof(dir_path), "%s/%s", st->attachments_dir, att_ciphers.items[i]);
		if (dn > 0 && (size_t)dn < sizeof(dir_path)) (void)rmdir(dir_path);
	}
	if (members.count > 0) {
		for (size_t i = 0; i < members.count; i++) {
			vault_ws_notify_user(st, members.items[i], claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
		}
	} else {
		vault_ws_notify_user(st, claims->user_uuid, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	}

	str_list_free(&att_files);
	str_list_free(&att_ciphers);
	str_list_free(&members);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

// ---- Collections HTTP handlers ----------------------------------------------------------------

static int handle_collections_user_list(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims) {
	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	pthread_mutex_lock(&st->db_mu);
	int crc = vault_org_append_sync_collections_locked(st, claims->user_uuid, &out);
	pthread_mutex_unlock(&st->db_mu);
	if (crc != 0 || buf_append_lit(&out, "],\"continuationToken\":null,\"object\":\"list\"}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_collections_list(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                       const char *org_id) {
	hw_buf out;
	hw_buf_init(&out);
	int status = 200;

	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_member(&mem)) {
		status = 403;
	} else {
		sqlite3_stmt *stmt = NULL;
		const char *sql =
		    "SELECT c.uuid, c.org_uuid, c.name, c.external_id, "
		    "CASE WHEN uo.atype IN (0, 1) OR uo.access_all = 1 THEN 0 ELSE COALESCE(uc.read_only, 0) END, "
		    "CASE WHEN uo.atype IN (0, 1) OR uo.access_all = 1 THEN 0 ELSE COALESCE(uc.hide_passwords, 0) END, "
		    "CASE WHEN uo.atype IN (0, 1) OR uo.access_all = 1 THEN 1 ELSE COALESCE(uc.manage, 0) END "
		    "FROM collections c "
		    "JOIN users_organizations uo ON uo.org_uuid = c.org_uuid AND uo.user_uuid = ?1 AND uo.status = 2 "
		    "LEFT JOIN users_collections uc ON uc.collection_uuid = c.uuid AND uc.user_uuid = ?1 "
		    "WHERE c.org_uuid = ?2 AND (uo.access_all = 1 OR uo.atype IN (0, 1) OR uc.user_uuid IS NOT NULL) "
		    "ORDER BY c.name";
		if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			int first = 1;
			while (st->sql.step(stmt) == HW_SQLITE_ROW) {
				if (!first && buf_append_lit(&out, ",") != 0) {
					status = 500;
					break;
				}
				first = 0;
				if (append_collection_details_obj(&out, col_text_or_null(st, stmt, 0), col_text_or_null(st, stmt, 1),
				                                  col_text_or_null(st, stmt, 2), col_text_or_null(st, stmt, 3),
				                                  st->sql.column_int(stmt, 4) != 0, st->sql.column_int(stmt, 5) != 0,
				                                  st->sql.column_int(stmt, 6) != 0) != 0) {
					status = 500;
					break;
				}
			}
			st->sql.finalize(stmt);
		} else {
			status = 500;
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 403) return vault_resp_err(resp, 403, "Access denied") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to list collections") == 0 ? 1 : -1;
	}
	if (buf_append_lit(&out, "],\"continuationToken\":null,\"object\":\"list\"}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_collection_create(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                        const vault_claims *claims, const char *org_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	char *name = NULL;
	char *ext_id = NULL;
	int nrc = vault_json_get_str_alloc(body, blen, "name", &name, NULL);
	(void)vault_json_get_str_alloc(body, blen, "externalId", &ext_id, NULL);
	size_t users_len = 0;
	char *users_raw = vault_json_get_raw(body, blen, "users", &users_len);

	if (nrc != 0 || !name || !*name) {
		free(name);
		free(ext_id);
		free(users_raw);
		return vault_resp_err(resp, 400, "Collection name is required") == 0 ? 1 : -1;
	}

	char col_uuid[37];
	vault_uuid_v4(col_uuid);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		sqlite3_stmt *stmt = NULL;
		int ok = 1;
		if (st->sql.prepare_v2(st->db,
		                       "INSERT INTO collections (uuid, org_uuid, name, external_id) VALUES (?1, ?2, ?3, ?4)",
		                       -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, col_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, name, -1, HW_SQLITE_TRANSIENT);
			if (ext_id && *ext_id) {
				st->sql.bind_text(stmt, 4, ext_id, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 4);
			}
			if (st->sql.step(stmt) != HW_SQLITE_DONE) ok = 0;
			st->sql.finalize(stmt);
		} else {
			ok = 0;
		}
		if (ok && users_raw && users_len > 0) {
			if (apply_collection_users_locked(st, org_id, col_uuid, users_raw, users_len) != 0) ok = 0;
		}
		if (ok && st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) == HW_SQLITE_OK) {
			status = 200;
		} else {
			status = 500;
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);

	free(users_raw);

	if (status != 200) {
		free(name);
		free(ext_id);
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to create collection") == 0 ? 1 : -1;
	}

	hw_buf out;
	hw_buf_init(&out);
	int brc = append_collection_details_obj(&out, col_uuid, org_id, name, ext_id, 0, 0, 1);
	free(name);
	free(ext_id);
	if (brc != 0) {
		hw_buf_free(&out);
		return -1;
	}

	vault_ws_notify_org(st, org_id, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_collection_details(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                         const char *org_id, const char *col_id) {
	hw_buf out;
	hw_buf_init(&out);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(
		        st->db, "SELECT uuid, org_uuid, name, external_id FROM collections WHERE uuid = ?1 AND org_uuid = ?2",
		        -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, col_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				const char *cid = col_text_or_null(st, stmt, 0);
				const char *oid = col_text_or_null(st, stmt, 1);
				const char *name = col_text_or_null(st, stmt, 2);
				const char *ext = col_text_or_null(st, stmt, 3);
				if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", cid ? cid : "", 0) != 0 ||
				    vault_json_kv_str(&out, "organizationId", oid ? oid : "", 1) != 0 ||
				    vault_json_kv_str(&out, "name", name ? name : "", 1) != 0 ||
				    vault_json_kv_str_or_null(&out, "externalId", (ext && *ext) ? ext : NULL, 1) != 0 ||
				    vault_json_kv_bool(&out, "readOnly", 0, 1) != 0 ||
				    vault_json_kv_bool(&out, "hidePasswords", 0, 1) != 0 ||
				    vault_json_kv_bool(&out, "manage", 1, 1) != 0 ||
				    buf_append_lit(&out, ",\"groups\":[],\"users\":[") != 0) {
					status = 500;
				}
			} else {
				status = 404;
			}
			st->sql.finalize(stmt);
		} else {
			status = 500;
		}

		if (status == 200) {
			sqlite3_stmt *ustmt = NULL;
			const char *usql = "SELECT uo.uuid, uc.read_only, uc.hide_passwords, uc.manage "
			                   "FROM users_collections uc "
			                   "JOIN users_organizations uo ON uo.user_uuid = uc.user_uuid AND uo.org_uuid = ?1 "
			                   "WHERE uc.collection_uuid = ?2 "
			                   "ORDER BY uo.uuid";
			if (st->sql.prepare_v2(st->db, usql, -1, &ustmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(ustmt, 1, org_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(ustmt, 2, col_id, -1, HW_SQLITE_TRANSIENT);
				int first = 1;
				while (st->sql.step(ustmt) == HW_SQLITE_ROW) {
					const char *uo_id = col_text_or_null(st, ustmt, 0);
					int ro = st->sql.column_int(ustmt, 1) != 0;
					int hp = st->sql.column_int(ustmt, 2) != 0;
					int mg = st->sql.column_int(ustmt, 3) != 0;
					if (!first && buf_append_lit(&out, ",") != 0) {
						status = 500;
						break;
					}
					first = 0;
					if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", uo_id ? uo_id : "", 0) != 0 ||
					    vault_json_kv_bool(&out, "readOnly", ro, 1) != 0 ||
					    vault_json_kv_bool(&out, "hidePasswords", hp, 1) != 0 ||
					    vault_json_kv_bool(&out, "manage", mg, 1) != 0 || buf_append_lit(&out, "}") != 0) {
						status = 500;
						break;
					}
				}
				st->sql.finalize(ustmt);
			} else {
				status = 500;
			}
			if (status == 200 && buf_append_lit(&out, "],\"object\":\"collectionDetails\"}") != 0) {
				status = 500;
			}
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Collection not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to load collection") == 0 ? 1 : -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_collection_update(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                        const vault_claims *claims, const char *org_id, const char *col_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	char *name = NULL;
	char *ext_id = NULL;
	int nrc = vault_json_get_str_alloc(body, blen, "name", &name, NULL);
	int erc = vault_json_get_str_alloc(body, blen, "externalId", &ext_id, NULL);
	size_t users_len = 0;
	char *users_raw = vault_json_get_raw(body, blen, "users", &users_len);

	if (nrc != 0 || !name || !*name || erc < 0) {
		free(name);
		free(ext_id);
		free(users_raw);
		return vault_resp_err(resp, 400, "Collection name is required") == 0 ? 1 : -1;
	}

	int status = 200;
	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "UPDATE collections SET name = ?1, external_id = ?2 WHERE uuid = ?3 AND org_uuid = ?4",
		                       -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, name, -1, HW_SQLITE_TRANSIENT);
			if (ext_id && *ext_id) {
				st->sql.bind_text(stmt, 2, ext_id, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 2);
			}
			st->sql.bind_text(stmt, 3, col_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 4, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) {
				status = 500;
			} else if (st->sql.changes(st->db) == 0) {
				status = 404;
			}
			st->sql.finalize(stmt);
		} else {
			status = 500;
		}
		if (status == 200 && users_raw && users_len > 0 && users_raw[0] == '[') {
			if (exec_sql_simple(st, "DELETE FROM users_collections WHERE collection_uuid = ?1", col_id) != 0 ||
			    apply_collection_users_locked(st, org_id, col_id, users_raw, users_len) != 0) {
				status = 500;
			}
		}
		if (status == 200) {
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);
	free(users_raw);

	if (status != 200) {
		free(name);
		free(ext_id);
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Collection not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to update collection") == 0 ? 1 : -1;
	}

	hw_buf out;
	hw_buf_init(&out);
	int brc = append_collection_details_obj(&out, col_id, org_id, name, ext_id, 0, 0, 1);
	free(name);
	free(ext_id);
	if (brc != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_ws_notify_org(st, org_id, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_collection_delete(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                        const char *org_id, const char *col_id) {
	int status = 200;
	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		sqlite3_stmt *chk = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT 1 FROM collections WHERE uuid = ?1 AND org_uuid = ?2", -1, &chk, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(chk, 1, col_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(chk, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(chk) != HW_SQLITE_ROW) status = 404;
			st->sql.finalize(chk);
		} else {
			status = 500;
		}
		if (status == 200) {
			int ok = 1;
			ok = ok && (exec_sql_simple(st, "DELETE FROM ciphers_collections WHERE collection_uuid = ?1", col_id) == 0);
			ok = ok && (exec_sql_simple(st, "DELETE FROM users_collections WHERE collection_uuid = ?1", col_id) == 0);
			ok = ok && (exec_sql_simple(st, "DELETE FROM collections WHERE uuid = ?1", col_id) == 0);
			if (!ok) status = 500;
		}
		if (status == 200) {
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Collection not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to delete collection") == 0 ? 1 : -1;
	}
	vault_ws_notify_org(st, org_id, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

// ---- Organization Users HTTP handlers ---------------------------------------------------------

static int handle_org_users_list(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                 const char *org_id) {
	hw_buf out;
	hw_buf_init(&out);
	int status = 200;

	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else {
		sqlite3_stmt *stmt = NULL;
		const char *sql = "SELECT uo.uuid, uo.user_uuid, u.name, u.email, uo.status, uo.atype, uo.access_all, "
		                  "uo.external_id, uo.reset_password_key "
		                  "FROM users_organizations uo "
		                  "JOIN users u ON u.uuid = uo.user_uuid "
		                  "WHERE uo.org_uuid = ?1 "
		                  "ORDER BY u.email";
		sqlite3_stmt *cstmt = NULL;
		const char *csql = "SELECT uc.collection_uuid, uc.read_only, uc.hide_passwords, uc.manage "
		                   "FROM users_collections uc "
		                   "JOIN collections c ON c.uuid = uc.collection_uuid "
		                   "WHERE uc.user_uuid = ?1 AND c.org_uuid = ?2 "
		                   "ORDER BY uc.collection_uuid";

		if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK &&
		    st->sql.prepare_v2(st->db, csql, -1, &cstmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, org_id, -1, HW_SQLITE_TRANSIENT);
			int first = 1;
			while (st->sql.step(stmt) == HW_SQLITE_ROW) {
				const char *uo_id = col_text_or_null(st, stmt, 0);
				const char *uid = col_text_or_null(st, stmt, 1);
				const char *uname = col_text_or_null(st, stmt, 2);
				const char *uemail = col_text_or_null(st, stmt, 3);
				int ustatus = st->sql.column_int(stmt, 4);
				int utype = st->sql.column_int(stmt, 5);
				int access_all = st->sql.column_int(stmt, 6) != 0;
				const char *ext_id = col_text_or_null(st, stmt, 7);
				const char *rp_key = col_text_or_null(st, stmt, 8);
				int rp_enrolled = (rp_key && *rp_key) ? 1 : 0;

				if (!first && buf_append_lit(&out, ",") != 0) {
					status = 500;
					break;
				}
				first = 0;

				if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", uo_id ? uo_id : "", 0) != 0 ||
				    vault_json_kv_str(&out, "userId", uid ? uid : "", 1) != 0 ||
				    vault_json_kv_str(&out, "name", uname ? uname : "", 1) != 0 ||
				    vault_json_kv_str(&out, "email", uemail ? uemail : "", 1) != 0 ||
				    vault_json_kv_int(&out, "status", ustatus, 1) != 0 ||
				    vault_json_kv_int(&out, "type", utype, 1) != 0 ||
				    vault_json_kv_bool(&out, "accessAll", access_all, 1) != 0 ||
				    vault_json_kv_str_or_null(&out, "externalId", (ext_id && *ext_id) ? ext_id : NULL, 1) != 0 ||
				    vault_json_kv_bool(&out, "resetPasswordEnrolled", rp_enrolled, 1) != 0 ||
				    vault_json_kv_bool(&out, "twoFactorEnabled", 0, 1) != 0 ||
				    buf_append_lit(&out, ",\"groups\":[],\"collections\":[") != 0) {
					status = 500;
					break;
				}

				if (uid && *uid) {
					st->sql.reset(cstmt);
					st->sql.clear_bindings(cstmt);
					st->sql.bind_text(cstmt, 1, uid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(cstmt, 2, org_id, -1, HW_SQLITE_TRANSIENT);
					int cfirst = 1;
					while (st->sql.step(cstmt) == HW_SQLITE_ROW) {
						const char *cid = col_text_or_null(st, cstmt, 0);
						int ro = st->sql.column_int(cstmt, 1) != 0;
						int hp = st->sql.column_int(cstmt, 2) != 0;
						int mg = st->sql.column_int(cstmt, 3) != 0;
						if (!cfirst && buf_append_lit(&out, ",") != 0) {
							status = 500;
							break;
						}
						cfirst = 0;
						if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", cid ? cid : "", 0) != 0 ||
						    vault_json_kv_bool(&out, "readOnly", ro, 1) != 0 ||
						    vault_json_kv_bool(&out, "hidePasswords", hp, 1) != 0 ||
						    vault_json_kv_bool(&out, "manage", mg, 1) != 0 || buf_append_lit(&out, "}") != 0) {
							status = 500;
							break;
						}
					}
				}
				if (status != 200) break;
				if (buf_append_lit(&out, "],\"object\":\"organizationUserUserDetails\"}") != 0) {
					status = 500;
					break;
				}
			}
		} else {
			status = 500;
		}
		if (cstmt) st->sql.finalize(cstmt);
		if (stmt) st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to list organization users") == 0 ? 1 : -1;
	}
	if (buf_append_lit(&out, "],\"continuationToken\":null,\"object\":\"list\"}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_users_invite(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   const vault_claims *claims, const char *org_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	str_list emails;
	memset(&emails, 0, sizeof(emails));
	size_t emails_len = 0;
	char *emails_raw = vault_json_get_raw(body, blen, "emails", &emails_len);
	if (emails_raw && emails_len > 0 && emails_raw[0] == '[') {
		if (parse_json_str_array(emails_raw, emails_len, &emails, 128, 0) != 0) {
			free(emails_raw);
			return vault_resp_err(resp, 400, "Invalid emails array") == 0 ? 1 : -1;
		}
	} else {
		char *single = NULL;
		if (vault_json_get_str_alloc(body, blen, "email", &single, NULL) == 0 && single && *single) {
			if (str_list_push(&emails, single) != 0) {
				free(emails_raw);
				return -1;
			}
		} else {
			free(single);
		}
	}
	free(emails_raw);

	if (emails.count == 0) {
		str_list_free(&emails);
		return vault_resp_err(resp, 400, "At least one email is required") == 0 ? 1 : -1;
	}

	int64_t utype = 2; // Default User
	(void)vault_json_get_int(body, blen, "type", &utype);
	if (utype < 0 || utype > 4) utype = 2;
	int access_all = 0;
	(void)vault_json_get_bool(body, blen, "accessAll", &access_all);

	size_t cols_len = 0;
	char *cols_raw = vault_json_get_raw(body, blen, "collections", &cols_len);

	char now_sql[32];
	vault_now_sqlite(now_sql);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else if (utype == 0 && !is_confirmed_owner(&mem)) {
		status = 403;
	} else if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		sqlite3_stmt *find_u = NULL;
		sqlite3_stmt *ins_uo = NULL;
		sqlite3_stmt *chk_col = NULL;
		sqlite3_stmt *ins_uc = NULL;

		if (st->sql.prepare_v2(st->db, "SELECT uuid FROM users WHERE lower(email) = lower(?1)", -1, &find_u, NULL) ==
		        HW_SQLITE_OK &&
		    st->sql.prepare_v2(st->db,
		                       "INSERT OR IGNORE INTO users_organizations "
		                       "(uuid, user_uuid, org_uuid, access_all, akey, status, atype, invited_by_email) "
		                       "VALUES (?1, ?2, ?3, ?4, '', 1, ?5, ?6)",
		                       -1, &ins_uo, NULL) == HW_SQLITE_OK &&
		    st->sql.prepare_v2(st->db, "SELECT 1 FROM collections WHERE uuid = ?1 AND org_uuid = ?2", -1, &chk_col,
		                       NULL) == HW_SQLITE_OK &&
		    st->sql.prepare_v2(st->db,
		                       "INSERT OR REPLACE INTO users_collections "
		                       "(user_uuid, collection_uuid, read_only, hide_passwords, manage) "
		                       "VALUES (?1, ?2, ?3, ?4, ?5)",
		                       -1, &ins_uc, NULL) == HW_SQLITE_OK) {
			for (size_t i = 0; i < emails.count; i++) {
				const char *em = emails.items[i];
				while (*em && isspace((unsigned char)*em)) em++;
				size_t elen = strlen(em);
				while (elen > 0 && isspace((unsigned char)em[elen - 1])) elen--;
				if (elen == 0 || elen >= 255) continue;

				char em_trim[256];
				memcpy(em_trim, em, elen);
				em_trim[elen] = '\0';

				st->sql.reset(find_u);
				st->sql.clear_bindings(find_u);
				st->sql.bind_text(find_u, 1, em_trim, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(find_u) != HW_SQLITE_ROW) continue;

				const char *uid_col = col_text_or_null(st, find_u, 0);
				if (!uid_col || !*uid_col) continue;
				char target_uid[64];
				snprintf(target_uid, sizeof(target_uid), "%s", uid_col);

				char uo_uuid[37];
				vault_uuid_v4(uo_uuid);

				st->sql.reset(ins_uo);
				st->sql.clear_bindings(ins_uo);
				st->sql.bind_text(ins_uo, 1, uo_uuid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(ins_uo, 2, target_uid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(ins_uo, 3, org_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_int(ins_uo, 4, access_all ? 1 : 0);
				st->sql.bind_int(ins_uo, 5, (int)utype);
				if (claims->email[0]) {
					st->sql.bind_text(ins_uo, 6, claims->email, -1, HW_SQLITE_TRANSIENT);
				} else {
					st->sql.bind_null(ins_uo, 6);
				}
				if (st->sql.step(ins_uo) != HW_SQLITE_DONE) {
					status = 500;
					break;
				}
				if (st->sql.changes(st->db) == 0) continue;

				if (cols_raw && cols_len > 0 && cols_raw[0] == '[') {
					const char *cp = cols_raw + 1;
					const char *cend = cols_raw + cols_len;
					const char *celem = NULL;
					size_t celen = 0;
					while (json_array_next_org(&cp, cend, &celem, &celen)) {
						char cid[64] = "";
						if (vault_json_get_str(celem, celen, "id", cid, sizeof(cid)) != 0 || !cid[0]) continue;
						st->sql.reset(chk_col);
						st->sql.clear_bindings(chk_col);
						st->sql.bind_text(chk_col, 1, cid, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_text(chk_col, 2, org_id, -1, HW_SQLITE_TRANSIENT);
						if (st->sql.step(chk_col) != HW_SQLITE_ROW) continue;

						int ro = 0;
						int hp = 0;
						int mg = 0;
						(void)vault_json_get_bool(celem, celen, "readOnly", &ro);
						(void)vault_json_get_bool(celem, celen, "hidePasswords", &hp);
						(void)vault_json_get_bool(celem, celen, "manage", &mg);

						st->sql.reset(ins_uc);
						st->sql.clear_bindings(ins_uc);
						st->sql.bind_text(ins_uc, 1, target_uid, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_text(ins_uc, 2, cid, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_int(ins_uc, 3, ro ? 1 : 0);
						st->sql.bind_int(ins_uc, 4, hp ? 1 : 0);
						st->sql.bind_int(ins_uc, 5, mg ? 1 : 0);
						if (st->sql.step(ins_uc) != HW_SQLITE_DONE) {
							status = 500;
							break;
						}
					}
					if (status != 200) break;
				}
				touch_user_updated_locked(st, target_uid, now_sql);
			}
		} else {
			status = 500;
		}
		if (ins_uc) st->sql.finalize(ins_uc);
		if (chk_col) st->sql.finalize(chk_col);
		if (ins_uo) st->sql.finalize(ins_uo);
		if (find_u) st->sql.finalize(find_u);

		if (status == 200) {
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);

	free(cols_raw);
	str_list_free(&emails);

	if (status != 200) {
		if (status == 403) return vault_resp_err(resp, 403, "Insufficient permissions to invite user") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to invite user") == 0 ? 1 : -1;
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_org_user_confirm(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   const vault_claims *claims, const char *org_id, const char *uo_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	char *akey = NULL;
	if (vault_json_get_str_alloc(body, blen, "key", &akey, NULL) != 0 || !akey || !*akey) {
		free(akey);
		return vault_resp_err(resp, 400, "Encrypted organization key is required") == 0 ? 1 : -1;
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	char target_uid[64] = "";
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int target_status = -1;
		int target_atype = 2;
		sqlite3_stmt *sel = NULL;
		if (st->sql.prepare_v2(
		        st->db, "SELECT user_uuid, status, atype FROM users_organizations WHERE uuid = ?1 AND org_uuid = ?2",
		        -1, &sel, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(sel, 1, uo_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(sel, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(sel) == HW_SQLITE_ROW) {
				const char *u = col_text_or_null(st, sel, 0);
				if (u) snprintf(target_uid, sizeof(target_uid), "%s", u);
				target_status = st->sql.column_int(sel, 1);
				target_atype = st->sql.column_int(sel, 2);
			} else {
				status = 404;
			}
			st->sql.finalize(sel);
		} else {
			status = 500;
		}

		if (status == 200) {
			if (target_atype == 0 && !is_confirmed_owner(&mem)) {
				status = 403;
			} else if (target_status != 1) {
				status = 400;
			}
		}

		if (status == 200) {
			sqlite3_stmt *upd = NULL;
			if (st->sql.prepare_v2(
			        st->db,
			        "UPDATE users_organizations SET akey = ?1, status = 2 WHERE uuid = ?2 AND org_uuid = ?3 AND status = 1",
			        -1, &upd, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(upd, 1, akey, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 2, uo_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 3, org_id, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(upd) != HW_SQLITE_DONE) status = 500;
				st->sql.finalize(upd);
			} else {
				status = 500;
			}
		}

		if (status == 200) {
			if (target_uid[0]) touch_user_updated_locked(st, target_uid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);
	free(akey);

	if (status != 200) {
		if (status == 400) return vault_resp_err(resp, 400, "User is not in accepted state") == 0 ? 1 : -1;
		if (status == 403) return vault_resp_err(resp, 403, "Insufficient permissions") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Organization user not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to confirm user") == 0 ? 1 : -1;
	}
	if (target_uid[0]) {
		vault_ws_notify_user(st, target_uid, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_org_user_get(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims, const char *org_id,
                               const char *uo_id) {
	hw_buf out;
	hw_buf_init(&out);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else {
		sqlite3_stmt *stmt = NULL;
		const char *sql = "SELECT uo.uuid, uo.user_uuid, u.name, u.email, uo.status, uo.atype, uo.access_all, "
		                  "uo.external_id, uo.reset_password_key "
		                  "FROM users_organizations uo "
		                  "JOIN users u ON u.uuid = uo.user_uuid "
		                  "WHERE uo.uuid = ?1 AND uo.org_uuid = ?2";
		if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, uo_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				const char *row_id = col_text_or_null(st, stmt, 0);
				const char *uid = col_text_or_null(st, stmt, 1);
				const char *uname = col_text_or_null(st, stmt, 2);
				const char *uemail = col_text_or_null(st, stmt, 3);
				int ustatus = st->sql.column_int(stmt, 4);
				int utype = st->sql.column_int(stmt, 5);
				int access_all = st->sql.column_int(stmt, 6) != 0;
				const char *ext_id = col_text_or_null(st, stmt, 7);
				const char *rp_key = col_text_or_null(st, stmt, 8);
				int rp_enrolled = (rp_key && *rp_key) ? 1 : 0;

				if (buf_append_lit(&out, "{") != 0 || vault_json_kv_str(&out, "id", row_id ? row_id : "", 0) != 0 ||
				    vault_json_kv_str(&out, "userId", uid ? uid : "", 1) != 0 ||
				    vault_json_kv_str(&out, "name", uname ? uname : "", 1) != 0 ||
				    vault_json_kv_str(&out, "email", uemail ? uemail : "", 1) != 0 ||
				    vault_json_kv_int(&out, "status", ustatus, 1) != 0 ||
				    vault_json_kv_int(&out, "type", utype, 1) != 0 ||
				    vault_json_kv_bool(&out, "accessAll", access_all, 1) != 0 ||
				    vault_json_kv_str_or_null(&out, "externalId", (ext_id && *ext_id) ? ext_id : NULL, 1) != 0 ||
				    vault_json_kv_bool(&out, "resetPasswordEnrolled", rp_enrolled, 1) != 0 ||
				    vault_json_kv_bool(&out, "twoFactorEnabled", 0, 1) != 0 ||
				    buf_append_lit(&out, ",\"groups\":[],\"collections\":[") != 0) {
					status = 500;
				} else if (uid && *uid) {
					sqlite3_stmt *cstmt = NULL;
					const char *csql = "SELECT uc.collection_uuid, uc.read_only, uc.hide_passwords, uc.manage "
					                   "FROM users_collections uc "
					                   "JOIN collections c ON c.uuid = uc.collection_uuid "
					                   "WHERE uc.user_uuid = ?1 AND c.org_uuid = ?2 "
					                   "ORDER BY uc.collection_uuid";
					if (st->sql.prepare_v2(st->db, csql, -1, &cstmt, NULL) == HW_SQLITE_OK) {
						st->sql.bind_text(cstmt, 1, uid, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_text(cstmt, 2, org_id, -1, HW_SQLITE_TRANSIENT);
						int cfirst = 1;
						while (st->sql.step(cstmt) == HW_SQLITE_ROW) {
							const char *cid = col_text_or_null(st, cstmt, 0);
							int ro = st->sql.column_int(cstmt, 1) != 0;
							int hp = st->sql.column_int(cstmt, 2) != 0;
							int mg = st->sql.column_int(cstmt, 3) != 0;
							if (!cfirst && buf_append_lit(&out, ",") != 0) {
								status = 500;
								break;
							}
							cfirst = 0;
							if (buf_append_lit(&out, "{") != 0 ||
							    vault_json_kv_str(&out, "id", cid ? cid : "", 0) != 0 ||
							    vault_json_kv_bool(&out, "readOnly", ro, 1) != 0 ||
							    vault_json_kv_bool(&out, "hidePasswords", hp, 1) != 0 ||
							    vault_json_kv_bool(&out, "manage", mg, 1) != 0 || buf_append_lit(&out, "}") != 0) {
								status = 500;
								break;
							}
						}
						st->sql.finalize(cstmt);
					} else {
						status = 500;
					}
				}
				if (status == 200 && buf_append_lit(&out, "],\"object\":\"organizationUserDetails\"}") != 0) {
					status = 500;
				}
			} else {
				status = 404;
			}
			st->sql.finalize(stmt);
		} else {
			status = 500;
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Organization user not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to get organization user") == 0 ? 1 : -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_org_user_update(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                  const vault_claims *claims, const char *org_id, const char *uo_id) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	int64_t utype = 0;
	int has_type = (vault_json_get_int(body, blen, "type", &utype) == 0);
	if (has_type && (utype < 0 || utype > 4)) {
		return vault_resp_err(resp, 400, "Invalid user type") == 0 ? 1 : -1;
	}

	int access_all = 0;
	int has_access_all = (vault_json_get_bool(body, blen, "accessAll", &access_all) == 0);

	size_t cols_len = 0;
	char *cols_raw = vault_json_get_raw(body, blen, "collections", &cols_len);
	int has_cols_array = 0;
	if (cols_raw) {
		const char *cp = skip_ws_org(cols_raw, cols_raw + cols_len);
		size_t rem = (size_t)((cols_raw + cols_len) - cp);
		if (rem > 0 && *cp == '[') {
			has_cols_array = 1;
		} else if (!(rem == 4 && memcmp(cp, "null", 4) == 0)) {
			free(cols_raw);
			return vault_resp_err(resp, 400, "Invalid collections array") == 0 ? 1 : -1;
		}
	}

	char now_sql[32];
	vault_now_sqlite(now_sql);
	char target_uid[64] = "";
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int target_status = -1;
		int target_atype = 2;
		int target_access_all = 0;
		sqlite3_stmt *sel = NULL;
		if (st->sql.prepare_v2(
		        st->db,
		        "SELECT user_uuid, status, atype, access_all FROM users_organizations WHERE uuid = ?1 AND org_uuid = ?2",
		        -1, &sel, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(sel, 1, uo_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(sel, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(sel) == HW_SQLITE_ROW) {
				const char *u = col_text_or_null(st, sel, 0);
				if (u) snprintf(target_uid, sizeof(target_uid), "%s", u);
				target_status = st->sql.column_int(sel, 1);
				target_atype = st->sql.column_int(sel, 2);
				target_access_all = st->sql.column_int(sel, 3) != 0 ? 1 : 0;
			} else {
				status = 404;
			}
			st->sql.finalize(sel);
		} else {
			status = 500;
		}

		int final_type = has_type ? (int)utype : target_atype;
		int final_access_all = has_access_all ? (access_all ? 1 : 0) : target_access_all;

		if (status == 200 && (target_atype == 0 || final_type == 0) && !is_confirmed_owner(&mem)) {
			status = 403;
		}

		if (status == 200 && target_atype == 0 && target_status == 2 && final_type != 0) {
			sqlite3_stmt *cnt = NULL;
			int owners = 0;
			if (st->sql.prepare_v2(st->db,
			                       "SELECT COUNT(*) FROM users_organizations "
			                       "WHERE org_uuid = ?1 AND atype = 0 AND status = 2",
			                       -1, &cnt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(cnt, 1, org_id, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(cnt) == HW_SQLITE_ROW) owners = st->sql.column_int(cnt, 0);
				st->sql.finalize(cnt);
			} else {
				status = 500;
			}
			if (status == 200 && owners <= 1) status = 400;
		}

		if (status == 200) {
			sqlite3_stmt *upd = NULL;
			if (st->sql.prepare_v2(
			        st->db,
			        "UPDATE users_organizations SET atype = ?1, access_all = ?2 WHERE uuid = ?3 AND org_uuid = ?4", -1,
			        &upd, NULL) == HW_SQLITE_OK) {
				st->sql.bind_int(upd, 1, final_type);
				st->sql.bind_int(upd, 2, final_access_all);
				st->sql.bind_text(upd, 3, uo_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 4, org_id, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(upd) != HW_SQLITE_DONE) status = 500;
				st->sql.finalize(upd);
			} else {
				status = 500;
			}
		}

		if (status == 200 && has_cols_array) {
			sqlite3_stmt *del_uc = NULL;
			if (st->sql.prepare_v2(st->db,
			                       "DELETE FROM users_collections WHERE user_uuid = ?1 AND collection_uuid IN "
			                       "(SELECT uuid FROM collections WHERE org_uuid = ?2)",
			                       -1, &del_uc, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(del_uc, 1, target_uid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(del_uc, 2, org_id, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(del_uc) != HW_SQLITE_DONE) status = 500;
				st->sql.finalize(del_uc);
			} else {
				status = 500;
			}

			if (status == 200) {
				sqlite3_stmt *chk_col = NULL;
				sqlite3_stmt *ins_uc = NULL;
				if (st->sql.prepare_v2(st->db, "SELECT 1 FROM collections WHERE uuid = ?1 AND org_uuid = ?2", -1,
				                       &chk_col, NULL) == HW_SQLITE_OK &&
				    st->sql.prepare_v2(st->db,
				                       "INSERT OR REPLACE INTO users_collections "
				                       "(user_uuid, collection_uuid, read_only, hide_passwords, manage) "
				                       "VALUES (?1, ?2, ?3, ?4, ?5)",
				                       -1, &ins_uc, NULL) == HW_SQLITE_OK) {
					const char *cp = skip_ws_org(cols_raw, cols_raw + cols_len) + 1;
					const char *cend = cols_raw + cols_len;
					const char *celem = NULL;
					size_t celen = 0;
					while (json_array_next_org(&cp, cend, &celem, &celen)) {
						char cid[64] = "";
						if (vault_json_get_str(celem, celen, "id", cid, sizeof(cid)) != 0 || !cid[0]) continue;
						st->sql.reset(chk_col);
						st->sql.clear_bindings(chk_col);
						st->sql.bind_text(chk_col, 1, cid, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_text(chk_col, 2, org_id, -1, HW_SQLITE_TRANSIENT);
						if (st->sql.step(chk_col) != HW_SQLITE_ROW) continue;

						int ro = 0;
						int hp = 0;
						int mg = 0;
						(void)vault_json_get_bool(celem, celen, "readOnly", &ro);
						(void)vault_json_get_bool(celem, celen, "hidePasswords", &hp);
						(void)vault_json_get_bool(celem, celen, "manage", &mg);

						st->sql.reset(ins_uc);
						st->sql.clear_bindings(ins_uc);
						st->sql.bind_text(ins_uc, 1, target_uid, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_text(ins_uc, 2, cid, -1, HW_SQLITE_TRANSIENT);
						st->sql.bind_int(ins_uc, 3, ro ? 1 : 0);
						st->sql.bind_int(ins_uc, 4, hp ? 1 : 0);
						st->sql.bind_int(ins_uc, 5, mg ? 1 : 0);
						if (st->sql.step(ins_uc) != HW_SQLITE_DONE) {
							status = 500;
							break;
						}
					}
				} else {
					status = 500;
				}
				if (ins_uc) st->sql.finalize(ins_uc);
				if (chk_col) st->sql.finalize(chk_col);
			}
		}

		if (status == 200) {
			if (target_uid[0]) touch_user_updated_locked(st, target_uid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);
	free(cols_raw);

	if (status != 200) {
		if (status == 400) {
			return vault_resp_err(resp, 400, "Organization must have at least one confirmed owner") == 0 ? 1 : -1;
		}
		if (status == 403) return vault_resp_err(resp, 403, "Insufficient permissions") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Organization user not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to update organization user") == 0 ? 1 : -1;
	}
	if (target_uid[0]) {
		vault_ws_notify_user(st, target_uid, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_org_user_delete(vault_state *st, hw_app_http_resp *resp, const vault_claims *claims,
                                  const char *org_id, const char *uo_id) {
	char now_sql[32];
	vault_now_sqlite(now_sql);
	char target_uid[64] = "";
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int target_atype = 2;
		sqlite3_stmt *sel = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "SELECT user_uuid, atype FROM users_organizations WHERE uuid = ?1 AND org_uuid = ?2", -1,
		                       &sel, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(sel, 1, uo_id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(sel, 2, org_id, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(sel) == HW_SQLITE_ROW) {
				const char *u = col_text_or_null(st, sel, 0);
				if (u) snprintf(target_uid, sizeof(target_uid), "%s", u);
				target_atype = st->sql.column_int(sel, 1);
			} else {
				status = 404;
			}
			st->sql.finalize(sel);
		} else {
			status = 500;
		}

		if (status == 200 && target_atype == 0) {
			if (!is_confirmed_owner(&mem)) {
				status = 403;
			} else {
				sqlite3_stmt *cnt = NULL;
				int owners = 0;
				if (st->sql.prepare_v2(st->db,
				                       "SELECT COUNT(*) FROM users_organizations "
				                       "WHERE org_uuid = ?1 AND atype = 0 AND status = 2",
				                       -1, &cnt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(cnt, 1, org_id, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(cnt) == HW_SQLITE_ROW) owners = st->sql.column_int(cnt, 0);
					st->sql.finalize(cnt);
				}
				if (owners <= 1) status = 400;
			}
		}

		if (status == 200) {
			sqlite3_stmt *d1 = NULL;
			sqlite3_stmt *d2 = NULL;
			int ok = 1;
			if (st->sql.prepare_v2(st->db,
			                       "DELETE FROM users_collections WHERE user_uuid = ?1 AND collection_uuid IN "
			                       "(SELECT uuid FROM collections WHERE org_uuid = ?2)",
			                       -1, &d1, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(d1, 1, target_uid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(d1, 2, org_id, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(d1) != HW_SQLITE_DONE) ok = 0;
				st->sql.finalize(d1);
			} else {
				ok = 0;
			}
			if (ok && st->sql.prepare_v2(st->db, "DELETE FROM users_organizations WHERE uuid = ?1 AND org_uuid = ?2",
			                             -1, &d2, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(d2, 1, uo_id, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(d2, 2, org_id, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(d2) != HW_SQLITE_DONE) ok = 0;
				st->sql.finalize(d2);
			} else {
				ok = 0;
			}
			if (!ok) status = 500;
		}

		if (status == 200) {
			if (target_uid[0]) touch_user_updated_locked(st, target_uid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		if (status == 400) {
			return vault_resp_err(resp, 400, "Organization must have at least one confirmed owner") == 0 ? 1 : -1;
		}
		if (status == 403) return vault_resp_err(resp, 403, "Insufficient permissions") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Organization user not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to remove user") == 0 ? 1 : -1;
	}
	if (target_uid[0]) {
		vault_ws_notify_user(st, target_uid, claims->device_uuid, VAULT_UPD_SYNC_VAULT, NULL);
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

// ---- Cipher Sharing & Collection Assignment HTTP handlers -------------------------------------

static int share_single_cipher_locked(vault_state *st, const char *user_uuid, const char *cid, const char *org_id,
                                      const char *cjson, size_t clen, int has_cipher_obj, const str_list *col_ids,
                                      const char *now_sql, hw_buf *out) {
	int status = 200;

	// Verify user owns personal cipher.
	sqlite3_stmt *chk = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT 1 FROM ciphers WHERE uuid = ?1 AND user_uuid = ?2", -1, &chk, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(chk, 1, cid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(chk, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(chk) != HW_SQLITE_ROW) status = 404;
		st->sql.finalize(chk);
	} else {
		status = 500;
	}

	if (status == 200) {
		if (vault_org_can_write_locked(st, user_uuid, org_id, (const char *const *)col_ids->items, col_ids->count) !=
		    0) {
			status = 403;
		}
	}
	if (status != 200) return status;

	// Optional re-encrypted cipher fields.
	int64_t atype = 0;
	int has_atype = (vault_json_get_int(cjson, clen, "type", &atype) == 0 && atype >= 1 && atype <= 5);
	char *name = NULL;
	int has_name = (vault_json_get_str_alloc(cjson, clen, "name", &name, NULL) == 0 && name != NULL);
	char *notes = NULL;
	int notes_rc = vault_json_get_str_alloc(cjson, clen, "notes", &notes, NULL);
	char *key = NULL;
	int key_rc = vault_json_get_str_alloc(cjson, clen, "key", &key, NULL);
	size_t flen = 0;
	char *fields = vault_json_get_raw(cjson, clen, "fields", &flen);
	if (fields && (flen == 0 || strcmp(fields, "null") == 0)) {
		free(fields);
		fields = NULL;
	}
	size_t plen = 0;
	char *pw_hist = vault_json_get_raw(cjson, clen, "passwordHistory", &plen);
	if (pw_hist && (plen == 0 || strcmp(pw_hist, "null") == 0)) {
		free(pw_hist);
		pw_hist = NULL;
	}
	int64_t reprompt = 0;
	int has_reprompt = (vault_json_get_int(cjson, clen, "reprompt", &reprompt) == 0);

	char *data_raw = NULL;
	static const char *const type_keys[5] = {"login", "secureNote", "card", "identity", "sshKey"};
	if (has_atype) {
		size_t dlen = 0;
		data_raw = vault_json_get_raw(cjson, clen, type_keys[atype - 1], &dlen);
		if (data_raw && (dlen == 0 || strcmp(data_raw, "null") == 0)) {
			free(data_raw);
			data_raw = NULL;
		}
	} else {
		for (int t = 0; t < 5; t++) {
			size_t dlen = 0;
			char *cand = vault_json_get_raw(cjson, clen, type_keys[t], &dlen);
			if (cand && dlen > 0 && strcmp(cand, "null") != 0) {
				data_raw = cand;
				break;
			}
			free(cand);
		}
	}

	sqlite3_stmt *upd = NULL;
	const char *usql = "UPDATE ciphers SET user_uuid = NULL, organization_uuid = ?1, "
	                   "name = COALESCE(?2, name), "
	                   "notes = CASE WHEN ?3 = 1 THEN ?4 ELSE notes END, "
	                   "fields = CASE WHEN ?5 = 1 THEN ?6 ELSE fields END, "
	                   "data = COALESCE(?7, data), "
	                   "password_history = CASE WHEN ?8 = 1 THEN ?9 ELSE password_history END, "
	                   "reprompt = COALESCE(?10, reprompt), "
	                   "\"key\" = CASE WHEN ?11 = 1 THEN ?12 ELSE \"key\" END, "
	                   "updated_at = ?13 "
	                   "WHERE uuid = ?14";
	if (st->sql.prepare_v2(st->db, usql, -1, &upd, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(upd, 1, org_id, -1, HW_SQLITE_TRANSIENT);
		if (has_name) {
			st->sql.bind_text(upd, 2, name, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(upd, 2);
		}
		st->sql.bind_int(upd, 3, (has_cipher_obj || notes_rc == 0) ? 1 : 0);
		if (notes_rc == 0 && notes && *notes) {
			st->sql.bind_text(upd, 4, notes, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(upd, 4);
		}
		st->sql.bind_int(upd, 5, (has_cipher_obj || fields != NULL) ? 1 : 0);
		if (fields) {
			st->sql.bind_text(upd, 6, fields, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(upd, 6);
		}
		if (data_raw) {
			st->sql.bind_text(upd, 7, data_raw, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(upd, 7);
		}
		st->sql.bind_int(upd, 8, (has_cipher_obj || pw_hist != NULL) ? 1 : 0);
		if (pw_hist) {
			st->sql.bind_text(upd, 9, pw_hist, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(upd, 9);
		}
		if (has_reprompt) {
			st->sql.bind_int(upd, 10, (int)reprompt);
		} else {
			st->sql.bind_null(upd, 10);
		}
		st->sql.bind_int(upd, 11, (has_cipher_obj || key_rc == 0) ? 1 : 0);
		if (key_rc == 0 && key && *key) {
			st->sql.bind_text(upd, 12, key, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(upd, 12);
		}
		st->sql.bind_text(upd, 13, now_sql, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(upd, 14, cid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(upd) != HW_SQLITE_DONE) status = 500;
		st->sql.finalize(upd);
	} else {
		status = 500;
	}

	free(name);
	free(notes);
	free(key);
	free(fields);
	free(pw_hist);
	free(data_raw);

	if (status == 200) {
		if (exec_sql_simple(st, "DELETE FROM folders_ciphers WHERE cipher_uuid = ?1", cid) != 0 ||
		    exec_sql_simple(st, "DELETE FROM ciphers_collections WHERE cipher_uuid = ?1", cid) != 0) {
			status = 500;
		}
	}

	if (status == 200 && col_ids->count > 0) {
		sqlite3_stmt *ins = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "INSERT OR IGNORE INTO ciphers_collections (cipher_uuid, collection_uuid) "
		                       "VALUES (?1, ?2)",
		                       -1, &ins, NULL) == HW_SQLITE_OK) {
			for (size_t i = 0; i < col_ids->count; i++) {
				st->sql.reset(ins);
				st->sql.clear_bindings(ins);
				st->sql.bind_text(ins, 1, cid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(ins, 2, col_ids->items[i], -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(ins) != HW_SQLITE_DONE) {
					status = 500;
					break;
				}
			}
			st->sql.finalize(ins);
		} else {
			status = 500;
		}
	}

	if (status == 200) {
		sqlite3_stmt *sel = NULL;
		const char *ssql = "SELECT uuid, created_at, updated_at, organization_uuid, atype, name, notes, fields, "
		                   "data, password_history, deleted_at, reprompt, \"key\" "
		                   "FROM ciphers WHERE uuid = ?1";
		if (st->sql.prepare_v2(st->db, ssql, -1, &sel, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(sel, 1, cid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(sel) != HW_SQLITE_ROW || append_org_cipher_json_locked(st, sel, "cipher", out) != 0) {
				status = 500;
			}
			st->sql.finalize(sel);
		} else {
			status = 500;
		}
	}

	return status;
}

static int handle_cipher_share(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                               const vault_claims *claims, const char *cid) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	size_t inner_len = 0;
	char *inner = vault_json_get_raw(body, blen, "cipher", &inner_len);
	const char *cjson = body;
	size_t clen = blen;
	int has_cipher_obj = 0;
	if (inner && inner_len > 0 && inner[0] == '{') {
		cjson = inner;
		clen = inner_len;
		has_cipher_obj = 1;
	}

	char org_id[64] = "";
	if (vault_json_get_str(cjson, clen, "organizationId", org_id, sizeof(org_id)) != 0 || !org_id[0]) {
		(void)vault_json_get_str(body, blen, "organizationId", org_id, sizeof(org_id));
	}
	if (!valid_id_segment(org_id, strlen(org_id))) {
		free(inner);
		return vault_resp_err(resp, 400, "Valid organizationId is required") == 0 ? 1 : -1;
	}

	str_list col_ids;
	memset(&col_ids, 0, sizeof(col_ids));
	size_t cols_len = 0;
	char *cols_raw = vault_json_get_raw(body, blen, "collectionIds", &cols_len);
	if (!cols_raw && has_cipher_obj) {
		cols_raw = vault_json_get_raw(cjson, clen, "collectionIds", &cols_len);
	}
	if (cols_raw && parse_json_str_array(cols_raw, cols_len, &col_ids, 256, 1) != 0) {
		free(cols_raw);
		free(inner);
		return vault_resp_err(resp, 400, "Invalid collectionIds") == 0 ? 1 : -1;
	}
	free(cols_raw);

	char now_sql[32];
	vault_now_sqlite(now_sql);
	hw_buf out;
	hw_buf_init(&out);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		status = share_single_cipher_locked(st, claims->user_uuid, cid, org_id, cjson, clen, has_cipher_obj, &col_ids,
		                                    now_sql, &out);
		if (status == 200) {
			touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);

	free(inner);
	str_list_free(&col_ids);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 404) return vault_resp_err(resp, 404, "Cipher not found") == 0 ? 1 : -1;
		if (status == 403) return vault_resp_err(resp, 403, "Access denied") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to share cipher") == 0 ? 1 : -1;
	}
	vault_ws_notify_org(st, org_id, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cid);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_ciphers_share_bulk(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     const vault_claims *claims) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	size_t ciphers_len = 0;
	char *ciphers_raw = vault_json_get_raw(body, blen, "ciphers", &ciphers_len);
	if (!ciphers_raw || ciphers_len == 0) {
		free(ciphers_raw);
		return vault_resp_err(resp, 400, "ciphers array is required") == 0 ? 1 : -1;
	}
	const char *cp = skip_ws_org(ciphers_raw, ciphers_raw + ciphers_len);
	if (cp >= ciphers_raw + ciphers_len || *cp != '[') {
		free(ciphers_raw);
		return vault_resp_err(resp, 400, "ciphers must be a JSON array") == 0 ? 1 : -1;
	}
	cp++;

	char top_org_id[64] = "";
	(void)vault_json_get_str(body, blen, "organizationId", top_org_id, sizeof(top_org_id));

	str_list col_ids;
	memset(&col_ids, 0, sizeof(col_ids));
	size_t cols_len = 0;
	char *cols_raw = vault_json_get_raw(body, blen, "collectionIds", &cols_len);
	if (cols_raw && parse_json_str_array(cols_raw, cols_len, &col_ids, 256, 1) != 0) {
		free(cols_raw);
		free(ciphers_raw);
		return vault_resp_err(resp, 400, "Invalid collectionIds") == 0 ? 1 : -1;
	}
	free(cols_raw);

	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		str_list_free(&col_ids);
		free(ciphers_raw);
		return -1;
	}

	str_list notify_orgs;
	str_list notify_cids;
	memset(&notify_orgs, 0, sizeof(notify_orgs));
	memset(&notify_cids, 0, sizeof(notify_cids));

	char now_sql[32];
	vault_now_sqlite(now_sql);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		const char *cend = ciphers_raw + ciphers_len;
		const char *celem = NULL;
		size_t celen = 0;
		size_t shared_count = 0;
		while (json_array_next_org(&cp, cend, &celem, &celen)) {
			if (shared_count >= 256 || celen == 0 || celem[0] != '{') {
				status = 400;
				break;
			}
			char cid[64] = "";
			if (vault_json_get_str(celem, celen, "id", cid, sizeof(cid)) != 0 || !valid_id_segment(cid, strlen(cid))) {
				status = 400;
				break;
			}
			char org_id[64] = "";
			if (vault_json_get_str(celem, celen, "organizationId", org_id, sizeof(org_id)) != 0 || !org_id[0]) {
				snprintf(org_id, sizeof(org_id), "%s", top_org_id);
			}
			if (!valid_id_segment(org_id, strlen(org_id))) {
				status = 400;
				break;
			}
			if (shared_count > 0 && buf_append_lit(&out, ",") != 0) {
				status = 500;
				break;
			}
			status = share_single_cipher_locked(st, claims->user_uuid, cid, org_id, celem, celen, 1, &col_ids, now_sql,
			                                    &out);
			if (status != 200) break;

			char *odup = dup_str_org(org_id);
			char *cdup = dup_str_org(cid);
			if (!odup || !cdup) {
				free(odup);
				free(cdup);
				status = 500;
				break;
			}
			if (str_list_push(&notify_orgs, odup) != 0) {
				free(cdup);
				status = 500;
				break;
			}
			if (str_list_push(&notify_cids, cdup) != 0) {
				status = 500;
				break;
			}
			shared_count++;
		}
		if (status == 200 && shared_count == 0) status = 400;

		if (status == 200) {
			touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);

	free(ciphers_raw);
	str_list_free(&col_ids);

	if (status != 200) {
		hw_buf_free(&out);
		str_list_free(&notify_orgs);
		str_list_free(&notify_cids);
		if (status == 400) return vault_resp_err(resp, 400, "Invalid bulk share payload") == 0 ? 1 : -1;
		if (status == 403) return vault_resp_err(resp, 403, "Access denied") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Cipher not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to share ciphers") == 0 ? 1 : -1;
	}
	if (buf_append_lit(&out, "],\"continuationToken\":null,\"object\":\"list\"}") != 0) {
		hw_buf_free(&out);
		str_list_free(&notify_orgs);
		str_list_free(&notify_cids);
		return -1;
	}
	for (size_t i = 0; i < notify_orgs.count && i < notify_cids.count; i++) {
		vault_ws_notify_org(st, notify_orgs.items[i], claims->device_uuid, VAULT_UPD_CIPHER_UPDATE,
		                    notify_cids.items[i]);
	}
	str_list_free(&notify_orgs);
	str_list_free(&notify_cids);
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_cipher_collections(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     const vault_claims *claims, const char *cid, int is_admin_route) {
	const char *body = (const char *)req->body;
	size_t blen = req->body_len;
	if (!body || blen == 0) return vault_resp_err(resp, 400, "Missing request body") == 0 ? 1 : -1;

	str_list col_ids;
	memset(&col_ids, 0, sizeof(col_ids));
	size_t cols_len = 0;
	char *cols_raw = vault_json_get_raw(body, blen, "collectionIds", &cols_len);
	if (cols_raw && parse_json_str_array(cols_raw, cols_len, &col_ids, 256, 1) != 0) {
		free(cols_raw);
		return vault_resp_err(resp, 400, "Invalid collectionIds") == 0 ? 1 : -1;
	}
	free(cols_raw);

	char org_id[64] = "";
	char now_sql[32];
	vault_now_sqlite(now_sql);
	int status = 200;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK) {
		sqlite3_stmt *sel = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT organization_uuid FROM ciphers WHERE uuid = ?1", -1, &sel, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(sel, 1, cid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(sel) == HW_SQLITE_ROW) {
				const char *o = col_text_or_null(st, sel, 0);
				if (o && *o) {
					snprintf(org_id, sizeof(org_id), "%s", o);
				} else {
					status = 400;
				}
			} else {
				status = 404;
			}
			st->sql.finalize(sel);
		} else {
			status = 500;
		}

		org_membership mem;
		memset(&mem, 0, sizeof(mem));
		if (status == 200) {
			if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
				status = 500;
			} else if (is_admin_route) {
				if (!is_confirmed_admin(&mem) ||
				    vault_org_can_write_locked(st, claims->user_uuid, org_id, (const char *const *)col_ids.items,
				                               col_ids.count) != 0) {
					status = 403;
				}
			} else {
				int can_edit = 0;
				int can_view = 0;
				if (vault_org_cipher_access_locked(st, claims->user_uuid, org_id, cid, &can_edit, &can_view) != 0 ||
				    !can_edit ||
				    vault_org_can_write_locked(st, claims->user_uuid, org_id, (const char *const *)col_ids.items,
				                               col_ids.count) != 0) {
					status = 403;
				}
			}
		}

		if (status == 200) {
			if (is_confirmed_admin(&mem) || (is_confirmed_member(&mem) && mem.access_all)) {
				if (exec_sql_simple(st, "DELETE FROM ciphers_collections WHERE cipher_uuid = ?1", cid) != 0) {
					status = 500;
				}
			} else {
				sqlite3_stmt *del = NULL;
				if (st->sql.prepare_v2(st->db,
				                       "DELETE FROM ciphers_collections WHERE cipher_uuid = ?1 "
				                       "AND collection_uuid IN (SELECT collection_uuid FROM users_collections "
				                       "WHERE user_uuid = ?2 AND read_only = 0)",
				                       -1, &del, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(del, 1, cid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(del, 2, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(del) != HW_SQLITE_DONE) status = 500;
					st->sql.finalize(del);
				} else {
					status = 500;
				}
			}
		}
		if (status == 200 && col_ids.count > 0) {
			sqlite3_stmt *ins = NULL;
			if (st->sql.prepare_v2(st->db,
			                       "INSERT OR IGNORE INTO ciphers_collections (cipher_uuid, collection_uuid) "
			                       "VALUES (?1, ?2)",
			                       -1, &ins, NULL) == HW_SQLITE_OK) {
				for (size_t i = 0; i < col_ids.count; i++) {
					st->sql.reset(ins);
					st->sql.clear_bindings(ins);
					st->sql.bind_text(ins, 1, cid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(ins, 2, col_ids.items[i], -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(ins) != HW_SQLITE_DONE) {
						status = 500;
						break;
					}
				}
				st->sql.finalize(ins);
			} else {
				status = 500;
			}
		}
		if (status == 200) {
			sqlite3_stmt *upd = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE ciphers SET updated_at = ?1 WHERE uuid = ?2", -1, &upd, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(upd, 1, now_sql, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(upd, 2, cid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(upd) != HW_SQLITE_DONE) status = 500;
				st->sql.finalize(upd);
			} else {
				status = 500;
			}
		}

		if (status == 200) {
			touch_user_updated_locked(st, claims->user_uuid, now_sql);
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				status = 500;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	} else {
		status = 500;
	}
	pthread_mutex_unlock(&st->db_mu);
	str_list_free(&col_ids);

	if (status != 200) {
		if (status == 400) return vault_resp_err(resp, 400, "Cipher does not belong to an organization") == 0 ? 1 : -1;
		if (status == 403) return vault_resp_err(resp, 403, "Access denied") == 0 ? 1 : -1;
		if (status == 404) return vault_resp_err(resp, 404, "Cipher not found") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to update cipher collections") == 0 ? 1 : -1;
	}
	vault_ws_notify_org(st, org_id, claims->device_uuid, VAULT_UPD_CIPHER_UPDATE, cid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_ciphers_org_details(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      const vault_claims *claims) {
	char org_id[64] = "";
	if (query_get_param_ci(req->query, "organizationId", org_id, sizeof(org_id)) != 0 ||
	    !valid_id_segment(org_id, strlen(org_id))) {
		return vault_resp_err(resp, 400, "Valid organizationId query parameter is required") == 0 ? 1 : -1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (buf_append_lit(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	int status = 200;
	pthread_mutex_lock(&st->db_mu);
	org_membership mem;
	if (get_org_membership_locked(st, claims->user_uuid, org_id, &mem) != 0) {
		status = 500;
	} else if (!is_confirmed_admin(&mem)) {
		status = 403;
	} else {
		sqlite3_stmt *stmt = NULL;
		const char *sql = "SELECT uuid, created_at, updated_at, organization_uuid, atype, name, notes, fields, "
		                  "data, password_history, deleted_at, reprompt, \"key\" "
		                  "FROM ciphers WHERE organization_uuid = ?1 ORDER BY created_at";
		if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, org_id, -1, HW_SQLITE_TRANSIENT);
			int first = 1;
			while (st->sql.step(stmt) == HW_SQLITE_ROW) {
				if (!first && buf_append_lit(&out, ",") != 0) {
					status = 500;
					break;
				}
				first = 0;
				if (append_org_cipher_json_locked(st, stmt, "cipherDetails", &out) != 0) {
					status = 500;
					break;
				}
			}
			st->sql.finalize(stmt);
		} else {
			status = 500;
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (status != 200) {
		hw_buf_free(&out);
		if (status == 403) return vault_resp_err(resp, 403, "Owner or Admin required") == 0 ? 1 : -1;
		return vault_resp_err(resp, 500, "Failed to list organization ciphers") == 0 ? 1 : -1;
	}
	if (buf_append_lit(&out, "],\"continuationToken\":null,\"object\":\"list\"}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

// ---- HTTP Router ------------------------------------------------------------------------------

int vault_handle_org_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *p = req->path;
	const char *m = req->method;

	int is_orgs = (strcmp(p, "/api/organizations") == 0 || strncmp(p, "/api/organizations/", 19) == 0);
	int is_cols = (strcmp(p, "/api/collections") == 0);
	int is_org_ciphers_list = (strcmp(p, "/api/ciphers/organization-details") == 0);
	int is_ciphers_share = (strcmp(p, "/api/ciphers/share") == 0);

	// Check if path is /api/ciphers/<id>/(share|collections|collections-admin).
	char cipher_id[64] = "";
	const char *cipher_sub = NULL;
	if (!is_orgs && !is_cols && !is_org_ciphers_list && !is_ciphers_share && strncmp(p, "/api/ciphers/", 13) == 0) {
		const char *rest = p + 13;
		const char *slash = strchr(rest, '/');
		if (slash) {
			const char *sub = slash + 1;
			if (strcmp(sub, "share") == 0 || strcmp(sub, "collections") == 0 || strcmp(sub, "collections-admin") == 0) {
				size_t id_len = (size_t)(slash - rest);
				if (valid_id_segment(rest, id_len)) {
					memcpy(cipher_id, rest, id_len);
					cipher_id[id_len] = '\0';
					cipher_sub = sub;
				}
			}
		}
	}

	if (!is_orgs && !is_cols && !is_org_ciphers_list && !is_ciphers_share && !cipher_sub) return 0;

	// All endpoints handled here require Bearer JWT authentication.
	vault_claims claims;
	memset(&claims, 0, sizeof(claims));
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		return vault_resp_err(resp, 401, "Unauthorized") == 0 ? 1 : -1;
	}

	// GET /api/collections
	if (is_cols) {
		if (strcmp(m, "GET") != 0) return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		return handle_collections_user_list(st, resp, &claims);
	}

	// GET /api/ciphers/organization-details
	if (is_org_ciphers_list) {
		if (strcmp(m, "GET") != 0) return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		return handle_ciphers_org_details(st, req, resp, &claims);
	}

	// PUT/POST /api/ciphers/share (bulk share)
	if (is_ciphers_share) {
		if (strcmp(m, "PUT") != 0 && strcmp(m, "POST") != 0) {
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		return handle_ciphers_share_bulk(st, req, resp, &claims);
	}

	// /api/ciphers/<id>/(share|collections|collections-admin)
	if (cipher_sub) {
		if (strcmp(m, "PUT") != 0 && strcmp(m, "POST") != 0) {
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(cipher_sub, "share") == 0) {
			return handle_cipher_share(st, req, resp, &claims, cipher_id);
		}
		return handle_cipher_collections(st, req, resp, &claims, cipher_id,
		                                 strcmp(cipher_sub, "collections-admin") == 0);
	}

	// /api/organizations
	if (strcmp(p, "/api/organizations") == 0) {
		if (strcmp(m, "POST") == 0) return handle_org_create(st, req, resp, &claims);
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}

	// /api/organizations/<org_id>[/...]
	const char *rest = p + 19;
	const char *slash = strchr(rest, '/');
	size_t org_len = slash ? (size_t)(slash - rest) : strlen(rest);
	if (!valid_id_segment(rest, org_len)) {
		return vault_resp_err(resp, 400, "Invalid organization id") == 0 ? 1 : -1;
	}
	char org_id[64];
	memcpy(org_id, rest, org_len);
	org_id[org_len] = '\0';

	if (!slash) {
		if (strcmp(m, "GET") == 0) return handle_org_get(st, resp, &claims, org_id);
		if (strcmp(m, "PUT") == 0) return handle_org_update(st, req, resp, &claims, org_id);
		if (strcmp(m, "DELETE") == 0) return handle_org_delete(st, req, resp, &claims, org_id);
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}

	const char *sub = slash + 1;
	if (strcmp(sub, "delete") == 0) {
		if (strcmp(m, "POST") == 0 || strcmp(m, "DELETE") == 0) {
			return handle_org_delete(st, req, resp, &claims, org_id);
		}
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}

	// /api/organizations/<org_id>/collections[/<col_id>[/details|/delete]]
	if (strcmp(sub, "collections") == 0) {
		if (strcmp(m, "GET") == 0) return handle_org_collections_list(st, resp, &claims, org_id);
		if (strcmp(m, "POST") == 0) return handle_org_collection_create(st, req, resp, &claims, org_id);
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	if (strncmp(sub, "collections/", 12) == 0) {
		const char *crest = sub + 12;
		const char *cslash = strchr(crest, '/');
		size_t clen = cslash ? (size_t)(cslash - crest) : strlen(crest);
		if (!valid_id_segment(crest, clen)) {
			return vault_resp_err(resp, 400, "Invalid collection id") == 0 ? 1 : -1;
		}
		char col_id[64];
		memcpy(col_id, crest, clen);
		col_id[clen] = '\0';

		if (!cslash) {
			if (strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) {
				return handle_org_collection_update(st, req, resp, &claims, org_id, col_id);
			}
			if (strcmp(m, "DELETE") == 0) {
				return handle_org_collection_delete(st, resp, &claims, org_id, col_id);
			}
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		const char *csub = cslash + 1;
		if (strcmp(csub, "details") == 0) {
			if (strcmp(m, "GET") == 0) return handle_org_collection_details(st, resp, &claims, org_id, col_id);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(csub, "delete") == 0) {
			if (strcmp(m, "POST") == 0 || strcmp(m, "DELETE") == 0) {
				return handle_org_collection_delete(st, resp, &claims, org_id, col_id);
			}
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		return 0;
	}

	// /api/organizations/<org_id>/users[/invite|/<uo_id>[/confirm|/delete]]
	if (strcmp(sub, "users") == 0) {
		if (strcmp(m, "GET") == 0) return handle_org_users_list(st, resp, &claims, org_id);
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	if (strcmp(sub, "users/invite") == 0) {
		if (strcmp(m, "POST") == 0) return handle_org_users_invite(st, req, resp, &claims, org_id);
		return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
	}
	if (strncmp(sub, "users/", 6) == 0) {
		const char *urest = sub + 6;
		const char *uslash = strchr(urest, '/');
		size_t ulen = uslash ? (size_t)(uslash - urest) : strlen(urest);
		if (!valid_id_segment(urest, ulen)) {
			return vault_resp_err(resp, 400, "Invalid organization user id") == 0 ? 1 : -1;
		}
		char uo_id[64];
		memcpy(uo_id, urest, ulen);
		uo_id[ulen] = '\0';

		if (!uslash) {
			if (strcmp(m, "GET") == 0) return handle_org_user_get(st, resp, &claims, org_id, uo_id);
			if (strcmp(m, "PUT") == 0) return handle_org_user_update(st, req, resp, &claims, org_id, uo_id);
			if (strcmp(m, "DELETE") == 0) return handle_org_user_delete(st, resp, &claims, org_id, uo_id);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		const char *usub = uslash + 1;
		if (strcmp(usub, "confirm") == 0) {
			if (strcmp(m, "POST") == 0) return handle_org_user_confirm(st, req, resp, &claims, org_id, uo_id);
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		if (strcmp(usub, "delete") == 0) {
			if (strcmp(m, "POST") == 0 || strcmp(m, "DELETE") == 0) {
				return handle_org_user_delete(st, resp, &claims, org_id, uo_id);
			}
			return vault_resp_err(resp, 405, "Method not allowed") == 0 ? 1 : -1;
		}
		return 0;
	}

	return 0;
}
