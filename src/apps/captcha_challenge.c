/*
 * apps/captcha_challenge.c - Captcha challenge families, envelope, anti-scraping image tokens,
 * adaptive difficulty scaling, and constant-time server-side verification for holyWisp.
 */
#include "captcha_challenge.h"

#include "holywisp/aead.h"
#include "holywisp/hw.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CAPTCHA_REPLAY_RING_SIZE 8192u
#define CAPTCHA_REPLAY_BUCKETS   16384u
#define CAPTCHA_CLIENT_RING_SIZE 2048u
#define CAPTCHA_CLIENT_BUCKETS   4096u
#define CAPTCHA_SECRET_MAX       256u
#define CAPTCHA_IMAGE_PREFIX     "/captcha/image/"
#define CAPTCHA_IMAGE_PREFIX_LEN 15u

typedef struct captcha_replay_slot {
	uint8_t id[HW_CAPTCHA_ID_LEN];
	int64_t expires_at;
	uint32_t hash;
	uint8_t used;
} captcha_replay_slot;

typedef struct captcha_client_slot {
	uint8_t key_hash[16];
	uint32_t attempts;
	uint32_t failures;
	uint32_t consecutive_failures;
	int64_t last_seen;
	int64_t locked_until;
	uint32_t hash;
	uint8_t used;
} captcha_client_slot;

struct hw_captcha_store {
	uint8_t secret[CAPTCHA_SECRET_MAX];
	size_t secret_len;
	int64_t default_ttl_s;
	uint32_t default_max_attempts;
	uint32_t max_bot_score;
	uint32_t min_solve_ms;
	uint32_t default_pow_bits;
	uint32_t lockout_threshold;
	int64_t lockout_base_s;
	int64_t (*clock_sec)(void *ud);
	void *clock_ud;
	pthread_mutex_t mu;
	captcha_replay_slot replay_ring[CAPTCHA_REPLAY_RING_SIZE];
	int32_t replay_buckets[CAPTCHA_REPLAY_BUCKETS];
	size_t replay_tombstones;
	size_t replay_cursor;
	captcha_client_slot client_ring[CAPTCHA_CLIENT_RING_SIZE];
	int32_t client_buckets[CAPTCHA_CLIENT_BUCKETS];
	size_t client_tombstones;
	size_t client_cursor;
};

// Visually similar decoy pairs for HW_CAPTCHA_FAMILY_DOT_TARGET (indexed by target shape).
static const uint8_t SIMILAR_DECOY[HW_CAPTCHA_SHAPE_COUNT][2] = {
    {HW_CAPTCHA_SHAPE_RING, HW_CAPTCHA_SHAPE_DOT},     // circle -> ring / dot
    {HW_CAPTCHA_SHAPE_CIRCLE, HW_CAPTCHA_SHAPE_ARC},   // ring -> circle / arc
    {HW_CAPTCHA_SHAPE_TRIANGLE, HW_CAPTCHA_SHAPE_BAR}, // square -> triangle / bar
    {HW_CAPTCHA_SHAPE_SQUARE, HW_CAPTCHA_SHAPE_ARC},   // triangle -> square / arc
    {HW_CAPTCHA_SHAPE_BAR, HW_CAPTCHA_SHAPE_SQUARE},   // cross -> bar / square
    {HW_CAPTCHA_SHAPE_RING, HW_CAPTCHA_SHAPE_CIRCLE},  // arc -> ring / circle
    {HW_CAPTCHA_SHAPE_CROSS, HW_CAPTCHA_SHAPE_SQUARE}, // bar -> cross / square
    {HW_CAPTCHA_SHAPE_CIRCLE, HW_CAPTCHA_SHAPE_RING},  // dot -> circle / ring
};

static int64_t store_now_sec(const hw_captcha_store *st) {
	if (st && st->clock_sec) return st->clock_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static void hex_encode_lower(const uint8_t *in, size_t len, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		out[i * 2] = hex[in[i] >> 4];
		out[i * 2 + 1] = hex[in[i] & 0x0fu];
	}
	out[len * 2] = '\0';
}

static const int8_t CAPTCHA_HEX_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int hex_decode_exact(const char *hex, uint8_t *out, size_t out_len) {
	if (!hex || !out) return -1;
	for (size_t i = 0; i < out_len; i++) {
		int hi = CAPTCHA_HEX_VAL[(unsigned char)hex[i * 2]];
		int lo = CAPTCHA_HEX_VAL[(unsigned char)hex[i * 2 + 1]];
		if ((hi | lo) < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return hex[out_len * 2] == '\0' ? 0 : -1;
}

static uint64_t splitmix64_next(uint64_t *state) {
	uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return z ^ (z >> 31);
}

static void shuffle_u8(uint8_t *arr, size_t n, uint64_t *rng) {
	for (size_t i = n; i > 1; i--) {
		size_t j = (size_t)(splitmix64_next(rng) % i);
		uint8_t tmp = arr[i - 1];
		arr[i - 1] = arr[j];
		arr[j] = tmp;
	}
}

static void sort_u8(uint8_t *arr, size_t n) {
	for (size_t i = 1; i < n; i++) {
		uint8_t key = arr[i];
		size_t j = i;
		while (j > 0 && arr[j - 1] > key) {
			arr[j] = arr[j - 1];
			j--;
		}
		arr[j] = key;
	}
}

static void hash_client_key(const char *client_key, uint8_t out16[16]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(client_key, strlen(client_key), digest);
	memcpy(out16, digest, 16);
}

static uint32_t client_slot_difficulty(const captcha_client_slot *slot) {
	if (!slot || !slot->used || slot->attempts == 0) return 20u;
	uint32_t rate_pct = (uint32_t)(((uint64_t)slot->failures * 100ULL) / slot->attempts);
	uint32_t diff = 20u + (rate_pct * 60u) / 100u + slot->consecutive_failures * 8u;
	if (diff > HW_CAPTCHA_DIFFICULTY_MAX) diff = HW_CAPTCHA_DIFFICULTY_MAX;
	return diff;
}

static size_t fmt_u64_dec(char *dst, uint64_t v) {
	char tmp[24];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	for (size_t i = 0; i < n; i++) dst[i] = tmp[n - 1u - i];
	return n;
}

static size_t fmt_i64_dec(char *dst, int64_t v) {
	if (v < 0) {
		*dst = '-';
		return 1u + fmt_u64_dec(dst + 1, (uint64_t)(-(v + 1)) + 1u);
	}
	return fmt_u64_dec(dst, (uint64_t)v);
}

static void compute_solution_hash(const hw_captcha_store *st, const char id_hex[HW_CAPTCHA_ID_HEX_LEN],
                                  hw_captcha_family family, const uint8_t *canonical, size_t count,
                                  uint8_t out[HW_CAPTCHA_HASH_LEN]) {
	char msg[128];
	size_t pos = 0;
	memcpy(msg + pos, "sol:", 4);
	pos += 4;
	size_t idlen = strlen(id_hex);
	if (idlen > 64) idlen = 64;
	memcpy(msg + pos, id_hex, idlen);
	pos += idlen;
	msg[pos++] = ':';
	pos += fmt_u64_dec(msg + pos, (uint64_t)family);
	msg[pos++] = ':';
	pos += fmt_u64_dec(msg + pos, (uint64_t)count);
	msg[pos++] = ':';
	for (size_t i = 0; i < count && pos + 5 < sizeof(msg); i++) {
		if (i > 0) msg[pos++] = ',';
		pos += fmt_u64_dec(msg + pos, (uint64_t)canonical[i]);
	}
	hw_hmac_sha256(st->secret, st->secret_len, msg, pos, out);
}

static void compute_image_sig(const hw_captcha_store *st, const char id_hex[HW_CAPTCHA_ID_HEX_LEN], int64_t expires_at,
                              uint8_t out[HW_SHA256_LEN]) {
	char msg[128];
	size_t pos = 0;
	memcpy(msg + pos, "img:", 4);
	pos += 4;
	size_t idlen = strlen(id_hex);
	if (idlen > 64) idlen = 64;
	memcpy(msg + pos, id_hex, idlen);
	pos += idlen;
	msg[pos++] = ':';
	pos += fmt_i64_dec(msg + pos, expires_at);
	hw_hmac_sha256(st->secret, st->secret_len, msg, pos, out);
}

static void compute_envelope_sig(const hw_captcha_store *st, const char id_hex[HW_CAPTCHA_ID_HEX_LEN],
                                 hw_captcha_family family, uint32_t difficulty, int64_t created_at, int64_t expires_at,
                                 uint8_t out[HW_SHA256_LEN]) {
	char msg[160];
	int n = snprintf(msg, sizeof(msg), "ch:%s:%u:%u:%lld:%lld", id_hex, (unsigned)family, difficulty,
	                 (long long)created_at, (long long)expires_at);
	hw_hmac_sha256(st->secret, st->secret_len, msg, (size_t)(n > 0 ? n : 0), out);
}

static int pow_has_leading_zeros(const char *ray_id, const char *nonce, uint64_t counter, uint32_t bits) {
	if (bits == 0) return 1;
	if (bits > 256 || !ray_id || !nonce) return 0;
	char msg[128];
	int n = snprintf(msg, sizeof(msg), "%s:%s:%llu", ray_id, nonce, (unsigned long long)counter);
	if (n <= 0 || (size_t)n >= sizeof(msg)) return 0;
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(msg, (size_t)n, digest);
	uint32_t full_bytes = bits / 8u;
	uint32_t rem_bits = bits % 8u;
	for (uint32_t i = 0; i < full_bytes; i++) {
		if (digest[i] != 0) return 0;
	}
	if (rem_bits > 0) {
		uint8_t mask = (uint8_t)(0xffu << (8u - rem_bits));
		if ((digest[full_bytes] & mask) != 0) return 0;
	}
	return 1;
}

static uint32_t hash_bytes_16(const uint8_t b[16]) {
	uint32_t h;
	memcpy(&h, b, sizeof(h));
	h ^= (h >> 16);
	h *= 0x7feb352du;
	h ^= (h >> 15);
	return h;
}

static void store_rehash_replay_locked(hw_captcha_store *st) {
	for (size_t i = 0; i < CAPTCHA_REPLAY_BUCKETS; i++) st->replay_buckets[i] = -1;
	st->replay_tombstones = 0;
	for (size_t i = 0; i < CAPTCHA_REPLAY_RING_SIZE; i++) {
		if (!st->replay_ring[i].used) continue;
		size_t idx = st->replay_ring[i].hash & (CAPTCHA_REPLAY_BUCKETS - 1u);
		while (st->replay_buckets[idx] != -1) idx = (idx + 1u) & (CAPTCHA_REPLAY_BUCKETS - 1u);
		st->replay_buckets[idx] = (int32_t)i;
	}
}

static void store_rehash_client_locked(hw_captcha_store *st) {
	for (size_t i = 0; i < CAPTCHA_CLIENT_BUCKETS; i++) st->client_buckets[i] = -1;
	st->client_tombstones = 0;
	for (size_t i = 0; i < CAPTCHA_CLIENT_RING_SIZE; i++) {
		if (!st->client_ring[i].used) continue;
		size_t idx = st->client_ring[i].hash & (CAPTCHA_CLIENT_BUCKETS - 1u);
		while (st->client_buckets[idx] != -1) idx = (idx + 1u) & (CAPTCHA_CLIENT_BUCKETS - 1u);
		st->client_buckets[idx] = (int32_t)i;
	}
}

static int store_is_replayed_locked(const hw_captcha_store *st, const uint8_t id[HW_CAPTCHA_ID_LEN]) {
	uint32_t h = hash_bytes_16(id);
	size_t base = h & (CAPTCHA_REPLAY_BUCKETS - 1u);
	for (size_t step = 0; step < CAPTCHA_REPLAY_BUCKETS; step++) {
		int32_t ent = st->replay_buckets[(base + step) & (CAPTCHA_REPLAY_BUCKETS - 1u)];
		if (ent == -1) return 0;
		if (ent == -2) continue;
		const captcha_replay_slot *slot = &st->replay_ring[ent];
		if (slot->used && slot->hash == h && hw_ct_equal(slot->id, id, HW_CAPTCHA_ID_LEN)) {
			return 1;
		}
	}
	return 0;
}

static void store_record_replay_locked(hw_captcha_store *st, const uint8_t id[HW_CAPTCHA_ID_LEN], int64_t expires_at) {
	size_t idx = st->replay_cursor % CAPTCHA_REPLAY_RING_SIZE;
	captcha_replay_slot *slot = &st->replay_ring[idx];
	if (slot->used) {
		size_t eb = slot->hash & (CAPTCHA_REPLAY_BUCKETS - 1u);
		for (size_t step = 0; step < CAPTCHA_REPLAY_BUCKETS; step++) {
			size_t pos = (eb + step) & (CAPTCHA_REPLAY_BUCKETS - 1u);
			if (st->replay_buckets[pos] == (int32_t)idx) {
				st->replay_buckets[pos] = -2;
				st->replay_tombstones++;
				break;
			}
			if (st->replay_buckets[pos] == -1) break;
		}
	}
	uint32_t h = hash_bytes_16(id);
	memcpy(slot->id, id, HW_CAPTCHA_ID_LEN);
	slot->expires_at = expires_at;
	slot->hash = h;
	slot->used = 1;
	st->replay_cursor++;
	if (st->replay_tombstones >= CAPTCHA_REPLAY_BUCKETS / 4u) {
		store_rehash_replay_locked(st);
	} else {
		size_t base = h & (CAPTCHA_REPLAY_BUCKETS - 1u);
		for (size_t step = 0; step < CAPTCHA_REPLAY_BUCKETS; step++) {
			size_t pos = (base + step) & (CAPTCHA_REPLAY_BUCKETS - 1u);
			if (st->replay_buckets[pos] < 0) {
				if (st->replay_buckets[pos] == -2 && st->replay_tombstones > 0) st->replay_tombstones--;
				st->replay_buckets[pos] = (int32_t)idx;
				break;
			}
		}
	}
}

static captcha_client_slot *store_find_client_locked(hw_captcha_store *st, const uint8_t key_hash[16], int create) {
	uint32_t h = hash_bytes_16(key_hash);
	size_t base = h & (CAPTCHA_CLIENT_BUCKETS - 1u);
	for (size_t step = 0; step < CAPTCHA_CLIENT_BUCKETS; step++) {
		int32_t ent = st->client_buckets[(base + step) & (CAPTCHA_CLIENT_BUCKETS - 1u)];
		if (ent == -1) break;
		if (ent == -2) continue;
		captcha_client_slot *slot = &st->client_ring[ent];
		if (slot->used && slot->hash == h && memcmp(slot->key_hash, key_hash, 16) == 0) {
			return slot;
		}
	}
	if (!create) return NULL;
	size_t idx = st->client_cursor % CAPTCHA_CLIENT_RING_SIZE;
	captcha_client_slot *slot = &st->client_ring[idx];
	if (slot->used) {
		size_t eb = slot->hash & (CAPTCHA_CLIENT_BUCKETS - 1u);
		for (size_t step = 0; step < CAPTCHA_CLIENT_BUCKETS; step++) {
			size_t pos = (eb + step) & (CAPTCHA_CLIENT_BUCKETS - 1u);
			if (st->client_buckets[pos] == (int32_t)idx) {
				st->client_buckets[pos] = -2;
				st->client_tombstones++;
				break;
			}
			if (st->client_buckets[pos] == -1) break;
		}
	}
	memset(slot, 0, sizeof(*slot));
	memcpy(slot->key_hash, key_hash, 16);
	slot->hash = h;
	slot->used = 1;
	st->client_cursor++;
	if (st->client_tombstones >= CAPTCHA_CLIENT_BUCKETS / 4u) {
		store_rehash_client_locked(st);
	} else {
		for (size_t step = 0; step < CAPTCHA_CLIENT_BUCKETS; step++) {
			size_t pos = (base + step) & (CAPTCHA_CLIENT_BUCKETS - 1u);
			if (st->client_buckets[pos] < 0) {
				if (st->client_buckets[pos] == -2 && st->client_tombstones > 0) st->client_tombstones--;
				st->client_buckets[pos] = (int32_t)idx;
				break;
			}
		}
	}
	return slot;
}

static void store_record_outcome_locked(hw_captcha_store *st, const char *client_key, int success, int64_t now) {
	if (!client_key || !*client_key) return;
	uint8_t kh[16];
	hash_client_key(client_key, kh);
	captcha_client_slot *slot = store_find_client_locked(st, kh, 1);
	slot->last_seen = now;
	// Decay counters periodically so a client can recover after prolonged good behaviour.
	if (slot->attempts >= 32u) {
		slot->attempts /= 2u;
		slot->failures /= 2u;
	}
	slot->attempts++;
	if (success) {
		slot->consecutive_failures = 0;
		slot->locked_until = 0;
	} else {
		slot->failures++;
		if (slot->consecutive_failures < 100u) slot->consecutive_failures++;
		if (st->lockout_threshold > 0 && slot->consecutive_failures >= st->lockout_threshold) {
			uint32_t exp_shift = slot->consecutive_failures - st->lockout_threshold;
			if (exp_shift > 5u) exp_shift = 5u;
			int64_t backoff = st->lockout_base_s * (1LL << exp_shift);
			if (backoff > 300) backoff = 300;
			slot->locked_until = now + backoff;
		}
	}
}

static int store_is_locked_out_locked(hw_captcha_store *st, const char *client_key, int64_t now) {
	if (!client_key || !*client_key || st->lockout_threshold == 0) return 0;
	uint8_t kh[16];
	hash_client_key(client_key, kh);
	captcha_client_slot *slot = store_find_client_locked(st, kh, 0);
	if (!slot || slot->locked_until == 0) return 0;
	return now < slot->locked_until;
}

void hw_captcha_store_config_default(hw_captcha_store_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->default_ttl_s = HW_CAPTCHA_DEFAULT_TTL_S;
	cfg->default_max_attempts = HW_CAPTCHA_DEFAULT_MAX_ATTEMPTS;
	cfg->max_bot_score = HW_CAPTCHA_DEFAULT_MAX_BOT_SCORE;
	cfg->min_solve_ms = HW_CAPTCHA_DEFAULT_MIN_SOLVE_MS;
	cfg->default_pow_bits = HW_CAPTCHA_DEFAULT_POW_BITS;
	cfg->lockout_threshold = HW_CAPTCHA_DEFAULT_LOCKOUT_FAILS;
	cfg->lockout_base_s = HW_CAPTCHA_DEFAULT_LOCKOUT_BASE;
}

hw_captcha_store *hw_captcha_store_create(const hw_captcha_store_config *cfg) {
	hw_captcha_store *st = calloc(1, sizeof(*st));
	if (!st) return NULL;

	hw_captcha_store_config def;
	hw_captcha_store_config_default(&def);
	const hw_captcha_store_config *c = cfg ? cfg : &def;

	if (c->secret && c->secret_len > 0) {
		size_t n = HW_MIN(c->secret_len, CAPTCHA_SECRET_MAX);
		memcpy(st->secret, c->secret, n);
		st->secret_len = n;
	} else {
		if (hw_sys_random(st->secret, 32) != 0) {
			free(st);
			return NULL;
		}
		st->secret_len = 32;
	}

	st->default_ttl_s = c->default_ttl_s > 0 ? c->default_ttl_s : HW_CAPTCHA_DEFAULT_TTL_S;
	st->default_max_attempts = c->default_max_attempts > 0 ? c->default_max_attempts : HW_CAPTCHA_DEFAULT_MAX_ATTEMPTS;
	st->max_bot_score = c->max_bot_score > 0 ? c->max_bot_score : HW_CAPTCHA_DEFAULT_MAX_BOT_SCORE;
	st->min_solve_ms = c->min_solve_ms;
	st->default_pow_bits = c->default_pow_bits > 0 ? c->default_pow_bits : HW_CAPTCHA_DEFAULT_POW_BITS;
	st->lockout_threshold = c->lockout_threshold;
	st->lockout_base_s = c->lockout_base_s > 0 ? c->lockout_base_s : HW_CAPTCHA_DEFAULT_LOCKOUT_BASE;
	st->clock_sec = c->clock_sec;
	st->clock_ud = c->clock_ud;

	if (pthread_mutex_init(&st->mu, NULL) != 0) {
		hw_memzero(st->secret, sizeof(st->secret));
		free(st);
		return NULL;
	}
	for (size_t i = 0; i < CAPTCHA_REPLAY_BUCKETS; i++) st->replay_buckets[i] = -1;
	for (size_t i = 0; i < CAPTCHA_CLIENT_BUCKETS; i++) st->client_buckets[i] = -1;
	return st;
}

void hw_captcha_store_free(hw_captcha_store *st) {
	if (!st) return;
	pthread_mutex_destroy(&st->mu);
	hw_memzero(st->secret, sizeof(st->secret));
	free(st);
}

void hw_captcha_difficulty_params_for(uint32_t difficulty, hw_captcha_difficulty_params *out_params) {
	if (!out_params) return;
	if (difficulty > HW_CAPTCHA_DIFFICULTY_MAX) difficulty = HW_CAPTCHA_DIFFICULTY_MAX;
	out_params->difficulty = difficulty;
	// Match count scales from 2 (easy) up to 6 (hard).
	out_params->match_count = 2u + (difficulty * 4u) / 100u;
	// Decoy similarity scales from 20 (easy) up to 90 (hard).
	out_params->decoy_similarity = 20u + (difficulty * 70u) / 100u;
	// Tile size shrinks from 96 px (easy) down to 64 px (hard).
	out_params->tile_size_px = 96u - (difficulty * 32u) / 100u;
	// Sequence length scales: 2 (<40), 3 (40..74), 4 (>=75).
	if (difficulty < 40u) {
		out_params->sequence_len = 2u;
	} else if (difficulty < 75u) {
		out_params->sequence_len = 3u;
	} else {
		out_params->sequence_len = 4u;
	}
	// Layered PoW bits scale from 16 (hardened baseline) up to 20.
	out_params->pow_bits = HW_CAPTCHA_DEFAULT_POW_BITS + (difficulty / 25u);
}

uint32_t hw_captcha_difficulty_for_client(hw_captcha_store *st, const char *client_key) {
	if (!st || !client_key || !*client_key) return 20u;
	uint8_t kh[16];
	hash_client_key(client_key, kh);
	pthread_mutex_lock(&st->mu);
	captcha_client_slot *slot = store_find_client_locked(st, kh, 0);
	uint32_t diff = client_slot_difficulty(slot);
	pthread_mutex_unlock(&st->mu);
	return diff;
}

void hw_captcha_record_outcome(hw_captcha_store *st, const char *client_key, int success) {
	if (!st || !client_key || !*client_key) return;
	int64_t now = store_now_sec(st);
	pthread_mutex_lock(&st->mu);
	store_record_outcome_locked(st, client_key, success, now);
	pthread_mutex_unlock(&st->mu);
}

int hw_captcha_client_stats_get(hw_captcha_store *st, const char *client_key, hw_captcha_client_stats *out_stats) {
	if (!st || !client_key || !*client_key || !out_stats) return -1;
	memset(out_stats, 0, sizeof(*out_stats));
	uint8_t kh[16];
	hash_client_key(client_key, kh);
	pthread_mutex_lock(&st->mu);
	captcha_client_slot *slot = store_find_client_locked(st, kh, 0);
	if (slot) {
		out_stats->attempts = slot->attempts;
		out_stats->failures = slot->failures;
		out_stats->consecutive_failures = slot->consecutive_failures;
		out_stats->failure_rate_pct = slot->attempts > 0
		                                  ? (uint32_t)(((uint64_t)slot->failures * 100ULL) / slot->attempts)
		                                  : 0u;
		out_stats->difficulty = client_slot_difficulty(slot);
		out_stats->locked_until = slot->locked_until;
	} else {
		out_stats->difficulty = 20u;
	}
	pthread_mutex_unlock(&st->mu);
	return 0;
}

int hw_captcha_is_replayed(hw_captcha_store *st, const uint8_t id[HW_CAPTCHA_ID_LEN]) {
	if (!st || !id) return 0;
	pthread_mutex_lock(&st->mu);
	int r = store_is_replayed_locked(st, id);
	pthread_mutex_unlock(&st->mu);
	return r;
}

int hw_captcha_issue(hw_captcha_store *st, const hw_captcha_issue_opts *opts, hw_captcha_challenge *out_ch) {
	if (!st || !out_ch) return -1;

	hw_captcha_issue_opts def;
	memset(&def, 0, sizeof(def));
	const hw_captcha_issue_opts *o = opts ? opts : &def;

	if ((unsigned)o->family >= HW_CAPTCHA_FAMILY_COUNT) return -1;
	if (o->has_match_count && o->match_count > HW_CAPTCHA_GRID_TILES) return -1;

	memset(out_ch, 0, sizeof(*out_ch));
	if (hw_sys_random(out_ch->id, HW_CAPTCHA_ID_LEN) != 0) return -1;
	hex_encode_lower(out_ch->id, HW_CAPTCHA_ID_LEN, out_ch->id_hex);

	// Derive private tile_seed from secret + challenge id so the seed is unguessable and never leaked.
	uint8_t seed_mac[HW_SHA256_LEN];
	char seed_msg[64];
	int seed_n = snprintf(seed_msg, sizeof(seed_msg), "seed:%s", out_ch->id_hex);
	hw_hmac_sha256(st->secret, st->secret_len, seed_msg, (size_t)(seed_n > 0 ? seed_n : 0), seed_mac);
	uint64_t tile_seed = 0;
	memcpy(&tile_seed, seed_mac, sizeof(tile_seed));
	hw_memzero(seed_mac, sizeof(seed_mac));

	uint32_t difficulty = o->has_difficulty ? o->difficulty : hw_captcha_difficulty_for_client(st, o->client_key);
	if (difficulty > HW_CAPTCHA_DIFFICULTY_MAX) difficulty = HW_CAPTCHA_DIFFICULTY_MAX;

	hw_captcha_difficulty_params dp;
	hw_captcha_difficulty_params_for(difficulty, &dp);
	if (dp.pow_bits < st->default_pow_bits) dp.pow_bits = st->default_pow_bits;

	int64_t now = store_now_sec(st);
	int64_t ttl = o->ttl_s > 0 ? o->ttl_s : st->default_ttl_s;

	out_ch->family = o->family;
	out_ch->created_at = now;
	out_ch->expires_at = now + ttl;
	out_ch->attempts = 0;
	out_ch->max_attempts = o->max_attempts > 0 ? o->max_attempts : st->default_max_attempts;
	out_ch->difficulty = difficulty;
	out_ch->store = st;

	out_ch->render.tile_seed = tile_seed;
	out_ch->render.decoy_similarity = (uint8_t)dp.decoy_similarity;
	out_ch->render.tile_size_px = (uint16_t)dp.tile_size_px;

	uint64_t rng = tile_seed;
	uint8_t perm[HW_CAPTCHA_GRID_TILES] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
	shuffle_u8(perm, HW_CAPTCHA_GRID_TILES, &rng);

	uint8_t answer[HW_CAPTCHA_MAX_ANSWER_LEN];
	size_t answer_len = 0;

	switch (o->family) {
	case HW_CAPTCHA_FAMILY_GRID_SELECT: {
		uint8_t target = (uint8_t)(splitmix64_next(&rng) % HW_CAPTCHA_SHAPE_COUNT);
		uint32_t matches = o->has_match_count ? o->match_count : dp.match_count;
		out_ch->render.target_shape = target;
		for (uint32_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) {
			uint8_t idx = perm[i];
			if (i < matches) {
				out_ch->render.tile_classes[idx] = target;
				answer[answer_len++] = idx;
			} else {
				// Pick a non-target decoy shape (bias toward similar decoys at higher difficulty).
				uint8_t decoy;
				if ((splitmix64_next(&rng) % 100u) < dp.decoy_similarity) {
					decoy = SIMILAR_DECOY[target][splitmix64_next(&rng) & 1u];
				} else {
					decoy = (uint8_t)((target + 1u + (splitmix64_next(&rng) % (HW_CAPTCHA_SHAPE_COUNT - 1u))) %
					                  HW_CAPTCHA_SHAPE_COUNT);
				}
				out_ch->render.tile_classes[idx] = decoy;
			}
		}
		sort_u8(answer, answer_len);
		snprintf(out_ch->payload.query, sizeof(out_ch->payload.query), "Select all tiles containing a %s",
		         hw_captcha_shape_str((hw_captcha_shape)target));
		out_ch->payload.expected_count = (uint8_t)answer_len;
		out_ch->payload.ordered = 0;
		break;
	}
	case HW_CAPTCHA_FAMILY_DOT_TARGET: {
		uint8_t target = (uint8_t)(splitmix64_next(&rng) % HW_CAPTCHA_SHAPE_COUNT);
		uint8_t decoy = SIMILAR_DECOY[target][splitmix64_next(&rng) & 1u];
		uint8_t target_idx = perm[0];
		out_ch->render.target_shape = target;
		for (uint32_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) {
			out_ch->render.tile_classes[i] = decoy;
		}
		out_ch->render.tile_classes[target_idx] = target;
		answer[0] = target_idx;
		answer_len = 1;
		snprintf(out_ch->payload.query, sizeof(out_ch->payload.query), "Select the tile containing the %s",
		         hw_captcha_shape_str((hw_captcha_shape)target));
		out_ch->payload.expected_count = 1;
		out_ch->payload.ordered = 0;
		break;
	}
	case HW_CAPTCHA_FAMILY_ODD_ONE_OUT: {
		uint8_t base = (uint8_t)(splitmix64_next(&rng) % HW_CAPTCHA_SHAPE_COUNT);
		uint8_t odd;
		if (dp.decoy_similarity >= 60u) {
			odd = SIMILAR_DECOY[base][splitmix64_next(&rng) & 1u];
		} else {
			odd = (uint8_t)((base + 1u + (splitmix64_next(&rng) % (HW_CAPTCHA_SHAPE_COUNT - 1u))) %
			                HW_CAPTCHA_SHAPE_COUNT);
		}
		uint8_t odd_idx = perm[0];
		out_ch->render.target_shape = odd;
		for (uint32_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) {
			out_ch->render.tile_classes[i] = base;
		}
		out_ch->render.tile_classes[odd_idx] = odd;
		answer[0] = odd_idx;
		answer_len = 1;
		snprintf(out_ch->payload.query, sizeof(out_ch->payload.query), "Select the tile that differs");
		out_ch->payload.expected_count = 1;
		out_ch->payload.ordered = 0;
		break;
	}
	case HW_CAPTCHA_FAMILY_SEQUENCE: {
		uint32_t seq_len = dp.sequence_len;
		if (seq_len < HW_CAPTCHA_SEQ_MIN) seq_len = HW_CAPTCHA_SEQ_MIN;
		if (seq_len > HW_CAPTCHA_SEQ_MAX) seq_len = HW_CAPTCHA_SEQ_MAX;

		uint8_t shapes[HW_CAPTCHA_SHAPE_COUNT] = {0, 1, 2, 3, 4, 5, 6, 7};
		shuffle_u8(shapes, HW_CAPTCHA_SHAPE_COUNT, &rng);

		out_ch->render.target_shape = shapes[0];
		out_ch->render.sequence_len = (uint8_t)seq_len;
		for (uint32_t i = 0; i < seq_len; i++) {
			uint8_t tile_idx = perm[i];
			out_ch->render.sequence_shapes[i] = shapes[i];
			out_ch->render.tile_classes[tile_idx] = shapes[i];
			answer[i] = tile_idx;
		}
		answer_len = seq_len;
		// Fill remaining tiles strictly with shapes not in the sequence so each step is unique.
		uint32_t decoy_pool = HW_CAPTCHA_SHAPE_COUNT - seq_len;
		for (uint32_t i = seq_len; i < HW_CAPTCHA_GRID_TILES; i++) {
			uint8_t decoy = shapes[seq_len + (splitmix64_next(&rng) % decoy_pool)];
			out_ch->render.tile_classes[perm[i]] = decoy;
		}
		int pos = snprintf(out_ch->payload.query, sizeof(out_ch->payload.query), "Select in order: ");
		for (uint32_t i = 0; i < seq_len && pos > 0 && (size_t)pos < sizeof(out_ch->payload.query); i++) {
			int w = snprintf(out_ch->payload.query + pos, sizeof(out_ch->payload.query) - (size_t)pos,
			                 i == 0 ? "%s" : ", then %s",
			                 hw_captcha_shape_str((hw_captcha_shape)out_ch->render.sequence_shapes[i]));
			if (w > 0) pos += w;
		}
		out_ch->payload.expected_count = (uint8_t)seq_len;
		out_ch->payload.ordered = 1;
		break;
	}
	case HW_CAPTCHA_FAMILY_COUNT:
	default:
		return -1;
	}

	compute_solution_hash(st, out_ch->id_hex, out_ch->family, answer, answer_len, out_ch->solution_hash);
	hw_memzero(answer, sizeof(answer));

	// Build signed, expiring, single-purpose image URL and estrogen-style envelope HMAC.
	uint8_t sig[HW_SHA256_LEN];
	char sig_hex[HW_CAPTCHA_SIG_HEX_LEN];
	compute_image_sig(st, out_ch->id_hex, out_ch->expires_at, sig);
	hex_encode_lower(sig, HW_SHA256_LEN, sig_hex);
	snprintf(out_ch->payload.image_ref, sizeof(out_ch->payload.image_ref), "%s%s?exp=%lld&sig=%s", CAPTCHA_IMAGE_PREFIX,
	         out_ch->id_hex, (long long)out_ch->expires_at, sig_hex);

	compute_envelope_sig(st, out_ch->id_hex, out_ch->family, out_ch->difficulty, out_ch->created_at, out_ch->expires_at,
	                     sig);
	hex_encode_lower(sig, HW_SHA256_LEN, out_ch->payload.envelope_sig);
	hw_memzero(sig, sizeof(sig));

	out_ch->payload.family = out_ch->family;
	out_ch->payload.grid_rows = HW_CAPTCHA_GRID_ROWS;
	out_ch->payload.grid_cols = HW_CAPTCHA_GRID_COLS;
	out_ch->payload.tile_size_px = out_ch->render.tile_size_px;
	out_ch->payload.difficulty = out_ch->difficulty;
	out_ch->payload.pow_bits = dp.pow_bits;
	out_ch->payload.max_attempts = out_ch->max_attempts;
	out_ch->payload.created_at = out_ch->created_at;
	out_ch->payload.expires_at = out_ch->expires_at;
	return 0;
}

static void fill_result(hw_captcha_verify_result *out, int accepted, hw_captcha_reason reason,
                        const hw_captcha_challenge *ch, uint32_t next_diff) {
	if (!out) return;
	out->accepted = accepted;
	out->reason = reason;
	out->attempts_used = ch ? ch->attempts : 0;
	out->attempts_remaining = (ch && ch->attempts < ch->max_attempts) ? (ch->max_attempts - ch->attempts) : 0;
	out->next_difficulty = next_diff;
}

int hw_captcha_verify(hw_captcha_challenge *ch, const hw_captcha_answer *answer,
                      const hw_captcha_client_facts *client_facts, hw_captcha_verify_result *out_result) {
	if (!ch || !ch->store || !answer) {
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_INVALID_INPUT, ch, 20u);
		return -1;
	}

	hw_captcha_store *st = ch->store;
	int64_t now = store_now_sec(st);
	const char *client_key = client_facts ? client_facts->client_key : NULL;

	// 1. Replay check (one-shot, remembered in store even if ch struct was copied) and lockout check.
	pthread_mutex_lock(&st->mu);
	int replayed = ch->solved || store_is_replayed_locked(st, ch->id);
	int locked_out = store_is_locked_out_locked(st, client_key, now);
	pthread_mutex_unlock(&st->mu);
	if (replayed) {
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_REPLAY, ch, hw_captcha_difficulty_for_client(st, client_key));
		return -1;
	}
	if (locked_out) {
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_LOCKED_OUT, ch, hw_captcha_difficulty_for_client(st, client_key));
		return -1;
	}

	// 2. Expiry check.
	if (now > ch->expires_at || now < ch->created_at) {
		ch->consumed = 1;
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_EXPIRED, ch, hw_captcha_difficulty_for_client(st, client_key));
		return -1;
	}

	// 3. Attempts limit check.
	if (ch->attempts >= ch->max_attempts || ch->consumed) {
		ch->consumed = 1;
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_ATTEMPTS_EXHAUSTED, ch,
		            hw_captcha_difficulty_for_client(st, client_key));
		return -1;
	}

	// 4. Optional server-derived client facts checks (server bot score, PoW, human timing).
	// NOTE: client_facts->client_reported_score is intentionally IGNORED (never trusted).
	if (client_facts) {
		if (client_facts->check_server_bot_score && client_facts->server_bot_score > st->max_bot_score) {
			ch->attempts++;
			if (ch->attempts >= ch->max_attempts) ch->consumed = 1;
			hw_captcha_record_outcome(st, client_key, 0);
			fill_result(out_result, 0, HW_CAPTCHA_REJECT_BOT_SCORE, ch,
			            hw_captcha_difficulty_for_client(st, client_key));
			return -1;
		}
		if (st->min_solve_ms > 0 && client_facts->elapsed_ms > 0 && client_facts->elapsed_ms < st->min_solve_ms) {
			ch->attempts++;
			if (ch->attempts >= ch->max_attempts) ch->consumed = 1;
			hw_captcha_record_outcome(st, client_key, 0);
			fill_result(out_result, 0, HW_CAPTCHA_REJECT_TOO_FAST, ch,
			            hw_captcha_difficulty_for_client(st, client_key));
			return -1;
		}
		if (client_facts->check_pow) {
			uint32_t bits = client_facts->pow_bits > 0 ? client_facts->pow_bits : ch->payload.pow_bits;
			if (!pow_has_leading_zeros(client_facts->pow_ray_id, client_facts->pow_nonce, client_facts->pow_counter,
			                           bits)) {
				ch->attempts++;
				if (ch->attempts >= ch->max_attempts) ch->consumed = 1;
				hw_captcha_record_outcome(st, client_key, 0);
				fill_result(out_result, 0, HW_CAPTCHA_REJECT_BAD_POW, ch,
				            hw_captcha_difficulty_for_client(st, client_key));
				return -1;
			}
		}
	}

	// 5. Answer syntax validation (bounds 0..8, no duplicate tile indices).
	if (answer->count > HW_CAPTCHA_MAX_ANSWER_LEN) {
		ch->attempts++;
		if (ch->attempts >= ch->max_attempts) ch->consumed = 1;
		hw_captcha_record_outcome(st, client_key, 0);
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_MALFORMED_ANSWER, ch,
		            hw_captcha_difficulty_for_client(st, client_key));
		return -1;
	}

	uint8_t canonical[HW_CAPTCHA_MAX_ANSWER_LEN];
	uint16_t seen_mask = 0;
	for (size_t i = 0; i < answer->count; i++) {
		uint8_t idx = answer->indices[i];
		if (idx >= HW_CAPTCHA_GRID_TILES || (seen_mask & (1u << idx))) {
			ch->attempts++;
			if (ch->attempts >= ch->max_attempts) ch->consumed = 1;
			hw_captcha_record_outcome(st, client_key, 0);
			fill_result(out_result, 0, HW_CAPTCHA_REJECT_MALFORMED_ANSWER, ch,
			            hw_captcha_difficulty_for_client(st, client_key));
			return -1;
		}
		seen_mask |= (uint16_t)(1u << idx);
		canonical[i] = idx;
	}

	if (!ch->payload.ordered && answer->count > 1) {
		sort_u8(canonical, answer->count);
	}

	// 6. Constant-time solution hash comparison.
	uint8_t candidate_hash[HW_CAPTCHA_HASH_LEN];
	compute_solution_hash(st, ch->id_hex, ch->family, canonical, answer->count, candidate_hash);
	int match = hw_ct_equal(candidate_hash, ch->solution_hash, HW_CAPTCHA_HASH_LEN);
	hw_memzero(candidate_hash, sizeof(candidate_hash));
	hw_memzero(canonical, sizeof(canonical));

	ch->attempts++;
	if (!match) {
		if (ch->attempts >= ch->max_attempts) ch->consumed = 1;
		hw_captcha_record_outcome(st, client_key, 0);
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_WRONG_ANSWER, ch,
		            hw_captcha_difficulty_for_client(st, client_key));
		return -1;
	}

	// 7. Atomically mark solved and record in replay ring.
	pthread_mutex_lock(&st->mu);
	if (store_is_replayed_locked(st, ch->id)) {
		pthread_mutex_unlock(&st->mu);
		ch->solved = 1;
		ch->consumed = 1;
		fill_result(out_result, 0, HW_CAPTCHA_REJECT_REPLAY, ch, hw_captcha_difficulty_for_client(st, client_key));
		return -1;
	}
	store_record_replay_locked(st, ch->id, ch->expires_at);
	store_record_outcome_locked(st, client_key, 1, now);
	pthread_mutex_unlock(&st->mu);

	ch->solved = 1;
	ch->consumed = 1;
	fill_result(out_result, 1, HW_CAPTCHA_OK, ch, hw_captcha_difficulty_for_client(st, client_key));
	return 0;
}

int hw_captcha_verify_image_ref(hw_captcha_store *st, const char *id_hex, int64_t exp, const char *sig_hex,
                                hw_captcha_reason *out_reason) {
	if (!st || !id_hex || !sig_hex) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_INVALID_INPUT;
		return -1;
	}

	uint8_t id[HW_CAPTCHA_ID_LEN];
	uint8_t sig_given[HW_SHA256_LEN];
	if (hex_decode_exact(id_hex, id, HW_CAPTCHA_ID_LEN) != 0 ||
	    hex_decode_exact(sig_hex, sig_given, HW_SHA256_LEN) != 0) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}

	uint8_t sig_expected[HW_SHA256_LEN];
	compute_image_sig(st, id_hex, exp, sig_expected);
	int sig_ok = hw_ct_equal(sig_given, sig_expected, HW_SHA256_LEN);
	hw_memzero(sig_expected, sizeof(sig_expected));
	if (!sig_ok) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}

	if (store_now_sec(st) > exp) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_EXPIRED;
		return -1;
	}

	if (hw_captcha_is_replayed(st, id)) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_REPLAY;
		return -1;
	}

	if (out_reason) *out_reason = HW_CAPTCHA_OK;
	return 0;
}

int hw_captcha_verify_image_url(hw_captcha_store *st, const char *url, char out_id_hex[HW_CAPTCHA_ID_HEX_LEN],
                                hw_captcha_reason *out_reason) {
	if (!st || !url) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_INVALID_INPUT;
		return -1;
	}
	if (strncmp(url, CAPTCHA_IMAGE_PREFIX, CAPTCHA_IMAGE_PREFIX_LEN) != 0) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}

	const char *p = url + CAPTCHA_IMAGE_PREFIX_LEN;
	const char *q = strchr(p, '?');
	if (!q || (size_t)(q - p) != HW_CAPTCHA_ID_LEN * 2u) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}

	char id_hex[HW_CAPTCHA_ID_HEX_LEN];
	memcpy(id_hex, p, HW_CAPTCHA_ID_LEN * 2u);
	id_hex[HW_CAPTCHA_ID_LEN * 2u] = '\0';

	// Parse query string strictly for exp=<int64>&sig=<64-hex>.
	const char *exp_p = strstr(q + 1, "exp=");
	const char *sig_p = strstr(q + 1, "sig=");
	if (!exp_p || !sig_p) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}
	// Ensure exp= and sig= are parameter starts (preceded by '?' or '&').
	if ((exp_p != q + 1 && exp_p[-1] != '&') || (sig_p != q + 1 && sig_p[-1] != '&')) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}

	char *end = NULL;
	errno = 0;
	long long exp_val = strtoll(exp_p + 4, &end, 10);
	if (errno != 0 || end == exp_p + 4 || (*end != '&' && *end != '\0')) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}

	const char *sig_start = sig_p + 4;
	const char *sig_end = strchr(sig_start, '&');
	size_t sig_len = sig_end ? (size_t)(sig_end - sig_start) : strlen(sig_start);
	if (sig_len != HW_SHA256_LEN * 2u) {
		if (out_reason) *out_reason = HW_CAPTCHA_REJECT_BAD_SIGNATURE;
		return -1;
	}

	char sig_hex[HW_CAPTCHA_SIG_HEX_LEN];
	memcpy(sig_hex, sig_start, sig_len);
	sig_hex[sig_len] = '\0';

	if (hw_captcha_verify_image_ref(st, id_hex, (int64_t)exp_val, sig_hex, out_reason) != 0) {
		return -1;
	}

	if (out_id_hex) memcpy(out_id_hex, id_hex, HW_CAPTCHA_ID_HEX_LEN);
	return 0;
}

int hw_captcha_payload_to_json(const hw_captcha_challenge *ch, char *buf, size_t cap) {
	if (!ch || !buf || cap == 0) return -1;
	const hw_captcha_payload *p = &ch->payload;
	int n = snprintf(buf, cap,
	                 "{\"id\":\"%s\",\"family\":\"%s\",\"image_ref\":\"%s\",\"signature\":\"%s\","
	                 "\"query\":\"%s\",\"grid_rows\":%u,\"grid_cols\":%u,\"tile_size_px\":%u,"
	                 "\"expected_count\":%u,\"ordered\":%s,\"difficulty\":%u,\"pow_bits\":%u,"
	                 "\"max_attempts\":%u,\"issued_at\":%lld,\"expires_at\":%lld}",
	                 ch->id_hex, hw_captcha_family_str(p->family), p->image_ref, p->envelope_sig, p->query,
	                 (unsigned)p->grid_rows, (unsigned)p->grid_cols, (unsigned)p->tile_size_px,
	                 (unsigned)p->expected_count, p->ordered ? "true" : "false", p->difficulty, p->pow_bits,
	                 p->max_attempts, (long long)p->created_at, (long long)p->expires_at);
	if (n < 0 || (size_t)n >= cap) return -1;
	return n;
}

const char *hw_captcha_family_str(hw_captcha_family family) {
	switch (family) {
	case HW_CAPTCHA_FAMILY_GRID_SELECT:
		return "grid-select";
	case HW_CAPTCHA_FAMILY_DOT_TARGET:
		return "dot-target";
	case HW_CAPTCHA_FAMILY_ODD_ONE_OUT:
		return "odd-one-out";
	case HW_CAPTCHA_FAMILY_SEQUENCE:
		return "sequence";
	case HW_CAPTCHA_FAMILY_COUNT:
	default:
		return "unknown";
	}
}

const char *hw_captcha_shape_str(hw_captcha_shape shape) {
	switch (shape) {
	case HW_CAPTCHA_SHAPE_CIRCLE:
		return "circle";
	case HW_CAPTCHA_SHAPE_RING:
		return "ring";
	case HW_CAPTCHA_SHAPE_SQUARE:
		return "square";
	case HW_CAPTCHA_SHAPE_TRIANGLE:
		return "triangle";
	case HW_CAPTCHA_SHAPE_CROSS:
		return "cross";
	case HW_CAPTCHA_SHAPE_ARC:
		return "arc";
	case HW_CAPTCHA_SHAPE_BAR:
		return "bar";
	case HW_CAPTCHA_SHAPE_DOT:
		return "dot";
	case HW_CAPTCHA_SHAPE_COUNT:
	default:
		return "unknown";
	}
}

const char *hw_captcha_reason_str(hw_captcha_reason reason) {
	switch (reason) {
	case HW_CAPTCHA_OK:
		return "ok";
	case HW_CAPTCHA_REJECT_INVALID_INPUT:
		return "invalid_input";
	case HW_CAPTCHA_REJECT_EXPIRED:
		return "expired";
	case HW_CAPTCHA_REJECT_REPLAY:
		return "replay";
	case HW_CAPTCHA_REJECT_ATTEMPTS_EXHAUSTED:
		return "attempts_exhausted";
	case HW_CAPTCHA_REJECT_WRONG_ANSWER:
		return "wrong_answer";
	case HW_CAPTCHA_REJECT_MALFORMED_ANSWER:
		return "malformed_answer";
	case HW_CAPTCHA_REJECT_BAD_POW:
		return "bad_pow";
	case HW_CAPTCHA_REJECT_BOT_SCORE:
		return "bot_score_exceeded";
	case HW_CAPTCHA_REJECT_TOO_FAST:
		return "solve_too_fast";
	case HW_CAPTCHA_REJECT_BAD_SIGNATURE:
		return "bad_signature";
	case HW_CAPTCHA_REJECT_LOCKED_OUT:
		return "locked_out";
	default:
		return "unknown";
	}
}
