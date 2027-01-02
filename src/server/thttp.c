/*
 * Transparent HTTP/S upstream engine (Wisp v2 extension 0xE5, HW_STREAM_HTTP).
 *
 * Runs off the worker event loops on a dedicated thread (hw-thttp) so TLS handshakes, HTTP/3 QUIC,
 * HTTP/2 multiplexing and optional local policy callbacks never stall a worker loop. Ownership
 * follows auth.c and resolver.c: the engine owns a request until its final delivery task runs on
 * the worker loop (or thttp_free tears down after workers join). Cancelling flips a flag under
 * lock and wakes the engine.
 */
#include "holywisp/thttp.h"

#include "holywisp/base64.h"
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"

#include "internal.h"
#include "reviq.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef HW_HAVE_CURL
#define CURL_DISABLE_TYPECHECK
#include <curl/curl.h>

typedef struct curl_api {
	void *handle;
	int loaded;
	CURLcode (*global_init)(long);
	curl_version_info_data *(*version_info)(CURLversion);
	CURL *(*easy_init)(void);
	void (*easy_cleanup)(CURL *);
	CURLcode (*easy_setopt)(CURL *, CURLoption, ...);
	CURLcode (*easy_getinfo)(CURL *, CURLINFO, ...);
	CURLcode (*easy_pause)(CURL *, int);
	const char *(*easy_strerror)(CURLcode);
	CURLM *(*multi_init)(void);
	CURLMcode (*multi_cleanup)(CURLM *);
	CURLMcode (*multi_setopt)(CURLM *, CURLMoption, ...);
	CURLMcode (*multi_add_handle)(CURLM *, CURL *);
	CURLMcode (*multi_remove_handle)(CURLM *, CURL *);
	CURLMcode (*multi_perform)(CURLM *, int *);
	CURLMsg *(*multi_info_read)(CURLM *, int *);
	CURLMcode (*multi_poll)(CURLM *, struct curl_waitfd[], unsigned int, int, int *);
	CURLMcode (*multi_wakeup)(CURLM *);
	CURLSH *(*share_init)(void);
	CURLSHcode (*share_cleanup)(CURLSH *);
	CURLSHcode (*share_setopt)(CURLSH *, CURLSHoption, ...);
	struct curl_slist *(*slist_append)(struct curl_slist *, const char *);
	void (*slist_free_all)(struct curl_slist *);
} curl_api;

static curl_api g_curl;
static int g_curl_has_h3;
static pthread_once_t g_curl_once = PTHREAD_ONCE_INIT;

static void curl_load_once(void) {
#ifdef HW_CURL_DLOPEN
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) h = hw_sys_dlopen(names[i]);
	if (!h) {
		g_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_CURL(field, sym)                             \
	do {                                                  \
		void *p_ = hw_sys_dlsym(h, #sym);                 \
		if (!p_) {                                        \
			hw_sys_dlclose(h);                            \
			g_curl.loaded = -1;                           \
			return;                                       \
		}                                                 \
		memcpy(&g_curl.field, &p_, sizeof(g_curl.field)); \
	} while (0)
	LOAD_CURL(global_init, curl_global_init);
	LOAD_CURL(version_info, curl_version_info);
	LOAD_CURL(easy_init, curl_easy_init);
	LOAD_CURL(easy_cleanup, curl_easy_cleanup);
	LOAD_CURL(easy_setopt, curl_easy_setopt);
	LOAD_CURL(easy_getinfo, curl_easy_getinfo);
	LOAD_CURL(easy_pause, curl_easy_pause);
	LOAD_CURL(easy_strerror, curl_easy_strerror);
	LOAD_CURL(multi_init, curl_multi_init);
	LOAD_CURL(multi_cleanup, curl_multi_cleanup);
	LOAD_CURL(multi_setopt, curl_multi_setopt);
	LOAD_CURL(multi_add_handle, curl_multi_add_handle);
	LOAD_CURL(multi_remove_handle, curl_multi_remove_handle);
	LOAD_CURL(multi_perform, curl_multi_perform);
	LOAD_CURL(multi_info_read, curl_multi_info_read);
	LOAD_CURL(multi_poll, curl_multi_poll);
	LOAD_CURL(multi_wakeup, curl_multi_wakeup);
	LOAD_CURL(share_init, curl_share_init);
	LOAD_CURL(share_cleanup, curl_share_cleanup);
	LOAD_CURL(share_setopt, curl_share_setopt);
	LOAD_CURL(slist_append, curl_slist_append);
	LOAD_CURL(slist_free_all, curl_slist_free_all);
#undef LOAD_CURL
	g_curl.handle = h;
#else
	g_curl.global_init = curl_global_init;
	g_curl.version_info = curl_version_info;
	g_curl.easy_init = curl_easy_init;
	g_curl.easy_cleanup = curl_easy_cleanup;
	g_curl.easy_setopt = curl_easy_setopt;
	g_curl.easy_getinfo = curl_easy_getinfo;
	g_curl.easy_pause = curl_easy_pause;
	g_curl.easy_strerror = curl_easy_strerror;
	g_curl.multi_init = curl_multi_init;
	g_curl.multi_cleanup = curl_multi_cleanup;
	g_curl.multi_setopt = curl_multi_setopt;
	g_curl.multi_add_handle = curl_multi_add_handle;
	g_curl.multi_remove_handle = curl_multi_remove_handle;
	g_curl.multi_perform = curl_multi_perform;
	g_curl.multi_info_read = curl_multi_info_read;
	g_curl.multi_poll = curl_multi_poll;
	g_curl.multi_wakeup = curl_multi_wakeup;
	g_curl.share_init = curl_share_init;
	g_curl.share_cleanup = curl_share_cleanup;
	g_curl.share_setopt = curl_share_setopt;
	g_curl.slist_append = curl_slist_append;
	g_curl.slist_free_all = curl_slist_free_all;
#endif
	g_curl.global_init(CURL_GLOBAL_DEFAULT);
#ifdef CURL_VERSION_HTTP3
	{
		const curl_version_info_data *vi = g_curl.version_info(CURLVERSION_NOW);
		g_curl_has_h3 = (vi && (vi->features & CURL_VERSION_HTTP3)) ? 1 : 0;
	}
#endif
	g_curl.loaded = 1;
}

static int curl_load(void) {
	pthread_once(&g_curl_once, curl_load_once);
	return g_curl.loaded == 1 ? 0 : -1;
}
#endif

#define THTTP_MAX_CONCURRENT 256
#define THTTP_MAX_PER_IP     32
#define THTTP_DECIDE_MAX     (256 * 1024)
#define THTTP_RESP_WINDOW    (512 * 1024)
#define THTTP_REQ_BODY_MAX   (2 * 1024 * 1024)

typedef struct thttp_hdr {
	char *name;
	char *val;
	size_t name_len;
	size_t val_len;
} thttp_hdr;

typedef struct thttp_resp_hdr_entry {
	size_t name_off;
	size_t name_len;
	size_t val_off;
	size_t val_len;
} thttp_resp_hdr_entry;

typedef struct thttp_msg {
	hw_thttp_req *req;
	uint8_t *data;
	size_t len;
	int done;
	uint8_t close_reason;
	uint8_t inline_data[8];
} thttp_msg;

enum thttp_phase {
	THTTP_PHASE_NEW = 0,
	THTTP_PHASE_DECIDE,
	THTTP_PHASE_UPSTREAM,
	THTTP_PHASE_DONE
};

struct hw_thttp_req {
	hw_thttp *eng;
	hw_loop *loop;
	hw_thttp_data_cb on_data;
	hw_thttp_done_cb on_done;
	void *ud;

	// Loop-thread-only cancel flag, plus atomic mirror for the engine thread.
	int loop_cancelled;
	_Atomic int cancelled;

	int https;
	uint16_t port;
	char host[256];
	char resolved_ip[HW_IP_STR_LEN];
	char client_ip[HW_IP_STR_LEN];
	char method[HW_THTTP_MAX_METHOD + 1];
	char *path;

	thttp_hdr *hdrs;
	size_t hdr_count;
	char *hdr_blob; // non-NULL when hdrs strings are packed in one allocation

	// Request body streaming queue (worker writes, engine reads).
	pthread_mutex_t body_lock;
	hw_buf req_body;
	int req_body_done;
	int read_paused;
	int has_upload;

	// Response backpressure (engine writes, worker drains/pauses).
	_Atomic size_t resp_inflight;
	_Atomic int resp_paused;
	int write_paused;

	// Engine-thread state.
	enum thttp_phase phase;
	int head_sent;
	uint16_t resp_status;
	thttp_resp_hdr_entry *resp_hdrs;
	size_t resp_hdr_count;
	size_t resp_hdr_cap;
	hw_buf resp_hdr_buf;
	hw_buf decide_buf;
	char *decide_post;
	size_t decide_post_len;

#ifdef HW_HAVE_CURL
	CURL *eh;
	struct curl_slist *curl_hdrs;
	struct curl_slist *curl_resolve;
	char errbuf[CURL_ERROR_SIZE];
#endif

	struct hw_thttp_req *next; // pending / active queue
	struct hw_thttp_req *all_prev;
	struct hw_thttp_req *all_next;
};

struct hw_thttp {
	pthread_t thread;
	int started;
	int stop;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	hw_thttp_req *pending;
	hw_thttp_req *pending_tail;
	hw_thttp_req *active;
	hw_thttp_req *all;
	int active_count;
	int in_flight; // pending + active + awaiting final worker delivery, guarded by lock

	char backend[256];
	char ad_origin[128];
	char proxy_secret[128];
	int insecure;
	int allow_udp;
	int timeout_ms;
	int connect_timeout_ms;

#ifdef HW_HAVE_CURL
	CURLM *multi;
	CURLSH *share;
#endif
};

static void hdrs_free(thttp_hdr *h, size_t n, char *blob) {
	if (blob) {
		free(blob);
	} else if (h) {
		for (size_t i = 0; i < n; i++) {
			free(h[i].name);
			free(h[i].val);
		}
	}
	free(h);
}

static void req_free_engine(hw_thttp_req *req) {
	if (!req) return;
#ifdef HW_HAVE_CURL
	if (req->eh) {
		g_curl.easy_cleanup(req->eh);
		req->eh = NULL;
	}
	if (req->curl_hdrs) {
		g_curl.slist_free_all(req->curl_hdrs);
		req->curl_hdrs = NULL;
	}
	if (req->curl_resolve) {
		g_curl.slist_free_all(req->curl_resolve);
		req->curl_resolve = NULL;
	}
#endif
	free(req->path);
	free(req->decide_post);
	hdrs_free(req->hdrs, req->hdr_count, req->hdr_blob);
	free(req->resp_hdrs);
	hw_buf_free(&req->resp_hdr_buf);
	hw_buf_free(&req->req_body);
	hw_buf_free(&req->decide_buf);
	pthread_mutex_destroy(&req->body_lock);
	free(req);
}

static void all_unlink(hw_thttp *t, hw_thttp_req *req) {
	if (req->all_prev) {
		req->all_prev->all_next = req->all_next;
	} else {
		t->all = req->all_next;
	}
	if (req->all_next) req->all_next->all_prev = req->all_prev;
	req->all_prev = req->all_next = NULL;
}

static void thttp_wake(hw_thttp *t);

// Runs on the worker loop thread.
static void deliver_msg_cb(hw_loop *loop, void *ud) {
	thttp_msg *m = ud;
	hw_thttp_req *req = m->req;
	size_t mlen = m->len;
	if (!req->loop_cancelled) {
		if (m->data && mlen > 0) req->on_data(loop, m->data, mlen, req->ud);
		if (m->done && !req->loop_cancelled) req->on_done(loop, m->close_reason, req->ud);
	}
	if (m->data && m->data != m->inline_data) free(m->data);
	if (m->done) {
		hw_thttp *t = req->eng;
		pthread_mutex_lock(&t->lock);
		all_unlink(t, req);
		if (t->in_flight > 0) t->in_flight--;
		pthread_mutex_unlock(&t->lock);
		req_free_engine(req);
	} else if (mlen > 0) {
		size_t prev = atomic_fetch_sub_explicit(&req->resp_inflight, mlen, memory_order_relaxed);
		if (prev >= THTTP_RESP_WINDOW / 2 && prev - mlen < THTTP_RESP_WINDOW / 2 &&
		    !atomic_load_explicit(&req->resp_paused, memory_order_relaxed)) {
			thttp_wake(req->eng);
		}
	}
	free(m);
}

static int post_msg_take(hw_thttp_req *req, uint8_t *owned_data, size_t len, int done, uint8_t close_reason) {
	thttp_msg *m = malloc(sizeof(*m));
	if (!m) {
		free(owned_data);
		return -1;
	}
	m->req = req;
	m->data = owned_data;
	m->len = owned_data ? len : 0;
	m->done = done;
	m->close_reason = close_reason;
	if (!done && m->len > 0) atomic_fetch_add_explicit(&req->resp_inflight, m->len, memory_order_relaxed);
	if (hw_loop_post(req->loop, deliver_msg_cb, m) != 0) {
		if (!done && m->len > 0) atomic_fetch_sub_explicit(&req->resp_inflight, m->len, memory_order_relaxed);
		free(owned_data);
		free(m);
		return -1;
	}
	return 0;
}

static int post_frame_msg(hw_thttp_req *req, uint8_t type, const void *payload, size_t len, int done,
                          uint8_t close_reason) {
	if (len > UINT32_MAX) return -1;
	thttp_msg *m = malloc(sizeof(*m));
	if (!m) return -1;
	size_t total = HW_THTTP_FRAME_HDR_LEN + len;
	uint8_t *dst;
	if (total <= sizeof(m->inline_data)) {
		dst = m->inline_data;
	} else {
		dst = malloc(total);
		if (!dst) {
			free(m);
			return -1;
		}
	}
	dst[0] = type;
	uint32_t plen = (uint32_t)len;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	plen = __builtin_bswap32(plen);
#endif
	memcpy(dst + 1, &plen, sizeof(plen));
	if (len > 0) memcpy(dst + HW_THTTP_FRAME_HDR_LEN, payload, len);
	m->req = req;
	m->data = dst;
	m->len = total;
	m->done = done;
	m->close_reason = close_reason;
	if (!done && total > 0) atomic_fetch_add_explicit(&req->resp_inflight, total, memory_order_relaxed);
	if (hw_loop_post(req->loop, deliver_msg_cb, m) != 0) {
		if (!done && total > 0) atomic_fetch_sub_explicit(&req->resp_inflight, total, memory_order_relaxed);
		if (dst != m->inline_data) free(dst);
		free(m);
		return -1;
	}
	return 0;
}

static void post_error_done(hw_thttp_req *req, uint16_t code, const char *msg, uint8_t close_reason) {
	hw_buf b;
	hw_buf_init(&b);
	if (hw_thttp_append_error(&b, code, msg) == 0) {
		post_msg_take(req, b.data, hw_buf_avail(&b), 1, close_reason);
	} else {
		hw_buf_free(&b);
		post_msg_take(req, NULL, 0, 1, close_reason);
	}
}

#ifdef HW_HAVE_CURL

static inline uint32_t thttp_srv_rd32_le(const char *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	return v;
}

static inline uint64_t thttp_srv_rd64_le(const char *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	return v;
}

static int resp_hdr_skip(const char *name, size_t len) {
	switch (len) {
	case 7: // "upgrade"
		return (thttp_srv_rd32_le(name) | 0x20202020u) == 0x72677075u &&
		       (thttp_srv_rd32_le(name + 3) | 0x20202020u) == 0x65646172u;
	case 10: // "connection" | "keep-alive"
		return ((thttp_srv_rd64_le(name) | 0x2020202020202020ULL) == 0x697463656e6e6f63ULL &&
		        (thttp_srv_rd32_le(name + 6) | 0x20202020u) == 0x6e6f6974u) ||
		       ((thttp_srv_rd64_le(name) | 0x2020200020202020ULL) == 0x696c612d7065656bULL &&
		        (thttp_srv_rd32_le(name + 6) | 0x20202020u) == 0x6576696cu);
	case 16: // "proxy-connection"
		return (thttp_srv_rd64_le(name) | 0x2020002020202020ULL) == 0x6f632d79786f7270ULL &&
		       (thttp_srv_rd64_le(name + 8) | 0x2020202020202020ULL) == 0x6e6f697463656e6eULL;
	case 17: // "transfer-encoding"
		return (thttp_srv_rd64_le(name) | 0x2020202020202020ULL) == 0x726566736e617274ULL &&
		       (thttp_srv_rd64_le(name + 8) | 0x2020202020202000ULL) == 0x6e69646f636e652dULL &&
		       (thttp_srv_rd32_le(name + 13) | 0x20202020u) == 0x676e6964u;
	default:
		return 0;
	}
}

static const char *curl_proto_str(CURL *eh) {
	long v = 0;
	if (g_curl.easy_getinfo(eh, CURLINFO_HTTP_VERSION, &v) != CURLE_OK) return "http/1.1";
	switch (v) {
	case CURL_HTTP_VERSION_3:
		return "h3";
	case CURL_HTTP_VERSION_2_0:
		return "h2";
	default:
		return "http/1.1";
	}
}

static int flush_resp_head(hw_thttp_req *req, int end_stream) {
	if (req->head_sent) return 0;
	req->head_sent = 1;
	hw_thttp_header hdrs[HW_THTTP_MAX_HEADERS];
	size_t n = req->resp_hdr_count;
	if (n > HW_THTTP_MAX_HEADERS) n = HW_THTTP_MAX_HEADERS;
	const char *base = (const char *)hw_buf_head(&req->resp_hdr_buf);
	for (size_t i = 0; i < n; i++) {
		hdrs[i].name = base + req->resp_hdrs[i].name_off;
		hdrs[i].name_len = req->resp_hdrs[i].name_len;
		hdrs[i].val = base + req->resp_hdrs[i].val_off;
		hdrs[i].val_len = req->resp_hdrs[i].val_len;
	}
	hw_buf b;
	hw_buf_init(&b);
	uint8_t flags = end_stream ? HW_THTTP_RESP_END_STREAM : 0;
	int rc = hw_thttp_append_resp_head(&b, flags, req->resp_status ? req->resp_status : 200, curl_proto_str(req->eh),
	                                   hdrs, n);
	if (rc == 0) return post_msg_take(req, b.data, hw_buf_avail(&b), 0, 0);
	hw_buf_free(&b);
	return rc;
}

static size_t upstream_hdr_cb(char *buf, size_t size, size_t nitems, void *ud) {
	hw_thttp_req *req = ud;
	size_t total = size * nitems;
	if (atomic_load_explicit(&req->cancelled, memory_order_relaxed)) return 0;

	// Trim trailing CRLF.
	size_t len = total;
	while (len > 0 && (buf[len - 1] == '\r' || buf[len - 1] == '\n')) len--;
	if (len == 0) return total;

	// Status line ("HTTP/1.1 200 OK" or "HTTP/2 200" or "HTTP/3 200").
	if (len >= 5 && (thttp_srv_rd32_le(buf) | 0x20202020u) == 0x70747468u && buf[4] == '/') {
		const char *sp = memchr(buf, ' ', len);
		if (sp) {
			long code = strtol(sp + 1, NULL, 10);
			if (code >= 100 && code <= 999) {
				// Reset collected headers on a new status line (e.g. after 100 Continue).
				req->resp_hdr_count = 0;
				hw_buf_clear(&req->resp_hdr_buf);
				req->resp_status = (uint16_t)code;
			}
		}
		return total;
	}

	if (req->resp_status >= 100 && req->resp_status < 200) return total;

	const char *colon = memchr(buf, ':', len);
	if (!colon || req->resp_hdr_count >= HW_THTTP_MAX_HEADERS) return total;
	size_t nlen = (size_t)(colon - buf);
	const char *v = colon + 1;
	size_t vlen = len - nlen - 1;
	while (vlen > 0 && (*v == ' ' || *v == '\t')) {
		v++;
		vlen--;
	}
	if (resp_hdr_skip(buf, nlen) || !hw_thttp_header_valid(buf, nlen, v, vlen)) return total;

	if (req->resp_hdr_count == req->resp_hdr_cap) {
		size_t ncap = req->resp_hdr_cap ? req->resp_hdr_cap * 2 : 16;
		if (ncap > HW_THTTP_MAX_HEADERS) ncap = HW_THTTP_MAX_HEADERS;
		thttp_resp_hdr_entry *nh = realloc(req->resp_hdrs, ncap * sizeof(*nh));
		if (!nh) return total;
		req->resp_hdrs = nh;
		req->resp_hdr_cap = ncap;
	}
	size_t noff = hw_buf_avail(&req->resp_hdr_buf);
	if (hw_buf_reserve(&req->resp_hdr_buf, nlen + vlen) != 0) return total;
	uint8_t *dst = hw_buf_tail(&req->resp_hdr_buf);
	memcpy(dst, buf, nlen);
	if (vlen > 0) memcpy(dst + nlen, v, vlen);
	hw_buf_commit(&req->resp_hdr_buf, nlen + vlen);
	thttp_resp_hdr_entry *e = &req->resp_hdrs[req->resp_hdr_count++];
	e->name_off = noff;
	e->name_len = nlen;
	e->val_off = noff + nlen;
	e->val_len = vlen;
	return total;
}

static size_t upstream_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_thttp_req *req = ud;
	size_t total = size * nmemb;
	if (atomic_load_explicit(&req->cancelled, memory_order_relaxed)) return 0;
	// Backpressure (T1): pause libcurl when the client is paused/out of credit or in-flight bytes
	// toward the worker loop exceed the per-stream window.
	if (atomic_load_explicit(&req->resp_paused, memory_order_relaxed) ||
	    atomic_load_explicit(&req->resp_inflight, memory_order_relaxed) >= THTTP_RESP_WINDOW) {
		req->write_paused = 1;
		return CURL_WRITEFUNC_PAUSE;
	}
	if (flush_resp_head(req, 0) != 0) return 0;
	if (total == 0) return 0;
	return post_frame_msg(req, HW_THTTP_RESP_BODY, ptr, total, 0, 0) == 0 ? total : 0;
}

static size_t upstream_read_cb(char *dst, size_t size, size_t nitems, void *ud) {
	hw_thttp_req *req = ud;
	size_t cap = size * nitems;
	if (atomic_load_explicit(&req->cancelled, memory_order_relaxed)) return CURL_READFUNC_ABORT;
	pthread_mutex_lock(&req->body_lock);
	size_t avail = hw_buf_avail(&req->req_body);
	if (avail > 0) {
		size_t take = avail < cap ? avail : cap;
		memcpy(dst, hw_buf_head(&req->req_body), take);
		hw_buf_consume(&req->req_body, take);
		pthread_mutex_unlock(&req->body_lock);
		return take;
	}
	if (req->req_body_done) {
		pthread_mutex_unlock(&req->body_lock);
		return 0;
	}
	req->read_paused = 1;
	pthread_mutex_unlock(&req->body_lock);
	return CURL_READFUNC_PAUSE;
}

static size_t decide_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_thttp_req *req = ud;
	size_t total = size * nmemb;
	if (atomic_load_explicit(&req->cancelled, memory_order_relaxed)) return 0;
	if (hw_buf_avail(&req->decide_buf) + total > THTTP_DECIDE_MAX) return 0;
	if (hw_buf_append(&req->decide_buf, ptr, total) != 0) return 0;
	return total;
}

// Minimal JSON string escaping into hw_buf, batching safe runs.
static int json_append_str(hw_buf *b, const char *s, size_t len) {
	if (hw_buf_append(b, "\"", 1) != 0) return -1;
	size_t i = 0;
	while (i < len) {
		size_t run = i;
		while (run < len) {
			unsigned char c = (unsigned char)s[run];
			if (c < 0x20 || c == '"' || c == '\\') break;
			run++;
		}
		if (run > i && hw_buf_append(b, s + i, run - i) != 0) return -1;
		i = run;
		if (i < len) {
			unsigned char c = (unsigned char)s[i++];
			if (c == '"' || c == '\\') {
				char esc[2] = {'\\', (char)c};
				if (hw_buf_append(b, esc, 2) != 0) return -1;
			} else {
				static const char HEX[] = "0123456789abcdef";
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
				if (hw_buf_append(b, esc, 6) != 0) return -1;
			}
		}
	}
	return hw_buf_append(b, "\"", 1);
}

static char *build_decide_json(const hw_thttp_req *req, size_t *out_len) {
	hw_buf b;
	hw_buf_init(&b);
	char num[32];
	int nlen = snprintf(num, sizeof(num), "%u", req->port);
	int rc = hw_buf_append(&b, "{\"clientIp\":", 12) || json_append_str(&b, req->client_ip, strlen(req->client_ip)) ||
	         hw_buf_append(&b, ",\"method\":", 10) || json_append_str(&b, req->method, strlen(req->method)) ||
	         hw_buf_append(&b, ",\"scheme\":", 10) ||
	         json_append_str(&b, req->https ? "https" : "http", req->https ? 5 : 4) ||
	         hw_buf_append(&b, ",\"host\":", 8) || json_append_str(&b, req->host, strlen(req->host)) ||
	         hw_buf_append(&b, ",\"port\":", 8) || hw_buf_append(&b, num, (size_t)nlen) ||
	         hw_buf_append(&b, ",\"path\":", 8) || json_append_str(&b, req->path, strlen(req->path)) ||
	         hw_buf_append(&b, ",\"headers\":[", 12);
	for (size_t i = 0; rc == 0 && i < req->hdr_count; i++) {
		if (i > 0) rc |= hw_buf_append(&b, ",", 1);
		rc |= hw_buf_append(&b, "[", 1);
		rc |= json_append_str(&b, req->hdrs[i].name, req->hdrs[i].name_len);
		rc |= hw_buf_append(&b, ",", 1);
		rc |= json_append_str(&b, req->hdrs[i].val, req->hdrs[i].val_len);
		rc |= hw_buf_append(&b, "]", 1);
	}
	rc |= hw_buf_append(&b, "]}", 2);
	if (rc != 0) {
		hw_buf_free(&b);
		return NULL;
	}
	size_t len = hw_buf_avail(&b);
	char *out = malloc(len + 1);
	if (out) {
		memcpy(out, hw_buf_head(&b), len);
		out[len] = '\0';
		if (out_len) *out_len = len;
	}
	hw_buf_free(&b);
	return out;
}

// Tiny JSON helpers for the trusted local backend's /_thttp/decide response.
static const char *json_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static int json_read_string(const char **pp, const char *end, hw_buf *out) {
	const char *p = json_skip_ws(*pp, end);
	if (p >= end || *p != '"') return -1;
	p++;
	while (p < end && *p != '"') {
		const char *run = p;
		while (run < end && *run != '"' && *run != '\\') run++;
		if (run > p && hw_buf_append(out, p, (size_t)(run - p)) != 0) return -1;
		p = run;
		if (p < end && *p == '\\') {
			p++;
			if (p >= end) return -1;
			char ch = *p++;
			if (ch == 'n') {
				ch = '\n';
			} else if (ch == 'r') {
				ch = '\r';
			} else if (ch == 't') {
				ch = '\t';
			} else if (ch == 'u') {
				if (end - p < 4) return -1;
				unsigned v = 0;
				for (int i = 0; i < 4; i++) {
					char h = p[i];
					v <<= 4;
					if (h >= '0' && h <= '9') {
						v |= (unsigned)(h - '0');
					} else if (h >= 'a' && h <= 'f') {
						v |= (unsigned)(h - 'a' + 10);
					} else if (h >= 'A' && h <= 'F') {
						v |= (unsigned)(h - 'A' + 10);
					} else {
						return -1;
					}
				}
				p += 4;
				ch = v < 128 ? (char)v : '?';
			}
			if (hw_buf_append(out, &ch, 1) != 0) return -1;
		}
	}
	if (p >= end || *p != '"') return -1;
	*pp = p + 1;
	return 0;
}

static int json_skip_val(const char **pp, const char *end);

static int json_skip_val(const char **pp, const char *end) {
	const char *p = json_skip_ws(*pp, end);
	if (p >= end) return -1;
	if (*p == '"') {
		hw_buf tmp;
		hw_buf_init(&tmp);
		int rc = json_read_string(&p, end, &tmp);
		hw_buf_free(&tmp);
		*pp = p;
		return rc;
	}
	if (*p == '{' || *p == '[') {
		char close = *p == '{' ? '}' : ']';
		p++;
		p = json_skip_ws(p, end);
		if (p < end && *p == close) {
			*pp = p + 1;
			return 0;
		}
		for (;;) {
			if (close == '}') {
				hw_buf k;
				hw_buf_init(&k);
				int rc = json_read_string(&p, end, &k);
				hw_buf_free(&k);
				if (rc != 0) return -1;
				p = json_skip_ws(p, end);
				if (p >= end || *p != ':') return -1;
				p++;
			}
			if (json_skip_val(&p, end) != 0) return -1;
			p = json_skip_ws(p, end);
			if (p < end && *p == ',') {
				p++;
				continue;
			}
			if (p < end && *p == close) {
				*pp = p + 1;
				return 0;
			}
			return -1;
		}
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	*pp = p;
	return 0;
}

static const char *g_ca_bundle;
static pthread_once_t g_ca_once = PTHREAD_ONCE_INIT;

static void thttp_ca_bundle_init(void) {
	static const char *const paths[] = {
	    "/etc/ssl/certs/ca-certificates.crt", // Debian, Ubuntu, Arch, Alpine
	    "/etc/pki/tls/certs/ca-bundle.crt",   // Fedora, RHEL, CentOS
	    "/etc/ssl/cert.pem",                  // Alpine, macOS, BSD
	};
	const char *env = getenv("SSL_CERT_FILE");
	if (env && env[0]) {
		FILE *f = fopen(env, "r");
		if (f) {
			fclose(f);
			g_ca_bundle = env;
			return;
		}
	}
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		FILE *f = fopen(paths[i], "r");
		if (f) {
			fclose(f);
			g_ca_bundle = paths[i];
			return;
		}
	}
}

static const char *thttp_ca_bundle(void) {
	pthread_once(&g_ca_once, thttp_ca_bundle_init);
	return g_ca_bundle;
}

static int start_upstream_easy(hw_thttp *t, hw_thttp_req *req) {
	CURL *eh = g_curl.easy_init();
	if (!eh) return -1;
	req->eh = eh;
	req->phase = THTTP_PHASE_UPSTREAM;

	// Normalize host for URL and CURLOPT_RESOLVE: strip outer IPv6 brackets and trailing dot.
	char clean_host[256];
	snprintf(clean_host, sizeof(clean_host), "%s", req->host);
	size_t hlen = strlen(clean_host);
	if (hlen >= 2 && clean_host[0] == '[' && clean_host[hlen - 1] == ']') {
		memmove(clean_host, clean_host + 1, hlen - 2);
		clean_host[hlen - 2] = '\0';
		hlen -= 2;
	}
	while (hlen > 0 && clean_host[hlen - 1] == '.') clean_host[--hlen] = '\0';

	// Build URL: scheme://host[:port]/path. IPv6 literals are bracketed.
	int is_v6 = strchr(clean_host, ':') != NULL;
	int default_port = (req->https && req->port == 443) || (!req->https && req->port == 80);
	size_t url_cap = 16 + hlen + 16 + strlen(req->path) + 1;
	char url_stack[1024];
	char *url = url_cap <= sizeof(url_stack) ? url_stack : malloc(url_cap);
	if (!url) return -1;
	if (default_port) {
		snprintf(url, url_cap, "%s://%s%s%s%s", req->https ? "https" : "http", is_v6 ? "[" : "", clean_host,
		         is_v6 ? "]" : "", req->path);
	} else {
		snprintf(url, url_cap, "%s://%s%s%s:%u%s", req->https ? "https" : "http", is_v6 ? "[" : "", clean_host,
		         is_v6 ? "]" : "", req->port, req->path);
	}

	// Pin host:port to the exact resolved IP that passed egress_allowed() (prevents DNS rebinding).
	if (req->resolved_ip[0] && !is_v6) {
		char res_entry[512];
		int rip_v6 = strchr(req->resolved_ip, ':') != NULL;
		snprintf(res_entry, sizeof(res_entry), "%s:%u:%s%s%s", clean_host, req->port, rip_v6 ? "[" : "",
		         req->resolved_ip, rip_v6 ? "]" : "");
		req->curl_resolve = g_curl.slist_append(NULL, res_entry);
		if (!req->curl_resolve) {
			if (url != url_stack) free(url);
			return -1;
		}
		g_curl.easy_setopt(eh, CURLOPT_RESOLVE, req->curl_resolve);
	}

	g_curl.easy_setopt(eh, CURLOPT_URL, url);
	if (url != url_stack) free(url);
	// Never honour process environment proxies (http_proxy/ALL_PROXY) and restrict schemes to HTTP/S.
	g_curl.easy_setopt(eh, CURLOPT_PROXY, "");
	g_curl.easy_setopt(eh, CURLOPT_NOPROXY, "*");
	g_curl.easy_setopt(eh, CURLOPT_PROTOCOLS_STR, "http,https");
	// Send the exact path the policy hook inspected without dot-segment rewriting (T4).
	g_curl.easy_setopt(eh, CURLOPT_PATH_AS_IS, 1L);
	g_curl.easy_setopt(eh, CURLOPT_SHARE, t->share);
	long http_ver = CURL_HTTP_VERSION_1_1;
	if (req->https) {
#ifdef CURL_VERSION_HTTP3
		// Only use QUIC HTTP/3 when allow-udp is enabled (T7).
		if (t->allow_udp && g_curl_has_h3) {
			http_ver = CURL_HTTP_VERSION_3;
		} else {
			http_ver = CURL_HTTP_VERSION_2TLS;
		}
#else
		http_ver = CURL_HTTP_VERSION_2TLS;
#endif
	}
	g_curl.easy_setopt(eh, CURLOPT_HTTP_VERSION, http_ver);
	g_curl.easy_setopt(eh, CURLOPT_SSL_VERIFYPEER, t->insecure ? 0L : 1L);
	g_curl.easy_setopt(eh, CURLOPT_SSL_VERIFYHOST, t->insecure ? 0L : 2L);
	if (!t->insecure) {
		const char *ca = thttp_ca_bundle();
		if (ca) g_curl.easy_setopt(eh, CURLOPT_CAINFO, ca);
	}
	g_curl.easy_setopt(eh, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
	g_curl.easy_setopt(eh, CURLOPT_FOLLOWLOCATION, 0L);
	g_curl.easy_setopt(eh, CURLOPT_NOSIGNAL, 1L);
	g_curl.easy_setopt(eh, CURLOPT_TIMEOUT_MS, (long)t->timeout_ms);
	g_curl.easy_setopt(eh, CURLOPT_CONNECTTIMEOUT_MS, (long)t->connect_timeout_ms);
	g_curl.easy_setopt(eh, CURLOPT_ERRORBUFFER, req->errbuf);
	g_curl.easy_setopt(eh, CURLOPT_PRIVATE, req);
	g_curl.easy_setopt(eh, CURLOPT_HEADERFUNCTION, upstream_hdr_cb);
	g_curl.easy_setopt(eh, CURLOPT_HEADERDATA, req);
	g_curl.easy_setopt(eh, CURLOPT_WRITEFUNCTION, upstream_write_cb);
	g_curl.easy_setopt(eh, CURLOPT_WRITEDATA, req);

	if (strcasecmp(req->method, "HEAD") == 0) {
		g_curl.easy_setopt(eh, CURLOPT_NOBODY, 1L);
	} else if (strcasecmp(req->method, "GET") != 0) {
		g_curl.easy_setopt(eh, CURLOPT_CUSTOMREQUEST, req->method);
	}

	pthread_mutex_lock(&req->body_lock);
	size_t body_avail = hw_buf_avail(&req->req_body);
	int body_done = req->req_body_done;
	pthread_mutex_unlock(&req->body_lock);
	if (!body_done || body_avail > 0) {
		req->has_upload = 1;
		g_curl.easy_setopt(eh, CURLOPT_UPLOAD, 1L);
		// Always preserve the client's verb when CURLOPT_UPLOAD is on (libcurl defaults to PUT).
		g_curl.easy_setopt(eh, CURLOPT_CUSTOMREQUEST, req->method);
		g_curl.easy_setopt(eh, CURLOPT_READFUNCTION, upstream_read_cb);
		g_curl.easy_setopt(eh, CURLOPT_READDATA, req);
		if (body_done) g_curl.easy_setopt(eh, CURLOPT_INFILESIZE_LARGE, (curl_off_t)body_avail);
	}

	// Build curl header list (suppress libcurl's automatic Expect: 100-continue).
	req->curl_hdrs = g_curl.slist_append(NULL, "Expect:");
	char line_stack[1024];
	for (size_t i = 0; i < req->hdr_count; i++) {
		size_t nl = req->hdrs[i].name_len;
		size_t vl = req->hdrs[i].val_len;
		size_t need = nl + 2 + vl + 1;
		char *line = need <= sizeof(line_stack) ? line_stack : malloc(need);
		if (!line) continue;
		memcpy(line, req->hdrs[i].name, nl);
		line[nl] = ':';
		line[nl + 1] = ' ';
		memcpy(line + nl + 2, req->hdrs[i].val, vl + 1);
		req->curl_hdrs = g_curl.slist_append(req->curl_hdrs, line);
		if (line != line_stack) free(line);
	}
	g_curl.easy_setopt(eh, CURLOPT_HTTPHEADER, req->curl_hdrs);

	if (g_curl.multi_add_handle(t->multi, eh) != CURLM_OK) return -1;
	return 0;
}

static int start_decide_easy(hw_thttp *t, hw_thttp_req *req) {
	req->decide_post = build_decide_json(req, &req->decide_post_len);
	if (!req->decide_post) return -1;
	CURL *eh = g_curl.easy_init();
	if (!eh) return -1;
	req->eh = eh;
	req->phase = THTTP_PHASE_DECIDE;

	char url[320];
	snprintf(url, sizeof(url), "%s/_thttp/decide", t->backend);
	g_curl.easy_setopt(eh, CURLOPT_URL, url);
	g_curl.easy_setopt(eh, CURLOPT_PROXY, "");
	g_curl.easy_setopt(eh, CURLOPT_NOPROXY, "*");
	g_curl.easy_setopt(eh, CURLOPT_PROTOCOLS_STR, "http");
	g_curl.easy_setopt(eh, CURLOPT_POST, 1L);
	g_curl.easy_setopt(eh, CURLOPT_POSTFIELDS, req->decide_post);
	g_curl.easy_setopt(eh, CURLOPT_POSTFIELDSIZE, (long)req->decide_post_len);
	g_curl.easy_setopt(eh, CURLOPT_NOSIGNAL, 1L);
	g_curl.easy_setopt(eh, CURLOPT_TIMEOUT_MS, (long)t->connect_timeout_ms);
	g_curl.easy_setopt(eh, CURLOPT_PRIVATE, req);
	g_curl.easy_setopt(eh, CURLOPT_WRITEFUNCTION, decide_write_cb);
	g_curl.easy_setopt(eh, CURLOPT_WRITEDATA, req);

	req->curl_hdrs = g_curl.slist_append(NULL, "Content-Type: application/json");
	req->curl_hdrs = g_curl.slist_append(req->curl_hdrs, "Expect:");
	if (t->proxy_secret[0]) {
		char shdr[256];
		snprintf(shdr, sizeof(shdr), "X-HolyWisp-Proxy-Secret: %s", t->proxy_secret);
		req->curl_hdrs = g_curl.slist_append(req->curl_hdrs, shdr);
	}
	g_curl.easy_setopt(eh, CURLOPT_HTTPHEADER, req->curl_hdrs);
	if (g_curl.multi_add_handle(t->multi, eh) != CURLM_OK) return -1;
	return 0;
}

static ssize_t b64_decode_local(const char *src, size_t len, uint8_t *dst, size_t cap) {
	static const uint8_t b64_tab[256] = {
	    ['A'] = 0,  ['B'] = 1,  ['C'] = 2,  ['D'] = 3,  ['E'] = 4,  ['F'] = 5,  ['G'] = 6,  ['H'] = 7,
	    ['I'] = 8,  ['J'] = 9,  ['K'] = 10, ['L'] = 11, ['M'] = 12, ['N'] = 13, ['O'] = 14, ['P'] = 15,
	    ['Q'] = 16, ['R'] = 17, ['S'] = 18, ['T'] = 19, ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23,
	    ['Y'] = 24, ['Z'] = 25, ['a'] = 26, ['b'] = 27, ['c'] = 28, ['d'] = 29, ['e'] = 30, ['f'] = 31,
	    ['g'] = 32, ['h'] = 33, ['i'] = 34, ['j'] = 35, ['k'] = 36, ['l'] = 37, ['m'] = 38, ['n'] = 39,
	    ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43, ['s'] = 44, ['t'] = 45, ['u'] = 46, ['v'] = 47,
	    ['w'] = 48, ['x'] = 49, ['y'] = 50, ['z'] = 51, ['0'] = 52, ['1'] = 53, ['2'] = 54, ['3'] = 55,
	    ['4'] = 56, ['5'] = 57, ['6'] = 58, ['7'] = 59, ['8'] = 60, ['9'] = 61, ['+'] = 62, ['/'] = 63,
	};
	size_t out = 0;
	uint32_t acc = 0;
	int bits = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
		uint32_t v = b64_tab[c];
		if (v == 0 && c != 'A') return -1;
		acc = (acc << 6) | v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (out >= cap) return -1;
			dst[out++] = (uint8_t)((acc >> bits) & 0xff);
		}
	}
	return (ssize_t)out;
}

// Parse /_thttp/decide JSON response. Returns:
//   0 : allow -> continue to upstream (req->hdrs updated if "headers" was returned)
//   1 : short-circuited or denied (response/error already posted)
//  -1 : parse/backend error
static int handle_decide_done(hw_thttp_req *req, CURLcode res, long http_code) {
	if (res != CURLE_OK || http_code != 200) {
		post_error_done(req, 502, "transparent policy backend failed", HW_CLOSE_NETWORK_ERROR);
		return 1;
	}

	// NUL-terminate decide_buf so strtol inside the JSON parser cannot read past the end (T9).
	uint8_t nul = '\0';
	if (hw_buf_append(&req->decide_buf, &nul, 1) != 0) return -1;
	const char *p = (const char *)hw_buf_head(&req->decide_buf);
	const char *end = p + hw_buf_avail(&req->decide_buf) - 1;
	p = json_skip_ws(p, end);
	if (p >= end || *p != '{') return -1;
	p++;

	int allow = 1;
	int short_circuit = 0;
	uint16_t status = 0;
	hw_buf err_msg, body_b64;
	hw_buf_init(&err_msg);
	hw_buf_init(&body_b64);
	thttp_hdr *new_hdrs = NULL;
	size_t new_hdr_count = 0;
	int has_new_hdrs = 0;

	p = json_skip_ws(p, end);
	while (p < end && *p != '}') {
		hw_buf key;
		hw_buf_init(&key);
		if (json_read_string(&p, end, &key) != 0) {
			hw_buf_free(&key);
			goto fail;
		}
		p = json_skip_ws(p, end);
		if (p >= end || *p != ':') {
			hw_buf_free(&key);
			goto fail;
		}
		p = json_skip_ws(p + 1, end);

		size_t klen = hw_buf_avail(&key);
		const char *k = (const char *)hw_buf_head(&key);
		if (klen == 5 && memcmp(k, "allow", 5) == 0) {
			if (end - p >= 4 && memcmp(p, "true", 4) == 0) {
				allow = 1;
				p += 4;
			} else if (end - p >= 5 && memcmp(p, "false", 5) == 0) {
				allow = 0;
				p += 5;
			} else {
				hw_buf_free(&key);
				goto fail;
			}
		} else if (klen == 12 && memcmp(k, "shortCircuit", 12) == 0) {
			if (end - p >= 4 && memcmp(p, "true", 4) == 0) {
				short_circuit = 1;
				p += 4;
			} else if (end - p >= 5 && memcmp(p, "false", 5) == 0) {
				short_circuit = 0;
				p += 5;
			} else {
				hw_buf_free(&key);
				goto fail;
			}
		} else if (klen == 6 && memcmp(k, "status", 6) == 0) {
			char *ep = NULL;
			long v = strtol(p, &ep, 10);
			if (ep == p || v < 100 || v > 599) {
				hw_buf_free(&key);
				goto fail;
			}
			status = (uint16_t)v;
			p = ep;
		} else if (klen == 5 && memcmp(k, "error", 5) == 0) {
			hw_buf_clear(&err_msg);
			if (json_read_string(&p, end, &err_msg) != 0) {
				hw_buf_free(&key);
				goto fail;
			}
		} else if (klen == 10 && memcmp(k, "bodyBase64", 10) == 0) {
			hw_buf_clear(&body_b64);
			if (json_read_string(&p, end, &body_b64) != 0) {
				hw_buf_free(&key);
				goto fail;
			}
		} else if (klen == 7 && memcmp(k, "headers", 7) == 0 && p < end && *p == '[') {
			has_new_hdrs = 1;
			p++;
			p = json_skip_ws(p, end);
			while (p < end && *p != ']') {
				if (*p != '[') {
					hw_buf_free(&key);
					goto fail;
				}
				p++;
				hw_buf hn, hv;
				hw_buf_init(&hn);
				hw_buf_init(&hv);
				if (json_read_string(&p, end, &hn) != 0) {
					hw_buf_free(&hn);
					hw_buf_free(&hv);
					hw_buf_free(&key);
					goto fail;
				}
				p = json_skip_ws(p, end);
				if (p >= end || *p != ',') {
					hw_buf_free(&hn);
					hw_buf_free(&hv);
					hw_buf_free(&key);
					goto fail;
				}
				p++;
				if (json_read_string(&p, end, &hv) != 0) {
					hw_buf_free(&hn);
					hw_buf_free(&hv);
					hw_buf_free(&key);
					goto fail;
				}
				p = json_skip_ws(p, end);
				if (p >= end || *p != ']') {
					hw_buf_free(&hn);
					hw_buf_free(&hv);
					hw_buf_free(&key);
					goto fail;
				}
				p++;
				if (new_hdr_count < HW_THTTP_MAX_HEADERS &&
				    hw_thttp_header_valid((const char *)hw_buf_head(&hn), hw_buf_avail(&hn),
				                          (const char *)hw_buf_head(&hv), hw_buf_avail(&hv))) {
					thttp_hdr *nh = realloc(new_hdrs, (new_hdr_count + 1) * sizeof(*nh));
					if (nh) {
						new_hdrs = nh;
						size_t nl = hw_buf_avail(&hn);
						size_t vl = hw_buf_avail(&hv);
						char *nc = malloc(nl + 1);
						char *vc = malloc(vl + 1);
						if (nc && vc) {
							memcpy(nc, hw_buf_head(&hn), nl);
							nc[nl] = '\0';
							memcpy(vc, hw_buf_head(&hv), vl);
							vc[vl] = '\0';
							new_hdrs[new_hdr_count].name = nc;
							new_hdrs[new_hdr_count].name_len = nl;
							new_hdrs[new_hdr_count].val = vc;
							new_hdrs[new_hdr_count].val_len = vl;
							new_hdr_count++;
						} else {
							free(nc);
							free(vc);
						}
					}
				}
				hw_buf_free(&hn);
				hw_buf_free(&hv);
				p = json_skip_ws(p, end);
				if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
			}
			if (p >= end || *p != ']') {
				hw_buf_free(&key);
				goto fail;
			}
			p++;
		} else {
			if (json_skip_val(&p, end) != 0) {
				hw_buf_free(&key);
				goto fail;
			}
		}
		hw_buf_free(&key);
		p = json_skip_ws(p, end);
		if (p < end && *p == ',') p = json_skip_ws(p + 1, end);
	}

	if (!allow) {
		char em[256] = "blocked by transparent request policy";
		if (hw_buf_avail(&err_msg) > 0) {
			size_t n = hw_buf_avail(&err_msg);
			if (n >= sizeof(em)) n = sizeof(em) - 1;
			memcpy(em, hw_buf_head(&err_msg), n);
			em[n] = '\0';
		}
		post_error_done(req, status ? status : 403, em, HW_CLOSE_BLOCKED);
		hdrs_free(new_hdrs, new_hdr_count, NULL);
		hw_buf_free(&err_msg);
		hw_buf_free(&body_b64);
		return 1;
	}

	if (short_circuit) {
		hw_thttp_header hdrs[HW_THTTP_MAX_HEADERS];
		size_t n = new_hdr_count > HW_THTTP_MAX_HEADERS ? HW_THTTP_MAX_HEADERS : new_hdr_count;
		for (size_t i = 0; i < n; i++) {
			hdrs[i].name = new_hdrs[i].name;
			hdrs[i].name_len = new_hdrs[i].name_len;
			hdrs[i].val = new_hdrs[i].val;
			hdrs[i].val_len = new_hdrs[i].val_len;
		}
		uint8_t *raw = NULL;
		size_t raw_len = 0;
		if (hw_buf_avail(&body_b64) > 0) {
			size_t b64_len = hw_buf_avail(&body_b64);
			raw = malloc(b64_len + 4);
			if (raw) {
				// Fast path: strict RFC 4648 SIMD decode (AVX-512VBMI/AVX2/NEON); fall back for whitespace/unpadded.
				if (hw_base64_decode((const char *)hw_buf_head(&body_b64), b64_len, raw, b64_len + 4, &raw_len) != 0) {
					ssize_t d = b64_decode_local((const char *)hw_buf_head(&body_b64), b64_len, raw, b64_len + 4);
					raw_len = d > 0 ? (size_t)d : 0;
				}
			}
		}
		hw_buf out;
		hw_buf_init(&out);
		hw_thttp_append_resp_head(&out, raw_len == 0 ? HW_THTTP_RESP_END_STREAM : 0, status ? status : 200, "local",
		                          hdrs, n);
		if (raw_len > 0) hw_thttp_append_frame(&out, HW_THTTP_RESP_BODY, raw, raw_len);
		hw_thttp_append_frame(&out, HW_THTTP_RESP_END, NULL, 0);
		post_msg_take(req, out.data, hw_buf_avail(&out), 1, HW_CLOSE_VOLUNTARY);
		free(raw);
		hdrs_free(new_hdrs, new_hdr_count, NULL);
		hw_buf_free(&err_msg);
		hw_buf_free(&body_b64);
		return 1;
	}

	if (has_new_hdrs) {
		// Filter hop-by-hop / framing / spoofable headers from hook-rewritten upstream headers (T9).
		size_t kept = 0;
		for (size_t i = 0; i < new_hdr_count; i++) {
			if (hw_thttp_header_stripped(new_hdrs[i].name, new_hdrs[i].name_len)) {
				free(new_hdrs[i].name);
				free(new_hdrs[i].val);
				continue;
			}
			new_hdrs[kept++] = new_hdrs[i];
		}
		hdrs_free(req->hdrs, req->hdr_count, req->hdr_blob);
		req->hdrs = new_hdrs;
		req->hdr_count = kept;
		req->hdr_blob = NULL;
		// Always preserve the verified X-Real-IP and X-Forwarded-For headers even when the hook rewrites headers.
		if (req->client_ip[0]) {
			static const char *const ip_hdrs[2] = {"X-Real-IP", "X-Forwarded-For"};
			static const size_t ip_hlens[2] = {9, 15};
			size_t ip_len = strlen(req->client_ip);
			for (int k = 0; k < 2 && req->hdr_count < HW_THTTP_MAX_HEADERS; k++) {
				int found = 0;
				for (size_t i = 0; i < req->hdr_count; i++) {
					if (req->hdrs[i].name_len == ip_hlens[k] && strcasecmp(req->hdrs[i].name, ip_hdrs[k]) == 0) {
						found = 1;
						break;
					}
				}
				if (!found) {
					thttp_hdr *nh = realloc(req->hdrs, (req->hdr_count + 1) * sizeof(*nh));
					if (nh) {
						req->hdrs = nh;
						char *nc = malloc(ip_hlens[k] + 1);
						char *vc = malloc(ip_len + 1);
						if (nc && vc) {
							memcpy(nc, ip_hdrs[k], ip_hlens[k] + 1);
							memcpy(vc, req->client_ip, ip_len + 1);
							req->hdrs[req->hdr_count].name = nc;
							req->hdrs[req->hdr_count].name_len = ip_hlens[k];
							req->hdrs[req->hdr_count].val = vc;
							req->hdrs[req->hdr_count].val_len = ip_len;
							req->hdr_count++;
						} else {
							free(nc);
							free(vc);
						}
					}
				}
			}
		}
	}
	hw_buf_free(&err_msg);
	hw_buf_free(&body_b64);
	return 0;

fail:
	hdrs_free(new_hdrs, new_hdr_count, NULL);
	hw_buf_free(&err_msg);
	hw_buf_free(&body_b64);
	return -1;
}

static void active_remove(hw_thttp *t, hw_thttp_req *req) {
	hw_thttp_req **pp = &t->active;
	while (*pp) {
		if (*pp == req) {
			*pp = req->next;
			req->next = NULL;
			t->active_count--;
			return;
		}
		pp = &(*pp)->next;
	}
}

static void *thttp_thread_loop(hw_thttp *t) {
	for (;;) {
		// 1. Drain newly submitted requests.
		pthread_mutex_lock(&t->lock);
		int stopping = t->stop;
		hw_thttp_req *batch = t->pending;
		t->pending = t->pending_tail = NULL;
		pthread_mutex_unlock(&t->lock);

		while (batch) {
			hw_thttp_req *req = batch;
			batch = req->next;
			req->next = NULL;
			if (stopping || atomic_load_explicit(&req->cancelled, memory_order_relaxed)) {
				post_msg_take(req, NULL, 0, 1, HW_CLOSE_VOLUNTARY);
				continue;
			}
			int rc = t->backend[0] ? start_decide_easy(t, req) : start_upstream_easy(t, req);
			if (rc != 0) {
				post_error_done(req, 502, "failed to start transparent request", HW_CLOSE_NETWORK_ERROR);
				continue;
			}
			req->next = t->active;
			t->active = req;
			t->active_count++;
		}

		if (stopping) {
			while (t->active) {
				hw_thttp_req *req = t->active;
				t->active = req->next;
				req->next = NULL;
				t->active_count--;
				if (req->eh) {
					g_curl.multi_remove_handle(t->multi, req->eh);
					g_curl.easy_cleanup(req->eh);
					req->eh = NULL;
				}
				post_msg_take(req, NULL, 0, 1, HW_CLOSE_VOLUNTARY);
			}
			return NULL;
		}

		// 2. Check cancelled or unpaused active requests.
		hw_thttp_req *prev = NULL;
		hw_thttp_req *cur = t->active;
		while (cur) {
			hw_thttp_req *next = cur->next;
			if (atomic_load_explicit(&cur->cancelled, memory_order_relaxed)) {
				if (prev) {
					prev->next = next;
				} else {
					t->active = next;
				}
				cur->next = NULL;
				t->active_count--;
				if (cur->eh) {
					g_curl.multi_remove_handle(t->multi, cur->eh);
					g_curl.easy_cleanup(cur->eh);
					cur->eh = NULL;
				}
				post_msg_take(cur, NULL, 0, 1, HW_CLOSE_VOLUNTARY);
				cur = next;
				continue;
			}
			if (cur->phase == THTTP_PHASE_UPSTREAM && cur->has_upload && cur->eh) {
				pthread_mutex_lock(&cur->body_lock);
				int unpause = cur->read_paused && (hw_buf_avail(&cur->req_body) > 0 || cur->req_body_done);
				if (unpause) cur->read_paused = 0;
				pthread_mutex_unlock(&cur->body_lock);
				if (unpause) g_curl.easy_pause(cur->eh, CURLPAUSE_SEND_CONT);
			}
			if (cur->phase == THTTP_PHASE_UPSTREAM && cur->write_paused && cur->eh &&
			    !atomic_load_explicit(&cur->resp_paused, memory_order_relaxed) &&
			    atomic_load_explicit(&cur->resp_inflight, memory_order_relaxed) < THTTP_RESP_WINDOW / 2) {
				cur->write_paused = 0;
				g_curl.easy_pause(cur->eh, CURLPAUSE_RECV_CONT);
			}
			prev = cur;
			cur = next;
		}

		// 3. Drive libcurl multi.
		int running = 0;
		g_curl.multi_perform(t->multi, &running);

		int msgs = 0;
		CURLMsg *msg;
		while ((msg = g_curl.multi_info_read(t->multi, &msgs)) != NULL) {
			if (msg->msg != CURLMSG_DONE) continue;
			CURL *eh = msg->easy_handle;
			CURLcode res = msg->data.result;
			hw_thttp_req *req = NULL;
			g_curl.easy_getinfo(eh, CURLINFO_PRIVATE, &req);
			g_curl.multi_remove_handle(t->multi, eh);
			if (!req) {
				g_curl.easy_cleanup(eh);
				continue;
			}
			if (req->phase == THTTP_PHASE_DECIDE) {
				long http_code = 0;
				g_curl.easy_getinfo(eh, CURLINFO_RESPONSE_CODE, &http_code);
				g_curl.easy_cleanup(eh);
				req->eh = NULL;
				if (req->curl_hdrs) {
					g_curl.slist_free_all(req->curl_hdrs);
					req->curl_hdrs = NULL;
				}
				// Remove from t->active before handle_decide_done may post done=1 and free req.
				active_remove(t, req);
				int dr = handle_decide_done(req, res, http_code);
				if (dr == 0) {
					if (start_upstream_easy(t, req) != 0) {
						post_error_done(req, 502, "failed to start upstream transfer", HW_CLOSE_NETWORK_ERROR);
					} else {
						req->next = t->active;
						t->active = req;
						t->active_count++;
					}
				} else if (dr < 0) {
					post_error_done(req, 502, "invalid policy backend response", HW_CLOSE_NETWORK_ERROR);
				}
				continue;
			}

			// THTTP_PHASE_UPSTREAM completed.
			active_remove(t, req);
			int was_cancelled = atomic_load_explicit(&req->cancelled, memory_order_relaxed);
			if (was_cancelled) {
				g_curl.easy_cleanup(eh);
				req->eh = NULL;
				post_msg_take(req, NULL, 0, 1, HW_CLOSE_VOLUNTARY);
			} else if (res == CURLE_OK) {
				flush_resp_head(req, 1);
				g_curl.easy_cleanup(eh);
				req->eh = NULL;
				post_frame_msg(req, HW_THTTP_RESP_END, NULL, 0, 1, HW_CLOSE_VOLUNTARY);
			} else {
				char why[CURL_ERROR_SIZE];
				snprintf(why, sizeof(why), "%s", req->errbuf[0] ? req->errbuf : g_curl.easy_strerror(res));
				g_curl.easy_cleanup(eh);
				req->eh = NULL;
				post_error_done(req, 502, why, HW_CLOSE_NETWORK_ERROR);
			}
		}

		// 4. Wait until socket activity, timer, or curl_multi_wakeup().
		int numfds = 0;
		g_curl.multi_poll(t->multi, NULL, 0, 100, &numfds);
	}
}

#else // !HW_HAVE_CURL

static void *thttp_thread_loop(hw_thttp *t) {
	for (;;) {
		pthread_mutex_lock(&t->lock);
		while (!t->pending && !t->stop) pthread_cond_wait(&t->cond, &t->lock);
		int stopping = t->stop;
		hw_thttp_req *batch = t->pending;
		t->pending = t->pending_tail = NULL;
		pthread_mutex_unlock(&t->lock);
		while (batch) {
			hw_thttp_req *req = batch;
			batch = req->next;
			req->next = NULL;
			post_error_done(req, 501, "transparent HTTP engine built without libcurl", HW_CLOSE_NETWORK_ERROR);
		}
		if (stopping) return NULL;
	}
}

#endif

static void *thttp_main(void *arg) {
	void *stack = hw_sys_thread_begin("hw-thttp");
	void *r = thttp_thread_loop(arg);
	hw_sys_thread_end(stack);
	return r;
}

int thttp_has_h3(void) {
#ifdef HW_HAVE_CURL
	return curl_load() == 0;
#else
	return 0;
#endif
}

hw_thttp *thttp_new(const hw_server_config *cfg) {
#ifdef HW_HAVE_CURL
	if (curl_load() != 0) return NULL;
#endif
	hw_thttp *t = calloc(1, sizeof(*t));
	if (!t) return NULL;
	pthread_mutex_init(&t->lock, NULL);
	pthread_cond_init(&t->cond, NULL);
	snprintf(t->backend, sizeof(t->backend), "%s", cfg->transparent_backend);
	if (cfg->transparent_ad_origin[0] && strcasecmp(cfg->transparent_ad_origin, "off") != 0 &&
	    strcasecmp(cfg->transparent_ad_origin, "none") != 0) {
		snprintf(t->ad_origin, sizeof(t->ad_origin), "%s", cfg->transparent_ad_origin);
		size_t alen = strlen(t->ad_origin);
		while (alen > 0 && t->ad_origin[alen - 1] == '/') t->ad_origin[--alen] = '\0';
	}
	snprintf(t->proxy_secret, sizeof(t->proxy_secret), "%s", cfg->trusted_proxy_secret);
	t->insecure = cfg->transparent_insecure;
	t->allow_udp = cfg->allow_udp;
	t->timeout_ms = cfg->transparent_timeout_ms > 0 ? cfg->transparent_timeout_ms : 30000;
	t->connect_timeout_ms = cfg->connect_timeout_ms > 0 ? cfg->connect_timeout_ms : 15000;
#ifdef HW_HAVE_CURL
	t->multi = g_curl.multi_init();
	t->share = g_curl.share_init();
	if (!t->multi || !t->share) {
		thttp_free(t);
		return NULL;
	}
	g_curl.multi_setopt(t->multi, CURLMOPT_PIPELINING, CURLPIPE_MULTIPLEX);
	g_curl.multi_setopt(t->multi, CURLMOPT_MAX_HOST_CONNECTIONS, 16L);
	g_curl.multi_setopt(t->multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, (long)THTTP_MAX_CONCURRENT);
	g_curl.share_setopt(t->share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
	g_curl.share_setopt(t->share, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
#endif
	if (pthread_create(&t->thread, NULL, thttp_main, t) != 0) {
		thttp_free(t);
		return NULL;
	}
	t->started = 1;
	return t;
}

void thttp_free(hw_thttp *t) {
	if (!t) return;
	pthread_mutex_lock(&t->lock);
	t->stop = 1;
	pthread_cond_broadcast(&t->cond);
	pthread_mutex_unlock(&t->lock);
#ifdef HW_HAVE_CURL
	if (t->multi) g_curl.multi_wakeup(t->multi);
#endif
	if (t->started) pthread_join(t->thread, NULL);
	hw_thttp_req *req = t->all;
	while (req) {
		hw_thttp_req *next = req->all_next;
		req_free_engine(req);
		req = next;
	}
#ifdef HW_HAVE_CURL
	if (t->multi) g_curl.multi_cleanup(t->multi);
	if (t->share) g_curl.share_cleanup(t->share);
#endif
	pthread_cond_destroy(&t->cond);
	pthread_mutex_destroy(&t->lock);
	free(t);
}

static void thttp_wake(hw_thttp *t) {
#ifdef HW_HAVE_CURL
	if (t->multi) g_curl.multi_wakeup(t->multi);
#else
	pthread_mutex_lock(&t->lock);
	pthread_cond_signal(&t->cond);
	pthread_mutex_unlock(&t->lock);
#endif
}

hw_thttp_req *thttp_submit(hw_thttp *t, hw_loop *loop, const char *host, uint16_t port, const char *resolved_ip,
                           const char *client_ip, const hw_thttp_req_head *head, hw_thttp_data_cb on_data,
                           hw_thttp_done_cb on_done, void *ud) {
	if (!t || !head) return NULL;
	hw_thttp_req *req = calloc(1, sizeof(*req));
	if (!req) return NULL;
	pthread_mutex_init(&req->body_lock, NULL);
	hw_buf_init(&req->req_body);
	hw_buf_init(&req->resp_hdr_buf);
	hw_buf_init(&req->decide_buf);

	req->eng = t;
	req->loop = loop;
	req->on_data = on_data;
	req->on_done = on_done;
	req->ud = ud;
	req->https = (head->flags & HW_THTTP_REQ_HTTPS) != 0;
	req->port = port;
	req->req_body_done = (head->flags & HW_THTTP_REQ_END_STREAM) != 0;
	snprintf(req->host, sizeof(req->host), "%s", host);
	snprintf(req->resolved_ip, sizeof(req->resolved_ip), "%s", resolved_ip ? resolved_ip : "");
	snprintf(req->client_ip, sizeof(req->client_ip), "%s", client_ip ? client_ip : "");
	size_t client_ip_len = strlen(req->client_ip);
	size_t mlen = head->method_len < sizeof(req->method) - 1 ? head->method_len : sizeof(req->method) - 1;
	memcpy(req->method, head->method, mlen);
	req->method[mlen] = '\0';

	req->path = malloc(head->path_len + 1);
	if (!req->path) {
		req_free_engine(req);
		return NULL;
	}
	memcpy(req->path, head->path, head->path_len);
	req->path[head->path_len] = '\0';

	// Copy sanitized client headers + stamp verified X-Real-IP, X-Forwarded-For, X-Forwarded-Proto,
	// and spoof Origin/Referer to transparent_ad_origin (default https://fracit.al) for ad-network domains.
	// Pack all header names and values into one contiguous req->hdr_blob allocation.
	int spoof_ad = t->ad_origin[0] && hw_reviq_is_ad_domain(req->host, strlen(req->host));
	size_t cap = head->header_count + (spoof_ad ? 5 : 3);
	req->hdrs = malloc(cap * sizeof(*req->hdrs));
	if (!req->hdrs) {
		req_free_engine(req);
		return NULL;
	}
	int has_xfp = 0;
	size_t blob_len = 0;
	for (size_t i = 0; i < head->header_count; i++) {
		size_t nl = head->headers[i].name_len;
		if (hw_thttp_header_stripped(head->headers[i].name, nl)) continue;
		if (spoof_ad && ((nl == 6 && ((unsigned char)head->headers[i].name[0] | 0x20u) == 'o' &&
		                  strncasecmp(head->headers[i].name, "Origin", 6) == 0) ||
		                 (nl == 7 && ((unsigned char)head->headers[i].name[0] | 0x20u) == 'r' &&
		                  strncasecmp(head->headers[i].name, "Referer", 7) == 0))) {
			continue;
		}
		if (nl == 17 && ((unsigned char)head->headers[i].name[0] | 0x20u) == 'x' &&
		    strncasecmp(head->headers[i].name, "X-Forwarded-Proto", 17) == 0) {
			has_xfp = 1;
		}
		blob_len += nl + 1 + head->headers[i].val_len + 1;
	}
	size_t ad_origin_len = 0;
	if (spoof_ad) {
		ad_origin_len = strlen(t->ad_origin);
		blob_len += (6 + 1 + ad_origin_len + 1) + (7 + 1 + ad_origin_len + 1 + 1);
	}
	if (client_ip_len > 0) blob_len += (9 + 1 + client_ip_len + 1) + (15 + 1 + client_ip_len + 1);
	if (!has_xfp) blob_len += 17 + 1 + (req->https ? 5 : 4) + 1;

	req->hdr_blob = malloc(blob_len);
	if (!req->hdr_blob) {
		req_free_engine(req);
		return NULL;
	}
	char *bp = req->hdr_blob;
	for (size_t i = 0; i < head->header_count; i++) {
		size_t nl = head->headers[i].name_len;
		size_t vl = head->headers[i].val_len;
		if (hw_thttp_header_stripped(head->headers[i].name, nl)) continue;
		if (spoof_ad && ((nl == 6 && ((unsigned char)head->headers[i].name[0] | 0x20u) == 'o' &&
		                  strncasecmp(head->headers[i].name, "Origin", 6) == 0) ||
		                 (nl == 7 && ((unsigned char)head->headers[i].name[0] | 0x20u) == 'r' &&
		                  strncasecmp(head->headers[i].name, "Referer", 7) == 0))) {
			continue;
		}
		char *nc = bp;
		memcpy(bp, head->headers[i].name, nl);
		bp[nl] = '\0';
		bp += nl + 1;
		char *vc = bp;
		if (vl > 0) memcpy(bp, head->headers[i].val, vl);
		bp[vl] = '\0';
		bp += vl + 1;
		req->hdrs[req->hdr_count].name = nc;
		req->hdrs[req->hdr_count].name_len = nl;
		req->hdrs[req->hdr_count].val = vc;
		req->hdrs[req->hdr_count].val_len = vl;
		req->hdr_count++;
	}
	if (spoof_ad) {
		char *nc = bp;
		memcpy(bp, "Origin", 7);
		bp += 7;
		char *vc = bp;
		memcpy(bp, t->ad_origin, ad_origin_len + 1);
		bp += ad_origin_len + 1;
		req->hdrs[req->hdr_count].name = nc;
		req->hdrs[req->hdr_count].name_len = 6;
		req->hdrs[req->hdr_count].val = vc;
		req->hdrs[req->hdr_count].val_len = ad_origin_len;
		req->hdr_count++;

		nc = bp;
		memcpy(bp, "Referer", 8);
		bp += 8;
		vc = bp;
		memcpy(bp, t->ad_origin, ad_origin_len);
		bp[ad_origin_len] = '/';
		bp[ad_origin_len + 1] = '\0';
		bp += ad_origin_len + 2;
		req->hdrs[req->hdr_count].name = nc;
		req->hdrs[req->hdr_count].name_len = 7;
		req->hdrs[req->hdr_count].val = vc;
		req->hdrs[req->hdr_count].val_len = ad_origin_len + 1;
		req->hdr_count++;
	}
	if (client_ip_len > 0) {
		static const char *const ip_hdrs[2] = {"X-Real-IP", "X-Forwarded-For"};
		static const size_t ip_hlens[2] = {9, 15};
		for (int k = 0; k < 2; k++) {
			char *nc = bp;
			memcpy(bp, ip_hdrs[k], ip_hlens[k] + 1);
			bp += ip_hlens[k] + 1;
			char *vc = bp;
			memcpy(bp, req->client_ip, client_ip_len + 1);
			bp += client_ip_len + 1;
			req->hdrs[req->hdr_count].name = nc;
			req->hdrs[req->hdr_count].name_len = ip_hlens[k];
			req->hdrs[req->hdr_count].val = vc;
			req->hdrs[req->hdr_count].val_len = client_ip_len;
			req->hdr_count++;
		}
	}
	if (!has_xfp) {
		const char *proto = req->https ? "https" : "http";
		size_t plen = req->https ? 5 : 4;
		char *nc = bp;
		memcpy(bp, "X-Forwarded-Proto", 18);
		bp += 18;
		char *vc = bp;
		memcpy(bp, proto, plen + 1);
		bp += plen + 1;
		req->hdrs[req->hdr_count].name = nc;
		req->hdrs[req->hdr_count].name_len = 17;
		req->hdrs[req->hdr_count].val = vc;
		req->hdrs[req->hdr_count].val_len = plen;
		req->hdr_count++;
	}

	pthread_mutex_lock(&t->lock);
	if (t->in_flight >= THTTP_MAX_CONCURRENT) {
		pthread_mutex_unlock(&t->lock);
		req_free_engine(req);
		return NULL;
	}
	// Enforce per-client-IP share so one client cannot exhaust all 256 transfer slots (T5).
	if (req->client_ip[0]) {
		int ip_count = 0;
		for (hw_thttp_req *it = t->all; it; it = it->all_next) {
			if (strcmp(it->client_ip, req->client_ip) == 0 && ++ip_count >= THTTP_MAX_PER_IP) {
				pthread_mutex_unlock(&t->lock);
				req_free_engine(req);
				return NULL;
			}
		}
	}
	t->in_flight++;
	req->all_next = t->all;
	if (t->all) t->all->all_prev = req;
	t->all = req;
	if (t->pending_tail) {
		t->pending_tail->next = req;
		t->pending_tail = req;
	} else {
		t->pending = t->pending_tail = req;
	}
	pthread_mutex_unlock(&t->lock);
	thttp_wake(t);
	return req;
}

int thttp_push_body(hw_thttp_req *req, const uint8_t *data, size_t len) {
	if (!req || len == 0) return 0;
	pthread_mutex_lock(&req->body_lock);
	if (hw_buf_avail(&req->req_body) + len > THTTP_REQ_BODY_MAX) {
		pthread_mutex_unlock(&req->body_lock);
		return -1;
	}
	int rc = hw_buf_append(&req->req_body, data, len);
	int wake = req->read_paused;
	pthread_mutex_unlock(&req->body_lock);
	if (wake) thttp_wake(req->eng);
	return rc;
}

void thttp_end_body(hw_thttp_req *req) {
	if (!req) return;
	pthread_mutex_lock(&req->body_lock);
	req->req_body_done = 1;
	int wake = req->read_paused;
	pthread_mutex_unlock(&req->body_lock);
	if (wake) thttp_wake(req->eng);
}

void thttp_set_paused(hw_thttp_req *req, int paused) {
	if (!req) return;
	int prev = atomic_exchange_explicit(&req->resp_paused, paused ? 1 : 0, memory_order_relaxed);
	if (prev && !paused) thttp_wake(req->eng);
}

void thttp_cancel(hw_thttp_req *req) {
	if (!req) return;
	req->loop_cancelled = 1;
	atomic_store_explicit(&req->cancelled, 1, memory_order_relaxed);
	thttp_wake(req->eng);
}
