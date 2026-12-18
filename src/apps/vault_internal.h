/*
 * apps/vault_internal.h - Shared internal contract for holyWisp's pure-C11
 * Bitwarden / Vaultwarden 1.37.1 compatible server (`use vault <data_dir>;`).
 *
 * Reads existing Vaultwarden SQLite databases (db.sqlite3 + rsa_key.pem + attachments/)
 * via runtime dlopen("libsqlite3.so.0") (zero hard link dependencies).
 */
#ifndef HW_APP_VAULT_INTERNAL_H
#define HW_APP_VAULT_INTERNAL_H

#include "holywisp/app.h"
#include "holywisp/buf.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

// ---- Runtime-dlopen SQLite3 minimal ABI -------------------------------------------------------

typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;

#define HW_SQLITE_OK             0
#define HW_SQLITE_ROW            100
#define HW_SQLITE_DONE           101
#define HW_SQLITE_NULL           5
#define HW_SQLITE_OPEN_READWRITE 0x00000002
#define HW_SQLITE_OPEN_CREATE    0x00000004
#define HW_SQLITE_OPEN_FULLMUTEX 0x00010000
#define HW_SQLITE_TRANSIENT      ((void (*)(void *)) - 1)

typedef struct vault_sqlite_api {
	void *dl;
	int (*open_v2)(const char *filename, sqlite3 **ppDb, int flags, const char *zVfs);
	int (*close_v2)(sqlite3 *db);
	int (*exec)(sqlite3 *db, const char *sql, int (*cb)(void *, int, char **, char **), void *arg, char **errmsg);
	void (*free_mem)(void *p);
	int (*prepare_v2)(sqlite3 *db, const char *zSql, int nByte, sqlite3_stmt **ppStmt, const char **pzTail);
	int (*step)(sqlite3_stmt *stmt);
	int (*finalize)(sqlite3_stmt *stmt);
	int (*reset)(sqlite3_stmt *stmt);
	int (*clear_bindings)(sqlite3_stmt *stmt);
	int (*bind_text)(sqlite3_stmt *stmt, int idx, const char *val, int n, void (*dtor)(void *));
	int (*bind_blob)(sqlite3_stmt *stmt, int idx, const void *val, int n, void (*dtor)(void *));
	int (*bind_int)(sqlite3_stmt *stmt, int idx, int val);
	int (*bind_int64)(sqlite3_stmt *stmt, int idx, int64_t val);
	int (*bind_null)(sqlite3_stmt *stmt, int idx);
	const unsigned char *(*column_text)(sqlite3_stmt *stmt, int col);
	const void *(*column_blob)(sqlite3_stmt *stmt, int col);
	int (*column_bytes)(sqlite3_stmt *stmt, int col);
	int (*column_int)(sqlite3_stmt *stmt, int col);
	int64_t (*column_int64)(sqlite3_stmt *stmt, int col);
	int (*column_type)(sqlite3_stmt *stmt, int col);
	const char *(*errmsg)(sqlite3 *db);
	int (*changes)(sqlite3 *db);
} vault_sqlite_api;

// ---- SignalR /notifications/hub WebSocket registry --------------------------------------------

#define VAULT_MAX_WS_PEERS 256

typedef struct vault_ws_peer {
	int active;
	uint64_t conn_id;
	char user_uuid[64];
	char device_uuid[64];
	char sstamp[64];
	int64_t exp;
	int handshake_done;
	int is_msgpack;
	hw_app_ws_conn *conn;
} vault_ws_peer;

// ---- Per-IP / per-email auth rate limiter -----------------------------------------------------

#define VAULT_MAX_RL_SLOTS 512

typedef struct vault_rl_slot {
	char key[128];
	int64_t window_start;
	int fails;
} vault_rl_slot;

// ---- WebAuthn / FIDO2 challenge store ---------------------------------------------------------

#define VAULT_MAX_WA_CHALLENGES 256
#define VAULT_WA_SCOPE_REG      1
#define VAULT_WA_SCOPE_AUTH     2
#define VAULT_WA_SCOPE_UPDATE   3
#define VAULT_WA_SCOPE_2FA_REG  4
#define VAULT_WA_SCOPE_2FA_AUTH 5

typedef struct vault_wa_challenge {
	int active;
	int used;
	int scope;
	char token[64];
	char challenge_b64url[64];
	char user_uuid[64];
	int64_t issued_ms;
	int64_t exp_sec;
} vault_wa_challenge;

// Canonical Bitwarden 2026 SignalR UpdateType codes.
#define VAULT_UPD_CIPHER_UPDATE 0
#define VAULT_UPD_CIPHER_CREATE 1
#define VAULT_UPD_LOGIN_DELETE  2
#define VAULT_UPD_FOLDER_DELETE 3
#define VAULT_UPD_SYNC_CIPHERS  4
#define VAULT_UPD_SYNC_VAULT    5
#define VAULT_UPD_FOLDER_CREATE 7
#define VAULT_UPD_FOLDER_UPDATE 8
#define VAULT_UPD_CIPHER_DELETE 11
#define VAULT_UPD_SYNC_SETTINGS 12
#define VAULT_UPD_LOG_OUT       13
#define VAULT_UPD_SEND_CREATE   14
#define VAULT_UPD_SEND_UPDATE   15
#define VAULT_UPD_SEND_DELETE   16

// ---- Async SSRF-safe favicon fetcher queue ----------------------------------------------------

#define VAULT_ICON_QUEUE_CAP 64

typedef struct vault_icon_fetcher {
	int enabled;
	int running;
	int stop;
	char cache_dir[640];
	pthread_t tid;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	char queue[VAULT_ICON_QUEUE_CAP][256];
	size_t head;
	size_t count;
} vault_icon_fetcher;

// ---- Vault server state -----------------------------------------------------------------------

typedef struct vault_state {
	char data_dir[512];
	char db_path[640];
	char rsa_key_path[640];
	char attachments_dir[640];
	char domain_origin[256];  // e.g. "https://v.eli.gift" (derived from Host or VAULT_DOMAIN)
	char cors_origins[512];   // Optional comma-separated allowlisted cross-origin web app origins
	char extra_origins[1024]; // Optional comma-separated extra WebAuthn origins (https:// or android:apk-key-hash:)
	char android_assetlinks_extra[1024]; // Optional comma-separated "<pkg>|<SHA256_FP>" entries for assetlinks.json
	char account_namespace[64];          // Optional namespace isolation (e.g. "stomp", "systemya", "")
	int disable_registration;

	vault_sqlite_api sql;
	sqlite3 *db;
	pthread_mutex_t db_mu;

	// Opaque OpenSSL EVP_PKEY* for RS256 JWT signing/verification (loaded from rsa_key.pem).
	void *rsa_pkey;
	pthread_mutex_t jwt_mu;

	// SignalR WebSocket peers for live encrypted sync notifications.
	pthread_mutex_t ws_mu;
	vault_ws_peer ws_peers[VAULT_MAX_WS_PEERS];

	// Sliding-window auth failure rate limiter (protects PBKDF2/TOTP/Send endpoints).
	pthread_mutex_t rl_mu;
	vault_rl_slot rl_slots[VAULT_MAX_RL_SLOTS];

	// Single-use WebAuthn challenge ring buffer (passkey registration/login & 2FA).
	pthread_mutex_t wa_mu;
	vault_wa_challenge wa_challenges[VAULT_MAX_WA_CHALLENGES];

	// Non-blocking background SSRF-safe favicon fetcher.
	vault_icon_fetcher icon_fetcher;

	_Atomic uint64_t requests;
	int64_t started_sec;
} vault_state;

// ---- Authenticated caller claims (parsed & verified from RS256 Bearer JWT) --------------------

typedef struct vault_claims {
	char user_uuid[64];
	char email[256];
	char name[256];
	char sstamp[64];
	char device_uuid[64];
	char client_id[64];
	int64_t exp;
	int64_t nbf;
} vault_claims;

// ---- vault_db.c: SQLite dlopen, schema init, helpers ------------------------------------------

int vault_db_open(vault_state *st, char *err, size_t err_cap);
void vault_db_close(vault_state *st);
int vault_db_init_schema(vault_state *st, char *err, size_t err_cap);

// Timestamp helpers: Diesel SQLite "YYYY-MM-DD HH:MM:SS.ffffff" <-> RFC 3339 "YYYY-MM-DDTHH:MM:SS.ffffffZ"
void vault_now_sqlite(char out[32]);
void vault_sqlite_to_iso8601(const char *sqlite_ts, char out[40]);
int64_t vault_sqlite_to_epoch_ms(const char *sqlite_ts);

// Random UUIDv4 ("xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx") and random hex/base64url helpers.
int vault_random_bytes(uint8_t *out, size_t len);
void vault_uuid_v4(char out[37]);
size_t vault_b64url_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap);
int vault_b64url_decode(const char *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len);

// JSON builder helpers (append into hw_buf).
int vault_json_str(hw_buf *b, const char *s);
int vault_json_str_or_null(hw_buf *b, const char *s);
int vault_json_kv_str(hw_buf *b, const char *k, const char *v, int comma);
int vault_json_kv_str_or_null(hw_buf *b, const char *k, const char *v, int comma);
int vault_json_kv_int(hw_buf *b, const char *k, int64_t v, int comma);
int vault_json_kv_bool(hw_buf *b, const char *k, int v, int comma);
// Recursively lowercases the first letter of JSON object keys (PascalCase -> camelCase) for Vaultwarden DB compat.
int vault_json_append_camel(hw_buf *b, const char *raw_json);

// Minimal JSON object field extractors (case-insensitive key match for Bitwarden PascalCase/camelCase inputs).
int vault_json_get_str(const char *json, size_t json_len, const char *key, char *out, size_t out_cap);
// Heap-allocating variant (returns 0 if found, 1 if absent/null, -1 on error). Caller frees *out_str.
int vault_json_get_str_alloc(const char *json, size_t json_len, const char *key, char **out_str, size_t *out_len);
int vault_json_get_int(const char *json, size_t json_len, const char *key, int64_t *out);
int vault_json_get_bool(const char *json, size_t json_len, const char *key, int *out);
// Extract raw JSON value substring (object/array/string/number/bool/null) into malloc'd buffer.
char *vault_json_get_raw(const char *json, size_t json_len, const char *key, size_t *len_out);

// ---- vault_auth.c: RSA key, PBKDF2, TOTP, JWT, identity/accounts/config endpoints -------------

int vault_rsa_load_or_create(vault_state *st, char *err, size_t err_cap);
void vault_rsa_free(vault_state *st);
int vault_pbkdf2_sha256(const char *password_utf8, size_t pw_len, const uint8_t *salt, size_t salt_len,
                        uint32_t iterations, uint8_t out32[32]);
int vault_ct_equal(const uint8_t *a, const uint8_t *b, size_t len);
int vault_totp_verify(const char *base32_secret, const char *code6, int64_t now_sec, int64_t *matched_step_out);

int vault_jwt_verify_request(vault_state *st, const hw_app_http_req *req, vault_claims *out);
int vault_jwt_verify_token(vault_state *st, const char *token, vault_claims *out);
int vault_verify_user_password(vault_state *st, const char *user_uuid, const char *pw_hash_in);

// Auth/Account/Config HTTP handlers (return 1 if handled, 0 if not matched).
int vault_handle_auth_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp);

// Shared profile & domains JSON builders (used by /api/accounts/profile, /api/settings/domains, and /api/sync).
int vault_build_profile_json(vault_state *st, const char *user_uuid, hw_buf *out);
int vault_build_user_decryption_json(vault_state *st, const char *user_uuid, hw_buf *out);
int vault_append_domains_json_locked(vault_state *st, const char *user_uuid, hw_buf *out);

// ---- vault_webauthn.c: Pure-C11 CBOR/COSE WebAuthn passkey login & WebAuthn 2FA ---------------

// Handles /api/webauthn*, /identity/accounts/webauthn/assertion-options, /api/two-factor/*webauthn*.
int vault_handle_webauthn_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp);
// Verifies grant_type=webauthn assertion; outputs matched user_uuid + optional PRF JSON object.
int vault_webauthn_assert_login(vault_state *st, const hw_app_http_req *req, const char *token,
                                const char *device_response, char user_uuid_out[64], hw_buf *prf_json_out,
                                char *err_out, size_t err_cap);
// Builds WebAuthn 2FA assertion options JSON for TwoFactorProviders2["7"] if user has WebAuthn 2FA.
int vault_webauthn_build_2fa_challenge(vault_state *st, const hw_app_http_req *req, const char *user_uuid,
                                       hw_buf *out_json);
// Verifies twoFactorProvider=7 assertion token JSON during password login.
int vault_webauthn_verify_2fa(vault_state *st, const hw_app_http_req *req, const char *user_uuid,
                              const char *device_response_json);

// ---- vault_org.c: Organizations, Collections, and Cipher Sharing ------------------------------

int vault_handle_org_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp);
// Append JSON array elements (without outer [ ]) for profile.organizations. Caller holds st->db_mu.
int vault_org_append_profile_orgs_locked(vault_state *st, const char *user_uuid, hw_buf *out);
// Append JSON array elements (without outer [ ]) for sync.collections. Caller holds st->db_mu.
int vault_org_append_sync_collections_locked(vault_state *st, const char *user_uuid, hw_buf *out);
// Append JSON array elements (without outer [ ]) for cipher.collectionIds. Caller holds st->db_mu.
int vault_org_append_cipher_cols_locked(vault_state *st, const char *cipher_uuid, hw_buf *out);
// Check user's access to an org cipher. Caller holds st->db_mu. Returns 0 if readable, -1 if denied.
int vault_org_cipher_access_locked(vault_state *st, const char *user_uuid, const char *org_uuid,
                                   const char *cipher_uuid, int *can_edit, int *can_view_pw);
// Verify user can write to org_uuid (and every collection in col_ids if count > 0). Caller holds st->db_mu.
int vault_org_can_write_locked(vault_state *st, const char *user_uuid, const char *org_uuid, const char *const *col_ids,
                               size_t col_count);

// ---- vault_api.c: Sync, Ciphers, Folders, Sends, Import ---------------------------------------

int vault_handle_api_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp);

// ---- vault.c: SignalR push notification broadcaster -------------------------------------------

// Push a SignalR sync notification (MessagePack or JSON depending on peer) to active WS peers.
void vault_ws_notify_user(vault_state *st, const char *user_uuid, const char *device_uuid, int update_type,
                          const char *entity_id);
// Push a SignalR sync notification to all confirmed members of org_uuid with OrganizationId set.
void vault_ws_notify_org(vault_state *st, const char *org_uuid, const char *device_uuid, int update_type,
                         const char *entity_id);
// Immediately disconnect all active SignalR WS peers for user_uuid (e.g. password/stamp change).
void vault_ws_close_user(vault_state *st, const char *user_uuid);
// Auth rate limiter: returns 1 if blocked (sets *retry_after_out), 0 if allowed.
int vault_auth_rate_check(vault_state *st, const char *key, int record_fail, int *retry_after_out);

// Helper to get request origin ("https://<host>") for /api/config and JWT iss.
void vault_req_origin(const vault_state *st, const hw_app_http_req *req, char out[256]);
void vault_normalize_origin_token(const char *in, size_t in_len, char *out, size_t out_cap);
int vault_origin_in_cors_list(const vault_state *st, const char *origin);
const char *vault_req_hdr(const hw_app_http_req *req, const char *name);
int vault_resp_json(hw_app_http_resp *resp, int status, const char *json, size_t len);
int vault_resp_err(hw_app_http_resp *resp, int status, const char *message);

// Single-use / bounded registration invite codes (allows private invites when no_register is on).
int vault_invite_extract_cookie(const hw_app_http_req *req, char out[128]);
int vault_invite_peek_valid(vault_state *st, const char *code, char prefill_name[256], char prefill_email[256]);
int vault_invite_update_name(vault_state *st, const char *code, const char *name);
int vault_invite_consume_locked(vault_state *st, const char *code, char prefill_name[256]);
int vault_invite_handle_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp);

#endif
