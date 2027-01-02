/*
 * apps/vault_db.c - Runtime-dlopen SQLite3 wrapper, Vaultwarden 1.37.1 schema init,
 * timestamps, CSPRNG/UUIDv4/base64url, and JSON builders/extractors.
 */
#include "holywisp/buf.h"

#include "vault_internal.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/rand.h>
#endif
#ifdef __linux__
#include <sys/random.h>
#endif

static void set_err(char *err, size_t err_cap, const char *msg) {
	if (err && err_cap > 0) snprintf(err, err_cap, "%s", msg ? msg : "unknown error");
}

static int load_sym(void *dl, const char *name, void *fn_out, char *err, size_t err_cap) {
	void *sym = dlsym(dl, name);
	if (!sym) {
		if (err && err_cap > 0) snprintf(err, err_cap, "sqlite3 missing symbol: %s", name);
		return -1;
	}
	memcpy(fn_out, &sym, sizeof(sym));
	return 0;
}

int vault_db_open(vault_state *st, char *err, size_t err_cap) {
	if (!st) {
		set_err(err, err_cap, "null vault_state");
		return -1;
	}
	memset(&st->sql, 0, sizeof(st->sql));
	st->db = NULL;

	void *dl = dlopen("libsqlite3.so.0", RTLD_LAZY | RTLD_LOCAL);
	if (!dl) dl = dlopen("libsqlite3.so", RTLD_LAZY | RTLD_LOCAL);
	if (!dl) {
		const char *de = dlerror();
		if (err && err_cap > 0) snprintf(err, err_cap, "dlopen libsqlite3 failed: %s", de ? de : "unknown");
		return -1;
	}
	st->sql.dl = dl;

	if (load_sym(dl, "sqlite3_open_v2", &st->sql.open_v2, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_close_v2", &st->sql.close_v2, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_exec", &st->sql.exec, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_free", &st->sql.free_mem, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_prepare_v2", &st->sql.prepare_v2, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_step", &st->sql.step, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_finalize", &st->sql.finalize, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_reset", &st->sql.reset, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_clear_bindings", &st->sql.clear_bindings, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_bind_text", &st->sql.bind_text, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_bind_blob", &st->sql.bind_blob, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_bind_int", &st->sql.bind_int, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_bind_int64", &st->sql.bind_int64, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_bind_null", &st->sql.bind_null, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_column_text", &st->sql.column_text, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_column_blob", &st->sql.column_blob, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_column_bytes", &st->sql.column_bytes, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_column_int", &st->sql.column_int, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_column_int64", &st->sql.column_int64, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_column_type", &st->sql.column_type, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_errmsg", &st->sql.errmsg, err, err_cap) != 0 ||
	    load_sym(dl, "sqlite3_changes", &st->sql.changes, err, err_cap) != 0) {
		dlclose(dl);
		memset(&st->sql, 0, sizeof(st->sql));
		return -1;
	}

	int flags = HW_SQLITE_OPEN_READWRITE | HW_SQLITE_OPEN_CREATE | HW_SQLITE_OPEN_FULLMUTEX;
	int rc = st->sql.open_v2(st->db_path, &st->db, flags, NULL);
	if (rc != HW_SQLITE_OK || !st->db) {
		const char *msg = st->db ? st->sql.errmsg(st->db) : "sqlite3_open_v2 failed";
		if (err && err_cap > 0) snprintf(err, err_cap, "sqlite open %s: %s", st->db_path, msg ? msg : "error");
		vault_db_close(st);
		return -1;
	}

	char *sql_err = NULL;
	rc = st->sql.exec(st->db, "PRAGMA journal_mode=WAL; PRAGMA busy_timeout=5000; PRAGMA foreign_keys=ON;", NULL, NULL,
	                  &sql_err);
	if (rc != HW_SQLITE_OK) {
		if (err && err_cap > 0) snprintf(err, err_cap, "sqlite pragma failed: %s", sql_err ? sql_err : "error");
		if (sql_err) st->sql.free_mem(sql_err);
		vault_db_close(st);
		return -1;
	}
	if (sql_err) st->sql.free_mem(sql_err);
	return 0;
}

void vault_db_close(vault_state *st) {
	if (!st) return;
	if (st->db && st->sql.close_v2) {
		st->sql.close_v2(st->db);
		st->db = NULL;
	}
	if (st->sql.dl) {
		dlclose(st->sql.dl);
	}
	memset(&st->sql, 0, sizeof(st->sql));
}

int vault_db_init_schema(vault_state *st, char *err, size_t err_cap) {
	if (!st || !st->db || !st->sql.exec) {
		set_err(err, err_cap, "db not open");
		return -1;
	}

	static const char *const stmts[] = {
	    "CREATE TABLE IF NOT EXISTS users ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "created_at DATETIME NOT NULL,"
	    "updated_at DATETIME NOT NULL,"
	    "email TEXT NOT NULL UNIQUE,"
	    "name TEXT NOT NULL,"
	    "password_hash BLOB NOT NULL,"
	    "salt BLOB NOT NULL,"
	    "password_iterations INTEGER NOT NULL,"
	    "password_hint TEXT,"
	    "akey TEXT NOT NULL,"
	    "private_key TEXT,"
	    "public_key TEXT,"
	    "totp_secret TEXT,"
	    "totp_recover TEXT,"
	    "security_stamp TEXT NOT NULL,"
	    "equivalent_domains TEXT NOT NULL,"
	    "excluded_globals TEXT NOT NULL,"
	    "client_kdf_type INTEGER NOT NULL DEFAULT 0,"
	    "client_kdf_iter INTEGER NOT NULL DEFAULT 100000,"
	    "verified_at DATETIME DEFAULT NULL,"
	    "last_verifying_at DATETIME DEFAULT NULL,"
	    "login_verify_count INTEGER NOT NULL DEFAULT 0,"
	    "email_new TEXT DEFAULT NULL,"
	    "email_new_token TEXT DEFAULT NULL,"
	    "enabled BOOLEAN NOT NULL DEFAULT 1,"
	    "stamp_exception TEXT DEFAULT NULL,"
	    "api_key TEXT,"
	    "avatar_color TEXT,"
	    "client_kdf_memory INTEGER DEFAULT NULL,"
	    "client_kdf_parallelism INTEGER DEFAULT NULL,"
	    "external_id TEXT"
	    ");",

	    "CREATE TABLE IF NOT EXISTS organizations ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "name TEXT NOT NULL,"
	    "billing_email TEXT NOT NULL,"
	    "private_key TEXT,"
	    "public_key TEXT"
	    ");",

	    "CREATE TABLE IF NOT EXISTS users_organizations ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "user_uuid TEXT NOT NULL REFERENCES users (uuid),"
	    "org_uuid TEXT NOT NULL REFERENCES organizations (uuid),"
	    "access_all BOOLEAN NOT NULL,"
	    "akey TEXT NOT NULL,"
	    "status INTEGER NOT NULL,"
	    "atype INTEGER NOT NULL,"
	    "reset_password_key TEXT,"
	    "external_id TEXT,"
	    "invited_by_email TEXT DEFAULT NULL,"
	    "UNIQUE (user_uuid, org_uuid)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS ciphers ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "created_at DATETIME NOT NULL,"
	    "updated_at DATETIME NOT NULL,"
	    "user_uuid TEXT REFERENCES users(uuid),"
	    "organization_uuid TEXT REFERENCES organizations(uuid),"
	    "atype INTEGER NOT NULL,"
	    "name TEXT NOT NULL,"
	    "notes TEXT,"
	    "fields TEXT,"
	    "data TEXT NOT NULL,"
	    "password_history TEXT,"
	    "deleted_at DATETIME,"
	    "reprompt INTEGER,"
	    "\"key\" TEXT"
	    ");",

	    "CREATE TABLE IF NOT EXISTS favorites ("
	    "user_uuid TEXT NOT NULL REFERENCES users(uuid),"
	    "cipher_uuid TEXT NOT NULL REFERENCES ciphers(uuid),"
	    "PRIMARY KEY (user_uuid, cipher_uuid)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS archives ("
	    "user_uuid CHAR(36) NOT NULL REFERENCES users (uuid) ON DELETE CASCADE,"
	    "cipher_uuid CHAR(36) NOT NULL REFERENCES ciphers (uuid) ON DELETE CASCADE,"
	    "archived_at DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,"
	    "PRIMARY KEY (user_uuid, cipher_uuid)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS folders ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "created_at DATETIME NOT NULL,"
	    "updated_at DATETIME NOT NULL,"
	    "user_uuid TEXT NOT NULL REFERENCES users (uuid),"
	    "name TEXT NOT NULL"
	    ");",

	    "CREATE TABLE IF NOT EXISTS folders_ciphers ("
	    "cipher_uuid TEXT NOT NULL REFERENCES ciphers (uuid),"
	    "folder_uuid TEXT NOT NULL REFERENCES folders (uuid),"
	    "PRIMARY KEY (cipher_uuid, folder_uuid)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS devices ("
	    "uuid TEXT NOT NULL,"
	    "created_at DATETIME NOT NULL,"
	    "updated_at DATETIME NOT NULL,"
	    "user_uuid TEXT NOT NULL,"
	    "name TEXT NOT NULL,"
	    "atype INTEGER NOT NULL,"
	    "push_token TEXT,"
	    "refresh_token TEXT NOT NULL,"
	    "twofactor_remember TEXT,"
	    "push_uuid TEXT,"
	    "PRIMARY KEY(uuid, user_uuid),"
	    "FOREIGN KEY(user_uuid) REFERENCES users(uuid)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS twofactor ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "user_uuid TEXT NOT NULL REFERENCES users (uuid),"
	    "atype INTEGER NOT NULL,"
	    "enabled BOOLEAN NOT NULL,"
	    "data TEXT NOT NULL,"
	    "last_used INTEGER NOT NULL DEFAULT 0,"
	    "UNIQUE (user_uuid, atype)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS sends ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "user_uuid TEXT REFERENCES users (uuid),"
	    "organization_uuid TEXT REFERENCES organizations (uuid),"
	    "name TEXT NOT NULL,"
	    "notes TEXT,"
	    "atype INTEGER NOT NULL,"
	    "data TEXT NOT NULL,"
	    "akey TEXT NOT NULL,"
	    "password_hash BLOB,"
	    "password_salt BLOB,"
	    "password_iter INTEGER,"
	    "max_access_count INTEGER,"
	    "access_count INTEGER NOT NULL,"
	    "creation_date DATETIME NOT NULL,"
	    "revision_date DATETIME NOT NULL,"
	    "expiration_date DATETIME,"
	    "deletion_date DATETIME NOT NULL,"
	    "disabled BOOLEAN NOT NULL,"
	    "hide_email BOOLEAN"
	    ");",

	    "CREATE TABLE IF NOT EXISTS attachments ("
	    "id TEXT NOT NULL PRIMARY KEY,"
	    "cipher_uuid TEXT NOT NULL REFERENCES ciphers (uuid),"
	    "file_name TEXT NOT NULL,"
	    "file_size INTEGER NOT NULL,"
	    "akey TEXT"
	    ");",

	    "CREATE TABLE IF NOT EXISTS collections ("
	    "uuid TEXT NOT NULL PRIMARY KEY,"
	    "org_uuid TEXT NOT NULL REFERENCES organizations (uuid),"
	    "name TEXT NOT NULL,"
	    "external_id TEXT"
	    ");",

	    "CREATE TABLE IF NOT EXISTS ciphers_collections ("
	    "cipher_uuid TEXT NOT NULL REFERENCES ciphers (uuid),"
	    "collection_uuid TEXT NOT NULL REFERENCES collections (uuid),"
	    "PRIMARY KEY (cipher_uuid, collection_uuid)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS users_collections ("
	    "user_uuid TEXT NOT NULL REFERENCES users (uuid),"
	    "collection_uuid TEXT NOT NULL REFERENCES collections (uuid),"
	    "read_only BOOLEAN NOT NULL DEFAULT 0,"
	    "hide_passwords BOOLEAN NOT NULL DEFAULT 0,"
	    "manage BOOLEAN NOT NULL DEFAULT 0,"
	    "PRIMARY KEY (user_uuid, collection_uuid)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS hw_webauthn_passkeys ("
	    "id TEXT NOT NULL PRIMARY KEY,"
	    "user_uuid TEXT NOT NULL REFERENCES users(uuid),"
	    "name TEXT NOT NULL,"
	    "credential_id TEXT NOT NULL UNIQUE,"
	    "alg INTEGER NOT NULL,"
	    "pub_hex TEXT NOT NULL,"
	    "sign_count INTEGER NOT NULL DEFAULT 0,"
	    "prf_status INTEGER NOT NULL DEFAULT 0,"
	    "encrypted_user_key TEXT,"
	    "encrypted_public_key TEXT,"
	    "encrypted_private_key TEXT,"
	    "last_challenge_issued_at INTEGER NOT NULL DEFAULT 0,"
	    "created_at TEXT NOT NULL,"
	    "updated_at TEXT NOT NULL"
	    ");",

	    "CREATE TABLE IF NOT EXISTS hw_webauthn_2fa ("
	    "user_uuid TEXT NOT NULL REFERENCES users(uuid),"
	    "slot_id INTEGER NOT NULL,"
	    "name TEXT NOT NULL,"
	    "credential_id TEXT NOT NULL,"
	    "alg INTEGER NOT NULL,"
	    "pub_hex TEXT NOT NULL,"
	    "sign_count INTEGER NOT NULL DEFAULT 0,"
	    "created_at TEXT NOT NULL,"
	    "PRIMARY KEY (user_uuid, slot_id)"
	    ");",

	    "CREATE TABLE IF NOT EXISTS hw_vault_invites ("
	    "code TEXT NOT NULL PRIMARY KEY,"
	    "prefill_name TEXT NOT NULL DEFAULT '',"
	    "prefill_email TEXT NOT NULL DEFAULT '',"
	    "max_uses INTEGER NOT NULL DEFAULT 1,"
	    "uses INTEGER NOT NULL DEFAULT 0,"
	    "expires_at INTEGER NOT NULL DEFAULT 0,"
	    "created_at TEXT NOT NULL"
	    ");",

	    "CREATE INDEX IF NOT EXISTS idx_users_email_lower ON users(lower(email));",
	    "CREATE INDEX IF NOT EXISTS idx_devices_refresh_token ON devices(refresh_token);",
	    "CREATE INDEX IF NOT EXISTS idx_ciphers_user_uuid ON ciphers(user_uuid);",
	    "CREATE INDEX IF NOT EXISTS idx_folders_user_uuid ON folders(user_uuid);",
	    "CREATE INDEX IF NOT EXISTS idx_sends_user_uuid ON sends(user_uuid);",
	    "CREATE INDEX IF NOT EXISTS idx_folders_ciphers_folder_uuid ON folders_ciphers(folder_uuid);",
	    "CREATE INDEX IF NOT EXISTS idx_hw_webauthn_passkeys_user ON hw_webauthn_passkeys(user_uuid);",
	};

	for (size_t i = 0; i < sizeof(stmts) / sizeof(stmts[0]); i++) {
		char *sql_err = NULL;
		int rc = st->sql.exec(st->db, stmts[i], NULL, NULL, &sql_err);
		if (rc != HW_SQLITE_OK) {
			if (err && err_cap > 0) snprintf(err, err_cap, "schema init failed: %s", sql_err ? sql_err : "error");
			if (sql_err) st->sql.free_mem(sql_err);
			return -1;
		}
		if (sql_err) st->sql.free_mem(sql_err);
	}
	return 0;
}

// ---- Timestamps -------------------------------------------------------------------------------

static void write_dec2(char *dst, unsigned v) {
	dst[0] = (char)('0' + (v / 10u));
	dst[1] = (char)('0' + (v % 10u));
}

void vault_now_sqlite(char out[32]) {
	struct timespec ts;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
		ts.tv_sec = time(NULL);
		ts.tv_nsec = 0;
	}
	struct tm tm_utc;
	gmtime_r(&ts.tv_sec, &tm_utc);
	unsigned year = (unsigned)((tm_utc.tm_year + 1900) % 10000);
	unsigned mon = (unsigned)((tm_utc.tm_mon + 1) % 100);
	unsigned mday = (unsigned)(tm_utc.tm_mday % 100);
	unsigned hour = (unsigned)(tm_utc.tm_hour % 100);
	unsigned min = (unsigned)(tm_utc.tm_min % 100);
	unsigned sec = (unsigned)(tm_utc.tm_sec % 100);
	unsigned usec = (unsigned)((ts.tv_nsec >= 0 ? ts.tv_nsec / 1000L : 0L) % 1000000L);
	write_dec2(out + 0, year / 100u);
	write_dec2(out + 2, year % 100u);
	out[4] = '-';
	write_dec2(out + 5, mon);
	out[7] = '-';
	write_dec2(out + 8, mday);
	out[10] = ' ';
	write_dec2(out + 11, hour);
	out[13] = ':';
	write_dec2(out + 14, min);
	out[16] = ':';
	write_dec2(out + 17, sec);
	out[19] = '.';
	write_dec2(out + 20, usec / 10000u);
	write_dec2(out + 22, (usec / 100u) % 100u);
	write_dec2(out + 24, usec % 100u);
	out[26] = '\0';
}

void vault_sqlite_to_iso8601(const char *sqlite_ts, char out[40]) {
	if (!sqlite_ts || !*sqlite_ts) {
		out[0] = '\0';
		return;
	}
	size_t len = strlen(sqlite_ts);
	if (len >= 19 && (sqlite_ts[10] == ' ' || sqlite_ts[10] == 'T')) {
		char frac[7] = "000000";
		if (len > 20 && sqlite_ts[19] == '.') {
			size_t fi = 0;
			for (size_t i = 20; i < len && fi < 6; i++) {
				if (sqlite_ts[i] >= '0' && sqlite_ts[i] <= '9') {
					frac[fi++] = sqlite_ts[i];
				} else {
					break;
				}
			}
		}
		memcpy(out, sqlite_ts, 10);
		out[10] = 'T';
		memcpy(out + 11, sqlite_ts + 11, 8);
		out[19] = '.';
		memcpy(out + 20, frac, 6);
		out[26] = 'Z';
		out[27] = '\0';
		return;
	}
	snprintf(out, 40, "%s", sqlite_ts);
}

static int parse_digits(const char *s, size_t n, int *out) {
	int v = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		v = v * 10 + (s[i] - '0');
	}
	*out = v;
	return 0;
}

int64_t vault_sqlite_to_epoch_ms(const char *sqlite_ts) {
	if (!sqlite_ts) return 0;
	size_t len = strlen(sqlite_ts);
	if (len < 19) return 0;
	int year = 0, mon = 0, mday = 0, hour = 0, min = 0, sec = 0;
	if (parse_digits(sqlite_ts, 4, &year) != 0 || sqlite_ts[4] != '-' || parse_digits(sqlite_ts + 5, 2, &mon) != 0 ||
	    sqlite_ts[7] != '-' || parse_digits(sqlite_ts + 8, 2, &mday) != 0 ||
	    (sqlite_ts[10] != ' ' && sqlite_ts[10] != 'T') || parse_digits(sqlite_ts + 11, 2, &hour) != 0 ||
	    sqlite_ts[13] != ':' || parse_digits(sqlite_ts + 14, 2, &min) != 0 || sqlite_ts[16] != ':' ||
	    parse_digits(sqlite_ts + 17, 2, &sec) != 0) {
		return 0;
	}
	struct tm tm_utc;
	memset(&tm_utc, 0, sizeof(tm_utc));
	tm_utc.tm_year = year - 1900;
	tm_utc.tm_mon = mon - 1;
	tm_utc.tm_mday = mday;
	tm_utc.tm_hour = hour;
	tm_utc.tm_min = min;
	tm_utc.tm_sec = sec;
	time_t t = timegm(&tm_utc);
	if (t < 0) return 0;

	int ms = 0;
	if (len > 20 && sqlite_ts[19] == '.') {
		int scale = 100;
		for (size_t i = 20; i < len && scale > 0; i++) {
			if (sqlite_ts[i] >= '0' && sqlite_ts[i] <= '9') {
				ms += (sqlite_ts[i] - '0') * scale;
				scale /= 10;
			} else {
				break;
			}
		}
	}
	return (int64_t)t * 1000 + ms;
}

// ---- CSPRNG, UUIDv4, Base64url ----------------------------------------------------------------

int vault_random_bytes(uint8_t *out, size_t len) {
	if (len == 0) return 0;
	if (!out) return -1;
	size_t off = 0;
#ifdef HW_HAVE_OPENSSL
	while (off < len) {
		size_t chunk = len - off;
		if (chunk > (size_t)INT_MAX) chunk = (size_t)INT_MAX;
		if (RAND_bytes(out + off, (int)chunk) != 1) return -1;
		off += chunk;
	}
	return 0;
#else
#ifdef __linux__
	while (off < len) {
		ssize_t n = getrandom(out + off, len - off, 0);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == ENOSYS) break;
			return -1;
		}
		off += (size_t)n;
	}
	if (off == len) return 0;
#endif
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	while (off < len) {
		ssize_t n = read(fd, out + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		if (n == 0) {
			close(fd);
			return -1;
		}
		off += (size_t)n;
	}
	close(fd);
	return 0;
#endif
}

void vault_uuid_v4(char out[37]) {
	uint8_t b[16];
	if (vault_random_bytes(b, sizeof(b)) != 0) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		uint64_t a = (uint64_t)ts.tv_sec ^ ((uint64_t)ts.tv_nsec << 13);
		uint64_t c = (uint64_t)(uintptr_t)out ^ ((uint64_t)getpid() << 16);
		memcpy(b, &a, 8);
		memcpy(b + 8, &c, 8);
	}
	b[6] = (uint8_t)((b[6] & 0x0fu) | 0x40u);
	b[8] = (uint8_t)((b[8] & 0x3fu) | 0x80u);
	static const char hex[] = "0123456789abcdef";
	size_t j = 0;
	for (size_t i = 0; i < 16; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10) out[j++] = '-';
		out[j++] = hex[b[i] >> 4];
		out[j++] = hex[b[i] & 0x0fu];
	}
	out[36] = '\0';
}

size_t vault_b64url_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap) {
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	if (!out || (!in && in_len > 0)) return 0;
	if (in_len > ((SIZE_MAX - 4) / 4) * 3) return 0;
	size_t full = in_len / 3;
	size_t rem = in_len % 3;
	size_t needed = full * 4 + (rem == 1 ? 2 : rem == 2 ? 3 : 0);
	if (needed >= out_cap) return 0;

	size_t j = 0;
	for (size_t i = 0; i < full * 3; i += 3) {
		uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | (uint32_t)in[i + 2];
		out[j++] = tbl[(v >> 18) & 0x3fu];
		out[j++] = tbl[(v >> 12) & 0x3fu];
		out[j++] = tbl[(v >> 6) & 0x3fu];
		out[j++] = tbl[v & 0x3fu];
	}
	if (rem == 1) {
		uint32_t v = (uint32_t)in[full * 3] << 16;
		out[j++] = tbl[(v >> 18) & 0x3fu];
		out[j++] = tbl[(v >> 12) & 0x3fu];
	} else if (rem == 2) {
		uint32_t v = ((uint32_t)in[full * 3] << 16) | ((uint32_t)in[full * 3 + 1] << 8);
		out[j++] = tbl[(v >> 18) & 0x3fu];
		out[j++] = tbl[(v >> 12) & 0x3fu];
		out[j++] = tbl[(v >> 6) & 0x3fu];
	}
	out[j] = '\0';
	return j;
}

static const int8_t VAULT_B64URL_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, 62, -1, 63, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
    -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
    22, 23, 24, 25, -1, -1, -1, -1, 63, -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44,
    45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

int vault_b64url_decode(const char *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out) return -1;
	while (in_len > 0 && in[in_len - 1] == '=') in_len--;
	size_t rem = in_len % 4;
	if (rem == 1) return -1;

	size_t full = in_len / 4;
	size_t expected = full * 3 + (rem == 2 ? 1 : rem == 3 ? 2 : 0);
	if (expected > out_cap) return -1;

	size_t j = 0;
	for (size_t i = 0; i < full * 4; i += 4) {
		int v0 = VAULT_B64URL_VAL[(unsigned char)in[i]];
		int v1 = VAULT_B64URL_VAL[(unsigned char)in[i + 1]];
		int v2 = VAULT_B64URL_VAL[(unsigned char)in[i + 2]];
		int v3 = VAULT_B64URL_VAL[(unsigned char)in[i + 3]];
		if ((v0 | v1 | v2 | v3) < 0) return -1;
		uint32_t v = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) | ((uint32_t)v2 << 6) | (uint32_t)v3;
		out[j++] = (uint8_t)((v >> 16) & 0xffu);
		out[j++] = (uint8_t)((v >> 8) & 0xffu);
		out[j++] = (uint8_t)(v & 0xffu);
	}
	if (rem == 2) {
		int v0 = VAULT_B64URL_VAL[(unsigned char)in[full * 4]];
		int v1 = VAULT_B64URL_VAL[(unsigned char)in[full * 4 + 1]];
		if ((v0 | v1) < 0) return -1;
		uint32_t v = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12);
		out[j++] = (uint8_t)((v >> 16) & 0xffu);
	} else if (rem == 3) {
		int v0 = VAULT_B64URL_VAL[(unsigned char)in[full * 4]];
		int v1 = VAULT_B64URL_VAL[(unsigned char)in[full * 4 + 1]];
		int v2 = VAULT_B64URL_VAL[(unsigned char)in[full * 4 + 2]];
		if ((v0 | v1 | v2) < 0) return -1;
		uint32_t v = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) | ((uint32_t)v2 << 6);
		out[j++] = (uint8_t)((v >> 16) & 0xffu);
		out[j++] = (uint8_t)((v >> 8) & 0xffu);
	}
	if (out_len) *out_len = j;
	return 0;
}

// ---- JSON builders ----------------------------------------------------------------------------

static int buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

int vault_json_str(hw_buf *b, const char *s) {
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		const unsigned char *start = p;
		for (; *p; p++) {
			unsigned char c = *p;
			const char *esc = NULL;
			size_t elen = 0;
			char ubuf[7];
			switch (c) {
			case '"':
				esc = "\\\"";
				elen = 2;
				break;
			case '\\':
				esc = "\\\\";
				elen = 2;
				break;
			case '\b':
				esc = "\\b";
				elen = 2;
				break;
			case '\f':
				esc = "\\f";
				elen = 2;
				break;
			case '\n':
				esc = "\\n";
				elen = 2;
				break;
			case '\r':
				esc = "\\r";
				elen = 2;
				break;
			case '\t':
				esc = "\\t";
				elen = 2;
				break;
			default:
				if (c < 0x20u) {
					static const char hex[] = "0123456789abcdef";
					ubuf[0] = '\\';
					ubuf[1] = 'u';
					ubuf[2] = '0';
					ubuf[3] = '0';
					ubuf[4] = hex[c >> 4];
					ubuf[5] = hex[c & 0x0fu];
					esc = ubuf;
					elen = 6;
				}
				break;
			}
			if (esc) {
				if (p > start && hw_buf_append(b, start, (size_t)(p - start)) != 0) return -1;
				if (hw_buf_append(b, esc, elen) != 0) return -1;
				start = p + 1;
			}
		}
		if (p > start && hw_buf_append(b, start, (size_t)(p - start)) != 0) return -1;
	}
	return hw_buf_append_u8(b, '"');
}

int vault_json_str_or_null(hw_buf *b, const char *s) {
	if (!s) return hw_buf_append(b, "null", 4);
	return vault_json_str(b, s);
}

int vault_json_kv_str(hw_buf *b, const char *k, const char *v, int comma) {
	if (comma && hw_buf_append_u8(b, ',') != 0) return -1;
	if (vault_json_str(b, k) != 0) return -1;
	if (hw_buf_append_u8(b, ':') != 0) return -1;
	return vault_json_str(b, v);
}

int vault_json_kv_str_or_null(hw_buf *b, const char *k, const char *v, int comma) {
	if (comma && hw_buf_append_u8(b, ',') != 0) return -1;
	if (vault_json_str(b, k) != 0) return -1;
	if (hw_buf_append_u8(b, ':') != 0) return -1;
	return vault_json_str_or_null(b, v);
}

int vault_json_kv_int(hw_buf *b, const char *k, int64_t v, int comma) {
	if (comma && hw_buf_append_u8(b, ',') != 0) return -1;
	if (vault_json_str(b, k) != 0) return -1;
	char num[32];
	size_t pos = 0;
	num[pos++] = ':';
	uint64_t uv;
	if (v < 0) {
		num[pos++] = '-';
		uv = (uint64_t)(-(v + 1)) + 1u;
	} else {
		uv = (uint64_t)v;
	}
	char tmp[24];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (uv % 10u));
		uv /= 10u;
	} while (uv != 0);
	for (size_t i = 0; i < n; i++) num[pos++] = tmp[n - 1u - i];
	return hw_buf_append(b, num, pos);
}

int vault_json_kv_bool(hw_buf *b, const char *k, int v, int comma) {
	if (comma && hw_buf_append_u8(b, ',') != 0) return -1;
	if (vault_json_str(b, k) != 0) return -1;
	return buf_puts(b, v ? ":true" : ":false");
}

// ---- Recursive camelCase JSON transformer -----------------------------------------------------

static void skip_ws(const char *s, size_t len, size_t *pos) {
	while (*pos < len) {
		char c = s[*pos];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
			(*pos)++;
		} else {
			break;
		}
	}
}

static int scan_string_end(const char *s, size_t len, size_t start, size_t *end_out) {
	if (start >= len || s[start] != '"') return -1;
	size_t i = start + 1;
	while (i < len) {
		if (s[i] == '\\') {
			i += 2;
			if (i > len) return -1;
			continue;
		}
		if (s[i] == '"') {
			*end_out = i + 1;
			return 0;
		}
		i++;
	}
	return -1;
}

static int camel_value(hw_buf *b, const char *s, size_t len, size_t *pos, int depth);

static int camel_object(hw_buf *b, const char *s, size_t len, size_t *pos, int depth) {
	if (hw_buf_append_u8(b, '{') != 0) return -1;
	(*pos)++;
	skip_ws(s, len, pos);
	if (*pos < len && s[*pos] == '}') {
		(*pos)++;
		return hw_buf_append_u8(b, '}');
	}
	int first = 1;
	while (*pos < len) {
		skip_ws(s, len, pos);
		if (*pos >= len || s[*pos] != '"') return -1;
		size_t key_start = *pos;
		size_t key_end = 0;
		if (scan_string_end(s, len, key_start, &key_end) != 0) return -1;
		*pos = key_end;

		if (!first && hw_buf_append_u8(b, ',') != 0) return -1;
		first = 0;

		// Lowercase only the first ASCII uppercase letter of the object key,
		// except exact "SSN" -> "ssn" for Identity type-4 ciphers.
		if (hw_buf_append_u8(b, '"') != 0) return -1;
		size_t inner_len = key_end - key_start - 2;
		if (inner_len == 3 && memcmp(s + key_start + 1, "SSN", 3) == 0) {
			if (hw_buf_append(b, "ssn", 3) != 0) return -1;
		} else if (inner_len > 0) {
			unsigned char c0 = (unsigned char)s[key_start + 1];
			if (c0 >= 'A' && c0 <= 'Z') c0 = (unsigned char)(c0 - 'A' + 'a');
			if (hw_buf_append_u8(b, c0) != 0) return -1;
			if (inner_len > 1 && hw_buf_append(b, s + key_start + 2, inner_len - 1) != 0) return -1;
		}
		if (hw_buf_append(b, "\":", 2) != 0) return -1;

		skip_ws(s, len, pos);
		if (*pos >= len || s[*pos] != ':') return -1;
		(*pos)++;
		skip_ws(s, len, pos);
		if (camel_value(b, s, len, pos, depth + 1) != 0) return -1;

		skip_ws(s, len, pos);
		if (*pos < len && s[*pos] == ',') {
			(*pos)++;
			continue;
		}
		if (*pos < len && s[*pos] == '}') {
			(*pos)++;
			return hw_buf_append_u8(b, '}');
		}
		return -1;
	}
	return -1;
}

static int camel_array(hw_buf *b, const char *s, size_t len, size_t *pos, int depth) {
	if (hw_buf_append_u8(b, '[') != 0) return -1;
	(*pos)++;
	skip_ws(s, len, pos);
	if (*pos < len && s[*pos] == ']') {
		(*pos)++;
		return hw_buf_append_u8(b, ']');
	}
	int first = 1;
	while (*pos < len) {
		skip_ws(s, len, pos);
		if (!first && hw_buf_append_u8(b, ',') != 0) return -1;
		first = 0;
		if (camel_value(b, s, len, pos, depth + 1) != 0) return -1;
		skip_ws(s, len, pos);
		if (*pos < len && s[*pos] == ',') {
			(*pos)++;
			continue;
		}
		if (*pos < len && s[*pos] == ']') {
			(*pos)++;
			return hw_buf_append_u8(b, ']');
		}
		return -1;
	}
	return -1;
}

static int camel_value(hw_buf *b, const char *s, size_t len, size_t *pos, int depth) {
	if (depth > 64) return -1;
	skip_ws(s, len, pos);
	if (*pos >= len) return -1;
	char c = s[*pos];
	if (c == '{') return camel_object(b, s, len, pos, depth);
	if (c == '[') return camel_array(b, s, len, pos, depth);
	if (c == '"') {
		size_t end = 0;
		if (scan_string_end(s, len, *pos, &end) != 0) return -1;
		int rc = hw_buf_append(b, s + *pos, end - *pos);
		*pos = end;
		return rc;
	}
	// Primitive: number, true, false, null.
	size_t start = *pos;
	while (*pos < len) {
		char ch = s[*pos];
		if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') break;
		(*pos)++;
	}
	if (*pos == start) return -1;
	return hw_buf_append(b, s + start, *pos - start);
}

int vault_json_append_camel(hw_buf *b, const char *raw_json) {
	if (!raw_json || !*raw_json) return hw_buf_append(b, "null", 4);
	size_t len = strlen(raw_json);
	size_t pos = 0;
	size_t saved_len = b->len;
	if (camel_value(b, raw_json, len, &pos, 0) != 0) {
		// Fall back to emitting raw_json verbatim if malformed.
		b->len = saved_len;
		return hw_buf_append(b, raw_json, len);
	}
	return 0;
}

// ---- JSON field extractors --------------------------------------------------------------------

static const int8_t VAULT_HEX_VAL[256] = {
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

static int parse_u16_hex(const char *p, uint32_t *out) {
	int h0 = VAULT_HEX_VAL[(unsigned char)p[0]];
	int h1 = VAULT_HEX_VAL[(unsigned char)p[1]];
	int h2 = VAULT_HEX_VAL[(unsigned char)p[2]];
	int h3 = VAULT_HEX_VAL[(unsigned char)p[3]];
	if ((h0 | h1 | h2 | h3) < 0) return -1;
	*out = ((uint32_t)h0 << 12) | ((uint32_t)h1 << 8) | ((uint32_t)h2 << 4) | (uint32_t)h3;
	return 0;
}

static int emit_utf8(uint32_t cp, char *out, size_t out_cap, size_t *j) {
	if (cp <= 0x7fu) {
		if (*j + 1 >= out_cap) return -1;
		out[(*j)++] = (char)cp;
	} else if (cp <= 0x7ffu) {
		if (*j + 2 >= out_cap) return -1;
		out[(*j)++] = (char)(0xc0u | (cp >> 6));
		out[(*j)++] = (char)(0x80u | (cp & 0x3fu));
	} else if (cp <= 0xffffu) {
		if (*j + 3 >= out_cap) return -1;
		out[(*j)++] = (char)(0xe0u | (cp >> 12));
		out[(*j)++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
		out[(*j)++] = (char)(0x80u | (cp & 0x3fu));
	} else if (cp <= 0x10ffffu) {
		if (*j + 4 >= out_cap) return -1;
		out[(*j)++] = (char)(0xf0u | (cp >> 18));
		out[(*j)++] = (char)(0x80u | ((cp >> 12) & 0x3fu));
		out[(*j)++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
		out[(*j)++] = (char)(0x80u | (cp & 0x3fu));
	} else {
		return -1;
	}
	return 0;
}

static int json_unescape_str_len(const char *s, size_t len, char *out, size_t out_cap, size_t *len_out) {
	if (len < 2 || s[0] != '"' || s[len - 1] != '"' || !out || out_cap == 0) return -1;
	size_t i = 1;
	size_t end = len - 1;
	size_t j = 0;
	while (i < end) {
		if (s[i] == '\\') {
			i++;
			if (i >= end) return -1;
			char esc = s[i++];
			switch (esc) {
			case '"':
			case '\\':
			case '/':
				if (j + 1 >= out_cap) return -1;
				out[j++] = esc;
				break;
			case 'b':
				if (j + 1 >= out_cap) return -1;
				out[j++] = '\b';
				break;
			case 'f':
				if (j + 1 >= out_cap) return -1;
				out[j++] = '\f';
				break;
			case 'n':
				if (j + 1 >= out_cap) return -1;
				out[j++] = '\n';
				break;
			case 'r':
				if (j + 1 >= out_cap) return -1;
				out[j++] = '\r';
				break;
			case 't':
				if (j + 1 >= out_cap) return -1;
				out[j++] = '\t';
				break;
			case 'u': {
				if (i + 4 > end) return -1;
				uint32_t cp = 0;
				if (parse_u16_hex(s + i, &cp) != 0) return -1;
				i += 4;
				if (cp >= 0xd800u && cp <= 0xdbffu && i + 6 <= end && s[i] == '\\' && s[i + 1] == 'u') {
					uint32_t lo = 0;
					if (parse_u16_hex(s + i + 2, &lo) == 0 && lo >= 0xdc00u && lo <= 0xdfffu) {
						cp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
						i += 6;
					}
				}
				if (cp == 0) return -1;
				if (emit_utf8(cp, out, out_cap, &j) != 0) return -1;
				break;
			}
			default:
				return -1;
			}
		} else {
			size_t run = i;
			while (i < end && s[i] != '\\') i++;
			size_t rlen = i - run;
			if (j + rlen >= out_cap) return -1;
			memcpy(out + j, s + run, rlen);
			j += rlen;
		}
	}
	out[j] = '\0';
	if (len_out) *len_out = j;
	return 0;
}

static int json_unescape_str(const char *s, size_t len, char *out, size_t out_cap) {
	return json_unescape_str_len(s, len, out, out_cap, NULL);
}

static int scan_value_end(const char *s, size_t len, size_t start, size_t *end_out) {
	if (start >= len) return -1;
	char c = s[start];
	if (c == '"') return scan_string_end(s, len, start, end_out);
	if (c == '{' || c == '[') {
		int depth = 0;
		size_t i = start;
		while (i < len) {
			if (s[i] == '"') {
				size_t str_end = 0;
				if (scan_string_end(s, len, i, &str_end) != 0) return -1;
				i = str_end;
				continue;
			}
			if (s[i] == '{' || s[i] == '[') {
				depth++;
			} else if (s[i] == '}' || s[i] == ']') {
				depth--;
				if (depth == 0) {
					*end_out = i + 1;
					return 0;
				}
			}
			i++;
		}
		return -1;
	}
	size_t i = start;
	while (i < len) {
		char ch = s[i];
		if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') break;
		i++;
	}
	if (i == start) return -1;
	*end_out = i;
	return 0;
}

static int json_find_value(const char *json, size_t json_len, const char *key, const char **val_out, size_t *len_out) {
	if (!json || !key) return -1;
	size_t pos = 0;
	skip_ws(json, json_len, &pos);
	if (pos >= json_len || json[pos] != '{') return -1;
	pos++;
	skip_ws(json, json_len, &pos);
	if (pos < json_len && json[pos] == '}') return -1;

	while (pos < json_len) {
		skip_ws(json, json_len, &pos);
		if (pos >= json_len || json[pos] != '"') return -1;
		size_t k_start = pos;
		size_t k_end = 0;
		if (scan_string_end(json, json_len, k_start, &k_end) != 0) return -1;
		pos = k_end;

		skip_ws(json, json_len, &pos);
		if (pos >= json_len || json[pos] != ':') return -1;
		pos++;
		skip_ws(json, json_len, &pos);

		size_t v_start = pos;
		size_t v_end = 0;
		if (scan_value_end(json, json_len, v_start, &v_end) != 0) return -1;
		pos = v_end;

		char kbuf[256];
		if (json_unescape_str(json + k_start, k_end - k_start, kbuf, sizeof(kbuf)) == 0 && strcasecmp(kbuf, key) == 0) {
			*val_out = json + v_start;
			*len_out = v_end - v_start;
			return 0;
		}

		skip_ws(json, json_len, &pos);
		if (pos < json_len && json[pos] == ',') {
			pos++;
			continue;
		}
		if (pos < json_len && json[pos] == '}') return -1;
		return -1;
	}
	return -1;
}

int vault_json_get_str(const char *json, size_t json_len, const char *key, char *out, size_t out_cap) {
	const char *val = NULL;
	size_t vlen = 0;
	if (json_find_value(json, json_len, key, &val, &vlen) != 0) return -1;
	if (vlen < 2 || val[0] != '"') return -1;
	return json_unescape_str(val, vlen, out, out_cap);
}

int vault_json_get_str_alloc(const char *json, size_t json_len, const char *key, char **out_str, size_t *out_len) {
	if (!out_str) return -1;
	*out_str = NULL;
	if (out_len) *out_len = 0;
	if (!key) return -1;
	if (!json || json_len == 0) return 1;

	const char *val = NULL;
	size_t vlen = 0;
	if (json_find_value(json, json_len, key, &val, &vlen) != 0) return 1;
	if (vlen == 4 && memcmp(val, "null", 4) == 0) return 1;
	if (vlen < 2 || val[0] != '"' || val[vlen - 1] != '"') return -1;

	size_t raw_inner = vlen - 2;
	if (raw_inner > (16u * 1024u * 1024u)) return -1;
	char *buf = malloc(raw_inner + 1);
	if (!buf) return -1;
	size_t ulen = 0;
	if (json_unescape_str_len(val, vlen, buf, raw_inner + 1, &ulen) != 0) {
		free(buf);
		return -1;
	}
	*out_str = buf;
	if (out_len) *out_len = ulen;
	return 0;
}

int vault_json_get_int(const char *json, size_t json_len, const char *key, int64_t *out) {
	if (!out) return -1;
	const char *val = NULL;
	size_t vlen = 0;
	if (json_find_value(json, json_len, key, &val, &vlen) != 0) return -1;
	if (vlen == 0 || vlen >= 32) return -1;
	if (!(val[0] == '-' || (val[0] >= '0' && val[0] <= '9'))) return -1;
	char tmp[32];
	memcpy(tmp, val, vlen);
	tmp[vlen] = '\0';
	char *endp = NULL;
	errno = 0;
	long long v = strtoll(tmp, &endp, 10);
	if (errno != 0 || endp == tmp || *endp != '\0') return -1;
	*out = (int64_t)v;
	return 0;
}

int vault_json_get_bool(const char *json, size_t json_len, const char *key, int *out) {
	if (!out) return -1;
	const char *val = NULL;
	size_t vlen = 0;
	if (json_find_value(json, json_len, key, &val, &vlen) != 0) return -1;
	if (vlen == 4 && memcmp(val, "true", 4) == 0) {
		*out = 1;
		return 0;
	}
	if (vlen == 5 && memcmp(val, "false", 5) == 0) {
		*out = 0;
		return 0;
	}
	return -1;
}

char *vault_json_get_raw(const char *json, size_t json_len, const char *key, size_t *len_out) {
	const char *val = NULL;
	size_t vlen = 0;
	if (json_find_value(json, json_len, key, &val, &vlen) != 0) return NULL;
	char *copy = malloc(vlen + 1);
	if (!copy) return NULL;
	memcpy(copy, val, vlen);
	copy[vlen] = '\0';
	if (len_out) *len_out = vlen;
	return copy;
}
