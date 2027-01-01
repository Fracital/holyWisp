/*
 * tests/test_nextjs_hmr.c - Unit and E2E tests for native Next.js backend mode (HW_SITE_NEXTJS),
 * pluggable hw_js_runtime_v1 ABI, full-site HMR broadcast/invalidation, atomic generation reload,
 * and CI git_sync hot-update integration.
 */
#include "holywisp/hw.h"
#include "holywisp/js_runtime.h"
#include "holywisp/log.h"
#include "holywisp/server.h"

#include "server/dev_hmr.h"
#include "server/git_sync.h"
#include "server/nextjs.h"
#include "server/site.h"
#include "test.h"

#include <dirent.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>

// ---- Helpers ---------------------------------------------------------------------------------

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

static void rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return;
	if (!S_ISDIR(st.st_mode)) {
		unlink(path);
		return;
	}
	DIR *d = opendir(path);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char child[1024];
		int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
		if (n > 0 && (size_t)n < sizeof(child)) rm_rf(child);
	}
	closedir(d);
	rmdir(path);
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
	if (send(fd, req, rlen, 0) != (ssize_t)rlen) {
		close(fd);
		return -1;
	}
	size_t off = 0;
	while (off + 1 < cap) {
		ssize_t n = recv(fd, resp + off, cap - 1 - off, 0);
		if (n <= 0) break;
		off += (size_t)n;
	}
	resp[off] = '\0';
	close(fd);
	return (int)off;
}

static char *exec_arg(const char *s) {
	union {
		const char *c;
		char *m;
	} u = {.c = s};
	return u.m;
}

static void run_git_checked(char *const argv[]) {
	pid_t pid = fork();
	CHECK(pid >= 0, "fork failed");
	if (pid == 0) {
		setenv("GIT_TERMINAL_PROMPT", "0", 1);
		execvp("git", argv);
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) break;
	}
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "git %s failed", argv[1] ? argv[1] : "");
}

// Create a realistic Next.js `.next/` build tree under `root` with the given `build_id`.
static void create_nextjs_fixture(const char *root, const char *build_id) {
	char p[1024];
	mk_dir(root);
	snprintf(p, sizeof(p), "%s/.next", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/.next/static", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/.next/static/chunks", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/.next/server", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/.next/server/app", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/.next/server/app/api", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/.next/server/app/api/ping", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/.next/server/pages", root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/public", root);
	mk_dir(p);

	snprintf(p, sizeof(p), "%s/.next/BUILD_ID", root);
	write_file_str(p, build_id);

	snprintf(p, sizeof(p), "%s/.next/routes-manifest.json", root);
	write_file_str(p, "{\n"
	                  "  \"version\": 3,\n"
	                  "  \"basePath\": \"\",\n"
	                  "  \"staticRoutes\": [\n"
	                  "    {\"page\": \"/\"},\n"
	                  "    {\"page\": \"/about\"}\n"
	                  "  ],\n"
	                  "  \"dynamicRoutes\": [\n"
	                  "    {\"page\": \"/blog/[slug]\"},\n"
	                  "    {\"page\": \"/docs/[...path]\"},\n"
	                  "    {\"page\": \"/shop/[[...opt]]\"}\n"
	                  "  ]\n"
	                  "}\n");

	snprintf(p, sizeof(p), "%s/.next/prerender-manifest.json", root);
	write_file_str(p, "{\n"
	                  "  \"version\": 4,\n"
	                  "  \"routes\": {\n"
	                  "    \"/\": {\"dataRoute\": \"/_next/data/index.json\"},\n"
	                  "    \"/about\": {\"dataRoute\": \"/_next/data/about.json\"}\n"
	                  "  },\n"
	                  "  \"dynamicRoutes\": {\n"
	                  "    \"/blog/[slug]\": {\"routeRegex\": \"^/blog/([^/]+)$\"}\n"
	                  "  }\n"
	                  "}\n");

	snprintf(p, sizeof(p), "%s/.next/app-path-routes-manifest.json", root);
	write_file_str(p, "{\n"
	                  "  \"/page\": \"/\",\n"
	                  "  \"/api/ping/route\": \"/api/ping\",\n"
	                  "  \"/api/items/route\": \"/api/items\"\n"
	                  "}\n");

	snprintf(p, sizeof(p), "%s/.next/static/chunks/main.js", root);
	write_file_str(p, "console.log('next-chunk');");

	snprintf(p, sizeof(p), "%s/.next/server/app/index.html", root);
	char html[256];
	snprintf(html, sizeof(html), "<!DOCTYPE html><html><body><h1>Home %s</h1></body></html>", build_id);
	write_file_str(p, html);

	snprintf(p, sizeof(p), "%s/.next/server/app/index.rsc", root);
	char rsc[256];
	snprintf(rsc, sizeof(rsc), "0:{\"home\":\"%s\"}\n", build_id);
	write_file_str(p, rsc);

	snprintf(p, sizeof(p), "%s/.next/server/pages/about.json", root);
	char data_json[256];
	snprintf(data_json, sizeof(data_json), "{\"pageProps\":{\"build\":\"%s\"}}", build_id);
	write_file_str(p, data_json);

	snprintf(p, sizeof(p), "%s/.next/server/app/api/ping/route.js", root);
	write_file_str(p, "// @holywisp-json: {\"pong\":true,\"engine\":\"holywisp\"}\nexport async function GET() {}\n");

	snprintf(p, sizeof(p), "%s/public/robots.txt", root);
	write_file_str(p, "User-agent: *\nAllow: /\n");
}

// ---- Test 1: Dynamic route matching ----------------------------------------------------------

static void test_dynamic_route_matching(void) {
	hw_nextjs_match m;

	// Exact match
	CHECK_EQ(hw_nextjs_match_pattern("/about", "/about", &m), 1);
	CHECK_EQ(m.priority, 3);
	CHECK_EQ(m.param_count, 0u);
	CHECK_EQ(hw_nextjs_match_pattern("/about", "/about/extra", &m), 0);

	// Single dynamic segment [slug]
	CHECK_EQ(hw_nextjs_match_pattern("/blog/[slug]", "/blog/hello-world", &m), 1);
	CHECK_EQ(m.priority, 2);
	CHECK_EQ(m.param_count, 1u);
	CHECK(strcmp(m.params[0].key, "slug") == 0, "param key slug");
	CHECK(strcmp(m.params[0].value, "hello-world") == 0, "param val hello-world");
	CHECK_EQ(hw_nextjs_match_pattern("/blog/[slug]", "/blog", &m), 0);
	CHECK_EQ(hw_nextjs_match_pattern("/blog/[slug]", "/blog/a/b", &m), 0);

	// Catch-all [...path] (1+ segments)
	CHECK_EQ(hw_nextjs_match_pattern("/docs/[...path]", "/docs/getting-started/install", &m), 1);
	CHECK_EQ(m.priority, 1);
	CHECK_EQ(m.param_count, 1u);
	CHECK(strcmp(m.params[0].key, "path") == 0, "param key path");
	CHECK(strcmp(m.params[0].value, "getting-started/install") == 0, "param val catch-all");
	CHECK_EQ(hw_nextjs_match_pattern("/docs/[...path]", "/docs", &m), 0);

	// Optional catch-all [[...opt]] (0+ segments)
	CHECK_EQ(hw_nextjs_match_pattern("/shop/[[...opt]]", "/shop", &m), 1);
	CHECK_EQ(m.priority, 0);
	CHECK_EQ(m.param_count, 1u);
	CHECK(strcmp(m.params[0].key, "opt") == 0, "param key opt");
	CHECK(strcmp(m.params[0].value, "") == 0, "param val empty");

	CHECK_EQ(hw_nextjs_match_pattern("/shop/[[...opt]]", "/shop/shoes/running", &m), 1);
	CHECK_EQ(m.priority, 0);
	CHECK_EQ(m.param_count, 1u);
	CHECK(strcmp(m.params[0].value, "shoes/running") == 0, "param val opt multi");
}

// ---- Test 2: Mock hw_js_runtime_v1 plugin registration & execution ---------------------------

typedef struct mock_rt_state {
	_Atomic int ssr_calls;
	_Atomic int api_calls;
	_Atomic int invalidations;
	char last_invalidated[128];
} mock_rt_state;

static mock_rt_state *g_last_mock_state = NULL;

static void *mock_create(const char *site_root, const char *config_json, char *err, size_t err_cap) {
	(void)site_root;
	(void)config_json;
	(void)err;
	(void)err_cap;
	mock_rt_state *st = calloc(1, sizeof(*st));
	g_last_mock_state = st;
	return st;
}

static void mock_destroy(void *ctx) {
	free(ctx);
}

static int mock_render_ssr(void *vctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	mock_rt_state *st = vctx;
	atomic_fetch_add(&st->ssr_calls, 1);
	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "text/html; charset=utf-8");
	char body[512];
	const char *slug = (req->param_count > 0) ? req->params[0].value : "none";
	int n = snprintf(body, sizeof(body), "<main>mock-v8:%s:%s</main>", req->build_id ? req->build_id : "", slug);
	hw_js_response_set_body(resp, body, (size_t)n);
	hw_js_response_add_header(resp, "X-Mock-Runtime", "v8-mock");
	return 1;
}

static int mock_exec_api(void *vctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	mock_rt_state *st = vctx;
	atomic_fetch_add(&st->api_calls, 1);
	resp->status = 201;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	char body[256];
	int n = snprintf(body, sizeof(body), "{\"plugin\":\"v8-mock\",\"method\":\"%s\",\"path\":\"%s\"}",
	                 req->method ? req->method : "GET", req->path ? req->path : "/");
	hw_js_response_set_body(resp, body, (size_t)n);
	return 1;
}

static int mock_invalidate(void *vctx, const char *module_path, uint64_t generation) {
	(void)generation;
	mock_rt_state *st = vctx;
	atomic_fetch_add(&st->invalidations, 1);
	snprintf(st->last_invalidated, sizeof(st->last_invalidated), "%s", module_path ? module_path : "*");
	return 0;
}

static const hw_js_runtime_v1 MOCK_V8_RUNTIME = {
    .abi_version = HW_JS_RUNTIME_ABI_VERSION,
    .name = "mock-v8",
    .create = mock_create,
    .destroy = mock_destroy,
    .render_ssr = mock_render_ssr,
    .exec_api = mock_exec_api,
    .invalidate_module = mock_invalidate,
};

typedef struct hmr_capture {
	_Atomic int events;
	char last_site[64];
	char last_kind[32];
	char last_target[256];
	char last_build_id[64];
	uint64_t last_gen;
} hmr_capture;

static void on_hmr_event(const char *site_name, const char *kind, const char *target_path, const char *build_id,
                         uint64_t gen, void *ud) {
	hmr_capture *cap = ud;
	snprintf(cap->last_site, sizeof(cap->last_site), "%s", site_name ? site_name : "");
	snprintf(cap->last_kind, sizeof(cap->last_kind), "%s", kind ? kind : "");
	snprintf(cap->last_target, sizeof(cap->last_target), "%s", target_path ? target_path : "");
	snprintf(cap->last_build_id, sizeof(cap->last_build_id), "%s", build_id ? build_id : "");
	cap->last_gen = gen;
	atomic_fetch_add(&cap->events, 1);
}

static void test_nextjs_core_reload_and_mock_plugin(void) {
	char tmpdir[128];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/holywisp_nextjs_core_%d", (int)getpid());
	rm_rf(tmpdir);
	mk_dir(tmpdir);

	char app_root[256], outside[256], sym_escape[300];
	snprintf(app_root, sizeof(app_root), "%s/app", tmpdir);
	snprintf(outside, sizeof(outside), "%s/outside.txt", tmpdir);
	write_file_str(outside, "OUTSIDE_SECRET");
	create_nextjs_fixture(app_root, "build-v1");

	// Symlink inside .next/static pointing outside must be rejected.
	snprintf(sym_escape, sizeof(sym_escape), "%s/.next/static/escape.txt", app_root);
	CHECK_EQ(symlink(outside, sym_escape), 0);

	// 1. Register mock plugin and load via name.
	CHECK_EQ(hw_js_runtime_register(&MOCK_V8_RUNTIME), 0);
	CHECK(hw_js_runtime_find("mock-v8") == &MOCK_V8_RUNTIME, "find registered mock runtime");

	char err[256] = "";
	hw_nextjs_app *app = hw_nextjs_new(app_root, "mock-v8", err, sizeof(err));
	CHECK(app != NULL, "hw_nextjs_new(mock-v8) failed: %s", err);
	CHECK(strcmp(hw_nextjs_runtime_name(app), "mock-v8") == 0, "runtime name");
	CHECK_EQ(hw_nextjs_generation(app), 1u);

	char bid[64] = "";
	CHECK_EQ(hw_nextjs_build_id(app, bid, sizeof(bid)), 0);
	CHECK(strcmp(bid, "build-v1") == 0, "initial BUILD_ID = build-v1");

	// Attach HMR hub and subscribe listener.
	hw_dev_hmr *hmr = hw_dev_hmr_new();
	hmr_capture cap;
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(hw_dev_hmr_subscribe(hmr, on_hmr_event, &cap), 0);
	hw_nextjs_attach_hmr(app, hmr, "next-site");

	// 2. /_next/static/* immutable caching + path traversal & symlink rejection.
	hw_static_target st;
	hw_js_response resp;
	hw_js_request req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/_next/static/chunks/main.js";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK(st.fd >= 0, "static fd opened");
	CHECK(st.cache_control != NULL && strstr(st.cache_control, "immutable") != NULL, "immutable cache-control");
	CHECK(strstr(st.cache_control, "max-age=31536000") != NULL, "max-age=31536000");
	close(st.fd);

	req.path = "/_next/static/../../outside.txt";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_BAD_PATH);

	req.path = "/_next/static/%2e%2e/BUILD_ID";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_BAD_PATH);

	req.path = "/_next/static/escape.txt";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_NOT_FOUND);

	// 3. /_next/data/<BUILD_ID>/about.json (valid vs stale BUILD_ID).
	req.path = "/_next/data/build-v1/about.json";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK(st.fd >= 0, "data json opened");
	CHECK(strstr(st.content_type, "application/json") != NULL, "data json mime");
	close(st.fd);

	req.path = "/_next/data/wrong-build/about.json";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_NOT_FOUND);

	// 4. Mock plugin SSR and API dispatch.
	req.method = "GET";
	req.path = "/blog/native-c11";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_DYNAMIC);
	CHECK_EQ(resp.status, 200);
	CHECK(strstr((const char *)resp.body, "mock-v8:build-v1:native-c11") != NULL, "mock SSR body");
	hw_js_response_free(&resp);

	req.method = "POST";
	req.path = "/api/items";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_DYNAMIC);
	CHECK_EQ(resp.status, 201);
	CHECK(strstr((const char *)resp.body, "\"plugin\":\"v8-mock\"") != NULL, "mock API body");
	hw_js_response_free(&resp);

	// 5. Module invalidation via HMR.
	CHECK_EQ(hw_nextjs_invalidate_module(app, "app/blog/[slug]/page.js"), 0);
	CHECK(atomic_load(&g_last_mock_state->invalidations) >= 1, "mock runtime received invalidate");
	CHECK(strcmp(cap.last_kind, "module") == 0, "HMR event kind=module");
	CHECK(strcmp(cap.last_target, "app/blog/[slug]/page.js") == 0, "HMR event module path");

	// 6. Atomic reload from build-v1 -> build-v2 + HMR broadcast.
	char bid_file[300];
	snprintf(bid_file, sizeof(bid_file), "%s/.next/BUILD_ID", app_root);
	write_file_str(bid_file, "build-v2\n");
	char data_file[300];
	snprintf(data_file, sizeof(data_file), "%s/.next/server/pages/about.json", app_root);
	write_file_str(data_file, "{\"pageProps\":{\"build\":\"build-v2\"}}");

	CHECK_EQ(hw_nextjs_reload(app, err, sizeof(err)), 0);
	CHECK_EQ(hw_nextjs_generation(app), 2u);
	CHECK_EQ(hw_nextjs_build_id(app, bid, sizeof(bid)), 0);
	CHECK(strcmp(bid, "build-v2") == 0, "reloaded BUILD_ID = build-v2");
	CHECK(strcmp(cap.last_kind, "nextjs") == 0, "HMR broadcast kind=nextjs");
	CHECK(strcmp(cap.last_build_id, "build-v2") == 0, "HMR broadcast buildId=build-v2");

	// Old build-v1 data URL now 404s, new build-v2 succeeds immediately.
	req.method = "GET";
	req.path = "/_next/data/build-v1/about.json";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_NOT_FOUND);
	req.path = "/_next/data/build-v2/about.json";
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	close(st.fd);

	hw_dev_hmr_unsubscribe(hmr, on_hmr_event, &cap);
	hw_nextjs_free(app);
	hw_dev_hmr_free(hmr);
	hw_js_runtime_unregister("mock-v8");
	rm_rf(tmpdir);
}

// ---- Test 3: CI git_sync hot-update hook -> atomic Next.js reload + HMR broadcast ------------

static void test_git_sync_ci_hot_update(void) {
	char tmpdir[128];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/holywisp_nextjs_ci_%d", (int)getpid());
	rm_rf(tmpdir);
	mk_dir(tmpdir);

	char bare_dir[256], seed_dir[256], work_dir[256], p[512];
	snprintf(bare_dir, sizeof(bare_dir), "%s/remote.git", tmpdir);
	snprintf(seed_dir, sizeof(seed_dir), "%s/seed", tmpdir);
	snprintf(work_dir, sizeof(work_dir), "%s/live", tmpdir);

	char *init_bare[] = {exec_arg("git"),
	                     exec_arg("init"),
	                     exec_arg("--bare"),
	                     exec_arg("-b"),
	                     exec_arg("main"),
	                     exec_arg(bare_dir),
	                     NULL};
	run_git_checked(init_bare);

	char *clone_seed[] = {exec_arg("git"), exec_arg("clone"), exec_arg(bare_dir), exec_arg(seed_dir), NULL};
	run_git_checked(clone_seed);

	char *cfg_name[] = {exec_arg("git"),
	                    exec_arg("-C"),
	                    exec_arg(seed_dir),
	                    exec_arg("config"),
	                    exec_arg("user.name"),
	                    exec_arg("CI Bot"),
	                    NULL};
	char *cfg_mail[] = {exec_arg("git"),
	                    exec_arg("-C"),
	                    exec_arg(seed_dir),
	                    exec_arg("config"),
	                    exec_arg("user.email"),
	                    exec_arg("ci@local"),
	                    NULL};
	run_git_checked(cfg_name);
	run_git_checked(cfg_mail);

	// Commit v1 Next.js build output.
	create_nextjs_fixture(seed_dir, "ci-build-v1");
	char *add_all[] = {exec_arg("git"), exec_arg("-C"), exec_arg(seed_dir), exec_arg("add"), exec_arg("-A"), NULL};
	char *commit_v1[] = {exec_arg("git"),
	                     exec_arg("-C"),
	                     exec_arg(seed_dir),
	                     exec_arg("commit"),
	                     exec_arg("-m"),
	                     exec_arg("build v1"),
	                     NULL};
	char *push_main[] = {exec_arg("git"),
	                     exec_arg("-C"),
	                     exec_arg(seed_dir),
	                     exec_arg("push"),
	                     exec_arg("origin"),
	                     exec_arg("HEAD:main"),
	                     NULL};
	run_git_checked(add_all);
	run_git_checked(commit_v1);
	run_git_checked(push_main);

	hw_git_repo_config gcfg;
	hw_git_repo_config_defaults(&gcfg);
	snprintf(gcfg.url, sizeof(gcfg.url), "%s", bare_dir);
	snprintf(gcfg.branch, sizeof(gcfg.branch), "main");
	snprintf(gcfg.local_dir, sizeof(gcfg.local_dir), "%s", work_dir);

	hw_git_sync *gs = hw_git_sync_new(&gcfg);
	CHECK(gs != NULL, "hw_git_sync_new");

	char err[256] = "";
	CHECK_EQ(hw_git_sync_check(gs, 1, err, sizeof(err)), HW_GIT_SYNC_UPDATED);

	hw_nextjs_app *app = hw_nextjs_new(work_dir, "builtin", err, sizeof(err));
	CHECK(app != NULL, "hw_nextjs_new(work_dir) failed: %s", err);
	hw_dev_hmr *hmr = hw_dev_hmr_new();
	hmr_capture cap;
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(hw_dev_hmr_subscribe(hmr, on_hmr_event, &cap), 0);

	// Attach CI hot-update targets to git_sync.
	hw_git_sync_attach_hot_update(gs, app, hmr, "ci-next", NULL, NULL);

	// Push v2 build to remote bare repo.
	snprintf(p, sizeof(p), "%s/.next/BUILD_ID", seed_dir);
	write_file_str(p, "ci-build-v2");
	run_git_checked(add_all);
	char *commit_v2[] = {exec_arg("git"),
	                     exec_arg("-C"),
	                     exec_arg(seed_dir),
	                     exec_arg("commit"),
	                     exec_arg("-m"),
	                     exec_arg("build v2"),
	                     NULL};
	run_git_checked(commit_v2);
	run_git_checked(push_main);

	// git_sync_check pulls v2 and automatically calls hw_nextjs_reload() + HMR broadcast!
	CHECK_EQ(hw_git_sync_check(gs, 0, err, sizeof(err)), HW_GIT_SYNC_UPDATED);
	char bid[64] = "";
	CHECK_EQ(hw_nextjs_build_id(app, bid, sizeof(bid)), 0);
	CHECK(strcmp(bid, "ci-build-v2") == 0, "CI hot-update swapped BUILD_ID to ci-build-v2");
	CHECK_EQ(hw_nextjs_generation(app), 2u);
	CHECK(atomic_load(&cap.events) >= 1, "CI hot-update broadcast HMR event");
	CHECK(strcmp(cap.last_kind, "ci") == 0, "CI HMR kind is 'ci'");

	hw_git_sync_free(gs);
	hw_nextjs_free(app);
	hw_dev_hmr_free(hmr);
	rm_rf(tmpdir);
}

// ---- Test 4: Auto-detection & live HTTP E2E server test --------------------------------------

static void test_nextjs_site_e2e(void) {
	char tmpdir[128];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/holywisp_nextjs_e2e_%d", (int)getpid());
	rm_rf(tmpdir);
	mk_dir(tmpdir);

	char next_root[220], next_conf[256];
	snprintf(next_root, sizeof(next_root), "%s/nextapp", tmpdir);
	create_nextjs_fixture(next_root, "e2e-v1");

	snprintf(next_conf, sizeof(next_conf), "%s/next.conf", tmpdir);
	char cfg_txt[1024];
	snprintf(cfg_txt, sizeof(cfg_txt),
	         "name = next-demo\n"
	         "host = next.local\n"
	         "root = %s\n"
	         "mode = auto\n"
	         "hmr = on\n",
	         next_root);
	write_file_str(next_conf, cfg_txt);

	// Verify auto-detection picks HW_SITE_NEXTJS.
	hw_site parsed;
	char err[256] = "";
	CHECK_EQ(hw_site_load_file(next_conf, &parsed, err, sizeof(err)), 0);
	CHECK_EQ(parsed.mode, HW_SITE_NEXTJS);
	CHECK_EQ(parsed.hmr_enabled, 1);

	hw_server_config scfg;
	hw_server_config_defaults(&scfg);
	snprintf(scfg.host, sizeof(scfg.host), "127.0.0.1");
	scfg.port = 0;
	scfg.workers = 1;
	snprintf(scfg.site_configs[0], sizeof(scfg.site_configs[0]), "%s", next_conf);
	scfg.site_config_count = 1;

	hw_server *srv = hw_server_new(&scfg);
	CHECK(srv != NULL, "hw_server_new failed");
	uint16_t port = hw_server_port(srv);
	CHECK(port > 0, "ephemeral port assigned");
	CHECK_EQ(hw_server_start(srv), 0);

	char resp[8192];

	// 1. Pre-rendered home page (HTML)
	CHECK(http_raw(port, "GET / HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp)) > 0,
	      "GET /");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 OK on /");
	CHECK(strstr(resp, "<h1>Home e2e-v1</h1>") != NULL, "prerendered HTML body");

	// 2. Pre-rendered RSC payload (RSC: 1)
	CHECK(http_raw(port, "GET / HTTP/1.1\r\nHost: next.local\r\nRSC: 1\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET / RSC");
	CHECK(strstr(resp, "text/x-component") != NULL, "RSC content-type");
	CHECK(strstr(resp, "\"home\":\"e2e-v1\"") != NULL, "RSC payload");

	// 3. /_next/static/* immutable caching
	CHECK(http_raw(port, "GET /_next/static/chunks/main.js HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "GET /_next/static");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 on static chunk");
	CHECK(strstr(resp, "max-age=31536000, immutable") != NULL, "immutable header");

	// 4. Path traversal rejection
	CHECK(http_raw(port, "GET /_next/static/%2e%2e/BUILD_ID HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "GET traversal");
	CHECK(strstr(resp, "HTTP/1.1 400 Bad Request") != NULL, "400 on traversal");

	// 5. /_next/data/<BUILD_ID>/about.json
	CHECK(http_raw(port, "GET /_next/data/e2e-v1/about.json HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "GET _next/data");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 on _next/data");
	CHECK(strstr(resp, "\"build\":\"e2e-v1\"") != NULL, "_next/data JSON body");

	// 6. Built-in C11 SSR dynamic route (/blog/[slug])
	CHECK(http_raw(port, "GET /blog/hello-nextjs HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /blog/hello-nextjs");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 on dynamic SSR");
	CHECK(strstr(resp, "X-HolyWisp-Runtime: builtin-c11") != NULL, "builtin runtime header");
	CHECK(strstr(resp, "\"slug\":\"hello-nextjs\"") != NULL, "captured dynamic param");

	// 7. Built-in C11 API route (GET /api/ping + POST /api/items)
	CHECK(http_raw(port, "GET /api/ping HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /api/ping");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 on /api/ping");
	CHECK(strstr(resp, "\"pong\":true") != NULL, "declarative JSON api response");

	CHECK(http_raw(port,
	               "POST /api/items HTTP/1.1\r\nHost: next.local\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}",
	               resp, sizeof(resp)) > 0,
	      "POST /api/items");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 on POST /api/items");
	CHECK(strstr(resp, "\"method\":\"POST\"") != NULL, "POST method echoed");

	// 8. Full-site HMR client JS & SSE endpoint
	CHECK(http_raw(port, "GET /__holywisp_hmr.js HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n", resp,
	               sizeof(resp)) > 0,
	      "GET /__holywisp_hmr.js");
	CHECK(strstr(resp, "HTTP/1.1 200 OK") != NULL, "200 on hmr.js");
	CHECK(strstr(resp, "EventSource") != NULL, "HMR client JS served");

	CHECK(http_raw(port, "GET /__holywisp_hmr?site=next-demo HTTP/1.1\r\nHost: next.local\r\nConnection: close\r\n\r\n",
	               resp, sizeof(resp)) > 0,
	      "GET /__holywisp_hmr");
	CHECK(strstr(resp, "text/event-stream") != NULL, "HMR SSE content-type");
	CHECK(strstr(resp, "data: {\"gen\":") != NULL, "HMR SSE payload");

	hw_server_stop(srv);
	hw_server_free(srv);
	rm_rf(tmpdir);
}

static void test_nextjs_edge_cases_and_static_export(void) {
	char tmpdir[128];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/holywisp_nextjs_edge_%d", (int)getpid());
	rm_rf(tmpdir);
	mk_dir(tmpdir);

	// 1. Standard Next.js 15 app with .body metadata, basePath, redirects, precompressed sidecars, public images.
	char app_root[256];
	snprintf(app_root, sizeof(app_root), "%s/app15", tmpdir);
	create_nextjs_fixture(app_root, "v15-edge");

	char p[512];
	snprintf(p, sizeof(p), "%s/.next/server/app/artists.html", app_root);
	write_file_str(p, "<html><body>Artists Page</body></html>");
	snprintf(p, sizeof(p), "%s/.next/server/app/artists.rsc", app_root);
	write_file_str(p, "1:I[\"artists-rsc\"]\n");
	snprintf(p, sizeof(p), "%s/.next/server/app/favicon.ico.body", app_root);
	write_file_str(p, "ICO-BINARY-DATA");
	snprintf(p, sizeof(p), "%s/.next/static/chunks/main.js.br", app_root);
	write_file_str(p, "BROTLI-CHUNK");
	snprintf(p, sizeof(p), "%s/.next/static/chunks/main.js.zst", app_root);
	write_file_str(p, "ZSTD-CHUNK");
	snprintf(p, sizeof(p), "%s/public/cover.jpg", app_root);
	write_file_str(p, "JPEG-BYTES");
	snprintf(p, sizeof(p), "%s/public/.env", app_root);
	write_file_str(p, "SECRET=1");
	snprintf(p, sizeof(p), "%s/public/.well-known", app_root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/public/.well-known/health.txt", app_root);
	write_file_str(p, "ok");

	// Write routes-manifest.json with basePath + static redirect.
	snprintf(p, sizeof(p), "%s/.next/routes-manifest.json", app_root);
	write_file_str(p, "{"
	                  "\"basePath\":\"/docs\","
	                  "\"staticRoutes\":[{\"page\":\"/\"},{\"page\":\"/artists\"}],"
	                  "\"dynamicRoutes\":[{\"page\":\"/blog/[slug]\"}],"
	                  "\"redirects\":[{\"source\":\"/old-home\",\"destination\":\"/docs/artists\",\"statusCode\":308}]"
	                  "}");

	char err[256] = "";
	hw_nextjs_app *app = hw_nextjs_new(app_root, NULL, err, sizeof(err));
	CHECK(app != NULL, "hw_nextjs_new app15 failed: %s", err);

	hw_js_request req;
	hw_static_target st;
	hw_js_response resp;

	// basePath enforcement: outside /docs -> 404
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/artists";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_NOT_FOUND);
	hw_js_response_free(&resp);

	// basePath + trailing slash -> app/artists.html
	req.path = "/docs/artists/";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK_STR(st.content_type, "text/html; charset=utf-8");
	close(st.fd);
	hw_js_response_free(&resp);

	// basePath + trailing slash + RSC -> app/artists.rsc
	req.is_rsc = 1;
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK_STR(st.content_type, "text/x-component; charset=utf-8");
	close(st.fd);
	hw_js_response_free(&resp);
	req.is_rsc = 0;

	// Next.js 15 App Router .body metadata route (/docs/favicon.ico -> image/x-icon)
	req.path = "/docs/favicon.ico";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK_STR(st.content_type, "image/x-icon");
	close(st.fd);
	hw_js_response_free(&resp);

	// Precompressed sidecar negotiation: Safari ("gzip, deflate, br") gets br, NOT zstd!
	req.path = "/docs/_next/static/chunks/main.js";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, "gzip, deflate, br", &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK(st.content_encoding != NULL && strcmp(st.content_encoding, "br") == 0, "safari gets br, not zstd");
	close(st.fd);
	hw_js_response_free(&resp);

	// Client advertising zstd gets zstd
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, "zstd, br, gzip", &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK(st.content_encoding != NULL && strcmp(st.content_encoding, "zstd") == 0, "zstd client gets zstd");
	close(st.fd);
	hw_js_response_free(&resp);

	// Static redirect from routes-manifest.json
	req.path = "/docs/old-home";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_DYNAMIC);
	CHECK_EQ(resp.status, 308);
	CHECK(resp.extra_header_count == 1 && strcmp(resp.extra_headers[0].name, "Location") == 0 &&
	          strcmp(resp.extra_headers[0].value, "/docs/artists") == 0,
	      "redirect Location matches");
	hw_js_response_free(&resp);

	// Local /_next/image works; external SSRF and protocol-relative URLs rejected!
	req.path = "/docs/_next/image";
	req.query = "url=%2Fcover.jpg&w=640&q=75";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK_STR(st.content_type, "image/jpeg");
	close(st.fd);
	hw_js_response_free(&resp);

	req.query = "url=http%3A%2F%2F169.254.169.254%2Flatest&w=640&q=75";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_NOT_FOUND);
	hw_js_response_free(&resp);

	req.query = "url=%2F%2Fevil.example%2Fx.jpg&w=640&q=75";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_NOT_FOUND);
	hw_js_response_free(&resp);
	req.query = NULL;

	// Dotfile blocked, /.well-known/ allowed
	req.path = "/docs/.env";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_BAD_PATH);
	hw_js_response_free(&resp);

	req.path = "/docs/.well-known/health.txt";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	close(st.fd);
	hw_js_response_free(&resp);

	hw_nextjs_free(app);

	// 2. Next.js `output: 'export'` static export (out/_next/static + out/index.html + out/about.html + out/404.html)
	char exp_root[256];
	snprintf(exp_root, sizeof(exp_root), "%s/exported", tmpdir);
	mk_dir(exp_root);
	snprintf(p, sizeof(p), "%s/out", exp_root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/out/_next", exp_root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/out/_next/static", exp_root);
	mk_dir(p);
	snprintf(p, sizeof(p), "%s/out/_next/static/app.js", exp_root);
	write_file_str(p, "console.log('export');");
	snprintf(p, sizeof(p), "%s/out/index.html", exp_root);
	write_file_str(p, "<html>Export Home</html>");
	snprintf(p, sizeof(p), "%s/out/about.html", exp_root);
	write_file_str(p, "<html>Export About</html>");
	snprintf(p, sizeof(p), "%s/out/about.txt", exp_root);
	write_file_str(p, "0:[\"export-rsc\"]\n");
	snprintf(p, sizeof(p), "%s/out/404.html", exp_root);
	write_file_str(p, "<html>Export 404</html>");

	CHECK_EQ(hw_nextjs_detect_dir(exp_root, NULL, 0), 1);
	hw_nextjs_app *eapp = hw_nextjs_new(exp_root, NULL, err, sizeof(err));
	CHECK(eapp != NULL, "hw_nextjs_new static export failed: %s", err);

	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(eapp, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK_EQ(st.status, 200);
	close(st.fd);
	hw_js_response_free(&resp);

	req.path = "/about/";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(eapp, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK_EQ(st.status, 200);
	close(st.fd);
	hw_js_response_free(&resp);

	req.path = "/_next/static/app.js";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(eapp, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK(strstr(st.cache_control, "immutable") != NULL, "static export _next/static immutable");
	close(st.fd);
	hw_js_response_free(&resp);

	req.path = "/missing-export-page";
	hw_js_response_init(&resp);
	CHECK_EQ(hw_nextjs_handle_http(eapp, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_STATIC);
	CHECK_EQ(st.status, 404);
	close(st.fd);
	hw_js_response_free(&resp);

	hw_nextjs_free(eapp);
	rm_rf(tmpdir);
}

static int g_mock_ws_opened = 0;
static int g_mock_ws_msgs = 0;
static int g_mock_ws_closed = 0;
static int g_mock_stream_chunks = 0;

static void *mock_rt_create(const char *root, const char *cfg, char *err, size_t err_cap) {
	(void)root;
	(void)cfg;
	(void)err;
	(void)err_cap;
	return calloc(1, 1);
}
static void mock_rt_destroy(void *ctx) { free(ctx); }
static int mock_rt_ssr(void *ctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap) {
	(void)ctx;
	(void)req;
	(void)resp;
	(void)err;
	(void)err_cap;
	return 0;
}
static int mock_rt_api(void *ctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap) {
	(void)ctx;
	(void)resp;
	(void)err;
	(void)err_cap;
	if (req->stream_head && req->stream_write && req->stream_end) {
		if (req->stream_head(req->stream_ud, 200, "text/event-stream", NULL, 0) == 0) {
			(void)req->stream_write(req->stream_ud, (const uint8_t *)"data: hi\n\n", 10);
			req->stream_end(req->stream_ud, 1);
			return 1;
		}
	}
	return 0;
}
static int mock_rt_ws_open(void *ctx, uint64_t cid, const char *path, const char *query, const char *ip,
                           const hw_js_kv *hdrs, size_t hc, char *err, size_t err_cap) {
	(void)ctx;
	(void)cid;
	(void)path;
	(void)query;
	(void)ip;
	(void)hdrs;
	(void)hc;
	(void)err;
	(void)err_cap;
	g_mock_ws_opened++;
	return 0;
}
static int mock_rt_ws_msg(void *ctx, uint64_t cid, int is_bin, const uint8_t *d, size_t n, char *err, size_t err_cap) {
	(void)ctx;
	(void)cid;
	(void)is_bin;
	(void)d;
	(void)n;
	(void)err;
	(void)err_cap;
	g_mock_ws_msgs++;
	return 0;
}
static void mock_rt_ws_close(void *ctx, uint64_t cid, uint16_t code, const char *reason) {
	(void)ctx;
	(void)cid;
	(void)code;
	(void)reason;
	g_mock_ws_closed++;
}

static int mock_stream_head(void *ud, int st, const char *ct, const hw_js_hdr *h, size_t hc) {
	(void)ud;
	(void)h;
	(void)hc;
	CHECK_EQ(st, 200);
	CHECK_STR(ct, "text/event-stream");
	return 0;
}
static int mock_stream_write(void *ud, const uint8_t *chunk, size_t len) {
	(void)ud;
	(void)chunk;
	(void)len;
	g_mock_stream_chunks++;
	return 0;
}
static void mock_stream_end(void *ud, int ok) {
	(void)ud;
	CHECK_EQ(ok, 1);
}

static void test_nextjs_ws_and_streaming_hooks(void) {
	char tmpdir[128];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/hw-test-njws-%d", (int)getpid());
	char ndir[256], adir[256];
	snprintf(ndir, sizeof(ndir), "%s/.next", tmpdir);
	snprintf(adir, sizeof(adir), "%s/.next/server/app/api/ai", tmpdir);
	mkdir(tmpdir, 0755);
	mkdir(ndir, 0755);
	char sdir[256], appdir[256], apidir[256];
	snprintf(sdir, sizeof(sdir), "%s/.next/server", tmpdir);
	snprintf(appdir, sizeof(appdir), "%s/.next/server/app", tmpdir);
	snprintf(apidir, sizeof(apidir), "%s/.next/server/app/api", tmpdir);
	mkdir(sdir, 0755);
	mkdir(appdir, 0755);
	mkdir(apidir, 0755);
	mkdir(adir, 0755);
	char p[512];
	snprintf(p, sizeof(p), "%s/BUILD_ID", ndir);
	FILE *f = fopen(p, "w");
	fprintf(f, "build-ws-1\n");
	fclose(f);
	snprintf(p, sizeof(p), "%s/app-path-routes-manifest.json", ndir);
	f = fopen(p, "w");
	fprintf(f, "{\"%s\":\"%s\"}\n", "/api/ai/route", "/api/ai");
	fclose(f);
	snprintf(p, sizeof(p), "%s/route.js", adir);
	f = fopen(p, "w");
	fprintf(f, "export async function GET() {}\n");
	fclose(f);

	hw_js_runtime_v1 mock_rt;
	memset(&mock_rt, 0, sizeof(mock_rt));
	mock_rt.abi_version = HW_JS_RUNTIME_ABI_VERSION;
	mock_rt.name = "mock-ws-stream";
	mock_rt.create = mock_rt_create;
	mock_rt.destroy = mock_rt_destroy;
	mock_rt.render_ssr = mock_rt_ssr;
	mock_rt.exec_api = mock_rt_api;
	mock_rt.on_ws_open = mock_rt_ws_open;
	mock_rt.on_ws_message = mock_rt_ws_msg;
	mock_rt.on_ws_close = mock_rt_ws_close;

	char err[128] = "";
	hw_nextjs_app *app = hw_nextjs_new_with_runtime(tmpdir, &mock_rt, err, sizeof(err));
	CHECK(app != NULL, "created mock ws/stream nextjs app: %s", err);
	CHECK_EQ(hw_nextjs_has_ws_support(app), 1);

	CHECK_EQ(hw_nextjs_ws_open(app, 77, "/ws/desk", NULL, "127.0.0.1", NULL, 0, err, sizeof(err)), 0);
	CHECK_EQ(hw_nextjs_ws_message(app, 77, 0, (const uint8_t *)"ping", 4, err, sizeof(err)), 0);
	hw_nextjs_ws_close(app, 77, 1000, "done");
	CHECK_EQ(g_mock_ws_opened, 1);
	CHECK_EQ(g_mock_ws_msgs, 1);
	CHECK_EQ(g_mock_ws_closed, 1);

	hw_js_request req;
	memset(&req, 0, sizeof(req));
	req.method = "GET";
	req.path = "/api/ai";
	req.timeout_ms = 30000;
	req.stream_head = mock_stream_head;
	req.stream_write = mock_stream_write;
	req.stream_end = mock_stream_end;
	hw_static_target st;
	hw_js_response resp;
	hw_js_response_init(&resp);
	g_mock_stream_chunks = 0;
	CHECK_EQ(hw_nextjs_handle_http(app, &req, NULL, &st, &resp, err, sizeof(err)), HW_NEXTJS_DYNAMIC);
	CHECK_EQ(g_mock_stream_chunks, 1);
	hw_js_response_free(&resp);

	hw_nextjs_free(app);
	rm_rf(tmpdir);
}

int main(void) {
	hw_log_set_level(HW_LOG_ERROR);
	test_dynamic_route_matching();
	test_nextjs_core_reload_and_mock_plugin();
	test_git_sync_ci_hot_update();
	test_nextjs_site_e2e();
	test_nextjs_edge_cases_and_static_export();
	test_nextjs_ws_and_streaming_hooks();
	return 0;
}
