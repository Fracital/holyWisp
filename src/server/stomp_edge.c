/*
 * server/stomp_edge.c - Atomic HMR loader & worker-pool offload for libstomp_edge.so.
 */
#include "stomp_edge.h"

#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#define HW_STOMP_HAVE_DLOPEN 1
#else
#define HW_STOMP_HAVE_DLOPEN 0
#endif

#define HW_STOMP_QUEUE_CAP   128
#define HW_STOMP_QUEUE_MASK  (HW_STOMP_QUEUE_CAP - 1u)
#define HW_STOMP_MAX_WORKERS 16

_Static_assert((HW_STOMP_QUEUE_CAP & HW_STOMP_QUEUE_MASK) == 0u, "HW_STOMP_QUEUE_CAP must be a power of 2");

static inline void copy_str_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strnlen(src, cap - 1);
	if (n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

static inline void set_err_lit(char *err, size_t err_cap, const char *msg) {
	if (err && err_cap) copy_str_trunc(err, err_cap, msg);
}

static const uint8_t HEX_LOWER_LUT[256] = {
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
    ['8'] = 1, ['9'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1,
};

static int parse_ipv4_strict(const char *s, struct in_addr *out) {
	uint32_t octets[4];
	const unsigned char *p = (const unsigned char *)s;
	for (int i = 0; i < 4; i++) {
		unsigned char c = *p;
		if (c < '0' || c > '9') return 0;
		uint32_t v = (uint32_t)(c - '0');
		p++;
		if (v == 0) {
			if (*p >= '0' && *p <= '9') return 0;
		} else {
			if (*p >= '0' && *p <= '9') {
				v = v * 10u + (uint32_t)(*p - '0');
				p++;
				if (*p >= '0' && *p <= '9') {
					v = v * 10u + (uint32_t)(*p - '0');
					p++;
					if (v > 255u) return 0;
				}
			}
		}
		octets[i] = v;
		if (i < 3) {
			if (*p != '.') return 0;
			p++;
		} else if (*p != '\0') {
			return 0;
		}
	}
	uint32_t addr = (octets[0] << 24) | (octets[1] << 16) | (octets[2] << 8) | octets[3];
	out->s_addr = htonl(addr);
	return 1;
}

typedef struct stomp_edge_gen {
	uint64_t generation;
	void *dl_handle;
	const hw_stomp_edge_v1 *vt;
	hw_stomp_edge_ws_take_fn ws_take;
	hw_stomp_edge_handoff_take_fn handoff_take;
	void *state;
	_Atomic uint32_t refs;
} stomp_edge_gen;

typedef struct stomp_job {
	uint8_t *req_buf;
	size_t req_len;
	char client_ip[64];
	hw_stomp_emit_fn emit_chunk;
	hw_stomp_done_fn on_done;
	void *ud;
} stomp_job;

struct hw_stomp_edge_mgr {
	pthread_rwlock_t rw;
	stomp_edge_gen *active;
	_Atomic uint64_t active_gen;
	uint64_t next_gen;
	char so_path[512];
	char config_json[4096];

	hw_app_redis *redis;
	hw_stomp_edge_host_v1 host_vt;

	// Async worker pool for Wisp stream 0x05 offload.
	pthread_mutex_t q_mu;
	pthread_cond_t q_cv;
	stomp_job queue[HW_STOMP_QUEUE_CAP];
	size_t q_head;
	size_t q_tail;
	size_t q_count;
	int stopping;
	pthread_t workers[HW_STOMP_MAX_WORKERS];
	int worker_count;
};

static _Atomic(hw_stomp_edge_mgr *) g_stomp_edge_mgr = NULL;

hw_stomp_edge_mgr *hw_stomp_edge_global(void) {
	return atomic_load_explicit(&g_stomp_edge_mgr, memory_order_acquire);
}

void hw_stomp_edge_set_global(hw_stomp_edge_mgr *mgr) {
	atomic_store_explicit(&g_stomp_edge_mgr, mgr, memory_order_release);
}

void hw_stomp_edge_set_redis(hw_stomp_edge_mgr *mgr, hw_app_redis *shared_redis) {
	if (!mgr) return;
	pthread_rwlock_wrlock(&mgr->rw);
	mgr->redis = shared_redis;
	pthread_rwlock_unlock(&mgr->rw);
}

void hw_stomp_edge_clear_redis_if(hw_stomp_edge_mgr *mgr, hw_app_redis *expected) {
	if (!mgr || !expected) return;
	pthread_rwlock_wrlock(&mgr->rw);
	if (mgr->redis == expected) mgr->redis = NULL;
	pthread_rwlock_unlock(&mgr->rw);
}

// ---- Refcounted generation lifecycle (zero-drop HMR) ------------------------------------------

static void gen_ref(stomp_edge_gen *g) {
	if (g) atomic_fetch_add_explicit(&g->refs, 1, memory_order_relaxed);
}

static void gen_unref(stomp_edge_gen *g) {
	if (!g) return;
	if (atomic_fetch_sub_explicit(&g->refs, 1, memory_order_acq_rel) == 1) {
		if (g->vt && g->vt->destroy && g->state) g->vt->destroy(g->state);
#if HW_STOMP_HAVE_DLOPEN
		if (g->dl_handle) dlclose(g->dl_handle);
#endif
		free(g);
	}
}

static stomp_edge_gen *mgr_acquire_active(hw_stomp_edge_mgr *mgr) {
	if (!mgr) return NULL;
	pthread_rwlock_rdlock(&mgr->rw);
	stomp_edge_gen *g = mgr->active;
	if (g) gen_ref(g);
	pthread_rwlock_unlock(&mgr->rw);
	return g;
}

// ---- Host services vtable provided to libstomp_edge.so ----------------------------------------

static int host_egress_check_addr(void *host_ctx, const char *ip_str) {
	(void)host_ctx;
	if (!ip_str || !*ip_str) return -1;
	struct sockaddr_storage ss;
	struct sockaddr_in *v4 = (struct sockaddr_in *)&ss;
	if (parse_ipv4_strict(ip_str, &v4->sin_addr)) {
		v4->sin_family = AF_INET;
		v4->sin_port = 0;
		return hw_addr_classify((const struct sockaddr *)&ss) == HW_ADDR_PUBLIC ? 1 : 0;
	}
	memset(&ss, 0, sizeof(ss));
	struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)&ss;
	if (inet_pton(AF_INET6, ip_str, &v6->sin6_addr) == 1) {
		v6->sin6_family = AF_INET6;
		return hw_addr_classify((const struct sockaddr *)&ss) == HW_ADDR_PUBLIC ? 1 : 0;
	}
	return -1;
}

static int host_redis_get(void *host_ctx, const char *key, char **val_out, size_t *len_out) {
	hw_stomp_edge_mgr *mgr = (hw_stomp_edge_mgr *)host_ctx;
	if (!mgr || !key || !val_out || !len_out) return -1;
	*val_out = NULL;
	*len_out = 0;
	pthread_rwlock_rdlock(&mgr->rw);
	hw_app_redis *r = mgr->redis;
	if (!r || !r->ops || !r->ops->get) {
		pthread_rwlock_unlock(&mgr->rw);
		return -1;
	}
	// app_pools.c ar_get() returns 1 on hit, 0 on miss, -1 on error; stomp_edge.h expects 0 on hit, -1 on miss/error.
	int rc = r->ops->get(r->impl, key, val_out, len_out);
	pthread_rwlock_unlock(&mgr->rw);
	if (rc == 1 && *val_out) return 0;
	free(*val_out);
	*val_out = NULL;
	*len_out = 0;
	return -1;
}

static int host_redis_set(void *host_ctx, const char *key, const void *val, size_t len, uint64_t ttl_ms) {
	hw_stomp_edge_mgr *mgr = (hw_stomp_edge_mgr *)host_ctx;
	if (!mgr || !key) return -1;
	pthread_rwlock_rdlock(&mgr->rw);
	hw_app_redis *r = mgr->redis;
	if (!r || !r->ops || !r->ops->set) {
		pthread_rwlock_unlock(&mgr->rw);
		return -1;
	}
	int rc = r->ops->set(r->impl, key, val, len, ttl_ms);
	pthread_rwlock_unlock(&mgr->rw);
	return rc;
}

static void host_free_buf(void *ptr) {
	free(ptr);
}

static void host_log(void *host_ctx, int level, const char *msg) {
	(void)host_ctx;
	if (!msg) return;
	if (level >= 3) {
		HW_ERROR("stomp_edge", "%s", msg);
	} else if (level == 2) {
		HW_WARN("stomp_edge", "%s", msg);
	} else if (level == 1) {
		HW_INFO("stomp_edge", "%s", msg);
	} else {
		HW_DEBUG("stomp_edge", "%s", msg);
	}
}

// ---- Locked Page Bundle v1 binary request completeness parser ---------------------------------

static inline uint8_t pb_unmask_u8(const uint8_t *key, const uint8_t *payload, size_t off) {
	return (uint8_t)(payload[off] ^ key[off & 15u]);
}

static inline uint16_t pb_unmask_u16(const uint8_t *key, const uint8_t *payload, size_t off) {
	uint16_t lo = pb_unmask_u8(key, payload, off);
	uint16_t hi = pb_unmask_u8(key, payload, off + 1);
	return (uint16_t)(lo | (hi << 8));
}

static inline uint32_t pb_unmask_u32(const uint8_t *key, const uint8_t *payload, size_t off) {
	uint32_t b0 = pb_unmask_u8(key, payload, off);
	uint32_t b1 = pb_unmask_u8(key, payload, off + 1);
	uint32_t b2 = pb_unmask_u8(key, payload, off + 2);
	uint32_t b3 = pb_unmask_u8(key, payload, off + 3);
	return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

int hw_stomp_edge_req_complete(const uint8_t *buf, size_t len, size_t *expected_len_out) {
	if (!buf && len > 0) return -1;
	if (len > HW_PB_MAX_REQ_BYTES) return -1;
	if (len < HW_PB_KEY_LEN + 2) return 0;

	const uint8_t *key = buf;
	const uint8_t *p = buf + HW_PB_KEY_LEN;
	size_t plen = len - HW_PB_KEY_LEN;
	size_t pos = 0;

	uint8_t ver = pb_unmask_u8(key, p, pos++);
	if (ver != HW_PB_WIRE_VERSION) return -1;
	pos++; // u8 flags

	// u16 url_len + utf8 url
	if (pos + 2 > plen) return 0;
	uint16_t url_len = pb_unmask_u16(key, p, pos);
	pos += 2;
	if (url_len == 0 || url_len > 8192) return -1;
	if (pos + url_len > plen) return 0;
	pos += url_len;

	// u16 method_len + utf8 method
	if (pos + 2 > plen) return 0;
	uint16_t method_len = pb_unmask_u16(key, p, pos);
	pos += 2;
	if (method_len == 0 || method_len > 32) return -1;
	if (pos + method_len > plen) return 0;
	pos += method_len;

	// u16 headers_count + [u16 k_len + k, u16 v_len + v]*
	if (pos + 2 > plen) return 0;
	uint16_t hdr_cnt = pb_unmask_u16(key, p, pos);
	pos += 2;
	if (hdr_cnt > 256) return -1;
	for (uint16_t i = 0; i < hdr_cnt; i++) {
		if (pos + 2 > plen) return 0;
		uint16_t klen = pb_unmask_u16(key, p, pos);
		pos += 2;
		if (pos + klen > plen) return 0;
		pos += klen;

		if (pos + 2 > plen) return 0;
		uint16_t vlen = pb_unmask_u16(key, p, pos);
		pos += 2;
		if (pos + vlen > plen) return 0;
		pos += vlen;
	}

	// u16 cache_hash_count + [u64 fnv1a_64_url_hash]*
	if (pos + 2 > plen) return 0;
	uint16_t hash_cnt = pb_unmask_u16(key, p, pos);
	pos += 2;
	if (hash_cnt > 4096) return -1;
	size_t hash_bytes = (size_t)hash_cnt * 8u;
	if (pos + hash_bytes > plen) return 0;
	pos += hash_bytes;

	// u32 body_len + bytes body
	if (pos + 4 > plen) return 0;
	uint32_t body_len = pb_unmask_u32(key, p, pos);
	pos += 4;
	if (body_len > HW_PB_MAX_REQ_BYTES) return -1;
	size_t total = HW_PB_KEY_LEN + pos + (size_t)body_len;
	if (total > HW_PB_MAX_REQ_BYTES) return -1;
	if (total > len) return 0;

	if (expected_len_out) *expected_len_out = total;
	return 1;
}

// ---- Copy-to-unique-temp + dlopen for atomic HMR ----------------------------------------------

#if HW_STOMP_HAVE_DLOPEN
static int copy_so_to_temp(const char *src_path, uint64_t gen, char *tmp_out, size_t tmp_cap, char *err,
                           size_t err_cap) {
	int sfd = open(src_path, O_RDONLY | O_CLOEXEC);
	if (sfd < 0) {
		if (err && err_cap) snprintf(err, err_cap, "open '%s' failed: %s", src_path, strerror(errno));
		return -1;
	}
	int n = snprintf(tmp_out, tmp_cap, "/tmp/hw_stomp_edge_%ld_%llu.so", (long)getpid(), (unsigned long long)gen);
	if (n <= 0 || (size_t)n >= tmp_cap) {
		close(sfd);
		return -1;
	}
	(void)unlink(tmp_out);
	int dfd = open(tmp_out, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0700);
	if (dfd < 0) {
		if (err && err_cap) snprintf(err, err_cap, "create temp '%s' failed: %s", tmp_out, strerror(errno));
		close(sfd);
		return -1;
	}
	uint8_t buf[16384];
	for (;;) {
		ssize_t r = read(sfd, buf, sizeof(buf));
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) {
			if (err && err_cap) snprintf(err, err_cap, "read '%s' failed: %s", src_path, strerror(errno));
			close(sfd);
			close(dfd);
			(void)unlink(tmp_out);
			return -1;
		}
		if (r == 0) break;
		size_t off = 0;
		while (off < (size_t)r) {
			ssize_t w = write(dfd, buf + off, (size_t)r - off);
			if (w < 0 && errno == EINTR) continue;
			if (w <= 0) {
				if (err && err_cap) snprintf(err, err_cap, "write temp '%s' failed: %s", tmp_out, strerror(errno));
				close(sfd);
				close(dfd);
				(void)unlink(tmp_out);
				return -1;
			}
			off += (size_t)w;
		}
	}
	close(sfd);
	close(dfd);
	return 0;
}
#endif

int hw_stomp_edge_load(hw_stomp_edge_mgr *mgr, const char *so_path, const char *config_json, char *err,
                       size_t err_cap) {
	if (!mgr || !so_path || !*so_path) {
		set_err_lit(err, err_cap, "invalid stomp_edge so_path");
		return -1;
	}
#if !HW_STOMP_HAVE_DLOPEN
	(void)config_json;
	set_err_lit(err, err_cap, "dlopen not supported on this platform");
	return -1;
#else
	pthread_rwlock_wrlock(&mgr->rw);
	uint64_t gen_id = ++mgr->next_gen;
	pthread_rwlock_unlock(&mgr->rw);

	char tmp_path[256];
	if (copy_so_to_temp(so_path, gen_id, tmp_path, sizeof(tmp_path), err, err_cap) != 0) return -1;

	void *dl = dlopen(tmp_path, RTLD_NOW | RTLD_LOCAL);
	(void)unlink(tmp_path); // Safe on POSIX: open mmap stays live until dlclose().
	if (!dl) {
		if (err && err_cap) snprintf(err, err_cap, "dlopen '%s' failed: %s", so_path, dlerror());
		return -1;
	}
	hw_sys_crash_refresh_modules();

	hw_stomp_edge_entry_fn entry = NULL;
	*(void **)&entry = dlsym(dl, "hw_stomp_edge_v1_entry");
	if (!entry) {
		if (err && err_cap) snprintf(err, err_cap, "missing symbol hw_stomp_edge_v1_entry in '%s'", so_path);
		dlclose(dl);
		return -1;
	}
	const hw_stomp_edge_v1 *vt = entry();
	if (!vt || vt->abi_version != HW_STOMP_EDGE_ABI_VERSION || !vt->init || !vt->bundle_page) {
		set_err_lit(err, err_cap, "invalid hw_stomp_edge_v1 vtable or ABI version");
		dlclose(dl);
		return -1;
	}

	void *state = vt->init(&mgr->host_vt, config_json ? config_json : "{}", err, err_cap);
	if (!state) {
		if (err && err_cap && !err[0]) copy_str_trunc(err, err_cap, "stomp_edge init() returned NULL");
		dlclose(dl);
		return -1;
	}

	hw_stomp_edge_ws_take_fn ws_take = NULL;
	*(void **)&ws_take = dlsym(dl, "hw_stomp_edge_ws_take_v1");
	hw_stomp_edge_handoff_take_fn handoff_take = NULL;
	*(void **)&handoff_take = dlsym(dl, "hw_stomp_edge_handoff_take_v1");

	stomp_edge_gen *g = calloc(1, sizeof(*g));
	if (!g) {
		if (vt->destroy) vt->destroy(state);
		dlclose(dl);
		return -1;
	}
	g->generation = gen_id;
	g->dl_handle = dl;
	g->vt = vt;
	g->ws_take = ws_take;
	g->handoff_take = handoff_take;
	g->state = state;
	atomic_init(&g->refs, 1);

	pthread_rwlock_wrlock(&mgr->rw);
	stomp_edge_gen *old = mgr->active;
	mgr->active = g;
	atomic_store_explicit(&mgr->active_gen, gen_id, memory_order_release);
	copy_str_trunc(mgr->so_path, sizeof(mgr->so_path), so_path);
	copy_str_trunc(mgr->config_json, sizeof(mgr->config_json), config_json ? config_json : "{}");
	pthread_rwlock_unlock(&mgr->rw);

	// Drain & destroy old generation once all in-flight bundle_page() calls complete.
	gen_unref(old);
	HW_INFO("stomp_edge", "loaded '%s' (generation %llu)", so_path, (unsigned long long)gen_id);
	return 0;
#endif
}

int hw_stomp_edge_reload(hw_stomp_edge_mgr *mgr, char *err, size_t err_cap) {
	if (!mgr) return -1;
	char path_copy[512];
	char cfg_copy[4096];
	pthread_rwlock_rdlock(&mgr->rw);
	copy_str_trunc(path_copy, sizeof(path_copy), mgr->so_path);
	copy_str_trunc(cfg_copy, sizeof(cfg_copy), mgr->config_json);
	pthread_rwlock_unlock(&mgr->rw);
	if (!path_copy[0]) {
		set_err_lit(err, err_cap, "no stomp_edge .so path configured");
		return -1;
	}
	return hw_stomp_edge_load(mgr, path_copy, cfg_copy, err, err_cap);
}

int hw_stomp_edge_is_loaded(const hw_stomp_edge_mgr *mgr) {
	if (!mgr) return 0;
	return atomic_load_explicit(&mgr->active_gen, memory_order_acquire) != 0;
}

uint64_t hw_stomp_edge_generation(const hw_stomp_edge_mgr *mgr) {
	if (!mgr) return 0;
	return atomic_load_explicit(&mgr->active_gen, memory_order_acquire);
}

// ---- Sync + Async worker-pool execution -------------------------------------------------------

int hw_stomp_edge_bundle_sync(hw_stomp_edge_mgr *mgr, const uint8_t *req_buf, size_t req_len, const char *client_ip,
                              hw_stomp_emit_fn emit_chunk, void *emit_ud, char *err, size_t err_cap) {
	if (!mgr || !req_buf || req_len == 0 || !emit_chunk) {
		set_err_lit(err, err_cap, "invalid bundle_page arguments");
		return -1;
	}
	stomp_edge_gen *g = mgr_acquire_active(mgr);
	if (!g) {
		set_err_lit(err, err_cap, "stomp_edge plugin not loaded");
		return -1;
	}
	int rc = g->vt->bundle_page(g->state, req_buf, req_len, client_ip ? client_ip : "", emit_chunk, emit_ud, err,
	                            err_cap);
	gen_unref(g);
	return rc;
}

static int valid_ws_token(const char *token) {
	if (!token) return 0;
	for (size_t i = 0; i < 32; i++) {
		if (!HEX_LOWER_LUT[(unsigned char)token[i]]) return 0;
	}
	return token[32] == '\0';
}

int hw_stomp_edge_handoff_take(hw_stomp_edge_mgr *mgr, uint32_t kind, const char *token, const char *range_hdr,
                               int *out_fd, uint32_t *out_flags, char *out_meta_json, size_t meta_cap,
                               void **gen_ref_out) {
	if (!mgr || !out_fd || !gen_ref_out || !valid_ws_token(token)) return -1;
	if (kind < HW_STOMP_HANDOFF_WS || kind > HW_STOMP_HANDOFF_WORKER) return -1;
	*out_fd = -1;
	*gen_ref_out = NULL;
	if (out_flags) *out_flags = 0;
	if (out_meta_json && meta_cap) out_meta_json[0] = '\0';
	stomp_edge_gen *g = mgr_acquire_active(mgr);
	if (!g) return -1;
	int fd = -1;
	uint32_t flags = 0;
	if (g->handoff_take) {
		if (g->handoff_take(g->state, kind, token, range_hdr, &fd, &flags, out_meta_json, meta_cap) == 0 && fd >= 0) {
			*out_fd = fd;
			if (out_flags) *out_flags = flags;
			*gen_ref_out = g;
			return 0;
		}
	}
	// Backwards-compatible fallback to hw_stomp_edge_ws_take_v1 for WS handoffs.
	if (kind == HW_STOMP_HANDOFF_WS && g->ws_take) {
		if (g->ws_take(g->state, token, &fd) == 0 && fd >= 0) {
			*out_fd = fd;
			*gen_ref_out = g;
			return 0;
		}
	}
	gen_unref(g);
	return -1;
}

int hw_stomp_edge_ws_take(hw_stomp_edge_mgr *mgr, const char *token, int *out_fd, void **gen_ref_out) {
	return hw_stomp_edge_handoff_take(mgr, HW_STOMP_HANDOFF_WS, token, NULL, out_fd, NULL, NULL, 0, gen_ref_out);
}

void hw_stomp_edge_ws_release(void *gen_ref) {
	gen_unref((stomp_edge_gen *)gen_ref);
}

static void *stomp_worker_main(void *arg) {
	hw_stomp_edge_mgr *mgr = (hw_stomp_edge_mgr *)arg;
	for (;;) {
		pthread_mutex_lock(&mgr->q_mu);
		while (mgr->q_count == 0 && !mgr->stopping) {
			pthread_cond_wait(&mgr->q_cv, &mgr->q_mu);
		}
		if (mgr->q_count == 0 && mgr->stopping) {
			pthread_mutex_unlock(&mgr->q_mu);
			break;
		}
		stomp_job job = mgr->queue[mgr->q_head];
		mgr->q_head = (mgr->q_head + 1u) & HW_STOMP_QUEUE_MASK;
		mgr->q_count--;
		pthread_mutex_unlock(&mgr->q_mu);

		char err[256] = "";
		int rc = hw_stomp_edge_bundle_sync(mgr, job.req_buf, job.req_len, job.client_ip, job.emit_chunk, job.ud, err,
		                                   sizeof(err));
		free(job.req_buf);
		if (job.on_done) job.on_done(job.ud, rc, err);
	}
	return NULL;
}

int hw_stomp_edge_submit(hw_stomp_edge_mgr *mgr, const uint8_t *req_buf, size_t req_len, const char *client_ip,
                         hw_stomp_emit_fn emit_chunk, hw_stomp_done_fn on_done, void *ud) {
	if (!mgr || !req_buf || req_len == 0 || req_len > HW_PB_MAX_REQ_BYTES || !emit_chunk) return -1;
	uint8_t *copy = malloc(req_len);
	if (!copy) return -1;
	memcpy(copy, req_buf, req_len);

	pthread_mutex_lock(&mgr->q_mu);
	if (mgr->stopping || mgr->q_count >= HW_STOMP_QUEUE_CAP) {
		pthread_mutex_unlock(&mgr->q_mu);
		free(copy);
		return -1;
	}
	stomp_job *slot = &mgr->queue[mgr->q_tail];
	slot->req_buf = copy;
	slot->req_len = req_len;
	copy_str_trunc(slot->client_ip, sizeof(slot->client_ip), client_ip);
	slot->emit_chunk = emit_chunk;
	slot->on_done = on_done;
	slot->ud = ud;
	mgr->q_tail = (mgr->q_tail + 1u) & HW_STOMP_QUEUE_MASK;
	mgr->q_count++;
	pthread_cond_signal(&mgr->q_cv);
	pthread_mutex_unlock(&mgr->q_mu);
	return 0;
}

hw_stomp_edge_mgr *hw_stomp_edge_new(hw_app_redis *shared_redis, int worker_threads) {
	hw_stomp_edge_mgr *mgr = calloc(1, sizeof(*mgr));
	if (!mgr) return NULL;
	pthread_rwlock_init(&mgr->rw, NULL);
	pthread_mutex_init(&mgr->q_mu, NULL);
	pthread_cond_init(&mgr->q_cv, NULL);
	atomic_init(&mgr->active_gen, 0);
	mgr->redis = shared_redis;
	mgr->host_vt.abi_version = HW_STOMP_EDGE_ABI_VERSION;
	mgr->host_vt.host_ctx = mgr;
	mgr->host_vt.egress_check_addr = host_egress_check_addr;
	mgr->host_vt.redis_get = host_redis_get;
	mgr->host_vt.redis_set = host_redis_set;
	mgr->host_vt.free_buf = host_free_buf;
	mgr->host_vt.log = host_log;

	if (worker_threads <= 0) worker_threads = 4;
	if (worker_threads > HW_STOMP_MAX_WORKERS) worker_threads = HW_STOMP_MAX_WORKERS;
	for (int i = 0; i < worker_threads; i++) {
		if (pthread_create(&mgr->workers[i], NULL, stomp_worker_main, mgr) == 0) {
			mgr->worker_count++;
		}
	}
	return mgr;
}

void hw_stomp_edge_free(hw_stomp_edge_mgr *mgr) {
	if (!mgr) return;
	if (hw_stomp_edge_global() == mgr) hw_stomp_edge_set_global(NULL);

	pthread_mutex_lock(&mgr->q_mu);
	mgr->stopping = 1;
	pthread_cond_broadcast(&mgr->q_cv);
	pthread_mutex_unlock(&mgr->q_mu);

	for (int i = 0; i < mgr->worker_count; i++) {
		pthread_join(mgr->workers[i], NULL);
	}
	// Free any unstarted queued jobs (if any remained).
	while (mgr->q_count > 0) {
		free(mgr->queue[mgr->q_head].req_buf);
		mgr->q_head = (mgr->q_head + 1u) & HW_STOMP_QUEUE_MASK;
		mgr->q_count--;
	}

	pthread_rwlock_wrlock(&mgr->rw);
	stomp_edge_gen *old = mgr->active;
	mgr->active = NULL;
	atomic_store_explicit(&mgr->active_gen, 0, memory_order_release);
	pthread_rwlock_unlock(&mgr->rw);
	gen_unref(old);

	pthread_cond_destroy(&mgr->q_cv);
	pthread_mutex_destroy(&mgr->q_mu);
	pthread_rwlock_destroy(&mgr->rw);
	free(mgr);
}
