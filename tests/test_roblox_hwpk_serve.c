/*
 * tests/test_roblox_hwpk_serve.c - Unit & loopback Range tests for roblox_hwpk_serve.
 */
#include "holywisp/app.h"
#include "holywisp/sha256.h"

#include "apps/roblox_hwpk_serve.h"
#include "test.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

// ---- Minimal HWPK v1 test pack writer (matches src/engine/hwpk.h) -----------------------------

static void wr_u16_le(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32_le(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
	p[2] = (uint8_t)((v >> 16) & 0xFFu);
	p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_u64_le(uint8_t *p, uint64_t v) {
	wr_u32_le(p, (uint32_t)(v & 0xFFFFFFFFu));
	wr_u32_le(p + 4, (uint32_t)(v >> 32));
}

static size_t wr_uleb128(uint8_t *p, uint64_t v) {
	size_t n = 0;
	do {
		uint8_t b = (uint8_t)(v & 0x7Fu);
		v >>= 7;
		if (v) b |= 0x80u;
		p[n++] = b;
	} while (v);
	return n;
}

static void hex_enc(const uint8_t *in, size_t len, char *out) {
	static const char HEX[16] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
	for (size_t i = 0; i < len; i++) {
		out[i * 2] = HEX[(in[i] >> 4) & 0x0Fu];
		out[i * 2 + 1] = HEX[in[i] & 0x0Fu];
	}
	out[len * 2] = '\0';
}

static uint8_t *build_sample_hwpk(const char *place1_xml, const char *place2_bin, const char *asset_data,
                                  size_t *out_len, char asset_sha_hex[65]) {
	size_t p1_len = strlen(place1_xml);
	size_t p2_len = strlen(place2_bin);
	size_t as_len = strlen(asset_data);

	uint8_t p1_sha[HW_SHA256_LEN];
	uint8_t p2_sha[HW_SHA256_LEN];
	uint8_t as_sha[HW_SHA256_LEN];
	hw_sha256(place1_xml, p1_len, p1_sha);
	hw_sha256(place2_bin, p2_len, p2_sha);
	hw_sha256(asset_data, as_len, as_sha);
	hex_enc(as_sha, HW_SHA256_LEN, asset_sha_hex);

	// String table: 3 entries ("Crossroads.rbxlx", "SFOTH.rbxl", "mesh.bin") using ULEB128.
	const char *strs[3] = {"Crossroads.rbxlx", "SFOTH.rbxl", "mesh.bin"};
	uint8_t strtab[256];
	size_t st_len = wr_uleb128(strtab, 3);
	for (int i = 0; i < 3; i++) {
		size_t sl = strlen(strs[i]);
		st_len += wr_uleb128(strtab + st_len, sl);
		memcpy(strtab + st_len, strs[i], sl);
		st_len += sl;
	}

	uint64_t strtab_off = 80;
	uint64_t cas_blob_off = strtab_off + st_len;
	uint64_t p1_off = cas_blob_off + as_len;
	uint64_t p2_off = p1_off + p1_len;
	uint64_t cas_idx_off = p2_off + p2_len;
	uint64_t toc_off = cas_idx_off + 64u;
	uint64_t ftr_off = toc_off + 3u * 112u;
	uint64_t file_size = ftr_off + 80u;

	uint8_t *buf = calloc(1, (size_t)file_size);
	CHECK(buf != NULL, "calloc hwpk");

	// Header (80 bytes)
	memcpy(buf, "HWPK\x01\x00\r\n", 8);
	wr_u16_le(buf + 8, 1);
	wr_u16_le(buf + 10, 80);
	wr_u32_le(buf + 12, (1u << 3)); // TOC_SORTED_ID
	wr_u64_le(buf + 16, strtab_off);
	wr_u32_le(buf + 24, (uint32_t)st_len);
	wr_u32_le(buf + 28, (uint32_t)st_len);
	wr_u64_le(buf + 32, 0);
	wr_u32_le(buf + 40, 0);
	wr_u32_le(buf + 44, 3);
	wr_u64_le(buf + 48, cas_idx_off);
	wr_u32_le(buf + 56, 1);
	wr_u32_le(buf + 60, 3);
	wr_u64_le(buf + 64, toc_off);
	wr_u64_le(buf + 72, file_size);

	// Payloads
	memcpy(buf + strtab_off, strtab, st_len);
	memcpy(buf + cas_blob_off, asset_data, as_len);
	memcpy(buf + p1_off, place1_xml, p1_len);
	memcpy(buf + p2_off, place2_bin, p2_len);

	// CAS Index (1 record, 64 bytes)
	uint8_t *cas = buf + cas_idx_off;
	memcpy(cas, as_sha, HW_SHA256_LEN);
	wr_u64_le(cas + 32, cas_blob_off);
	wr_u32_le(cas + 40, (uint32_t)as_len);
	wr_u32_le(cas + 44, (uint32_t)as_len);
	cas[48] = 0; // RAW
	cas[49] = 4; // MESH
	wr_u32_le(cas + 52, 1);

	// Entry TOC (3 records sorted by place_id: 1818, 47324, 900001)
	uint8_t *t0 = buf + toc_off;
	wr_u64_le(t0, 1818);
	wr_u64_le(t0 + 8, p1_off);
	wr_u32_le(t0 + 16, (uint32_t)p1_len);
	wr_u32_le(t0 + 20, (uint32_t)p1_len);
	t0[24] = 1; // PLACE
	t0[25] = 0; // RAW
	wr_u16_le(t0 + 26, 0);
	wr_u32_le(t0 + 28, 0); // "Crossroads.rbxlx"
	memcpy(t0 + 32, p1_sha, HW_SHA256_LEN);
	memcpy(t0 + 64, p1_sha, HW_SHA256_LEN);

	uint8_t *t1 = buf + toc_off + 112u;
	wr_u64_le(t1, 47324);
	wr_u64_le(t1 + 8, p2_off);
	wr_u32_le(t1 + 16, (uint32_t)p2_len);
	wr_u32_le(t1 + 20, (uint32_t)p2_len);
	t1[24] = 1; // PLACE
	t1[25] = 0; // RAW
	wr_u16_le(t1 + 26, 0);
	wr_u32_le(t1 + 28, 1); // "SFOTH.rbxl"
	memcpy(t1 + 32, p2_sha, HW_SHA256_LEN);
	memcpy(t1 + 64, p2_sha, HW_SHA256_LEN);

	uint8_t *t2 = buf + toc_off + 224u;
	wr_u64_le(t2, 900001);
	wr_u64_le(t2 + 8, cas_blob_off);
	wr_u32_le(t2 + 16, (uint32_t)as_len);
	wr_u32_le(t2 + 20, (uint32_t)as_len);
	t2[24] = 2; // ASSET
	t2[25] = 0; // RAW
	wr_u16_le(t2 + 26, 0);
	wr_u32_le(t2 + 28, 2); // "mesh.bin"
	memcpy(t2 + 32, as_sha, HW_SHA256_LEN);
	memcpy(t2 + 64, as_sha, HW_SHA256_LEN);

	// Footer (80 bytes)
	uint8_t *ftr = buf + ftr_off;
	memcpy(ftr, "HWPKEND\x01", 8);
	wr_u64_le(ftr + 8, cas_idx_off);
	wr_u32_le(ftr + 16, 1);
	wr_u32_le(ftr + 20, 3);
	wr_u64_le(ftr + 24, toc_off);
	wr_u64_le(ftr + 32, strtab_off);
	wr_u32_le(ftr + 40, (uint32_t)st_len);
	wr_u32_le(ftr + 44, (uint32_t)st_len);

	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	hw_sha256_update(&ctx, buf, 80);
	hw_sha256_update(&ctx, cas, 64);
	hw_sha256_update(&ctx, t0, 3u * 112u);
	hw_sha256_final(&ctx, ftr + 48);

	*out_len = (size_t)file_size;
	return buf;
}

static void write_bytes_file(const char *path, const uint8_t *data, size_t len) {
	FILE *fp = fopen(path, "wb");
	CHECK(fp != NULL, "fopen %s failed", path);
	CHECK(fwrite(data, 1, len, fp) == len, "fwrite %s failed", path);
	fclose(fp);
}

static int find_resp_hdr(const hw_app_http_resp *resp, const char *prefix) {
	size_t n = strlen(prefix);
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strncasecmp(resp->extra_headers[i], prefix, n) == 0) return 1;
	}
	return 0;
}

static void dispatch_req(const hw_app_registry *reg, const char *path, const char *query, const char *client_ip,
                         const hw_app_header *hdrs, size_t hdr_count, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = path;
	req.query = query;
	req.client_ip = client_ip ? client_ip : "127.0.0.1";
	req.headers = hdrs;
	req.header_count = hdr_count;
	hw_app_http_resp_init(resp);
	CHECK_EQ(hw_app_registry_dispatch_http(reg, &req, resp), 1);
}

// ---- Test 1: Local mmap + NVMe LRU cache + SHA-256 verification -------------------------------

static void test_local_mmap_and_cache(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-hwpk-local");
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	char cache_dir[256];
	snprintf(cache_dir, sizeof(cache_dir), "%s/cache", dir);

	const char *p1 = "<roblox version=\"4\"><Item class=\"Workspace\"/></roblox>";
	const char *p2 = "<roblox!BINARY_SFOTH_PAYLOAD_TEST>";
	const char *as = "MESH_PAYLOAD_CONTENT_FOR_CAS_DEDUP";
	char asset_sha[65];
	size_t pack_len = 0;
	uint8_t *pack = build_sample_hwpk(p1, p2, as, &pack_len, asset_sha);

	char pack_path[256];
	snprintf(pack_path, sizeof(pack_path), "%s/classic_2008.hwpk", dir);
	write_bytes_file(pack_path, pack, pack_len);
	free(pack);

	char arg[512];
	snprintf(arg, sizeof(arg), "dir=%s cache_dir=%s cache_max_mb=4", dir, cache_dir);

	hw_app_registry *reg = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;

	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_hwpk_serve_v1(), &host, err, sizeof(err)) == 0,
	      "register failed: %s", err);

	hw_app_http_resp resp;
	dispatch_req(reg, "/roblox/hwpk/health", NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "health valid JSON");
	CHECK(strstr((const char *)resp.body, "\"pack_count\":1") != NULL, "1 pack");
	CHECK(strstr((const char *)resp.body, "\"place_count\":2") != NULL, "2 places");
	CHECK(strstr((const char *)resp.body, "\"asset_count\":1") != NULL, "1 asset");
	hw_app_http_resp_free(&resp);

	dispatch_req(reg, "/roblox/hwpk/index", NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(hw_test_json_valid((const char *)resp.body), "index valid JSON");
	CHECK(strstr((const char *)resp.body, "classic_2008.hwpk") != NULL, "pack listed");
	CHECK(strstr((const char *)resp.body, "Crossroads.rbxlx") != NULL, "place name listed");
	hw_app_http_resp_free(&resp);

	// First fetch -> MISS, populates NVMe LRU cache.
	dispatch_req(reg, "/roblox/hwpk/place/1818", NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, strlen(p1));
	CHECK(memcmp(resp.body, p1, strlen(p1)) == 0, "place 1818 body matches");
	CHECK(strcmp(resp.content_type, "application/xml") == 0, "xml content type");
	CHECK(find_resp_hdr(&resp, "X-HWPK-Cache: MISS"), "first fetch is cache MISS");
	hw_app_http_resp_free(&resp);

	// Second fetch -> HIT from NVMe LRU cache.
	dispatch_req(reg, "/roblox/hwpk/place/1818", NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, strlen(p1));
	CHECK(memcmp(resp.body, p1, strlen(p1)) == 0, "cached place 1818 body matches");
	CHECK(find_resp_hdr(&resp, "X-HWPK-Cache: HIT"), "second fetch is cache HIT");
	hw_app_http_resp_free(&resp);

	// Fetch asset by SHA-256.
	char asset_path[128];
	snprintf(asset_path, sizeof(asset_path), "/roblox/hwpk/asset/%s", asset_sha);
	dispatch_req(reg, asset_path, NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, strlen(as));
	CHECK(memcmp(resp.body, as, strlen(as)) == 0, "asset body matches");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	printf("ok local_mmap_and_cache\n");
}

// ---- Test 2: Range requests, HMAC + CIDR guard, path traversal & secret hygiene ---------------

static void test_range_auth_and_security(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-hwpk-sec");
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	const char *p1 = "<roblox>SecurityTest</roblox>";
	const char *p2 = "BIN2";
	const char *as = "ASSET2";
	char asset_sha[65];
	size_t pack_len = 0;
	uint8_t *pack = build_sample_hwpk(p1, p2, as, &pack_len, asset_sha);

	char pack_path[256];
	snprintf(pack_path, sizeof(pack_path), "%s/bundle_01.hwpk", dir);
	write_bytes_file(pack_path, pack, pack_len);
	free(pack);

	const char *secret = "top-secret-hmac-key-never-leak";
	char arg[512];
	snprintf(arg, sizeof(arg), "dir=%s hmac_secret=%s allow_cidr=10.42.0.0/16,127.0.0.1/32", dir, secret);

	hw_app_registry *reg = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;

	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_hwpk_serve_v1(), &host, err, sizeof(err)) == 0,
	      "register failed: %s", err);

	// Ensure health/index never leak secret.
	hw_app_http_resp resp;
	dispatch_req(reg, "/roblox/hwpk/health", NULL, "203.0.113.5", NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, secret) == NULL, "secret not leaked in health");
	hw_app_http_resp_free(&resp);

	// Path traversal rejected by registry normalization (returns 0) and by app validation (400).
	{
		hw_app_http_req treq;
		memset(&treq, 0, sizeof(treq));
		treq.method = "GET";
		treq.path = "/roblox/hwpk/pack/../etc/passwd";
		treq.client_ip = "127.0.0.1";
		hw_app_http_resp_init(&resp);
		int rc = hw_app_registry_dispatch_http(reg, &treq, &resp);
		CHECK(rc == 0 || (rc == 1 && (resp.status == 400 || resp.status == 404)),
		      "traversal must not succeed (rc=%d status=%d)", rc, resp.status);
		hw_app_http_resp_free(&resp);
	}

	dispatch_req(reg, "/roblox/hwpk/pack/..secret.hwpk", NULL, "127.0.0.1", NULL, 0, &resp);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	dispatch_req(reg, "/roblox/hwpk/pack/sub/evil.hwpk", NULL, "127.0.0.1", NULL, 0, &resp);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	dispatch_req(reg, "/roblox/hwpk/pack/bad_name.txt", NULL, "127.0.0.1", NULL, 0, &resp);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	dispatch_req(reg, "/roblox/hwpk/asset/not_a_sha256", NULL, "127.0.0.1", NULL, 0, &resp);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// External IP without HMAC token -> 403.
	dispatch_req(reg, "/roblox/hwpk/pack/bundle_01.hwpk", NULL, "203.0.113.5", NULL, 0, &resp);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// Private CIDR IP (10.42.9.1) with Range: bytes=0-7 -> 206 Partial Content.
	hw_app_header rhdr = {"Range", "bytes=0-7"};
	dispatch_req(reg, "/roblox/hwpk/pack/bundle_01.hwpk", NULL, "10.42.9.1", &rhdr, 1, &resp);
	CHECK_EQ(resp.status, 206);
	CHECK_EQ(resp.body_len, 8u);
	CHECK(memcmp(resp.body, "HWPK\x01\x00\r\n", 8) == 0, "range 0-7 returns HWPK magic");
	CHECK(find_resp_hdr(&resp, "Content-Range: bytes 0-7/"), "Content-Range header present");
	hw_app_http_resp_free(&resp);

	// Out-of-bounds range -> 416.
	hw_app_header bad_rhdr = {"Range", "bytes=9999999-99999999"};
	dispatch_req(reg, "/roblox/hwpk/pack/bundle_01.hwpk", NULL, "127.0.0.1", &bad_rhdr, 1, &resp);
	CHECK_EQ(resp.status, 416);
	hw_app_http_resp_free(&resp);

	// External IP with valid HMAC-SHA256 signed token -> 200.
	int64_t exp_ts = (int64_t)time(NULL) + 300;
	char msg[128];
	snprintf(msg, sizeof(msg), "bundle_01.hwpk:%" PRId64, exp_ts);
	uint8_t mac[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)secret, strlen(secret), msg, strlen(msg), mac);
	char mac_hex[65];
	hex_enc(mac, HW_SHA256_LEN, mac_hex);

	char query[160];
	snprintf(query, sizeof(query), "token=%s&exp=%" PRId64, mac_hex, exp_ts);
	dispatch_req(reg, "/roblox/hwpk/pack/bundle_01.hwpk", query, "203.0.113.5", &rhdr, 1, &resp);
	CHECK_EQ(resp.status, 206);
	CHECK_EQ(resp.body_len, 8u);
	hw_app_http_resp_free(&resp);

	// Non-loopback remote URL refused at init (SSRF guard).
	hw_app_registry *reg2 = hw_app_registry_new();
	hw_app_host_ctx host2;
	memset(&host2, 0, sizeof(host2));
	host2.abi_version = HW_APP_ABI_VERSION;
	host2.arg = "remote=http://169.254.169.254:80/";
	CHECK(hw_app_registry_register(reg2, hw_app_roblox_hwpk_serve_v1(), &host2, err, sizeof(err)) != 0,
	      "non-loopback remote URL must be rejected");
	hw_app_registry_free(reg2);

	hw_app_registry_free(reg);
	printf("ok range_auth_and_security\n");
}

// ---- Test 3: Loopback HTTP Range upstream (simulates `rclone serve http`) ---------------------

typedef struct mock_rclone {
	int listen_fd;
	uint16_t port;
	const uint8_t *pack_data;
	size_t pack_len;
	volatile int stop;
} mock_rclone;

static void *mock_rclone_thread(void *ud) {
	mock_rclone *m = (mock_rclone *)ud;
	while (!m->stop) {
		int cfd = accept(m->listen_fd, NULL, NULL);
		if (cfd < 0) break;

		char req[2048];
		ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
		if (n <= 0) {
			close(cfd);
			continue;
		}
		req[n] = '\0';

		// Verify Basic Auth header ("hwpk:secretpass" -> "aHdwazpzZWNyZXRwYXNz").
		if (strstr(req, "Authorization: Basic aHdwazpzZWNyZXRwYXNz") == NULL) {
			const char *unauth = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			(void)send(cfd, unauth, strlen(unauth), 0);
			close(cfd);
			continue;
		}

		if (strstr(req, "GET /packs_manifest.json ") != NULL) {
			const char *body = "{\"packs\":[{\"name\":\"remote_01.hwpk\"}]}";
			char hdr[256];
			int hlen = snprintf(hdr, sizeof(hdr),
			                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
			                    "Content-Length: %zu\r\nConnection: close\r\n\r\n",
			                    strlen(body));
			(void)send(cfd, hdr, (size_t)hlen, 0);
			(void)send(cfd, body, strlen(body), 0);
		} else if (strstr(req, "GET /remote_01.hwpk ") != NULL) {
			const char *rh = strstr(req, "Range: bytes=");
			size_t r0 = 0;
			size_t r1 = m->pack_len - 1;
			int is_r = 0;
			if (rh) {
				unsigned long long a = 0;
				unsigned long long b = 0;
				if (sscanf(rh + 13, "%llu-%llu", &a, &b) == 2 && a < m->pack_len) {
					r0 = (size_t)a;
					r1 = (b < m->pack_len) ? (size_t)b : m->pack_len - 1;
					is_r = 1;
				}
			}
			size_t slen = r1 - r0 + 1;
			char hdr[256];
			int hlen = 0;
			if (is_r) {
				hlen = snprintf(hdr, sizeof(hdr),
				                "HTTP/1.1 206 Partial Content\r\n"
				                "Content-Range: bytes %zu-%zu/%zu\r\n"
				                "Content-Length: %zu\r\nConnection: close\r\n\r\n",
				                r0, r1, m->pack_len, slen);
			} else {
				hlen = snprintf(hdr, sizeof(hdr), "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
				                slen);
			}
			(void)send(cfd, hdr, (size_t)hlen, 0);
			(void)send(cfd, m->pack_data + r0, slen, 0);
		} else {
			const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			(void)send(cfd, nf, strlen(nf), 0);
		}
		close(cfd);
	}
	return NULL;
}

static void test_remote_loopback_range_fetch(void) {
	const char *p1 = "<roblox version=\"4\"><Item class=\"RemotePlace\"/></roblox>";
	const char *p2 = "REMOTE_BIN2";
	const char *as = "REMOTE_ASSET_BLOB";
	char asset_sha[65];
	size_t pack_len = 0;
	uint8_t *pack = build_sample_hwpk(p1, p2, as, &pack_len, asset_sha);

	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(lfd >= 0, "socket");
	int one = 1;
	setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = 0;
	CHECK(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0, "bind");
	CHECK(listen(lfd, 16) == 0, "listen");
	socklen_t salen = sizeof(sa);
	CHECK(getsockname(lfd, (struct sockaddr *)&sa, &salen) == 0, "getsockname");

	mock_rclone mr;
	memset(&mr, 0, sizeof(mr));
	mr.listen_fd = lfd;
	mr.port = ntohs(sa.sin_port);
	mr.pack_data = pack;
	mr.pack_len = pack_len;

	pthread_t tid;
	CHECK(pthread_create(&tid, NULL, mock_rclone_thread, &mr) == 0, "pthread_create");

	char arg[512];
	snprintf(arg, sizeof(arg), "remote=http://127.0.0.1:%u/ remote_user=hwpk remote_pass=secretpass",
	         (unsigned)mr.port);

	hw_app_registry *reg = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;

	char err[256] = "";
	CHECK(hw_app_registry_register(reg, hw_app_roblox_hwpk_serve_v1(), &host, err, sizeof(err)) == 0,
	      "register remote failed: %s", err);

	hw_app_http_resp resp;
	dispatch_req(reg, "/roblox/hwpk/health", NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"has_remote\":true") != NULL, "has_remote true");
	CHECK(strstr((const char *)resp.body, "\"pack_count\":1") != NULL, "1 remote pack mounted");
	CHECK(strstr((const char *)resp.body, "secretpass") == NULL, "remote_pass never leaked");
	hw_app_http_resp_free(&resp);

	dispatch_req(reg, "/roblox/hwpk/place/1818", NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, strlen(p1));
	CHECK(memcmp(resp.body, p1, strlen(p1)) == 0, "remote Range place 1818 matches");
	hw_app_http_resp_free(&resp);

	char apath[128];
	snprintf(apath, sizeof(apath), "/roblox/hwpk/asset/%s", asset_sha);
	dispatch_req(reg, apath, NULL, NULL, NULL, 0, &resp);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(resp.body_len, strlen(as));
	CHECK(memcmp(resp.body, as, strlen(as)) == 0, "remote Range asset matches");
	hw_app_http_resp_free(&resp);

	hw_app_registry_free(reg);
	mr.stop = 1;
	shutdown(lfd, SHUT_RDWR);
	close(lfd);
	pthread_join(tid, NULL);
	free(pack);
	printf("ok remote_loopback_range_fetch\n");
}

int main(void) {
	test_local_mmap_and_cache();
	test_range_auth_and_security();
	test_remote_loopback_range_fetch();
	printf("all roblox_hwpk_serve tests passed\n");
	return 0;
}
