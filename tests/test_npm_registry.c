/*
 * tests/test_npm_registry.c - Unit & RBAC tests for src/apps/npm_registry.c.
 */
#include "holywisp/app.h"
#include "holywisp/base64.h"
#include "holywisp/sha256.h"
#include "holywisp/sha512.h"

#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

static void hex_encode(const uint8_t *in, size_t n, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[i * 2] = hex[(in[i] >> 4) & 0xf];
		out[i * 2 + 1] = hex[in[i] & 0xf];
	}
	out[n * 2] = '\0';
}

static void sha256_hex(const char *s, char out[65]) {
	uint8_t d[HW_SHA256_LEN];
	hw_sha256(s, strlen(s), d);
	hex_encode(d, HW_SHA256_LEN, out);
}

static void make_sri(const void *data, size_t len, char hex_out[129], char sri_out[128]) {
	uint8_t d[HW_SHA512_LEN];
	hw_sha512(data, len, d);
	hex_encode(d, HW_SHA512_LEN, hex_out);
	char b64[HW_BASE64_LEN(HW_SHA512_LEN)];
	hw_base64_encode(d, HW_SHA512_LEN, b64, sizeof(b64));
	snprintf(sri_out, 128, "sha512-%s", b64);
}

static int write_text_file(const char *path, const char *content) {
	FILE *f = fopen(path, "wb");
	if (!f) return -1;
	size_t n = strlen(content);
	int ok = (fwrite(content, 1, n, f) == n);
	fclose(f);
	return ok ? 0 : -1;
}

static char *read_text_file(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz < 0) {
		fclose(f);
		return NULL;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t nr = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[nr] = '\0';
	return buf;
}

static int has_extra_hdr(const hw_app_http_resp *resp, const char *needle) {
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strstr(resp->extra_headers[i], needle) != NULL) return 1;
	}
	return 0;
}

static int dispatch(const hw_app_registry *reg, const char *method, const char *path, const char *query,
                    const hw_app_header *hdrs, size_t hc, const void *body, size_t body_len, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query ? query : "";
	req.host = "pm.eli.gift";
	req.client_ip = "203.0.113.7";
	req.headers = hdrs;
	req.header_count = hc;
	req.body = (const uint8_t *)body;
	req.body_len = body_len;
	hw_app_http_resp_init(resp);
	return hw_app_registry_dispatch_http(reg, &req, resp);
}

static void setup_env(char dir_out[256], hw_app_registry **reg_out) {
	snprintf(dir_out, 256, "/tmp/hw_npm_reg_test_%ld", (long)getpid());
	char cmd[512];
	snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s", dir_out, dir_out);
	CHECK_EQ(system(cmd), 0);

	char h_devbox[65], h_desktop[65], h_phone[65], h_laptop[65], h_snoot[65], h_revoked[65];
	sha256_hex("tok-vida-devbox", h_devbox);
	sha256_hex("tok-vida-desktop", h_desktop);
	sha256_hex("tok-vida-phone", h_phone);
	sha256_hex("tok-vida-laptop", h_laptop);
	sha256_hex("tok-snoot-mac", h_snoot);
	sha256_hex("tok-revoked", h_revoked);

	char acl[2048];
	snprintf(acl, sizeof(acl),
	         "# test acl\n"
	         "%s vida devbox k1 * 0\n"
	         "%s vida desktop k2 * 0\n"
	         "%s vida phone k3 * 0\n"
	         "%s vida laptop k4 * 0\n"
	         "%s snoot mac k5 fracital,@fracital/* 0\n"
	         "%s rhw laptop k6 * 1\n",
	         h_devbox, h_desktop, h_phone, h_laptop, h_snoot, h_revoked);
	char acl_path[512];
	snprintf(acl_path, sizeof(acl_path), "%s/acl.conf", dir_out);
	CHECK_EQ(write_text_file(acl_path, acl), 0);

	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = dir_out;
	char err[256] = "";
	CHECK_EQ(hw_app_registry_register(reg, hw_app_npm_registry_v1(), &host, err, sizeof(err)), 0);
	*reg_out = reg;
}

static void cleanup_env(const char *dir, hw_app_registry *reg) {
	hw_app_registry_free(reg);
	char cmd[512];
	snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
	if (system(cmd) != 0) {
		fprintf(stderr, "cleanup_env failed for %s\n", dir);
	}
}

static void test_ping_whoami_and_rbac(const hw_app_registry *reg) {
	hw_app_http_resp resp;

	CHECK_EQ(dispatch(reg, "GET", "/-/ping", NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(strcmp((const char *)resp.body, "{}"), 0);
	hw_app_http_resp_free(&resp);

	// Unauthenticated whoami -> 401
	CHECK_EQ(dispatch(reg, "GET", "/-/whoami", NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// Revoked token -> 401
	hw_app_header hrev = {"Authorization", "Bearer tok-revoked"};
	CHECK_EQ(dispatch(reg, "GET", "/-/whoami", NULL, &hrev, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// Valid vida:devbox -> 200
	hw_app_header hv = {"Authorization", "Bearer tok-vida-devbox"};
	CHECK_EQ(dispatch(reg, "GET", "/-/whoami", NULL, &hv, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"username\":\"vida:devbox\"") != NULL, "whoami vida:devbox");
	hw_app_http_resp_free(&resp);

	// Valid snoot:mac -> 200
	hw_app_header hs = {"Authorization", "Bearer tok-snoot-mac"};
	CHECK_EQ(dispatch(reg, "GET", "/-/whoami", NULL, &hs, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"username\":\"snoot:mac\"") != NULL, "whoami snoot:mac");
	hw_app_http_resp_free(&resp);

	// snoot:mac cannot prune (admin-only) -> 403
	CHECK_EQ(dispatch(reg, "POST", "/-/v1/prune", NULL, &hs, 1, "{}", 2, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);
}

static void test_publish_sri_visibility_and_sendfile(const hw_app_registry *reg) {
	hw_app_http_resp resp;
	hw_app_header hv = {"Authorization", "Bearer tok-vida-devbox"};
	hw_app_header hs = {"Authorization", "Bearer tok-snoot-mac"};

	const uint8_t tgz[] = "\x1f\x8b\x08\x00hello-world-tarball-payload-0123456789abcdef";
	size_t tgz_len = sizeof(tgz) - 1;
	char hex[129], sri[128];
	make_sri(tgz, tgz_len, hex, sri);
	char b64[HW_BASE64_LEN(sizeof(tgz))];
	hw_base64_encode(tgz, tgz_len, b64, sizeof(b64));

	// 1. SRI mismatch MUST return 422
	char bad_json[1024];
	snprintf(bad_json, sizeof(bad_json),
	         "{\"name\":\"privpkg\",\"dist-tags\":{\"latest\":\"1.0.0\"},"
	         "\"versions\":{\"1.0.0\":{\"name\":\"privpkg\",\"version\":\"1.0.0\","
	         "\"dist\":{\"integrity\":\"sha512-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==\"}}},"
	         "\"_attachments\":{\"privpkg-1.0.0.tgz\":{\"data\":\"%s\"}}}",
	         b64);
	hw_app_header hjson = {"Content-Type", "application/json"};
	hw_app_header hp_v[2] = {hv, hjson};
	CHECK_EQ(dispatch(reg, "PUT", "/privpkg", NULL, hp_v, 2, bad_json, strlen(bad_json), &resp), 1);
	CHECK_EQ(resp.status, 422);
	hw_app_http_resp_free(&resp);

	// 2. Body name mismatch MUST return 400
	char mismatch_json[1024];
	snprintf(mismatch_json, sizeof(mismatch_json),
	         "{\"name\":\"otherpkg\",\"dist-tags\":{\"latest\":\"1.0.0\"},"
	         "\"versions\":{\"1.0.0\":{\"name\":\"otherpkg\",\"version\":\"1.0.0\","
	         "\"dist\":{\"integrity\":\"%s\"}}},"
	         "\"_attachments\":{\"privpkg-1.0.0.tgz\":{\"data\":\"%s\"}}}",
	         sri, b64);
	CHECK_EQ(dispatch(reg, "PUT", "/privpkg", NULL, hp_v, 2, mismatch_json, strlen(mismatch_json), &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 3. Default visibility is private (JSON _attachments PUT)
	char ok_json[1024];
	snprintf(ok_json, sizeof(ok_json),
	         "{\"name\":\"privpkg\",\"dist-tags\":{\"latest\":\"1.0.0\"},"
	         "\"versions\":{\"1.0.0\":{\"name\":\"privpkg\",\"version\":\"1.0.0\","
	         "\"description\":\"private test pkg\",\"dist\":{\"integrity\":\"%s\"}}},"
	         "\"_attachments\":{\"privpkg-1.0.0.tgz\":{\"data\":\"%s\"}}}",
	         sri, b64);
	CHECK_EQ(dispatch(reg, "PUT", "/privpkg", NULL, hp_v, 2, ok_json, strlen(ok_json), &resp), 1);
	CHECK_EQ(resp.status, 201);
	CHECK(strstr((const char *)resp.body, "\"visibility\":\"private\"") != NULL, "default visibility private");
	hw_app_http_resp_free(&resp);

	// 4. Unauthenticated GET /privpkg -> 401
	CHECK_EQ(dispatch(reg, "GET", "/privpkg", NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 401);
	hw_app_http_resp_free(&resp);

	// 5. snoot:mac GET /privpkg -> 403 (hard scope wall)
	CHECK_EQ(dispatch(reg, "GET", "/privpkg", NULL, &hs, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	// 6. snoot:mac scope smuggling via %2f and .. -> rejected by dispatcher (0) or handler (400/403)
	int sm_r = dispatch(reg, "PUT", "/@fracital%2f..%2fprivpkg", NULL, &hs, 1, tgz, tgz_len, &resp);
	CHECK(sm_r == 0 || resp.status == 400 || resp.status == 403, "traversal smuggling rejected");
	hw_app_http_resp_free(&resp);

	// 7. Uppercase and trailing-dot package names rejected
	CHECK_EQ(dispatch(reg, "PUT", "/@Fracital/core", NULL, &hs, 1, tgz, tgz_len, &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);
	CHECK_EQ(dispatch(reg, "PUT", "/@fracital/core.", NULL, &hs, 1, tgz, tgz_len, &resp), 1);
	CHECK_EQ(resp.status, 400);
	hw_app_http_resp_free(&resp);

	// 8. vida:devbox GET /privpkg (abbreviated install-v1+json) -> 200, /_private/sha512/ URL, private headers
	hw_app_header habb = {"Accept", "application/vnd.npm.install-v1+json"};
	hw_app_header hg_v[2] = {hv, habb};
	CHECK_EQ(dispatch(reg, "GET", "/privpkg", NULL, hg_v, 2, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK_EQ(strcmp(resp.content_type, "application/vnd.npm.install-v1+json"), 0);
	CHECK(strstr((const char *)resp.body, "/_private/sha512/") != NULL, "private tarball url");
	CHECK(has_extra_hdr(&resp, "Cache-Control: private, no-store"), "private cache-control");
	CHECK(has_extra_hdr(&resp, "Vary: Authorization"), "private vary auth");
	hw_app_http_resp_free(&resp);

	// 9. Public tarball path MUST NOT serve private-only tarball -> 404
	char pub_path[256], priv_path[256];
	snprintf(pub_path, sizeof(pub_path), "/sha512/%c%c/%c%c/%s.tgz", hex[0], hex[1], hex[2], hex[3], hex);
	snprintf(priv_path, sizeof(priv_path), "/_private/sha512/%c%c/%c%c/%s.tgz", hex[0], hex[1], hex[2], hex[3], hex);
	CHECK_EQ(dispatch(reg, "GET", pub_path, NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 404);
	hw_app_http_resp_free(&resp);

	// 10. Private tarball via sendfile (file_fd >= 0), snoot:mac -> 403, vida -> 200, Range -> 206
	CHECK_EQ(dispatch(reg, "GET", priv_path, NULL, &hs, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 403);
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch(reg, "GET", priv_path, NULL, &hv, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.file_fd >= 0, "private sendfile fd");
	CHECK_EQ(resp.file_size, (uint64_t)tgz_len);
	CHECK(has_extra_hdr(&resp, "Cache-Control: private, no-store"), "private tgz cache-control");
	CHECK(has_extra_hdr(&resp, "Vary: Authorization"), "private tgz vary auth");
	hw_app_http_resp_free(&resp);

	hw_app_header hrange = {"Range", "bytes=4-13"};
	hw_app_header hpr[2] = {hv, hrange};
	CHECK_EQ(dispatch(reg, "GET", priv_path, NULL, hpr, 2, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 206);
	CHECK(resp.file_fd >= 0, "private range sendfile fd");
	CHECK_EQ(resp.file_size, 10u);
	CHECK(has_extra_hdr(&resp, "Content-Range: bytes 4-13/"), "content-range header");
	CHECK_EQ(lseek(resp.file_fd, 0, SEEK_CUR), 4);
	hw_app_http_resp_free(&resp);

	// 11. snoot:mac CAN publish public @fracital/core via raw binary PUT + %2f encoding
	const uint8_t tgz2[] = "\x1f\x8b\x08\x00fracital-core-public-bytes-99999";
	size_t tgz2_len = sizeof(tgz2) - 1;
	char hex2[129], sri2[128];
	make_sri(tgz2, tgz2_len, hex2, sri2);
	hw_app_header hpub[5] = {
	    hs,
	    {"Content-Type", "application/gzip"},
	    {"X-Npm-Version", "2.1.0"},
	    {"X-Npm-Visibility", "public"},
	    {"X-Npm-Integrity", sri2},
	};
	CHECK_EQ(dispatch(reg, "PUT", "/@fracital%2fcore", NULL, hpub, 5, tgz2, tgz2_len, &resp), 1);
	CHECK_EQ(resp.status, 201);
	CHECK(strstr((const char *)resp.body, "\"visibility\":\"public\"") != NULL, "public visibility");
	hw_app_http_resp_free(&resp);

	// 11b. Immutable version overwrite MUST return 409
	CHECK_EQ(dispatch(reg, "PUT", "/@fracital%2fcore", NULL, hpub, 5, tgz2, tgz2_len, &resp), 1);
	CHECK_EQ(resp.status, 409);
	hw_app_http_resp_free(&resp);

	// 11c. Invalid Ed25519 attestation signature MUST return 422
	hw_app_header hbad_att[8] = {
	    hs,
	    {"Content-Type", "application/gzip"},
	    {"X-Npm-Version", "2.2.0"},
	    {"X-Npm-Visibility", "public"},
	    {"X-Npm-Integrity", sri2},
	    {"X-Holysign-Ed25519", "00"},
	    {"X-Holysign-KeyId", "ci-1"},
	    {"X-Holysign-TreeSha512", hex2},
	};
	CHECK_EQ(dispatch(reg, "PUT", "/@fracital%2fcore", NULL, hbad_att, 8, tgz2, tgz2_len, &resp), 1);
	CHECK_EQ(resp.status, 422);
	hw_app_http_resp_free(&resp);

	// Public packument & tarball accessible without auth
	CHECK_EQ(dispatch(reg, "GET", "/@fracital/core", NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "/sha512/") != NULL, "public tarball url");
	CHECK(strstr((const char *)resp.body, "/_private/") == NULL, "no private url prefix");
	hw_app_http_resp_free(&resp);

	char pub2_path[256];
	snprintf(pub2_path, sizeof(pub2_path), "/sha512/%c%c/%c%c/%s.tgz", hex2[0], hex2[1], hex2[2], hex2[3], hex2);
	CHECK_EQ(dispatch(reg, "GET", pub2_path, NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(resp.file_fd >= 0, "public sendfile fd");
	CHECK(has_extra_hdr(&resp, "Cache-Control: public, max-age=31536000, immutable"), "public immutable cache");
	hw_app_http_resp_free(&resp);

	// HTML browser & JSON catalog & search
	CHECK_EQ(dispatch(reg, "GET", "/", NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "@fracital/core") != NULL, "html shows public");
	CHECK(strstr((const char *)resp.body, "privpkg") == NULL, "html hides private");
	CHECK(has_extra_hdr(&resp, "Referrer-Policy: no-referrer"), "html referrer-policy");
	hw_app_http_resp_free(&resp);

	hw_app_header hja = {"Accept", "application/json"};
	CHECK_EQ(dispatch(reg, "GET", "/", NULL, &hja, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"packages\":[") != NULL, "json catalog");
	hw_app_http_resp_free(&resp);

	CHECK_EQ(dispatch(reg, "GET", "/-/v1/search", "text=fracital&size=10", NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "@fracital/core") != NULL, "search finds fracital");
	hw_app_http_resp_free(&resp);

	// Dist-tags PUT/GET/DELETE
	CHECK_EQ(dispatch(reg, "PUT", "/-/package/@fracital%2fcore/dist-tags/next", NULL, &hs, 1, "\"2.1.0\"", 7, &resp),
	         1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);
	CHECK_EQ(dispatch(reg, "GET", "/-/package/@fracital%2fcore/dist-tags", NULL, NULL, 0, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"next\":\"2.1.0\"") != NULL, "dist-tag next set");
	hw_app_http_resp_free(&resp);
	CHECK_EQ(dispatch(reg, "DELETE", "/-/package/@fracital%2fcore/dist-tags/next", NULL, &hs, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	hw_app_http_resp_free(&resp);
}

static void test_prune_and_audit(const char *dir, const hw_app_registry *reg) {
	hw_app_http_resp resp;
	hw_app_header hv = {"Authorization", "Bearer tok-vida-devbox"};

	const uint8_t orphan[] = "orphan-blob-data";
	char ohex[129], osri[128];
	make_sri(orphan, sizeof(orphan) - 1, ohex, osri);
	char odir[512], opath[640];
	snprintf(odir, sizeof(odir), "%s/cas/sha512/%c%c/%c%c", dir, ohex[0], ohex[1], ohex[2], ohex[3]);
	char cmd[768];
	snprintf(cmd, sizeof(cmd), "mkdir -p %s", odir);
	CHECK_EQ(system(cmd), 0);
	snprintf(opath, sizeof(opath), "%s/%s.tgz", odir, ohex);
	CHECK_EQ(write_text_file(opath, "orphan-blob-data"), 0);
	struct utimbuf ut = {1000, 1000};
	CHECK_EQ(utime(opath, &ut), 0);

	CHECK_EQ(dispatch(reg, "POST", "/-/v1/prune", "keep_versions=3", &hv, 1, NULL, 0, &resp), 1);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "\"pruned_blobs\":1") != NULL, "pruned orphan");
	hw_app_http_resp_free(&resp);
	CHECK(access(opath, F_OK) != 0, "orphan deleted");

	char apath[512];
	snprintf(apath, sizeof(apath), "%s/audit.jsonl", dir);
	char *audit = read_text_file(apath);
	CHECK(audit != NULL, "audit file exists");
	CHECK(strstr(audit, "\"user\":\"vida\"") != NULL, "audit vida");
	CHECK(strstr(audit, "\"device\":\"devbox\"") != NULL, "audit devbox");
	CHECK(strstr(audit, "\"user\":\"snoot\"") != NULL, "audit snoot");
	CHECK(strstr(audit, "\"device\":\"mac\"") != NULL, "audit mac");
	CHECK(strstr(audit, "\"action\":\"publish\"") != NULL, "audit publish");
	CHECK(strstr(audit, "\"action\":\"private-GET\"") != NULL, "audit private-GET");
	CHECK(strstr(audit, "\"action\":\"prune\"") != NULL, "audit prune");
	CHECK(strstr(audit, "\"status\":403") != NULL, "audit 403");
	free(audit);
}

int main(void) {
	char dir[256];
	hw_app_registry *reg = NULL;
	setup_env(dir, &reg);
	test_ping_whoami_and_rbac(reg);
	test_publish_sri_visibility_and_sendfile(reg);
	test_prune_and_audit(dir, reg);
	cleanup_env(dir, reg);
	printf("ok test_npm_registry\n");
	return 0;
}
