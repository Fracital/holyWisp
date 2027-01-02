/*
 * bench/bench_asm_perf.c - paired microbenchmark suite for holyWisp crypto, wire, and buffer paths.
 *
 * Pure C11, self-contained, links only against holywisp + hw_crypto_sym + hw_crypto_asym +
 * hw_quic_wire. Supports --csv for automated paired-round comparison and --iters-scale / --min-ms
 * to tune run length.
 */
#include "holywisp/aead.h"
#include "holywisp/base64.h"
#include "holywisp/blake2b.h"
#include "holywisp/buf.h"
#include "holywisp/ecc.h"
#include "holywisp/ed25519_verify.h"
#include "holywisp/sha1.h"
#include "holywisp/sha256.h"
#include "holywisp/sha512.h"
#include "holywisp/ws.h"
#include "quic_wire.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#define HW_BENCH_HAVE_DLOPEN 1
#endif

#define MAX_BUF (1024u * 1024u + 64u)

static volatile uint64_t g_sink = 0;
static volatile const void *g_escape = NULL;

static void touch_mem(const void *p) {
	g_escape = p;
}

static uint64_t now_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void fill_pattern(uint8_t *buf, size_t len, uint32_t seed) {
	uint32_t x = seed ? seed : 0x12345678u;
	for (size_t i = 0; i < len; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		buf[i] = (uint8_t)(x & 0xffu);
	}
}

static void read_loadavg(char *out, size_t cap) {
	FILE *f = fopen("/proc/loadavg", "r");
	if (!f) {
		snprintf(out, cap, "unavailable");
		return;
	}
	if (!fgets(out, (int)cap, f)) {
		snprintf(out, cap, "unavailable");
	} else {
		size_t n = strlen(out);
		while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r'))
			out[--n] = '\0';
	}
	fclose(f);
}

static void read_cpu_model(char *out, size_t cap) {
	FILE *f = fopen("/proc/cpuinfo", "r");
	if (!f) {
		snprintf(out, cap, "unknown");
		return;
	}
	char line[512];
	int found = 0;
	while (fgets(line, (int)sizeof(line), f)) {
		if (strncmp(line, "model name", 10) == 0) {
			char *colon = strchr(line, ':');
			if (colon) {
				colon++;
				while (*colon == ' ' || *colon == '\t')
					colon++;
				size_t n = strlen(colon);
				while (n > 0 && (colon[n - 1] == '\n' || colon[n - 1] == '\r'))
					colon[--n] = '\0';
				snprintf(out, cap, "%s", colon);
				found = 1;
				break;
			}
		}
	}
	if (!found)
		snprintf(out, cap, "unknown");
	fclose(f);
}

typedef struct bench_cfg {
	int csv;
	uint64_t target_ns;
	const char *only;
} bench_cfg;

static int want_bench(const bench_cfg *cfg, const char *name) {
	return !cfg->only || strstr(name, cfg->only) != NULL;
}

static void report_result(const bench_cfg *cfg, const char *name, const char *unit, double val, double extra_val,
                          const char *extra_unit) {
	if (cfg->csv) {
		if (extra_unit)
			printf("%s,%s,%.6f,%s,%.6f\n", name, unit, val, extra_unit, extra_val);
		else
			printf("%s,%s,%.6f,,\n", name, unit, val);
	} else {
		if (extra_unit)
			printf("%-34s %12.3f %-10s  (%10.3f %s)\n", name, val, unit, extra_val, extra_unit);
		else
			printf("%-34s %12.3f %-10s\n", name, val, unit);
	}
	fflush(stdout);
}

/* ---------- ECC benchmarks ---------- */

static void bench_x25519(const bench_cfg *cfg) {
	if (!want_bench(cfg, "x25519"))
		return;
	uint8_t scalar[HW_X25519_LEN], point[HW_X25519_LEN], out[HW_X25519_LEN];
	uint8_t base[HW_X25519_LEN] = {9};
	fill_pattern(scalar, sizeof(scalar), 0xa1b2c3d4u);
	if (hw_x25519(point, scalar, base) != 0) {
		fprintf(stderr, "bench: hw_x25519 setup failed\n");
		exit(1);
	}
	fill_pattern(scalar, sizeof(scalar), 0x55aa33ccu);
	uint64_t iters = 0;
	uint64_t t0 = now_ns();
	uint64_t batch = 64;
	do {
		for (uint64_t i = 0; i < batch; i++) {
			if (hw_x25519(out, scalar, point) != 0) {
				fprintf(stderr, "bench: hw_x25519 failed\n");
				exit(1);
			}
			scalar[0] ^= out[0];
			g_sink += out[31];
		}
		iters += batch;
	} while (now_ns() - t0 < cfg->target_ns);
	uint64_t dt = now_ns() - t0;
	double sec = (double)dt * 1e-9;
	double ops_s = (double)iters / sec;
	double us_op = (double)dt * 1e-3 / (double)iters;
	report_result(cfg, "x25519_mul", "ops/s", ops_s, us_op, "us/op");
}

static void bench_p256(const bench_cfg *cfg) {
	uint8_t priv[HW_P256_PRIV_LEN], pub[HW_P256_PUB_LEN], pub_out[HW_P256_PUB_LEN];
	uint8_t digest[32], sig[HW_P256_SIG_DER_MAX];
	fill_pattern(priv, sizeof(priv), 0x01020304u);
	priv[0] &= 0x7fu;
	priv[31] |= 0x01u;
	if (hw_p256_public(priv, pub) != 0) {
		fprintf(stderr, "bench: hw_p256_public setup failed\n");
		exit(1);
	}
	fill_pattern(digest, sizeof(digest), 0xdeadbeefu);
	int sig_len = hw_p256_sign(priv, digest, sig);
	if (sig_len <= 0 || hw_p256_verify(pub, digest, sig, (size_t)sig_len) != 1) {
		fprintf(stderr, "bench: hw_p256 sign/verify setup failed\n");
		exit(1);
	}

	if (want_bench(cfg, "p256_public")) {
		uint64_t iters = 0, batch = 32;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				if (hw_p256_public(priv, pub_out) != 0) {
					fprintf(stderr, "bench: hw_p256_public failed\n");
					exit(1);
				}
				g_sink += pub_out[64];
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double ops_s = (double)iters / ((double)dt * 1e-9);
		double us_op = (double)dt * 1e-3 / (double)iters;
		report_result(cfg, "p256_public", "ops/s", ops_s, us_op, "us/op");
	}

	if (want_bench(cfg, "p256_sign")) {
		uint64_t iters = 0, batch = 16;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				int n = hw_p256_sign(priv, digest, sig);
				if (n <= 0) {
					fprintf(stderr, "bench: hw_p256_sign failed\n");
					exit(1);
				}
				digest[0] = (uint8_t)(digest[0] ^ sig[4]);
				g_sink += (uint64_t)n;
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double ops_s = (double)iters / ((double)dt * 1e-9);
		double us_op = (double)dt * 1e-3 / (double)iters;
		report_result(cfg, "p256_sign", "ops/s", ops_s, us_op, "us/op");
	}

	fill_pattern(digest, sizeof(digest), 0xdeadbeefu);
	sig_len = hw_p256_sign(priv, digest, sig);
	if (want_bench(cfg, "p256_verify")) {
		uint64_t iters = 0, batch = 16;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				int ok = hw_p256_verify(pub, digest, sig, (size_t)sig_len);
				if (ok != 1) {
					fprintf(stderr, "bench: hw_p256_verify failed\n");
					exit(1);
				}
				g_sink += (uint64_t)ok;
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double ops_s = (double)iters / ((double)dt * 1e-9);
		double us_op = (double)dt * 1e-3 / (double)iters;
		report_result(cfg, "p256_verify", "ops/s", ops_s, us_op, "us/op");
	}
}

/* ---------- AEAD benchmarks ---------- */

static uint64_t batch_for_size(size_t sz) {
	if (sz <= 128)
		return 2048;
	if (sz <= 4096)
		return 512;
	if (sz <= 65536)
		return 64;
	return 2;
}

static void bench_aes_gcm(const bench_cfg *cfg, uint8_t *pt, uint8_t *ct, uint8_t *dec) {
	static const size_t sizes[] = {64, 1400, 16384, 1048576};
	uint8_t key[16], nonce[HW_AEAD_NONCE], aad[16];
	fill_pattern(key, sizeof(key), 0x11223344u);
	fill_pattern(nonce, sizeof(nonce), 0x55667788u);
	fill_pattern(aad, sizeof(aad), 0x99aabbccu);
	hw_aes128gcm g;
	hw_aes128gcm_init(&g, key);

	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		uint64_t batch = batch_for_size(sz);

		hw_aes128gcm_seal(&g, nonce, aad, sizeof(aad), pt, sz, ct);
		if (hw_aes128gcm_open(&g, nonce, aad, sizeof(aad), ct, sz + HW_AEAD_TAG, dec) != 0) {
			fprintf(stderr, "bench: aes128gcm verify failed at %zu\n", sz);
			exit(1);
		}

		snprintf(name, sizeof(name), "aes128gcm_seal_%zuB", sz);
		if (want_bench(cfg, name)) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					nonce[11] = (uint8_t)(i & 0xffu);
					hw_aes128gcm_seal(&g, nonce, aad, sizeof(aad), pt, sz, ct);
					g_sink += ct[sz];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)sz) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}

		hw_aes128gcm_seal(&g, nonce, aad, sizeof(aad), pt, sz, ct);
		snprintf(name, sizeof(name), "aes128gcm_open_%zuB", sz);
		if (want_bench(cfg, name)) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					if (hw_aes128gcm_open(&g, nonce, aad, sizeof(aad), ct, sz + HW_AEAD_TAG, dec) != 0) {
						fprintf(stderr, "bench: aes128gcm_open failed at %zu\n", sz);
						exit(1);
					}
					g_sink += dec[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)sz) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}
	}

	/* Measure seal_pieces specifically (1400B QUIC packet and 16KiB TLS-sized record). */
	static const size_t piece_sizes[] = {1400, 16384};
	for (size_t si = 0; si < sizeof(piece_sizes) / sizeof(piece_sizes[0]); si++) {
		size_t sz = piece_sizes[si];
		size_t p1_at = 32;
		size_t p1_len = sz / 2 - 32;
		size_t p2_at = sz / 2 + 16;
		size_t p2_len = sz - p2_at;
		hw_aead_piece pieces[2] = {
			{.at = p1_at, .len = p1_len, .src = pt + p1_at},
			{.at = p2_at, .len = p2_len, .src = pt + p2_at},
		};
		memcpy(ct, pt, sz);
		hw_aes128gcm_seal_pieces(&g, nonce, aad, sizeof(aad), ct, sz, pieces, 2);
		if (hw_aes128gcm_open(&g, nonce, aad, sizeof(aad), ct, sz + HW_AEAD_TAG, dec) != 0) {
			fprintf(stderr, "bench: aes128gcm_seal_pieces verify failed at %zu\n", sz);
			exit(1);
		}
		char name[64];
		snprintf(name, sizeof(name), "aes128gcm_seal_pieces_%zuB", sz);
		if (want_bench(cfg, name)) {
			uint64_t batch = batch_for_size(sz);
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					nonce[11] = (uint8_t)(i & 0xffu);
					hw_aes128gcm_seal_pieces(&g, nonce, aad, sizeof(aad), ct, sz, pieces, 2);
					g_sink += ct[sz];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)sz) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}
	}
}

static void bench_chacha(const bench_cfg *cfg, uint8_t *pt, uint8_t *ct, uint8_t *dec) {
	static const size_t sizes[] = {64, 1400, 16384, 1048576};
	uint8_t key[32], nonce[HW_AEAD_NONCE], aad[16];
	fill_pattern(key, sizeof(key), 0x22334455u);
	fill_pattern(nonce, sizeof(nonce), 0x66778899u);
	fill_pattern(aad, sizeof(aad), 0xaabbccddu);

	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		uint64_t batch = batch_for_size(sz);

		hw_chacha20poly1305_seal(key, nonce, aad, sizeof(aad), pt, sz, ct);
		if (hw_chacha20poly1305_open(key, nonce, aad, sizeof(aad), ct, sz + HW_AEAD_TAG, dec) != 0) {
			fprintf(stderr, "bench: chacha20poly1305 verify failed at %zu\n", sz);
			exit(1);
		}

		snprintf(name, sizeof(name), "chacha20poly1305_seal_%zuB", sz);
		if (want_bench(cfg, name)) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					nonce[11] = (uint8_t)(i & 0xffu);
					hw_chacha20poly1305_seal(key, nonce, aad, sizeof(aad), pt, sz, ct);
					g_sink += ct[sz];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)sz) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}

		hw_chacha20poly1305_seal(key, nonce, aad, sizeof(aad), pt, sz, ct);
		snprintf(name, sizeof(name), "chacha20poly1305_open_%zuB", sz);
		if (want_bench(cfg, name)) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					if (hw_chacha20poly1305_open(key, nonce, aad, sizeof(aad), ct, sz + HW_AEAD_TAG, dec) != 0) {
						fprintf(stderr, "bench: chacha20poly1305_open failed at %zu\n", sz);
						exit(1);
					}
					g_sink += dec[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)sz) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}
	}

	/* Measure zero-copy chacha20poly1305_seal_pieces (1400B QUIC packet and 16KiB TLS-sized record). */
	static const size_t piece_sizes[] = {1400, 16384};
	for (size_t si = 0; si < sizeof(piece_sizes) / sizeof(piece_sizes[0]); si++) {
		size_t sz = piece_sizes[si];
		size_t p1_at = 32;
		size_t p1_len = sz / 2 - 32;
		size_t p2_at = sz / 2 + 16;
		size_t p2_len = sz - p2_at;
		hw_aead_piece pieces[2] = {
			{.at = p1_at, .len = p1_len, .src = pt + p1_at},
			{.at = p2_at, .len = p2_len, .src = pt + p2_at},
		};
		memcpy(ct, pt, sz);
		hw_chacha20poly1305_seal_pieces(key, nonce, aad, sizeof(aad), ct, sz, pieces, 2);
		if (hw_chacha20poly1305_open(key, nonce, aad, sizeof(aad), ct, sz + HW_AEAD_TAG, dec) != 0) {
			fprintf(stderr, "bench: chacha20poly1305_seal_pieces verify failed at %zu\n", sz);
			exit(1);
		}
		char name[64];
		snprintf(name, sizeof(name), "chacha20poly1305_seal_pieces_%zuB", sz);
		if (want_bench(cfg, name)) {
			uint64_t batch = batch_for_size(sz);
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					nonce[11] = (uint8_t)(i & 0xffu);
					hw_chacha20poly1305_seal_pieces(key, nonce, aad, sizeof(aad), ct, sz, pieces, 2);
					g_sink += ct[sz];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)sz) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}
	}
}

/* ---------- Optional runtime OpenSSL (libcrypto) loader ---------- */

#if defined(HW_BENCH_HAVE_DLOPEN)
typedef struct ossl_md ossl_md;
typedef struct ossl_md_ctx ossl_md_ctx;
typedef struct ossl_pkey ossl_pkey;
typedef struct ossl_pkey_ctx ossl_pkey_ctx;
typedef struct ossl_cipher ossl_cipher;
typedef struct ossl_cipher_ctx ossl_cipher_ctx;

#define OSSL_VERSION_STRING      6
#define OSSL_EVP_PKEY_ED25519    1087
#define OSSL_CTRL_AEAD_SET_IVLEN 0x9
#define OSSL_CTRL_AEAD_GET_TAG   0x10
#define OSSL_CTRL_AEAD_SET_TAG   0x11

typedef struct ossl_api {
	void *dl;
	int ok;
	const char *(*version)(int);
	const ossl_md *(*sha256)(void);
	int (*digest)(const void *, size_t, unsigned char *, unsigned int *, const ossl_md *, void *);
	ossl_md_ctx *(*md_ctx_new)(void);
	void (*md_ctx_free)(ossl_md_ctx *);
	ossl_pkey *(*pkey_raw_pub)(int, void *, const unsigned char *, size_t);
	void (*pkey_free)(ossl_pkey *);
	int (*dv_init)(ossl_md_ctx *, ossl_pkey_ctx **, const ossl_md *, void *, ossl_pkey *);
	int (*dv)(ossl_md_ctx *, const unsigned char *, size_t, const unsigned char *, size_t);
	ossl_cipher_ctx *(*c_ctx_new)(void);
	void (*c_ctx_free)(ossl_cipher_ctx *);
	int (*c_ctx_ctrl)(ossl_cipher_ctx *, int, int, void *);
	const ossl_cipher *(*aes_128_gcm)(void);
	const ossl_cipher *(*aes_256_gcm)(void);
	const ossl_cipher *(*chacha20_poly1305)(void);
	int (*enc_init)(ossl_cipher_ctx *, const ossl_cipher *, void *, const unsigned char *, const unsigned char *);
	int (*enc_upd)(ossl_cipher_ctx *, unsigned char *, int *, const unsigned char *, int);
	int (*enc_fin)(ossl_cipher_ctx *, unsigned char *, int *);
	int (*dec_init)(ossl_cipher_ctx *, const ossl_cipher *, void *, const unsigned char *, const unsigned char *);
	int (*dec_upd)(ossl_cipher_ctx *, unsigned char *, int *, const unsigned char *, int);
	int (*dec_fin)(ossl_cipher_ctx *, unsigned char *, int *);
} ossl_api;

static int ossl_sym(void *dl, const char *name, void *dst_fn) {
	void *p = dlsym(dl, name);
	if (!p) return -1;
	memcpy(dst_fn, &p, sizeof(p));
	return 0;
}

static void ossl_load(ossl_api *o) {
	memset(o, 0, sizeof(*o));
	static const char *const libs[] = {
		"libcrypto.so.4",
		"libcrypto.so.3",
		"libcrypto.so",
		"libcrypto.dylib",
	};
	for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]); i++) {
		o->dl = dlopen(libs[i], RTLD_LAZY);
		if (o->dl) break;
	}
	if (!o->dl) return;
	if (ossl_sym(o->dl, "OpenSSL_version", &o->version) != 0 ||
	    ossl_sym(o->dl, "EVP_sha256", &o->sha256) != 0 ||
	    ossl_sym(o->dl, "EVP_Digest", &o->digest) != 0 ||
	    ossl_sym(o->dl, "EVP_MD_CTX_new", &o->md_ctx_new) != 0 ||
	    ossl_sym(o->dl, "EVP_MD_CTX_free", &o->md_ctx_free) != 0 ||
	    ossl_sym(o->dl, "EVP_PKEY_new_raw_public_key", &o->pkey_raw_pub) != 0 ||
	    ossl_sym(o->dl, "EVP_PKEY_free", &o->pkey_free) != 0 ||
	    ossl_sym(o->dl, "EVP_DigestVerifyInit", &o->dv_init) != 0 ||
	    ossl_sym(o->dl, "EVP_DigestVerify", &o->dv) != 0 ||
	    ossl_sym(o->dl, "EVP_CIPHER_CTX_new", &o->c_ctx_new) != 0 ||
	    ossl_sym(o->dl, "EVP_CIPHER_CTX_free", &o->c_ctx_free) != 0 ||
	    ossl_sym(o->dl, "EVP_CIPHER_CTX_ctrl", &o->c_ctx_ctrl) != 0 ||
	    ossl_sym(o->dl, "EVP_aes_128_gcm", &o->aes_128_gcm) != 0 ||
	    ossl_sym(o->dl, "EVP_aes_256_gcm", &o->aes_256_gcm) != 0 ||
	    ossl_sym(o->dl, "EVP_chacha20_poly1305", &o->chacha20_poly1305) != 0 ||
	    ossl_sym(o->dl, "EVP_EncryptInit_ex", &o->enc_init) != 0 ||
	    ossl_sym(o->dl, "EVP_EncryptUpdate", &o->enc_upd) != 0 ||
	    ossl_sym(o->dl, "EVP_EncryptFinal_ex", &o->enc_fin) != 0 ||
	    ossl_sym(o->dl, "EVP_DecryptInit_ex", &o->dec_init) != 0 ||
	    ossl_sym(o->dl, "EVP_DecryptUpdate", &o->dec_upd) != 0 ||
	    ossl_sym(o->dl, "EVP_DecryptFinal_ex", &o->dec_fin) != 0) {
		dlclose(o->dl);
		memset(o, 0, sizeof(*o));
		return;
	}
	o->ok = 1;
}

static void ossl_close(ossl_api *o) {
	if (o->dl) dlclose(o->dl);
	memset(o, 0, sizeof(*o));
}
#else
typedef struct ossl_api {
	int ok;
} ossl_api;
static void ossl_load(ossl_api *o) {
	o->ok = 0;
}
static void ossl_close(ossl_api *o) {
	(void)o;
}
#endif

static inline void bench_build_nonce(const uint8_t iv[HW_AEAD_NONCE], uint64_t seq, uint8_t out[HW_AEAD_NONCE]) {
	uint32_t head;
	uint64_t tail;
	memcpy(&head, iv, 4);
	memcpy(&tail, iv + 4, 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	tail ^= __builtin_bswap64(seq);
#else
	for (size_t i = 0; i < 8; i++) {
		out[11 - i] = (uint8_t)(iv[11 - i] ^ (seq >> (8 * i)));
	}
	memcpy(out, &head, 4);
	return;
#endif
	memcpy(out, &head, 4);
	memcpy(out + 4, &tail, 8);
}

/* ---------- SHA-256 benchmark ---------- */

static void bench_sha256(const bench_cfg *cfg, const uint8_t *pt, const ossl_api *ossl) {
	static const size_t sizes[] = {64, 1024, 1400, 16384, 65536, 1048576};
	uint8_t digest[HW_SHA256_LEN];
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "sha256_%zuB", sz);
		if (want_bench(cfg, name)) {
			uint64_t batch = batch_for_size(sz);
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					hw_sha256(pt, sz, digest);
					g_sink += digest[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)sz) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}
#if defined(HW_BENCH_HAVE_DLOPEN)
		if (ossl->ok) {
			snprintf(name, sizeof(name), "openssl_sha256_%zuB", sz);
			if (want_bench(cfg, name)) {
				const ossl_md *md = ossl->sha256();
				uint8_t o_digest[32];
				unsigned int o_len = 0;
				hw_sha256(pt, sz, digest);
				if (ossl->digest(pt, sz, o_digest, &o_len, md, NULL) != 1 || o_len != 32 ||
				    memcmp(digest, o_digest, 32) != 0) {
					fprintf(stderr, "bench: openssl sha256 mismatch at %zu\n", sz);
					exit(1);
				}
				uint64_t batch = batch_for_size(sz);
				uint64_t iters = 0;
				uint64_t t0 = now_ns();
				do {
					for (uint64_t i = 0; i < batch; i++) {
						unsigned int dl = 0;
						if (ossl->digest(pt, sz, o_digest, &dl, md, NULL) != 1) {
							fprintf(stderr, "bench: openssl EVP_Digest failed at %zu\n", sz);
							exit(1);
						}
						g_sink += o_digest[0];
					}
					iters += batch;
				} while (now_ns() - t0 < cfg->target_ns);
				uint64_t dt = now_ns() - t0;
				double gbs = ((double)iters * (double)sz) / (double)dt;
				report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
			}
		}
#else
		(void)ossl;
#endif
	}
}

/* ---------- SHA-1 / SHA-512 / BLAKE2b / Base64 benchmarks ---------- */

static void bench_sha1(const bench_cfg *cfg, const uint8_t *pt) {
	static const size_t sizes[] = {64, 1024, 65536};
	uint8_t digest[HW_SHA1_LEN];
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "sha1_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		uint64_t batch = batch_for_size(sz);
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				hw_sha1(pt, sz, digest);
				g_sink += digest[0];
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double gbs = ((double)iters * (double)sz) / (double)dt;
		report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
	}
}

static void bench_sha512(const bench_cfg *cfg, const uint8_t *pt) {
	static const size_t sizes[] = {64, 1024, 65536};
	uint8_t digest[HW_SHA512_LEN];
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "sha512_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		uint64_t batch = batch_for_size(sz);
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				hw_sha512(pt, sz, digest);
				g_sink += digest[0];
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double gbs = ((double)iters * (double)sz) / (double)dt;
		report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
	}
}

static void bench_blake2b(const bench_cfg *cfg, const uint8_t *pt) {
	static const size_t sizes[] = {64, 1024, 65536};
	uint8_t digest[HW_BLAKE2B_MAX];
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "blake2b_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		uint64_t batch = batch_for_size(sz);
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				hw_blake2b(pt, sz, digest, HW_BLAKE2B_MAX);
				g_sink += digest[0];
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double gbs = ((double)iters * (double)sz) / (double)dt;
		report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
	}
}

static void bench_base64(const bench_cfg *cfg, const uint8_t *pt) {
	static const size_t sizes[] = {64, 1024, 65536};
	size_t out_cap = HW_BASE64_LEN(65536);
	char *out = (char *)malloc(out_cap);
	if (!out) {
		fprintf(stderr, "bench: base64 malloc failed\n");
		exit(1);
	}
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "base64_encode_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		uint64_t batch = batch_for_size(sz);
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				size_t n = hw_base64_encode(pt, sz, out, out_cap);
				g_sink += n + (uint64_t)out[0];
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double gbs = ((double)iters * (double)sz) / (double)dt;
		report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
	}
	free(out);
}

static void bench_base64_decode(const bench_cfg *cfg, const uint8_t *pt) {
	static const size_t sizes[] = {64, 1024, 65536};
	size_t enc_cap = HW_BASE64_LEN(65536);
	char *enc = (char *)malloc(enc_cap);
	uint8_t *dec = (uint8_t *)malloc(65536);
	if (!enc || !dec) {
		fprintf(stderr, "bench: base64_decode malloc failed\n");
		exit(1);
	}
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "base64_decode_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		size_t elen = hw_base64_encode(pt, sz, enc, enc_cap);
		size_t dlen = 0;
		if (hw_base64_decode(enc, elen, dec, sz, &dlen) != 0 || dlen != sz || memcmp(dec, pt, sz) != 0) {
			fprintf(stderr, "bench: hw_base64_decode verify failed at %zu\n", sz);
			exit(1);
		}
		uint64_t batch = batch_for_size(sz);
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				size_t dl = 0;
				int rc = hw_base64_decode(enc, elen, dec, sz, &dl);
				g_sink += (uint64_t)rc + dl + dec[0];
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double gbs = ((double)iters * (double)elen) / (double)dt;
		report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
	}
	free(enc);
	free(dec);
}

static void bench_ed25519_verify(const bench_cfg *cfg, const ossl_api *ossl) {
	static const uint8_t pub[32] = {
		0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe, 0xd3, 0xc9, 0x64, 0x07, 0x3a,
		0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6, 0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a,
	};
	static const uint8_t sig[64] = {
		0xe5, 0x56, 0x43, 0x00, 0xc3, 0x60, 0xac, 0x72, 0x90, 0x86, 0xe2, 0xcc, 0x80, 0x6e, 0x82, 0x8a,
		0x84, 0x87, 0x7f, 0x1e, 0xb8, 0xe5, 0xd9, 0x74, 0xd8, 0x73, 0xe0, 0x65, 0x22, 0x49, 0x01, 0x55,
		0x5f, 0xb8, 0x82, 0x15, 0x90, 0xa3, 0x3b, 0xac, 0xc6, 0x1e, 0x39, 0x70, 0x1c, 0xf9, 0xb4, 0x6b,
		0xd2, 0x5b, 0xf5, 0xf0, 0x59, 0x5b, 0xbe, 0x24, 0x65, 0x51, 0x41, 0x43, 0x8e, 0x7a, 0x10, 0x0b,
	};
	if (want_bench(cfg, "ed25519_verify")) {
		if (hw_ed25519_verify(sig, (const uint8_t *)"", 0, pub) != 0) {
			fprintf(stderr, "bench: hw_ed25519_verify RFC 8032 check failed\n");
			exit(1);
		}
		uint64_t iters = 0, batch = 16;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				int rc = hw_ed25519_verify(sig, (const uint8_t *)"", 0, pub);
				g_sink += (uint64_t)(rc == 0);
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double ops_s = (double)iters / ((double)dt * 1e-9);
		double us_op = (double)dt * 1e-3 / (double)iters;
		report_result(cfg, "ed25519_verify", "ops/s", ops_s, us_op, "us/op");
	}
#if defined(HW_BENCH_HAVE_DLOPEN)
	if (ossl->ok && want_bench(cfg, "openssl_ed25519_verify")) {
		ossl_pkey *pk = ossl->pkey_raw_pub(OSSL_EVP_PKEY_ED25519, NULL, pub, sizeof(pub));
		ossl_md_ctx *mctx = ossl->md_ctx_new();
		if (!pk || !mctx || ossl->dv_init(mctx, NULL, NULL, NULL, pk) != 1 ||
		    ossl->dv(mctx, sig, sizeof(sig), (const unsigned char *)"", 0) != 1) {
			fprintf(stderr, "bench: openssl ed25519_verify setup failed\n");
			if (mctx) ossl->md_ctx_free(mctx);
			if (pk) ossl->pkey_free(pk);
			exit(1);
		}
		uint64_t iters = 0, batch = 16;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				if (ossl->dv_init(mctx, NULL, NULL, NULL, pk) != 1 ||
				    ossl->dv(mctx, sig, sizeof(sig), (const unsigned char *)"", 0) != 1) {
					fprintf(stderr, "bench: openssl ed25519_verify failed\n");
					exit(1);
				}
				g_sink += 1;
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double ops_s = (double)iters / ((double)dt * 1e-9);
		double us_op = (double)dt * 1e-3 / (double)iters;
		report_result(cfg, "openssl_ed25519_verify", "ops/s", ops_s, us_op, "us/op");
		ossl->md_ctx_free(mctx);
		ossl->pkey_free(pk);
	}
#else
	(void)ossl;
#endif
}

/* ---------- TLS 1.3 16 KiB record framing + seal/open benchmark ---------- */

static void bench_tls13_record_16k(const bench_cfg *cfg, const uint8_t *pt, uint8_t *rec, uint8_t *dec,
                                   const ossl_api *ossl) {
	static const size_t pt_len = 16384u;
	static const size_t inner_len = 16384u + 1u;
	static const size_t ct_len = 16384u + 1u + HW_AEAD_TAG;
	uint8_t key[32], iv[HW_AEAD_NONCE], nonce[HW_AEAD_NONCE];
	fill_pattern(key, sizeof(key), 0x31415926u);
	fill_pattern(iv, sizeof(iv), 0x27182818u);

	hw_aes128gcm g128;
	hw_aes256gcm g256;
	hw_aes128gcm_init(&g128, key);
	hw_aes256gcm_init(&g256, key);

	static const char *const cnames[3] = {"aes128gcm", "aes256gcm", "chacha20"};
	for (int ci = 0; ci < 3; ci++) {
		char name[80];
		uint64_t seq = 0;
		uint64_t batch = 64;

		snprintf(name, sizeof(name), "tls13_record_16k_seal_%s", cnames[ci]);
		if (want_bench(cfg, name)) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					rec[0] = 23u;
					rec[1] = 0x03u;
					rec[2] = 0x03u;
					rec[3] = (uint8_t)(ct_len >> 8);
					rec[4] = (uint8_t)(ct_len & 0xffu);
					rec[5 + pt_len] = 23u;
					bench_build_nonce(iv, seq++, nonce);
					hw_aead_piece piece = {.at = 0, .len = pt_len, .src = pt};
					if (ci == 0) {
						hw_aes128gcm_seal_pieces(&g128, nonce, rec, 5, rec + 5, inner_len, &piece, 1);
					} else if (ci == 1) {
						hw_aes256gcm_seal_pieces(&g256, nonce, rec, 5, rec + 5, inner_len, &piece, 1);
					} else {
						hw_chacha20poly1305_seal_pieces(key, nonce, rec, 5, rec + 5, inner_len, &piece, 1);
					}
					g_sink += rec[5 + pt_len + 1];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)pt_len) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}

		/* Prepare valid record for open verification + benchmark. */
		rec[0] = 23u;
		rec[1] = 0x03u;
		rec[2] = 0x03u;
		rec[3] = (uint8_t)(ct_len >> 8);
		rec[4] = (uint8_t)(ct_len & 0xffu);
		rec[5 + pt_len] = 23u;
		uint64_t open_seq = 42u;
		bench_build_nonce(iv, open_seq, nonce);
		hw_aead_piece piece = {.at = 0, .len = pt_len, .src = pt};
		if (ci == 0) {
			hw_aes128gcm_seal_pieces(&g128, nonce, rec, 5, rec + 5, inner_len, &piece, 1);
		} else if (ci == 1) {
			hw_aes256gcm_seal_pieces(&g256, nonce, rec, 5, rec + 5, inner_len, &piece, 1);
		} else {
			hw_chacha20poly1305_seal_pieces(key, nonce, rec, 5, rec + 5, inner_len, &piece, 1);
		}

		snprintf(name, sizeof(name), "tls13_record_16k_open_%s", cnames[ci]);
		if (want_bench(cfg, name)) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					bench_build_nonce(iv, open_seq, nonce);
					int rc = -1;
					if (ci == 0) {
						rc = hw_aes128gcm_open(&g128, nonce, rec, 5, rec + 5, ct_len, dec);
					} else if (ci == 1) {
						rc = hw_aes256gcm_open(&g256, nonce, rec, 5, rec + 5, ct_len, dec);
					} else {
						rc = hw_chacha20poly1305_open(key, nonce, rec, 5, rec + 5, ct_len, dec);
					}
					if (rc != 0 || dec[pt_len] != 23u) {
						fprintf(stderr, "bench: tls13_record_16k_open_%s failed\n", cnames[ci]);
						exit(1);
					}
					size_t end = inner_len;
					while (end > 0 && dec[end - 1] == 0) end--;
					g_sink += end + dec[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)pt_len) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}

#if defined(HW_BENCH_HAVE_DLOPEN)
		if (ossl->ok) {
			const ossl_cipher *cipher = (ci == 0) ? ossl->aes_128_gcm()
			                                      : (ci == 1 ? ossl->aes_256_gcm() : ossl->chacha20_poly1305());
			ossl_cipher_ctx *ctx = ossl->c_ctx_new();
			if (!ctx || !cipher) {
				fprintf(stderr, "bench: openssl cipher ctx init failed\n");
				exit(1);
			}
			uint8_t *ossl_pt = dec + inner_len + 64u;
			memcpy(ossl_pt, pt, pt_len);
			ossl_pt[pt_len] = 23u;

			snprintf(name, sizeof(name), "openssl_tls13_record_16k_seal_%s", cnames[ci]);
			if (want_bench(cfg, name)) {
				if (ossl->enc_init(ctx, cipher, NULL, key, NULL) != 1 ||
				    ossl->c_ctx_ctrl(ctx, OSSL_CTRL_AEAD_SET_IVLEN, HW_AEAD_NONCE, NULL) != 1) {
					fprintf(stderr, "bench: openssl enc_init failed for %s\n", cnames[ci]);
					exit(1);
				}
				uint64_t oseq = 0;
				uint64_t iters = 0;
				uint64_t t0 = now_ns();
				do {
					for (uint64_t i = 0; i < batch; i++) {
						int outl = 0, finl = 0;
						rec[0] = 23u;
						rec[1] = 0x03u;
						rec[2] = 0x03u;
						rec[3] = (uint8_t)(ct_len >> 8);
						rec[4] = (uint8_t)(ct_len & 0xffu);
						bench_build_nonce(iv, oseq++, nonce);
						if (ossl->enc_init(ctx, NULL, NULL, NULL, nonce) != 1 ||
						    ossl->enc_upd(ctx, NULL, &outl, rec, 5) != 1 ||
						    ossl->enc_upd(ctx, rec + 5, &outl, ossl_pt, (int)inner_len) != 1 ||
						    ossl->enc_fin(ctx, rec + 5 + outl, &finl) != 1 ||
						    ossl->c_ctx_ctrl(ctx, OSSL_CTRL_AEAD_GET_TAG, HW_AEAD_TAG,
						                     rec + 5 + inner_len) != 1) {
							fprintf(stderr, "bench: openssl seal failed for %s\n", cnames[ci]);
							exit(1);
						}
						g_sink += rec[5 + pt_len + 1];
					}
					iters += batch;
				} while (now_ns() - t0 < cfg->target_ns);
				uint64_t dt = now_ns() - t0;
				double gbs = ((double)iters * (double)pt_len) / (double)dt;
				report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
			}

			/* Seal one record with OpenSSL for open benchmark. */
			{
				int outl = 0, finl = 0;
				rec[0] = 23u;
				rec[1] = 0x03u;
				rec[2] = 0x03u;
				rec[3] = (uint8_t)(ct_len >> 8);
				rec[4] = (uint8_t)(ct_len & 0xffu);
				bench_build_nonce(iv, open_seq, nonce);
				if (ossl->enc_init(ctx, cipher, NULL, key, nonce) != 1 ||
				    ossl->c_ctx_ctrl(ctx, OSSL_CTRL_AEAD_SET_IVLEN, HW_AEAD_NONCE, NULL) != 1 ||
				    ossl->enc_init(ctx, NULL, NULL, NULL, nonce) != 1 ||
				    ossl->enc_upd(ctx, NULL, &outl, rec, 5) != 1 ||
				    ossl->enc_upd(ctx, rec + 5, &outl, ossl_pt, (int)inner_len) != 1 ||
				    ossl->enc_fin(ctx, rec + 5 + outl, &finl) != 1 ||
				    ossl->c_ctx_ctrl(ctx, OSSL_CTRL_AEAD_GET_TAG, HW_AEAD_TAG, rec + 5 + inner_len) != 1) {
					fprintf(stderr, "bench: openssl setup seal failed for %s\n", cnames[ci]);
					exit(1);
				}
			}

			snprintf(name, sizeof(name), "openssl_tls13_record_16k_open_%s", cnames[ci]);
			if (want_bench(cfg, name)) {
				if (ossl->dec_init(ctx, cipher, NULL, key, NULL) != 1 ||
				    ossl->c_ctx_ctrl(ctx, OSSL_CTRL_AEAD_SET_IVLEN, HW_AEAD_NONCE, NULL) != 1) {
					fprintf(stderr, "bench: openssl dec_init failed for %s\n", cnames[ci]);
					exit(1);
				}
				uint64_t iters = 0;
				uint64_t t0 = now_ns();
				do {
					for (uint64_t i = 0; i < batch; i++) {
						int outl = 0, finl = 0;
						bench_build_nonce(iv, open_seq, nonce);
						if (ossl->dec_init(ctx, NULL, NULL, NULL, nonce) != 1 ||
						    ossl->dec_upd(ctx, NULL, &outl, rec, 5) != 1 ||
						    ossl->dec_upd(ctx, dec, &outl, rec + 5, (int)inner_len) != 1 ||
						    ossl->c_ctx_ctrl(ctx, OSSL_CTRL_AEAD_SET_TAG, HW_AEAD_TAG,
						                     rec + 5 + inner_len) != 1 ||
						    ossl->dec_fin(ctx, dec + outl, &finl) != 1) {
							fprintf(stderr, "bench: openssl open failed for %s\n", cnames[ci]);
							exit(1);
						}
						size_t end = inner_len;
						while (end > 0 && dec[end - 1] == 0) end--;
						g_sink += end + dec[0];
					}
					iters += batch;
				} while (now_ns() - t0 < cfg->target_ns);
				uint64_t dt = now_ns() - t0;
				double gbs = ((double)iters * (double)pt_len) / (double)dt;
				report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
			}
			ossl->c_ctx_free(ctx);
		}
#else
		(void)ossl;
#endif
	}
}

/* ---------- QUIC 1-RTT protect/unprotect/HP/key-update benchmark ---------- */

static void bench_quic_1rtt(const bench_cfg *cfg, const uint8_t *pt, uint8_t *pkt, uint8_t *work) {
	static const size_t payload_len = 1200u;
	static const size_t pn_offset = 1u + 8u; /* 1B short header + 8B DCID */
	static const size_t pn_len = 2u;
	uint8_t secret[32];
	fill_pattern(secret, sizeof(secret), 0xfeedfaceu);

	static const uint16_t ciphers[2] = {HW_TLS_CIPHER_AES128GCM, HW_TLS_CIPHER_CHACHA20};
	static const char *const cnames[2] = {"aes128gcm", "chacha20"};

	for (int ci = 0; ci < 2; ci++) {
		hw_qw_keys k;
		hw_qw_keys_from_secret(&k, ciphers[ci], secret);
		char name[80];
		uint64_t batch = 256;

		snprintf(name, sizeof(name), "quic_1rtt_protect_1200B_%s", cnames[ci]);
		if (want_bench(cfg, name)) {
			uint64_t pn = 1;
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					pkt[0] = 0x40u;
					memset(pkt + 1, 0xaa, 8);
					hw_aead_piece piece = {.at = 0, .len = payload_len, .src = pt};
					size_t n = hw_qw_protect_pieces(&k, pkt, pn_offset, pn_len, pn++, payload_len, &piece, 1);
					g_sink += n + pkt[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)payload_len) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}

		/* Build one valid protected packet for unprotect benchmark. */
		pkt[0] = 0x40u;
		memset(pkt + 1, 0xaa, 8);
		hw_aead_piece piece = {.at = 0, .len = payload_len, .src = pt};
		size_t plen = hw_qw_protect_pieces(&k, pkt, pn_offset, pn_len, 100u, payload_len, &piece, 1);

		snprintf(name, sizeof(name), "quic_1rtt_unprotect_1200B_%s", cnames[ci]);
		if (want_bench(cfg, name)) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < batch; i++) {
					memcpy(work, pkt, plen);
					uint64_t out_pn = 0;
					uint8_t *out_pl = NULL;
					size_t out_len = 0;
					int kp = 0;
					if (hw_qw_unprotect(&k, work, plen, pn_offset, 99, &out_pn, &out_pl, &out_len, &kp) != 0) {
						fprintf(stderr, "bench: hw_qw_unprotect_%s failed\n", cnames[ci]);
						exit(1);
					}
					g_sink += out_pn + out_len + out_pl[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double gbs = ((double)iters * (double)payload_len) / (double)dt;
			report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
		}

		snprintf(name, sizeof(name), "quic_keys_update_%s", cnames[ci]);
		if (want_bench(cfg, name)) {
			hw_qw_keys next;
			uint64_t iters = 0;
			uint64_t kb = 128;
			uint64_t t0 = now_ns();
			do {
				for (uint64_t i = 0; i < kb; i++) {
					hw_qw_keys_update(&next, &k);
					g_sink += next.iv[0];
				}
				iters += kb;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double ops_s = (double)iters / ((double)dt * 1e-9);
			double us_op = (double)dt * 1e-3 / (double)iters;
			report_result(cfg, name, "ops/s", ops_s, us_op, "us/op");
			hw_qw_keys_clear(&next);
		}

		hw_qw_keys_clear(&k);
	}
}

/* ---------- WebSocket unmask benchmark ---------- */

static void bench_ws_mask(const bench_cfg *cfg, uint8_t *buf) {
	static const size_t sizes[] = {128, 4096, 65536};
	const uint8_t mask[4] = {0x37u, 0xfau, 0x21u, 0x3du};
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "ws_mask_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		uint64_t batch = batch_for_size(sz);
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				hw_ws_mask(buf, sz, mask, 0);
				g_sink += buf[sz - 1];
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double gbs = ((double)iters * (double)sz) / (double)dt;
		report_result(cfg, name, "GB/s", gbs, 0.0, NULL);
	}
}

/* ---------- HTTP header-end scan benchmark ---------- */

static void bench_http_head_end(const bench_cfg *cfg) {
	static const size_t sizes[] = {128, 1024, 8192};
	uint8_t req[8192];
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "http_head_end_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		const char *hdr = "GET /wisp/ HTTP/1.1\r\nHost: example.org\r\nX-Pad: ";
		size_t hlen = strlen(hdr);
		memcpy(req, hdr, hlen);
		size_t fill_end = sz - 4;
		for (size_t p = hlen; p < fill_end; p++) {
			req[p] = (uint8_t)('a' + (p % 26));
		}
		for (size_t p = hlen + 48; p + 2 < fill_end; p += 50) {
			req[p] = '\r';
			req[p + 1] = '\n';
		}
		req[sz - 4] = '\r';
		req[sz - 3] = '\n';
		req[sz - 2] = '\r';
		req[sz - 1] = '\n';
		if (hw_http_head_end(req, sz, 0) != sz) {
			fprintf(stderr, "bench: hw_http_head_end verify failed at %zu\n", sz);
			exit(1);
		}
		uint64_t batch = (sz <= 128) ? 4096 : (sz <= 1024 ? 1024 : 256);
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				size_t end = hw_http_head_end(req, sz, 0);
				g_sink += end;
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double gbs = ((double)iters * (double)sz) / (double)dt;
		double ns_op = (double)dt / (double)iters;
		report_result(cfg, name, "GB/s", gbs, ns_op, "ns/op");
	}
}

/* ---------- QUIC varint benchmark ---------- */

static void bench_quic_varint(const bench_cfg *cfg) {
	static const uint64_t vals[4] = {
		0x25ull,               /* 1 byte */
		0x3bbdull,             /* 2 bytes */
		0x1d7f3e7aull,         /* 4 bytes */
		0x1122334455667788ull, /* 8 bytes */
	};
	static const size_t lens[4] = {1, 2, 4, 8};
	uint8_t enc[4][8];
	for (size_t k = 0; k < 4; k++) {
		size_t w = hw_qw_varint_put(enc[k], sizeof(enc[k]), vals[k]);
		uint64_t out = 0;
		size_t r = hw_qw_varint_get(enc[k], w, &out);
		if (w != lens[k] || r != lens[k] || out != vals[k]) {
			fprintf(stderr, "bench: quic varint verify failed for %zuB\n", lens[k]);
			exit(1);
		}
	}

	if (want_bench(cfg, "quic_varint_encode")) {
		uint8_t tmp[64];
		for (size_t k = 0; k < 4; k++) {
			char name[64];
			snprintf(name, sizeof(name), "quic_varint_encode_%zuB", lens[k]);
			if (!want_bench(cfg, name))
				continue;
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			const uint64_t batch = 8192;
			do {
				for (uint64_t i = 0; i < batch; i++) {
					uint64_t v = vals[k] ^ (i & 0x1full);
					touch_mem(tmp);
					size_t w = hw_qw_varint_put(tmp, 8, v);
					g_sink += w + tmp[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double mops = ((double)iters * 1e-6) / ((double)dt * 1e-9);
			report_result(cfg, name, "Mops/s", mops, 0.0, NULL);
		}
		if (want_bench(cfg, "quic_varint_encode_mix")) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			const uint64_t batch = 8192;
			do {
				for (uint64_t i = 0; i < batch; i++) {
					uint64_t v = vals[i & 3u] ^ (i & 0x1fu);
					touch_mem(tmp);
					size_t w = hw_qw_varint_put(tmp, 8, v);
					g_sink += w + tmp[0];
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double mops = ((double)iters * 1e-6) / ((double)dt * 1e-9);
			report_result(cfg, "quic_varint_encode_mix", "Mops/s", mops, 0.0, NULL);
		}
	}

	if (want_bench(cfg, "quic_varint_decode")) {
		for (size_t k = 0; k < 4; k++) {
			char name[64];
			snprintf(name, sizeof(name), "quic_varint_decode_%zuB", lens[k]);
			if (!want_bench(cfg, name))
				continue;
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			const uint64_t batch = 8192;
			do {
				for (uint64_t i = 0; i < batch; i++) {
					uint64_t out = 0;
					touch_mem(enc[k]);
					size_t r = hw_qw_varint_get(enc[k], 8, &out);
					g_sink += r + out;
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double mops = ((double)iters * 1e-6) / ((double)dt * 1e-9);
			report_result(cfg, name, "Mops/s", mops, 0.0, NULL);
		}
		if (want_bench(cfg, "quic_varint_decode_mix")) {
			uint64_t iters = 0;
			uint64_t t0 = now_ns();
			const uint64_t batch = 8192;
			do {
				for (uint64_t i = 0; i < batch; i++) {
					uint64_t out = 0;
					touch_mem(enc[i & 3u]);
					size_t r = hw_qw_varint_get(enc[i & 3u], 8, &out);
					g_sink += r + out;
				}
				iters += batch;
			} while (now_ns() - t0 < cfg->target_ns);
			uint64_t dt = now_ns() - t0;
			double mops = ((double)iters * 1e-6) / ((double)dt * 1e-9);
			report_result(cfg, "quic_varint_decode_mix", "Mops/s", mops, 0.0, NULL);
		}
	}
}

/* ---------- hw_buf alloc-free churn benchmark ---------- */

static void bench_buf_churn(const bench_cfg *cfg, const uint8_t *pt) {
	static const size_t sizes[] = {64, 1400, 16384};
	hw_buf ring[64];
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "hw_buf_churn_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
		for (size_t r = 0; r < 64; r++)
			hw_buf_init(&ring[r]);
		uint64_t batch = (sz <= 1400) ? 2048 : 512;
		uint64_t iters = 0;
		uint64_t t0 = now_ns();
		do {
			for (uint64_t i = 0; i < batch; i++) {
				hw_buf *b = &ring[i & 63u];
				hw_buf_init(b);
				if (hw_buf_append(b, pt + (i & 31u), sz) != 0) {
					fprintf(stderr, "bench: hw_buf_append failed\n");
					exit(1);
				}
				touch_mem(b->data);
				g_sink += hw_buf_avail(b) + hw_buf_head(b)[0];
				hw_buf_consume(b, sz);
				hw_buf_free(b);
			}
			iters += batch;
		} while (now_ns() - t0 < cfg->target_ns);
		uint64_t dt = now_ns() - t0;
		double mops = ((double)iters * 1e-6) / ((double)dt * 1e-9);
		report_result(cfg, name, "Mops/s", mops, 0.0, NULL);
	}
}

int main(int argc, char **argv) {
	bench_cfg cfg = {
		.csv = 0,
		.target_ns = 120000000ull, /* 120 ms per benchmark */
		.only = NULL,
	};
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--csv") == 0) {
			cfg.csv = 1;
		} else if (strcmp(argv[i], "--min-ms") == 0 && i + 1 < argc) {
			double ms = atof(argv[++i]);
			if (ms < 10.0)
				ms = 10.0;
			cfg.target_ns = (uint64_t)(ms * 1e6);
		} else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc) {
			cfg.only = argv[++i];
		} else {
			fprintf(stderr, "usage: %s [--csv] [--min-ms MS] [--only SUBSTR]\n", argv[0]);
			return 2;
		}
	}

	ossl_api ossl;
	ossl_load(&ossl);
	char cpu[256], load[128];
	read_cpu_model(cpu, sizeof(cpu));
	read_loadavg(load, sizeof(load));
	const char *ossl_ver = "unavailable";
#if defined(HW_BENCH_HAVE_DLOPEN)
	if (ossl.ok) ossl_ver = ossl.version(OSSL_VERSION_STRING);
#endif
	if (cfg.csv) {
		printf("# cpu=%s\n# loadavg_start=%s\n# aes128gcm_hw=%d\n# openssl=%s\n", cpu, load, hw_aes128gcm_hw(),
		       ossl_ver);
	} else {
		printf("CPU: %s\nLoadavg (start): %s\nhw_aes128gcm_hw: %d\nOpenSSL: %s\n", cpu, load, hw_aes128gcm_hw(),
		       ossl_ver);
		printf("---------------------------------------------------------------------\n");
	}

	uint8_t *pt = (uint8_t *)malloc(MAX_BUF);
	uint8_t *ct = (uint8_t *)malloc(MAX_BUF);
	uint8_t *dec = (uint8_t *)malloc(MAX_BUF);
	if (!pt || !ct || !dec) {
		fprintf(stderr, "bench: malloc failed\n");
		free(pt);
		free(ct);
		free(dec);
		return 1;
	}
	fill_pattern(pt, MAX_BUF, 0x13579bdfu);
	memset(ct, 0, MAX_BUF);
	memset(dec, 0, MAX_BUF);

	bench_x25519(&cfg);
	bench_p256(&cfg);
	bench_aes_gcm(&cfg, pt, ct, dec);
	bench_chacha(&cfg, pt, ct, dec);
	bench_sha256(&cfg, pt, &ossl);
	bench_sha1(&cfg, pt);
	bench_sha512(&cfg, pt);
	bench_blake2b(&cfg, pt);
	bench_base64(&cfg, pt);
	bench_base64_decode(&cfg, pt);
	bench_ed25519_verify(&cfg, &ossl);
	bench_tls13_record_16k(&cfg, pt, ct, dec, &ossl);
	bench_quic_1rtt(&cfg, pt, ct, dec);
	bench_ws_mask(&cfg, pt);
	bench_http_head_end(&cfg);
	bench_quic_varint(&cfg);
	bench_buf_churn(&cfg, pt);
	ossl_close(&ossl);

	read_loadavg(load, sizeof(load));
	if (cfg.csv)
		printf("# loadavg_end=%s\n", load);
	else
		printf("---------------------------------------------------------------------\nLoadavg (end): %s\n", load);

	free(pt);
	free(ct);
	free(dec);
	if (g_escape) g_sink += (uint64_t)(uintptr_t)g_escape;
	return 0;
}
