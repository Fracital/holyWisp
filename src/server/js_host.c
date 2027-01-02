/*
 * server/js_host.c - C11 implementation of hw_js_host_v1:
 *   - SSRF-hardened HTTP + HTTPS/TLS fetch (powers JS fetch() and XMLHttpRequest)
 *   - Shared Redis pool (get/set/del/publish/subscribe/unsubscribe)
 *   - Role-isolated named Postgres pools + pinned transaction handles (SAVEPOINT/advisory locks/BIGINT as JSON strings)
 *   - Native C11 crypto (CSPRNG, SHA-256/512, HMAC-SHA1/256/512, AES-256-GCM, timing-safe equal)
 *   - Same-address-space KrunkNative RPC dispatch (hw_krunk_host_register / krunk_call)
 */
#include "js_host.h"

#include "app_pools.h"

#include "holywisp/base64.h"
#include "holywisp/net.h"
#include "holywisp/sha1.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/stat.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

#define HW_KRUNK_MAX_RPC      32
#define HW_JS_MAX_PG_ROLES    16
#define HW_JS_MAX_PG_TX       64
#define HW_JS_MAX_WS_CLIENTS  32
#define HW_JS_MAX_ENV         128
#define HW_JS_MAX_SERVER_WS   512
#define HW_JS_FETCH_MAX_BODY  (4u * 1024u * 1024u)
#define HW_JS_FETCH_DEF_TMO_M 15000u

typedef struct js_ws_client {
	uint64_t id;
	int fd;
#ifdef HW_HAVE_OPENSSL
	SSL_CTX *sctx;
	SSL *ssl;
#endif
	pthread_mutex_t io_mu;
	pthread_t thr;
	int thr_started;
	_Atomic int closing;
	_Atomic int refs;
	void (*on_msg)(uint64_t ws_id, int is_binary, const uint8_t *data, size_t len, void *ud);
	void *ud;
} js_ws_client;

typedef struct krunk_rpc_slot {
	char prefix[64];
	hw_krunk_host_fn fn;
	void *ud;
	size_t refs;
} krunk_rpc_slot;

typedef struct pg_role_slot {
	char role[64];
	hw_app_pg_pool *pool;
	int owns_pool;
} pg_role_slot;

typedef struct js_env_slot {
	char *key;
	char *val;
} js_env_slot;

typedef struct js_server_ws_slot {
	int active;
	uint64_t conn_id;
	hw_js_server_ws_send_fn send_fn;
	hw_js_server_ws_close_fn close_fn;
	void *conn_ud;
} js_server_ws_slot;

typedef struct pg_tx_slot {
	uint64_t id;
	int active;
	char role[64];
	hw_app_pg_pool *pool;
	void *conn;
} pg_tx_slot;

static pthread_mutex_t g_krunk_mu = PTHREAD_MUTEX_INITIALIZER;
static krunk_rpc_slot g_krunk_slots[HW_KRUNK_MAX_RPC];
static size_t g_krunk_count = 0;
static _Atomic uint64_t g_redis_site_seq = 0;

struct hw_js_host_ctx {
	pthread_mutex_t mu;
	hw_app_redis *redis;
	char redis_prefix[64]; // mandatory per-site Redis key/channel prefix
	hw_app_pg_pool *pg;
	pg_role_slot pg_roles[HW_JS_MAX_PG_ROLES];
	size_t pg_role_count;
	char allowed_pg_role[64]; // empty = deny all PG (fail-closed); "*" = allow all; else pinned role
	pg_tx_slot txs[HW_JS_MAX_PG_TX];
	uint64_t next_tx_id;
	js_ws_client *ws_clients[HW_JS_MAX_WS_CLIENTS];
	uint64_t next_ws_id;
	js_env_slot envs[HW_JS_MAX_ENV];
	size_t env_count;
	js_server_ws_slot server_ws[HW_JS_MAX_SERVER_WS];
	int allow_loopback_fetch;
	hw_js_host_v1 vtable;
};

// ---- Same-address-space KrunkNative RPC registry ----------------------------------------------

int hw_krunk_host_register(const char *op_prefix, hw_krunk_host_fn fn, void *ud) {
	if (!op_prefix || !*op_prefix || !fn) return -1;
	pthread_mutex_lock(&g_krunk_mu);
	// Update an existing prefix slot in place so repeated site loads or reloads do not exhaust HW_KRUNK_MAX_RPC.
	// Refcount identical handlers so a SIGHUP reload (new init before old destroy) keeps the live slot registered.
	for (size_t i = 0; i < g_krunk_count; i++) {
		if (strcmp(g_krunk_slots[i].prefix, op_prefix) == 0) {
			if (g_krunk_slots[i].fn == fn) {
				g_krunk_slots[i].refs++;
			} else {
				g_krunk_slots[i].fn = fn;
				g_krunk_slots[i].refs = 1;
			}
			g_krunk_slots[i].ud = ud;
			pthread_mutex_unlock(&g_krunk_mu);
			return 0;
		}
	}
	if (g_krunk_count >= HW_KRUNK_MAX_RPC) {
		pthread_mutex_unlock(&g_krunk_mu);
		return -1;
	}
	krunk_rpc_slot *sl = &g_krunk_slots[g_krunk_count++];
	snprintf(sl->prefix, sizeof(sl->prefix), "%s", op_prefix);
	sl->fn = fn;
	sl->ud = ud;
	sl->refs = 1;
	pthread_mutex_unlock(&g_krunk_mu);
	return 0;
}

int hw_krunk_host_unregister(const char *op_prefix, hw_krunk_host_fn fn) {
	if (!op_prefix || !fn) return 0;
	pthread_mutex_lock(&g_krunk_mu);
	for (size_t i = 0; i < g_krunk_count; i++) {
		if (g_krunk_slots[i].fn == fn && strcmp(g_krunk_slots[i].prefix, op_prefix) == 0) {
			if (g_krunk_slots[i].refs > 1) {
				g_krunk_slots[i].refs--;
				pthread_mutex_unlock(&g_krunk_mu);
				return 1;
			}
			g_krunk_slots[i] = g_krunk_slots[g_krunk_count - 1];
			g_krunk_count--;
			pthread_mutex_unlock(&g_krunk_mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&g_krunk_mu);
	return 0;
}

int hw_krunk_host_call(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                       size_t *out_len, char *err, size_t err_cap) {
	if (!op || !*op) {
		if (err && err_cap) snprintf(err, err_cap, "empty krunk op");
		return -1;
	}
	hw_krunk_host_fn matched = NULL;
	void *ud = NULL;
	size_t best_len = 0;

	pthread_mutex_lock(&g_krunk_mu);
	for (size_t i = 0; i < g_krunk_count; i++) {
		const char *p = g_krunk_slots[i].prefix;
		if (strcmp(p, "*") == 0) {
			if (!matched) {
				matched = g_krunk_slots[i].fn;
				ud = g_krunk_slots[i].ud;
			}
			continue;
		}
		size_t plen = strlen(p);
		if (strncmp(op, p, plen) == 0 && plen >= best_len) {
			matched = g_krunk_slots[i].fn;
			ud = g_krunk_slots[i].ud;
			best_len = plen;
		}
	}
	pthread_mutex_unlock(&g_krunk_mu);

	if (!matched) {
		if (err && err_cap) snprintf(err, err_cap, "no in-process KrunkNative handler for '%s'", op);
		return -1;
	}
	return matched(op, arg, arg_len, out, out_cap, out_len, err, err_cap, ud);
}

static int host_krunk_call(void *host_ctx, const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out,
                           size_t out_cap, size_t *out_len, char *err, size_t err_cap) {
	(void)host_ctx;
	return hw_krunk_host_call(op, arg, arg_len, out, out_cap, out_len, err, err_cap);
}

// ---- Native C11 crypto primitives -------------------------------------------------------------

static int host_crypto_random(void *buf, size_t len) {
	if (!buf && len > 0) return -1;
	if (len == 0) return 0;
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	uint8_t *p = (uint8_t *)buf;
	size_t rem = len;
	while (rem > 0) {
		ssize_t r = read(fd, p, rem);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) {
			close(fd);
			return -1;
		}
		p += (size_t)r;
		rem -= (size_t)r;
	}
	close(fd);
	return 0;
}

static void host_crypto_sha256(const void *in, size_t len, uint8_t out32[32]) {
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	if (in && len > 0) hw_sha256_update(&ctx, in, len);
	hw_sha256_final(&ctx, out32);
}

static void host_crypto_hmac_sha256(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out32[32]) {
	uint8_t kblk[64];
	memset(kblk, 0, sizeof(kblk));
	if (key && klen > 64) {
		host_crypto_sha256(key, klen, kblk);
	} else if (key && klen > 0) {
		memcpy(kblk, key, klen);
	}
	uint8_t ipad[64], opad[64];
	for (size_t i = 0; i < 64; i++) {
		ipad[i] = kblk[i] ^ 0x36u;
		opad[i] = kblk[i] ^ 0x5cu;
	}
	uint8_t inner[32];
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	hw_sha256_update(&ctx, ipad, 64);
	if (msg && mlen > 0) hw_sha256_update(&ctx, msg, mlen);
	hw_sha256_final(&ctx, inner);

	hw_sha256_init(&ctx);
	hw_sha256_update(&ctx, opad, 64);
	hw_sha256_update(&ctx, inner, 32);
	hw_sha256_final(&ctx, out32);
}

static void host_crypto_hmac_sha1(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out20[20]) {
	uint8_t kblk[64];
	memset(kblk, 0, sizeof(kblk));
	if (key && klen > 64) {
		hw_sha1(key, klen, kblk);
	} else if (key && klen > 0) {
		memcpy(kblk, key, klen);
	}
	uint8_t ipad[64], opad[64];
	for (size_t i = 0; i < 64; i++) {
		ipad[i] = kblk[i] ^ 0x36u;
		opad[i] = kblk[i] ^ 0x5cu;
	}
	uint8_t *ibuf = malloc(64 + mlen);
	if (!ibuf) {
		memset(out20, 0, 20);
		return;
	}
	memcpy(ibuf, ipad, 64);
	if (msg && mlen > 0) memcpy(ibuf + 64, msg, mlen);
	uint8_t inner[20];
	hw_sha1(ibuf, 64 + mlen, inner);
	free(ibuf);

	uint8_t obuf[84];
	memcpy(obuf, opad, 64);
	memcpy(obuf + 64, inner, 20);
	hw_sha1(obuf, sizeof(obuf), out20);
}

static int host_crypto_sha512(const void *in, size_t len, uint8_t out64[64]) {
#ifdef HW_HAVE_OPENSSL
	unsigned int olen = 0;
	if (EVP_Digest(in ? in : "", len, out64, &olen, EVP_sha512(), NULL) != 1 || olen != 64) return -1;
	return 0;
#else
	(void)in;
	(void)len;
	(void)out64;
	return -1;
#endif
}

static int host_crypto_hmac_sha512(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out64[64]) {
#ifdef HW_HAVE_OPENSSL
	unsigned int olen = 0;
	if (!HMAC(EVP_sha512(), key ? key : "", (int)klen, (const unsigned char *)(msg ? msg : ""), mlen, out64, &olen) ||
	    olen != 64) {
		return -1;
	}
	return 0;
#else
	(void)key;
	(void)klen;
	(void)msg;
	(void)mlen;
	(void)out64;
	return -1;
#endif
}

static int host_crypto_aes_256_gcm_encrypt(const uint8_t key32[32], const uint8_t iv12[12], const uint8_t *aad,
                                           size_t aad_len, const uint8_t *pt, size_t pt_len, uint8_t *ct_out,
                                           uint8_t tag16_out[16]) {
#ifdef HW_HAVE_OPENSSL
	if (!key32 || !iv12 || !tag16_out || (pt_len > 0 && (!pt || !ct_out)) || (aad_len > 0 && !aad)) return -1;
	if (aad_len > (size_t)INT_MAX || pt_len > (size_t)INT_MAX) return -1;
	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) return -1;
	int ok = 0, aad_out = 0, out_len = 0, fin_len = 0;
	uint8_t dummy_blk[16];
	uint8_t *dst = (ct_out && pt_len > 0) ? ct_out : dummy_blk;
	if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
	    EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) == 1 &&
	    EVP_EncryptInit_ex(ctx, NULL, NULL, key32, iv12) == 1) {
		ok = 1;
		if (aad && aad_len > 0 && EVP_EncryptUpdate(ctx, NULL, &aad_out, aad, (int)aad_len) != 1) ok = 0;
		if (ok && pt && pt_len > 0 && EVP_EncryptUpdate(ctx, dst, &out_len, pt, (int)pt_len) != 1) ok = 0;
		if (ok && EVP_EncryptFinal_ex(ctx, (pt_len > 0 ? dst + out_len : dummy_blk), &fin_len) != 1) ok = 0;
		if (ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag16_out) != 1) ok = 0;
	}
	EVP_CIPHER_CTX_free(ctx);
	return ok ? 0 : -1;
#else
	(void)key32;
	(void)iv12;
	(void)aad;
	(void)aad_len;
	(void)pt;
	(void)pt_len;
	(void)ct_out;
	(void)tag16_out;
	return -1;
#endif
}

static int host_crypto_aes_256_gcm_decrypt(const uint8_t key32[32], const uint8_t iv12[12], const uint8_t *aad,
                                           size_t aad_len, const uint8_t *ct, size_t ct_len, const uint8_t tag16[16],
                                           uint8_t *pt_out) {
#ifdef HW_HAVE_OPENSSL
	if (!key32 || !iv12 || !tag16 || (ct_len > 0 && (!ct || !pt_out)) || (aad_len > 0 && !aad)) return -1;
	if (aad_len > (size_t)INT_MAX || ct_len > (size_t)INT_MAX) return -1;
	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) return -1;
	int ok = 0, aad_out = 0, out_len = 0, fin_len = 0;
	uint8_t tag_copy[16];
	uint8_t dummy_blk[16];
	uint8_t *dst = (pt_out && ct_len > 0) ? pt_out : dummy_blk;
	memcpy(tag_copy, tag16, 16);
	if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
	    EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) == 1 &&
	    EVP_DecryptInit_ex(ctx, NULL, NULL, key32, iv12) == 1) {
		ok = 1;
		if (aad && aad_len > 0 && EVP_DecryptUpdate(ctx, NULL, &aad_out, aad, (int)aad_len) != 1) ok = 0;
		if (ok && ct && ct_len > 0 && EVP_DecryptUpdate(ctx, dst, &out_len, ct, (int)ct_len) != 1) ok = 0;
		if (ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag_copy) != 1) ok = 0;
		if (ok && EVP_DecryptFinal_ex(ctx, (ct_len > 0 ? dst + out_len : dummy_blk), &fin_len) != 1) ok = 0;
	}
	EVP_CIPHER_CTX_free(ctx);
	return ok ? 0 : -1;
#else
	(void)key32;
	(void)iv12;
	(void)aad;
	(void)aad_len;
	(void)ct;
	(void)ct_len;
	(void)tag16;
	(void)pt_out;
	return -1;
#endif
}

static int host_crypto_timing_safe_equal(const void *a, const void *b, size_t len) {
	if (!a || !b) return 0;
	const volatile uint8_t *pa = (const volatile uint8_t *)a;
	const volatile uint8_t *pb = (const volatile uint8_t *)b;
	uint8_t diff = 0;
	for (size_t i = 0; i < len; i++) diff |= (uint8_t)(pa[i] ^ pb[i]);
	return diff == 0;
}

typedef int (*argon2id_hash_encoded_fn)(uint32_t t_cost, uint32_t m_cost, uint32_t parallelism, const void *pwd,
                                        size_t pwdlen, const void *salt, size_t saltlen, size_t hashlen, char *encoded,
                                        size_t encodedlen);
typedef int (*argon2id_verify_fn)(const char *encoded, const void *pwd, size_t pwdlen);

static pthread_once_t g_argon2_once = PTHREAD_ONCE_INIT;
static argon2id_hash_encoded_fn g_argon2_hash = NULL;
static argon2id_verify_fn g_argon2_verify = NULL;

static void init_argon2_dl(void) {
	void *h = dlopen("libargon2.so.1", RTLD_LAZY | RTLD_LOCAL);
	if (!h) h = dlopen("libargon2.so", RTLD_LAZY | RTLD_LOCAL);
	if (!h) return;
	*(void **)&g_argon2_hash = dlsym(h, "argon2id_hash_encoded");
	*(void **)&g_argon2_verify = dlsym(h, "argon2id_verify");
}

static int host_crypto_argon2_hash(const char *password, size_t pw_len, uint32_t t_cost, uint32_t m_cost_kib,
                                   uint32_t parallelism, char *encoded_out, size_t encoded_cap) {
	pthread_once(&g_argon2_once, init_argon2_dl);
	if (!g_argon2_hash || !password || !encoded_out || encoded_cap < 64) return -1;
	uint8_t salt[16];
	if (host_crypto_random(salt, sizeof(salt)) != 0) return -1;
	if (t_cost == 0) t_cost = 3;
	if (m_cost_kib == 0) m_cost_kib = 65536;
	if (parallelism == 0) parallelism = 1;
	return g_argon2_hash(t_cost, m_cost_kib, parallelism, password, pw_len, salt, sizeof(salt), 32, encoded_out,
	                     encoded_cap) == 0
	           ? 0
	           : -1;
}

static int host_crypto_argon2_verify(const char *encoded, const char *password, size_t pw_len) {
	pthread_once(&g_argon2_once, init_argon2_dl);
	if (!g_argon2_verify || !encoded || !password) return 0;
	return g_argon2_verify(encoded, password, pw_len) == 0 ? 1 : 0;
}

// ---- Shared Redis bridge ----------------------------------------------------------------------

static int redis_cmd_eq_ci(const char *cmd, size_t cmd_len, const char *name) {
	size_t nlen = strlen(name);
	if (cmd_len != nlen) return 0;
	for (size_t i = 0; i < nlen; i++) {
		if (toupper((unsigned char)cmd[i]) != (unsigned char)name[i]) return 0;
	}
	return 1;
}

static int redis_cmd_is_single_key(const char *cmd, size_t cmd_len) {
	static const char *const cmds[] = {
	    "GET",      "SET",      "DEL",      "GETDEL",   "EXISTS",   "INCR",     "DECR",     "INCRBY",
	    "DECRBY",   "EXPIRE",   "PEXPIRE",  "TTL",      "PTTL",     "PERSIST",  "TYPE",     "APPEND",
	    "STRLEN",   "HGET",     "HSET",     "HDEL",     "HGETALL",  "HINCRBY",  "HEXISTS",  "HLEN",
	    "LPUSH",    "RPUSH",    "LPOP",     "RPOP",     "LRANGE",   "LLEN",     "SADD",     "SREM",
	    "SMEMBERS", "SISMEMBER","SCARD",    "ZADD",     "ZREM",     "ZRANGE",   "ZCARD",    "ZSCORE",
	    "PUBLISH",
	};
	for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
		if (redis_cmd_eq_ci(cmd, cmd_len, cmds[i])) return 1;
	}
	return 0;
}

static int redis_cmd_is_all_keys(const char *cmd, size_t cmd_len) {
	return redis_cmd_eq_ci(cmd, cmd_len, "MGET") || redis_cmd_eq_ci(cmd, cmd_len, "UNLINK");
}

static int redis_cmd_is_mset(const char *cmd, size_t cmd_len) {
	return redis_cmd_eq_ci(cmd, cmd_len, "MSET");
}

void hw_js_host_sanitize_slug(const char *slug, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return;
	size_t o = 0;
	if (slug) {
		for (size_t i = 0; slug[i] && o + 1 < out_cap && o < 48; i++) {
			unsigned char ch = (unsigned char)slug[i];
			if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' ||
			    ch == '_' || ch == '-') {
				out[o++] = (char)ch;
			} else {
				out[o++] = '_';
			}
		}
	}
	if (o == 0 && out_cap > 7) {
		memcpy(out, "default", 8);
		return;
	}
	out[o] = '\0';
}

void hw_js_host_set_redis_prefix(hw_js_host_ctx *ctx, const char *site_slug) {
	if (!ctx) return;
	// hw_js_host_sanitize_slug caps output at 48 bytes; "hw:site:" + 48 + ":" + NUL = 58 <= 64.
	char clean[49];
	hw_js_host_sanitize_slug(site_slug, clean, sizeof(clean));
	pthread_mutex_lock(&ctx->mu);
	snprintf(ctx->redis_prefix, sizeof(ctx->redis_prefix), "hw:site:%s:", clean);
	pthread_mutex_unlock(&ctx->mu);
}

static char *redis_prefix_key(const hw_js_host_ctx *c, const char *key, char *stack_buf, size_t stack_cap,
                              int *heap_out) {
	if (heap_out) *heap_out = 0;
	if (!c || !c->redis_prefix[0] || !key || !key[0]) return NULL;
	size_t plen = strlen(c->redis_prefix);
	size_t klen = strlen(key);
	if (klen > SIZE_MAX - plen - 1) return NULL;
	size_t need = plen + klen + 1;
	char *out = stack_buf;
	if (need > stack_cap) {
		out = malloc(need);
		if (!out) return NULL;
		if (heap_out) *heap_out = 1;
	}
	memcpy(out, c->redis_prefix, plen);
	memcpy(out + plen, key, klen);
	out[plen + klen] = '\0';
	return out;
}

static int host_redis_get(void *host_ctx, const char *key, char **val_out, size_t *len_out) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->get) return -1;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	int rc = c->redis->ops->get(c->redis->impl, pkey, val_out, len_out);
	if (heap) free(pkey);
	return rc;
}

static int host_redis_set(void *host_ctx, const char *key, const void *val, size_t len, uint64_t ttl_ms) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->set) return -1;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	int rc = c->redis->ops->set(c->redis->impl, pkey, val, len, ttl_ms);
	if (heap) free(pkey);
	return rc;
}

static int host_redis_del(void *host_ctx, const char *key) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->del) return -1;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	int rc = c->redis->ops->del(c->redis->impl, pkey);
	if (heap) free(pkey);
	return rc;
}

static int host_redis_publish(void *host_ctx, const char *channel, const void *msg, size_t len) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->publish) return -1;
	char cbuf[256];
	int heap = 0;
	char *pchan = redis_prefix_key(c, channel, cbuf, sizeof(cbuf), &heap);
	if (!pchan) return -1;
	int rc = c->redis->ops->publish(c->redis->impl, pchan, msg, len);
	if (heap) free(pchan);
	return rc;
}

static int host_redis_subscribe(void *host_ctx, const char *channel,
                                void (*cb)(const char *channel, const char *msg, size_t msg_len, void *ud), void *ud,
                                void **sub_out) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->subscribe) return -1;
	char cbuf[256];
	int heap = 0;
	char *pchan = redis_prefix_key(c, channel, cbuf, sizeof(cbuf), &heap);
	if (!pchan) return -1;
	int rc = c->redis->ops->subscribe(c->redis->impl, pchan, cb, ud, sub_out);
	if (heap) free(pchan);
	return rc;
}

static void host_redis_unsubscribe(void *host_ctx, void *sub) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->unsubscribe) return;
	c->redis->ops->unsubscribe(c->redis->impl, sub);
}

static int host_redis_cmd_json_raw(hw_js_host_ctx *c, int argc, const char *const *argv, const size_t *lens,
                                   char *out_json, size_t out_cap, size_t *out_len) {
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->cmd_json) return -1;
	if (argc <= 0 || !argv || !argv[0]) return -1;
	return c->redis->ops->cmd_json(c->redis->impl, argc, argv, lens, out_json, out_cap, out_len);
}

static int host_redis_cmd_json(void *host_ctx, int argc, const char *const *argv, const size_t *lens, char *out_json,
                               size_t out_cap, size_t *out_len) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !c->redis || !c->redis->ops || !c->redis->ops->cmd_json) return -1;
	if (argc <= 0 || argc > 256 || !argv || !argv[0]) return -1;
	size_t cmd_len = lens ? lens[0] : strlen(argv[0]);
	if (cmd_len == 0) return -1;

	// Keyless safe command.
	if (redis_cmd_eq_ci(argv[0], cmd_len, "PING")) {
		return host_redis_cmd_json_raw(c, argc, argv, lens, out_json, out_cap, out_len);
	}

	int mode = 0; // 1 = single key argv[1], 2 = all argv[1..], 3 = odd indices (MSET)
	if (redis_cmd_is_single_key(argv[0], cmd_len)) {
		if (argc < 2 || !argv[1]) return -1;
		mode = 1;
	} else if (redis_cmd_is_all_keys(argv[0], cmd_len)) {
		if (argc < 2) return -1;
		mode = 2;
	} else if (redis_cmd_is_mset(argv[0], cmd_len)) {
		if (argc < 3 || ((argc - 1) % 2) != 0) return -1;
		mode = 3;
	} else {
		// Fail-closed: reject non-allowlisted commands (EVAL, EVALSHA, KEYS, SCAN, FLUSH*, CONFIG, SCRIPT, ACL, ...).
		return -1;
	}

	const char *rewritten_argv[256];
	size_t rewritten_lens[256];
	char *owned[256];
	memset(owned, 0, sizeof(owned));
	rewritten_argv[0] = argv[0];
	rewritten_lens[0] = cmd_len;
	for (int i = 1; i < argc; i++) {
		int is_key = (mode == 1 && i == 1) || (mode == 2) || (mode == 3 && (i % 2) == 1);
		size_t alen = lens ? lens[i] : (argv[i] ? strlen(argv[i]) : 0);
		if (is_key) {
			if (!argv[i] || alen == 0) {
				for (int j = 1; j < i; j++) free(owned[j]);
				return -1;
			}
			char *kcopy = malloc(alen + 1);
			if (!kcopy) {
				for (int j = 1; j < i; j++) free(owned[j]);
				return -1;
			}
			memcpy(kcopy, argv[i], alen);
			kcopy[alen] = '\0';
			int heap = 1;
			char *pkey = redis_prefix_key(c, kcopy, NULL, 0, &heap);
			free(kcopy);
			if (!pkey) {
				for (int j = 1; j < i; j++) free(owned[j]);
				return -1;
			}
			owned[i] = pkey;
			rewritten_argv[i] = pkey;
			rewritten_lens[i] = strlen(pkey);
		} else {
			rewritten_argv[i] = argv[i] ? argv[i] : "";
			rewritten_lens[i] = alen;
		}
	}
	int rc = host_redis_cmd_json_raw(c, argc, rewritten_argv, rewritten_lens, out_json, out_cap, out_len);
	for (int i = 1; i < argc; i++) free(owned[i]);
	return rc;
}

static int host_redis_eval(void *host_ctx, const char *script, int nkeys, const char *const *keys, int nargs,
                           const char *const *args, char *out_json, size_t out_cap, size_t *out_len) {
	(void)host_ctx;
	(void)script;
	(void)nkeys;
	(void)keys;
	(void)nargs;
	(void)args;
	(void)out_json;
	(void)out_cap;
	(void)out_len;
	// Hard-deny EVAL on shared Redis isolates so Lua scripts cannot bypass key prefixing.
	return -1;
}

static int host_redis_getdel(void *host_ctx, const char *key, char *out_json, size_t out_cap, size_t *out_len) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	const char *argv[2] = {"GETDEL", pkey};
	int rc = host_redis_cmd_json_raw(c, 2, argv, NULL, out_json, out_cap, out_len);
	if (heap) free(pkey);
	return rc;
}

static int host_redis_set_nx(void *host_ctx, const char *key, const void *val, size_t len, uint64_t ttl_ms) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!key || (!val && len > 0)) return -1;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	const char *argv[6];
	size_t lens[6];
	char px_buf[32];
	int argc = 0;
	argv[argc] = "SET";
	lens[argc++] = 3;
	argv[argc] = pkey;
	lens[argc++] = strlen(pkey);
	argv[argc] = val ? (const char *)val : "";
	lens[argc++] = len;
	argv[argc] = "NX";
	lens[argc++] = 2;
	if (ttl_ms > 0) {
		int pn = snprintf(px_buf, sizeof(px_buf), "%llu", (unsigned long long)ttl_ms);
		argv[argc] = "PX";
		lens[argc++] = 2;
		argv[argc] = px_buf;
		lens[argc++] = (size_t)pn;
	}
	char out[64] = "";
	int rc = host_redis_cmd_json_raw(c, argc, argv, lens, out, sizeof(out), NULL);
	if (heap) free(pkey);
	if (rc != 0) return -1;
	return (strcmp(out, "\"OK\"") == 0) ? 1 : 0;
}

static int host_redis_mget(void *host_ctx, int nkeys, const char *const *keys, char *out_json, size_t out_cap,
                           size_t *out_len) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || nkeys <= 0 || nkeys > 128 || !keys) return -1;
	const char *argv[130];
	char *owned[128];
	memset(owned, 0, sizeof(owned));
	argv[0] = "MGET";
	for (int i = 0; i < nkeys; i++) {
		int heap = 1;
		char *pkey = redis_prefix_key(c, keys[i], NULL, 0, &heap);
		if (!pkey) {
			for (int j = 0; j < i; j++) free(owned[j]);
			return -1;
		}
		owned[i] = pkey;
		argv[i + 1] = pkey;
	}
	int rc = host_redis_cmd_json_raw(c, nkeys + 1, argv, NULL, out_json, out_cap, out_len);
	for (int i = 0; i < nkeys; i++) free(owned[i]);
	return rc;
}

static int host_redis_scan(void *host_ctx, const char *cursor, const char *pattern, int count, char *out_json,
                           size_t out_cap, size_t *out_len) {
	(void)host_ctx;
	(void)cursor;
	(void)pattern;
	(void)count;
	(void)out_json;
	(void)out_cap;
	(void)out_len;
	// Hard-deny SCAN on shared Redis isolates to prevent cross-tenant key enumeration.
	return -1;
}

static int host_redis_incr(void *host_ctx, const char *key, int64_t *val_out) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	const char *argv[2] = {"INCR", pkey};
	char out[64] = "";
	int rc = host_redis_cmd_json(host_ctx, 2, argv, NULL, out, sizeof(out), NULL);
	if (heap) free(pkey);
	if (rc != 0) return -1;
	if (val_out) *val_out = (int64_t)strtoll(out, NULL, 10);
	return 0;
}

static int host_redis_expire(void *host_ctx, const char *key, uint64_t ttl_s) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	char tbuf[32];
	snprintf(tbuf, sizeof(tbuf), "%llu", (unsigned long long)ttl_s);
	const char *argv[3] = {"EXPIRE", pkey, tbuf};
	char out[32] = "";
	int rc = host_redis_cmd_json(host_ctx, 3, argv, NULL, out, sizeof(out), NULL);
	if (heap) free(pkey);
	return rc;
}

static int host_redis_ttl(void *host_ctx, const char *key, int64_t *ttl_out) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	char kbuf[256];
	int heap = 0;
	char *pkey = redis_prefix_key(c, key, kbuf, sizeof(kbuf), &heap);
	if (!pkey) return -1;
	const char *argv[2] = {"TTL", pkey};
	char out[64] = "";
	int rc = host_redis_cmd_json(host_ctx, 2, argv, NULL, out, sizeof(out), NULL);
	if (heap) free(pkey);
	if (rc != 0) return -1;
	if (ttl_out) *ttl_out = (int64_t)strtoll(out, NULL, 10);
	return 0;
}

// ---- Role-isolated Postgres pools + pinned transaction handles --------------------------------

static int append_json_str(char *dst, size_t *pos_io, size_t cap, const char *s) {
	size_t pos = *pos_io;
	if (pos + 2 >= cap) return -1;
	dst[pos++] = '"';
	for (const char *p = s; *p; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch == '"' || ch == '\\') {
			if (pos + 3 >= cap) return -1;
			dst[pos++] = '\\';
			dst[pos++] = (char)ch;
		} else if (ch == '\n') {
			if (pos + 3 >= cap) return -1;
			dst[pos++] = '\\';
			dst[pos++] = 'n';
		} else if (ch == '\r') {
			if (pos + 3 >= cap) return -1;
			dst[pos++] = '\\';
			dst[pos++] = 'r';
		} else if (ch == '\t') {
			if (pos + 3 >= cap) return -1;
			dst[pos++] = '\\';
			dst[pos++] = 't';
		} else if (ch < 0x20) {
			if (pos + 7 >= cap) return -1;
			static const char hex[] = "0123456789abcdef";
			dst[pos++] = '\\';
			dst[pos++] = 'u';
			dst[pos++] = '0';
			dst[pos++] = '0';
			dst[pos++] = hex[(ch >> 4) & 0x0fu];
			dst[pos++] = hex[ch & 0x0fu];
		} else {
			if (pos + 2 >= cap) return -1;
			dst[pos++] = (char)ch;
		}
	}
	if (pos + 1 >= cap) return -1;
	dst[pos++] = '"';
	*pos_io = pos;
	return 0;
}

static void free_pg_result(hw_app_pg_result *res) {
	if (!res || !res->rows) return;
	for (size_t r = 0; r < res->row_count; r++) {
		if (res->rows[r].cols) {
			for (size_t col = 0; col < res->rows[r].col_count; col++) free(res->rows[r].cols[col]);
			free(res->rows[r].cols);
		}
	}
	free(res->rows);
	res->rows = NULL;
	res->row_count = 0;
}

static hw_app_pg_pool *resolve_pg_pool(hw_js_host_ctx *c, const char *role, int use_allowed_default, char *err,
                                       size_t err_cap) {
	if (!c) return NULL;
	char eff_role[64] = "";
	pthread_mutex_lock(&c->mu);
	// Fail-closed: empty allowed_pg_role denies all PG access unless explicitly set to "*" or a role.
	if (!c->allowed_pg_role[0]) {
		pthread_mutex_unlock(&c->mu);
		if (err && err_cap) snprintf(err, err_cap, "DB access denied: allowed_pg_role is not configured");
		return NULL;
	}
	int allow_all = (strcmp(c->allowed_pg_role, "*") == 0);
	if (use_allowed_default && (!role || !role[0]) && !allow_all) {
		snprintf(eff_role, sizeof(eff_role), "%s", c->allowed_pg_role);
	} else if (role && role[0]) {
		snprintf(eff_role, sizeof(eff_role), "%s", role);
	}
	// Hard role isolation: when allowed_pg_role is pinned (not "*"), reject any other role.
	if (!allow_all) {
		if (!eff_role[0] || strcmp(eff_role, c->allowed_pg_role) != 0) {
			pthread_mutex_unlock(&c->mu);
			if (err && err_cap)
				snprintf(err, err_cap, "DB role '%s' denied for isolate", eff_role[0] ? eff_role : "(default)");
			return NULL;
		}
	}
	hw_app_pg_pool *pool = NULL;
	if (eff_role[0]) {
		for (size_t i = 0; i < c->pg_role_count; i++) {
			if (strcmp(c->pg_roles[i].role, eff_role) == 0) {
				pool = c->pg_roles[i].pool;
				break;
			}
		}
	} else {
		pool = c->pg;
	}
	pthread_mutex_unlock(&c->mu);
	if (!pool || !pool->ops || !pool->ops->exec_params) {
		if (err && err_cap)
			snprintf(err, err_cap, "no postgres pool for role '%s'", eff_role[0] ? eff_role : "default");
		return NULL;
	}
	return pool;
}

static int exec_pg_conn_json(hw_app_pg_pool *pool, void *conn, const char *sql, int nparams, const char *const *params,
                             char *out_json, size_t out_cap, size_t *out_len, char *err, size_t err_cap) {
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int rc;
	if (conn && pool->ops->exec_params_conn) {
		rc = pool->ops->exec_params_conn(pool->impl, conn, sql, nparams, params, &res);
	} else {
		rc = pool->ops->exec_params(pool->impl, sql, nparams, params, &res);
	}
	if (rc != 0) {
		if (err && err_cap) snprintf(err, err_cap, "%s", res.err[0] ? res.err : "postgres query failed");
		free_pg_result(&res);
		return -1;
	}
	if (!out_json || out_cap < 3) {
		free_pg_result(&res);
		if (err && err_cap) snprintf(err, err_cap, "postgres JSON output buffer too small");
		return -1;
	}
	size_t pos = 0;
	out_json[pos++] = '[';
	for (size_t r = 0; r < res.row_count; r++) {
		if (r > 0) {
			if (pos + 2 >= out_cap) goto trunc;
			out_json[pos++] = ',';
		}
		if (pos + 2 >= out_cap) goto trunc;
		out_json[pos++] = '[';
		for (size_t col = 0; col < res.rows[r].col_count; col++) {
			if (col > 0) {
				if (pos + 2 >= out_cap) goto trunc;
				out_json[pos++] = ',';
			}
			const char *v = res.rows[r].cols[col];
			if (!v) {
				if (pos + 5 >= out_cap) goto trunc;
				memcpy(out_json + pos, "null", 4);
				pos += 4;
			} else {
				// Always serialize values (including 64-bit BIGINT usdMicros) as JSON strings (zero float loss).
				if (append_json_str(out_json, &pos, out_cap, v) != 0) goto trunc;
			}
		}
		if (pos + 2 >= out_cap) goto trunc;
		out_json[pos++] = ']';
	}
	if (pos + 1 >= out_cap) goto trunc;
	out_json[pos++] = ']';
	out_json[pos] = '\0';
	if (out_len) *out_len = pos;
	free_pg_result(&res);
	return 0;

trunc:
	out_json[0] = '\0';
	if (out_len) *out_len = 0;
	free_pg_result(&res);
	if (err && err_cap) snprintf(err, err_cap, "postgres JSON output buffer too small");
	return -1;
}

static int host_pg_query_json(void *host_ctx, const char *sql, int nparams, const char *const *params, char *out_json,
                              size_t out_cap, size_t *out_len, char *err, size_t err_cap) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	hw_app_pg_pool *pool = resolve_pg_pool(c, NULL, 1, err, err_cap);
	if (!pool) return -1;
	return exec_pg_conn_json(pool, NULL, sql, nparams, params, out_json, out_cap, out_len, err, err_cap);
}

static int host_pg_query_role_json(void *host_ctx, const char *role, const char *sql, int nparams,
                                   const char *const *params, char *out_json, size_t out_cap, size_t *out_len,
                                   char *err, size_t err_cap) {
	hw_app_pg_pool *pool = resolve_pg_pool((hw_js_host_ctx *)host_ctx, role, 0, err, err_cap);
	if (!pool) return -1;
	return exec_pg_conn_json(pool, NULL, sql, nparams, params, out_json, out_cap, out_len, err, err_cap);
}

static int exec_pg_conn_void(hw_app_pg_pool *pool, void *conn, const char *sql, char *err, size_t err_cap) {
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int rc;
	if (conn && pool->ops->exec_params_conn) {
		rc = pool->ops->exec_params_conn(pool->impl, conn, sql, 0, NULL, &res);
	} else {
		rc = pool->ops->exec_params(pool->impl, sql, 0, NULL, &res);
	}
	if (rc != 0) {
		if (err && err_cap) snprintf(err, err_cap, "%s", res.err[0] ? res.err : "postgres query failed");
		free_pg_result(&res);
		return -1;
	}
	free_pg_result(&res);
	return 0;
}

static int host_pg_tx_begin(void *host_ctx, const char *role, const char *isolation_level, uint64_t *tx_id_out,
                            char *err, size_t err_cap) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !tx_id_out) return -1;
	hw_app_pg_pool *pool = resolve_pg_pool(c, role, 0, err, err_cap);
	if (!pool) return -1;

	void *conn = NULL;
	if (pool->ops->acquire_conn) {
		conn = pool->ops->acquire_conn(pool->impl);
		if (!conn) {
			if (err && err_cap) snprintf(err, err_cap, "failed to acquire pinned postgres connection for tx");
			return -1;
		}
	}

	const char *begin_sql = "BEGIN";
	if (isolation_level && strcasecmp(isolation_level, "serializable") == 0) {
		begin_sql = "BEGIN ISOLATION LEVEL SERIALIZABLE";
	} else if (isolation_level && strcasecmp(isolation_level, "repeatable read") == 0) {
		begin_sql = "BEGIN ISOLATION LEVEL REPEATABLE READ";
	}
	if (exec_pg_conn_void(pool, conn, begin_sql, err, err_cap) != 0) {
		if (conn && pool->ops->release_conn) pool->ops->release_conn(pool->impl, conn);
		return -1;
	}

	pthread_mutex_lock(&c->mu);
	for (size_t i = 0; i < HW_JS_MAX_PG_TX; i++) {
		if (!c->txs[i].active) {
			uint64_t id = ++c->next_tx_id;
			c->txs[i].id = id;
			c->txs[i].active = 1;
			snprintf(c->txs[i].role, sizeof(c->txs[i].role), "%s", role ? role : "");
			c->txs[i].pool = pool;
			c->txs[i].conn = conn;
			*tx_id_out = id;
			pthread_mutex_unlock(&c->mu);
			return 0;
		}
	}
	pthread_mutex_unlock(&c->mu);
	(void)exec_pg_conn_void(pool, conn, "ROLLBACK", NULL, 0);
	if (conn && pool->ops->release_conn) pool->ops->release_conn(pool->impl, conn);
	if (err && err_cap) snprintf(err, err_cap, "max concurrent pg transactions reached");
	return -1;
}

static int host_pg_tx_query_json(void *host_ctx, uint64_t tx_id, const char *sql, int nparams,
                                 const char *const *params, char *out_json, size_t out_cap, size_t *out_len, char *err,
                                 size_t err_cap) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || tx_id == 0) return -1;
	hw_app_pg_pool *pool = NULL;
	void *conn = NULL;
	pthread_mutex_lock(&c->mu);
	for (size_t i = 0; i < HW_JS_MAX_PG_TX; i++) {
		if (c->txs[i].active && c->txs[i].id == tx_id) {
			pool = c->txs[i].pool;
			conn = c->txs[i].conn;
			break;
		}
	}
	pthread_mutex_unlock(&c->mu);
	if (!pool) {
		if (err && err_cap) snprintf(err, err_cap, "invalid or closed pg tx_id");
		return -1;
	}
	return exec_pg_conn_json(pool, conn, sql, nparams, params, out_json, out_cap, out_len, err, err_cap);
}

static int host_pg_tx_end(void *host_ctx, uint64_t tx_id, const char *end_sql, char *err, size_t err_cap) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || tx_id == 0) return -1;
	hw_app_pg_pool *pool = NULL;
	void *conn = NULL;
	pthread_mutex_lock(&c->mu);
	for (size_t i = 0; i < HW_JS_MAX_PG_TX; i++) {
		if (c->txs[i].active && c->txs[i].id == tx_id) {
			pool = c->txs[i].pool;
			conn = c->txs[i].conn;
			c->txs[i].active = 0;
			c->txs[i].pool = NULL;
			c->txs[i].conn = NULL;
			break;
		}
	}
	pthread_mutex_unlock(&c->mu);
	if (!pool) {
		if (err && err_cap) snprintf(err, err_cap, "invalid or closed pg tx_id");
		return -1;
	}
	int rc = exec_pg_conn_void(pool, conn, end_sql, err, err_cap);
	if (conn && pool->ops->release_conn) pool->ops->release_conn(pool->impl, conn);
	return rc;
}

static int host_pg_tx_commit(void *host_ctx, uint64_t tx_id, char *err, size_t err_cap) {
	return host_pg_tx_end(host_ctx, tx_id, "COMMIT", err, err_cap);
}

static int host_pg_tx_rollback(void *host_ctx, uint64_t tx_id, char *err, size_t err_cap) {
	return host_pg_tx_end(host_ctx, tx_id, "ROLLBACK", err, err_cap);
}

static int add_pg_pool_impl(hw_js_host_ctx *ctx, const char *role, hw_app_pg_pool *pool, int owns_pool) {
	if (!ctx || !role || !*role || !pool) return -1;
	pthread_mutex_lock(&ctx->mu);
	for (size_t i = 0; i < ctx->pg_role_count; i++) {
		if (strcmp(ctx->pg_roles[i].role, role) == 0) {
			if (ctx->pg_roles[i].owns_pool && ctx->pg_roles[i].pool && ctx->pg_roles[i].pool != pool) {
				hw_app_pg_pool_free(ctx->pg_roles[i].pool);
			}
			ctx->pg_roles[i].pool = pool;
			ctx->pg_roles[i].owns_pool = owns_pool;
			pthread_mutex_unlock(&ctx->mu);
			return 0;
		}
	}
	if (ctx->pg_role_count >= HW_JS_MAX_PG_ROLES) {
		pthread_mutex_unlock(&ctx->mu);
		return -1;
	}
	snprintf(ctx->pg_roles[ctx->pg_role_count].role, sizeof(ctx->pg_roles[0].role), "%s", role);
	ctx->pg_roles[ctx->pg_role_count].pool = pool;
	ctx->pg_roles[ctx->pg_role_count].owns_pool = owns_pool;
	ctx->pg_role_count++;
	pthread_mutex_unlock(&ctx->mu);
	return 0;
}

int hw_js_host_add_pg_pool(hw_js_host_ctx *ctx, const char *role, hw_app_pg_pool *pool) {
	return add_pg_pool_impl(ctx, role, pool, 0);
}

int hw_js_host_add_owned_pg_pool(hw_js_host_ctx *ctx, const char *role, hw_app_pg_pool *pool) {
	return add_pg_pool_impl(ctx, role, pool, 1);
}

void hw_js_host_set_allowed_pg_role(hw_js_host_ctx *ctx, const char *role) {
	if (!ctx) return;
	pthread_mutex_lock(&ctx->mu);
	snprintf(ctx->allowed_pg_role, sizeof(ctx->allowed_pg_role), "%s", role ? role : "");
	pthread_mutex_unlock(&ctx->mu);
}

// ---- Per-site isolated environment / secrets store -------------------------------------------

static void secure_zero(void *p, size_t n) {
	volatile unsigned char *vp = (volatile unsigned char *)p;
	while (n--) *vp++ = 0;
}

static int valid_env_key(const char *key) {
	if (!key || !key[0]) return 0;
	unsigned char c0 = (unsigned char)key[0];
	if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || c0 == '_')) return 0;
	for (size_t i = 1; key[i]; i++) {
		unsigned char c = (unsigned char)key[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return 0;
	}
	return 1;
}

int hw_js_host_set_env(hw_js_host_ctx *ctx, const char *key, const char *val) {
	if (!ctx || !valid_env_key(key) || !val) return -1;
	size_t klen = strlen(key);
	size_t vlen = strlen(val);
	if (klen > 128 || vlen > 8192) return -1;
	char *vdup = malloc(vlen + 1);
	if (!vdup) return -1;
	memcpy(vdup, val, vlen + 1);
	pthread_mutex_lock(&ctx->mu);
	for (size_t i = 0; i < ctx->env_count; i++) {
		if (strcmp(ctx->envs[i].key, key) == 0) {
			if (ctx->envs[i].val) {
				secure_zero(ctx->envs[i].val, strlen(ctx->envs[i].val));
				free(ctx->envs[i].val);
			}
			ctx->envs[i].val = vdup;
			pthread_mutex_unlock(&ctx->mu);
			return 0;
		}
	}
	if (ctx->env_count >= HW_JS_MAX_ENV) {
		pthread_mutex_unlock(&ctx->mu);
		secure_zero(vdup, vlen);
		free(vdup);
		return -1;
	}
	char *kdup = malloc(klen + 1);
	if (!kdup) {
		pthread_mutex_unlock(&ctx->mu);
		secure_zero(vdup, vlen);
		free(vdup);
		return -1;
	}
	memcpy(kdup, key, klen + 1);
	ctx->envs[ctx->env_count].key = kdup;
	ctx->envs[ctx->env_count].val = vdup;
	ctx->env_count++;
	pthread_mutex_unlock(&ctx->mu);
	return 0;
}

int hw_js_host_get_env(const hw_js_host_ctx *ctx, const char *key, char *val_out, size_t val_cap) {
	if (!ctx || !key || !key[0] || !val_out || val_cap == 0) return -1;
	hw_js_host_ctx *mc = (hw_js_host_ctx *)ctx;
	pthread_mutex_lock(&mc->mu);
	for (size_t i = 0; i < ctx->env_count; i++) {
		if (strcmp(ctx->envs[i].key, key) == 0) {
			size_t vlen = strlen(ctx->envs[i].val);
			if (vlen >= val_cap) {
				pthread_mutex_unlock(&mc->mu);
				return -1;
			}
			memcpy(val_out, ctx->envs[i].val, vlen + 1);
			pthread_mutex_unlock(&mc->mu);
			return 0;
		}
	}
	pthread_mutex_unlock(&mc->mu);
	return -1;
}

static int host_env_get(void *host_ctx, const char *key, char *val_out, size_t val_cap) {
	return hw_js_host_get_env((const hw_js_host_ctx *)host_ctx, key, val_out, val_cap);
}

int hw_js_host_load_env_file(hw_js_host_ctx *ctx, const char *path, int enforce_perms, char *err, size_t err_cap) {
	if (!ctx || !path || !path[0]) {
		if (err && err_cap) snprintf(err, err_cap, "invalid env file path");
		return -1;
	}
	struct stat st;
	if (lstat(path, &st) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot stat secrets file %s: %s", path, strerror(errno));
		return -1;
	}
	if (!S_ISREG(st.st_mode)) {
		if (err && err_cap) snprintf(err, err_cap, "secrets file %s must be a regular file (no symlinks)", path);
		return -1;
	}
	if (enforce_perms && (st.st_mode & 0007) != 0) {
		if (err && err_cap)
			snprintf(err, err_cap, "secrets file %s has world permissions (%04o); require 0640 or 0600", path,
			         (unsigned)(st.st_mode & 07777));
		return -1;
	}
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot open secrets file %s: %s", path, strerror(errno));
		return -1;
	}
	FILE *f = fdopen(fd, "r");
	if (!f) {
		close(fd);
		return -1;
	}
	char line[8400];
	while (fgets(line, sizeof(line), f)) {
		char *p = line;
		while (*p == ' ' || *p == '\t') p++;
		if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#') continue;
		if (strncmp(p, "export ", 7) == 0 || strncmp(p, "export\t", 7) == 0) {
			p += 7;
			while (*p == ' ' || *p == '\t') p++;
		}
		char *eq = strchr(p, '=');
		if (!eq) continue;
		*eq = '\0';
		char *k = p;
		size_t klen = strlen(k);
		while (klen > 0 && (k[klen - 1] == ' ' || k[klen - 1] == '\t')) k[--klen] = '\0';
		if (!valid_env_key(k)) continue;
		char *v = eq + 1;
		while (*v == ' ' || *v == '\t') v++;
		size_t vlen = strlen(v);
		while (vlen > 0 && (v[vlen - 1] == '\n' || v[vlen - 1] == '\r' || v[vlen - 1] == ' ' || v[vlen - 1] == '\t'))
			v[--vlen] = '\0';
		if (vlen >= 2 && ((v[0] == '"' && v[vlen - 1] == '"') || (v[0] == '\'' && v[vlen - 1] == '\''))) {
			v[vlen - 1] = '\0';
			v++;
		}
		(void)hw_js_host_set_env(ctx, k, v);
	}
	secure_zero(line, sizeof(line));
	fclose(f);
	return 0;
}

static int jcfg_append(char **buf, size_t *len, size_t *cap, const char *s, size_t n) {
	if (*len + n + 1 > *cap) {
		size_t ncap = *cap ? *cap * 2 : 256;
		while (ncap < *len + n + 1) ncap *= 2;
		char *nb = realloc(*buf, ncap);
		if (!nb) return -1;
		*buf = nb;
		*cap = ncap;
	}
	memcpy(*buf + *len, s, n);
	*len += n;
	(*buf)[*len] = '\0';
	return 0;
}

static int jcfg_append_esc(char **buf, size_t *len, size_t *cap, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20 || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && jcfg_append(buf, len, cap, (const char *)run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			char tmp[2] = {'\\', (char)c};
			if (jcfg_append(buf, len, cap, tmp, 2) != 0) return -1;
		} else if (c == '\n') {
			if (jcfg_append(buf, len, cap, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (jcfg_append(buf, len, cap, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (jcfg_append(buf, len, cap, "\\t", 2) != 0) return -1;
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			if (jcfg_append(buf, len, cap, esc, 6) != 0) return -1;
		}
	}
	return 0;
}

int hw_js_host_format_config_json(const hw_js_host_ctx *ctx, const char *site_name, uint32_t exec_timeout_ms,
                                  char **out_json, size_t *out_len) {
	if (!ctx || !out_json) return -1;
	char *buf = NULL;
	size_t len = 0, cap = 0;
	char hdr[128];
	int hn = snprintf(hdr, sizeof(hdr), "{\"execTimeoutMs\":%u,\"siteName\":\"", (unsigned)exec_timeout_ms);
	if (hn <= 0 || jcfg_append(&buf, &len, &cap, hdr, (size_t)hn) != 0 ||
	    jcfg_append_esc(&buf, &len, &cap, site_name ? site_name : "") != 0 ||
	    jcfg_append(&buf, &len, &cap, "\",\"env\":{", 9) != 0) {
		free(buf);
		return -1;
	}
	hw_js_host_ctx *mc = (hw_js_host_ctx *)ctx;
	pthread_mutex_lock(&mc->mu);
	for (size_t i = 0; i < ctx->env_count; i++) {
		if (i > 0 && jcfg_append(&buf, &len, &cap, ",", 1) != 0) {
			pthread_mutex_unlock(&mc->mu);
			secure_zero(buf, len);
			free(buf);
			return -1;
		}
		if (jcfg_append(&buf, &len, &cap, "\"", 1) != 0 ||
		    jcfg_append_esc(&buf, &len, &cap, ctx->envs[i].key) != 0 ||
		    jcfg_append(&buf, &len, &cap, "\":\"", 3) != 0 ||
		    jcfg_append_esc(&buf, &len, &cap, ctx->envs[i].val) != 0 ||
		    jcfg_append(&buf, &len, &cap, "\"", 1) != 0) {
			pthread_mutex_unlock(&mc->mu);
			secure_zero(buf, len);
			free(buf);
			return -1;
		}
	}
	pthread_mutex_unlock(&mc->mu);
	if (jcfg_append(&buf, &len, &cap, "}}", 2) != 0) {
		secure_zero(buf, len);
		free(buf);
		return -1;
	}
	*out_json = buf;
	if (out_len) *out_len = len;
	return 0;
}

// ---- Incoming server WebSocket registry -------------------------------------------------------

int hw_js_host_register_server_ws(hw_js_host_ctx *ctx, uint64_t conn_id, hw_js_server_ws_send_fn send_fn,
                                  hw_js_server_ws_close_fn close_fn, void *conn_ud) {
	if (!ctx || conn_id == 0 || !send_fn) return -1;
	pthread_mutex_lock(&ctx->mu);
	int free_idx = -1;
	for (int i = 0; i < HW_JS_MAX_SERVER_WS; i++) {
		if (ctx->server_ws[i].active && ctx->server_ws[i].conn_id == conn_id) {
			ctx->server_ws[i].send_fn = send_fn;
			ctx->server_ws[i].close_fn = close_fn;
			ctx->server_ws[i].conn_ud = conn_ud;
			pthread_mutex_unlock(&ctx->mu);
			return 0;
		}
		if (!ctx->server_ws[i].active && free_idx < 0) free_idx = i;
	}
	if (free_idx < 0) {
		pthread_mutex_unlock(&ctx->mu);
		return -1;
	}
	ctx->server_ws[free_idx].active = 1;
	ctx->server_ws[free_idx].conn_id = conn_id;
	ctx->server_ws[free_idx].send_fn = send_fn;
	ctx->server_ws[free_idx].close_fn = close_fn;
	ctx->server_ws[free_idx].conn_ud = conn_ud;
	pthread_mutex_unlock(&ctx->mu);
	return 0;
}

void hw_js_host_unregister_server_ws(hw_js_host_ctx *ctx, uint64_t conn_id) {
	if (!ctx || conn_id == 0) return;
	pthread_mutex_lock(&ctx->mu);
	for (int i = 0; i < HW_JS_MAX_SERVER_WS; i++) {
		if (ctx->server_ws[i].active && ctx->server_ws[i].conn_id == conn_id) {
			memset(&ctx->server_ws[i], 0, sizeof(ctx->server_ws[i]));
			break;
		}
	}
	pthread_mutex_unlock(&ctx->mu);
}

static int host_ws_server_send(void *host_ctx, uint64_t conn_id, int is_binary, const uint8_t *data, size_t len) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || conn_id == 0) return -1;
	hw_js_server_ws_send_fn fn = NULL;
	void *ud = NULL;
	pthread_mutex_lock(&c->mu);
	for (int i = 0; i < HW_JS_MAX_SERVER_WS; i++) {
		if (c->server_ws[i].active && c->server_ws[i].conn_id == conn_id) {
			fn = c->server_ws[i].send_fn;
			ud = c->server_ws[i].conn_ud;
			break;
		}
	}
	pthread_mutex_unlock(&c->mu);
	return fn ? fn(ud, is_binary, data, len) : -1;
}

static void host_ws_server_close(void *host_ctx, uint64_t conn_id, uint16_t code, const char *reason) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || conn_id == 0) return;
	hw_js_server_ws_close_fn fn = NULL;
	void *ud = NULL;
	pthread_mutex_lock(&c->mu);
	for (int i = 0; i < HW_JS_MAX_SERVER_WS; i++) {
		if (c->server_ws[i].active && c->server_ws[i].conn_id == conn_id) {
			fn = c->server_ws[i].close_fn;
			ud = c->server_ws[i].conn_ud;
			break;
		}
	}
	pthread_mutex_unlock(&c->mu);
	if (fn) fn(ud, code, reason);
}

// ---- Outbound HTTP + HTTPS/TLS fetch (powers JS fetch() & XMLHttpRequest, SSRF-hardened) ------

static int parse_fetch_url(const char *url, int *is_https_out, char *host_out, size_t host_cap, uint16_t *port_out,
                           char *path_out, size_t path_cap) {
	if (!url) return -1;
	int is_https = 0;
	const char *p = NULL;
	if (strncmp(url, "https://", 8) == 0) {
		is_https = 1;
		p = url + 8;
	} else if (strncmp(url, "http://", 7) == 0) {
		p = url + 7;
	} else {
		return -1;
	}
	const char *slash = strchr(p, '/');
	const char *hend = slash ? slash : p + strlen(p);
	const char *colon = NULL;
	for (const char *q = p; q < hend; q++) {
		if (*q == ':') colon = q;
	}
	size_t hlen = colon ? (size_t)(colon - p) : (size_t)(hend - p);
	if (hlen == 0 || hlen >= host_cap) return -1;
	memcpy(host_out, p, hlen);
	host_out[hlen] = '\0';
	uint16_t port = is_https ? 443 : 80;
	if (colon) {
		long pv = strtol(colon + 1, NULL, 10);
		if (pv <= 0 || pv > 65535) return -1;
		port = (uint16_t)pv;
	}
	*is_https_out = is_https;
	*port_out = port;
	if (slash) {
		snprintf(path_out, path_cap, "%s", slash);
	} else {
		snprintf(path_out, path_cap, "/");
	}
	return 0;
}

static int is_http_token(const char *s) {
	if (!s || !*s) return 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) continue;
		if (c == '!' || c == '#' || c == '$' || c == '%' || c == '&' || c == '\'' || c == '*' || c == '+' || c == '-' ||
		    c == '.' || c == '^' || c == '_' || c == '`' || c == '|' || c == '~') {
			continue;
		}
		return 0;
	}
	return 1;
}

static int has_ctl_or_space(const char *s) {
	if (!s) return 1;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p <= 0x20u || *p == 0x7fu) return 1;
	}
	return 0;
}

static int has_ctl_not_htab(const char *s) {
	if (!s) return 1;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if ((*p < 0x20u && *p != '\t') || *p == 0x7fu) return 1;
	}
	return 0;
}

static int is_reserved_req_header(const char *k, int is_ws) {
	if (strcasecmp(k, "Host") == 0 || strcasecmp(k, "Connection") == 0 || strcasecmp(k, "Content-Length") == 0 ||
	    strcasecmp(k, "Transfer-Encoding") == 0) {
		return 1;
	}
	if (is_ws && (strcasecmp(k, "Upgrade") == 0 || strcasecmp(k, "Sec-WebSocket-Key") == 0 ||
	              strcasecmp(k, "Sec-WebSocket-Version") == 0)) {
		return 1;
	}
	return 0;
}

static int fetch_write_all(int fd, void *ssl_ptr, const uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t w;
#ifdef HW_HAVE_OPENSSL
		if (ssl_ptr) {
			size_t chunk = len - off;
			if (chunk > (size_t)INT_MAX) chunk = (size_t)INT_MAX;
			w = SSL_write((SSL *)ssl_ptr, buf + off, (int)chunk);
		} else
#else
		(void)ssl_ptr;
#endif
		{
			do {
				w = send(fd, buf + off, len - off, MSG_NOSIGNAL);
			} while (w < 0 && errno == EINTR);
		}
		if (w <= 0) return -1;
		off += (size_t)w;
	}
	return 0;
}

static int fetch_addrs_allowed(const hw_js_host_ctx *c, const struct addrinfo *res, enum hw_addr_class *blocked_out) {
	if (!c || !res) {
		if (blocked_out) *blocked_out = HW_ADDR_RESERVED;
		return 0;
	}
	for (const struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		enum hw_addr_class cls = hw_addr_classify(ai->ai_addr);
		if (cls != HW_ADDR_PUBLIC && !(c->allow_loopback_fetch && cls == HW_ADDR_LOOPBACK)) {
			if (blocked_out) *blocked_out = cls;
			return 0;
		}
	}
	return 1;
}

static int host_http_fetch(void *host_ctx, const hw_js_fetch_req *req, hw_js_response *resp_out, char *err,
                           size_t err_cap) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !req || !req->url || !resp_out) return -1;

	int is_https = 0;
	char host[256], path[1024];
	uint16_t port = 80;
	if (parse_fetch_url(req->url, &is_https, host, sizeof(host), &port, path, sizeof(path)) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "unsupported or malformed fetch URL");
		return -1;
	}
	if (has_ctl_or_space(path) || has_ctl_or_space(host)) {
		if (err && err_cap) snprintf(err, err_cap, "invalid control chars or whitespace in fetch URL");
		return -1;
	}
	const char *meth = (req->method && req->method[0]) ? req->method : "GET";
	if (!is_http_token(meth)) {
		if (err && err_cap) snprintf(err, err_cap, "invalid HTTP method token");
		return -1;
	}
#ifndef HW_HAVE_OPENSSL
	if (is_https) {
		if (err && err_cap) snprintf(err, err_cap, "HTTPS fetch requires OpenSSL");
		return -1;
	}
#endif

	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
	struct addrinfo hints, *res = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
		if (err && err_cap) snprintf(err, err_cap, "DNS resolution failed for %s", host);
		return -1;
	}

	// SSRF protection: block non-public addresses (RFC1918, CGNAT, link-local, IMDS, loopback) unless explicitly
	// allowed.
	enum hw_addr_class cls = HW_ADDR_PUBLIC;
	if (!fetch_addrs_allowed(c, res, &cls)) {
		freeaddrinfo(res);
		if (err && err_cap)
			snprintf(err, err_cap, "fetch target blocked by egress policy (%s)", hw_addr_class_str(cls));
		return -1;
	}

	int fd = hw_sys_socket(res->ai_family, res->ai_socktype, res->ai_protocol, 0);
	if (fd < 0) {
		freeaddrinfo(res);
		return -1;
	}
	uint32_t tmo = req->timeout_ms ? req->timeout_ms : HW_JS_FETCH_DEF_TMO_M;
	struct timeval tv;
	tv.tv_sec = (time_t)(tmo / 1000u);
	tv.tv_usec = (suseconds_t)((tmo % 1000u) * 1000u);
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
		close(fd);
		freeaddrinfo(res);
		if (err && err_cap) snprintf(err, err_cap, "connect failed: %s", strerror(errno));
		return -1;
	}
	freeaddrinfo(res);

#ifdef HW_HAVE_OPENSSL
	SSL_CTX *sctx = NULL;
	SSL *ssl = NULL;
	if (is_https) {
		sctx = SSL_CTX_new(TLS_client_method());
		if (!sctx) {
			close(fd);
			return -1;
		}
		SSL_CTX_set_default_verify_paths(sctx);
		SSL_CTX_set_verify(sctx, SSL_VERIFY_PEER, NULL);
		ssl = SSL_new(sctx);
		if (!ssl) {
			SSL_CTX_free(sctx);
			close(fd);
			return -1;
		}
		SSL_set_tlsext_host_name(ssl, host);
		X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl), host, 0);
		SSL_set_fd(ssl, fd);
		if (SSL_connect(ssl) != 1) {
			if (err && err_cap) snprintf(err, err_cap, "TLS handshake/verify failed for %s", host);
			SSL_free(ssl);
			SSL_CTX_free(sctx);
			close(fd);
			return -1;
		}
	}
#else
	void *ssl = NULL;
#endif

	char hbuf[8192];
	int hn = snprintf(hbuf, sizeof(hbuf), "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n", meth, path, host);
	if (hn <= 0 || (size_t)hn >= sizeof(hbuf)) goto fail_io;
	size_t hpos = (size_t)hn;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *k = req->headers[i].key;
		const char *v = req->headers[i].value;
		if (!k || !v || !is_http_token(k) || has_ctl_not_htab(v) || is_reserved_req_header(k, 0)) continue;
		int n = snprintf(hbuf + hpos, sizeof(hbuf) - hpos, "%s: %s\r\n", k, v);
		if (n < 0 || hpos + (size_t)n >= sizeof(hbuf)) goto fail_io;
		hpos += (size_t)n;
	}
	if (req->body && req->body_len > 0) {
		int n = snprintf(hbuf + hpos, sizeof(hbuf) - hpos, "Content-Length: %zu\r\n", req->body_len);
		if (n < 0 || hpos + (size_t)n >= sizeof(hbuf)) goto fail_io;
		hpos += (size_t)n;
	}
	if (hpos + 2 >= sizeof(hbuf)) goto fail_io;
	hbuf[hpos++] = '\r';
	hbuf[hpos++] = '\n';

	if (fetch_write_all(fd, ssl, (const uint8_t *)hbuf, hpos) != 0) goto fail_io;
	if (req->body && req->body_len > 0 && fetch_write_all(fd, ssl, req->body, req->body_len) != 0) goto fail_io;

	size_t max_raw = HW_JS_FETCH_MAX_BODY + 1;
	size_t cap = 4096, len = 0;
	uint8_t *raw = malloc(cap);
	if (!raw) goto fail_io;
	for (;;) {
		if (len == cap) {
			if (cap >= max_raw) break;
			size_t ncap = cap * 2;
			if (ncap > max_raw) ncap = max_raw;
			uint8_t *nr = realloc(raw, ncap);
			if (!nr) {
				free(raw);
				goto fail_io;
			}
			raw = nr;
			cap = ncap;
		}
		ssize_t r;
#ifdef HW_HAVE_OPENSSL
		if (ssl) {
			r = SSL_read(ssl, raw + len, (int)(cap - len));
		} else
#endif
		{
			r = recv(fd, raw + len, cap - len, 0);
		}
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		len += (size_t)r;
		if (len > HW_JS_FETCH_MAX_BODY) {
			free(raw);
			if (err && err_cap) snprintf(err, err_cap, "fetch response exceeded max body size");
			goto fail_io;
		}
	}
#ifdef HW_HAVE_OPENSSL
	if (ssl) SSL_free(ssl);
	if (sctx) SSL_CTX_free(sctx);
#endif
	close(fd);

	uint8_t *sep = NULL;
	for (size_t i = 0; i + 3 < len; i++) {
		if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
			sep = raw + i;
			break;
		}
	}
	if (!sep) {
		free(raw);
		if (err && err_cap) snprintf(err, err_cap, "malformed HTTP response");
		return -1;
	}
	hw_js_response_init(resp_out);
	const char *sp = memchr(raw, ' ', (size_t)(sep - raw));
	resp_out->status = sp ? (int)strtol(sp + 1, NULL, 10) : 200;
	size_t body_off = (size_t)((sep + 4) - raw);
	size_t blen = len - body_off;
	if (blen > 0) (void)hw_js_response_set_body(resp_out, raw + body_off, blen);
	free(raw);
	return 0;

fail_io:
#ifdef HW_HAVE_OPENSSL
	if (ssl) SSL_free(ssl);
	if (sctx) SSL_CTX_free(sctx);
#endif
	close(fd);
	return -1;
}

// ---- Outbound RFC 6455 WebSocket client (ws:// & wss://, SSRF-hardened) -----------------------

static void ws_client_ref(js_ws_client *ws) {
	atomic_fetch_add_explicit(&ws->refs, 1, memory_order_relaxed);
}

static void ws_client_unref(js_ws_client *ws) {
	if (atomic_fetch_sub_explicit(&ws->refs, 1, memory_order_acq_rel) == 1) {
#ifdef HW_HAVE_OPENSSL
		if (ws->ssl) SSL_free(ws->ssl);
		if (ws->sctx) SSL_CTX_free(ws->sctx);
#endif
		if (ws->fd >= 0) close(ws->fd);
		pthread_mutex_destroy(&ws->io_mu);
		free(ws);
	}
}

static ssize_t ws_io_read_locked(js_ws_client *ws, uint8_t *buf, size_t len) {
#ifdef HW_HAVE_OPENSSL
	if (ws->ssl) return SSL_read(ws->ssl, buf, (int)len);
#endif
	ssize_t r;
	do {
		r = recv(ws->fd, buf, len, 0);
	} while (r < 0 && errno == EINTR);
	return r;
}

static ssize_t ws_io_read(js_ws_client *ws, uint8_t *buf, size_t len) {
	for (;;) {
		if (atomic_load_explicit(&ws->closing, memory_order_relaxed)) return -1;
		int need_poll = 1;
#ifdef HW_HAVE_OPENSSL
		pthread_mutex_lock(&ws->io_mu);
		if (ws->ssl && SSL_pending(ws->ssl) > 0) need_poll = 0;
		pthread_mutex_unlock(&ws->io_mu);
#endif
		if (need_poll) {
			struct pollfd pfd;
			pfd.fd = ws->fd;
			pfd.events = POLLIN;
			pfd.revents = 0;
			int pr = poll(&pfd, 1, 100);
			if (pr < 0) {
				if (errno == EINTR) continue;
				return -1;
			}
			if (pr == 0) continue;
		}
		if (atomic_load_explicit(&ws->closing, memory_order_relaxed)) return -1;
		pthread_mutex_lock(&ws->io_mu);
		ssize_t r = ws_io_read_locked(ws, buf, len);
		pthread_mutex_unlock(&ws->io_mu);
		return r;
	}
}

static int ws_io_write_all_locked(js_ws_client *ws, const uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t w;
#ifdef HW_HAVE_OPENSSL
		if (ws->ssl) {
			w = SSL_write(ws->ssl, buf + off, (int)(len - off));
		} else
#endif
		{
			do {
				w = send(ws->fd, buf + off, len - off, MSG_NOSIGNAL);
			} while (w < 0 && errno == EINTR);
		}
		if (w <= 0) return -1;
		off += (size_t)w;
	}
	return 0;
}

static int ws_read_exact(js_ws_client *ws, uint8_t *buf, size_t n) {
	size_t off = 0;
	while (off < n) {
		if (atomic_load_explicit(&ws->closing, memory_order_relaxed)) return -1;
		ssize_t r = ws_io_read(ws, buf + off, n - off);
		if (r <= 0) return -1;
		off += (size_t)r;
	}
	return 0;
}

static int ws_send_masked_frame(js_ws_client *ws, uint8_t opcode, const uint8_t *data, size_t len) {
	uint8_t hdr[14];
	size_t hlen = 0;
	hdr[hlen++] = (uint8_t)(0x80u | (opcode & 0x0fu));
	if (len < 126) {
		hdr[hlen++] = (uint8_t)(0x80u | len);
	} else if (len <= 65535) {
		hdr[hlen++] = 0x80u | 126u;
		hdr[hlen++] = (uint8_t)((len >> 8) & 0xffu);
		hdr[hlen++] = (uint8_t)(len & 0xffu);
	} else {
		hdr[hlen++] = 0x80u | 127u;
		uint64_t l64 = (uint64_t)len;
		for (int i = 7; i >= 0; i--) hdr[hlen++] = (uint8_t)((l64 >> (i * 8)) & 0xffu);
	}
	uint8_t mask[4];
	if (host_crypto_random(mask, 4) != 0) return -1;
	memcpy(hdr + hlen, mask, 4);
	hlen += 4;

	uint8_t *masked = len > 0 ? malloc(len) : NULL;
	if (len > 0 && !masked) return -1;
	size_t i = 0;
	if (len >= 8) {
		uint32_t m32;
		memcpy(&m32, mask, 4);
		uint64_t m64 = ((uint64_t)m32 << 32) | (uint64_t)m32;
		for (; i + 8 <= len; i += 8) {
			uint64_t w;
			memcpy(&w, data + i, 8);
			w ^= m64;
			memcpy(masked + i, &w, 8);
		}
	}
	for (; i < len; i++) masked[i] = data[i] ^ mask[i & 3u];

	pthread_mutex_lock(&ws->io_mu);
	int rc = ws_io_write_all_locked(ws, hdr, hlen);
	if (rc == 0 && len > 0) rc = ws_io_write_all_locked(ws, masked, len);
	pthread_mutex_unlock(&ws->io_mu);
	free(masked);
	return rc;
}

static void *ws_reader_thread(void *arg) {
	js_ws_client *ws = (js_ws_client *)arg;
	while (!atomic_load_explicit(&ws->closing, memory_order_relaxed)) {
		uint8_t h2[2];
		if (ws_read_exact(ws, h2, 2) != 0) break;
		uint8_t op = h2[0] & 0x0fu;
		int masked = (h2[1] & 0x80u) != 0;
		uint64_t plen = h2[1] & 0x7fu;
		if (plen == 126) {
			uint8_t ext[2];
			if (ws_read_exact(ws, ext, 2) != 0) break;
			plen = ((uint64_t)ext[0] << 8) | ext[1];
		} else if (plen == 127) {
			uint8_t ext[8];
			if (ws_read_exact(ws, ext, 8) != 0) break;
			plen = 0;
			for (int i = 0; i < 8; i++) plen = (plen << 8) | ext[i];
		}
		if ((op & 0x08u) != 0 && plen > 125) break;
		if (plen > HW_JS_FETCH_MAX_BODY) break;
		uint8_t mkey[4] = {0};
		if (masked && ws_read_exact(ws, mkey, 4) != 0) break;
		uint8_t *payload = plen > 0 ? malloc((size_t)plen) : NULL;
		if (plen > 0 && !payload) break;
		if (plen > 0 && ws_read_exact(ws, payload, (size_t)plen) != 0) {
			free(payload);
			break;
		}
		if (masked) {
			for (size_t i = 0; i < (size_t)plen; i++) payload[i] ^= mkey[i & 3u];
		}
		if (op == 0x8u) {
			free(payload);
			break;
		} else if (op == 0x9u) {
			(void)ws_send_masked_frame(ws, 0xau, payload, (size_t)plen);
		} else if ((op == 0x1u || op == 0x2u) && ws->on_msg) {
			ws->on_msg(ws->id, op == 0x2u, payload ? payload : (const uint8_t *)"", (size_t)plen, ws->ud);
		}
		free(payload);
	}
	ws_client_unref(ws);
	return NULL;
}

static int ws_verify_accept_header(const char *rhead, const char *ws_key) {
	static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	char concat[128];
	int cn = snprintf(concat, sizeof(concat), "%s%s", ws_key, guid);
	if (cn <= 0 || (size_t)cn >= sizeof(concat)) return -1;
	uint8_t digest[20];
	hw_sha1((const uint8_t *)concat, (size_t)cn, digest);
	char expected[64];
	if (hw_base64_encode(digest, sizeof(digest), expected, sizeof(expected)) == 0) return -1;

	const char *line = strstr(rhead, "\r\n");
	while (line) {
		line += 2;
		if (line[0] == '\r' && line[1] == '\n') break;
		const char *eol = strstr(line, "\r\n");
		if (!eol) break;
		const char *prefix = "Sec-WebSocket-Accept:";
		size_t plen = strlen(prefix);
		if ((size_t)(eol - line) >= plen && strncasecmp(line, prefix, plen) == 0) {
			const char *v = line + plen;
			while (v < eol && (*v == ' ' || *v == '\t')) v++;
			const char *vend = eol;
			while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
			size_t vlen = (size_t)(vend - v);
			if (vlen == strlen(expected) && memcmp(v, expected, vlen) == 0) return 0;
		}
		line = eol;
	}
	return -1;
}

static int host_ws_connect(void *host_ctx, const char *url, const hw_js_kv *headers, size_t header_count,
                           void (*on_msg)(uint64_t ws_id, int is_binary, const uint8_t *data, size_t len, void *ud),
                           void *ud, uint64_t *ws_id_out, char *err, size_t err_cap) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || !url || !ws_id_out) return -1;

	int is_wss = 0;
	char http_equiv[1280];
	if (strncmp(url, "wss://", 6) == 0) {
		is_wss = 1;
		snprintf(http_equiv, sizeof(http_equiv), "https://%s", url + 6);
	} else if (strncmp(url, "ws://", 5) == 0) {
		snprintf(http_equiv, sizeof(http_equiv), "http://%s", url + 5);
	} else {
		if (err && err_cap) snprintf(err, err_cap, "ws_connect expects ws:// or wss://");
		return -1;
	}
	int is_https = 0;
	char host[256], path[1024];
	uint16_t port = is_wss ? 443 : 80;
	if (parse_fetch_url(http_equiv, &is_https, host, sizeof(host), &port, path, sizeof(path)) != 0) return -1;
	if (has_ctl_or_space(path) || has_ctl_or_space(host)) return -1;

	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
	struct addrinfo hints, *res = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;

	enum hw_addr_class cls = HW_ADDR_PUBLIC;
	if (!fetch_addrs_allowed(c, res, &cls)) {
		freeaddrinfo(res);
		if (err && err_cap) snprintf(err, err_cap, "ws target blocked by egress policy (%s)", hw_addr_class_str(cls));
		return -1;
	}
	int fd = hw_sys_socket(res->ai_family, res->ai_socktype, res->ai_protocol, 0);
	if (fd < 0) {
		freeaddrinfo(res);
		return -1;
	}
	struct timeval tv;
	tv.tv_sec = 15;
	tv.tv_usec = 0;
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
		close(fd);
		freeaddrinfo(res);
		return -1;
	}
	freeaddrinfo(res);

	js_ws_client *ws = calloc(1, sizeof(*ws));
	if (!ws) {
		close(fd);
		return -1;
	}
	ws->fd = fd;
	ws->on_msg = on_msg;
	ws->ud = ud;
	pthread_mutex_init(&ws->io_mu, NULL);
	atomic_init(&ws->closing, 0);
	atomic_init(&ws->refs, 1);

#ifdef HW_HAVE_OPENSSL
	if (is_wss) {
		ws->sctx = SSL_CTX_new(TLS_client_method());
		if (!ws->sctx) goto fail_ws;
		SSL_CTX_set_default_verify_paths(ws->sctx);
		SSL_CTX_set_verify(ws->sctx, SSL_VERIFY_PEER, NULL);
		ws->ssl = SSL_new(ws->sctx);
		if (!ws->ssl) goto fail_ws;
		SSL_set_tlsext_host_name(ws->ssl, host);
		X509_VERIFY_PARAM_set1_host(SSL_get0_param(ws->ssl), host, 0);
		SSL_set_fd(ws->ssl, fd);
		if (SSL_connect(ws->ssl) != 1) goto fail_ws;
	}
#else
	if (is_wss) goto fail_ws;
#endif

	uint8_t nonce[16];
	if (host_crypto_random(nonce, sizeof(nonce)) != 0) goto fail_ws;
	char ws_key[32];
	if (hw_base64_encode(nonce, sizeof(nonce), ws_key, sizeof(ws_key)) == 0) goto fail_ws;

	char reqbuf[4096];
	int rn = snprintf(reqbuf, sizeof(reqbuf),
	                  "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
	                  "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n",
	                  path, host, ws_key);
	if (rn <= 0 || (size_t)rn >= sizeof(reqbuf)) goto fail_ws;
	size_t rpos = (size_t)rn;
	for (size_t i = 0; i < header_count; i++) {
		if (!headers[i].key || !headers[i].value) continue;
		if (!is_http_token(headers[i].key) || has_ctl_not_htab(headers[i].value) ||
		    is_reserved_req_header(headers[i].key, 1)) {
			continue;
		}
		int n = snprintf(reqbuf + rpos, sizeof(reqbuf) - rpos, "%s: %s\r\n", headers[i].key, headers[i].value);
		if (n < 0 || rpos + (size_t)n >= sizeof(reqbuf)) goto fail_ws;
		rpos += (size_t)n;
	}
	if (rpos + 2 >= sizeof(reqbuf)) goto fail_ws;
	reqbuf[rpos++] = '\r';
	reqbuf[rpos++] = '\n';
	if (ws_io_write_all_locked(ws, (const uint8_t *)reqbuf, rpos) != 0) goto fail_ws;

	// Read HTTP 101 Switching Protocols response head byte-by-byte so we never over-read WS frame bytes.
	char rhead[2048];
	size_t rhl = 0;
	int found_eoh = 0;
	while (rhl + 1 < sizeof(rhead)) {
		uint8_t ch;
		if (ws_io_read_locked(ws, &ch, 1) != 1) goto fail_ws;
		rhead[rhl++] = (char)ch;
		if (rhl >= 4 && memcmp(rhead + rhl - 4, "\r\n\r\n", 4) == 0) {
			found_eoh = 1;
			break;
		}
	}
	rhead[rhl] = '\0';
	if (!found_eoh || strncmp(rhead, "HTTP/1.1 101 ", 13) != 0) goto fail_ws;
	if (ws_verify_accept_header(rhead, ws_key) != 0) goto fail_ws;

	pthread_mutex_lock(&c->mu);
	int slot = -1;
	for (int i = 0; i < HW_JS_MAX_WS_CLIENTS; i++) {
		if (!c->ws_clients[i]) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		pthread_mutex_unlock(&c->mu);
		goto fail_ws;
	}
	ws->id = ++c->next_ws_id;
	ws_client_ref(ws); // ref for reader thread
	if (pthread_create(&ws->thr, NULL, ws_reader_thread, ws) != 0) {
		pthread_mutex_unlock(&c->mu);
		ws_client_unref(ws); // drop reader thread ref
		goto fail_ws;
	}
	ws->thr_started = 1;
	c->ws_clients[slot] = ws;
	*ws_id_out = ws->id;
	pthread_mutex_unlock(&c->mu);
	return 0;

fail_ws:
	ws_client_unref(ws);
	return -1;
}

static int host_ws_send(void *host_ctx, uint64_t ws_id, int is_binary, const uint8_t *data, size_t len) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || ws_id == 0) return -1;
	js_ws_client *ws = NULL;
	pthread_mutex_lock(&c->mu);
	for (int i = 0; i < HW_JS_MAX_WS_CLIENTS; i++) {
		if (c->ws_clients[i] && c->ws_clients[i]->id == ws_id) {
			if (!atomic_load_explicit(&c->ws_clients[i]->closing, memory_order_relaxed)) {
				ws = c->ws_clients[i];
				ws_client_ref(ws);
			}
			break;
		}
	}
	pthread_mutex_unlock(&c->mu);
	if (!ws) return -1;
	int rc = ws_send_masked_frame(ws, is_binary ? 0x2u : 0x1u, data, len);
	ws_client_unref(ws);
	return rc;
}

static void host_ws_close(void *host_ctx, uint64_t ws_id, uint16_t code) {
	hw_js_host_ctx *c = (hw_js_host_ctx *)host_ctx;
	if (!c || ws_id == 0) return;
	js_ws_client *ws = NULL;
	pthread_mutex_lock(&c->mu);
	for (int i = 0; i < HW_JS_MAX_WS_CLIENTS; i++) {
		if (c->ws_clients[i] && c->ws_clients[i]->id == ws_id) {
			ws = c->ws_clients[i];
			c->ws_clients[i] = NULL;
			break;
		}
	}
	pthread_mutex_unlock(&c->mu);
	if (!ws) return;
	uint8_t cb[2] = {(uint8_t)((code >> 8) & 0xffu), (uint8_t)(code & 0xffu)};
	(void)ws_send_masked_frame(ws, 0x8u, cb, 2);
	atomic_store_explicit(&ws->closing, 1, memory_order_release);
	shutdown(ws->fd, SHUT_RDWR);
	if (ws->thr_started) {
		if (pthread_equal(pthread_self(), ws->thr)) {
			pthread_detach(ws->thr);
		} else {
			pthread_join(ws->thr, NULL);
		}
	}
	ws_client_unref(ws);
}

hw_js_host_ctx *hw_js_host_new(hw_app_redis *shared_redis, hw_app_pg_pool *shared_pg, int allow_loopback_fetch) {
	hw_js_host_ctx *ctx = calloc(1, sizeof(*ctx));
	if (!ctx) return NULL;
	pthread_mutex_init(&ctx->mu, NULL);
	ctx->redis = shared_redis;
	uint64_t site_id = atomic_fetch_add_explicit(&g_redis_site_seq, 1, memory_order_relaxed) + 1;
	snprintf(ctx->redis_prefix, sizeof(ctx->redis_prefix), "hw:site:%llu:", (unsigned long long)site_id);
	ctx->pg = shared_pg;
	ctx->allow_loopback_fetch = allow_loopback_fetch;
	ctx->vtable.abi_version = HW_JS_RUNTIME_ABI_VERSION;
	ctx->vtable.host_ctx = ctx;
	ctx->vtable.http_fetch = host_http_fetch;
	ctx->vtable.redis_get = host_redis_get;
	ctx->vtable.redis_set = host_redis_set;
	ctx->vtable.redis_del = host_redis_del;
	ctx->vtable.redis_publish = host_redis_publish;
	ctx->vtable.redis_subscribe = host_redis_subscribe;
	ctx->vtable.redis_unsubscribe = host_redis_unsubscribe;
	ctx->vtable.redis_cmd_json = host_redis_cmd_json;
	ctx->vtable.redis_eval = host_redis_eval;
	ctx->vtable.redis_getdel = host_redis_getdel;
	ctx->vtable.redis_set_nx = host_redis_set_nx;
	ctx->vtable.redis_mget = host_redis_mget;
	ctx->vtable.redis_scan = host_redis_scan;
	ctx->vtable.redis_incr = host_redis_incr;
	ctx->vtable.redis_expire = host_redis_expire;
	ctx->vtable.redis_ttl = host_redis_ttl;
	ctx->vtable.pg_query_json = host_pg_query_json;
	ctx->vtable.pg_query_role_json = host_pg_query_role_json;
	ctx->vtable.pg_tx_begin = host_pg_tx_begin;
	ctx->vtable.pg_tx_query_json = host_pg_tx_query_json;
	ctx->vtable.pg_tx_commit = host_pg_tx_commit;
	ctx->vtable.pg_tx_rollback = host_pg_tx_rollback;
	ctx->vtable.crypto_random = host_crypto_random;
	ctx->vtable.crypto_sha256 = host_crypto_sha256;
	ctx->vtable.crypto_hmac_sha256 = host_crypto_hmac_sha256;
	ctx->vtable.crypto_hmac_sha1 = host_crypto_hmac_sha1;
	ctx->vtable.crypto_sha512 = host_crypto_sha512;
	ctx->vtable.crypto_hmac_sha512 = host_crypto_hmac_sha512;
	ctx->vtable.crypto_aes_256_gcm_encrypt = host_crypto_aes_256_gcm_encrypt;
	ctx->vtable.crypto_aes_256_gcm_decrypt = host_crypto_aes_256_gcm_decrypt;
	ctx->vtable.crypto_timing_safe_equal = host_crypto_timing_safe_equal;
	ctx->vtable.crypto_argon2_hash = host_crypto_argon2_hash;
	ctx->vtable.crypto_argon2_verify = host_crypto_argon2_verify;
	ctx->vtable.ws_connect = host_ws_connect;
	ctx->vtable.ws_send = host_ws_send;
	ctx->vtable.ws_close = host_ws_close;
	ctx->vtable.krunk_call = host_krunk_call;
	ctx->vtable.env_get = host_env_get;
	ctx->vtable.ws_server_send = host_ws_server_send;
	ctx->vtable.ws_server_close = host_ws_server_close;
	return ctx;
}

void hw_js_host_free(hw_js_host_ctx *ctx) {
	if (!ctx) return;
	for (int i = 0; i < HW_JS_MAX_WS_CLIENTS; i++) {
		if (ctx->ws_clients[i]) host_ws_close(ctx, ctx->ws_clients[i]->id, 1001);
	}
	for (size_t i = 0; i < HW_JS_MAX_PG_TX; i++) {
		if (ctx->txs[i].active) (void)host_pg_tx_rollback(ctx, ctx->txs[i].id, NULL, 0);
	}
	for (size_t i = 0; i < ctx->pg_role_count; i++) {
		if (ctx->pg_roles[i].owns_pool && ctx->pg_roles[i].pool) {
			hw_app_pg_pool_free(ctx->pg_roles[i].pool);
		}
	}
	for (size_t i = 0; i < ctx->env_count; i++) {
		if (ctx->envs[i].val) {
			secure_zero(ctx->envs[i].val, strlen(ctx->envs[i].val));
			free(ctx->envs[i].val);
		}
		free(ctx->envs[i].key);
	}
	pthread_mutex_destroy(&ctx->mu);
	free(ctx);
}

const hw_js_host_v1 *hw_js_host_vtable(const hw_js_host_ctx *ctx) {
	return ctx ? &ctx->vtable : NULL;
}
