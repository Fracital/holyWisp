/*
 * engine/lobby_orch.c - Per-worker budget-driven Roblox lobby orchestrator.
 *
 * Implements:
 *   - Thread-safe refcounted shared place template cache (parse once per distinct game).
 *   - Flat-slab lobby registry with O(1) lookup, O(1) swap-remove, and <= 2 KiB/lobby
 *     mutable state (128 B hw_lobby + ~40 B index overhead).
 *   - Round-robin fixed-tick scheduler with per-worker CPU budget and per-lobby
 *     skip-on-overrun backoff so one heavy lobby never starves its neighbors.
 *   - Zero-allocation steady-state AOI snapshot fan-out over knet_bridge / sendmmsg().
 */
#include "lobby_orch.h"

#include "holywisp/hw.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(hw_lobby) <= HW_LOBBY_MUTABLE_BUDGET_BYTES,
               "hw_lobby mutable state must stay within 2 KiB budget");

// ---- Open-addressed O(1) lobby_id -> slot_index map -------------------------------------------

struct hw_lobby_id_entry {
	uint64_t key;
	uint32_t slot;
	uint32_t occupied;
};

static uint64_t id_hash(uint64_t k) {
	k ^= k >> 33;
	k *= 0xff51afd7ed558ccdULL;
	k ^= k >> 33;
	k *= 0xc4ceb9fe1a85ec53ULL;
	k ^= k >> 33;
	return k;
}

static uint32_t next_pow2_u32(uint32_t v) {
	if (v < 16u) return 16u;
	v--;
	v |= v >> 1;
	v |= v >> 2;
	v |= v >> 4;
	v |= v >> 8;
	v |= v >> 16;
	v++;
	return v ? v : (1u << 31);
}

static int id_map_find(const hw_lobby_id_entry *map, uint32_t cap, uint64_t key, uint32_t *slot_out) {
	uint32_t mask = cap - 1u;
	uint32_t idx = (uint32_t)id_hash(key) & mask;
	for (uint32_t step = 0; step < cap; step++) {
		const hw_lobby_id_entry *e = &map[idx];
		if (!e->occupied) return 0;
		if (e->key == key) {
			if (slot_out) *slot_out = e->slot;
			return 1;
		}
		idx = (idx + 1u) & mask;
	}
	return 0;
}

static int id_map_insert(hw_lobby_id_entry *map, uint32_t cap, uint64_t key, uint32_t slot) {
	uint32_t mask = cap - 1u;
	uint32_t idx = (uint32_t)id_hash(key) & mask;
	for (uint32_t step = 0; step < cap; step++) {
		hw_lobby_id_entry *e = &map[idx];
		if (!e->occupied) {
			e->key = key;
			e->slot = slot;
			e->occupied = 1u;
			return 0;
		}
		if (e->key == key) {
			errno = EEXIST;
			return -1;
		}
		idx = (idx + 1u) & mask;
	}
	errno = ENOSPC;
	return -1;
}

static int id_map_delete(hw_lobby_id_entry *map, uint32_t cap, uint64_t key) {
	uint32_t mask = cap - 1u;
	uint32_t idx = (uint32_t)id_hash(key) & mask;
	for (uint32_t step = 0; step < cap; step++) {
		if (!map[idx].occupied) return -1;
		if (map[idx].key == key) {
			// Backward-shift deletion preserves probe chains without tombstones.
			uint32_t hole = idx;
			uint32_t cur = (hole + 1u) & mask;
			while (map[cur].occupied) {
				uint32_t home = (uint32_t)id_hash(map[cur].key) & mask;
				uint32_t dist_cur = (cur - home) & mask;
				uint32_t dist_hole = (cur - hole) & mask;
				if (dist_cur >= dist_hole) {
					map[hole] = map[cur];
					hole = cur;
				}
				cur = (cur + 1u) & mask;
			}
			map[hole].occupied = 0u;
			map[hole].key = 0u;
			map[hole].slot = 0u;
			return 0;
		}
		idx = (idx + 1u) & mask;
	}
	return -1;
}

// ---- Clock helper -----------------------------------------------------------------------------

static uint64_t orch_now_us(const hw_lobby_orch *orch) {
	if (orch && orch->cfg.now_us_fn) return orch->cfg.now_us_fn(orch->cfg.now_us_ud);
	return hw_now_us();
}

// ---- Shared read-only place template cache ----------------------------------------------------

static void template_free_inner(hw_lobby_template *t) {
	if (!t) return;
	if (t->has_place) {
		hw_rcc_place_free(&t->place);
		t->has_place = 0;
	}
	if (t->scripts) {
		for (size_t i = 0; i < t->script_count; i++) {
			free(t->scripts[i].name);
			free(t->scripts[i].bytecode);
		}
		free(t->scripts);
		t->scripts = NULL;
		t->script_count = 0;
	}
	free(t);
}

static size_t place_account_bytes(const hw_rcc_place *p) {
	if (!p) return 0;
	size_t total = p->class_count * sizeof(hw_rcc_class);
	for (size_t i = 0; i < p->class_count; i++) {
		if (p->classes[i].name) total += strlen(p->classes[i].name) + 1u;
	}
	total += p->instance_count * sizeof(hw_rcc_instance);
	for (size_t i = 0; i < p->instance_count; i++) {
		const hw_rcc_instance *in = &p->instances[i];
		total += in->prop_count * sizeof(hw_rcc_prop);
		for (size_t j = 0; j < in->prop_count; j++) {
			if (in->props[j].name) total += strlen(in->props[j].name) + 1u;
			total += in->props[j].raw_len;
		}
	}
	total += p->shared_string_count * (sizeof(char *) + sizeof(size_t));
	for (size_t i = 0; i < p->shared_string_count; i++) {
		total += p->shared_string_lens[i] + 1u;
	}
	return total;
}

static int template_extract_scripts(hw_lobby_template *t, hw_lobby_script_compile_fn compile_fn, void *compile_ud) {
	if (!t->has_place || t->place.instance_count == 0) return 0;

	size_t count = 0;
	for (size_t i = 0; i < t->place.instance_count; i++) {
		const hw_rcc_instance *in = &t->place.instances[i];
		const hw_rcc_class *cls = hw_rcc_place_class(&t->place, in->class_id);
		if (!cls || !cls->name) continue;
		if (strcmp(cls->name, "Script") == 0 || strcmp(cls->name, "LocalScript") == 0 ||
		    strcmp(cls->name, "ModuleScript") == 0) {
			const hw_rcc_prop *src = hw_rcc_instance_prop(in, "Source");
			if (src && src->raw && src->raw_len > 0) count++;
		}
	}
	if (count == 0) return 0;

	t->scripts = calloc(count, sizeof(hw_lobby_script_blob));
	if (!t->scripts) return -1;

	size_t out_idx = 0;
	for (size_t i = 0; i < t->place.instance_count; i++) {
		const hw_rcc_instance *in = &t->place.instances[i];
		const hw_rcc_class *cls = hw_rcc_place_class(&t->place, in->class_id);
		if (!cls || !cls->name) continue;
		uint8_t kind = HW_LOBBY_SCRIPT_SERVER;
		if (strcmp(cls->name, "Script") == 0) {
			kind = HW_LOBBY_SCRIPT_SERVER;
		} else if (strcmp(cls->name, "LocalScript") == 0) {
			kind = HW_LOBBY_SCRIPT_LOCAL;
		} else if (strcmp(cls->name, "ModuleScript") == 0) {
			kind = HW_LOBBY_SCRIPT_MODULE;
		} else {
			continue;
		}

		const hw_rcc_prop *src = hw_rcc_instance_prop(in, "Source");
		if (!src || !src->raw || src->raw_len == 0) continue;

		char name_buf[128];
		hw_rcc_instance_name(in, name_buf, sizeof(name_buf));
		if (!name_buf[0]) snprintf(name_buf, sizeof(name_buf), "%s_%d", cls->name, (int)in->ref);

		t->scripts[out_idx].name = strdup(name_buf);
		if (!t->scripts[out_idx].name) return -1;
		t->scripts[out_idx].kind = kind;

		if (compile_fn) {
			uint8_t *bc = NULL;
			size_t bc_len = 0;
			if (compile_fn(name_buf, src->raw, src->raw_len, &bc, &bc_len, compile_ud) != 0) {
				free(t->scripts[out_idx].name);
				t->scripts[out_idx].name = NULL;
				continue;
			}
			t->scripts[out_idx].bytecode = bc;
			t->scripts[out_idx].len = bc_len;
		} else {
			t->scripts[out_idx].bytecode = malloc(src->raw_len);
			if (!t->scripts[out_idx].bytecode) return -1;
			memcpy(t->scripts[out_idx].bytecode, src->raw, src->raw_len);
			t->scripts[out_idx].len = src->raw_len;
		}
		out_idx++;
		t->script_count = out_idx;
	}
	return 0;
}

static size_t template_account_bytes(const hw_lobby_template *t) {
	size_t total = sizeof(*t);
	if (t->has_place) total += place_account_bytes(&t->place);
	total += t->script_count * sizeof(hw_lobby_script_blob);
	for (size_t i = 0; i < t->script_count; i++) {
		if (t->scripts[i].name) total += strlen(t->scripts[i].name) + 1u;
		total += t->scripts[i].len;
	}
	return total;
}

int hw_lobby_template_cache_init(hw_lobby_template_cache *cache, const char *cache_dir,
                                 hw_lobby_template_loader_fn loader_fn, void *loader_ud,
                                 hw_lobby_script_compile_fn compile_fn, void *compile_ud) {
	if (!cache) {
		errno = EINVAL;
		return -1;
	}
	memset(cache, 0, sizeof(*cache));
	if (pthread_mutex_init(&cache->mu, NULL) != 0) return -1;
	if (cache_dir && cache_dir[0]) snprintf(cache->cache_dir, sizeof(cache->cache_dir), "%s", cache_dir);
	cache->loader_fn = loader_fn;
	cache->loader_ud = loader_ud;
	cache->compile_fn = compile_fn;
	cache->compile_ud = compile_ud;
	cache->evict_on_zero = 0; // keep parsed templates warm by default until cache_free
	return 0;
}

void hw_lobby_template_cache_free(hw_lobby_template_cache *cache) {
	if (!cache) return;
	pthread_mutex_lock(&cache->mu);
	for (size_t i = 0; i < cache->count; i++) template_free_inner(cache->entries[i]);
	free(cache->entries);
	cache->entries = NULL;
	cache->count = 0;
	cache->cap = 0;
	pthread_mutex_unlock(&cache->mu);
	pthread_mutex_destroy(&cache->mu);
}

const hw_lobby_template *hw_lobby_template_acquire(hw_lobby_template_cache *cache, uint64_t game_id, const char *path,
                                                   char *err, size_t err_cap) {
	if (!cache) {
		if (err && err_cap) snprintf(err, err_cap, "null template cache");
		errno = EINVAL;
		return NULL;
	}

	pthread_mutex_lock(&cache->mu);
	for (size_t i = 0; i < cache->count; i++) {
		hw_lobby_template *e = cache->entries[i];
		int match = (game_id != 0) ? (e->game_id == game_id) : (path && strcmp(e->path, path) == 0);
		if (match) {
			e->refcount++;
			cache->cache_hits++;
			pthread_mutex_unlock(&cache->mu);
			return e;
		}
	}

	cache->cache_misses++;
	hw_lobby_template *t = calloc(1, sizeof(*t));
	if (!t) {
		pthread_mutex_unlock(&cache->mu);
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		errno = ENOMEM;
		return NULL;
	}
	t->game_id = game_id;
	if (path && path[0]) {
		size_t plen = strlen(path);
		if (cache->cache_dir[0] && path[0] != '/') {
			size_t dlen = strlen(cache->cache_dir);
			if (dlen + 1u + plen >= sizeof(t->path)) {
				template_free_inner(t);
				pthread_mutex_unlock(&cache->mu);
				if (err && err_cap) snprintf(err, err_cap, "template path too long");
				errno = ENAMETOOLONG;
				return NULL;
			}
			memcpy(t->path, cache->cache_dir, dlen);
			t->path[dlen] = '/';
			memcpy(t->path + dlen + 1u, path, plen + 1u);
		} else {
			if (plen >= sizeof(t->path)) {
				template_free_inner(t);
				pthread_mutex_unlock(&cache->mu);
				if (err && err_cap) snprintf(err, err_cap, "template path too long");
				errno = ENAMETOOLONG;
				return NULL;
			}
			memcpy(t->path, path, plen + 1u);
		}
	}

	uint64_t t0 = hw_now_us();
	int rc = 0;
	if (cache->loader_fn) {
		rc = cache->loader_fn(game_id, t->path, t, cache->loader_ud);
		if (rc == 0 && t->has_place && t->script_count == 0) {
			if (template_extract_scripts(t, cache->compile_fn, cache->compile_ud) != 0) rc = -1;
		}
	} else if (t->path[0]) {
		rc = hw_rcc_place_load(t->path, &t->place, err, err_cap);
		if (rc == 0) {
			t->has_place = 1;
			if (template_extract_scripts(t, cache->compile_fn, cache->compile_ud) != 0) rc = -1;
		}
	} else {
		// Empty/synthetic game template (no .rbxl on disk).
		t->has_place = 0;
	}
	t->parse_us = hw_now_us() - t0;

	if (rc != 0) {
		template_free_inner(t);
		pthread_mutex_unlock(&cache->mu);
		if (err && err_cap && !err[0]) snprintf(err, err_cap, "template load failed");
		return NULL;
	}

	if (t->template_bytes == 0) t->template_bytes = template_account_bytes(t);
	cache->parse_count++;

	if (cache->count == cache->cap) {
		size_t ncap = cache->cap ? cache->cap * 2u : 16u;
		hw_lobby_template **nentries = realloc(cache->entries, ncap * sizeof(*nentries));
		if (!nentries) {
			template_free_inner(t);
			pthread_mutex_unlock(&cache->mu);
			errno = ENOMEM;
			return NULL;
		}
		cache->entries = nentries;
		cache->cap = ncap;
	}
	t->refcount = 1u;
	cache->entries[cache->count++] = t;
	pthread_mutex_unlock(&cache->mu);
	return t;
}

void hw_lobby_template_release(hw_lobby_template_cache *cache, const hw_lobby_template *tmpl) {
	if (!cache || !tmpl) return;
	pthread_mutex_lock(&cache->mu);
	for (size_t i = 0; i < cache->count; i++) {
		if (cache->entries[i] == tmpl) {
			hw_lobby_template *e = cache->entries[i];
			if (e->refcount > 0) e->refcount--;
			if (e->refcount == 0 && cache->evict_on_zero) {
				cache->entries[i] = cache->entries[cache->count - 1u];
				cache->count--;
				template_free_inner(e);
			}
			break;
		}
	}
	pthread_mutex_unlock(&cache->mu);
}

void hw_lobby_template_cache_stats_get(hw_lobby_template_cache *cache, hw_lobby_template_cache_stats *out) {
	if (!out) return;
	memset(out, 0, sizeof(*out));
	if (!cache) return;
	pthread_mutex_lock(&cache->mu);
	out->parse_count = cache->parse_count;
	out->cache_hits = cache->cache_hits;
	out->cache_misses = cache->cache_misses;
	out->active_templates = cache->count;
	for (size_t i = 0; i < cache->count; i++) out->total_template_bytes += cache->entries[i]->template_bytes;
	pthread_mutex_unlock(&cache->mu);
}

// ---- Orchestrator config ----------------------------------------------------------------------

void hw_lobby_orch_config_default(hw_lobby_orch_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->tick_hz = HW_LOBBY_DEFAULT_TICK_HZ;
	cfg->tick_budget_us = (uint64_t)HW_LOBBY_DEFAULT_BUDGET_MS * 1000u;
	cfg->per_lobby_budget_us = HW_LOBBY_DEFAULT_PER_LOBBY_BUDGET_US;
	cfg->max_lobbies = HW_LOBBY_DEFAULT_MAX_PER_WORKER;
	cfg->aoi_radius = HW_LOBBY_DEFAULT_AOI_RADIUS;
	cfg->max_skip_ticks = HW_LOBBY_DEFAULT_MAX_SKIP_TICKS;
}

static int parse_env_u64(const char *name, uint64_t *out) {
	const char *v = getenv(name);
	if (!v || !v[0]) return 0;
	char *end = NULL;
	errno = 0;
	unsigned long long n = strtoull(v, &end, 10);
	if (errno != 0 || end == v || *end != '\0') return 0;
	*out = (uint64_t)n;
	return 1;
}

void hw_lobby_orch_config_from_env(hw_lobby_orch_config *cfg) {
	if (!cfg) return;
	uint64_t v = 0;

	if (parse_env_u64("HW_LOBBY_TICK_HZ", &v) && v >= 1u && v <= 240u) cfg->tick_hz = (uint32_t)v;

	const char *budget_ms = getenv("HW_LOBBY_BUDGET_MS");
	if (budget_ms && budget_ms[0]) {
		char *end = NULL;
		errno = 0;
		double ms = strtod(budget_ms, &end);
		if (errno == 0 && end != budget_ms && *end == '\0' && ms > 0.0 && ms <= 1000.0) {
			cfg->tick_budget_us = (uint64_t)(ms * 1000.0);
		}
	}

	if (parse_env_u64("HW_LOBBY_PER_LOBBY_BUDGET_US", &v) && v >= 10u) cfg->per_lobby_budget_us = v;

	if (parse_env_u64("HW_LOBBY_MAX_PER_WORKER", &v) && v >= 1u && v <= 1048576u) cfg->max_lobbies = (uint32_t)v;

	if (parse_env_u64("HW_LOBBY_AOI_RADIUS", &v) && v <= 4u) cfg->aoi_radius = (uint32_t)v;

	const char *dir = getenv("HW_LOBBY_TEMPLATE_CACHE_DIR");
	if (!dir || !dir[0]) dir = getenv("HW_LOBBY_TEMPLATE_CACHE_PATH");
	if (dir && dir[0]) snprintf(cfg->template_cache_dir, sizeof(cfg->template_cache_dir), "%s", dir);

	if (cfg->per_lobby_budget_us > cfg->tick_budget_us) cfg->per_lobby_budget_us = cfg->tick_budget_us;
}

// ---- Multi-peer AOI snapshot fan-out (sendmmsg / knet_bridge) ---------------------------------

static void orch_flush_tx_batch(hw_lobby_orch *orch) {
	if (orch->tx_batch_len == 0) return;
	if (orch->transport_ops.udp_fd >= 0) {
		(void)hw_knet_send_multi_peer_batch(orch->transport_ops.udp_fd, orch->tx_batch, orch->tx_batch_len);
	}
	orch->tx_batch_len = 0;
}

static void orch_aoi_send_cb(uint32_t recipient_slot, void *recipient_ud, const uint8_t *buf, size_t len, void *ctx) {
	hw_lobby_orch *orch = (hw_lobby_orch *)ctx;
	if (orch->transport_ops.custom_send_cb) {
		orch->transport_ops.custom_send_cb(recipient_slot, recipient_ud, buf, len, orch->transport_ops.custom_send_ud);
		return;
	}
	const hw_lobby_peer_target *peer = (const hw_lobby_peer_target *)recipient_ud;
	if (!peer) return;

	if (orch->transport_ops.bridge && peer->conn_id != 0) {
		(void)hw_knet_bridge_send_to_conn(peer->conn_id, peer->stream_id, buf, len);
		return;
	}
	if (orch->transport_ops.udp_fd >= 0 && peer->addr && peer->addr_len > 0) {
		if (orch->tx_batch_len == HW_LOBBY_TX_BATCH_CAP) orch_flush_tx_batch(orch);
		hw_knet_peer_dgram *d = &orch->tx_batch[orch->tx_batch_len++];
		d->data = buf;
		d->len = len;
		d->addr = peer->addr;
		d->addr_len = peer->addr_len;
	}
}

// ---- Orchestrator lifecycle -------------------------------------------------------------------

int hw_lobby_orch_init(hw_lobby_orch *orch, const hw_lobby_orch_config *cfg, hw_lobby_template_cache *templates,
                       const hw_lobby_script_ops *script_ops, const hw_lobby_physics_ops *physics_ops,
                       const hw_lobby_transport_ops *transport_ops) {
	if (!orch) {
		errno = EINVAL;
		return -1;
	}
	memset(orch, 0, sizeof(*orch));
	if (cfg) {
		orch->cfg = *cfg;
	} else {
		hw_lobby_orch_config_default(&orch->cfg);
	}
	if (orch->cfg.tick_hz == 0) orch->cfg.tick_hz = HW_LOBBY_DEFAULT_TICK_HZ;
	if (orch->cfg.tick_budget_us == 0) orch->cfg.tick_budget_us = (uint64_t)HW_LOBBY_DEFAULT_BUDGET_MS * 1000u;
	if (orch->cfg.per_lobby_budget_us == 0) orch->cfg.per_lobby_budget_us = HW_LOBBY_DEFAULT_PER_LOBBY_BUDGET_US;
	if (orch->cfg.per_lobby_budget_us > orch->cfg.tick_budget_us) {
		orch->cfg.per_lobby_budget_us = orch->cfg.tick_budget_us;
	}
	if (orch->cfg.max_lobbies == 0) orch->cfg.max_lobbies = HW_LOBBY_DEFAULT_MAX_PER_WORKER;
	if (orch->cfg.max_skip_ticks == 0) orch->cfg.max_skip_ticks = HW_LOBBY_DEFAULT_MAX_SKIP_TICKS;

	orch->tick_period_us = 1000000u / orch->cfg.tick_hz;
	orch->templates = templates;
	if (script_ops) orch->script_ops = *script_ops;
	if (physics_ops) orch->physics_ops = *physics_ops;
	if (transport_ops) {
		orch->transport_ops = *transport_ops;
	} else {
		orch->transport_ops.udp_fd = -1;
	}

	uint32_t max_l = orch->cfg.max_lobbies;
	orch->id_map_cap = next_pow2_u32(max_l * 2u);

	orch->slots = calloc(max_l, sizeof(hw_lobby));
	orch->active_slots = calloc(max_l, sizeof(uint32_t));
	orch->free_slots = calloc(max_l, sizeof(uint32_t));
	orch->id_map = calloc(orch->id_map_cap, sizeof(hw_lobby_id_entry));
	if (!orch->slots || !orch->active_slots || !orch->free_slots || !orch->id_map) {
		hw_lobby_orch_free(orch);
		errno = ENOMEM;
		return -1;
	}

	for (uint32_t i = 0; i < max_l; i++) {
		orch->free_slots[i] = max_l - 1u - i;
		orch->slots[i].slot_index = i;
	}
	orch->free_top = max_l;
	orch->stats.max_lobbies = max_l;
	return 0;
}

static void lobby_cleanup_slot(hw_lobby_orch *orch, hw_lobby *l) {
	if (!l) return;
	if (l->script_state && orch->script_ops.destroy) orch->script_ops.destroy(l->script_state, orch->script_ops.ud);
	l->script_state = NULL;
	if (l->physics_state && orch->physics_ops.destroy) {
		orch->physics_ops.destroy(l->physics_state, orch->physics_ops.ud);
	}
	l->physics_state = NULL;
	if (l->aoi) {
		hw_rcc_aoi_free(l->aoi);
		free(l->aoi);
		l->aoi = NULL;
	}
	if (l->tmpl && orch->templates) hw_lobby_template_release(orch->templates, l->tmpl);
	l->tmpl = NULL;
}

void hw_lobby_orch_free(hw_lobby_orch *orch) {
	if (!orch) return;
	hw_lobby_orch_detach_loop(orch);
	if (orch->slots && orch->active_slots) {
		for (uint32_t i = 0; i < orch->active_count; i++) {
			uint32_t slot = orch->active_slots[i];
			lobby_cleanup_slot(orch, &orch->slots[slot]);
		}
	}
	free(orch->slots);
	free(orch->active_slots);
	free(orch->free_slots);
	free(orch->id_map);
	memset(orch, 0, sizeof(*orch));
	orch->transport_ops.udp_fd = -1;
}

static void orch_timer_cb(hw_loop *loop, void *ud) {
	hw_lobby_orch *orch = (hw_lobby_orch *)ud;
	(void)hw_lobby_orch_tick(orch, hw_loop_now_us(loop));
}

int hw_lobby_orch_attach_loop(hw_lobby_orch *orch, hw_loop *loop) {
	if (!orch || !loop) {
		errno = EINVAL;
		return -1;
	}
	hw_lobby_orch_detach_loop(orch);
	hw_timer *t = hw_loop_add_timer_us(loop, orch->tick_period_us, orch->tick_period_us, orch_timer_cb, orch);
	if (!t) return -1;
	orch->loop = loop;
	orch->tick_timer = t;
	return 0;
}

void hw_lobby_orch_detach_loop(hw_lobby_orch *orch) {
	if (!orch) return;
	if (orch->loop && orch->tick_timer) hw_loop_cancel_timer(orch->loop, orch->tick_timer);
	orch->loop = NULL;
	orch->tick_timer = NULL;
}

// ---- Lobby management -------------------------------------------------------------------------

hw_lobby *hw_lobby_orch_create_lobby(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t game_id, const char *place_path,
                                     uint32_t max_players, uint16_t udp_port, void *user_data, char *err,
                                     size_t err_cap) {
	if (!orch || !orch->slots) {
		errno = EINVAL;
		return NULL;
	}
	if (orch->free_top == 0) {
		if (err && err_cap) snprintf(err, err_cap, "worker lobby limit reached (%u)", orch->cfg.max_lobbies);
		errno = ENOSPC;
		return NULL;
	}
	if (id_map_find(orch->id_map, orch->id_map_cap, lobby_id, NULL)) {
		if (err && err_cap) snprintf(err, err_cap, "duplicate lobby id %llu", (unsigned long long)lobby_id);
		errno = EEXIST;
		return NULL;
	}

	const hw_lobby_template *tmpl = NULL;
	if (orch->templates) {
		tmpl = hw_lobby_template_acquire(orch->templates, game_id, place_path, err, err_cap);
		if (!tmpl) return NULL;
	}

	uint32_t slot = orch->free_slots[orch->free_top - 1u];
	if (id_map_insert(orch->id_map, orch->id_map_cap, lobby_id, slot) != 0) {
		if (tmpl) hw_lobby_template_release(orch->templates, tmpl);
		return NULL;
	}
	orch->free_top--;

	hw_lobby *l = &orch->slots[slot];
	memset(l, 0, sizeof(*l));
	l->lobby_id = lobby_id;
	l->game_id = game_id;
	l->tmpl = tmpl;
	l->user_data = user_data;
	l->max_players = max_players ? max_players : 64u;
	l->slot_index = slot;
	l->active_pos = orch->active_count;
	l->aoi_radius = (uint16_t)orch->cfg.aoi_radius;
	l->udp_port = udp_port;
	l->flags = HW_LOBBY_F_ACTIVE;
	l->state = HW_LOBBY_STATE_ACTIVE;

	if (orch->script_ops.init) {
		l->script_state = orch->script_ops.init(tmpl, lobby_id, orch->script_ops.ud);
		if (l->script_state) l->flags |= HW_LOBBY_F_SCRIPTS;
	} else if (orch->script_ops.step) {
		l->flags |= HW_LOBBY_F_SCRIPTS;
	}
	if (orch->physics_ops.init) {
		l->physics_state = orch->physics_ops.init(tmpl, lobby_id, orch->physics_ops.ud);
		if (l->physics_state) l->flags |= HW_LOBBY_F_PHYSICS;
	} else if (orch->physics_ops.step) {
		l->flags |= HW_LOBBY_F_PHYSICS;
	}

	orch->active_slots[orch->active_count++] = slot;
	orch->stats.active_lobbies = orch->active_count;
	return l;
}

int hw_lobby_orch_destroy_lobby(hw_lobby_orch *orch, uint64_t lobby_id) {
	if (!orch || !orch->slots) {
		errno = EINVAL;
		return -1;
	}
	uint32_t slot = 0;
	if (!id_map_find(orch->id_map, orch->id_map_cap, lobby_id, &slot)) {
		errno = ENOENT;
		return -1;
	}

	hw_lobby *l = &orch->slots[slot];
	uint32_t pos = l->active_pos;

	id_map_delete(orch->id_map, orch->id_map_cap, lobby_id);
	lobby_cleanup_slot(orch, l);

	uint32_t last_pos = orch->active_count - 1u;
	if (pos != last_pos) {
		uint32_t moved_slot = orch->active_slots[last_pos];
		orch->active_slots[pos] = moved_slot;
		orch->slots[moved_slot].active_pos = pos;
	}
	orch->active_count--;
	if (orch->rr_cursor >= orch->active_count) orch->rr_cursor = 0;

	memset(l, 0, sizeof(*l));
	l->slot_index = slot;
	l->state = HW_LOBBY_STATE_FREE;
	orch->free_slots[orch->free_top++] = slot;
	orch->stats.active_lobbies = orch->active_count;
	return 0;
}

hw_lobby *hw_lobby_orch_find(hw_lobby_orch *orch, uint64_t lobby_id) {
	if (!orch || !orch->id_map) return NULL;
	uint32_t slot = 0;
	if (!id_map_find(orch->id_map, orch->id_map_cap, lobby_id, &slot)) return NULL;
	return &orch->slots[slot];
}

int hw_lobby_orch_lobby_enable_aoi(hw_lobby_orch *orch, hw_lobby *lobby, const hw_rcc_aoi_config *aoi_cfg) {
	if (!orch || !lobby || !(lobby->flags & HW_LOBBY_F_ACTIVE)) {
		errno = EINVAL;
		return -1;
	}
	if (lobby->aoi) return 0;

	hw_rcc_aoi_config cfg;
	if (aoi_cfg) {
		cfg = *aoi_cfg;
	} else {
		hw_rcc_aoi_config_default(&cfg);
		cfg.max_players = lobby->max_players ? lobby->max_players : 64u;
		if (cfg.max_players <= 64u) {
			cfg.grid_w = 4u;
			cfg.grid_h = 4u;
		} else if (cfg.max_players <= 256u) {
			cfg.grid_w = 8u;
			cfg.grid_h = 8u;
		}
	}

	hw_rcc_aoi *aoi = calloc(1, sizeof(*aoi));
	if (!aoi) {
		errno = ENOMEM;
		return -1;
	}
	if (hw_rcc_aoi_init(aoi, &cfg) != 0) {
		free(aoi);
		return -1;
	}
	lobby->aoi = aoi;
	lobby->flags |= HW_LOBBY_F_AOI;
	return 0;
}

int hw_lobby_orch_lobby_move_player(hw_lobby_orch *orch, hw_lobby *lobby, uint32_t slot, uint32_t entity_id, float x,
                                    float y, float z, uint16_t yaw, uint16_t state_flags, void *peer_ud) {
	if (!orch || !lobby) {
		errno = EINVAL;
		return -1;
	}
	if (!lobby->aoi) {
		if (hw_lobby_orch_lobby_enable_aoi(orch, lobby, NULL) != 0) return -1;
	}
	int rc = hw_rcc_aoi_player_move(lobby->aoi, slot, entity_id, x, y, z, yaw, state_flags, peer_ud);
	if (rc == 0) lobby->player_count = lobby->aoi->active_players;
	return rc;
}

int hw_lobby_orch_lobby_remove_player(hw_lobby_orch *orch, hw_lobby *lobby, uint32_t slot) {
	if (!orch || !lobby || !lobby->aoi) {
		errno = EINVAL;
		return -1;
	}
	int rc = hw_rcc_aoi_player_remove(lobby->aoi, slot);
	if (rc == 0) lobby->player_count = lobby->aoi->active_players;
	return rc;
}

// ---- Budget-driven round-robin tick loop ------------------------------------------------------

static void lobby_record_overrun(hw_lobby_orch *orch, hw_lobby *l, uint64_t step_us) {
	l->overrun_count++;
	orch->stats.lobby_overruns++;
	uint64_t ratio = (orch->cfg.per_lobby_budget_us > 0) ? (step_us / orch->cfg.per_lobby_budget_us) : 1u;
	if (ratio < 1u) ratio = 1u;
	if (ratio > orch->cfg.max_skip_ticks) ratio = orch->cfg.max_skip_ticks;
	l->skip_ticks = (uint16_t)ratio;
	l->state = HW_LOBBY_STATE_BACKOFF;
}

uint32_t hw_lobby_orch_tick(hw_lobby_orch *orch, uint64_t now_us) {
	if (!orch || !orch->slots) return 0;

	uint64_t tick_start = now_us ? now_us : orch_now_us(orch);
	uint64_t tick_deadline = tick_start + orch->cfg.tick_budget_us;
	uint32_t n = orch->active_count;
	orch->stats.ticks_total++;

	if (n == 0) {
		orch->stats.last_tick_us = 0;
		return 0;
	}

	uint32_t stepped = 0;
	uint32_t visited = 0;
	uint32_t cursor = (orch->rr_cursor < n) ? orch->rr_cursor : 0u;
	uint64_t cur_us = tick_start;

	while (visited < n) {
		if (cur_us >= tick_deadline) {
			uint32_t deferred = n - visited;
			orch->stats.worker_budget_overruns++;
			orch->stats.lobbies_deferred_budget += deferred;
			for (uint32_t k = 0; k < deferred; k++) {
				uint32_t dslot = orch->active_slots[(cursor + k) % n];
				orch->slots[dslot].deferred_count++;
			}
			break;
		}

		uint32_t slot = orch->active_slots[cursor];
		hw_lobby *l = &orch->slots[slot];
		cursor++;
		if (cursor == n) cursor = 0u;
		visited++;

		// Skip-on-overrun backoff: defer heavy lobby without blocking neighbors.
		if (l->skip_ticks > 0) {
			l->skip_ticks--;
			l->deferred_count++;
			orch->stats.lobbies_skipped_overrun++;
			if (l->skip_ticks == 0) l->state = HW_LOBBY_STATE_ACTIVE;
			continue;
		}

		uint64_t lobby_start = cur_us;
		uint64_t worker_rem = (tick_deadline > lobby_start) ? (tick_deadline - lobby_start) : 0u;
		uint64_t lobby_budget = HW_MIN(orch->cfg.per_lobby_budget_us, worker_rem);
		int overrun = 0;

		l->tick++;

		// Phase 1: Luau scripts.
		if ((l->flags & HW_LOBBY_F_SCRIPTS) && orch->script_ops.step) {
			int src = orch->script_ops.step(l->script_state, l->tmpl, l->tick, orch->tick_period_us, lobby_budget,
			                                orch->script_ops.ud);
			if (src > 0) overrun = 1;
		}

		// Mid-lobby overrun guard when scripts + physics/AOI are both active.
		if (!overrun && ((l->flags & HW_LOBBY_F_PHYSICS) || (l->aoi && l->aoi->active_players > 0))) {
			uint64_t mid_us = orch_now_us(orch);
			if (mid_us - lobby_start > orch->cfg.per_lobby_budget_us) {
				overrun = 1;
				cur_us = mid_us;
			}
		}

		// Phase 2: Deterministic physics (skipped immediately if scripts already overran).
		if (!overrun && (l->flags & HW_LOBBY_F_PHYSICS) && orch->physics_ops.step) {
			(void)orch->physics_ops.step(l->physics_state, l->tick, orch->tick_period_us, orch->physics_ops.ud);
		}

		// Phase 3: AOI delta snapshot fan-out over UDP transport.
		if (!overrun && l->aoi && l->aoi->active_players > 0) {
			hw_rcc_aoi_tick_stats aoi_st;
			if (hw_rcc_aoi_flush_tick(l->aoi, (uint32_t)l->tick, l->aoi_radius, orch_aoi_send_cb, orch, &aoi_st) == 0) {
				orch->stats.aoi_packets_sent += aoi_st.packets_sent;
				orch->stats.aoi_bytes_sent += aoi_st.bytes_sent;
			}
			orch_flush_tx_batch(orch);
		}

		cur_us = orch_now_us(orch);
		uint64_t step_us = (cur_us >= lobby_start) ? (cur_us - lobby_start) : 0u;

		l->last_tick_us = cur_us;
		l->last_step_us = (uint32_t)step_us;
		l->total_step_us += step_us;
		if (step_us > l->max_step_us) l->max_step_us = (uint32_t)step_us;
		l->ticks_run++;
		stepped++;
		orch->stats.lobbies_stepped++;

		if (overrun || step_us > orch->cfg.per_lobby_budget_us) lobby_record_overrun(orch, l, step_us);
	}

	orch->rr_cursor = cursor;
	uint64_t tick_elapsed = (cur_us >= tick_start) ? (cur_us - tick_start) : 0u;
	orch->stats.last_tick_us = tick_elapsed;
	if (tick_elapsed > orch->stats.max_tick_us) orch->stats.max_tick_us = tick_elapsed;
	return stepped;
}

// ---- Built-in sandboxed Luau script driver (src/engine/luau_vm.h) -----------------------------

typedef struct default_script_state {
	hw_luau_vm *vm;
	hw_luau_script **scripts;
	size_t script_count;
	uint64_t step_budget;
	int booted;
} default_script_state;

static void *default_script_init(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud) {
	(void)tmpl;
	(void)lobby_id;
	const hw_luau_config *cfg = (const hw_luau_config *)ud;
	default_script_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	st->vm = hw_luau_vm_create(cfg);
	if (!st->vm) {
		free(st);
		return NULL;
	}
	if (hw_luau_roblox_register(st->vm) != 0) {
		hw_luau_vm_destroy(st->vm);
		free(st);
		return NULL;
	}
	hw_luau_roblox_set_era(st->vm, hw_luau_era_for_place(tmpl ? tmpl->game_id : 0u));
	st->step_budget = (cfg && cfg->step_budget > 0) ? cfg->step_budget : HW_LUAU_DEFAULT_STEP_BUDGET;
	return st;
}

static int default_script_step(void *state, const hw_lobby_template *tmpl, uint64_t tick, uint64_t dt_us,
                               uint64_t budget_us, void *ud) {
	(void)budget_us;
	(void)ud;
	default_script_state *st = (default_script_state *)state;
	if (!st || !st->vm) return -1;

	double dt = (double)dt_us / 1000000.0;
	hw_luau_vm_set_tick(st->vm, tick, dt);

	if (!st->booted && tmpl && tmpl->scripts && tmpl->script_count > 0) {
		st->booted = 1;
		st->scripts = calloc(tmpl->script_count, sizeof(*st->scripts));
		if (!st->scripts) return -1;
		for (size_t i = 0; i < tmpl->script_count; i++) {
			const hw_lobby_script_blob *blob = &tmpl->scripts[i];
			if (blob->kind != HW_LOBBY_SCRIPT_SERVER || !blob->bytecode || blob->len == 0) continue;
			hw_luau_script *sc = hw_luau_load_source(st->vm, blob->name ? blob->name : "Script",
			                                         (const char *)blob->bytecode, blob->len);
			if (!sc) continue;
			// Keep the script handle alive for the VM's lifetime so closures registered on
			// RunService.Heartbeat / Stepped / Touched keep valid AST pointers.
			st->scripts[st->script_count++] = sc;
			hw_luau_err err = hw_luau_step(st->vm, sc, st->step_budget);
			if (err == HW_LUAU_ERR_STEP_BUDGET) return 1;
		}
	}

	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err err = hw_luau_roblox_tick(st->vm, tick, dt);
	if (err == HW_LUAU_ERR_STEP_BUDGET) return 1;
	return (err == HW_LUAU_OK) ? 0 : -1;
}

static void default_script_destroy(void *state, void *ud) {
	(void)ud;
	default_script_state *st = (default_script_state *)state;
	if (!st) return;
	hw_luau_vm_destroy(st->vm);
	if (st->scripts) {
		for (size_t i = 0; i < st->script_count; i++) hw_luau_script_free(st->scripts[i]);
		free(st->scripts);
	}
	free(st);
}

static size_t default_script_mem_bytes(const void *state, void *ud) {
	(void)ud;
	const default_script_state *st = (const default_script_state *)state;
	if (!st || !st->vm) return 0;
	return sizeof(*st) + hw_luau_vm_mem_used(st->vm);
}

hw_lobby_script_ops hw_lobby_script_default_ops(const hw_luau_config *cfg) {
	hw_lobby_script_ops ops;
	ops.init = default_script_init;
	ops.step = default_script_step;
	ops.destroy = default_script_destroy;
	ops.mem_bytes = default_script_mem_bytes;
	// Safe cast: default_script_init reads cfg as const hw_luau_config *.
	ops.ud = (void *)(uintptr_t)cfg;
	return ops;
}

int hw_lobby_orch_exec_lua(hw_lobby_orch *orch, uint64_t lobby_id, const char *code, size_t code_len, char *out,
                           size_t out_cap, char *err, size_t err_cap) {
	if (out && out_cap > 0) out[0] = '\0';
	if (err && err_cap > 0) err[0] = '\0';
	if (!orch || !code || code_len == 0) {
		if (err && err_cap > 0) snprintf(err, err_cap, "invalid exec arguments");
		return -1;
	}
	hw_lobby *lobby = hw_lobby_orch_find(orch, lobby_id);
	if (!lobby) {
		if (err && err_cap > 0) snprintf(err, err_cap, "lobby not found");
		return -1;
	}
	if (!lobby->script_state) {
		if (!orch->script_ops.init) {
			if (err && err_cap > 0) snprintf(err, err_cap, "script engine unavailable");
			return -1;
		}
		lobby->script_state = orch->script_ops.init(lobby->tmpl, lobby->lobby_id, orch->script_ops.ud);
		if (!lobby->script_state) {
			if (err && err_cap > 0) snprintf(err, err_cap, "failed to initialize lobby Luau VM");
			return -1;
		}
		lobby->flags |= HW_LOBBY_F_SCRIPTS;
	}
	default_script_state *st = (default_script_state *)lobby->script_state;
	if (!st || !st->vm) {
		if (err && err_cap > 0) snprintf(err, err_cap, "lobby Luau VM missing");
		return -1;
	}
	hw_luau_vm_clear_output(st->vm);
	hw_luau_vm_clear_error(st->vm);
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_vm_exec(st->vm, code, code_len);
	const char *vm_out = hw_luau_vm_output(st->vm);
	if (out && out_cap > 0 && vm_out && vm_out[0]) {
		snprintf(out, out_cap, "%s", vm_out);
	}
	if (rc != HW_LUAU_OK) {
		const char *vm_err = hw_luau_vm_last_error(st->vm);
		if (err && err_cap > 0) {
			snprintf(err, err_cap, "%s", (vm_err && vm_err[0]) ? vm_err : "Luau execution error");
		}
		return -1;
	}
	return 0;
}

// ---- Built-in deterministic physics driver (src/engine/physics.h) -----------------------------

static void *default_physics_init(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud) {
	(void)tmpl;
	(void)lobby_id;
	hw_physics_config cfg;
	if (ud) {
		cfg = *(const hw_physics_config *)ud;
	} else {
		hw_physics_config_default(&cfg);
		cfg.max_bodies = 64u;
		cfg.hash_buckets = 256u;
	}
	hw_physics_world *w = calloc(1, sizeof(*w));
	if (!w) return NULL;
	if (hw_physics_world_init(w, &cfg) != 0) {
		free(w);
		return NULL;
	}
	return w;
}

static int default_physics_step(void *state, uint64_t tick, uint64_t dt_us, void *ud) {
	(void)tick;
	(void)ud;
	hw_physics_world *w = (hw_physics_world *)state;
	if (!w) return -1;
	(void)hw_physics_world_advance(w, (double)dt_us / 1000000.0, 4u);
	return 0;
}

static void default_physics_destroy(void *state, void *ud) {
	(void)ud;
	hw_physics_world *w = (hw_physics_world *)state;
	if (!w) return;
	hw_physics_world_free(w);
	free(w);
}

static size_t default_physics_mem_bytes(const void *state, void *ud) {
	(void)ud;
	const hw_physics_world *w = (const hw_physics_world *)state;
	if (!w) return 0;
	size_t total = sizeof(*w);
	total += (size_t)w->max_bodies * (sizeof(hw_physics_body) + sizeof(uint32_t) * 2u);
	total += (size_t)(w->hash_buckets + 1u) * (sizeof(int32_t) + sizeof(uint32_t));
	total += (size_t)w->max_grid_nodes * sizeof(hw_physics_grid_node);
	total += (size_t)w->max_pairs * sizeof(hw_physics_pair);
	total += (size_t)w->max_contacts * sizeof(hw_physics_contact);
	return total;
}

hw_lobby_physics_ops hw_lobby_physics_default_ops(const hw_physics_config *cfg) {
	hw_lobby_physics_ops ops;
	ops.init = default_physics_init;
	ops.step = default_physics_step;
	ops.destroy = default_physics_destroy;
	ops.mem_bytes = default_physics_mem_bytes;
	// Safe cast: default_physics_init reads cfg as const hw_physics_config *.
	ops.ud = (void *)(uintptr_t)cfg;
	return ops;
}

// ---- Diagnostics ------------------------------------------------------------------------------

void hw_lobby_orch_stats_get(const hw_lobby_orch *orch, hw_lobby_orch_stats *out) {
	if (!out) return;
	memset(out, 0, sizeof(*out));
	if (!orch) return;
	*out = orch->stats;
}

size_t hw_lobby_sizeof(void) {
	return sizeof(hw_lobby);
}

size_t hw_lobby_slot_overhead_bytes(const hw_lobby_orch *orch) {
	size_t base = sizeof(hw_lobby) + sizeof(uint32_t) * 2u;
	if (!orch || orch->cfg.max_lobbies == 0) return base + sizeof(hw_lobby_id_entry) * 2u;
	return base + ((size_t)orch->id_map_cap * sizeof(hw_lobby_id_entry)) / orch->cfg.max_lobbies;
}

size_t hw_lobby_orch_mutable_bytes(const hw_lobby_orch *orch) {
	if (!orch) return 0;
	size_t total = sizeof(*orch);
	if (orch->slots) total += (size_t)orch->cfg.max_lobbies * sizeof(hw_lobby);
	if (orch->active_slots) total += (size_t)orch->cfg.max_lobbies * sizeof(uint32_t);
	if (orch->free_slots) total += (size_t)orch->cfg.max_lobbies * sizeof(uint32_t);
	if (orch->id_map) total += (size_t)orch->id_map_cap * sizeof(hw_lobby_id_entry);

	for (uint32_t i = 0; i < orch->active_count; i++) {
		const hw_lobby *l = &orch->slots[orch->active_slots[i]];
		if (l->script_state && orch->script_ops.mem_bytes) {
			total += orch->script_ops.mem_bytes(l->script_state, orch->script_ops.ud);
		}
		if (l->physics_state && orch->physics_ops.mem_bytes) {
			total += orch->physics_ops.mem_bytes(l->physics_state, orch->physics_ops.ud);
		}
		if (l->aoi) {
			total += sizeof(hw_rcc_aoi);
			total += (size_t)l->aoi->max_players * sizeof(hw_rcc_aoi_slot);
			total += (size_t)l->aoi->cell_count * (sizeof(uint32_t) * 2u + sizeof(hw_rcc_aoi_cell_buf));
			total += (size_t)l->aoi->dirty_words * sizeof(uint64_t);
		}
	}
	return total;
}
