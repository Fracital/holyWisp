#include "holywisp/hw.h"

#include "server/vendor_assets.h"
#include "test.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static void mk_dir(const char *path) {
	if (mkdir(path, 0755) != 0 && errno != EEXIST) {
		CHECK(0, "mkdir %s failed: %s", path, strerror(errno));
	}
}

static void write_file_str(const char *path, const char *data) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "fopen %s failed: %s", path, strerror(errno));
	size_t n = strlen(data);
	CHECK_EQ(fwrite(data, 1, n, f), n);
	fclose(f);
}

static void read_fd_str(int fd, char *buf, size_t cap) {
	ssize_t n = read(fd, buf, cap - 1);
	CHECK(n >= 0, "read fd failed: %s", strerror(errno));
	buf[n] = '\0';
}

static void rm_tree_best_effort(const char *root) {
	// Only removes our known mock layout created by the test.
	char p[512];
	static const char *const files[] = {
	    "versions.json",
	    "outside.txt",
	    "scramjet/scramjet.all.js",
	    "scramjet/scramjet.all.js.zst",
	    "scramjet/scramjet.all.js.br",
	    "scramjet/scramjet.all.js.gz",
	    "scramjet/scramjet.worker.js",
	    "scramjet/sw.js",
	    "scramjet/escape.js",
	    "epoxy/index.mjs",
	    "epoxy/index.mjs.br",
	    "bare-mux/index.mjs",
	    "libcurl/libcurl.wasm",
	    "libcurl/libcurl.wasm.zst",
	    "libcurl/libcurl.wasm.br",
	};
	for (size_t i = 0; i < HW_ARRAY_LEN(files); i++) {
		snprintf(p, sizeof(p), "%s/%s", root, files[i]);
		unlink(p);
	}
	static const char *const dirs[] = {"scramjet", "epoxy", "bare-mux", "libcurl"};
	for (size_t i = 0; i < HW_ARRAY_LEN(dirs); i++) {
		snprintf(p, sizeof(p), "%s/%s", root, dirs[i]);
		rmdir(p);
	}
	rmdir(root);
}

static void setup_mock_store(char *root, size_t cap) {
	hw_test_tmp(root, cap, "hw-vendor");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed: %s", strerror(errno));

	char p[512];
	snprintf(p, sizeof(p), "%s/scramjet", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/epoxy", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/bare-mux", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/libcurl", root);
	mk_dir(p);

	snprintf(p, sizeof(p), "%s/scramjet/scramjet.all.js", root);
	write_file_str(p, "/* scramjet identity */");
	snprintf(p, sizeof(p), "%s/scramjet/scramjet.all.js.zst", root);
	write_file_str(p, "ZST_SCRAMJET");
	snprintf(p, sizeof(p), "%s/scramjet/scramjet.all.js.br", root);
	write_file_str(p, "BR_SCRAMJET");
	snprintf(p, sizeof(p), "%s/scramjet/scramjet.all.js.gz", root);
	write_file_str(p, "GZ_SCRAMJET");

	snprintf(p, sizeof(p), "%s/scramjet/scramjet.worker.js", root);
	write_file_str(p, "/* scramjet sw */");
	snprintf(p, sizeof(p), "%s/scramjet/sw.js", root);
	write_file_str(p, "/* sw */");

	snprintf(p, sizeof(p), "%s/epoxy/index.mjs", root);
	write_file_str(p, "export const epoxy = 1;");
	snprintf(p, sizeof(p), "%s/epoxy/index.mjs.br", root);
	write_file_str(p, "BR_EPOXY");

	snprintf(p, sizeof(p), "%s/bare-mux/index.mjs", root);
	write_file_str(p, "export const baremux = 1;");

	snprintf(p, sizeof(p), "%s/libcurl/libcurl.wasm", root);
	write_file_str(p, "\x01WASM_RAW");
	snprintf(p, sizeof(p), "%s/libcurl/libcurl.wasm.zst", root);
	write_file_str(p, "ZST_WASM");
	snprintf(p, sizeof(p), "%s/libcurl/libcurl.wasm.br", root);
	write_file_str(p, "BR_WASM");

	snprintf(p, sizeof(p), "%s/outside.txt", root);
	write_file_str(p, "SECRET_OUTSIDE");
	char link_path[512];
	snprintf(link_path, sizeof(link_path), "%s/scramjet/escape.js", root);
	CHECK_EQ(symlink(p, link_path), 0);

	snprintf(p, sizeof(p), "%s/versions.json", root);
	write_file_str(p, "{\n"
	                  "  \"scramjet\": {\"version\": \"2.0.1\", \"updated_at\": 1734200001},\n"
	                  "  \"epoxy\": {\"version\": \"2.1.28\", \"updated_at\": 1734200002},\n"
	                  "  \"bare-mux\": {\"version\": \"2.1.7\", \"updated_at\": 1734200003},\n"
	                  "  \"libcurl\": {\"version\": \"1.5.0\", \"updated_at\": 1734200004}\n"
	                  "}\n");
}

static void test_match_and_mime(void) {
	char root[256];
	setup_mock_store(root, sizeof(root));

	char err[256];
	hw_vendor_store *vs = hw_vendor_store_load(root, err, sizeof(err));
	CHECK(vs != NULL, "load failed: %s", err);

	// Exercise atomic ref/unref before using the store.
	CHECK(hw_vendor_store_ref(vs) == vs, "ref returns store");
	hw_vendor_store_unref(vs);

	hw_static_target tgt;
	char body[128];

	// /scram/scramjet.all.js identity
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/scramjet.all.js", NULL, &tgt), 1);
	CHECK_EQ(tgt.status, 200);
	CHECK(tgt.fd >= 0, "valid fd");
	CHECK_STR(tgt.content_type, "application/javascript; charset=utf-8");
	CHECK(tgt.content_encoding == NULL, "identity encoding");
	CHECK_STR(tgt.cache_control, "public, max-age=31536000, immutable");
	CHECK_EQ(tgt.vary_encoding, 1);
	CHECK(strncmp(tgt.etag, "W/\"", 3) == 0, "weak etag");
	read_fd_str(tgt.fd, body, sizeof(body));
	CHECK_STR(body, "/* scramjet identity */");
	close(tgt.fd);

	// /epoxy/index.mjs
	CHECK_EQ(hw_vendor_match_path(vs, "/epoxy/index.mjs", "", &tgt), 1);
	CHECK_STR(tgt.content_type, "application/javascript; charset=utf-8");
	CHECK_STR(tgt.cache_control, "public, max-age=31536000, immutable");
	close(tgt.fd);

	// /baremux/index.mjs
	CHECK_EQ(hw_vendor_match_path(vs, "/baremux/index.mjs", NULL, &tgt), 1);
	CHECK_STR(tgt.content_type, "application/javascript; charset=utf-8");
	close(tgt.fd);

	// /libcurl/libcurl.wasm -> application/wasm
	CHECK_EQ(hw_vendor_match_path(vs, "/libcurl/libcurl.wasm", NULL, &tgt), 1);
	CHECK_STR(tgt.content_type, "application/wasm");
	CHECK_STR(tgt.cache_control, "public, max-age=31536000, immutable");
	close(tgt.fd);

	// Custom mount aliases + query string stripping
	CHECK_EQ(hw_vendor_match_path(vs, "/vendor/scramjet/scramjet.all.js?v=1", NULL, &tgt), 1);
	close(tgt.fd);
	CHECK_EQ(hw_vendor_match_path(vs, "/libs/scramjet/scramjet.all.js", NULL, &tgt), 1);
	close(tgt.fd);
	CHECK_EQ(hw_vendor_match_path(vs, "/vendor/libcurl/libcurl.wasm", NULL, &tgt), 1);
	CHECK_STR(tgt.content_type, "application/wasm");
	close(tgt.fd);

	hw_vendor_store_unref(vs);
	rm_tree_best_effort(root);
}

static void test_compression_negotiation(void) {
	char root[256];
	setup_mock_store(root, sizeof(root));

	char err[256];
	hw_vendor_store *vs = hw_vendor_store_load(root, err, sizeof(err));
	CHECK(vs != NULL, "load failed: %s", err);

	hw_static_target tgt;
	char body[128];

	// Safari: Accept-Encoding: gzip, deflate, br -> must get .br, NOT .zst.
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/scramjet.all.js", "gzip, deflate, br", &tgt), 1);
	CHECK(tgt.content_encoding != NULL, "br encoding");
	CHECK_STR(tgt.content_encoding, "br");
	read_fd_str(tgt.fd, body, sizeof(body));
	CHECK_STR(body, "BR_SCRAMJET");
	close(tgt.fd);

	// Chrome: Accept-Encoding: zstd, br, gzip -> gets .zst.
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/scramjet.all.js", "zstd, br, gzip", &tgt), 1);
	CHECK(tgt.content_encoding != NULL, "zst encoding");
	CHECK_STR(tgt.content_encoding, "zstd");
	read_fd_str(tgt.fd, body, sizeof(body));
	CHECK_STR(body, "ZST_SCRAMJET");
	close(tgt.fd);

	// q=0 disables zstd, falls back to br.
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/scramjet.all.js", "zstd;q=0, br;q=0.8, gzip", &tgt), 1);
	CHECK_STR(tgt.content_encoding, "br");
	close(tgt.fd);

	// gzip only
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/scramjet.all.js", "gzip", &tgt), 1);
	CHECK_STR(tgt.content_encoding, "gzip");
	read_fd_str(tgt.fd, body, sizeof(body));
	CHECK_STR(body, "GZ_SCRAMJET");
	close(tgt.fd);

	// wasm with zstd
	CHECK_EQ(hw_vendor_match_path(vs, "/libcurl/libcurl.wasm", "gzip, br, zstd", &tgt), 1);
	CHECK_STR(tgt.content_type, "application/wasm");
	CHECK_STR(tgt.content_encoding, "zstd");
	read_fd_str(tgt.fd, body, sizeof(body));
	CHECK_STR(body, "ZST_WASM");
	close(tgt.fd);

	hw_vendor_store_unref(vs);
	rm_tree_best_effort(root);
}

static void test_service_worker_cache_control(void) {
	char root[256];
	setup_mock_store(root, sizeof(root));

	char err[256];
	hw_vendor_store *vs = hw_vendor_store_load(root, err, sizeof(err));
	CHECK(vs != NULL, "load failed: %s", err);

	hw_static_target tgt;

	CHECK_EQ(hw_vendor_match_path(vs, "/scram/scramjet.worker.js", NULL, &tgt), 1);
	CHECK_STR(tgt.content_type, "application/javascript; charset=utf-8");
	CHECK_STR(tgt.cache_control, "public, max-age=300, must-revalidate");
	close(tgt.fd);

	CHECK_EQ(hw_vendor_match_path(vs, "/scram/sw.js", NULL, &tgt), 1);
	CHECK_STR(tgt.cache_control, "public, max-age=300, must-revalidate");
	close(tgt.fd);

	hw_vendor_store_unref(vs);
	rm_tree_best_effort(root);
}

static void test_traversal_and_fallthrough(void) {
	char root[256];
	setup_mock_store(root, sizeof(root));

	char err[256];
	hw_vendor_store *vs = hw_vendor_store_load(root, err, sizeof(err));
	CHECK(vs != NULL, "load failed: %s", err);

	hw_static_target tgt;

	// Path traversal and bad encoding rejections (-1)
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/../etc/passwd", NULL, &tgt), -1);
	CHECK_EQ(tgt.fd, -1);
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/%2e%2e/etc/passwd", NULL, &tgt), -1);
	CHECK_EQ(tgt.fd, -1);
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/%2E%2E/versions.json", NULL, &tgt), -1);
	CHECK_EQ(tgt.fd, -1);
	CHECK_EQ(hw_vendor_match_path(vs, "/../etc/passwd", NULL, &tgt), -1);
	CHECK_EQ(tgt.fd, -1);
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/bad%00.js", NULL, &tgt), -1);
	CHECK_EQ(tgt.fd, -1);

	// Symlink escape outside package root (-1)
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/escape.js", NULL, &tgt), -1);
	CHECK_EQ(tgt.fd, -1);

	// Non-vendor paths fall through cleanly (0)
	CHECK_EQ(hw_vendor_match_path(vs, "/index.html", NULL, &tgt), 0);
	CHECK_EQ(tgt.fd, -1);
	CHECK_EQ(hw_vendor_match_path(vs, "/assets/app.js", NULL, &tgt), 0);
	CHECK_EQ(tgt.fd, -1);

	// Missing file under a vendor prefix falls through cleanly (0)
	CHECK_EQ(hw_vendor_match_path(vs, "/scram/missing.js", NULL, &tgt), 0);
	CHECK_EQ(tgt.fd, -1);

	// Missing base directory loads an empty store and falls through cleanly (0)
	hw_vendor_store *empty = hw_vendor_store_load("/tmp/holywisp-nonexistent-vendor-dir-999999", err, sizeof(err));
	CHECK(empty != NULL, "missing dir should load empty store");
	CHECK_EQ(hw_vendor_match_path(empty, "/scram/scramjet.all.js", NULL, &tgt), 0);
	CHECK_EQ(tgt.fd, -1);
	hw_vendor_store_unref(empty);

	hw_vendor_store_unref(vs);
	rm_tree_best_effort(root);
}

static void test_status_and_update_validation(void) {
	char root[256];
	setup_mock_store(root, sizeof(root));

	char err[256];
	hw_vendor_store *vs = hw_vendor_store_load(root, err, sizeof(err));
	CHECK(vs != NULL, "load failed: %s", err);

	char json[2048];
	int n = hw_vendor_status(vs, json, sizeof(json));
	CHECK(n > 0, "status returned %d", n);
	CHECK(hw_test_json_valid(json), "status JSON invalid: %s", json);
	CHECK(strstr(json, "\"name\":\"scramjet\"") != NULL, "has scramjet");
	CHECK(strstr(json, "\"version\":\"2.0.1\"") != NULL, "has scramjet version");
	CHECK(strstr(json, "\"updated_at\":1734200001") != NULL, "has scramjet updated_at");
	CHECK(strstr(json, "\"name\":\"epoxy\"") != NULL, "has epoxy");
	CHECK(strstr(json, "\"version\":\"2.1.28\"") != NULL, "has epoxy version");
	CHECK(strstr(json, "\"name\":\"bare-mux\"") != NULL, "has bare-mux");
	CHECK(strstr(json, "\"version\":\"2.1.7\"") != NULL, "has bare-mux version");
	CHECK(strstr(json, "\"name\":\"libcurl\"") != NULL, "has libcurl");
	CHECK(strstr(json, "\"version\":\"1.5.0\"") != NULL, "has libcurl version");
	CHECK(strstr(json, "\"files\":3") != NULL, "scramjet logical file count is 3");

	// Tiny buffer fails cleanly
	char tiny[16];
	CHECK_EQ(hw_vendor_status(vs, tiny, sizeof(tiny)), -1);

	// Unknown package filter is rejected without network access
	CHECK_EQ(hw_vendor_update(root, "nonexistent-pkg", err, sizeof(err)), -1);
	CHECK(strstr(err, "unknown vendor package") != NULL, "err message: %s", err);

	hw_vendor_store_unref(vs);
	rm_tree_best_effort(root);
}

int main(void) {
	RUN(test_match_and_mime);
	RUN(test_compression_negotiation);
	RUN(test_service_worker_cache_control);
	RUN(test_traversal_and_fallthrough);
	RUN(test_status_and_update_validation);
	return 0;
}
