#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/server.h"

#include "server/site.h"
#include "test.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>

static void write_file_str(const char *path, const char *data) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "fopen %s failed: %s", path, strerror(errno));
	size_t n = strlen(data);
	CHECK_EQ(fwrite(data, 1, n, f), n);
	fclose(f);
}

static void mk_dir(const char *path) {
	if (mkdir(path, 0755) != 0 && errno != EEXIST) {
		CHECK(0, "mkdir %s failed: %s", path, strerror(errno));
	}
}

static int http_raw(uint16_t port, const char *req, char *resp, size_t cap) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		close(fd);
		return -1;
	}
	size_t rlen = strlen(req);
	ssize_t sent = send(fd, req, rlen, 0);
	if (sent != (ssize_t)rlen) {
		close(fd);
		return -1;
	}
	if (!resp || cap == 0) {
		close(fd);
		return -1;
	}
	size_t off = 0;
	while (off + 1 < cap) {
		ssize_t n = recv(fd, resp + off, cap - 1 - off, 0);
		if (n <= 0) break;
		off += (size_t)n;
	}
	if (off >= cap) off = cap - 1;
	resp[off] = '\0';
	close(fd);
	return (int)off;
}

static int recv_http_cl_response(int fd, char *resp, size_t cap) {
	if (!resp || cap == 0) return -1;
	size_t off = 0;
	size_t need = 0;
	while (off + 1 < cap) {
		ssize_t n = recv(fd, resp + off, cap - 1 - off, 0);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		off += (size_t)n;
		resp[off] = '\0';
		if (need == 0) {
			const char *hend = strstr(resp, "\r\n\r\n");
			if (hend) {
				size_t hlen = (size_t)(hend - resp) + 4;
				const char *cl = strstr(resp, "Content-Length: ");
				size_t blen = (cl && cl < hend) ? (size_t)strtoull(cl + 16, NULL, 10) : 0;
				need = hlen + blen;
			}
		}
		if (need > 0 && off >= need) break;
	}
	resp[off] = '\0';
	return (need > 0 && off >= need) ? (int)off : -1;
}

static void test_glob_and_mime(void) {
	CHECK(hw_site_glob_match("/_astro/*", "/_astro/app.1234.js"), "glob prefix star");
	CHECK(hw_site_glob_match("*.wasm", "/pkg/game.wasm"), "glob suffix star");
	CHECK(hw_site_glob_match("/a?c", "/abc"), "glob question mark");
	CHECK(!hw_site_glob_match("/a?c", "/abbc"), "glob question mark length");
	CHECK(!hw_site_glob_match("/_astro/*", "/assets/app.js"), "glob mismatch");

	CHECK(strcmp(hw_mime_type("index.html"), "text/html; charset=utf-8") == 0, "mime html");
	CHECK(strcmp(hw_mime_type("app.mjs"), "application/javascript; charset=utf-8") == 0, "mime mjs");
	CHECK(strcmp(hw_mime_type("engine.wasm"), "application/wasm") == 0, "mime wasm");
	CHECK(strcmp(hw_mime_type("font.woff2"), "font/woff2") == 0, "mime woff2");
	CHECK(strcmp(hw_mime_type("photo.avif"), "image/avif") == 0, "mime avif");
	CHECK(strcmp(hw_mime_type("PHOTO.AVIF"), "image/avif") == 0, "mime avif uppercase");
	CHECK(strcmp(hw_mime_type("hero.jxl"), "image/jxl") == 0, "mime jxl");
	CHECK(strcmp(hw_mime_type("live.m3u8"), "application/vnd.apple.mpegurl") == 0, "mime m3u8");
	CHECK(strcmp(hw_mime_type("voice.opus"), "audio/opus") == 0, "mime opus");
	CHECK(strcmp(hw_mime_type("mesh.glb"), "model/gltf-binary") == 0, "mime glb");
	CHECK(strcmp(hw_mime_type("disk.vds.br"), "application/octet-stream") == 0, "mime vds.br");
	CHECK(strcmp(hw_mime_type("archive.zst"), "application/zstd") == 0, "mime zst");
	CHECK(strcmp(hw_mime_type("README"), "application/octet-stream") == 0, "mime unknown");

	CHECK(hw_etag_matches("W/\"10-20\"", "W/\"10-20\""), "etag weak exact");
	CHECK(hw_etag_matches("\"10-20\"", "W/\"10-20\""), "etag strong matches weak");
	CHECK(hw_etag_matches("\"aa\", W/\"10-20\", \"bb\"", "W/\"10-20\""), "etag list");
	CHECK(hw_etag_matches("*", "W/\"10-20\""), "etag star");
	CHECK(!hw_etag_matches("\"99-99\"", "W/\"10-20\""), "etag mismatch");
}

static void test_site_e2e(void) {
	char tmpdir[128];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/holywisp_site_test_%d", (int)getpid());
	mk_dir(tmpdir);

	char astro_root[200], astro_sub[220], astro_about[220], spa_root[200], spa_assets[220];
	char astro_git[220], astro_dir[220], astro_wk[220], astro_acme[240], outside_dir[220], link_dir[220];
	char astro_conf[240], spa_conf[240], path[300];

	snprintf(astro_root, sizeof(astro_root), "%s/astro", tmpdir);
	snprintf(astro_sub, sizeof(astro_sub), "%s/_astro", astro_root);
	snprintf(astro_about, sizeof(astro_about), "%s/about", astro_root);
	snprintf(astro_git, sizeof(astro_git), "%s/.git", astro_root);
	snprintf(astro_dir, sizeof(astro_dir), "%s/dir", astro_root);
	snprintf(astro_wk, sizeof(astro_wk), "%s/.well-known", astro_root);
	snprintf(astro_acme, sizeof(astro_acme), "%s/acme-challenge", astro_wk);
	snprintf(outside_dir, sizeof(outside_dir), "%s/outside", tmpdir);
	snprintf(link_dir, sizeof(link_dir), "%s/linkdir", astro_root);
	mk_dir(astro_root);
	mk_dir(astro_sub);
	mk_dir(astro_about);
	mk_dir(astro_git);
	mk_dir(astro_dir);
	mk_dir(astro_wk);
	mk_dir(astro_acme);
	mk_dir(outside_dir);
	CHECK(symlink(outside_dir, link_dir) == 0, "symlink %s -> %s failed: %s", link_dir, outside_dir, strerror(errno));

	snprintf(path, sizeof(path), "%s/HEAD", astro_git);
	write_file_str(path, "ref: refs/heads/master\n");
	snprintf(path, sizeof(path), "%s/.env", astro_root);
	write_file_str(path, "SECRET=1\n");
	snprintf(path, sizeof(path), "%s/.secret", astro_dir);
	write_file_str(path, "TOP_SECRET\n");
	snprintf(path, sizeof(path), "%s/tok", astro_acme);
	write_file_str(path, "ACME_TOKEN_OK");
	snprintf(path, sizeof(path), "%s/secret.txt", outside_dir);
	write_file_str(path, "OUTSIDE_SECRET");
	snprintf(path, sizeof(path), "%s/disk.vds.br", astro_root);
	write_file_str(path, "RAW_VDS_BROTLI_BYTES");
	snprintf(path, sizeof(path), "%s/disk.vds.br.gz", astro_root);
	write_file_str(path, "SHOULD_NOT_SERVE_SIDECAR");
	snprintf(path, sizeof(path), "%s/game.framework.js.br", astro_root);
	write_file_str(path, "UNITY_JS_BR");
	snprintf(path, sizeof(path), "%s/game.wasm.br", astro_root);
	write_file_str(path, "UNITY_WASM_BR");
	snprintf(path, sizeof(path), "%s/game.data.br", astro_root);
	write_file_str(path, "UNITY_DATA_BR");

	snprintf(path, sizeof(path), "%s/index.html", astro_root);
	write_file_str(path, "<h1>astro home</h1>");
	snprintf(path, sizeof(path), "%s/index.html", astro_about);
	write_file_str(path, "<h1>about page</h1>");
	snprintf(path, sizeof(path), "%s/404.html", astro_root);
	write_file_str(path, "<h1>custom astro 404</h1>");
	snprintf(path, sizeof(path), "%s/app.abc.js", astro_sub);
	write_file_str(path, "console.log('raw');");
	snprintf(path, sizeof(path), "%s/app.abc.js.gz", astro_sub);
	write_file_str(path, "GZIP_PAYLOAD");
	snprintf(path, sizeof(path), "%s/app.abc.js.br", astro_sub);
	write_file_str(path, "BROTLI_PAYLOAD");
	snprintf(path, sizeof(path), "%s/app.abc.js.zst", astro_sub);
	write_file_str(path, "ZSTD_PAYLOAD");
	snprintf(path, sizeof(path), "%s/clip.mp4", astro_root);
	write_file_str(path, "0123456789ABCDEF");

	snprintf(spa_root, sizeof(spa_root), "%s/spa", tmpdir);
	snprintf(spa_assets, sizeof(spa_assets), "%s/assets", spa_root);
	mk_dir(spa_root);
	mk_dir(spa_assets);
	snprintf(path, sizeof(path), "%s/index.html", spa_root);
	write_file_str(path, "<div id=app>spa</div>");
	snprintf(path, sizeof(path), "%s/main.js", spa_assets);
	write_file_str(path, "export default 1;");

	snprintf(astro_conf, sizeof(astro_conf), "%s/astro.conf", tmpdir);
	{
		char cfg_txt[1024];
		snprintf(cfg_txt, sizeof(cfg_txt),
		         "name = astro-app\n"
		         "host = astro.local\n"
		         "host = *.astro.local\n"
		         "root = %s\n"
		         "mode = auto\n"
		         "coop = same-origin\n"
		         "coep = require-corp\n"
		         "hsts = max-age=31536000; includeSubDomains\n"
		         "cors-origin = *\n"
		         "header = X-App: holywisp-astro\n"
		         "route = =/old redirect301 /about\n"
		         "route = /wisp wisp\n",
		         astro_root);
		write_file_str(astro_conf, cfg_txt);
	}

	snprintf(spa_conf, sizeof(spa_conf), "%s/spa.conf", tmpdir);
	{
		char cfg_txt[1024];
		snprintf(cfg_txt, sizeof(cfg_txt),
		         "name = spa-app\n"
		         "host = spa.local\n"
		         "root = %s\n"
		         "mode = auto\n",
		         spa_root);
		write_file_str(spa_conf, cfg_txt);
	}

	// Unit-check site loading, mode auto-detection and vhost matching.
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 2;
	cfg.log_level = HW_LOG_ERROR;
	snprintf(cfg.site_configs[0], sizeof(cfg.site_configs[0]), "%s", astro_conf);
	snprintf(cfg.site_configs[1], sizeof(cfg.site_configs[1]), "%s", spa_conf);
	cfg.site_config_count = 2;

	char err[256];
	hw_site_table *tbl = hw_site_table_load(&cfg, err, sizeof(err));
	CHECK(tbl != NULL, "hw_site_table_load failed: %s", err);
	CHECK_EQ(tbl->count, 2);
	CHECK_EQ(tbl->sites[0].mode, HW_SITE_ASTRO);
	CHECK_EQ(tbl->sites[1].mode, HW_SITE_SPA);
	CHECK(hw_site_match_host(tbl, "ASTRO.LOCAL:8080") == &tbl->sites[0], "vhost case+port");
	CHECK(hw_site_match_host(tbl, "sub.astro.local") == &tbl->sites[0], "vhost wildcard");
	CHECK(hw_site_match_host(tbl, "spa.local") == &tbl->sites[1], "vhost spa");
	CHECK(hw_site_match_host(tbl, "unknown.local") == NULL, "vhost miss");
	hw_site_table_unref(tbl);

	// Start real server and test HTTP/1.1 serving end-to-end.
	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "hw_server_new failed");
	CHECK_EQ(hw_server_start(srv), 0);
	uint16_t port = hw_server_port(srv);
	char resp[4096];

	// 1. Astro root + security headers.
	CHECK(http_raw(port, "GET / HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp)) > 0,
	      "GET /");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 OK: %s", resp);
	CHECK(strstr(resp, "Cross-Origin-Opener-Policy: same-origin") != NULL, "COOP header");
	CHECK(strstr(resp, "Cross-Origin-Embedder-Policy: require-corp") != NULL, "COEP header");
	CHECK(strstr(resp, "Strict-Transport-Security: max-age=31536000; includeSubDomains") != NULL, "HSTS header");
	CHECK(strstr(resp, "X-App: holywisp-astro") != NULL, "custom header");
	CHECK(strstr(resp, "<h1>astro home</h1>") != NULL, "astro index body");

	// 2. Astro clean URL /about -> /about/index.html.
	CHECK(http_raw(port, "GET /about HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp)) >
	          0,
	      "GET /about");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "about 200");
	CHECK(strstr(resp, "<h1>about page</h1>") != NULL, "about body");

	// 3. Precompressed .zst negotiation + immutable Cache-Control + ETag -> 304.
	CHECK(
	    http_raw(
	        port,
	        "GET /_astro/app.abc.js HTTP/1.1\r\nHost: astro.local\r\nAccept-Encoding: gzip, zstd\r\nConnection: close\r\n\r\n",
	        resp, sizeof(resp)) > 0,
	    "GET zst asset");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "asset 200");
	CHECK(strstr(resp, "Content-Encoding: zstd") != NULL, "zstd selected");
	CHECK(strstr(resp, "Cache-Control: public, max-age=31536000, immutable") != NULL, "immutable cache");
	CHECK(strstr(resp, "ZSTD_PAYLOAD") != NULL, "zstd body");
	const char *et = strstr(resp, "ETag: ");
	CHECK(et != NULL, "ETag present");
	char etag[64];
	const char *et_end = strstr(et + 6, "\r\n");
	size_t et_len = (size_t)(et_end - (et + 6));
	memcpy(etag, et + 6, et_len);
	etag[et_len] = '\0';

	char inm_req[512];
	snprintf(
	    inm_req, sizeof(inm_req),
	    "GET /_astro/app.abc.js HTTP/1.1\r\nHost: astro.local\r\nAccept-Encoding: zstd\r\nIf-None-Match: %s\r\nConnection: close\r\n\r\n",
	    etag);
	CHECK(http_raw(port, inm_req, resp, sizeof(resp)) > 0, "GET 304");
	CHECK(strstr(resp, "HTTP/1.1 304 Not Modified") != NULL, "304 Not Modified: %s", resp);

	// 4. Astro custom 404.html.
	CHECK(http_raw(port, "GET /nope HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp)) >
	          0,
	      "GET 404");
	CHECK(strstr(resp, "HTTP/1.1 404 Not Found") != NULL, "404 status");
	CHECK(strstr(resp, "<h1>custom astro 404</h1>") != NULL, "custom 404 body");

	// 5. Redirect route.
	CHECK(http_raw(port, "GET /old HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp)) > 0,
	      "GET /old");
	CHECK(strstr(resp, "HTTP/1.1 301 Moved Permanently") != NULL, "301 status");
	CHECK(strstr(resp, "Location: /about") != NULL, "301 Location");

	// 6. CORS preflight.
	CHECK(
	    http_raw(port,
	             "OPTIONS / HTTP/1.1\r\nHost: astro.local\r\nOrigin: https://example.com\r\nConnection: close\r\n\r\n",
	             resp, sizeof(resp)) > 0,
	    "OPTIONS");
	CHECK(strstr(resp, "HTTP/1.1 204 No Content") != NULL, "204 preflight");
	CHECK(strstr(resp, "Access-Control-Allow-Origin: *") != NULL, "CORS allow origin");

	// 7. SPA fallback on second vhost + 404 for missing /assets/ file.
	CHECK(http_raw(port, "GET /dashboard/settings HTTP/1.1\r\nHost: spa.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "SPA route");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "SPA fallback 200");
	CHECK(strstr(resp, "<div id=app>spa</div>") != NULL, "SPA index body");

	CHECK(http_raw(port, "GET /assets/missing.js HTTP/1.1\r\nHost: spa.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "SPA missing asset");
	CHECK(strstr(resp, "HTTP/1.1 404 Not Found") != NULL, "SPA missing asset 404");

	// 8. Built-in /health still works.
	CHECK(http_raw(port, "GET /health HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp)) >
	          0,
	      "GET /health");
	CHECK(strstr(resp, "{\"status\":\"ok\"}") != NULL, "health ok");

	// 9. Path traversal rejected with 400.
	CHECK(http_raw(port, "GET /%2e%2e/astro.conf HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "traversal");
	CHECK(strstr(resp, "HTTP/1.1 400 Bad Request") != NULL, "traversal 400: %s", resp);

	// 10. Safari Accept-Encoding ("gzip, deflate, br") never gets zstd, falls back to .br.
	CHECK(
	    http_raw(
	        port,
	        "GET /_astro/app.abc.js HTTP/1.1\r\nHost: astro.local\r\nAccept-Encoding: gzip, deflate, br\r\nConnection: close\r\n\r\n",
	        resp, sizeof(resp)) > 0,
	    "Safari br");
	CHECK(strstr(resp, "Content-Encoding: br") != NULL, "Safari gets br: %s", resp);
	CHECK(strstr(resp, "BROTLI_PAYLOAD") != NULL, "Safari br body");

	// 11. Safari media Range requests: Accept-Ranges: bytes, 206 Partial Content, suffix range, and 416.
	CHECK(http_raw(port, "GET /clip.mp4 HTTP/1.1\r\nHost: astro.local\r\nRange: bytes=0-3\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "Range 0-3");
	CHECK(strstr(resp, "HTTP/1.1 206 Partial Content") != NULL, "206 status: %s", resp);
	CHECK(strstr(resp, "Accept-Ranges: bytes") != NULL, "Accept-Ranges header");
	CHECK(strstr(resp, "Content-Range: bytes 0-3/16") != NULL, "Content-Range 0-3/16");
	CHECK(strstr(resp, "Content-Length: 4") != NULL, "Content-Length 4");
	CHECK(strstr(resp, "\r\n\r\n0123") != NULL, "Range 0-3 body");

	CHECK(http_raw(port, "GET /clip.mp4 HTTP/1.1\r\nHost: astro.local\r\nRange: bytes=-4\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "Range suffix -4");
	CHECK(strstr(resp, "HTTP/1.1 206 Partial Content") != NULL, "206 suffix status");
	CHECK(strstr(resp, "Content-Range: bytes 12-15/16") != NULL, "Content-Range 12-15/16");
	CHECK(strstr(resp, "\r\n\r\nCDEF") != NULL, "Range suffix body");

	CHECK(http_raw(port,
	               "GET /clip.mp4 HTTP/1.1\r\nHost: astro.local\r\nRange: bytes=999-\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "Range 416");
	CHECK(strstr(resp, "HTTP/1.1 416 Range Not Satisfiable") != NULL, "416 status");
	CHECK(strstr(resp, "Content-Range: bytes */16") != NULL, "416 Content-Range");

	// 12. Strict dotfile blocking (/.git/HEAD, /.env, /dir/.secret -> 404), except /.well-known/.
	CHECK(http_raw(port, "GET /.git/HEAD HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /.git/HEAD");
	CHECK(strstr(resp, "HTTP/1.1 404 Not Found") != NULL, ".git/HEAD 404: %s", resp);
	CHECK(strstr(resp, "refs/heads/master") == NULL, ".git/HEAD body not leaked");

	CHECK(http_raw(port, "GET /.env HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp)) >
	          0,
	      "GET /.env");
	CHECK(strstr(resp, "HTTP/1.1 404 Not Found") != NULL, ".env 404: %s", resp);
	CHECK(strstr(resp, "SECRET=1") == NULL, ".env body not leaked");

	CHECK(http_raw(port, "GET /dir/.secret HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /dir/.secret");
	CHECK(strstr(resp, "HTTP/1.1 404 Not Found") != NULL, "dir/.secret 404: %s", resp);
	CHECK(strstr(resp, "TOP_SECRET") == NULL, "dir/.secret body not leaked");

	CHECK(http_raw(port,
	               "GET /.well-known/acme-challenge/tok HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "GET /.well-known/acme-challenge/tok");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "well-known 200: %s", resp);
	CHECK(strstr(resp, "ACME_TOKEN_OK") != NULL, "well-known body");

	// 13. Symlink in intermediate directory rejected by openat(O_NOFOLLOW | O_DIRECTORY).
	CHECK(http_raw(port, "GET /linkdir/secret.txt HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /linkdir/secret.txt");
	CHECK(strstr(resp, "HTTP/1.1 404 Not Found") != NULL, "symlink dir escape 404: %s", resp);
	CHECK(strstr(resp, "OUTSIDE_SECRET") == NULL, "symlink dir body not leaked");

	// 14. Accept-Encoding q=0 respected: "br;q=0, gzip" selects .gz and not .br.
	CHECK(
	    http_raw(
	        port,
	        "GET /_astro/app.abc.js HTTP/1.1\r\nHost: astro.local\r\nAccept-Encoding: br;q=0, gzip\r\nConnection: close\r\n\r\n",
	        resp, sizeof(resp)) > 0,
	    "Accept-Encoding br;q=0, gzip");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "q=0 200: %s", resp);
	CHECK(strstr(resp, "Content-Encoding: gzip") != NULL, "q=0 selects gzip: %s", resp);
	CHECK(strstr(resp, "Content-Encoding: br") == NULL, "q=0 does not select br");
	CHECK(strstr(resp, "GZIP_PAYLOAD") != NULL, "q=0 gzip body");

	// 15. Raw .vds.br served without Content-Encoding: br and without sidecar lookup.
	CHECK(
	    http_raw(
	        port,
	        "GET /disk.vds.br HTTP/1.1\r\nHost: astro.local\r\nAccept-Encoding: zstd, br, gzip\r\nConnection: close\r\n\r\n",
	        resp, sizeof(resp)) > 0,
	    "GET /disk.vds.br");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "vds.br 200: %s", resp);
	CHECK(strstr(resp, "Content-Encoding:") == NULL, "vds.br has no Content-Encoding: %s", resp);
	CHECK(strstr(resp, "RAW_VDS_BROTLI_BYTES") != NULL, "vds.br raw body");

	// 16. Unity WebGL precompressed .js.br/.wasm.br/.data.br served with Content-Encoding: br and inner MIME.
	CHECK(
	    http_raw(
	        port,
	        "GET /game.framework.js.br HTTP/1.1\r\nHost: astro.local\r\nAccept-Encoding: zstd, br, gzip\r\nConnection: close\r\n\r\n",
	        resp, sizeof(resp)) > 0,
	    "GET /game.framework.js.br");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "unity js.br 200: %s", resp);
	CHECK(strstr(resp, "Content-Type: application/javascript; charset=utf-8") != NULL, "unity js.br mime: %s", resp);
	CHECK(strstr(resp, "Content-Encoding: br") != NULL, "unity js.br encoding: %s", resp);
	CHECK(strstr(resp, "UNITY_JS_BR") != NULL, "unity js.br body");

	CHECK(http_raw(port, "GET /game.wasm.br HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /game.wasm.br");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "unity wasm.br 200: %s", resp);
	CHECK(strstr(resp, "Content-Type: application/wasm") != NULL, "unity wasm.br mime: %s", resp);
	CHECK(strstr(resp, "Content-Encoding: br") != NULL, "unity wasm.br encoding: %s", resp);

	CHECK(http_raw(port, "GET /game.data.br HTTP/1.1\r\nHost: astro.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /game.data.br");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "unity data.br 200: %s", resp);
	CHECK(strstr(resp, "Content-Type: application/octet-stream") != NULL, "unity data.br mime: %s", resp);
	CHECK(strstr(resp, "Content-Encoding: br") != NULL, "unity data.br encoding: %s", resp);

	// 17. HTTP/1.1 keep-alive: two requests over one TCP socket both return 200 with Connection: keep-alive.
	{
		int ka_fd = socket(AF_INET, SOCK_STREAM, 0);
		CHECK(ka_fd >= 0, "ka socket");
		struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
		setsockopt(ka_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		struct sockaddr_in sa;
		memset(&sa, 0, sizeof(sa));
		sa.sin_family = AF_INET;
		sa.sin_port = htons(port);
		inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
		CHECK_EQ(connect(ka_fd, (struct sockaddr *)&sa, sizeof(sa)), 0);

		const char *req1 = "GET / HTTP/1.1\r\nHost: astro.local\r\n\r\n";
		CHECK_EQ(send(ka_fd, req1, strlen(req1), 0), (ssize_t)strlen(req1));
		CHECK(recv_http_cl_response(ka_fd, resp, sizeof(resp)) > 0, "ka req1 resp");
		CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "ka req1 200: %s", resp);
		CHECK(strstr(resp, "Connection: keep-alive\r\n") != NULL, "ka req1 keep-alive: %s", resp);
		CHECK(strstr(resp, "<h1>astro home</h1>") != NULL, "ka req1 body");

		const char *req2 = "GET /about HTTP/1.1\r\nHost: astro.local\r\n\r\n";
		CHECK_EQ(send(ka_fd, req2, strlen(req2), 0), (ssize_t)strlen(req2));
		CHECK(recv_http_cl_response(ka_fd, resp, sizeof(resp)) > 0, "ka req2 resp");
		CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "ka req2 200: %s", resp);
		CHECK(strstr(resp, "Connection: keep-alive\r\n") != NULL, "ka req2 keep-alive: %s", resp);
		CHECK(strstr(resp, "<h1>about page</h1>") != NULL, "ka req2 body");

		close(ka_fd);
	}

	hw_server_free(srv);

	// Clean up temp fixtures.
	snprintf(path, sizeof(path), "%s/HEAD", astro_git);
	unlink(path);
	snprintf(path, sizeof(path), "%s/.env", astro_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/.secret", astro_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/tok", astro_acme);
	unlink(path);
	snprintf(path, sizeof(path), "%s/secret.txt", outside_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/disk.vds.br", astro_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/disk.vds.br.gz", astro_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/game.framework.js.br", astro_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/game.wasm.br", astro_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/game.data.br", astro_root);
	unlink(path);
	unlink(link_dir);
	rmdir(astro_git);
	rmdir(astro_dir);
	rmdir(astro_acme);
	rmdir(astro_wk);
	rmdir(outside_dir);
	snprintf(path, sizeof(path), "%s/index.html", astro_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/index.html", astro_about);
	unlink(path);
	snprintf(path, sizeof(path), "%s/404.html", astro_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/app.abc.js", astro_sub);
	unlink(path);
	snprintf(path, sizeof(path), "%s/app.abc.js.gz", astro_sub);
	unlink(path);
	snprintf(path, sizeof(path), "%s/app.abc.js.br", astro_sub);
	unlink(path);
	snprintf(path, sizeof(path), "%s/app.abc.js.zst", astro_sub);
	unlink(path);
	snprintf(path, sizeof(path), "%s/clip.mp4", astro_root);
	unlink(path);
	rmdir(astro_sub);
	rmdir(astro_about);
	rmdir(astro_root);
	snprintf(path, sizeof(path), "%s/index.html", spa_root);
	unlink(path);
	snprintf(path, sizeof(path), "%s/main.js", spa_assets);
	unlink(path);
	rmdir(spa_assets);
	rmdir(spa_root);
	unlink(astro_conf);
	unlink(spa_conf);
	rmdir(tmpdir);
}

static void test_redirect_expansion(void) {
	char out[256];

	CHECK_EQ(
	    hw_site_expand_redirect("https://rev.iq/$host/ads.txt", "fracit.al", "/ads.txt", "https", out, sizeof(out)), 0);
	CHECK(strcmp(out, "https://rev.iq/fracit.al/ads.txt") == 0, "rev.iq host expansion: %s", out);

	CHECK_EQ(
	    hw_site_expand_redirect("https://rev.iq/$host/ads.txt", "FRACIT.AL:443", "/ads.txt", "https", out, sizeof(out)),
	    0);
	CHECK(strcmp(out, "https://rev.iq/fracit.al/ads.txt") == 0, "uppercase host+port stripped: %s", out);

	CHECK_EQ(hw_site_expand_redirect("https://krunk.io$request_uri", "krunker.party", "/play?server=va4&mode=1",
	                                 "https", out, sizeof(out)),
	         0);
	CHECK(strcmp(out, "https://krunk.io/play?server=va4&mode=1") == 0, "$request_uri expansion: %s", out);

	CHECK_EQ(
	    hw_site_expand_redirect("/play-staging/$is_args$args", "krunk.io", "/play?a=1&b=2", "https", out, sizeof(out)),
	    0);
	CHECK(strcmp(out, "/play-staging/?a=1&b=2") == 0, "$is_args$args with query: %s", out);

	CHECK_EQ(hw_site_expand_redirect("/play-staging/$is_args$args", "krunk.io", "/play", "https", out, sizeof(out)), 0);
	CHECK(strcmp(out, "/play-staging/") == 0, "$is_args$args without query: %s", out);

	CHECK_EQ(
	    hw_site_expand_redirect("$scheme://$host$uri", "Byod.Fracit.Al:8443", "/path?x=1", "http", out, sizeof(out)),
	    0);
	CHECK(strcmp(out, "http://byod.fracit.al/path") == 0, "$scheme+$host+$uri expansion: %s", out);

	CHECK_EQ(hw_site_expand_redirect("https://rev.iq/$host/ads.txt", "fracit.al\r\nEvil: 1", "/ads.txt", "https", out,
	                                 sizeof(out)),
	         -1);
	CHECK_EQ(
	    hw_site_expand_redirect("https://krunk.io$request_uri", "krunk.io", "/bad\nX: 1", "https", out, sizeof(out)),
	    -1);
	// Reject unsafe schemes and authority-splitting / whitespace / CTL characters in host.
	CHECK_EQ(hw_site_expand_redirect("$scheme://$host/", "example.com", "/", "javascript", out, sizeof(out)), -1);
	CHECK_EQ(hw_site_expand_redirect("$scheme://$host/", "example.com", "/", "ftp", out, sizeof(out)), -1);
	CHECK_EQ(hw_site_expand_redirect("https://$host/", "good.com@evil.com", "/", "https", out, sizeof(out)), -1);
	CHECK_EQ(hw_site_expand_redirect("https://$host/", "good.com/evil", "/", "https", out, sizeof(out)), -1);
	CHECK_EQ(hw_site_expand_redirect("https://$host/", "good.com\\evil", "/", "https", out, sizeof(out)), -1);
	CHECK_EQ(hw_site_expand_redirect("https://$host/", "good.com evil", "/", "https", out, sizeof(out)), -1);
	CHECK_EQ(hw_site_expand_redirect("https://$host/", "good.com\t", "/", "https", out, sizeof(out)), -1);
}

static void test_ip_acl(void) {
	hw_site site;
	memset(&site, 0, sizeof(site));
	site.ip_deny_all = 1;
	CHECK_EQ(hw_site_parse_cidr("172.16.8.0/24", &site.ip_allows[0]), 0);
	CHECK_EQ(hw_site_parse_cidr("fd4a:67bb:666b::/64", &site.ip_allows[1]), 0);
	CHECK_EQ(hw_site_parse_cidr("172.16.5.10", &site.ip_allows[2]), 0);
	site.ip_allow_count = 3;

	CHECK_EQ(hw_site_parse_cidr("not-an-ip/24", &site.ip_allows[3]), -1);
	CHECK_EQ(hw_site_parse_cidr("172.16.8.0/33", &site.ip_allows[3]), -1);

	struct sockaddr_in v4;
	memset(&v4, 0, sizeof(v4));
	v4.sin_family = AF_INET;
	inet_pton(AF_INET, "172.16.8.42", &v4.sin_addr);
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v4), 1);

	inet_pton(AF_INET, "172.16.5.10", &v4.sin_addr);
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v4), 1);

	inet_pton(AF_INET, "172.16.6.2", &v4.sin_addr);
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v4), 0);

	inet_pton(AF_INET, "1.2.3.4", &v4.sin_addr);
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v4), 0);

	struct sockaddr_in6 v6;
	memset(&v6, 0, sizeof(v6));
	v6.sin6_family = AF_INET6;
	inet_pton(AF_INET6, "fd4a:67bb:666b::42", &v6.sin6_addr);
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v6), 1);

	// Dual-stack IPv4-mapped IPv6 peer must match the IPv4 allow rule.
	inet_pton(AF_INET6, "::ffff:172.16.8.7", &v6.sin6_addr);
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v6), 1);

	inet_pton(AF_INET6, "::ffff:8.8.8.8", &v6.sin6_addr);
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v6), 0);

	site.ip_deny_all = 0;
	site.ip_allow_count = 0;
	CHECK_EQ(hw_site_ip_allowed(&site, (const struct sockaddr *)&v6), 1);
}

int main(void) {
	RUN(test_glob_and_mime);
	RUN(test_site_e2e);
	RUN(test_redirect_expansion);
	RUN(test_ip_acl);
	return 0;
}
