/*
 * src/apps/captcha_conveyor.c - passive rate-controlled captcha tile conveyor belt.
 *
 * A single background worker thread per conveyor instance paces tile generation into a
 * process-private bounded ring buffer with low/high watermark hysteresis. Demand is smoothed
 * with a leaky-integrator EWMA so idle periods throttle down to a trickle and bursts ramp back
 * up smoothly without a binary switch.
 */
#include "captcha_conveyor.h"

#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct reserved_slot {
	int used;
	hw_captcha_tile tile;
} reserved_slot;

struct hw_captcha_conveyor {
	hw_captcha_conveyor_cfg cfg;
	double max_rate;
	double idle_rate;
	double tau_s;

	// Process-private secrets; never exposed outside this compilation unit.
	uint64_t tile_secret;
	uint64_t handle_secret;
	uint64_t gen_seq;
	uint64_t handle_seq;
	int deterministic;

	pthread_mutex_t lock;
	pthread_cond_t cond;
	pthread_t worker;
	int worker_started;
	int stop;

	// Bounded FIFO ring of pre-generated tiles (owned under lock).
	hw_captcha_tile *ring;
	size_t head;
	size_t tail;
	size_t depth;

	// Private single-use handle staging table (owned under lock).
	reserved_slot *reserved;
	size_t reserved_cap;
	size_t reserved_count;

	// Live process-private memory accounting (owned under lock, always <= cfg.max_ram_bytes).
	size_t base_ram_bytes;
	size_t ram_bytes;

	// Pacing, watermark, and rate-smoothing state (owned under lock).
	int refilling;
	int sleeping;
	int idle_hint;
	double current_rate;
	double measured_rate;
	double serve_rate;
	hw_captcha_conveyor_mode mode;
	uint64_t last_rate_us;
	uint64_t pops_accum;
	uint64_t gens_accum;
	uint64_t next_gen_us;

	// Counters (owned under lock).
	uint64_t generated_total;
	uint64_t served_total;
	uint64_t dropped_total;
	uint64_t expired_total;
};

static uint64_t splitmix64(uint64_t x) {
	x += 0x9e3779b97f4a7c15ULL;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

static uint64_t hash_seed_string(const char *s) {
	uint64_t h = 0xcbf29ce484222325ULL;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= (uint64_t)(*p);
		h *= 0x100000001b3ULL;
	}
	return splitmix64(h);
}

static int parse_env_seed(uint64_t *out) {
	const char *env = getenv("HW_CAPTCHA_SEED");
	if (!env || !*env) return 0;

	errno = 0;
	char *end = NULL;
	unsigned long long v = strtoull(env, &end, 0);
	if (errno == 0 && end && *end == '\0') {
		*out = (uint64_t)v;
	} else {
		*out = hash_seed_string(env);
	}
	return 1;
}

static int ct_handle_eq(hw_captcha_handle a, hw_captcha_handle b) {
	uint8_t diff = 0;
	for (size_t i = 0; i < HW_CAPTCHA_HANDLE_BYTES; i++) diff |= (uint8_t)(a.bytes[i] ^ b.bytes[i]);
	return diff == 0;
}

static hw_captcha_handle mint_handle_locked(hw_captcha_conveyor *c) {
	hw_captcha_handle h;
	if (!c->deterministic) {
		if (hw_sys_random(h.bytes, sizeof(h.bytes)) == 0) return h;
	}
	uint64_t seq = c->handle_seq++;
	uint64_t lo = splitmix64(c->handle_secret ^ (seq * 0x9e3779b97f4a7c15ULL));
	uint64_t hi = splitmix64(lo ^ 0x517cc1b727220a95ULL);
	memcpy(h.bytes, &lo, 8);
	memcpy(h.bytes + 8, &hi, 8);
	return h;
}

// Fast dependency-free procedural 16x16 RGBA tile generator used when no custom produce_fn is set.
static int default_produce_tile(uint64_t seed, void *ctx, hw_captcha_tile *out) {
	(void)ctx;
	const uint16_t dim = HW_CAPTCHA_DEFAULT_TILE_DIM;
	size_t len = (size_t)dim * (size_t)dim * 4u;
	uint8_t *buf = malloc(len);
	if (!buf) return -1;

	uint64_t st = splitmix64(seed);
	uint8_t class_id = (uint8_t)(st & 7u);
	uint8_t difficulty = (uint8_t)(10u + ((st >> 8) % 86u));
	uint8_t bg_r = (uint8_t)(40u + ((st >> 16) & 0x7fu));
	uint8_t bg_g = (uint8_t)(40u + ((st >> 24) & 0x7fu));
	uint8_t bg_b = (uint8_t)(40u + ((st >> 32) & 0x7fu));
	uint8_t fg_r = (uint8_t)(255u - bg_r);
	uint8_t fg_g = (uint8_t)(255u - bg_g);
	uint8_t fg_b = (uint8_t)(255u - bg_b);

	int cx = (int)(dim / 2) + (int)((st >> 40) % 5u) - 2;
	int cy = (int)(dim / 2) + (int)((st >> 44) % 5u) - 2;
	int rad = 4 + (int)((st >> 48) % 3u);

	for (int y = 0; y < (int)dim; y++) {
		for (int x = 0; x < (int)dim; x++) {
			int dx = x - cx;
			int dy = y - cy;
			int d2 = dx * dx + dy * dy;
			int hit = 0;
			switch (class_id) {
			case 0: // circle
				hit = (d2 <= rad * rad);
				break;
			case 1: // ring
				hit = (d2 <= rad * rad && d2 >= (rad - 2) * (rad - 2));
				break;
			case 2: // square
				hit = (abs(dx) <= rad && abs(dy) <= rad);
				break;
			case 3: // triangle
				hit = (dy >= -rad && dy <= rad && abs(dx) <= (dy + rad) / 2);
				break;
			case 4: // cross
				hit = ((abs(dx) <= 1 && abs(dy) <= rad) || (abs(dy) <= 1 && abs(dx) <= rad));
				break;
			case 5: // arc
				hit = (d2 <= rad * rad && d2 >= (rad - 2) * (rad - 2) && dy <= 0);
				break;
			case 6: // bar
				hit = (abs(dy) <= 1 && abs(dx) <= rad);
				break;
			default: // dot
				hit = (d2 <= 4);
				break;
			}

			st = splitmix64(st ^ ((uint64_t)(y * dim + x) + 1u));
			int noise = (int)(st & 0x0fu) - 8;
			int r = (hit ? fg_r : (int)bg_r + y * 2) + noise;
			int g = (hit ? fg_g : (int)bg_g + x * 2) + noise;
			int b = (hit ? fg_b : (int)bg_b + (x + y)) + noise;
			if (r < 0) r = 0;
			if (r > 255) r = 255;
			if (g < 0) g = 0;
			if (g > 255) g = 255;
			if (b < 0) b = 0;
			if (b > 255) b = 255;

			size_t idx = ((size_t)y * (size_t)dim + (size_t)x) * 4u;
			buf[idx + 0] = (uint8_t)r;
			buf[idx + 1] = (uint8_t)g;
			buf[idx + 2] = (uint8_t)b;
			buf[idx + 3] = 255u;
		}
	}

	out->data = buf;
	out->len = len;
	out->width = dim;
	out->height = dim;
	out->class_id = class_id;
	out->difficulty = difficulty;
	return 0;
}

static void update_rates_locked(hw_captcha_conveyor *c, uint64_t now_us) {
	double dt = 0.0;
	if (now_us > c->last_rate_us) {
		dt = (double)(now_us - c->last_rate_us) / 1000000.0;
		c->last_rate_us = now_us;
	}

	double tau = c->tau_s;
	double factor = tau / (tau + dt);
	c->serve_rate = c->serve_rate * factor + (double)c->pops_accum / (tau + dt);
	c->measured_rate = c->measured_rate * factor + (double)c->gens_accum / (tau + dt);
	c->pops_accum = 0;
	c->gens_accum = 0;

	// Smooth target rate from recent service demand (with 50% headroom), never a binary switch.
	double desired = c->idle_rate + c->serve_rate * 1.5;
	if (desired > c->max_rate) desired = c->max_rate;
	if (desired < c->idle_rate) desired = c->idle_rate;

	// When explicitly hinted idle and no recent demand exists, steer smoothly toward idle_rate.
	if (c->idle_hint && c->serve_rate < c->idle_rate * 0.25) desired = c->idle_rate;

	double rate_tau = tau * 0.5;
	if (rate_tau < 0.01) rate_tau = 0.01;
	double rate_factor = rate_tau / (rate_tau + dt);
	c->current_rate = c->current_rate * rate_factor + desired * (1.0 - rate_factor);
	if (c->current_rate < c->idle_rate) c->current_rate = c->idle_rate;
	if (c->current_rate > c->max_rate) c->current_rate = c->max_rate;

	double idle_thresh = c->idle_rate * 1.5;
	if (c->current_rate <= idle_thresh && c->serve_rate <= c->idle_rate * 0.5) {
		c->mode = HW_CAPTCHA_MODE_IDLE;
	} else if (c->current_rate >= c->max_rate * 0.70 ||
	           (c->serve_rate > 0.0 && c->current_rate >= desired * 0.85 && c->current_rate > idle_thresh)) {
		c->mode = HW_CAPTCHA_MODE_ACTIVE;
	} else {
		c->mode = HW_CAPTCHA_MODE_RAMPING;
	}
}

static void expire_locked(hw_captcha_conveyor *c, uint64_t now_ms) {
	if (c->cfg.ttl_ms == 0) return;

	while (c->depth > 0) {
		hw_captcha_tile *t = &c->ring[c->head];
		if (t->expires_ms > now_ms) break;
		size_t freed = t->len;
		hw_captcha_tile_clear(t);
		if (c->ram_bytes >= freed) c->ram_bytes -= freed;
		c->head = (c->head + 1u) % c->cfg.capacity;
		c->depth--;
		c->expired_total++;
		c->dropped_total++;
	}

	if (c->reserved_count > 0) {
		for (size_t i = 0; i < c->reserved_cap; i++) {
			if (c->reserved[i].used && c->reserved[i].tile.expires_ms <= now_ms) {
				size_t freed = c->reserved[i].tile.len;
				hw_captcha_tile_clear(&c->reserved[i].tile);
				if (c->ram_bytes >= freed) c->ram_bytes -= freed;
				c->reserved[i].used = 0;
				c->reserved_count--;
				c->expired_total++;
				c->dropped_total++;
			}
		}
	}
}

static void timedwait_us_locked(hw_captcha_conveyor *c, uint64_t wait_us) {
	if (wait_us == 0) return;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	uint64_t ns = (uint64_t)ts.tv_nsec + wait_us * 1000u;
	ts.tv_sec += (time_t)(ns / 1000000000u);
	ts.tv_nsec = (long)(ns % 1000000000u);
	pthread_cond_timedwait(&c->cond, &c->lock, &ts);
}

static void *conveyor_worker(void *arg) {
	hw_captcha_conveyor *c = arg;
	void *alt = hw_sys_thread_begin("hw-captcha");

	pthread_mutex_lock(&c->lock);
	while (!c->stop) {
		uint64_t now_us = hw_now_us();
		uint64_t now_ms = now_us / 1000u;

		expire_locked(c, now_ms);
		update_rates_locked(c, now_us);

		if (c->depth >= c->cfg.high_watermark || c->ram_bytes >= c->cfg.max_ram_bytes) {
			c->refilling = 0;
			c->sleeping = 1;
		} else if (c->depth < c->cfg.low_watermark) {
			c->refilling = 1;
			c->sleeping = 0;
		}

		if (!c->refilling) {
			c->sleeping = 1;
			uint64_t wake_us = 100000u; // 100 ms housekeeping tick
			if (c->cfg.ttl_ms > 0 && c->cfg.ttl_ms < 400u) wake_us = (c->cfg.ttl_ms * 1000u) / 4u;
			if (wake_us < 5000u) wake_us = 5000u;
			timedwait_us_locked(c, wake_us);
			continue;
		}

		c->sleeping = 0;
		double rate = c->current_rate;
		if (rate < 0.1) rate = 0.1;
		uint64_t interval_us = (uint64_t)(1000000.0 / rate);
		if (interval_us < 1u) interval_us = 1u;

		if (c->next_gen_us == 0) c->next_gen_us = now_us;
		if (now_us < c->next_gen_us) {
			uint64_t wait_us = c->next_gen_us - now_us;
			// Cap wait slice so sudden demand/rate changes take effect promptly.
			if (wait_us > 25000u) wait_us = 25000u;
			timedwait_us_locked(c, wait_us);
			continue;
		}

		// Claim the next deterministic sequence number under the lock, then render unlocked.
		uint64_t seq = c->gen_seq++;
		uint64_t tile_seed = splitmix64(c->tile_secret ^ (seq * 0x9e3779b97f4a7c15ULL));
		hw_captcha_produce_fn produce = c->cfg.produce_fn ? c->cfg.produce_fn : default_produce_tile;
		void *produce_ctx = c->cfg.produce_ctx;
		pthread_mutex_unlock(&c->lock);

		hw_captcha_tile tile;
		memset(&tile, 0, sizeof(tile));
		int rc = produce(tile_seed, produce_ctx, &tile);
		hw_memzero(&tile_seed, sizeof(tile_seed));

		pthread_mutex_lock(&c->lock);
		uint64_t done_us = hw_now_us();
		uint64_t done_ms = done_us / 1000u;

		if (rc != 0 || c->stop) {
			hw_captcha_tile_clear(&tile);
			if (rc != 0) c->dropped_total++;
			c->next_gen_us = done_us + interval_us;
			continue;
		}

		if (c->ram_bytes + tile.len > c->cfg.max_ram_bytes) {
			// Hard RAM cap reached: discard without exceeding max_ram_bytes and park.
			hw_captcha_tile_clear(&tile);
			c->dropped_total++;
			c->refilling = 0;
			c->sleeping = 1;
			c->next_gen_us = done_us + interval_us;
			continue;
		}

		tile.handle = mint_handle_locked(c);
		tile.created_ms = done_ms;
		tile.expires_ms = c->cfg.ttl_ms > 0 ? done_ms + c->cfg.ttl_ms : UINT64_MAX;

		if (c->depth >= c->cfg.capacity) {
			// Bounded ring safety: drop oldest if capacity was ever reached.
			size_t freed = c->ring[c->head].len;
			hw_captcha_tile_clear(&c->ring[c->head]);
			if (c->ram_bytes >= freed) c->ram_bytes -= freed;
			c->head = (c->head + 1u) % c->cfg.capacity;
			c->depth--;
			c->dropped_total++;
		}

		c->ring[c->tail] = tile;
		c->tail = (c->tail + 1u) % c->cfg.capacity;
		c->depth++;
		c->ram_bytes += tile.len;
		c->generated_total++;
		c->gens_accum++;
		update_rates_locked(c, done_us);

		// Recompute next pacing deadline from current_rate without accumulating stale debt.
		double next_rate = c->current_rate > 0.1 ? c->current_rate : 0.1;
		uint64_t next_interval = (uint64_t)(1000000.0 / next_rate);
		if (next_interval < 1u) next_interval = 1u;
		uint64_t target_next = c->next_gen_us + next_interval;
		if (target_next + next_interval < done_us) target_next = done_us + next_interval;
		c->next_gen_us = target_next;

		if (c->depth >= c->cfg.high_watermark || c->ram_bytes >= c->cfg.max_ram_bytes) {
			c->refilling = 0;
			c->sleeping = 1;
		}
	}
	pthread_mutex_unlock(&c->lock);

	hw_sys_thread_end(alt);
	return NULL;
}

static int pop_from_ring_locked(hw_captcha_conveyor *c, hw_captcha_tile *out) {
	uint64_t now_us = hw_now_us();
	uint64_t now_ms = now_us / 1000u;

	expire_locked(c, now_ms);
	if (c->depth == 0) {
		update_rates_locked(c, now_us);
		if (!c->refilling) {
			c->refilling = 1;
			c->sleeping = 0;
			c->next_gen_us = now_us;
			pthread_cond_signal(&c->cond);
		}
		errno = EAGAIN;
		return -1;
	}

	*out = c->ring[c->head];
	memset(&c->ring[c->head], 0, sizeof(c->ring[c->head]));
	if (c->ram_bytes >= out->len) c->ram_bytes -= out->len;
	c->head = (c->head + 1u) % c->cfg.capacity;
	c->depth--;

	c->served_total++;
	c->pops_accum++;
	c->idle_hint = 0;
	update_rates_locked(c, now_us);

	if (c->depth < c->cfg.low_watermark && c->ram_bytes < c->cfg.max_ram_bytes && !c->refilling) {
		c->refilling = 1;
		c->sleeping = 0;
		c->next_gen_us = now_us;
		pthread_cond_signal(&c->cond);
	}
	return 0;
}

void hw_captcha_conveyor_cfg_default(hw_captcha_conveyor_cfg *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->capacity = HW_CAPTCHA_DEFAULT_CAPACITY;
	cfg->high_watermark = HW_CAPTCHA_DEFAULT_HIGH_WATERMARK;
	cfg->low_watermark = HW_CAPTCHA_DEFAULT_LOW_WATERMARK;
	cfg->max_ram_bytes = HW_CAPTCHA_DEFAULT_MAX_RAM_BYTES;
	cfg->rate_per_core = HW_CAPTCHA_DEFAULT_RATE_PER_CORE;
	cfg->cores = HW_CAPTCHA_MAX_THREADS;
	cfg->idle_rate = HW_CAPTCHA_DEFAULT_IDLE_RATE;
	cfg->idle_decay_ms = HW_CAPTCHA_DEFAULT_IDLE_DECAY_MS;
	cfg->ttl_ms = HW_CAPTCHA_DEFAULT_TTL_MS;
	cfg->start_idle = 0;
	cfg->use_seed = 0;
	cfg->seed = 0;
	cfg->produce_fn = NULL;
	cfg->produce_ctx = NULL;
}

hw_captcha_conveyor *hw_captcha_conveyor_new(const hw_captcha_conveyor_cfg *cfg) {
	hw_captcha_conveyor_cfg eff;
	if (cfg) {
		eff = *cfg;
	} else {
		hw_captcha_conveyor_cfg_default(&eff);
	}

	if (eff.capacity == 0) eff.capacity = HW_CAPTCHA_DEFAULT_CAPACITY;
	if (eff.high_watermark == 0 || eff.high_watermark > eff.capacity) eff.high_watermark = eff.capacity;
	if (eff.low_watermark == 0 || eff.low_watermark > eff.high_watermark) {
		eff.low_watermark = eff.high_watermark / 3u;
		if (eff.low_watermark == 0) eff.low_watermark = 1u;
	}
	if (eff.max_ram_bytes == 0) eff.max_ram_bytes = HW_CAPTCHA_DEFAULT_MAX_RAM_BYTES;
	if (eff.max_ram_bytes > HW_CAPTCHA_MAX_RAM_BYTES) eff.max_ram_bytes = HW_CAPTCHA_MAX_RAM_BYTES;
	if (eff.rate_per_core <= 0.0) eff.rate_per_core = HW_CAPTCHA_DEFAULT_RATE_PER_CORE;
	// Hard 1-thread / 1-core invariant so the conveyor never contends with TLS/QUIC workers.
	eff.cores = HW_CAPTCHA_MAX_THREADS;
	if (eff.idle_rate <= 0.0) eff.idle_rate = HW_CAPTCHA_DEFAULT_IDLE_RATE;
	if (eff.idle_decay_ms == 0) eff.idle_decay_ms = HW_CAPTCHA_DEFAULT_IDLE_DECAY_MS;

	hw_captcha_conveyor *c = calloc(1, sizeof(*c));
	if (!c) return NULL;

	c->cfg = eff;
	c->max_rate = eff.rate_per_core * (double)eff.cores;
	c->idle_rate = eff.idle_rate < c->max_rate ? eff.idle_rate : c->max_rate;
	c->tau_s = (double)eff.idle_decay_ms / 1000.0;
	if (c->tau_s < 0.02) c->tau_s = 0.02;

	uint64_t seed_val = 0;
	if (eff.use_seed) {
		seed_val = eff.seed;
		c->deterministic = 1;
	} else if (parse_env_seed(&seed_val)) {
		c->deterministic = 1;
	} else {
		if (hw_sys_random(&seed_val, sizeof(seed_val)) != 0) {
			seed_val = splitmix64(hw_now_us() ^ (uint64_t)(uintptr_t)c);
		}
		c->deterministic = 0;
	}
	c->tile_secret = splitmix64(seed_val ^ 0x243f6a8885a308d3ULL);
	c->handle_secret = splitmix64(seed_val ^ 0x6a09e667f3bcc908ULL);
	hw_memzero(&seed_val, sizeof(seed_val));

	c->ring = calloc(eff.capacity, sizeof(*c->ring));
	c->reserved_cap = eff.capacity < 64u ? 64u : eff.capacity;
	c->reserved = calloc(c->reserved_cap, sizeof(*c->reserved));
	if (!c->ring || !c->reserved) {
		free(c->ring);
		free(c->reserved);
		hw_memzero(c, sizeof(*c));
		free(c);
		errno = ENOMEM;
		return NULL;
	}
	c->base_ram_bytes = sizeof(*c) + eff.capacity * sizeof(*c->ring) + c->reserved_cap * sizeof(*c->reserved);
	c->ram_bytes = c->base_ram_bytes;
	if (c->base_ram_bytes >= eff.max_ram_bytes) {
		free(c->ring);
		free(c->reserved);
		hw_memzero(c, sizeof(*c));
		free(c);
		errno = ENOMEM;
		return NULL;
	}

	if (pthread_mutex_init(&c->lock, NULL) != 0) {
		free(c->ring);
		free(c->reserved);
		hw_memzero(c, sizeof(*c));
		free(c);
		return NULL;
	}
	if (pthread_cond_init(&c->cond, NULL) != 0) {
		pthread_mutex_destroy(&c->lock);
		free(c->ring);
		free(c->reserved);
		hw_memzero(c, sizeof(*c));
		free(c);
		return NULL;
	}

	c->refilling = 1;
	c->sleeping = 0;
	c->idle_hint = eff.start_idle ? 1 : 0;
	c->current_rate = eff.start_idle ? c->idle_rate : c->max_rate;
	c->mode = eff.start_idle ? HW_CAPTCHA_MODE_IDLE : HW_CAPTCHA_MODE_ACTIVE;
	c->last_rate_us = hw_now_us();
	c->next_gen_us = c->last_rate_us;

	if (pthread_create(&c->worker, NULL, conveyor_worker, c) != 0) {
		pthread_cond_destroy(&c->cond);
		pthread_mutex_destroy(&c->lock);
		free(c->ring);
		free(c->reserved);
		hw_memzero(c, sizeof(*c));
		free(c);
		return NULL;
	}
	c->worker_started = 1;
	return c;
}

void hw_captcha_conveyor_free(hw_captcha_conveyor *c) {
	if (!c) return;

	if (c->worker_started) {
		pthread_mutex_lock(&c->lock);
		c->stop = 1;
		pthread_cond_broadcast(&c->cond);
		pthread_mutex_unlock(&c->lock);
		pthread_join(c->worker, NULL);
	}

	for (size_t i = 0; i < c->cfg.capacity; i++) hw_captcha_tile_clear(&c->ring[i]);
	for (size_t i = 0; i < c->reserved_cap; i++) {
		if (c->reserved[i].used) hw_captcha_tile_clear(&c->reserved[i].tile);
	}
	free(c->ring);
	free(c->reserved);

	pthread_cond_destroy(&c->cond);
	pthread_mutex_destroy(&c->lock);
	hw_memzero(c, sizeof(*c));
	free(c);
}

int hw_captcha_conveyor_pop(hw_captcha_conveyor *c, hw_captcha_tile *out) {
	if (!c || !out) {
		errno = EINVAL;
		return -1;
	}
	memset(out, 0, sizeof(*out));
	pthread_mutex_lock(&c->lock);
	int rc = pop_from_ring_locked(c, out);
	pthread_mutex_unlock(&c->lock);
	return rc;
}

int hw_captcha_conveyor_reserve(hw_captcha_conveyor *c, hw_captcha_handle *out_handle) {
	if (!c || !out_handle) {
		errno = EINVAL;
		return -1;
	}
	memset(out_handle, 0, sizeof(*out_handle));

	pthread_mutex_lock(&c->lock);
	hw_captcha_tile tile;
	memset(&tile, 0, sizeof(tile));
	if (pop_from_ring_locked(c, &tile) != 0) {
		pthread_mutex_unlock(&c->lock);
		return -1;
	}

	size_t slot_idx = c->reserved_cap;
	size_t oldest_idx = 0;
	uint64_t oldest_ms = UINT64_MAX;
	for (size_t i = 0; i < c->reserved_cap; i++) {
		if (!c->reserved[i].used) {
			slot_idx = i;
			break;
		}
		if (c->reserved[i].tile.created_ms < oldest_ms) {
			oldest_ms = c->reserved[i].tile.created_ms;
			oldest_idx = i;
		}
	}
	if (slot_idx == c->reserved_cap) {
		size_t freed = c->reserved[oldest_idx].tile.len;
		hw_captcha_tile_clear(&c->reserved[oldest_idx].tile);
		if (c->ram_bytes >= freed) c->ram_bytes -= freed;
		c->reserved[oldest_idx].used = 0;
		c->reserved_count--;
		c->dropped_total++;
		slot_idx = oldest_idx;
	}

	c->reserved[slot_idx].used = 1;
	c->reserved[slot_idx].tile = tile;
	c->reserved_count++;
	// Tile remains owned inside the conveyor while staged in reserved[].
	c->ram_bytes += tile.len;
	*out_handle = tile.handle;
	pthread_mutex_unlock(&c->lock);
	return 0;
}

int hw_captcha_conveyor_claim(hw_captcha_conveyor *c, hw_captcha_handle handle, hw_captcha_tile *out) {
	if (!c || !out) {
		errno = EINVAL;
		return -1;
	}
	memset(out, 0, sizeof(*out));

	pthread_mutex_lock(&c->lock);
	uint64_t now_ms = hw_now_ms();
	expire_locked(c, now_ms);

	size_t found = c->reserved_cap;
	for (size_t i = 0; i < c->reserved_cap; i++) {
		if (c->reserved[i].used && ct_handle_eq(c->reserved[i].tile.handle, handle)) {
			found = i;
			break;
		}
	}
	if (found == c->reserved_cap) {
		pthread_mutex_unlock(&c->lock);
		errno = ENOENT;
		return -1;
	}

	*out = c->reserved[found].tile;
	if (c->ram_bytes >= out->len) c->ram_bytes -= out->len;
	hw_memzero(&c->reserved[found].tile, sizeof(c->reserved[found].tile));
	c->reserved[found].used = 0;
	c->reserved_count--;
	if (c->depth < c->cfg.low_watermark && c->ram_bytes < c->cfg.max_ram_bytes && !c->refilling) {
		c->refilling = 1;
		c->sleeping = 0;
		c->next_gen_us = hw_now_us();
		pthread_cond_signal(&c->cond);
	}
	pthread_mutex_unlock(&c->lock);
	return 0;
}

void hw_captcha_conveyor_set_idle(hw_captcha_conveyor *c, int idle) {
	if (!c) return;
	pthread_mutex_lock(&c->lock);
	c->idle_hint = idle ? 1 : 0;
	update_rates_locked(c, hw_now_us());
	pthread_cond_signal(&c->cond);
	pthread_mutex_unlock(&c->lock);
}

void hw_captcha_conveyor_stats(hw_captcha_conveyor *c, hw_captcha_conveyor_stats_t *out) {
	if (!c || !out) return;
	memset(out, 0, sizeof(*out));

	pthread_mutex_lock(&c->lock);
	uint64_t now_us = hw_now_us();
	expire_locked(c, now_us / 1000u);
	update_rates_locked(c, now_us);

	out->pool_depth = c->depth;
	out->pool_capacity = c->cfg.capacity;
	out->low_watermark = c->cfg.low_watermark;
	out->high_watermark = c->cfg.high_watermark;
	out->ram_bytes = c->ram_bytes;
	out->max_ram_bytes = c->cfg.max_ram_bytes;
	out->worker_threads = c->worker_started ? HW_CAPTCHA_MAX_THREADS : 0;
	out->generated_total = c->generated_total;
	out->served_total = c->served_total;
	out->dropped_total = c->dropped_total;
	out->expired_total = c->expired_total;
	out->current_rate = c->current_rate;
	out->measured_rate = c->measured_rate;
	out->serve_rate = c->serve_rate;
	out->mode = c->mode;
	out->sleeping = c->sleeping;
	out->deterministic = c->deterministic;
	pthread_mutex_unlock(&c->lock);
}

void hw_captcha_tile_clear(hw_captcha_tile *tile) {
	if (!tile) return;
	if (tile->data) {
		hw_memzero(tile->data, tile->len);
		free(tile->data);
	}
	hw_memzero(tile, sizeof(*tile));
}

void hw_captcha_handle_hex(hw_captcha_handle h, char out[HW_CAPTCHA_HANDLE_HEX_LEN + 1]) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < HW_CAPTCHA_HANDLE_BYTES; i++) {
		out[i * 2u] = hex[h.bytes[i] >> 4];
		out[i * 2u + 1u] = hex[h.bytes[i] & 0x0fu];
	}
	out[HW_CAPTCHA_HANDLE_HEX_LEN] = '\0';
}

const char *hw_captcha_mode_name(hw_captcha_conveyor_mode mode) {
	switch (mode) {
	case HW_CAPTCHA_MODE_IDLE:
		return "idle";
	case HW_CAPTCHA_MODE_RAMPING:
		return "ramping";
	case HW_CAPTCHA_MODE_ACTIVE:
		return "active";
	}
	return "unknown";
}
