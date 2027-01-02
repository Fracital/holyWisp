/*
 * server/dev_hmr.h implementation: pure-C11 multi-project full-site live-reload & HMR helper.
 */
#include "dev_hmr.h"

#include "holywisp/hw.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Compact zero-dependency browser HMR client embedded directly in C.
// Hot-swaps <link rel="stylesheet"> on CSS updates, dispatches custom events on module
// invalidation (falling back to reload if unhandled), and reloads cleanly on full/Next.js/CI updates.
static const char DEV_HMR_JS[] =
    "(function(){\n"
    "  var s=document.currentScript,site=(s&&s.getAttribute('data-site'))||'default',gen=0;\n"
    "  function reloadCss(){\n"
    "    var links=document.querySelectorAll('link[rel=\"stylesheet\"]');\n"
    "    for(var i=0;i<links.length;i++){\n"
    "      var u=new URL(links[i].href,location.href);\n"
    "      u.searchParams.set('__hmr',String(Date.now()));\n"
    "      links[i].href=u.toString();\n"
    "    }\n"
    "  }\n"
    "  function connect(){\n"
    "    var es=new EventSource('/__holywisp_hmr?site='+encodeURIComponent(site)+'&since='+gen);\n"
    "    es.onmessage=function(ev){\n"
    "      try{\n"
    "        var m=JSON.parse(ev.data);\n"
    "        if(m.gen&&m.gen>gen){\n"
    "          gen=m.gen;\n"
    "          if(m.kind==='css'){reloadCss();}\n"
    "          else if(m.kind==='module'){\n"
    "            var ce=new CustomEvent('holywisp:hmr',{detail:m,cancelable:true});\n"
    "            if(window.dispatchEvent(ce)){location.reload();}\n"
    "          }else{location.reload();}\n"
    "        }\n"
    "      }catch(_){}\n"
    "    };\n"
    "    es.onerror=function(){es.close();setTimeout(connect,1000);};\n"
    "  }\n"
    "  connect();\n"
    "})();\n";

hw_dev_hmr *hw_dev_hmr_new(void) {
	hw_dev_hmr *h = calloc(1, sizeof(*h));
	if (!h) return NULL;
	pthread_mutex_init(&h->mu, NULL);
	pthread_cond_init(&h->cv, NULL);
	return h;
}

void hw_dev_hmr_free(hw_dev_hmr *h) {
	if (!h) return;
	atomic_store_explicit(&h->stopping, 1, memory_order_release);
	pthread_mutex_lock(&h->mu);
	pthread_cond_broadcast(&h->cv);
	pthread_mutex_unlock(&h->mu);
	pthread_cond_destroy(&h->cv);
	pthread_mutex_destroy(&h->mu);
	free(h);
}

static const uint8_t HMR_LOWER[256] = {
    0,   1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,  15,  16,  17,  18,  19,  20,  21,
    22,  23,  24,  25,  26,  27,  28,  29,  30,  31,  32,  33,  34,  35,  36,  37,  38,  39,  40,  41,  42,  43,
    44,  45,  46,  47,  48,  49,  50,  51,  52,  53,  54,  55,  56,  57,  58,  59,  60,  61,  62,  63,  64,  'a',
    'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w',
    'x', 'y', 'z', 91,  92,  93,  94,  95,  96,  97,  98,  99,  100, 101, 102, 103, 104, 105, 106, 107, 108, 109,
    110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131,
    132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 149, 150, 151, 152, 153,
    154, 155, 156, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175,
    176, 177, 178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195, 196, 197,
    198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218, 219,
    220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241,
    242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255};

// 1 for printable ASCII bytes that need no JSON escaping (0x20..0x7e excluding '"' and '\\').
static const uint8_t HMR_JSON_SAFE[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0};

// 1 for ASCII bytes permitted in data-site attribute: [A-Za-z0-9._-].
static const uint8_t HMR_SITE_SAFE[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0,
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1,
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};

static inline void hmr_copy_cstr(char *dst, size_t cap, const char *src, size_t slen) {
	if (cap == 0) return;
	if (slen >= cap) slen = cap - 1;
	if (slen > 0) memcpy(dst, src, slen);
	dst[slen] = '\0';
}

static inline size_t hmr_fmt_u64(uint64_t v, char out[24]) {
	char tmp[24];
	size_t n = 0;
	if (v == 0) {
		out[0] = '0';
		return 1;
	}
	while (v > 0) {
		tmp[n++] = (char)('0' + (v % 10));
		v /= 10;
	}
	for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
	return n;
}

static uint64_t hmr_publish(hw_dev_hmr *h, const char *site_name, const char *kind, const char *target_path,
                            const char *build_id) {
	if (!h || !site_name || !*site_name) return 0;
	const char *k = (kind && *kind) ? kind : "full";
	const char *tp = target_path ? target_path : "";
	const char *bid = build_id ? build_id : "";
	size_t slen = strlen(site_name);
	size_t klen = strlen(k);
	size_t tplen = tp[0] ? strlen(tp) : 0;
	size_t bidlen = bid[0] ? strlen(bid) : 0;
	char s0 = site_name[0];

	hw_dev_hmr_listener snapshot[HW_DEV_HMR_MAX_LISTENERS];
	int nlisteners = 0;

	pthread_mutex_lock(&h->mu);
	hw_dev_site_rev *slot = NULL;
	for (int i = 0; i < h->count; i++) {
		if (h->sites[i].site[0] == s0 && memcmp(h->sites[i].site, site_name, slen + 1) == 0) {
			slot = &h->sites[i];
			break;
		}
	}
	if (!slot && h->count < HW_DEV_HMR_MAX_SITES) {
		slot = &h->sites[h->count++];
		memset(slot, 0, sizeof(*slot));
		hmr_copy_cstr(slot->site, sizeof(slot->site), site_name, slen);
	}
	uint64_t gen = 0;
	if (slot) {
		gen = ++slot->gen;
		hmr_copy_cstr(slot->kind, sizeof(slot->kind), k, klen);
		hmr_copy_cstr(slot->target_path, sizeof(slot->target_path), tp, tplen);
		hmr_copy_cstr(slot->build_id, sizeof(slot->build_id), bid, bidlen);
		slot->updated_ms = hw_now_ms();
	}
	nlisteners = h->listener_count;
	if (nlisteners > HW_DEV_HMR_MAX_LISTENERS) nlisteners = HW_DEV_HMR_MAX_LISTENERS;
	if (nlisteners > 0) memcpy(snapshot, h->listeners, (size_t)nlisteners * sizeof(snapshot[0]));
	pthread_cond_broadcast(&h->cv);
	pthread_mutex_unlock(&h->mu);

	if (gen > 0) {
		for (int i = 0; i < nlisteners; i++) {
			if (snapshot[i].cb) snapshot[i].cb(site_name, k, tp, bid, gen, snapshot[i].ud);
		}
	}
	return gen;
}

uint64_t hw_dev_hmr_bump(hw_dev_hmr *h, const char *site_name, const char *kind) {
	return hmr_publish(h, site_name, kind, NULL, NULL);
}

uint64_t hw_hmr_broadcast_reload(hw_dev_hmr *h, const char *site_name, const char *kind, const char *build_id) {
	return hmr_publish(h, site_name, (kind && *kind) ? kind : "full", NULL, build_id);
}

uint64_t hw_hmr_invalidate_module(hw_dev_hmr *h, const char *site_name, const char *module_path) {
	return hmr_publish(h, site_name, "module", module_path, NULL);
}

int hw_dev_hmr_subscribe(hw_dev_hmr *h, hw_hmr_listener_cb cb, void *ud) {
	if (!h || !cb) return -1;
	pthread_mutex_lock(&h->mu);
	if (h->listener_count >= HW_DEV_HMR_MAX_LISTENERS) {
		pthread_mutex_unlock(&h->mu);
		return -1;
	}
	h->listeners[h->listener_count].cb = cb;
	h->listeners[h->listener_count].ud = ud;
	h->listener_count++;
	pthread_mutex_unlock(&h->mu);
	return 0;
}

void hw_dev_hmr_unsubscribe(hw_dev_hmr *h, hw_hmr_listener_cb cb, void *ud) {
	if (!h || !cb) return;
	pthread_mutex_lock(&h->mu);
	for (int i = 0; i < h->listener_count; i++) {
		if (h->listeners[i].cb == cb && h->listeners[i].ud == ud) {
			for (int j = i + 1; j < h->listener_count; j++) {
				h->listeners[j - 1] = h->listeners[j];
			}
			h->listener_count--;
			break;
		}
	}
	pthread_mutex_unlock(&h->mu);
}

uint64_t hw_dev_hmr_gen(hw_dev_hmr *h, const char *site_name, char kind_out[16]) {
	if (kind_out) kind_out[0] = '\0';
	if (!h || !site_name || !*site_name) return 0;
	size_t slen = strlen(site_name);
	char s0 = site_name[0];
	pthread_mutex_lock(&h->mu);
	uint64_t gen = 0;
	for (int i = 0; i < h->count; i++) {
		if (h->sites[i].site[0] == s0 && memcmp(h->sites[i].site, site_name, slen + 1) == 0) {
			gen = h->sites[i].gen;
			if (kind_out) hmr_copy_cstr(kind_out, 16, h->sites[i].kind, strlen(h->sites[i].kind));
			break;
		}
	}
	pthread_mutex_unlock(&h->mu);
	return gen;
}

static size_t json_escape(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return 0;
	if (!src || !*src) {
		dst[0] = '\0';
		return 0;
	}
	size_t o = 0;
	size_t limit = cap - 1;
	const unsigned char *p = (const unsigned char *)src;
	while (*p && o < limit) {
		const unsigned char *run = p;
		while (*p && HMR_JSON_SAFE[*p]) p++;
		size_t rlen = (size_t)(p - run);
		if (rlen > 0) {
			if (rlen > limit - o) rlen = limit - o;
			memcpy(dst + o, run, rlen);
			o += rlen;
			if (o >= limit) break;
		}
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			if (o + 2 > limit) break;
			dst[o++] = '\\';
			dst[o++] = (char)c;
		}
	}
	dst[o] = '\0';
	return o;
}

size_t hw_dev_hmr_format_event(hw_dev_hmr *h, const char *site_name, char *buf, size_t cap) {
	if (!buf || cap == 0) return 0;
	buf[0] = '\0';
	if (!h || !site_name || !*site_name) return 0;

	uint64_t gen = 0;
	char kind_raw[16];
	char mod_raw[256];
	char bid_raw[64];
	kind_raw[0] = '\0';
	mod_raw[0] = '\0';
	bid_raw[0] = '\0';

	size_t slen = strlen(site_name);
	char s0 = site_name[0];
	pthread_mutex_lock(&h->mu);
	for (int i = 0; i < h->count; i++) {
		const hw_dev_site_rev *s = &h->sites[i];
		if (s->site[0] == s0 && memcmp(s->site, site_name, slen + 1) == 0) {
			gen = s->gen;
			hmr_copy_cstr(kind_raw, sizeof(kind_raw), s->kind, strlen(s->kind));
			hmr_copy_cstr(mod_raw, sizeof(mod_raw), s->target_path, s->target_path[0] ? strlen(s->target_path) : 0);
			hmr_copy_cstr(bid_raw, sizeof(bid_raw), s->build_id, s->build_id[0] ? strlen(s->build_id) : 0);
			break;
		}
	}
	pthread_mutex_unlock(&h->mu);

	char ekind[32], emod[512], ebid[128], gbuf[24];
	size_t klen = json_escape(kind_raw[0] ? kind_raw : "full", ekind, sizeof(ekind));
	size_t mlen = mod_raw[0] ? json_escape(mod_raw, emod, sizeof(emod)) : 0;
	size_t blen = bid_raw[0] ? json_escape(bid_raw, ebid, sizeof(ebid)) : 0;
	size_t glen = hmr_fmt_u64(gen, gbuf);

	static const char p0[] = "data: {\"gen\":";
	static const char p1[] = ",\"kind\":\"";
	static const char p2[] = "\",\"module\":\"";
	static const char p3[] = "\",\"buildId\":\"";
	static const char p4[] = "\"}\n\n";
	size_t total = (sizeof(p0) - 1) + glen + (sizeof(p1) - 1) + klen + (sizeof(p2) - 1) + mlen + (sizeof(p3) - 1) +
	               blen + (sizeof(p4) - 1);
	if (total + 1 > cap) {
		buf[0] = '\0';
		return 0;
	}
	size_t off = 0;
	memcpy(buf + off, p0, sizeof(p0) - 1);
	off += sizeof(p0) - 1;
	memcpy(buf + off, gbuf, glen);
	off += glen;
	memcpy(buf + off, p1, sizeof(p1) - 1);
	off += sizeof(p1) - 1;
	memcpy(buf + off, ekind, klen);
	off += klen;
	memcpy(buf + off, p2, sizeof(p2) - 1);
	off += sizeof(p2) - 1;
	if (mlen > 0) {
		memcpy(buf + off, emod, mlen);
		off += mlen;
	}
	memcpy(buf + off, p3, sizeof(p3) - 1);
	off += sizeof(p3) - 1;
	if (blen > 0) {
		memcpy(buf + off, ebid, blen);
		off += blen;
	}
	memcpy(buf + off, p4, sizeof(p4) - 1);
	off += sizeof(p4) - 1;
	buf[off] = '\0';
	return off;
}

const char *hw_dev_hmr_client_js(size_t *len_out) {
	if (len_out) *len_out = sizeof(DEV_HMR_JS) - 1;
	return DEV_HMR_JS;
}

// Case-insensitive reverse search for "</body>" in `html[0..len)`.
static const uint8_t *find_body_close(const uint8_t *html, size_t len) {
	if (len < 7) return NULL;
	for (size_t i = len - 1; i >= 6; i--) {
		while (i >= 6 && html[i] != '>') i--;
		if (i < 6) break;
		if (html[i - 6] == '<' && html[i - 5] == '/' && HMR_LOWER[html[i - 4]] == 'b' && HMR_LOWER[html[i - 3]] == 'o' &&
		    HMR_LOWER[html[i - 2]] == 'd' && HMR_LOWER[html[i - 1]] == 'y') {
			return html + i - 6;
		}
	}
	return NULL;
}

int hw_dev_hmr_inject_html(const uint8_t *html, size_t html_len, const char *site_name, uint8_t *out, size_t out_cap,
                           size_t *out_len) {
	if (!html || !out || !out_len) return -1;
	char safe_site[64];
	size_t slen = 0;
	if (site_name) {
		for (const unsigned char *p = (const unsigned char *)site_name; *p && slen + 1 < sizeof(safe_site); p++) {
			if (HMR_SITE_SAFE[*p]) safe_site[slen++] = (char)*p;
		}
	}
	if (slen == 0) {
		memcpy(safe_site, "default", 7);
		slen = 7;
	}

	static const char tag_pre[] = "<script src=\"/__holywisp_hmr.js\" data-site=\"";
	static const char tag_suf[] = "\"></script>";
	size_t tlen = (sizeof(tag_pre) - 1) + slen + (sizeof(tag_suf) - 1);
	if (html_len + tlen > out_cap) return -1;

	const uint8_t *at = find_body_close(html, html_len);
	size_t prefix = at ? (size_t)(at - html) : html_len;
	memcpy(out, html, prefix);
	size_t off = prefix;
	memcpy(out + off, tag_pre, sizeof(tag_pre) - 1);
	off += sizeof(tag_pre) - 1;
	memcpy(out + off, safe_site, slen);
	off += slen;
	memcpy(out + off, tag_suf, sizeof(tag_suf) - 1);
	off += sizeof(tag_suf) - 1;
	if (html_len > prefix) memcpy(out + off, html + prefix, html_len - prefix);
	*out_len = html_len + tlen;
	return 0;
}
