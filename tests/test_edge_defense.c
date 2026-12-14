#include "server/asset_cache.h"
#include "server/dos_shield.h"
#include "test.h"

#include <string.h>

static void test_asset_cache_l1_and_l2(void) {
	hw_asset_cache *c = hw_asset_cache_new(8192, 5000);
	CHECK(c != NULL, "cache new");

	// Query-string normalization strips junk cache-busting params (?rand=123).
	char k1[512], k2[512];
	CHECK(hw_asset_normalize_key("fracital", "/_astro/app.js?rand=123", "br", k1, sizeof(k1)) > 0, "norm k1");
	CHECK(hw_asset_normalize_key("fracital", "/_astro/app.js?cb=99999", "br", k2, sizeof(k2)) > 0, "norm k2");
	CHECK_STR(k1, k2);
	CHECK_STR(k1, "fracital:/_astro/app.js:br");

	const uint8_t payload[] = "BROTLI_HOT_BUNDLE";
	CHECK_EQ(hw_asset_cache_put(c, k1, payload, sizeof(payload) - 1, "W/\"11-22\"", "application/javascript", "br",
	                            "public, max-age=31536000, immutable", 1000, 10000),
	         0);

	hw_asset_entry *e = hw_asset_cache_get(c, k2, 11000);
	CHECK(e != NULL, "L1 cache hit");
	CHECK_EQ(e->len, sizeof(payload) - 1);
	CHECK(memcmp(e->data, payload, e->len) == 0, "payload intact");
	CHECK_STR(e->content_encoding, "br");
	hw_asset_entry_unref(e);

	// Expired entry misses.
	CHECK(hw_asset_cache_get(c, k2, 16000) == NULL, "expired entry misses");

	// Entries > bytes_max/4 are skipped (2049 > 2048).
	uint8_t big[2049];
	memset(big, 'A', sizeof(big));
	CHECK_EQ(hw_asset_cache_put(c, "fracital:/big.wasm:raw", big, sizeof(big), "W/\"1\"", "application/wasm", "",
	                            "public", 1000, 20000),
	         1);

	// LRU eviction under memory cap (8192 bytes max, ~1900 bytes each with metadata).
	uint8_t chunk[1000];
	memset(chunk, 'X', sizeof(chunk));
	for (int i = 0; i < 6; i++) {
		char key[64];
		snprintf(key, sizeof(key), "site:/f%d.js:raw", i);
		CHECK_EQ(hw_asset_cache_put(c, key, chunk, sizeof(chunk), "W/\"1\"", "text/plain", "", "public", 1, 30000), 0);
	}
	CHECK(c->bytes_used <= 8192, "bytes_used capped");
	CHECK(atomic_load(&c->evictions) >= 2, "evictions occurred");

	// Site purge clears all entries for that site.
	hw_asset_cache_purge_site(c, "site");
	CHECK_EQ(c->bytes_used, 0);

	// L2 SHA-256 prebake cache key determinism & rotation.
	char h1[65], h2[65], h3[65];
	hw_prebake_cache_key("tree1", "cfg1", "estrogen-1.0", HW_OBF_ROTATE_MANUAL, NULL, h1);
	hw_prebake_cache_key("tree1", "cfg1", "estrogen-1.0", HW_OBF_ROTATE_MANUAL, NULL, h2);
	hw_prebake_cache_key("tree1", "cfg1", "estrogen-1.0", HW_OBF_ROTATE_ON_DEPLOY, "deploy-42", h3);
	CHECK_EQ(strlen(h1), 64);
	CHECK_STR(h1, h2);
	CHECK(strcmp(h1, h3) != 0, "deploy rotation changes key");

	hw_asset_cache_free(c);
}

static void test_dos_shield(void) {
	hw_dos_config cfg;
	hw_dos_config_defaults(&cfg);
	cfg.req_per_ip_per_sec = 3;
	cfg.req_per_subnet_per_sec = 5;
	cfg.h2_max_rst_per_sec = 2;
	cfg.h2_max_ctrl_frames_per_sec = 3;
	hw_dos_shield *d = hw_dos_shield_new(&cfg);
	CHECK(d != NULL, "dos_shield new");

	// Subnet collapsing (IPv4, IPv4-mapped IPv6, native IPv6 /48).
	char sub[64];
	CHECK_EQ(hw_subnet_key("203.0.113.42", sub), 0);
	CHECK_STR(sub, "203.0.113.0/24");
	CHECK_EQ(hw_subnet_key("::ffff:203.0.113.99", sub), 0);
	CHECK_STR(sub, "203.0.113.0/24");
	CHECK_EQ(hw_subnet_key("2001:db8:abcd:1234::1", sub), 0);
	CHECK_STR(sub, "2001:0db8:abcd::/48");

	// Per-IP rate limit (3/sec).
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.1", 1000), 0);

	// Per-/24 subnet rate limit (2 more from sibling IP -> 5 total, 6th blocked).
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.2", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.2", 1000), 1);
	CHECK_EQ(hw_dos_allow_request(d, "198.51.100.2", 1000), 0);

	// Fast-path distributed ban (IP and /24 subnet) + expiry sweep.
	hw_dos_ban_add(d, "203.0.113.0/24", 5000, 1000);
	CHECK_EQ(hw_dos_is_banned(d, "203.0.113.77", 2000), 1);
	CHECK_EQ(hw_dos_is_banned(d, "::ffff:203.0.113.88", 2000), 1);
	CHECK_EQ(hw_dos_is_banned(d, "203.0.113.77", 7000), 0);
	hw_dos_ban_sweep(d, 7000);

	// HTTP/2 Rapid Reset (CVE-2023-44487) and control-frame flood detection.
	hw_h2_guard g = {0};
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 10000), HW_H2_OK);
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 10000), HW_H2_OK);
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 10000), HW_H2_FLOOD_RST);
	// Next second resets window.
	CHECK_EQ(hw_dos_h2_on_rst(d, &g, 11000), HW_H2_OK);

	// Slow-POST throughput floor & QUIC 3x anti-amplification.
	CHECK_EQ(hw_dos_body_rate_ok(d, 500, 5000), 0);
	CHECK_EQ(hw_dos_body_rate_ok(d, 6000, 5000), 1);
	CHECK_EQ(hw_quic_amp_allowed(0, 1200, 2400, 1200), 1);
	CHECK_EQ(hw_quic_amp_allowed(0, 1200, 2400, 1201), 0);
	CHECK_EQ(hw_quic_amp_allowed(1, 1200, 2400, 9999), 1);

	hw_dos_shield_free(d);
}

int main(void) {
	RUN(test_asset_cache_l1_and_l2);
	RUN(test_dos_shield);
	return 0;
}
