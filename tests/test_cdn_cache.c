/*
 * tests/test_cdn_cache.c - Unit tests for src/server/cdn_cache.c: Vary-aware keying, surrogate-key
 * tag indexing and purge, LRU eviction, TTL + stale-while-revalidate, conditional validation,
 * zero-copy 206 byte-range slicing, and concurrent refcounted access.
 */
#include "../src/server/cdn_cache.h"
#include "test.h"

#include <pthread.h>

typedef struct fake_clock {
	uint64_t now_ms;
} fake_clock;

static uint64_t fake_clock_now(void *ctx) {
	return ((fake_clock *)ctx)->now_ms;
}

static hw_cdn_put_opts make_opts(const char *body, const char *ct, const char *enc, const char *etag,
                                 const char *tags_hdr, uint64_t ttl_ms, uint64_t swr_ms) {
	hw_cdn_put_opts o;
	memset(&o, 0, sizeof(o));
	o.body = (const uint8_t *)body;
	o.body_len = body ? strlen(body) : 0;
	o.status = 200;
	o.content_type = ct;
	o.content_encoding = enc;
	o.etag = etag;
	o.tags_hdr = tags_hdr;
	o.ttl_ms = ttl_ms;
	o.swr_ms = swr_ms;
	return o;
}

static void test_vary_keying(void) {
	hw_cdn_cache *c = hw_cdn_cache_new(1024 * 1024, 128);
	CHECK(c != NULL, "cache_new");

	hw_cdn_key k_id = {"pages.eli.gift", "/app.js", "identity", NULL};
	hw_cdn_key k_id_null = {"Pages.Eli.Gift", "/app.js", NULL, ""};
	hw_cdn_key k_gz = {"pages.eli.gift", "/app.js", "gzip", NULL};
	hw_cdn_key k_br = {"pages.eli.gift", "/app.js", "br", NULL};
	hw_cdn_key k_zst = {"pages.eli.gift", "/app.js", "zstd", NULL};
	hw_cdn_key k_orig_a = {"pages.eli.gift", "/api/data", "gzip", "https://a.example"};
	hw_cdn_key k_orig_b = {"pages.eli.gift", "/api/data", "gzip", "https://b.example"};

	hw_cdn_put_opts o_id = make_opts("plain-js", "application/javascript", "identity", "\"id\"", NULL, 60000, 0);
	hw_cdn_put_opts o_gz = make_opts("gzip-js", "application/javascript", "gzip", "\"gz\"", NULL, 60000, 0);
	hw_cdn_put_opts o_br = make_opts("br-js", "application/javascript", "br", "\"br\"", NULL, 60000, 0);
	hw_cdn_put_opts o_zst = make_opts("zstd-js", "application/javascript", "zstd", "\"zst\"", NULL, 60000, 0);
	hw_cdn_put_opts o_a = make_opts("cors-origin-a", "application/json", "gzip", "\"oa\"", NULL, 60000, 0);
	hw_cdn_put_opts o_b = make_opts("cors-origin-b", "application/json", "gzip", "\"ob\"", NULL, 60000, 0);
	o_a.vary = "Accept-Encoding, Origin";
	o_b.vary = "Accept-Encoding, Origin";

	CHECK_EQ(hw_cdn_cache_put(c, &k_id, &o_id), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k_gz, &o_gz), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k_br, &o_br), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k_zst, &o_zst), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k_orig_a, &o_a), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k_orig_b, &o_b), 0);

	enum hw_cdn_status st = HW_CDN_MISS;

	// Case-insensitive host and NULL encoding normalize to identity.
	hw_cdn_entry *e = hw_cdn_cache_get(c, &k_id_null, &st);
	CHECK(e != NULL, "identity hit");
	CHECK_EQ(st, HW_CDN_HIT);
	CHECK(e->body_len == 8 && memcmp(e->body, "plain-js", 8) == 0, "identity body");
	CHECK_STR(e->content_encoding, "identity");
	hw_cdn_entry_unref(e);

	e = hw_cdn_cache_get(c, &k_gz, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "gzip hit");
	CHECK(e->body_len == 7 && memcmp(e->body, "gzip-js", 7) == 0, "gzip body");
	hw_cdn_entry_unref(e);

	e = hw_cdn_cache_get(c, &k_br, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "br hit");
	CHECK(e->body_len == 5 && memcmp(e->body, "br-js", 5) == 0, "br body");
	hw_cdn_entry_unref(e);

	e = hw_cdn_cache_get(c, &k_zst, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "zstd hit");
	CHECK(e->body_len == 7 && memcmp(e->body, "zstd-js", 7) == 0, "zstd body");
	hw_cdn_entry_unref(e);

	// Origin variants must never collide or poison each other.
	e = hw_cdn_cache_get(c, &k_orig_a, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "origin A hit");
	CHECK(e->body_len == 13 && memcmp(e->body, "cors-origin-a", 13) == 0, "origin A body");
	hw_cdn_entry_unref(e);

	e = hw_cdn_cache_get(c, &k_orig_b, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "origin B hit");
	CHECK(e->body_len == 13 && memcmp(e->body, "cors-origin-b", 13) == 0, "origin B body");
	hw_cdn_entry_unref(e);

	hw_cdn_key k_orig_none = {"pages.eli.gift", "/api/data", "gzip", NULL};
	e = hw_cdn_cache_get(c, &k_orig_none, &st);
	CHECK(e == NULL && st == HW_CDN_MISS, "no-origin variant must miss");

	hw_cdn_cache_free(c);
}

static void test_tags_and_purge(void) {
	char parsed[HW_CDN_MAX_TAGS][HW_CDN_TAG_MAX];
	int n = hw_cdn_parse_tags("  site:vibeos, deploy-42  site:vibeos, assets\t,  ", parsed, HW_CDN_MAX_TAGS);
	CHECK_EQ(n, 3);
	CHECK_STR(parsed[0], "site:vibeos");
	CHECK_STR(parsed[1], "deploy-42");
	CHECK_STR(parsed[2], "assets");

	hw_cdn_cache *c = hw_cdn_cache_new(1024 * 1024, 128);
	CHECK(c != NULL, "cache_new");

	hw_cdn_key k1 = {"pages.eli.gift", "/index.html", "br", NULL};
	hw_cdn_key k2 = {"pages.eli.gift", "/docs/intro", "gzip", NULL};
	hw_cdn_key k3 = {"vibeos.dev", "/kernel.wasm", "zstd", NULL};
	hw_cdn_key k4 = {"pages.eli.gift", "/docs/api", "br", NULL};

	hw_cdn_put_opts o1 = make_opts("home", "text/html", "br", "\"1\"", "site:pages, release-7", 60000, 0);
	hw_cdn_put_opts o2 = make_opts("intro", "text/html", "gzip", "\"2\"", "site:pages docs release-7", 60000, 0);
	hw_cdn_put_opts o3 = make_opts("wasm", "application/wasm", "zstd", "\"3\"", "site:vibeos, release-8", 60000, 0);
	hw_cdn_put_opts o4 = make_opts("api", "text/html", "br", "\"4\"", "site:pages, docs", 60000, 0);

	CHECK_EQ(hw_cdn_cache_put(c, &k1, &o1), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k2, &o2), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k3, &o3), 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k4, &o4), 0);

	// Hold a ref to k1 across purge to confirm refcounted entry stays valid and immutable.
	enum hw_cdn_status st = HW_CDN_MISS;
	hw_cdn_entry *held = hw_cdn_cache_get(c, &k1, &st);
	CHECK(held != NULL && st == HW_CDN_HIT, "k1 hit before purge");
	CHECK_EQ(held->tag_count, 2);

	size_t purged = hw_cdn_cache_purge_tag(c, "release-7");
	CHECK_EQ(purged, 2);

	// Held entry is still readable after purge.
	CHECK(held->body_len == 4 && memcmp(held->body, "home", 4) == 0, "held body intact");
	hw_cdn_entry_unref(held);

	CHECK(hw_cdn_cache_get(c, &k1, &st) == NULL && st == HW_CDN_MISS, "k1 purged");
	CHECK(hw_cdn_cache_get(c, &k2, &st) == NULL && st == HW_CDN_MISS, "k2 purged");

	// Unrelated entries remain intact.
	hw_cdn_entry *e3 = hw_cdn_cache_get(c, &k3, &st);
	CHECK(e3 != NULL && st == HW_CDN_HIT, "k3 untouched");
	hw_cdn_entry_unref(e3);

	hw_cdn_entry *e4 = hw_cdn_cache_get(c, &k4, &st);
	CHECK(e4 != NULL && st == HW_CDN_HIT, "k4 untouched");
	hw_cdn_entry_unref(e4);

	// Prefix purge on pages.eli.gift/docs/.
	CHECK_EQ(hw_cdn_cache_purge_prefix(c, "pages.eli.gift", "/docs/"), 1);
	CHECK(hw_cdn_cache_get(c, &k4, &st) == NULL, "k4 purged by prefix");

	// Host purge on vibeos.dev.
	CHECK_EQ(hw_cdn_cache_purge_host(c, "VIBEOS.DEV"), 1);
	CHECK(hw_cdn_cache_get(c, &k3, &st) == NULL, "k3 purged by host");

	hw_cdn_stats stats;
	hw_cdn_cache_stats(c, &stats);
	CHECK_EQ(stats.tag_purges, 2);
	CHECK_EQ(stats.entries, 0);
	CHECK_EQ(stats.bytes_used, 0);

	hw_cdn_cache_free(c);
}

static void test_lru_eviction(void) {
	// Cap at 10 bytes and 10 entries.
	hw_cdn_cache *c = hw_cdn_cache_new(10, 10);
	CHECK(c != NULL, "cache_new");

	hw_cdn_key ka = {"a.test", "/a", "identity", NULL};
	hw_cdn_key kb = {"a.test", "/b", "identity", NULL};
	hw_cdn_key kc = {"a.test", "/c", "identity", NULL};
	hw_cdn_key kbig = {"a.test", "/big", "identity", NULL};

	hw_cdn_put_opts oa = make_opts("1234", "text/plain", "identity", NULL, "t1", 60000, 0);
	hw_cdn_put_opts ob = make_opts("5678", "text/plain", "identity", NULL, "t1", 60000, 0);
	hw_cdn_put_opts oc = make_opts("9012", "text/plain", "identity", NULL, "t1", 60000, 0);
	hw_cdn_put_opts obig = make_opts("0123456789abcdef", "text/plain", "identity", NULL, NULL, 60000, 0);

	CHECK_EQ(hw_cdn_cache_put(c, &ka, &oa), 0); // 4 bytes: LRU=[a]
	CHECK_EQ(hw_cdn_cache_put(c, &kb, &ob), 0); // 8 bytes: LRU=[b, a]

	// Touch /a so /b becomes the LRU victim.
	enum hw_cdn_status st = HW_CDN_MISS;
	hw_cdn_entry *ea = hw_cdn_cache_get(c, &ka, &st);
	CHECK(ea != NULL && st == HW_CDN_HIT, "touch /a");
	hw_cdn_entry_unref(ea);

	// Inserting /c (4 bytes) exceeds 10 bytes -> evicts /b.
	CHECK_EQ(hw_cdn_cache_put(c, &kc, &oc), 0);
	CHECK(hw_cdn_cache_get(c, &kb, &st) == NULL && st == HW_CDN_MISS, "/b evicted");

	ea = hw_cdn_cache_get(c, &ka, &st);
	CHECK(ea != NULL && st == HW_CDN_HIT, "/a still present");
	hw_cdn_entry_unref(ea);

	hw_cdn_entry *ec = hw_cdn_cache_get(c, &kc, &st);
	CHECK(ec != NULL && st == HW_CDN_HIT, "/c present");
	hw_cdn_entry_unref(ec);

	// Oversized entry is skipped without evicting existing entries.
	CHECK_EQ(hw_cdn_cache_put(c, &kbig, &obig), 1);

	hw_cdn_stats stats;
	hw_cdn_cache_stats(c, &stats);
	CHECK_EQ(stats.evictions, 1);
	CHECK_EQ(stats.entries, 2);
	CHECK_EQ(stats.bytes_used, 8);

	hw_cdn_cache_free(c);
}

static void test_ttl_swr_and_conditional(void) {
	fake_clock clk = {1000};
	hw_cdn_cache *c = hw_cdn_cache_new(1024 * 1024, 64);
	CHECK(c != NULL, "cache_new");
	hw_cdn_cache_set_clock(c, fake_clock_now, &clk);

	hw_cdn_key k = {"pages.eli.gift", "/index.html", "identity", NULL};
	hw_cdn_put_opts o = make_opts("hello world", "text/html", "identity", "\"v1\"", "home", 5000, 10000);
	o.last_modified = 1700000000;
	o.cache_control = "public, max-age=5, stale-while-revalidate=10";
	CHECK_EQ(hw_cdn_cache_put(c, &k, &o), 0);

	enum hw_cdn_status st = HW_CDN_MISS;
	// Fresh at t=4000 (< 6000).
	clk.now_ms = 4000;
	hw_cdn_entry *e = hw_cdn_cache_get(c, &k, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "fresh hit");
	CHECK_STR(hw_cdn_status_str(st), "HIT");
	CHECK_EQ(e->expires_ms, 6000);
	CHECK_EQ(e->stale_until_ms, 16000);

	// Conditional validation: ETag (exact, weak, list, wildcard) & Last-Modified.
	CHECK_EQ(hw_cdn_check_conditional(e, "\"v1\"", 0), 1);
	CHECK_EQ(hw_cdn_check_conditional(e, "W/\"v1\"", 0), 1);
	CHECK_EQ(hw_cdn_check_conditional(e, "\"v0\", W/\"v1\", \"v2\"", 0), 1);
	CHECK_EQ(hw_cdn_check_conditional(e, "*", 0), 1);
	CHECK_EQ(hw_cdn_check_conditional(e, "\"other\"", 1700000999), 0); // If-None-Match overrides IMS
	CHECK_EQ(hw_cdn_check_conditional(e, NULL, 1700000000), 1);
	CHECK_EQ(hw_cdn_check_conditional(e, NULL, 1699999999), 0);
	hw_cdn_entry_unref(e);

	// Stale-while-revalidate window at t=8000 (6000 <= t < 16000).
	clk.now_ms = 8000;
	e = hw_cdn_cache_get(c, &k, &st);
	CHECK(e != NULL && st == HW_CDN_STALE, "stale hit");
	CHECK_STR(hw_cdn_status_str(st), "STALE");
	CHECK_STR(hw_cdn_status_str(HW_CDN_REVALIDATED), "REVALIDATED");
	CHECK_STR(hw_cdn_status_str(HW_CDN_BYPASS), "BYPASS");

	// Revalidate in background (e.g., upstream 304) while caller still holds old entry.
	CHECK_EQ(hw_cdn_cache_revalidate(c, &k, 5000, 2000, "\"v2\"", 1700000500), 0);
	CHECK_STR(e->etag, "\"v1\""); // old refcounted entry was not mutated
	hw_cdn_entry_unref(e);

	// Next lookup at t=10000 is fresh with new ETag.
	clk.now_ms = 10000;
	e = hw_cdn_cache_get(c, &k, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "fresh after revalidate");
	CHECK_STR(e->etag, "\"v2\"");
	CHECK_EQ(e->last_modified, 1700000500);
	hw_cdn_entry_unref(e);

	// Past stale_until_ms (8000 + 5000 + 2000 = 15000) -> MISS and evicted.
	clk.now_ms = 15000;
	e = hw_cdn_cache_get(c, &k, &st);
	CHECK(e == NULL && st == HW_CDN_MISS, "expired miss");
	CHECK_STR(hw_cdn_status_str(st), "MISS");

	hw_cdn_stats stats;
	hw_cdn_cache_stats(c, &stats);
	CHECK_EQ(stats.hits, 2);
	CHECK_EQ(stats.stale_hits, 1);
	CHECK_EQ(stats.revalidations, 1);
	CHECK_EQ(stats.misses, 1);
	CHECK_EQ(stats.entries, 0);

	// Zero TTL (without SWR) must not be a permanent HIT.
	hw_cdn_key k_zero = {"pages.eli.gift", "/zero-ttl", "identity", NULL};
	hw_cdn_put_opts o_zero = make_opts("ephemeral", "text/plain", "identity", NULL, NULL, 0, 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k_zero, &o_zero), 0);
	e = hw_cdn_cache_get(c, &k_zero, &st);
	CHECK(e == NULL && st == HW_CDN_MISS, "0 TTL must not be permanent HIT");

	hw_cdn_cache_free(c);
}

static void test_byte_ranges(void) {
	hw_cdn_cache *c = hw_cdn_cache_new(1024 * 1024, 16);
	CHECK(c != NULL, "cache_new");

	// 10-byte body: "0123456789"
	hw_cdn_key k = {"vibeos.dev", "/disk.img", "identity", NULL};
	hw_cdn_put_opts o = make_opts("0123456789", "application/octet-stream", "identity", "\"etag-10\"", NULL, 60000, 0);
	CHECK_EQ(hw_cdn_cache_put(c, &k, &o), 0);

	enum hw_cdn_status st = HW_CDN_MISS;
	hw_cdn_entry *e = hw_cdn_cache_get(c, &k, &st);
	CHECK(e != NULL && st == HW_CDN_HIT, "fetch entry");

	uint64_t off = 0, len = 0;
	int status = 0;

	// bytes=0-3 -> "0123"
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=0-3", NULL, &off, &len, &status), 0);
	CHECK_EQ(status, 206);
	CHECK_EQ(off, 0);
	CHECK_EQ(len, 4);
	CHECK(memcmp(e->body + off, "0123", 4) == 0, "slice 0-3");

	// bytes=4- -> "456789"
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=4-", NULL, &off, &len, &status), 0);
	CHECK_EQ(status, 206);
	CHECK_EQ(off, 4);
	CHECK_EQ(len, 6);
	CHECK(memcmp(e->body + off, "456789", 6) == 0, "slice 4-");

	// bytes=-4 -> "6789"
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=-4", NULL, &off, &len, &status), 0);
	CHECK_EQ(status, 206);
	CHECK_EQ(off, 6);
	CHECK_EQ(len, 4);
	CHECK(memcmp(e->body + off, "6789", 4) == 0, "slice -4");

	// bytes=7-999 -> clamped to "789"
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=7-999", NULL, &off, &len, &status), 0);
	CHECK_EQ(status, 206);
	CHECK_EQ(off, 7);
	CHECK_EQ(len, 3);

	// Out-of-bounds -> 416
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=10-12", NULL, &off, &len, &status), 0);
	CHECK_EQ(status, 416);
	CHECK_EQ(len, 0);

	CHECK_EQ(hw_cdn_slice_range(e, "bytes=5-2", NULL, &off, &len, &status), 0);
	CHECK_EQ(status, 416);

	CHECK_EQ(hw_cdn_slice_range(e, "bytes=-0", NULL, &off, &len, &status), 0);
	CHECK_EQ(status, 416);

	// If-Range matching strong ETag -> 206
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=0-3", "\"etag-10\"", &off, &len, &status), 0);
	CHECK_EQ(status, 206);
	CHECK_EQ(off, 0);
	CHECK_EQ(len, 4);

	// If-Range mismatching ETag -> 200 full body
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=0-3", "\"etag-old\"", &off, &len, &status), 0);
	CHECK_EQ(status, 200);
	CHECK_EQ(off, 0);
	CHECK_EQ(len, 10);

	// Weak ETag in If-Range never matches -> 200 full body
	CHECK_EQ(hw_cdn_slice_range(e, "bytes=0-3", "W/\"etag-10\"", &off, &len, &status), 0);
	CHECK_EQ(status, 200);
	CHECK_EQ(off, 0);
	CHECK_EQ(len, 10);

	hw_cdn_entry_unref(e);
	hw_cdn_cache_free(c);
}

typedef struct worker_arg {
	hw_cdn_cache *cache;
	int id;
} worker_arg;

static void *concurrent_worker(void *p) {
	worker_arg *arg = (worker_arg *)p;
	char path[32];
	for (int i = 0; i < 200; i++) {
		snprintf(path, sizeof(path), "/item/%d", (i + arg->id) % 16);
		hw_cdn_key k = {"pages.eli.gift", path, (i & 1) ? "br" : "gzip", NULL};
		if (i % 4 == 0) {
			hw_cdn_put_opts o = make_opts("payload-data-block", "text/plain", k.encoding, "\"e\"", "batch-a, batch-b",
			                              60000, 0);
			(void)hw_cdn_cache_put(arg->cache, &k, &o);
		} else if (i % 17 == 0) {
			(void)hw_cdn_cache_purge_tag(arg->cache, "batch-a");
		} else {
			enum hw_cdn_status st = HW_CDN_MISS;
			hw_cdn_entry *e = hw_cdn_cache_get(arg->cache, &k, &st);
			if (e) {
				if (e->body_len != 18 || memcmp(e->body, "payload-data-block", 18) != 0) abort();
				hw_cdn_entry_unref(e);
			}
		}
	}
	return NULL;
}

static void test_concurrent_access(void) {
	hw_cdn_cache *c = hw_cdn_cache_new(4096, 32);
	CHECK(c != NULL, "cache_new");

	pthread_t threads[4];
	worker_arg args[4];
	for (int i = 0; i < 4; i++) {
		args[i].cache = c;
		args[i].id = i;
		CHECK_EQ(pthread_create(&threads[i], NULL, concurrent_worker, &args[i]), 0);
	}
	for (int i = 0; i < 4; i++) CHECK_EQ(pthread_join(threads[i], NULL), 0);

	hw_cdn_cache_free(c);
}

int main(void) {
	RUN(test_vary_keying);
	RUN(test_tags_and_purge);
	RUN(test_lru_eviction);
	RUN(test_ttl_swr_and_conditional);
	RUN(test_byte_ranges);
	RUN(test_concurrent_access);
	return 0;
}
