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
	atomic_store(&h->stopping, 1);
	pthread_mutex_lock(&h->mu);
	pthread_cond_broadcast(&h->cv);
	pthread_mutex_unlock(&h->mu);
	pthread_cond_destroy(&h->cv);
	pthread_mutex_destroy(&h->mu);
	free(h);
}

static uint64_t hmr_publish(hw_dev_hmr *h, const char *site_name, const char *kind, const char *target_path,
                            const char *build_id) {
	if (!h || !site_name || !*site_name) return 0;
	const char *k = (kind && *kind) ? kind : "full";
	const char *tp = target_path ? target_path : "";
	const char *bid = build_id ? build_id : "";

	hw_dev_hmr_listener snapshot[HW_DEV_HMR_MAX_LISTENERS];
	int nlisteners = 0;

	pthread_mutex_lock(&h->mu);
	hw_dev_site_rev *slot = NULL;
	for (int i = 0; i < h->count; i++) {
		if (strcmp(h->sites[i].site, site_name) == 0) {
			slot = &h->sites[i];
			break;
		}
	}
	if (!slot && h->count < HW_DEV_HMR_MAX_SITES) {
		slot = &h->sites[h->count++];
		memset(slot, 0, sizeof(*slot));
		snprintf(slot->site, sizeof(slot->site), "%s", site_name);
	}
	uint64_t gen = 0;
	if (slot) {
		gen = ++slot->gen;
		snprintf(slot->kind, sizeof(slot->kind), "%s", k);
		snprintf(slot->target_path, sizeof(slot->target_path), "%s", tp);
		snprintf(slot->build_id, sizeof(slot->build_id), "%s", bid);
		slot->updated_ms = hw_now_ms();
	}
	nlisteners = h->listener_count;
	if (nlisteners > HW_DEV_HMR_MAX_LISTENERS) nlisteners = HW_DEV_HMR_MAX_LISTENERS;
	for (int i = 0; i < nlisteners; i++) {
		snapshot[i] = h->listeners[i];
	}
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
	pthread_mutex_lock(&h->mu);
	uint64_t gen = 0;
	for (int i = 0; i < h->count; i++) {
		if (strcmp(h->sites[i].site, site_name) == 0) {
			gen = h->sites[i].gen;
			if (kind_out) snprintf(kind_out, 16, "%s", h->sites[i].kind);
			break;
		}
	}
	pthread_mutex_unlock(&h->mu);
	return gen;
}

static size_t json_escape(const char *src, char *dst, size_t cap) {
	size_t o = 0;
	if (!dst || cap == 0) return 0;
	if (!src) {
		dst[0] = '\0';
		return 0;
	}
	for (const char *p = src; *p && o + 2 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '"' || c == '\\') {
			dst[o++] = '\\';
			dst[o++] = (char)c;
		} else if (c >= 0x20 && c < 0x7f) {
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

	hw_dev_site_rev rev;
	memset(&rev, 0, sizeof(rev));
	pthread_mutex_lock(&h->mu);
	for (int i = 0; i < h->count; i++) {
		if (strcmp(h->sites[i].site, site_name) == 0) {
			rev = h->sites[i];
			break;
		}
	}
	pthread_mutex_unlock(&h->mu);

	char ekind[32], emod[512], ebid[128];
	json_escape(rev.kind[0] ? rev.kind : "full", ekind, sizeof(ekind));
	json_escape(rev.target_path, emod, sizeof(emod));
	json_escape(rev.build_id, ebid, sizeof(ebid));

	int n = snprintf(buf, cap, "data: {\"gen\":%llu,\"kind\":\"%s\",\"module\":\"%s\",\"buildId\":\"%s\"}\n\n",
	                 (unsigned long long)rev.gen, ekind, emod, ebid);
	if (n < 0 || (size_t)n >= cap) {
		buf[0] = '\0';
		return 0;
	}
	return (size_t)n;
}

const char *hw_dev_hmr_client_js(size_t *len_out) {
	if (len_out) *len_out = sizeof(DEV_HMR_JS) - 1;
	return DEV_HMR_JS;
}

// Case-insensitive search for "</body>" in `html[0..len)`.
static const uint8_t *find_body_close(const uint8_t *html, size_t len) {
	if (len < 7) return NULL;
	for (size_t i = len - 7;; i--) {
		if (html[i] == '<' && html[i + 1] == '/' && tolower(html[i + 2]) == 'b' && tolower(html[i + 3]) == 'o' &&
		    tolower(html[i + 4]) == 'd' && tolower(html[i + 5]) == 'y' && html[i + 6] == '>') {
			return html + i;
		}
		if (i == 0) break;
	}
	return NULL;
}

int hw_dev_hmr_inject_html(const uint8_t *html, size_t html_len, const char *site_name, uint8_t *out, size_t out_cap,
                           size_t *out_len) {
	if (!html || !out || !out_len) return -1;
	char safe_site[64];
	size_t slen = 0;
	if (site_name) {
		for (const char *p = site_name; *p && slen + 1 < sizeof(safe_site); p++) {
			unsigned char ch = (unsigned char)*p;
			if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') safe_site[slen++] = (char)ch;
		}
	}
	if (slen == 0) {
		memcpy(safe_site, "default", 8);
	} else {
		safe_site[slen] = '\0';
	}

	char tag[192];
	int tlen = snprintf(tag, sizeof(tag), "<script src=\"/__holywisp_hmr.js\" data-site=\"%s\"></script>", safe_site);
	if (tlen < 0 || (size_t)tlen >= sizeof(tag)) return -1;
	if (html_len + (size_t)tlen > out_cap) return -1;

	const uint8_t *at = find_body_close(html, html_len);
	size_t prefix = at ? (size_t)(at - html) : html_len;
	memcpy(out, html, prefix);
	memcpy(out + prefix, tag, (size_t)tlen);
	memcpy(out + prefix + (size_t)tlen, html + prefix, html_len - prefix);
	*out_len = html_len + (size_t)tlen;
	return 0;
}
