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

/* ---------- SHA-256 benchmark ---------- */

static void bench_sha256(const bench_cfg *cfg, const uint8_t *pt) {
	static const size_t sizes[] = {64, 1024, 65536};
	uint8_t digest[HW_SHA256_LEN];
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		size_t sz = sizes[si];
		char name[64];
		snprintf(name, sizeof(name), "sha256_%zuB", sz);
		if (!want_bench(cfg, name))
			continue;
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

static void bench_ed25519_verify(const bench_cfg *cfg) {
	if (!want_bench(cfg, "ed25519_verify"))
		return;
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

	char cpu[256], load[128];
	read_cpu_model(cpu, sizeof(cpu));
	read_loadavg(load, sizeof(load));
	if (cfg.csv) {
		printf("# cpu=%s\n# loadavg_start=%s\n# aes128gcm_hw=%d\n", cpu, load, hw_aes128gcm_hw());
	} else {
		printf("CPU: %s\nLoadavg (start): %s\nhw_aes128gcm_hw: %d\n", cpu, load, hw_aes128gcm_hw());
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
	bench_sha256(&cfg, pt);
	bench_sha1(&cfg, pt);
	bench_sha512(&cfg, pt);
	bench_blake2b(&cfg, pt);
	bench_base64(&cfg, pt);
	bench_base64_decode(&cfg, pt);
	bench_ed25519_verify(&cfg);
	bench_ws_mask(&cfg, pt);
	bench_http_head_end(&cfg);
	bench_quic_varint(&cfg);
	bench_buf_churn(&cfg, pt);

	read_loadavg(load, sizeof(load));
	if (cfg.csv)
		printf("# loadavg_end=%s\n", load);
	else
		printf("---------------------------------------------------------------------\nLoadavg (end): %s\n", load);

	free(pt);
	free(ct);
	free(dec);
	return 0;
}
