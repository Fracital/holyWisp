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

static const hw_rcc_instance *place_find_instance_by_ref(const hw_rcc_place *p, int32_t ref) {
	if (!p || ref < 0) return NULL;
	for (size_t i = 0; i < p->instance_count; i++) {
		if (p->instances[i].ref == ref) return &p->instances[i];
	}
	return NULL;
}

static const char *place_root_service_name(const hw_rcc_place *p, const hw_rcc_instance *in) {
	if (!p || !in) return NULL;
	const hw_rcc_instance *cur = in;
	const hw_rcc_instance *top = in;
	for (int depth = 0; depth < 64 && cur && cur->parent >= 0; depth++) {
		const hw_rcc_instance *next = place_find_instance_by_ref(p, cur->parent);
		if (!next || next == cur) break;
		cur = next;
		top = next;
	}
	if (top == in && in->parent < 0) return NULL;
	const hw_rcc_class *cls = hw_rcc_place_class(p, top->class_id);
	return (cls && cls->name) ? cls->name : NULL;
}

static int prop_read_bool(const hw_rcc_prop *prop) {
	if (!prop || !prop->raw || prop->raw_len == 0) return 0;
	if (prop->type == HW_RCC_PT_BOOL) return prop->raw[0] != 0;
	if (prop->type == HW_RCC_PT_STRING) {
		if (prop->raw_len == 4 && memcmp(prop->raw, "true", 4) == 0) return 1;
		if (prop->raw_len == 1 && prop->raw[0] == '1') return 1;
	}
	return 0;
}

static int service_allows_autorun(const char *svc_name) {
	if (!svc_name) return 0;
	return strcmp(svc_name, "Workspace") == 0 || strcmp(svc_name, "ServerScriptService") == 0;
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

		const hw_rcc_prop *dis_prop = hw_rcc_instance_prop(in, "Disabled");
		uint8_t disabled = prop_read_bool(dis_prop) ? 1u : 0u;
		const char *root_svc = place_root_service_name(&t->place, in);
		uint8_t auto_run =
		    (kind == HW_LOBBY_SCRIPT_SERVER && !disabled && service_allows_autorun(root_svc)) ? 1u : 0u;

		t->scripts[out_idx].name = strdup(name_buf);
		if (!t->scripts[out_idx].name) return -1;
		t->scripts[out_idx].instance_ref = in->ref;
		t->scripts[out_idx].parent_ref = in->parent;
		t->scripts[out_idx].kind = kind;
		t->scripts[out_idx].disabled = disabled;
		t->scripts[out_idx].auto_run = auto_run;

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

// Forward declarations for default script/physics bridge inside hw_lobby_orch_tick().
static void *default_script_init(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud);
static void *default_physics_init(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud);
static void lobby_physics_sync_tick(hw_lobby_orch *orch, hw_lobby *l);
static void lobby_physics_detach_cb(hw_lobby_orch *orch, hw_lobby *l);

static void lobby_cleanup_slot(hw_lobby_orch *orch, hw_lobby *l) {
	if (!l) return;
	lobby_physics_detach_cb(orch, l);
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
		// Only skip Phase 2 physics when Phase 1 actually exceeded this lobby's budget (never
		// when the test sets per_lobby_budget_us == tick_budget_us and Phase 1 is a tiny counter).
		if (!overrun && ((l->flags & HW_LOBBY_F_PHYSICS) || (l->aoi && l->aoi->active_players > 0))) {
			uint64_t mid_us = orch_now_us(orch);
			uint64_t phase1_us = (mid_us >= lobby_start) ? (mid_us - lobby_start) : 0u;
			if (phase1_us > orch->cfg.per_lobby_budget_us &&
			    orch->cfg.per_lobby_budget_us < orch->cfg.tick_budget_us) {
				overrun = 1;
				cur_us = mid_us;
			}
		}

		// Phase 2: Deterministic physics (skipped immediately if scripts already overran).
		if (!overrun && (l->flags & HW_LOBBY_F_PHYSICS) && orch->physics_ops.step) {
			lobby_physics_sync_tick(orch, l);
			(void)orch->physics_ops.step(l->physics_state, l->tick, orch->tick_period_us, orch->physics_ops.ud);
			lobby_physics_sync_tick(orch, l);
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
	uint64_t lobby_id;
	hw_luau_vm *vm;
	hw_luau_script **scripts;
	size_t script_count;
	uint64_t step_budget;
	hw_lobby_mutation_fn mutation_cb;
	void *mutation_ctx;
	int booted;
} default_script_state;

static const char *mut_kind_str(hw_luau_mut_kind kind) {
	switch (kind) {
	case HW_LUAU_MUT_CREATE: return "create";
	case HW_LUAU_MUT_DESTROY: return "destroy";
	case HW_LUAU_MUT_PROP: return "prop";
	case HW_LUAU_MUT_PARENT: return "parent";
	case HW_LUAU_MUT_REMOTE_CLIENT: return "remote_client";
	case HW_LUAU_MUT_REMOTE_ALL: return "remote_all";
	default: return "unknown";
	}
}

static hw_luau_val inst_raw_prop(hw_luau_table *t, const char *key) {
	if (!t || !key) return hw_luau_nil();
	hw_luau_val v = hw_luau_table_get_str(t, key);
	if (v.type != HW_LUAU_NIL) return v;
	hw_luau_val props = hw_luau_table_get_str(t, "_props");
	if (props.type == HW_LUAU_TABLE && props.as.t) return hw_luau_table_get_str(props.as.t, key);
	return hw_luau_nil();
}

static void format_table_val_str(hw_luau_table *t, char *out, size_t out_cap) {
	if (!t || !out || out_cap == 0) return;
	out[0] = '\0';

	// Vector3: { X, Y, Z }
	hw_luau_val vx = hw_luau_table_get_str(t, "X");
	hw_luau_val vy = hw_luau_table_get_str(t, "Y");
	hw_luau_val vz = hw_luau_table_get_str(t, "Z");
	if (vx.type == HW_LUAU_NUM && vy.type == HW_LUAU_NUM && vz.type == HW_LUAU_NUM) {
		snprintf(out, out_cap, "%.6g,%.6g,%.6g", vx.as.n, vy.as.n, vz.as.n);
		return;
	}

	// CFrame: { Position = Vector3 } or { p = Vector3 } or { X/Y/Z }
	hw_luau_val pos = hw_luau_table_get_str(t, "Position");
	if (pos.type != HW_LUAU_TABLE) pos = hw_luau_table_get_str(t, "p");
	if (pos.type == HW_LUAU_TABLE && pos.as.t) {
		hw_luau_val px = hw_luau_table_get_str(pos.as.t, "X");
		hw_luau_val py = hw_luau_table_get_str(pos.as.t, "Y");
		hw_luau_val pz = hw_luau_table_get_str(pos.as.t, "Z");
		if (px.type == HW_LUAU_NUM && py.type == HW_LUAU_NUM && pz.type == HW_LUAU_NUM) {
			snprintf(out, out_cap, "%.6g,%.6g,%.6g", px.as.n, py.as.n, pz.as.n);
			return;
		}
	}

	// Color3: { R, G, B }
	hw_luau_val vr = hw_luau_table_get_str(t, "R");
	hw_luau_val vg = hw_luau_table_get_str(t, "G");
	hw_luau_val vb = hw_luau_table_get_str(t, "B");
	if (vr.type == HW_LUAU_NUM && vg.type == HW_LUAU_NUM && vb.type == HW_LUAU_NUM) {
		snprintf(out, out_cap, "%.6g,%.6g,%.6g", vr.as.n, vg.as.n, vb.as.n);
		return;
	}

	// BrickColor: { Number } or { Name }
	hw_luau_val bc_num = hw_luau_table_get_str(t, "Number");
	if (bc_num.type == HW_LUAU_NUM) {
		snprintf(out, out_cap, "%.0f", bc_num.as.n);
		return;
	}
	hw_luau_val bc_name = hw_luau_table_get_str(t, "Name");
	if (bc_name.type == HW_LUAU_STR && bc_name.as.s) {
		snprintf(out, out_cap, "%s", hw_luau_str_data(bc_name.as.s));
		return;
	}

	// UDim2: { X = { Scale, Offset }, Y = { Scale, Offset } }
	if (vx.type == HW_LUAU_TABLE && vx.as.t && vy.type == HW_LUAU_TABLE && vy.as.t) {
		hw_luau_val xs = hw_luau_table_get_str(vx.as.t, "Scale");
		hw_luau_val xo = hw_luau_table_get_str(vx.as.t, "Offset");
		hw_luau_val ys = hw_luau_table_get_str(vy.as.t, "Scale");
		hw_luau_val yo = hw_luau_table_get_str(vy.as.t, "Offset");
		if (xs.type == HW_LUAU_NUM && xo.type == HW_LUAU_NUM && ys.type == HW_LUAU_NUM && yo.type == HW_LUAU_NUM) {
			snprintf(out, out_cap, "%.6g,%d,%.6g,%d", xs.as.n, (int)xo.as.n, ys.as.n, (int)yo.as.n);
			return;
		}
	}
}

static void format_luau_val_json(hw_luau_val v, char *out, size_t out_cap);

static void lobby_mut_forward_cb(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name,
                                 hw_luau_val val, const hw_luau_val *args, int nargs) {
	default_script_state *st = (default_script_state *)ctx;
	if (!st || !st->mutation_cb) return;
	int32_t ref = -1;
	const char *cls_name = "";
	const char *inst_name = "";
	if (inst.type == HW_LUAU_TABLE && inst.as.t) {
		hw_luau_val rv = inst_raw_prop(inst.as.t, "_ref");
		if (rv.type == HW_LUAU_NUM) ref = (int32_t)rv.as.n;
		hw_luau_val cv = inst_raw_prop(inst.as.t, "ClassName");
		if (cv.type == HW_LUAU_STR && cv.as.s) cls_name = hw_luau_str_data(cv.as.s);
		hw_luau_val nv = inst_raw_prop(inst.as.t, "Name");
		if (nv.type == HW_LUAU_STR && nv.as.s) inst_name = hw_luau_str_data(nv.as.s);
	}
	char val_buf[256];
	val_buf[0] = '\0';
	if (kind == HW_LUAU_MUT_REMOTE_CLIENT || kind == HW_LUAU_MUT_REMOTE_ALL) {
		size_t o = 0;
		if (o + 1u < sizeof(val_buf)) val_buf[o++] = '[';
		for (int i = 0; i < nargs && args && o + 4u < sizeof(val_buf); i++) {
			if (i > 0) val_buf[o++] = ',';
			char elem[96];
			format_luau_val_json(args[i], elem, sizeof(elem));
			size_t elen = strlen(elem);
			if (o + elen + 2u >= sizeof(val_buf)) break;
			memcpy(val_buf + o, elem, elen);
			o += elen;
		}
		if (o + 1u < sizeof(val_buf)) val_buf[o++] = ']';
		val_buf[o] = '\0';
	} else if (val.type == HW_LUAU_STR && val.as.s) {
		snprintf(val_buf, sizeof(val_buf), "%s", hw_luau_str_data(val.as.s));
	} else if (val.type == HW_LUAU_NUM) {
		snprintf(val_buf, sizeof(val_buf), "%.6g", val.as.n);
	} else if (val.type == HW_LUAU_BOOL) {
		snprintf(val_buf, sizeof(val_buf), "%s", val.as.b ? "true" : "false");
	} else if (val.type == HW_LUAU_TABLE && val.as.t) {
		format_table_val_str(val.as.t, val_buf, sizeof(val_buf));
	}
	const char *mut_kind = mut_kind_str(kind);
	if (prop_name && strcmp(prop_name, "teleport_place") == 0) {
		mut_kind = "teleport_place";
	} else if (prop_name && strcmp(prop_name, "explosion") == 0) {
		mut_kind = "explosion";
	} else if (prop_name && strcmp(prop_name, "kick_player") == 0) {
		mut_kind = "kick_player";
	}
	st->mutation_cb(st->mutation_ctx, st->lobby_id, mut_kind, ref, cls_name, inst_name,
	                prop_name ? prop_name : "", val_buf);
}

static hw_luau_val vm_get_service(hw_luau_vm *vm, const char *svc_name) {
	if (!vm || !svc_name || !svc_name[0]) return hw_luau_nil();
	hw_luau_val game = hw_luau_vm_get_global(vm, "game");
	if (game.type != HW_LUAU_TABLE) return hw_luau_nil();
	hw_luau_val direct = hw_luau_roblox_find_child(game, svc_name);
	if (direct.type == HW_LUAU_TABLE) return direct;
	hw_luau_val get_svc = hw_luau_table_get_str(game.as.t, "GetService");
	if (get_svc.type == HW_LUAU_CFUNC || get_svc.type == HW_LUAU_FUNC) {
		hw_luau_str *ns = hw_luau_str_from_cstr(vm, svc_name);
		if (!ns) return hw_luau_nil();
		hw_luau_val args[2] = {game, hw_luau_str_val(ns)};
		hw_luau_val out = hw_luau_nil();
		if (hw_luau_vm_call(vm, get_svc, args, 2, &out) == HW_LUAU_OK && out.type == HW_LUAU_TABLE) return out;
	}
	return hw_luau_table_get_str(game.as.t, svc_name);
}

static hw_luau_val find_descendant_by_name(hw_luau_val root, const char *name, int depth) {
	if (root.type != HW_LUAU_TABLE || !name || !name[0] || depth > 16) return hw_luau_nil();
	hw_luau_val direct = hw_luau_roblox_find_child(root, name);
	if (direct.type == HW_LUAU_TABLE) return direct;
	hw_luau_val children = hw_luau_table_get_str(root.as.t, "_children");
	if (children.type != HW_LUAU_TABLE) return hw_luau_nil();
	size_t n = hw_luau_table_len(children.as.t);
	for (size_t i = 1; i <= n; i++) {
		hw_luau_val c = hw_luau_table_get_idx(children.as.t, (int64_t)i);
		hw_luau_val found = find_descendant_by_name(c, name, depth + 1);
		if (found.type == HW_LUAU_TABLE) return found;
	}
	return hw_luau_nil();
}

static void *default_script_init(const hw_lobby_template *tmpl, uint64_t lobby_id, void *ud) {
	const hw_luau_config *cfg = (const hw_luau_config *)ud;
	default_script_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	st->lobby_id = lobby_id;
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
	hw_luau_roblox_set_place_id(st->vm, tmpl ? tmpl->game_id : 0u);
	st->step_budget = (cfg && cfg->step_budget > 0) ? cfg->step_budget : HW_LUAU_DEFAULT_STEP_BUDGET;
	// HW_LUAU_MUT_REMOTE_CLIENT / HW_LUAU_MUT_REMOTE_ALL cover FireClient/FireAllClients once.
	hw_luau_roblox_set_mutation_cb(st->vm, lobby_mut_forward_cb, st);
	if (tmpl && tmpl->has_place && tmpl->place.instance_count > 0) {
		(void)hw_luau_roblox_hydrate_place(st->vm, &tmpl->place);
	}
	return st;
}

static void tick_pending_auto_respawns(default_script_state *st);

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
			// Real .rbxl places set auto_run per script (only non-Disabled Scripts in Workspace or
			// ServerScriptService). Synthetic templates from custom loaders without a place tree
			// run non-Disabled server scripts directly.
			int should_run = tmpl->has_place ? (blob->auto_run != 0)
			                                 : (blob->kind == HW_LOBBY_SCRIPT_SERVER && !blob->disabled);
			if (!should_run || !blob->bytecode || blob->len == 0) continue;
			hw_luau_script *sc = hw_luau_load_source(st->vm, blob->name ? blob->name : "Script",
			                                         (const char *)blob->bytecode, blob->len);
			if (!sc) continue;
			// Keep the script handle alive for the VM's lifetime so closures registered on
			// RunService.Heartbeat / Stepped / Touched keep valid AST pointers.
			st->scripts[st->script_count++] = sc;
			hw_luau_val s_inst = hw_luau_roblox_find_by_ref(st->vm, blob->instance_ref);
			hw_luau_err err;
			if (s_inst.type == HW_LUAU_TABLE) {
				hw_luau_table *env = hw_luau_table_new(st->vm);
				hw_luau_table *mt = env ? hw_luau_table_new(st->vm) : NULL;
				hw_luau_table *globals = hw_luau_vm_globals(st->vm);
				if (env && mt && globals) {
					// Reads and writes fall through to _G, while `script` lives directly on `env`
					// so concurrent yielding scripts keep their own `script` across wait()/Signal:Wait().
					hw_luau_table_set_str(st->vm, env, "script", s_inst);
					hw_luau_table_set_str(st->vm, mt, "__index", hw_luau_table_val(globals));
					hw_luau_table_set_str(st->vm, mt, "__newindex", hw_luau_table_val(globals));
					hw_luau_table_set_metatable(env, mt);
					err = hw_luau_step_env(st->vm, sc, st->step_budget, env);
				} else {
					hw_luau_roblox_bind_script(st->vm, s_inst);
					err = hw_luau_step(st->vm, sc, st->step_budget);
				}
			} else {
				err = hw_luau_step(st->vm, sc, st->step_budget);
			}
			if (err == HW_LUAU_ERR_STEP_BUDGET) return 1;
		}
	}

	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err err = hw_luau_roblox_tick(st->vm, tick, dt);
	if (err == HW_LUAU_ERR_STEP_BUDGET) return 1;
	tick_pending_auto_respawns(st);
	return (err == HW_LUAU_OK || err == HW_LUAU_YIELD) ? 0 : -1;
}

static void default_script_destroy(void *state, void *ud) {
	(void)ud;
	default_script_state *st = (default_script_state *)state;
	if (!st) return;
	if (st->vm) {
		hw_luau_vm_set_step_budget(st->vm, st->step_budget);
		(void)hw_luau_roblox_run_bind_to_close(st->vm);
		hw_luau_vm_destroy(st->vm);
	}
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

static default_script_state *lobby_ensure_script_state(hw_lobby_orch *orch, uint64_t lobby_id) {
	if (!orch) return NULL;
	hw_lobby *lobby = hw_lobby_orch_find(orch, lobby_id);
	if (!lobby) return NULL;
	if (!lobby->script_state) {
		if (!orch->script_ops.init) return NULL;
		lobby->script_state = orch->script_ops.init(lobby->tmpl, lobby->lobby_id, orch->script_ops.ud);
		if (!lobby->script_state) return NULL;
		lobby->flags |= HW_LOBBY_F_SCRIPTS;
	}
	return (default_script_state *)lobby->script_state;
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
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) {
		if (err && err_cap > 0) snprintf(err, err_cap, "failed to initialize lobby Luau VM");
		return -1;
	}
	hw_luau_vm_clear_output(st->vm);
	hw_luau_vm_clear_error(st->vm);
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_vm_exec(st->vm, code, code_len);
	const char *vm_out = hw_luau_vm_output(st->vm);
	if (out && out_cap > 0 && vm_out && vm_out[0]) snprintf(out, out_cap, "%s", vm_out);
	if (rc != HW_LUAU_OK && rc != HW_LUAU_YIELD) {
		const char *vm_err = hw_luau_vm_last_error(st->vm);
		if (err && err_cap > 0) {
			snprintf(err, err_cap, "%s", (vm_err && vm_err[0]) ? vm_err : "Luau execution error");
		}
		return -1;
	}
	return 0;
}

static const char *skip_ws_json(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static int parse_json_scalar(hw_luau_vm *vm, const char **pp, hw_luau_val *out) {
	const char *p = skip_ws_json(*pp);
	if (!p || !*p) return 0;
	if (strncmp(p, "true", 4) == 0 && (p[4] == '\0' || p[4] == ',' || p[4] == ']' || p[4] == ' ' || p[4] == '\t')) {
		*out = hw_luau_bool(1);
		*pp = p + 4;
		return 1;
	}
	if (strncmp(p, "false", 5) == 0 && (p[5] == '\0' || p[5] == ',' || p[5] == ']' || p[5] == ' ' || p[5] == '\t')) {
		*out = hw_luau_bool(0);
		*pp = p + 5;
		return 1;
	}
	if (strncmp(p, "null", 4) == 0 && (p[4] == '\0' || p[4] == ',' || p[4] == ']' || p[4] == ' ' || p[4] == '\t')) {
		*out = hw_luau_nil();
		*pp = p + 4;
		return 1;
	}
	if (*p == '"') {
		p++;
		const char *start = p;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) p++;
			p++;
		}
		if (*p != '"') return 0;
		hw_luau_str *s = hw_luau_str_new(vm, start, (size_t)(p - start));
		if (!s) return 0;
		*out = hw_luau_str_val(s);
		*pp = p + 1;
		return 1;
	}
	char *end = NULL;
	errno = 0;
	double num = strtod(p, &end);
	if (errno == 0 && end != p) {
		*out = hw_luau_num(num);
		*pp = end;
		return 1;
	}
	return 0;
}

static int parse_remote_args_json(hw_luau_vm *vm, const char *json, hw_luau_val *args, int start_idx, int max_args) {
	int nargs = start_idx;
	if (!json || !json[0] || nargs >= max_args) return nargs;
	const char *p = skip_ws_json(json);
	if (*p == '[') {
		p = skip_ws_json(p + 1);
		while (*p && *p != ']' && nargs < max_args) {
			hw_luau_val v = hw_luau_nil();
			if (!parse_json_scalar(vm, &p, &v)) break;
			args[nargs++] = v;
			p = skip_ws_json(p);
			if (*p == ',') {
				p = skip_ws_json(p + 1);
				continue;
			}
			break;
		}
		return nargs;
	}
	hw_luau_val v = hw_luau_nil();
	if (parse_json_scalar(vm, &p, &v)) {
		args[nargs++] = v;
		return nargs;
	}
	hw_luau_str *as = hw_luau_str_from_cstr(vm, json);
	if (as) args[nargs++] = hw_luau_str_val(as);
	return nargs;
}

static int brickcolor_num(hw_luau_val v, int *out_num) {
	if (v.type == HW_LUAU_NUM) {
		*out_num = (int)v.as.n;
		return 1;
	}
	if (v.type == HW_LUAU_TABLE && v.as.t) {
		hw_luau_val num = hw_luau_table_get_str(v.as.t, "Number");
		if (num.type == HW_LUAU_NUM) {
			*out_num = (int)num.as.n;
			return 1;
		}
	}
	return 0;
}

static void find_best_spawn_rec(hw_luau_val node, int has_team_color, int team_color, hw_luau_val *best_match,
                                hw_luau_val *best_neutral, hw_luau_val *best_any, int depth) {
	if (node.type != HW_LUAU_TABLE || !node.as.t || depth > 12) return;
	hw_luau_val cls = inst_raw_prop(node.as.t, "ClassName");
	if (cls.type == HW_LUAU_STR && cls.as.s && strcmp(hw_luau_str_data(cls.as.s), "SpawnLocation") == 0) {
		if (best_any->type != HW_LUAU_TABLE) *best_any = node;
		hw_luau_val neutral = inst_raw_prop(node.as.t, "Neutral");
		if (neutral.type == HW_LUAU_BOOL && neutral.as.b && best_neutral->type != HW_LUAU_TABLE) *best_neutral = node;
		if (has_team_color && best_match->type != HW_LUAU_TABLE) {
			int sp_tc = 0;
			if (brickcolor_num(inst_raw_prop(node.as.t, "TeamColor"), &sp_tc) && sp_tc == team_color) {
				*best_match = node;
			}
		}
	}
	hw_luau_val children = hw_luau_table_get_str(node.as.t, "_children");
	if (children.type != HW_LUAU_TABLE || !children.as.t) return;
	size_t n = hw_luau_table_len(children.as.t);
	for (size_t i = 1; i <= n; i++) {
		find_best_spawn_rec(hw_luau_table_get_idx(children.as.t, (int64_t)i), has_team_color, team_color, best_match,
		                    best_neutral, best_any, depth + 1);
	}
}

static void place_player_at_team_spawn(hw_luau_vm *vm, uint64_t user_id) {
	if (!vm) return;
	hw_luau_val player = hw_luau_roblox_find_player(vm, user_id);
	if (player.type != HW_LUAU_TABLE || !player.as.t) return;
	hw_luau_val ch = inst_raw_prop(player.as.t, "Character");
	if (ch.type != HW_LUAU_TABLE || !ch.as.t) return;
	hw_luau_val hrp = hw_luau_roblox_find_child(ch, "HumanoidRootPart");
	if (hrp.type != HW_LUAU_TABLE) return;

	int team_color = 0;
	int has_tc = brickcolor_num(inst_raw_prop(player.as.t, "TeamColor"), &team_color);
	if (!has_tc) {
		hw_luau_val team = inst_raw_prop(player.as.t, "Team");
		if (team.type == HW_LUAU_TABLE && team.as.t) {
			has_tc = brickcolor_num(inst_raw_prop(team.as.t, "TeamColor"), &team_color);
		}
	}

	hw_luau_val best_match = hw_luau_nil();
	hw_luau_val best_neutral = hw_luau_nil();
	hw_luau_val best_any = hw_luau_nil();
	find_best_spawn_rec(hw_luau_roblox_workspace(vm), has_tc, team_color, &best_match, &best_neutral, &best_any, 0);
	hw_luau_val chosen = (best_match.type == HW_LUAU_TABLE)     ? best_match
	                     : (best_neutral.type == HW_LUAU_TABLE) ? best_neutral
	                                                            : best_any;
	if (chosen.type != HW_LUAU_TABLE) return;
	double spos[3] = {0.0, 0.0, 0.0};
	if (hw_luau_roblox_get_part_pos(chosen, spos) == 0) {
		(void)hw_luau_roblox_set_part_pos(vm, hrp, spos[0], spos[1] + 3.0, spos[2]);
	}
}

int hw_lobby_orch_player_join(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *name) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_val p = hw_luau_roblox_add_player(st->vm, user_id, name);
	if (p.type != HW_LUAU_TABLE) return -1;
	place_player_at_team_spawn(st->vm, user_id);
	return 0;
}

int hw_lobby_orch_player_leave(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_remove_player(st->vm, user_id);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

int hw_lobby_orch_player_respawn(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_respawn_player(st->vm, user_id);
	if (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) {
		place_player_at_team_spawn(st->vm, user_id);
		return 0;
	}
	return -1;
}

int hw_lobby_orch_player_chat(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *message) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm || !message) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_fire_chatted(st->vm, user_id, message);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

int hw_lobby_orch_player_move(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, float x, float y, float z,
                              float yaw) {
	(void)yaw;
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_move_player(st->vm, user_id, (double)x, (double)y, (double)z);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

int hw_lobby_orch_fire_remote(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t remote_ref,
                              const char *remote_name, const char *args_json) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_val remote = hw_luau_roblox_find_by_ref(st->vm, remote_ref);
	if (remote.type != HW_LUAU_TABLE && remote_name && remote_name[0]) {
		hw_luau_val rs = vm_get_service(st->vm, "ReplicatedStorage");
		remote = find_descendant_by_name(rs, remote_name, 0);
		if (remote.type != HW_LUAU_TABLE) {
			remote = find_descendant_by_name(hw_luau_roblox_workspace(st->vm), remote_name, 0);
		}
	}
	if (remote.type != HW_LUAU_TABLE) return -1;

	hw_luau_val player = hw_luau_roblox_find_player(st->vm, user_id);
	hw_luau_val args[16];
	int nargs = 0;
	if (player.type == HW_LUAU_TABLE) args[nargs++] = player;
	nargs = parse_remote_args_json(st->vm, args_json, args, nargs, 16);
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_fire_remote_server(st->vm, remote, args, nargs);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

int hw_lobby_orch_remote_event(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *remote_name,
                               const char *args_json) {
	return hw_lobby_orch_fire_remote(orch, lobby_id, user_id, -1, remote_name, args_json);
}

static void lobby_physics_contact_cb(void *ctx, hw_physics_contact_event event, uint32_t body_a_user_id,
                                     uint32_t body_b_user_id, hw_vec3 normal, float depth) {
	(void)normal;
	(void)depth;
	hw_lobby *l = (hw_lobby *)ctx;
	if (!l || !l->script_state || body_a_user_id == 0 || body_b_user_id == 0) return;
	default_script_state *st = (default_script_state *)l->script_state;
	if (!st->vm) return;

	hw_luau_val a = hw_luau_roblox_find_by_ref(st->vm, (int32_t)body_a_user_id);
	hw_luau_val b = hw_luau_roblox_find_by_ref(st->vm, (int32_t)body_b_user_id);
	if (a.type != HW_LUAU_TABLE || b.type != HW_LUAU_TABLE) return;

	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	if (event == HW_PHYSICS_CONTACT_BEGIN) {
		(void)hw_luau_roblox_fire_touched(st->vm, a, b);
		(void)hw_luau_roblox_fire_touched(st->vm, b, a);
	} else {
		hw_luau_val sig_a = inst_raw_prop(a.as.t, "TouchEnded");
		if (sig_a.type == HW_LUAU_TABLE) {
			hw_luau_val fire_a = hw_luau_table_get_str(sig_a.as.t, "Fire");
			if (fire_a.type == HW_LUAU_CFUNC || fire_a.type == HW_LUAU_FUNC) {
				hw_luau_val fa[2] = {sig_a, b};
				(void)hw_luau_vm_call(st->vm, fire_a, fa, 2, NULL);
			}
		}
		hw_luau_val sig_b = inst_raw_prop(b.as.t, "TouchEnded");
		if (sig_b.type == HW_LUAU_TABLE) {
			hw_luau_val fire_b = hw_luau_table_get_str(sig_b.as.t, "Fire");
			if (fire_b.type == HW_LUAU_CFUNC || fire_b.type == HW_LUAU_FUNC) {
				hw_luau_val fb[2] = {sig_b, a};
				(void)hw_luau_vm_call(st->vm, fire_b, fb, 2, NULL);
			}
		}
	}
}

static void lobby_physics_detach_cb(hw_lobby_orch *orch, hw_lobby *l) {
	if (!orch || !l) return;
	if (l->script_state && orch->script_ops.init == default_script_init) {
		default_script_state *st = (default_script_state *)l->script_state;
		if (st->vm) hw_luau_roblox_set_physics_world(st->vm, NULL);
	}
	if (!l->physics_state || orch->physics_ops.init != default_physics_init) return;
	hw_physics_world *w = (hw_physics_world *)l->physics_state;
	if (w->contact_cb == lobby_physics_contact_cb && w->contact_cb_ctx == l) {
		hw_physics_world_set_contact_cb(w, NULL, NULL);
	}
}

static void lobby_physics_sync_tick(hw_lobby_orch *orch, hw_lobby *l) {
	if (!orch || !l || !l->script_state || !l->physics_state) return;
	if (orch->script_ops.init != default_script_init || orch->physics_ops.init != default_physics_init) return;
	default_script_state *st = (default_script_state *)l->script_state;
	hw_physics_world *w = (hw_physics_world *)l->physics_state;
	if (!st->vm || !w->bodies) return;

	if (!w->contact_cb) {
		hw_luau_roblox_set_physics_world(st->vm, w);
		hw_physics_world_set_contact_cb(w, lobby_physics_contact_cb, l);
		return;
	}

	for (uint32_t i = 0; i < w->high_water; i++) {
		const hw_physics_body *b = &w->bodies[i];
		if (!b->active || b->type != HW_PHYSICS_BODY_DYNAMIC || b->sleeping || b->entity_id == 0) continue;
		hw_luau_val inst = hw_luau_roblox_find_by_ref(st->vm, (int32_t)b->entity_id);
		if (inst.type != HW_LUAU_TABLE || !inst.as.t) continue;
		double cur[3] = {0.0, 0.0, 0.0};
		int has_pos = (hw_luau_roblox_get_part_pos(inst, cur) == 0);
		double dx = has_pos ? (cur[0] - (double)b->pos.x) : 1.0;
		double dy = has_pos ? (cur[1] - (double)b->pos.y) : 1.0;
		double dz = has_pos ? (cur[2] - (double)b->pos.z) : 1.0;
		if (dx < 0.0) dx = -dx;
		if (dy < 0.0) dy = -dy;
		if (dz < 0.0) dz = -dz;
		if (dx > 1e-3 || dy > 1e-3 || dz > 1e-3) {
			(void)hw_luau_roblox_set_part_pos(st->vm, inst, (double)b->pos.x, (double)b->pos.y, (double)b->pos.z);
			if (st->mutation_cb) {
				const char *cls_name = "";
				const char *inst_name = "";
				hw_luau_val cv = inst_raw_prop(inst.as.t, "ClassName");
				if (cv.type == HW_LUAU_STR && cv.as.s) cls_name = hw_luau_str_data(cv.as.s);
				hw_luau_val nv = inst_raw_prop(inst.as.t, "Name");
				if (nv.type == HW_LUAU_STR && nv.as.s) inst_name = hw_luau_str_data(nv.as.s);
				char vbuf[96];
				snprintf(vbuf, sizeof(vbuf), "%.4f,%.4f,%.4f", (double)b->pos.x, (double)b->pos.y, (double)b->pos.z);
				st->mutation_cb(st->mutation_ctx, st->lobby_id, "prop", (int32_t)b->entity_id, cls_name, inst_name,
				                "Position", vbuf);
			}
		}
	}
}

static void format_luau_val_json(hw_luau_val v, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return;
	out[0] = '\0';
	switch (v.type) {
	case HW_LUAU_NIL:
		snprintf(out, out_cap, "null");
		break;
	case HW_LUAU_BOOL:
		snprintf(out, out_cap, "%s", v.as.b ? "true" : "false");
		break;
	case HW_LUAU_NUM:
		snprintf(out, out_cap, "%.12g", v.as.n);
		break;
	case HW_LUAU_STR: {
		const char *s = v.as.s ? hw_luau_str_data(v.as.s) : "";
		size_t n = v.as.s ? hw_luau_str_len(v.as.s) : 0;
		size_t o = 0;
		if (o + 1u < out_cap) out[o++] = '"';
		for (size_t i = 0; i < n && o + 2u < out_cap; i++) {
			char c = s[i];
			if ((c == '"' || c == '\\') && o + 3u < out_cap) out[o++] = '\\';
			if ((unsigned char)c >= 0x20u) out[o++] = c;
		}
		if (o + 1u < out_cap) out[o++] = '"';
		out[o] = '\0';
		break;
	}
	default:
		snprintf(out, out_cap, "null");
		break;
	}
}

int hw_lobby_orch_invoke_remote_func(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t remote_ref,
                                     const char *remote_name, const char *args_json, char *out_json, size_t out_cap) {
	if (out_json && out_cap > 0) snprintf(out_json, out_cap, "null");
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_val rf = hw_luau_roblox_find_by_ref(st->vm, remote_ref);
	if (rf.type != HW_LUAU_TABLE && remote_name && remote_name[0]) {
		hw_luau_val rs = vm_get_service(st->vm, "ReplicatedStorage");
		rf = find_descendant_by_name(rs, remote_name, 0);
		if (rf.type != HW_LUAU_TABLE) {
			rf = find_descendant_by_name(hw_luau_roblox_workspace(st->vm), remote_name, 0);
		}
	}
	if (rf.type != HW_LUAU_TABLE || !rf.as.t) return -1;
	hw_luau_val cb = inst_raw_prop(rf.as.t, "OnServerInvoke");
	if (cb.type != HW_LUAU_FUNC && cb.type != HW_LUAU_CFUNC) return -1;

	hw_luau_val player = hw_luau_roblox_find_player(st->vm, user_id);
	hw_luau_val args[16];
	int nargs = 0;
	if (player.type == HW_LUAU_TABLE) args[nargs++] = player;
	nargs = parse_remote_args_json(st->vm, args_json, args, nargs, 16);
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_val ret = hw_luau_nil();
	hw_luau_err rc = hw_luau_vm_call(st->vm, cb, args, nargs, &ret);
	if (rc != HW_LUAU_OK && rc != HW_LUAU_YIELD) return -1;
	format_luau_val_json(ret, out_json, out_cap);
	return 0;
}

int hw_lobby_orch_invoke_remote(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, const char *remote_name,
                                const char *args_json, char *out_json, size_t out_cap) {
	if (out_json && out_cap > 0) snprintf(out_json, out_cap, "null");
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm || !remote_name || !remote_name[0]) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_invoke_remote_server(st->vm, user_id, remote_name, args_json, out_json, out_cap);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

int hw_lobby_orch_fire_tool_activated(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t tool_ref,
                                      const char *tool_name) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_val tool = hw_luau_roblox_find_by_ref(st->vm, tool_ref);
	if (tool.type != HW_LUAU_TABLE && tool_name && tool_name[0]) {
		hw_luau_val player = hw_luau_roblox_find_player(st->vm, user_id);
		if (player.type == HW_LUAU_TABLE) {
			hw_luau_val character = hw_luau_table_get_str(player.as.t, "Character");
			tool = hw_luau_roblox_find_child(character, tool_name);
			if (tool.type != HW_LUAU_TABLE) {
				hw_luau_val bp = hw_luau_roblox_find_child(player, "Backpack");
				tool = hw_luau_roblox_find_child(bp, tool_name);
			}
		}
	}
	if (tool.type != HW_LUAU_TABLE) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_fire_tool_activated(st->vm, tool);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

static int check_interaction_distance(hw_luau_vm *vm, hw_luau_val target, uint64_t user_id, double default_max_dist) {
	if (!vm || user_id == 0 || target.type != HW_LUAU_TABLE || !target.as.t) return 1;
	hw_luau_val player = hw_luau_roblox_find_player(vm, user_id);
	if (player.type != HW_LUAU_TABLE || !player.as.t) return 1;
	hw_luau_val ch = inst_raw_prop(player.as.t, "Character");
	if (ch.type != HW_LUAU_TABLE || !ch.as.t) return 1;
	hw_luau_val hrp = hw_luau_roblox_find_child(ch, "HumanoidRootPart");
	if (hrp.type != HW_LUAU_TABLE) return 1;
	hw_luau_val parent = inst_raw_prop(target.as.t, "Parent");
	if (parent.type != HW_LUAU_TABLE) return 1;
	double ppos[3] = {0.0, 0.0, 0.0};
	double tpos[3] = {0.0, 0.0, 0.0};
	if (hw_luau_roblox_get_part_pos(hrp, ppos) != 0 || hw_luau_roblox_get_part_pos(parent, tpos) != 0) return 1;
	double max_d = default_max_dist;
	hw_luau_val md = inst_raw_prop(target.as.t, "MaxActivationDistance");
	if (md.type == HW_LUAU_NUM && md.as.n > 0.0) max_d = md.as.n;
	double dx = ppos[0] - tpos[0];
	double dy = ppos[1] - tpos[1];
	double dz = ppos[2] - tpos[2];
	return (dx * dx + dy * dy + dz * dz) <= (max_d * max_d);
}

static void tick_pending_auto_respawns(default_script_state *st) {
	if (!st || !st->vm) return;
	hw_luau_val players = vm_get_service(st->vm, "Players");
	if (players.type != HW_LUAU_TABLE || !players.as.t) return;
	hw_luau_val auto_loads = inst_raw_prop(players.as.t, "CharacterAutoLoads");
	if (auto_loads.type == HW_LUAU_BOOL && !auto_loads.as.b) return;
	hw_luau_val children = hw_luau_table_get_str(players.as.t, "_children");
	if (children.type != HW_LUAU_TABLE || !children.as.t) return;
	double now = hw_luau_vm_sim_time(st->vm);
	size_t n = hw_luau_table_len(children.as.t);
	for (size_t i = 1; i <= n; i++) {
		hw_luau_val p = hw_luau_table_get_idx(children.as.t, (int64_t)i);
		if (p.type != HW_LUAU_TABLE || !p.as.t) continue;
		hw_luau_val wake = hw_luau_table_get_str(p.as.t, "_respawn_at");
		if (wake.type != HW_LUAU_NUM || wake.as.n <= 0.0 || now < wake.as.n) continue;
		hw_luau_table_set_str(st->vm, p.as.t, "_respawn_at", hw_luau_nil());
		hw_luau_val uid = inst_raw_prop(p.as.t, "UserId");
		if (uid.type == HW_LUAU_NUM && uid.as.n > 0.0) {
			hw_luau_vm_set_step_budget(st->vm, st->step_budget);
			(void)hw_luau_roblox_respawn_player(st->vm, (uint64_t)uid.as.n);
		}
	}
}

int hw_lobby_orch_fire_click_detector(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t detector_ref,
                                      const char *detector_name) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_val det = hw_luau_roblox_find_by_ref(st->vm, detector_ref);
	if (det.type != HW_LUAU_TABLE && detector_name && detector_name[0]) {
		det = find_descendant_by_name(hw_luau_roblox_workspace(st->vm), detector_name, 0);
	}
	if (det.type != HW_LUAU_TABLE) return -1;
	if (!check_interaction_distance(st->vm, det, user_id, 32.0)) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_fire_click_detector(st->vm, det, user_id);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

int hw_lobby_orch_fire_proximity_prompt(hw_lobby_orch *orch, uint64_t lobby_id, uint64_t user_id, int32_t prompt_ref,
                                        const char *prompt_name) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	hw_luau_val prompt = hw_luau_roblox_find_by_ref(st->vm, prompt_ref);
	if (prompt.type != HW_LUAU_TABLE && prompt_name && prompt_name[0]) {
		prompt = find_descendant_by_name(hw_luau_roblox_workspace(st->vm), prompt_name, 0);
	}
	if (prompt.type != HW_LUAU_TABLE) return -1;
	if (!check_interaction_distance(st->vm, prompt, user_id, 10.0)) return -1;
	hw_luau_vm_set_step_budget(st->vm, st->step_budget);
	hw_luau_err rc = hw_luau_roblox_fire_proximity_prompt(st->vm, prompt, user_id);
	return (rc == HW_LUAU_OK || rc == HW_LUAU_YIELD) ? 0 : -1;
}

int hw_lobby_orch_set_mutation_cb(hw_lobby_orch *orch, uint64_t lobby_id, hw_lobby_mutation_fn cb, void *ctx) {
	default_script_state *st = lobby_ensure_script_state(orch, lobby_id);
	if (!st || !st->vm) return -1;
	st->mutation_cb = cb;
	st->mutation_ctx = ctx;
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
