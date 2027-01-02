/*
 * server/app_registry.c - First-party one-line App Integration registry and dispatcher.
 */
#include "app_registry.h"

#include "holywisp/app.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include "app_pools.h"

#include <ctype.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#define HW_APP_HAVE_DLOPEN 1
#else
#define HW_APP_HAVE_DLOPEN 0
#endif

#if HW_APP_HAVE_DLOPEN
// Process-wide refcounted cache of initialized dynamic `.so` app modules, keyed by
// (canonical_path, name, arg). Prevents multi-vhost configs and SIGHUP reloads from
// initializing singleton modules (e.g. libhw_holt.so, libhw_fracital_bot.so) multiple times.
typedef struct app_so_entry {
	char key_path[PATH_MAX];
	char name[64];
	char *key_arg;
	void *dl_handle;
	const hw_app_module *mod;
	void *state;
	hw_app_health_fn health_fn;
	hw_app_filter_check_fn filter_check_fn;
	hw_app_redis *retained_redis;
	hw_app_pg_pool *retained_pg;
	size_t refcount;
	uint64_t last_reload_gen;
	int initializing;
	int destroying;
} app_so_entry;

static pthread_mutex_t g_so_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_so_cv = PTHREAD_COND_INITIALIZER;
static app_so_entry **g_so_entries = NULL;
static size_t g_so_count = 0;
static size_t g_so_cap = 0;

static app_so_entry *so_cache_find_locked(const char *key_path, const char *name, const char *key_arg) {
	for (size_t i = 0; i < g_so_count; i++) {
		app_so_entry *e = g_so_entries[i];
		if (strcmp(e->name, name) == 0 && strcmp(e->key_path, key_path) == 0 && strcmp(e->key_arg, key_arg) == 0) {
			return e;
		}
	}
	return NULL;
}

static void so_cache_remove_locked(app_so_entry *target) {
	for (size_t i = 0; i < g_so_count; i++) {
		if (g_so_entries[i] == target) {
			g_so_entries[i] = g_so_entries[--g_so_count];
			return;
		}
	}
}

static void so_entry_release(app_so_entry *entry) {
	if (!entry) return;
	pthread_mutex_lock(&g_so_mu);
	if (entry->refcount > 1) {
		entry->refcount--;
		pthread_mutex_unlock(&g_so_mu);
		return;
	}
	// Keep the entry in g_so_entries until destroy() and dlclose() finish so concurrent loaders
	// wait on g_so_cv instead of overlapping teardown and re-initialization of singleton globals.
	entry->refcount = 0;
	entry->destroying = 1;
	pthread_mutex_unlock(&g_so_mu);

	uint64_t t0 = hw_now_ms();
	if (entry->mod && entry->mod->destroy) entry->mod->destroy(entry->state);
	uint64_t took = hw_now_ms() - t0;
	if (took >= 250) HW_WARN("apps", "module '%s' destroy took %llu ms", entry->name, (unsigned long long)took);
	if (entry->retained_redis) hw_app_redis_adapter_free(entry->retained_redis);
	if (entry->retained_pg) hw_app_pg_pool_free(entry->retained_pg);
	if (entry->dl_handle) dlclose(entry->dl_handle);

	pthread_mutex_lock(&g_so_mu);
	so_cache_remove_locked(entry);
	pthread_cond_broadcast(&g_so_cv);
	pthread_mutex_unlock(&g_so_mu);

	free(entry->key_arg);
	free(entry);
}
#endif

typedef struct app_instance {
	const hw_app_module *mod;
	void *state;
	void *dl_handle;
	hw_app_health_fn health_fn;
	hw_app_filter_check_fn filter_check_fn;
	size_t mount_lens[HW_APP_MAX_MOUNTS];
	char name[64];
#if HW_APP_HAVE_DLOPEN
	app_so_entry *shared;
#endif
} app_instance;

struct hw_app_registry {
	app_instance items[HW_APP_MAX_MODULES];
	size_t count;
};

static int valid_mod_name(const char *s) {
	if (!s || !*s) return 0;
	size_t n = 0;
	for (const char *p = s; *p; p++, n++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
	}
	return n > 0 && n < 64;
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

// Percent-decode (%XX), collapse `//`, skip `.`, and reject invalid encodings, control bytes,
// backslashes, or any `..` traversal segments before mount matching and module dispatch.
static int normalize_app_path(const char *path, char *out, size_t cap) {
	if (!path || path[0] != '/' || cap < 2) return -1;
	char dec[1024];
	size_t d = 0;
	for (const char *p = path; *p && *p != '?'; p++) {
		char ch = *p;
		if (ch == '%') {
			int hi = p[1] ? hex_val(p[1]) : -1;
			int lo = (hi >= 0 && p[2]) ? hex_val(p[2]) : -1;
			if (hi < 0 || lo < 0) return -1;
			ch = (char)((hi << 4) | lo);
			p += 2;
		}
		if (ch == '\0' || ch == '\\' || (unsigned char)ch < 0x20 || (unsigned char)ch == 0x7f) return -1;
		if (d + 1 >= sizeof(dec)) return -1;
		dec[d++] = ch;
	}
	dec[d] = '\0';

	size_t o = 0;
	const char *p = dec;
	while (*p) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *s = p;
		while (*p && *p != '/') p++;
		size_t slen = (size_t)(p - s);
		if (slen == 1 && s[0] == '.') continue;
		if (slen == 2 && s[0] == '.' && s[1] == '.') return -1;
		if (o + 1 + slen >= cap) return -1;
		out[o++] = '/';
		memcpy(out + o, s, slen);
		o += slen;
	}
	if (o == 0) out[o++] = '/';
	out[o] = '\0';
	return 0;
}

static int norm_path_matches_mounts(const app_instance *inst, const char *norm) {
	const hw_app_module *mod = inst->mod;
	if (mod->default_mount_count == 0) return 1;
	for (size_t i = 0; i < mod->default_mount_count && i < HW_APP_MAX_MOUNTS; i++) {
		const char *m = mod->default_mounts[i];
		size_t mlen = inst->mount_lens[i];
		if (!m || mlen == 0) continue;
		if (strncmp(norm, m, mlen) == 0) {
			if (m[mlen - 1] == '/' || norm[mlen] == '\0' || norm[mlen] == '/') return 1;
		}
		// Match trailing-slash mount "/_holt/" against normalized "/_holt" too? No, exact prefix only.
	}
	return 0;
}

static int path_matches_mounts(const app_instance *inst, const char *path) {
	if (!path) return 0;
	char norm[1024];
	if (normalize_app_path(path, norm, sizeof(norm)) != 0) return 0;
	return norm_path_matches_mounts(inst, norm);
}

hw_app_registry *hw_app_registry_new(void) {
	return calloc(1, sizeof(hw_app_registry));
}

void hw_app_registry_free(hw_app_registry *reg) {
	if (!reg) return;
	for (size_t i = reg->count; i > 0; i--) {
		app_instance *inst = &reg->items[i - 1];
#if HW_APP_HAVE_DLOPEN
		if (inst->shared) {
			so_entry_release(inst->shared);
			inst->shared = NULL;
			continue;
		}
#endif
		uint64_t t0 = hw_now_ms();
		if (inst->mod && inst->mod->destroy) inst->mod->destroy(inst->state);
		uint64_t took = hw_now_ms() - t0;
		// A module that holds shutdown for seconds shows up here instead of as a bare systemd SIGKILL.
		if (took >= 250) HW_WARN("apps", "module '%s' destroy took %llu ms", inst->name, (unsigned long long)took);
#if HW_APP_HAVE_DLOPEN
		if (inst->dl_handle) dlclose(inst->dl_handle);
#endif
	}
	free(reg);
}

int hw_app_registry_register(hw_app_registry *reg, const hw_app_module *mod, const hw_app_host_ctx *host, char *err,
                             size_t err_cap) {
	if (!reg || !mod || !mod->name || !valid_mod_name(mod->name)) {
		if (err && err_cap) snprintf(err, err_cap, "invalid app module descriptor");
		return -1;
	}
	if (mod->abi_version != HW_APP_ABI_VERSION) {
		if (err && err_cap) {
			snprintf(err, err_cap, "module '%s': ABI version %u != expected %u", mod->name, mod->abi_version,
			         HW_APP_ABI_VERSION);
		}
		return -1;
	}
	if (reg->count >= HW_APP_MAX_MODULES) {
		if (err && err_cap) snprintf(err, err_cap, "too many app modules (max %d)", HW_APP_MAX_MODULES);
		return -1;
	}
	for (size_t i = 0; i < reg->count; i++) {
		if (strcmp(reg->items[i].name, mod->name) == 0) {
			if (err && err_cap) snprintf(err, err_cap, "module '%s' already registered", mod->name);
			return -1;
		}
	}

	hw_app_host_ctx local_host;
	if (host) {
		local_host = *host;
	} else {
		memset(&local_host, 0, sizeof(local_host));
	}
	local_host.abi_version = HW_APP_ABI_VERSION;

	void *state = NULL;
	if (mod->init) {
		char ierr[256] = "";
		state = mod->init(&local_host, ierr, sizeof(ierr));
		if (!state) {
			if (err && err_cap) {
				snprintf(err, err_cap, "module '%s' init failed: %s", mod->name, ierr[0] ? ierr : "error");
			}
			return -1;
		}
	}

	app_instance *inst = &reg->items[reg->count++];
	memset(inst, 0, sizeof(*inst));
	inst->mod = mod;
	inst->state = state;
	for (size_t i = 0; i < mod->default_mount_count && i < HW_APP_MAX_MOUNTS; i++) {
		inst->mount_lens[i] = mod->default_mounts[i] ? strlen(mod->default_mounts[i]) : 0;
	}
	snprintf(inst->name, sizeof(inst->name), "%s", mod->name);
	return 0;
}

int hw_app_registry_load_so(hw_app_registry *reg, const char *module_dir, const char *name, const hw_app_host_ctx *host,
                            char *err, size_t err_cap) {
	if (!reg || !module_dir || !*module_dir || !valid_mod_name(name)) {
		if (err && err_cap) snprintf(err, err_cap, "invalid module name or directory");
		return -1;
	}
	if (reg->count >= HW_APP_MAX_MODULES) {
		if (err && err_cap) snprintf(err, err_cap, "too many app modules (max %d)", HW_APP_MAX_MODULES);
		return -1;
	}
	for (size_t i = 0; i < reg->count; i++) {
		if (strcmp(reg->items[i].name, name) == 0) {
			if (err && err_cap) snprintf(err, err_cap, "module '%s' already registered", name);
			return -1;
		}
	}
#if !HW_APP_HAVE_DLOPEN
	(void)host;
	if (err && err_cap) snprintf(err, err_cap, "dynamic modules not supported on this platform");
	return -1;
#else
	char path[PATH_MAX];
	int n = snprintf(path, sizeof(path), "%s/libhw_%s.so", module_dir, name);
	if (n <= 0 || (size_t)n >= sizeof(path)) {
		if (err && err_cap) snprintf(err, err_cap, "module path too long");
		return -1;
	}
	char resolved[PATH_MAX];
	const char *key_path = hw_sys_realpath(path, resolved, sizeof(resolved)) ? resolved : path;
	const char *key_arg = (host && host->arg && host->arg[0]) ? host->arg : "";

	app_so_entry *entry = NULL;
	int is_owner = 0;
	pthread_mutex_lock(&g_so_mu);
	for (;;) {
		app_so_entry *existing = so_cache_find_locked(key_path, name, key_arg);
		if (existing) {
			if (existing->initializing || existing->destroying) {
				pthread_cond_wait(&g_so_cv, &g_so_mu);
				continue;
			}
			existing->refcount++;
			entry = existing;
			break;
		}
		app_so_entry *slot = calloc(1, sizeof(*slot));
		char *arg_dup = strdup(key_arg);
		if (!slot || !arg_dup) {
			free(arg_dup);
			free(slot);
			pthread_mutex_unlock(&g_so_mu);
			if (err && err_cap) snprintf(err, err_cap, "out of memory loading module '%s'", name);
			return -1;
		}
		if (g_so_count == g_so_cap) {
			size_t ncap = g_so_cap ? g_so_cap * 2 : 8;
			app_so_entry **ne = realloc(g_so_entries, ncap * sizeof(*ne));
			if (!ne) {
				free(arg_dup);
				free(slot);
				pthread_mutex_unlock(&g_so_mu);
				if (err && err_cap) snprintf(err, err_cap, "out of memory tracking module '%s'", name);
				return -1;
			}
			g_so_entries = ne;
			g_so_cap = ncap;
		}
		snprintf(slot->key_path, sizeof(slot->key_path), "%s", key_path);
		snprintf(slot->name, sizeof(slot->name), "%s", name);
		slot->key_arg = arg_dup;
		slot->refcount = 1;
		slot->initializing = 1;
		g_so_entries[g_so_count++] = slot;
		entry = slot;
		is_owner = 1;
		break;
	}
	pthread_mutex_unlock(&g_so_mu);

	if (is_owner) {
		void *dl = dlopen(key_path, RTLD_NOW | RTLD_LOCAL);
		if (!dl) {
			if (err && err_cap) snprintf(err, err_cap, "dlopen %s: %s", path, dlerror());
			goto init_fail;
		}
		hw_sys_crash_refresh_modules();
		void *sym = dlsym(dl, "hw_app_module_v1");
		if (!sym) {
			if (err && err_cap) snprintf(err, err_cap, "%s: missing hw_app_module_v1 symbol", path);
			dlclose(dl);
			goto init_fail;
		}
		hw_app_module_entry_fn entry_fn;
		memcpy(&entry_fn, &sym, sizeof(entry_fn));
		const hw_app_module *mod = entry_fn();
		if (!mod) {
			if (err && err_cap) snprintf(err, err_cap, "%s: hw_app_module_v1 returned NULL", path);
			dlclose(dl);
			goto init_fail;
		}
		if (!mod->name || strcmp(mod->name, name) != 0) {
			if (err && err_cap) {
				snprintf(err, err_cap, "%s: module name '%s' does not match requested '%s'", path,
				         mod->name ? mod->name : "(null)", name);
			}
			dlclose(dl);
			goto init_fail;
		}
		if (mod->abi_version != HW_APP_ABI_VERSION) {
			if (err && err_cap) {
				snprintf(err, err_cap, "module '%s': ABI version %u != expected %u", mod->name, mod->abi_version,
				         HW_APP_ABI_VERSION);
			}
			dlclose(dl);
			goto init_fail;
		}

		hw_app_host_ctx local_host;
		if (host) {
			local_host = *host;
		} else {
			memset(&local_host, 0, sizeof(local_host));
		}
		local_host.abi_version = HW_APP_ABI_VERSION;

		// Retain managed host pools so reload teardown of the first hw_site_table never frees
		// redis/pg while this shared module instance remains alive across later reloads.
		hw_app_redis *ret_redis = (local_host.redis && hw_app_redis_adapter_retain(local_host.redis)) ? local_host.redis : NULL;
		hw_app_pg_pool *ret_pg = (local_host.pg && hw_app_pg_pool_retain(local_host.pg)) ? local_host.pg : NULL;

		void *state = NULL;
		if (mod->init) {
			char ierr[256] = "";
			state = mod->init(&local_host, ierr, sizeof(ierr));
			if (!state) {
				if (err && err_cap) {
					snprintf(err, err_cap, "module '%s' init failed: %s", mod->name, ierr[0] ? ierr : "error");
				}
				if (ret_redis) hw_app_redis_adapter_free(ret_redis);
				if (ret_pg) hw_app_pg_pool_free(ret_pg);
				dlclose(dl);
				goto init_fail;
			}
		}

		hw_app_health_fn hfn = NULL;
		void *hsym = dlsym(dl, "hw_app_health_v1");
		if (hsym) memcpy(&hfn, &hsym, sizeof(hfn));
		hw_app_filter_check_fn ffn = NULL;
		void *fsym = dlsym(dl, "hw_app_filter_check_v1");
		if (fsym) memcpy(&ffn, &fsym, sizeof(ffn));

		pthread_mutex_lock(&g_so_mu);
		entry->dl_handle = dl;
		entry->mod = mod;
		entry->state = state;
		entry->health_fn = hfn;
		entry->filter_check_fn = ffn;
		entry->retained_redis = ret_redis;
		entry->retained_pg = ret_pg;
		entry->initializing = 0;
		pthread_cond_broadcast(&g_so_cv);
		pthread_mutex_unlock(&g_so_mu);
	}

	app_instance *inst = &reg->items[reg->count++];
	memset(inst, 0, sizeof(*inst));
	inst->mod = entry->mod;
	inst->state = entry->state;
	inst->dl_handle = entry->dl_handle;
	inst->health_fn = entry->health_fn;
	inst->filter_check_fn = entry->filter_check_fn;
	inst->shared = entry;
	for (size_t i = 0; i < entry->mod->default_mount_count && i < HW_APP_MAX_MOUNTS; i++) {
		inst->mount_lens[i] = entry->mod->default_mounts[i] ? strlen(entry->mod->default_mounts[i]) : 0;
	}
	snprintf(inst->name, sizeof(inst->name), "%s", entry->mod->name);
	return 0;

init_fail:
	pthread_mutex_lock(&g_so_mu);
	so_cache_remove_locked(entry);
	pthread_cond_broadcast(&g_so_cv);
	pthread_mutex_unlock(&g_so_mu);
	free(entry->key_arg);
	free(entry);
	return -1;
#endif
}

int hw_app_registry_check_so(const char *module_dir, const char *name, char *err, size_t err_cap) {
	if (!module_dir || !*module_dir || !valid_mod_name(name)) {
		if (err && err_cap) snprintf(err, err_cap, "invalid module name or directory");
		return -1;
	}
#if !HW_APP_HAVE_DLOPEN
	if (err && err_cap) snprintf(err, err_cap, "dynamic modules not supported on this platform");
	return -1;
#else
	char path[PATH_MAX];
	int n = snprintf(path, sizeof(path), "%s/libhw_%s.so", module_dir, name);
	if (n <= 0 || (size_t)n >= sizeof(path)) {
		if (err && err_cap) snprintf(err, err_cap, "module path too long");
		return -1;
	}
	void *dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (!dl) {
		if (err && err_cap) snprintf(err, err_cap, "dlopen %s: %s", path, dlerror());
		return -1;
	}
	void *sym = dlsym(dl, "hw_app_module_v1");
	if (!sym) {
		if (err && err_cap) snprintf(err, err_cap, "%s: missing hw_app_module_v1 symbol", path);
		dlclose(dl);
		return -1;
	}
	hw_app_module_entry_fn entry;
	memcpy(&entry, &sym, sizeof(entry));
	const hw_app_module *mod = entry();
	if (!mod) {
		if (err && err_cap) snprintf(err, err_cap, "%s: hw_app_module_v1 returned NULL", path);
		dlclose(dl);
		return -1;
	}
	if (!mod->name || strcmp(mod->name, name) != 0) {
		if (err && err_cap) {
			snprintf(err, err_cap, "%s: module name '%s' does not match requested '%s'", path,
			         mod->name ? mod->name : "(null)", name);
		}
		dlclose(dl);
		return -1;
	}
	if (mod->abi_version != HW_APP_ABI_VERSION) {
		if (err && err_cap) {
			snprintf(err, err_cap, "module '%s': ABI version %u != expected %u", mod->name, mod->abi_version,
			         HW_APP_ABI_VERSION);
		}
		dlclose(dl);
		return -1;
	}
	dlclose(dl);
	return 0;
#endif
}

int hw_app_registry_dispatch_http(const hw_app_registry *reg, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!reg || !req || !resp || !req->path) return -1;
	char norm[1024];
	if (normalize_app_path(req->path, norm, sizeof(norm)) != 0) return 0;
	hw_app_http_req canon_req = *req;
	canon_req.path = norm;
	for (size_t i = 0; i < reg->count; i++) {
		const app_instance *inst = &reg->items[i];
		if (!inst->mod || !inst->mod->on_http) continue;
		if (!norm_path_matches_mounts(inst, norm)) continue;
		int r = inst->mod->on_http(inst->state, &canon_req, resp);
		if (r != 0) return r;
	}
	return 0;
}

int hw_app_registry_dispatch_ws(const hw_app_registry *reg, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	if (!reg || !conn || !frame || !conn->path) return -1;
	char norm[1024];
	if (normalize_app_path(conn->path, norm, sizeof(norm)) != 0) return 0;
	for (size_t i = 0; i < reg->count; i++) {
		const app_instance *inst = &reg->items[i];
		if (!inst->mod || !inst->mod->on_ws) continue;
		if (!norm_path_matches_mounts(inst, norm)) continue;
		int r = inst->mod->on_ws(inst->state, conn, frame);
		if (r != 0) return r;
	}
	return 0;
}

int hw_app_registry_has_ws_mount(const hw_app_registry *reg, const char *path) {
	if (!reg || !path) return 0;
	for (size_t i = 0; i < reg->count; i++) {
		const app_instance *inst = &reg->items[i];
		if (!inst->mod || !inst->mod->on_ws) continue;
		if (path_matches_mounts(inst, path)) return 1;
	}
	return 0;
}

int hw_app_registry_allow_domain(const hw_app_registry *reg, const char *domain) {
	if (!reg || !domain || !*domain) return -1;
	for (size_t i = 0; i < reg->count; i++) {
		const app_instance *inst = &reg->items[i];
		if (!inst->mod || !inst->mod->allow_domain) continue;
		int r = inst->mod->allow_domain(inst->state, domain);
		if (r >= 0) return r;
	}
	return -1;
}

int hw_app_registry_set_filter_check(hw_app_registry *reg, const char *name, hw_app_filter_check_fn fn) {
	if (!reg || !name || !*name) return -1;
	for (size_t i = 0; i < reg->count; i++) {
		if (strcmp(reg->items[i].name, name) == 0) {
			reg->items[i].filter_check_fn = fn;
			return 0;
		}
	}
	return -1;
}

int hw_app_registry_filter_check(const hw_app_registry *reg, const char *url, const char *vendor_slug,
                                 char *category_out, size_t category_cap) {
	if (category_out && category_cap > 0) category_out[0] = '\0';
	if (!reg || !url || !*url) return -1;
	for (size_t i = 0; i < reg->count; i++) {
		const app_instance *inst = &reg->items[i];
		if (!inst->filter_check_fn) continue;
		return inst->filter_check_fn(inst->state, url, vendor_slug, category_out, category_cap);
	}
	return -1;
}

int hw_app_registry_reload_all_gen(hw_app_registry *reg, uint64_t gen, char *err, size_t err_cap) {
	if (!reg) return 0;
	for (size_t i = 0; i < reg->count; i++) {
		app_instance *inst = &reg->items[i];
		if (!inst->mod || !inst->mod->on_reload) continue;
#if HW_APP_HAVE_DLOPEN
		if (gen != 0 && inst->shared) {
			pthread_mutex_lock(&g_so_mu);
			int already = (inst->shared->last_reload_gen == gen);
			if (!already) inst->shared->last_reload_gen = gen;
			pthread_mutex_unlock(&g_so_mu);
			if (already) continue;
		}
#else
		(void)gen;
#endif
		if (inst->mod->on_reload(inst->state, err, err_cap) != 0) return -1;
	}
	return 0;
}

int hw_app_registry_reload_all(hw_app_registry *reg, char *err, size_t err_cap) {
	return hw_app_registry_reload_all_gen(reg, 0, err, err_cap);
}

size_t hw_app_registry_count(const hw_app_registry *reg) {
	return reg ? reg->count : 0;
}

static int json_append(char *out, size_t cap, size_t *off, const char *s) {
	size_t n = strlen(s);
	if (*off + n >= cap) return -1;
	memcpy(out + *off, s, n);
	*off += n;
	out[*off] = '\0';
	return 0;
}

static int json_append_escaped(char *out, size_t cap, size_t *off, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (json_append(out, cap, off, "\"") != 0) return -1;
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run) {
			size_t rlen = (size_t)(p - run);
			if (*off + rlen >= cap) return -1;
			memcpy(out + *off, run, rlen);
			*off += rlen;
			out[*off] = '\0';
		}
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			if (*off + 2 >= cap) return -1;
			out[(*off)++] = '\\';
			out[(*off)++] = (char)c;
			out[*off] = '\0';
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			if (*off + 6 >= cap) return -1;
			memcpy(out + *off, esc, 6);
			*off += 6;
			out[*off] = '\0';
		}
	}
	return json_append(out, cap, off, "\"");
}

int hw_app_registry_health_json(const hw_app_registry *reg, char *out, size_t cap) {
	if (!out || cap < 4) return -1;
	size_t off = 0;
	out[0] = '\0';
	if (json_append(out, cap, &off, "[") != 0) return -1;
	size_t n = reg ? reg->count : 0;
	for (size_t i = 0; i < n; i++) {
		const app_instance *inst = &reg->items[i];
		const hw_app_module *mod = inst->mod;
		if (i > 0 && json_append(out, cap, &off, ",") != 0) return -1;
		char detail[256] = "";
		const char *status_str = "healthy";
		if (inst->health_fn) {
			int rc = inst->health_fn(inst->state, detail, sizeof(detail));
			if (rc < 0)
				status_str = "unhealthy";
			else if (rc > 0)
				status_str = "degraded";
		} else {
			snprintf(detail, sizeof(detail), "loaded");
		}
		char head[256];
		if (json_append(out, cap, &off, "{\"name\":") != 0) return -1;
		if (json_append_escaped(out, cap, &off, inst->name) != 0) return -1;
		snprintf(
		    head, sizeof(head),
		    ",\"abi_version\":%u,\"source\":\"%s\",\"has_http\":%s,\"has_ws\":%s,\"has_reload\":%s,\"health_status\":\"%s\",\"detail\":",
		    mod ? mod->abi_version : 0, inst->dl_handle ? "so" : "builtin", (mod && mod->on_http) ? "true" : "false",
		    (mod && mod->on_ws) ? "true" : "false", (mod && mod->on_reload) ? "true" : "false", status_str);
		if (json_append(out, cap, &off, head) != 0) return -1;
		if (json_append_escaped(out, cap, &off, detail) != 0) return -1;
		if (json_append(out, cap, &off, ",\"mounts\":[") != 0) return -1;
		if (mod) {
			for (size_t m = 0; m < mod->default_mount_count && m < HW_APP_MAX_MOUNTS; m++) {
				if (m > 0 && json_append(out, cap, &off, ",") != 0) return -1;
				if (json_append_escaped(out, cap, &off, mod->default_mounts[m]) != 0) return -1;
			}
		}
		if (json_append(out, cap, &off, "]}") != 0) return -1;
	}
	if (json_append(out, cap, &off, "]") != 0) return -1;
	return (int)off;
}

void hw_app_http_resp_init(hw_app_http_resp *resp) {
	if (!resp) return;
	memset(resp, 0, sizeof(*resp));
	resp->status = 200;
	memcpy(resp->content_type, "application/octet-stream", sizeof("application/octet-stream"));
	resp->body = resp->inline_body;
	resp->body_cap = HW_APP_INLINE_BODY - 1;
	resp->file_fd = -1;
	resp->file_size = 0;
}

void hw_app_http_resp_free(hw_app_http_resp *resp) {
	if (!resp) return;
	if (resp->body && resp->body != resp->inline_body) free(resp->body);
	if (resp->file_fd >= 0) {
		close(resp->file_fd);
		resp->file_fd = -1;
	}
	resp->file_size = 0;
	resp->body = NULL;
	resp->body_len = 0;
	resp->body_cap = 0;
}

int hw_app_http_resp_set_body(hw_app_http_resp *resp, const void *data, size_t len) {
	if (!resp || (!data && len > 0)) return -1;
	if (len < HW_APP_INLINE_BODY && (!resp->body || resp->body == resp->inline_body)) {
		resp->body = resp->inline_body;
		resp->body_cap = HW_APP_INLINE_BODY - 1;
		if (len > 0) memcpy(resp->body, data, len);
		resp->body[len] = '\0';
		resp->body_len = len;
		return 0;
	}
	if (len > resp->body_cap || resp->body == resp->inline_body) {
		uint8_t *old_heap = (resp->body && resp->body != resp->inline_body) ? resp->body : NULL;
		uint8_t *nb = realloc(old_heap, len + 1);
		if (!nb) return -1;
		resp->body = nb;
		resp->body_cap = len;
	}
	if (len > 0) memcpy(resp->body, data, len);
	if (resp->body) resp->body[len] = '\0';
	resp->body_len = len;
	return 0;
}

int hw_app_http_resp_set_json(hw_app_http_resp *resp, int status, const char *json) {
	if (!resp || !json) return -1;
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	return hw_app_http_resp_set_body(resp, json, strlen(json));
}
