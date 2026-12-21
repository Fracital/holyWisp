/*
 * tests/test_ext_runtime.c - Unit tests for holyWisp's C11 Chrome extension runtime.
 */
#include "holywisp/ext_runtime.h"

#include "server/ext_internal.h"
#include "server/runtime_ctrl.h"
#include "test.h"

#include <pthread.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static void write_file_str(const char *path, const char *content) {
	FILE *fp = fopen(path, "wb");
	CHECK(fp != NULL, "fopen(%s) failed", path);
	size_t n = strlen(content);
	CHECK_EQ(fwrite(content, 1, n, fp), n);
	fclose(fp);
}

static int g_alarm_fires = 0;
static char g_last_alarm[HW_EXT_MAX_ALARM_NAME] = {0};

static void on_alarm_fired(const char *ext_id, const hw_ext_alarm *alarm, void *ud) {
	(void)ext_id;
	(void)ud;
	g_alarm_fires++;
	snprintf(g_last_alarm, sizeof(g_last_alarm), "%s", alarm->name);
}

typedef struct storage_event_log {
	hw_ext_registry *reg;
	int count;
	enum hw_ext_storage_area last_area;
	char last_key[HW_EXT_MAX_STORAGE_KEY];
	char last_old[128];
	int last_old_is_null;
	char last_new[128];
	int last_new_is_null;
	char read_inside_cb[128];
	int read_rc;
} storage_event_log;

static void on_storage_changed(const char *ext_id, enum hw_ext_storage_area area, const char *key,
                               const char *old_value_json, const char *new_value_json, void *ud) {
	storage_event_log *log = ud;
	log->count++;
	log->last_area = area;
	snprintf(log->last_key, sizeof(log->last_key), "%s", key ? key : "");
	log->last_old_is_null = (old_value_json == NULL);
	snprintf(log->last_old, sizeof(log->last_old), "%s", old_value_json ? old_value_json : "");
	log->last_new_is_null = (new_value_json == NULL);
	snprintf(log->last_new, sizeof(log->last_new), "%s", new_value_json ? new_value_json : "");
	// Reading inside the callback confirms the registry lock was released before dispatch.
	log->read_rc = hw_ext_storage_get(log->reg, ext_id, area, key, log->read_inside_cb, sizeof(log->read_inside_cb));
}

static enum hw_ext_dnr_action_type test_wr_hook(const char *ext_id, const char *url, uint32_t resource_type,
                                                char *redirect_out, size_t redirect_cap, void *ud) {
	(void)ext_id;
	(void)resource_type;
	(void)ud;
	if (strstr(url, "hook-block.example") != NULL) {
		return HW_EXT_DNR_BLOCK;
	}
	if (strstr(url, "hook-redir.example") != NULL) {
		snprintf(redirect_out, redirect_cap, "https://blocked.local/notice");
		return HW_EXT_DNR_REDIRECT;
	}
	return HW_EXT_DNR_NONE;
}

typedef struct mock_js_state {
	int init_calls;
	int destroy_calls;
	int alarm_calls;
	int req_calls;
	hw_ext_registry *reg;
	int reentrant_init_ok;
	int reentrant_req_ok;
} mock_js_state;

static void *mock_js_init(hw_ext_registry *reg, const hw_ext_manifest *m, void *ud, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	mock_js_state *st = ud;
	st->init_calls++;
	// Verify init_ext runs without holding rwlock so startup code can call storage APIs.
	if (reg && m && m->id[0]) {
		if (hw_ext_storage_set(reg, m->id, HW_EXT_STORAGE_SESSION, "boot", "true") == 0) {
			st->reentrant_init_ok = 1;
		}
	}
	return st;
}

static void mock_js_destroy(void *ctx, void *ud) {
	(void)ctx;
	mock_js_state *st = ud;
	st->destroy_calls++;
}

static int mock_js_alarm(void *ctx, const hw_ext_alarm *alarm, void *ud) {
	(void)ctx;
	(void)alarm;
	mock_js_state *st = ud;
	st->alarm_calls++;
	return 0;
}

static int mock_js_req(void *ctx, const char *url, uint32_t rtype, enum hw_ext_dnr_action_type *action_out,
                       char *redirect_out, size_t redirect_cap, void *ud) {
	(void)ctx;
	(void)rtype;
	(void)redirect_out;
	(void)redirect_cap;
	mock_js_state *st = ud;
	st->req_calls++;
	if (st->reg && strstr(url, "js-block.example") != NULL) {
		hw_ext_info infos[4];
		if (hw_ext_list(st->reg, infos, 4) > 0) {
			if (hw_ext_storage_set(st->reg, infos[0].id, HW_EXT_STORAGE_SESSION, "hit", "1") == 0) {
				st->reentrant_req_ok = 1;
			}
		}
	}
	if (strstr(url, "js-block.example") != NULL) {
		*action_out = HW_EXT_DNR_BLOCK;
		return 0;
	}
	return 1;
}

static void test_fast_domain_vs_regex(void) {
	static const char *const fast_patterns[] = {"||blocked.example^", "||blocked.example", "||Sub.Blocked.Example^",
	                                            "||127.0.0.1^"};
	for (size_t i = 0; i < sizeof(fast_patterns) / sizeof(fast_patterns[0]); i++) {
		hw_ext_dnr_rule spec;
		hw_ext_compiled_rule cr;
		char err[128] = {0};
		memset(&spec, 0, sizeof(spec));
		spec.id = (int32_t)(i + 1);
		spec.priority = 1;
		spec.action = HW_EXT_DNR_BLOCK;
		snprintf(spec.url_filter, sizeof(spec.url_filter), "%s", fast_patterns[i]);
		CHECK_EQ(hw_ext_dnr_compile_rule(&spec, &cr, err, sizeof(err)), 0);
		CHECK_EQ(cr.has_fast_domain, 1);
		CHECK_EQ(cr.has_url_re, 0);
		hw_ext_dnr_free_compiled_rule(&cr);
	}

	static const char *const regex_patterns[] = {
	    "||blocked.example/path", "||blocked.example/*.js", "||blocked.example^foo^",   "||blocked.example|",
	    "||.blocked.example^",    "||blocked..example^",    "|https://blocked.example", "blocked.example"};
	for (size_t i = 0; i < sizeof(regex_patterns) / sizeof(regex_patterns[0]); i++) {
		hw_ext_dnr_rule spec;
		hw_ext_compiled_rule cr;
		char err[128] = {0};
		memset(&spec, 0, sizeof(spec));
		spec.id = (int32_t)(i + 10);
		spec.priority = 1;
		spec.action = HW_EXT_DNR_BLOCK;
		snprintf(spec.url_filter, sizeof(spec.url_filter), "%s", regex_patterns[i]);
		CHECK_EQ(hw_ext_dnr_compile_rule(&spec, &cr, err, sizeof(err)), 0);
		CHECK_EQ(cr.has_fast_domain, 0);
		CHECK_EQ(cr.has_url_re, 1);
		hw_ext_dnr_free_compiled_rule(&cr);
	}

	// Case-sensitive domain filter must stay on the regex path.
	hw_ext_dnr_rule cs_spec;
	hw_ext_compiled_rule cs_cr;
	memset(&cs_spec, 0, sizeof(cs_spec));
	cs_spec.id = 99;
	cs_spec.priority = 1;
	cs_spec.action = HW_EXT_DNR_BLOCK;
	cs_spec.is_case_sensitive = 1;
	snprintf(cs_spec.url_filter, sizeof(cs_spec.url_filter), "||Blocked.Example^");
	CHECK_EQ(hw_ext_dnr_compile_rule(&cs_spec, &cs_cr, NULL, 0), 0);
	CHECK_EQ(cs_cr.has_fast_domain, 0);
	CHECK_EQ(cs_cr.has_url_re, 1);
	hw_ext_dnr_free_compiled_rule(&cs_cr);

	// Verify fast-path `||blocked.example^` matches identically to its compiled POSIX ERE.
	hw_ext_dnr_rule fspec;
	hw_ext_compiled_rule fast_cr, re_cr;
	memset(&fspec, 0, sizeof(fspec));
	fspec.id = 1;
	fspec.priority = 1;
	fspec.action = HW_EXT_DNR_BLOCK;
	snprintf(fspec.url_filter, sizeof(fspec.url_filter), "||blocked.example^");
	CHECK_EQ(hw_ext_dnr_compile_rule(&fspec, &fast_cr, NULL, 0), 0);
	CHECK_EQ(fast_cr.has_fast_domain, 1);
	CHECK_STR(fast_cr.fast_domain, "blocked.example");

	memset(&re_cr, 0, sizeof(re_cr));
	re_cr.spec = fspec;
	CHECK_EQ(regcomp(&re_cr.url_re, "^[a-zA-Z-]+://([a-zA-Z0-9-]+\\.)*blocked\\.example([^A-Za-z0-9_.%-]|$)",
	                 REG_EXTENDED | REG_NOSUB | REG_ICASE),
	         0);
	re_cr.has_url_re = 1;

	static const char *const urls[] = {"https://blocked.example/",
	                                   "http://blocked.example",
	                                   "https://blocked.example:8443/path?a=1#frag",
	                                   "https://sub.blocked.example/x",
	                                   "https://a.b.c.blocked.example/",
	                                   "HTTPS://SUB.BLOCKED.EXAMPLE/UPPER",
	                                   "ws://blocked.example/socket",
	                                   "ftp://blocked.example/file",
	                                   "https://notblocked.example/",
	                                   "https://blocked.example.evil.org/",
	                                   "https://blocked.exampleorg/",
	                                   "https://other.test/blocked.example",
	                                   "blocked.example/no-scheme"};
	for (size_t i = 0; i < sizeof(urls) / sizeof(urls[0]); i++) {
		char host[256] = {0};
		(void)hw_ext_extract_host(urls[i], host, sizeof(host));
		int m_fast = hw_ext_dnr_rule_matches(&fast_cr, urls[i], host, HW_EXT_RES_MAIN_FRAME);
		int m_re = hw_ext_dnr_rule_matches(&re_cr, urls[i], host, HW_EXT_RES_MAIN_FRAME);
		CHECK_EQ(m_fast, m_re);
	}
	hw_ext_dnr_free_compiled_rule(&fast_cr);
	hw_ext_dnr_free_compiled_rule(&re_cr);
}

// The Chrome manifest key is "declarativeNetRequest". The extnav staging copies rename it to
// "declarative_net_request", so both spellings have to load the same rule set.
static void test_dnr_manifest_key_spellings(void) {
	static const char *const manifests[2] = {
	    "{\n"
	    "  \"manifest_version\": 3,\n"
	    "  \"name\": \"SpellTest\",\n"
	    "  \"version\": \"1.0\",\n"
	    "  \"background\": { \"service_worker\": \"sw.js\" },\n"
	    "  \"permissions\": [\"declarativeNetRequest\", \"storage\"],\n"
	    "  \"declarativeNetRequest\": {\n"
	    "    \"rule_resources\": [ { \"id\": \"r1\", \"enabled\": true, \"path\": \"rules.json\" } ]\n"
	    "  }\n"
	    "}\n",
	    "{\n"
	    "  \"manifest_version\": 3,\n"
	    "  \"name\": \"SpellTest\",\n"
	    "  \"version\": \"1.0\",\n"
	    "  \"background\": { \"service_worker\": \"sw.js\" },\n"
	    "  \"permissions\": [\"declarativeNetRequest\", \"storage\"],\n"
	    "  \"declarative_net_request\": {\n"
	    "    \"rule_resources\": [ { \"id\": \"r1\", \"enabled\": true, \"path\": \"rules.json\" } ]\n"
	    "  }\n"
	    "}\n"};
	const char *const rules =
	    "[\n"
	    "  { \"id\": 1, \"priority\": 1,\n"
	    "    \"action\": { \"type\": \"block\" },\n"
	    "    \"condition\": { \"urlFilter\": \"||blocked.example^\", \"resourceTypes\": [\"main_frame\"] }\n"
	    "  }\n"
	    "]\n";

	for (size_t i = 0; i < 2; i++) {
		char dir[256], mp[512], rp[512];
		hw_test_tmp(dir, sizeof(dir), "hw-ext-dnr-spell");
		CHECK(mkdtemp(dir) != NULL, "mkdtemp dnr spell failed");
		snprintf(mp, sizeof(mp), "%s/manifest.json", dir);
		snprintf(rp, sizeof(rp), "%s/rules.json", dir);
		write_file_str(mp, manifests[i]);
		write_file_str(rp, rules);

		hw_ext_registry *reg = hw_ext_registry_new();
		char id[HW_EXT_ID_LEN + 1] = {0};
		char err[256] = {0};
		CHECK_EQ(hw_ext_install_dir(reg, dir, NULL, id, err, sizeof(err)), 0);
		hw_ext_info info;
		CHECK_EQ(hw_ext_get_info(reg, id, &info), 0);
		CHECK_EQ(info.static_rule_count, 1);

		char host[256] = {0};
		(void)hw_ext_extract_host("https://blocked.example/", host, sizeof(host));
		hw_ext_match_result mres;
		CHECK_EQ(hw_ext_match_url_ex(reg, id, "https://blocked.example/", host, "GET", HW_EXT_RES_MAIN_FRAME, &mres),
		         1);
		CHECK_EQ(mres.action, HW_EXT_DNR_BLOCK);

		hw_ext_registry_free(reg);
		unlink(mp);
		unlink(rp);
		rmdir(dir);
	}
	printf("ok dnr_manifest_key_spellings\n");
}

// Chrome derives an unpacked extension's id from the manifest "key" when one is present, and
// from the install path otherwise. The key has to win or the runtime id never matches the
// vendor's webstore id.
static void test_manifest_key_derives_chrome_id(void) {
	// The imtlazarus bundle's manifest key. Chrome renders it as cgigopjakkeclhggchgnhmpmhghcbnaf.
	static const char *const KEY = "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAon3swzsw5QNfCi9gTaNv"
	                               "p23lKcg9Y1pKO9UdDmzTcIPUu9QgoBB0Ub4IZsRTlEJR/SLbt5wOKIE+NdMQcBD4"
	                               "0SHvolaM+6cn7pk+slD3xlWKmQJw5isv9njPOOud0j05JvAZA6nNu+zf3OhNobNr"
	                               "ZRoR1MLZewon11/Es39AepKxuYA7MWX+wWN/LMx8szE+lxGQYe50/lm/mScYYViQ"
	                               "5gWRprmEVe9sF9HMnIxyKFPzxhkYiihGntEgx1t0mEynqc8e8l71t0kD/yhRnWgI"
	                               "JrsZHzQwUONWPXvTEgZTGlCjVgnBOqZYf/fqtgwnagNocpfzmQsWFs5MVqXL86Dc"
	                               "1QIDAQAB";

	char dir[256], mp[512];
	hw_test_tmp(dir, sizeof(dir), "hw-ext-key");
	CHECK(mkdtemp(dir) != NULL, "mkdtemp key failed");
	snprintf(mp, sizeof(mp), "%s/manifest.json", dir);
	write_file_str(mp, "{\n"
	                   "  \"manifest_version\": 3,\n"
	                   "  \"name\": \"KeyTest\",\n"
	                   "  \"version\": \"1.0\",\n"
	                   "  \"key\": \"");
	{
		FILE *fp = fopen(mp, "ab");
		CHECK(fp != NULL, "fopen append failed");
		fputs(KEY, fp);
		fputs("\"\n}\n", fp);
		fclose(fp);
	}

	hw_ext_registry *reg = hw_ext_registry_new();
	char id[HW_EXT_ID_LEN + 1] = {0};
	char err[256] = {0};
	CHECK_EQ(hw_ext_install_dir(reg, dir, NULL, id, err, sizeof(err)), 0);
	CHECK_EQ(strlen(id), 32);
	CHECK_STR(id, "cgigopjakkeclhggchgnhmpmhghcbnaf");

	hw_ext_registry_free(reg);
	unlink(mp);
	rmdir(dir);
	printf("ok manifest_key_derives_chrome_id\n");
}

static void test_mv2_app_and_page_scripts(void) {
	const char *html = "<!doctype html><html><head>"
	                   "<!-- <script src=\"/commented.js\"></script> -->"
	                   "<script src=\"/vendor/a.js\"></script>"
	                   "<SCRIPT data-src=\"ignore.js\" SRC='js/b.js'></SCRIPT>"
	                   "<script>   \n\t  </script>"
	                   "<script type=\"text/javascript\">window.boot = true;</script>"
	                   "</head><body></body></html>";

	CHECK_EQ(hw_ext_extract_page_scripts(html, NULL, 0), 3u);

	hw_ext_page_script one[1];
	CHECK_EQ(hw_ext_extract_page_scripts(html, one, 1), 3u);
	CHECK_EQ(one[0].is_inline, 0);
	CHECK_STR(one[0].value, "vendor/a.js");
	hw_ext_free_page_scripts(one, 1);

	hw_ext_page_script all[4];
	CHECK_EQ(hw_ext_extract_page_scripts(html, all, 4), 3u);
	CHECK_EQ(all[0].is_inline, 0);
	CHECK_STR(all[0].value, "vendor/a.js");
	CHECK_EQ(all[1].is_inline, 0);
	CHECK_STR(all[1].value, "js/b.js");
	CHECK_EQ(all[2].is_inline, 1);
	CHECK_STR(all[2].value, "window.boot = true;");
	hw_ext_free_page_scripts(all, 3);

	// MV2 legacy Chrome Packaged App fallback: app.background.scripts (LanSchool Student).
	char dir1[256], dir2[256], p1[512], p2[512], bg_html[512];
	hw_test_tmp(dir1, sizeof(dir1), "hw-ext-app");
	CHECK(mkdtemp(dir1) != NULL, "mkdtemp app failed");
	snprintf(p1, sizeof(p1), "%s/manifest.json", dir1);
	write_file_str(p1, "{\n"
	                   "  \"manifest_version\": 2,\n"
	                   "  \"name\": \"LegacyApp\",\n"
	                   "  \"version\": \"2.0\",\n"
	                   "  \"app\": { \"background\": { \"scripts\": [\"bg1.js\", \"bg2.js\"] } }\n"
	                   "}\n");

	// MV2 background.page HTML extraction during install.
	hw_test_tmp(dir2, sizeof(dir2), "hw-ext-page");
	CHECK(mkdtemp(dir2) != NULL, "mkdtemp page failed");
	snprintf(p2, sizeof(p2), "%s/manifest.json", dir2);
	snprintf(bg_html, sizeof(bg_html), "%s/bg.html", dir2);
	write_file_str(p2, "{\n"
	                   "  \"manifest_version\": 2,\n"
	                   "  \"name\": \"EventPage\",\n"
	                   "  \"version\": \"3.0\",\n"
	                   "  \"background\": { \"page\": \"bg.html\" }\n"
	                   "}\n");
	write_file_str(bg_html, "<html><script src=\"/loader.js\"></script><script>var x=1;</script></html>");

	hw_ext_registry *reg = hw_ext_registry_new();
	char id1[HW_EXT_ID_LEN + 1] = {0}, id2[HW_EXT_ID_LEN + 1] = {0};
	CHECK_EQ(hw_ext_install_dir(reg, dir1, NULL, id1, NULL, 0), 0);
	CHECK_EQ(hw_ext_install_dir(reg, dir2, NULL, id2, NULL, 0), 0);

	hw_ext_info info;
	hw_ext_manifest m;
	CHECK_EQ(hw_ext_get_info(reg, id1, &info), 0);
	CHECK_EQ(info.bg_script_count, 2u);
	CHECK_EQ(hw_ext_get_manifest(reg, id1, &m), 0);
	CHECK_STR(m.bg_scripts[0], "bg1.js");
	CHECK_STR(m.bg_scripts[1], "bg2.js");

	CHECK_EQ(hw_ext_get_info(reg, id2, &info), 0);
	CHECK_EQ(info.has_bg_page, 1);
	CHECK_EQ(info.bg_script_count, 1u);
	CHECK_EQ(hw_ext_get_manifest(reg, id2, &m), 0);
	CHECK_STR(m.bg_scripts[0], "loader.js");

	hw_ext_registry_free(reg);
	unlink(p1);
	rmdir(dir1);
	unlink(bg_html);
	unlink(p2);
	rmdir(dir2);
}

typedef struct global_thread_arg {
	hw_ext_registry *ptr;
} global_thread_arg;

static void *global_init_worker(void *arg) {
	global_thread_arg *ga = arg;
	ga->ptr = hw_ext_global_registry();
	return NULL;
}

typedef struct reader_arg {
	const hw_ext_registry *reg;
	const char *ext_id;
	int failed;
} reader_arg;

static void *concurrent_reader(void *arg) {
	reader_arg *ra = arg;
	hw_ext_match_result res;
	for (int i = 0; i < 500; i++) {
		int m = hw_ext_match_url_ex(ra->reg, ra->ext_id, "https://blocked.example/a", "https://app.school.edu/", "GET",
		                            HW_EXT_RES_MAIN_FRAME, &res);
		if (m != 1 || res.action != HW_EXT_DNR_BLOCK) {
			ra->failed = 1;
			return NULL;
		}
		m = hw_ext_match_url_ex(ra->reg, ra->ext_id, "https://ok.blocked.example/a", "https://app.school.edu/", "GET",
		                        HW_EXT_RES_MAIN_FRAME, &res);
		if (m != 1 || res.action != HW_EXT_DNR_ALLOW) {
			ra->failed = 1;
			return NULL;
		}
	}
	return NULL;
}

static void test_global_registry_and_rwlock(const char *dir) {
	hw_ext_global_registry_shutdown();
	pthread_t tids[4];
	global_thread_arg gargs[4];
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_create(&tids[i], NULL, global_init_worker, &gargs[i]), 0);
	}
	for (int i = 0; i < 4; i++) pthread_join(tids[i], NULL);
	hw_ext_registry *g = hw_ext_global_registry();
	CHECK(g != NULL, "global registry non-null");
	for (int i = 0; i < 4; i++) CHECK(gargs[i].ptr == g, "singleton pointer match");

	char ext_id[HW_EXT_ID_LEN + 1] = {0};
	CHECK_EQ(hw_ext_install_dir(g, dir, NULL, ext_id, NULL, 0), 0);

	reader_arg rargs[4];
	for (int i = 0; i < 4; i++) {
		rargs[i].reg = g;
		rargs[i].ext_id = ext_id;
		rargs[i].failed = 0;
		CHECK_EQ(pthread_create(&tids[i], NULL, concurrent_reader, &rargs[i]), 0);
	}
	for (int i = 0; i < 4; i++) {
		pthread_join(tids[i], NULL);
		CHECK_EQ(rargs[i].failed, 0);
	}

	hw_ext_global_registry_shutdown();
	hw_ext_registry *g2 = hw_ext_global_registry();
	CHECK(g2 != NULL, "global registry re-init after shutdown");
	CHECK_EQ(hw_ext_list(g2, NULL, 0), 0u);
	hw_ext_global_registry_shutdown();
}

static void set_auth(hw_http_request *req, const char *tok) {
	snprintf(req->headers[0].name, sizeof(req->headers[0].name), "Authorization");
	snprintf(req->headers[0].value, sizeof(req->headers[0].value), "Bearer %s", tok);
	req->header_count = 1;
}

static void test_runtime_ctrl_ext_endpoints(const char *dir) {
	hw_ext_global_registry_shutdown();
	char mpath[256];
	snprintf(mpath, sizeof(mpath), "/tmp/holywisp-ext-runtime-%lld.json", (long long)getpid());
	unlink(mpath);

	hw_runtime_ctrl_cfg cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.http_port = 6129;
	cfg.manifest_override = mpath;
	hw_runtime_ctrl *rc = hw_runtime_ctrl_new(&cfg);
	CHECK(rc != NULL, "runtime_ctrl_new");
	const char *tok = hw_runtime_ctrl_auth_token(rc);

	hw_http_request req;
	int st = 0;
	char *out = NULL;
	size_t olen = 0;

	// Unauthorized request rejected.
	memset(&req, 0, sizeof(req));
	snprintf(req.method, sizeof(req.method), "GET");
	snprintf(req.path, sizeof(req.path), "/_hw/ext/list");
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 401);
	free(out);

	// Install missing dir -> 400.
	set_auth(&req, tok);
	snprintf(req.method, sizeof(req.method), "POST");
	snprintf(req.path, sizeof(req.path), "/_hw/ext/install");
	const char *bad_inst = "{}";
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)bad_inst, strlen(bad_inst), &st, &out, &olen), 1);
	CHECK_EQ(st, 400);
	free(out);

	// Install valid extension with explicit 32-char ID.
	const char *ext_id = "abcdefghijklmnopabcdefghijklmnop";
	char ibody[512];
	snprintf(ibody, sizeof(ibody), "{\"dir\":\"%s\",\"id\":\"%s\"}", dir, ext_id);
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)ibody, strlen(ibody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, ext_id) != NULL, "install response includes id");
	CHECK(hw_test_json_valid(out), "install response valid json");
	free(out);

	// List extensions.
	snprintf(req.method, sizeof(req.method), "GET");
	snprintf(req.path, sizeof(req.path), "/_hw/ext/list");
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, NULL, 0, &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, "\"MockFilter\"") != NULL, "list contains MockFilter");
	CHECK(strstr(out, ext_id) != NULL, "list contains ext_id");
	CHECK(hw_test_json_valid(out), "list response valid json");
	free(out);

	// Seed managed policy.
	snprintf(req.method, sizeof(req.method), "POST");
	snprintf(req.path, sizeof(req.path), "/_hw/ext/policy");
	char pbody[256];
	snprintf(pbody, sizeof(pbody), "{\"id\":\"%s\",\"key\":\"tenant\",\"value\":\"\\\"district-z\\\"\"}", ext_id);
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)pbody, strlen(pbody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	free(out);
	char sval[128] = {0};
	CHECK_EQ(hw_ext_storage_get(hw_ext_global_registry(), ext_id, HW_EXT_STORAGE_MANAGED, "tenant", sval, sizeof(sval)),
	         1);
	CHECK_STR(sval, "\"district-z\"");

	// Match URL against specific extension.
	snprintf(req.path, sizeof(req.path), "/_hw/ext/match");
	char mbody[512];
	snprintf(mbody, sizeof(mbody),
	         "{\"url\":\"https://blocked.example/x\",\"extId\":\"%s\",\"resourceType\":\"main_frame\"}", ext_id);
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)mbody, strlen(mbody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, "\"matched\":true") != NULL && strstr(out, "\"action\":\"block\"") != NULL, "match block");
	CHECK(hw_test_json_valid(out), "match response valid json");
	free(out);

	// Match with initiator and method.
	snprintf(mbody, sizeof(mbody),
	         "{\"url\":\"https://api.school.test/submit\",\"extId\":\"%s\",\"resourceType\":\"xmlhttprequest\","
	         "\"initiator\":\"https://portal.school.edu/app\",\"method\":\"POST\"}",
	         ext_id);
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)mbody, strlen(mbody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, "\"matched\":true") != NULL && strstr(out, "\"matchedRuleId\":5") != NULL, "match rule 5");
	free(out);

	// Match with unknown extId -> 404.
	snprintf(mbody, sizeof(mbody),
	         "{\"url\":\"https://blocked.example/\",\"extId\":\"pppppppppppppppppppppppppppppppp\"}");
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)mbody, strlen(mbody), &st, &out, &olen), 1);
	CHECK_EQ(st, 404);
	free(out);

	// Match across all extensions (no extId).
	const char *allbody = "{\"url\":\"https://blocked.example/\",\"resourceType\":\"main_frame\"}";
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)allbody, strlen(allbody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	CHECK(strstr(out, "\"results\":[") != NULL && strstr(out, "\"action\":\"block\"") != NULL, "match all");
	CHECK(hw_test_json_valid(out), "match all response valid json");
	free(out);

	// Uninstall.
	snprintf(req.path, sizeof(req.path), "/_hw/ext/uninstall");
	char ubody[128];
	snprintf(ubody, sizeof(ubody), "{\"id\":\"%s\"}", ext_id);
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)ubody, strlen(ubody), &st, &out, &olen), 1);
	CHECK_EQ(st, 200);
	free(out);
	CHECK_EQ(hw_runtime_ctrl_handle_http(rc, &req, (const uint8_t *)ubody, strlen(ubody), &st, &out, &olen), 1);
	CHECK_EQ(st, 404);
	free(out);

	hw_runtime_ctrl_free(rc);
	hw_ext_global_registry_shutdown();
	unlink(mpath);
}

static void test_session_rules_and_limit(const char *dir) {
	hw_ext_registry *reg = hw_ext_registry_new();
	char ext_id[HW_EXT_ID_LEN + 1] = {0};
	char err[128] = {0};
	CHECK_EQ(hw_ext_install_dir(reg, dir, NULL, ext_id, err, sizeof(err)), 0);

	// Same rule ID 100 allowed in both dynamic and session namespaces.
	hw_ext_dnr_rule dyn, ses, ses_hi;
	memset(&dyn, 0, sizeof(dyn));
	dyn.id = 100;
	dyn.priority = 2;
	dyn.action = HW_EXT_DNR_BLOCK;
	snprintf(dyn.url_filter, sizeof(dyn.url_filter), "||combo.example^");
	CHECK_EQ(hw_ext_dnr_add_dynamic_rule(reg, ext_id, &dyn, err, sizeof(err)), 0);

	memset(&ses, 0, sizeof(ses));
	ses.id = 100;
	ses.priority = 2;
	ses.action = HW_EXT_DNR_ALLOW;
	snprintf(ses.url_filter, sizeof(ses.url_filter), "||combo.example^");
	CHECK_EQ(hw_ext_dnr_add_session_rule(reg, ext_id, &ses, err, sizeof(err)), 0);
	// Duplicate session ID rejected.
	CHECK_EQ(hw_ext_dnr_add_session_rule(reg, ext_id, &ses, err, sizeof(err)), -1);

	memset(&ses_hi, 0, sizeof(ses_hi));
	ses_hi.id = 101;
	ses_hi.priority = 5;
	ses_hi.action = HW_EXT_DNR_REDIRECT;
	snprintf(ses_hi.url_filter, sizeof(ses_hi.url_filter), "||combo.example^");
	snprintf(ses_hi.redirect_url, sizeof(ses_hi.redirect_url), "https://redir.local/");
	CHECK_EQ(hw_ext_dnr_add_session_rule(reg, ext_id, &ses_hi, err, sizeof(err)), 0);

	hw_ext_match_result res;
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://combo.example/", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_REDIRECT);
	CHECK_EQ(res.matched_rule_id, 101);
	CHECK_EQ(res.is_session, 1);
	CHECK_EQ(res.is_dynamic, 0);

	// Removing rule 101 keeps remaining session rules sorted; rule 100 (allow) beats dyn 100 (block).
	CHECK_EQ(hw_ext_dnr_remove_session_rule(reg, ext_id, 101), 0);
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://combo.example/", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_ALLOW);
	CHECK_EQ(res.matched_rule_id, 100);
	CHECK_EQ(res.is_session, 1);

	hw_ext_info info;
	CHECK_EQ(hw_ext_get_info(reg, ext_id, &info), 0);
	CHECK_EQ(info.static_rule_count, 5u);
	CHECK_EQ(info.dynamic_rule_count, 1u);
	CHECK_EQ(info.session_rule_count, 1u);
	CHECK_EQ(hw_ext_dnr_rule_count(reg, ext_id), 7u);

	CHECK_EQ(hw_ext_dnr_clear_session_rules(reg, ext_id), 0);
	CHECK_EQ(hw_ext_dnr_clear_dynamic_rules(reg, ext_id), 0);
	CHECK_EQ(hw_ext_dnr_rule_count(reg, ext_id), 5u);

	// Enforce combined HW_EXT_DNR_MAX_DYNAMIC_AND_SESSION (30,000) across dynamic + session.
	hw_ext_dnr_rule bulk;
	memset(&bulk, 0, sizeof(bulk));
	bulk.priority = 1;
	bulk.action = HW_EXT_DNR_BLOCK;
	for (int32_t i = 1; i <= 15000; i++) {
		bulk.id = i;
		snprintf(bulk.url_filter, sizeof(bulk.url_filter), "||dyn%d.example^", i);
		CHECK_EQ(hw_ext_dnr_add_dynamic_rule(reg, ext_id, &bulk, err, sizeof(err)), 0);
	}
	for (int32_t i = 1; i <= 15000; i++) {
		bulk.id = i;
		snprintf(bulk.url_filter, sizeof(bulk.url_filter), "||ses%d.example^", i);
		CHECK_EQ(hw_ext_dnr_add_session_rule(reg, ext_id, &bulk, err, sizeof(err)), 0);
	}
	bulk.id = 30001;
	snprintf(bulk.url_filter, sizeof(bulk.url_filter), "||over.example^");
	CHECK_EQ(hw_ext_dnr_add_dynamic_rule(reg, ext_id, &bulk, err, sizeof(err)), -1);
	CHECK_EQ(hw_ext_dnr_add_session_rule(reg, ext_id, &bulk, err, sizeof(err)), -1);

	// Freeing one slot lets one more session rule fit.
	CHECK_EQ(hw_ext_dnr_remove_dynamic_rule(reg, ext_id, 15000), 0);
	CHECK_EQ(hw_ext_dnr_add_session_rule(reg, ext_id, &bulk, err, sizeof(err)), 0);
	CHECK_EQ(hw_ext_dnr_clear_session_rules(reg, ext_id), 0);
	CHECK_EQ(hw_ext_dnr_clear_dynamic_rules(reg, ext_id), 0);

	hw_ext_registry_free(reg);
}

static int manifest_has_perm(const hw_ext_manifest *m, const char *perm) {
	for (size_t i = 0; i < m->permission_count; i++) {
		if (strcmp(m->permissions[i], perm) == 0) return 1;
	}
	return 0;
}

static void test_staged_bundles_id_and_permissions(void) {
	const char *imt_dir = "/home/dev/.local/share/holt/extensions-staging/imtlazarus";
	const char *hap_dir = "/home/dev/.local/share/holt/extensions-staging/haparahighlights";
	const char *ns_dir = "/home/dev/.local/share/holt/extensions-staging/netsupport";
	const char *ic_dir = "/home/dev/.local/share/holt/extensions-staging/interclass";

	if (access(imt_dir, R_OK) != 0 || access(hap_dir, R_OK) != 0 || access(ns_dir, R_OK) != 0 ||
	    access(ic_dir, R_OK) != 0) {
		// Staged bundles are optional in clean CI environments.
		return;
	}

	hw_ext_registry *reg = hw_ext_registry_new();
	CHECK(reg != NULL, "hw_ext_registry_new failed");
	char id[HW_EXT_ID_LEN + 1] = {0};
	char err[256] = {0};
	hw_ext_manifest m;

	// imtlazarus: manifest.key derives exact Chrome catalog id; has webRequest + webRequestBlocking.
	CHECK_EQ(hw_ext_install_dir(reg, imt_dir, NULL, id, err, sizeof(err)), 0);
	CHECK_STR(id, "cgigopjakkeclhggchgnhmpmhghcbnaf");
	CHECK_EQ(hw_ext_get_manifest(reg, id, &m), 0);
	CHECK_EQ(manifest_has_perm(&m, "webRequest"), 1);
	CHECK_EQ(manifest_has_perm(&m, "webRequestBlocking"), 1);

	// haparahighlights: manifest.key derives exact Chrome catalog id; has webRequest + webRequestBlocking.
	CHECK_EQ(hw_ext_install_dir(reg, hap_dir, NULL, id, err, sizeof(err)), 0);
	CHECK_STR(id, "aceopacgaepdcelohobicpffbbejnfac");
	CHECK_EQ(hw_ext_get_manifest(reg, id, &m), 0);
	CHECK_EQ(manifest_has_perm(&m, "webRequest"), 1);
	CHECK_EQ(manifest_has_perm(&m, "webRequestBlocking"), 1);

	// netsupport: no manifest.key (falls back to path derivation), no webRequest/webRequestBlocking.
	CHECK_EQ(hw_ext_install_dir(reg, ns_dir, NULL, id, err, sizeof(err)), 0);
	CHECK_EQ(strlen(id), HW_EXT_ID_LEN);
	CHECK_EQ(hw_ext_get_manifest(reg, id, &m), 0);
	CHECK_EQ(manifest_has_perm(&m, "webRequest"), 0);
	CHECK_EQ(manifest_has_perm(&m, "webRequestBlocking"), 0);

	// interclass: static DNR guard rule redirects non-excluded hosts (porn.com, example.com) and allows google.com.
	CHECK_EQ(hw_ext_install_dir(reg, ic_dir, NULL, id, err, sizeof(err)), 0);
	hw_ext_match_result res;
	CHECK_EQ(hw_ext_match_url_ex(reg, id, "https://porn.com/", NULL, "GET", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_REDIRECT);
	CHECK_EQ(hw_ext_match_url_ex(reg, id, "https://www.google.com/", NULL, "GET", HW_EXT_RES_MAIN_FRAME, &res), 0);
	CHECK_EQ(res.action, HW_EXT_DNR_NONE);

	hw_ext_registry_free(reg);
}

int main(void) {
	char dir[256];
	hw_test_tmp(dir, sizeof(dir), "hw-ext-test");
	CHECK(mkdtemp(dir) != NULL, "mkdtemp failed");

	char manifest_path[512], rules_path[512], asset_path[512];
	snprintf(manifest_path, sizeof(manifest_path), "%s/manifest.json", dir);
	snprintf(rules_path, sizeof(rules_path), "%s/rules.json", dir);
	snprintf(asset_path, sizeof(asset_path), "%s/policy.txt", dir);

	write_file_str(manifest_path, "{\n"
	                              "  \"manifest_version\": 3,\n"
	                              "  \"name\": \"MockFilter\",\n"
	                              "  \"version\": \"1.2.3\",\n"
	                              "  \"background\": { \"service_worker\": \"sw.js\" },\n"
	                              "  \"permissions\": [\"declarativeNetRequest\", \"storage\", \"alarms\"],\n"
	                              "  \"host_permissions\": [\"<all_urls>\"],\n"
	                              "  \"declarativeNetRequest\": {\n"
	                              "    \"rule_resources\": [\n"
	                              "      { \"id\": \"ruleset_1\", \"enabled\": true, \"path\": \"rules.json\" }\n"
	                              "    ]\n"
	                              "  }\n"
	                              "}\n");

	write_file_str(
	    rules_path,
	    "[\n"
	    "  {\n"
	    "    \"id\": 1, \"priority\": 1,\n"
	    "    \"action\": { \"type\": \"block\" },\n"
	    "    \"condition\": { \"urlFilter\": \"||blocked.example^\", \"resourceTypes\": [\"main_frame\"] }\n"
	    "  },\n"
	    "  {\n"
	    "    \"id\": 2, \"priority\": 2,\n"
	    "    \"action\": { \"type\": \"allow\" },\n"
	    "    \"condition\": { \"urlFilter\": \"||ok.blocked.example^\" }\n"
	    "  },\n"
	    "  {\n"
	    "    \"id\": 3, \"priority\": 1,\n"
	    "    \"action\": { \"type\": \"block\" },\n"
	    "    \"condition\": { \"regexFilter\": \"^https://evil-[0-9]+\\\\.test/\" }\n"
	    "  },\n"
	    "  {\n"
	    "    \"id\": 4, \"priority\": 1,\n"
	    "    \"action\": { \"type\": \"block\" },\n"
	    "    \"condition\": { \"requestDomains\": [\"games.school\"], \"excludedRequestDomains\": [\"edu.games.school\"] }\n"
	    "  },\n"
	    "  {\n"
	    "    \"id\": 5, \"priority\": 1,\n"
	    "    \"action\": { \"type\": \"block\" },\n"
	    "    \"condition\": {\n"
	    "      \"urlFilter\": \"||api.school.test^\",\n"
	    "      \"initiatorDomains\": [\"school.edu\"],\n"
	    "      \"excludedInitiatorDomains\": [\"admin.school.edu\"],\n"
	    "      \"requestMethods\": [\"post\", \"put\"],\n"
	    "      \"resourceTypes\": [\"xmlhttprequest\"]\n"
	    "    }\n"
	    "  }\n"
	    "]\n");

	write_file_str(asset_path, "hello-ext");

	hw_ext_registry *reg = hw_ext_registry_new();
	CHECK(reg != NULL, "registry_new failed");

	mock_js_state js_st = {0};
	js_st.reg = reg;
	hw_ext_js_backend js_be = {.name = "mock-v8",
	                           .init_ext = mock_js_init,
	                           .destroy_ext = mock_js_destroy,
	                           .on_alarm = mock_js_alarm,
	                           .on_before_request = mock_js_req,
	                           .backend_ud = &js_st};
	storage_event_log slog;
	memset(&slog, 0, sizeof(slog));
	slog.reg = reg;

	hw_ext_registry_set_js_backend(reg, &js_be);
	hw_ext_registry_set_webrequest_hook(reg, test_wr_hook, NULL);
	hw_ext_registry_set_alarm_cb(reg, on_alarm_fired, NULL);
	hw_ext_storage_set_on_changed_cb(reg, on_storage_changed, &slog);

	// 1. Install extension & check deterministic Chrome ID format [a-p]{32}
	char ext_id[HW_EXT_ID_LEN + 1] = {0};
	char err[256] = {0};
	CHECK_EQ(hw_ext_install_dir(reg, dir, NULL, ext_id, err, sizeof(err)), 0);
	CHECK_EQ(strlen(ext_id), 32);
	for (size_t i = 0; i < 32; i++) {
		CHECK(ext_id[i] >= 'a' && ext_id[i] <= 'p', "bad id char %c", ext_id[i]);
	}
	CHECK_EQ(js_st.init_calls, 1);
	CHECK_EQ(js_st.reentrant_init_ok, 1);

	hw_ext_info info;
	CHECK_EQ(hw_ext_get_info(reg, ext_id, &info), 0);
	CHECK_STR(info.name, "MockFilter");
	CHECK_STR(info.version, "1.2.3");
	CHECK_EQ(info.manifest_version, HW_EXT_MV3);
	CHECK_EQ(info.has_service_worker, 1);
	CHECK_EQ(info.static_rule_count, 5);
	printf("ok install_and_id\n");

	// 2. Match patterns
	CHECK_EQ(hw_ext_url_match_pattern("<all_urls>", "https://example.org/foo"), 1);
	CHECK_EQ(hw_ext_url_match_pattern("*://*.school.edu/*", "https://math.school.edu/page"), 1);
	CHECK_EQ(hw_ext_url_match_pattern("*://*.school.edu/*", "https://school.edu/"), 1);
	CHECK_EQ(hw_ext_url_match_pattern("*://*.school.edu/*", "https://notschool.edu/"), 0);
	CHECK_EQ(hw_ext_url_match_pattern("*://example.org/*", "ftp://example.org/x"), 0);
	printf("ok match_patterns\n");

	// 3. Static DNR matching + precedence + exclusions + initiatorDomains + requestMethods
	hw_ext_match_result res;
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://blocked.example/path", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_BLOCK);
	CHECK_EQ(res.matched_rule_id, 1);

	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://blocked.example/path", HW_EXT_RES_SUB_FRAME, &res), 0);
	CHECK_EQ(res.action, HW_EXT_DNR_NONE);

	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://ok.blocked.example/", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_ALLOW);
	CHECK_EQ(res.matched_rule_id, 2);

	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://evil-42.test/play", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_BLOCK);
	CHECK_EQ(res.matched_rule_id, 3);

	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://play.games.school/", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_BLOCK);
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://edu.games.school/", HW_EXT_RES_MAIN_FRAME, &res), 0);

	// Rule 5: initiatorDomains + excludedInitiatorDomains + requestMethods
	CHECK_EQ(hw_ext_match_url_ex(reg, ext_id, "https://api.school.test/v1", "https://portal.school.edu/app", "POST",
	                             HW_EXT_RES_XMLHTTPREQUEST, &res),
	         1);
	CHECK_EQ(res.matched_rule_id, 5);
	CHECK_EQ(hw_ext_match_url_ex(reg, ext_id, "https://api.school.test/v1", "school.edu", "put",
	                             HW_EXT_RES_XMLHTTPREQUEST, &res),
	         1);
	CHECK_EQ(hw_ext_match_url_ex(reg, ext_id, "https://api.school.test/v1", "https://admin.school.edu/", "POST",
	                             HW_EXT_RES_XMLHTTPREQUEST, &res),
	         0);
	CHECK_EQ(hw_ext_match_url_ex(reg, ext_id, "https://api.school.test/v1", "https://portal.school.edu/", "GET",
	                             HW_EXT_RES_XMLHTTPREQUEST, &res),
	         0);
	CHECK_EQ(
	    hw_ext_match_url_ex(reg, ext_id, "https://api.school.test/v1", NULL, "POST", HW_EXT_RES_XMLHTTPREQUEST, &res),
	    0);
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://api.school.test/v1", HW_EXT_RES_XMLHTTPREQUEST, &res), 0);

	// webRequest & JS backend hooks
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://hook-block.example/", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_BLOCK);
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://hook-redir.example/", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_REDIRECT);
	CHECK_STR(res.redirect_url, "https://blocked.local/notice");
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://js-block.example/", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_BLOCK);
	CHECK_EQ(js_st.reentrant_req_ok, 1);
	printf("ok dnr_and_hooks\n");

	// 4. Dynamic rule add/precedence/remove
	hw_ext_dnr_rule dyn;
	memset(&dyn, 0, sizeof(dyn));
	dyn.id = 100;
	dyn.priority = 1;
	dyn.action = HW_EXT_DNR_ALLOW;
	snprintf(dyn.url_filter, sizeof(dyn.url_filter), "||blocked.example/allowed");
	CHECK_EQ(hw_ext_dnr_add_dynamic_rule(reg, ext_id, &dyn, err, sizeof(err)), 0);
	CHECK_EQ(hw_ext_dnr_rule_count(reg, ext_id), 6);
	CHECK_EQ(hw_ext_match_url(reg, ext_id, "https://blocked.example/allowed", HW_EXT_RES_MAIN_FRAME, &res), 1);
	CHECK_EQ(res.action, HW_EXT_DNR_ALLOW);
	CHECK_EQ(res.is_dynamic, 1);
	CHECK_EQ(res.is_session, 0);
	CHECK_EQ(hw_ext_dnr_add_dynamic_rule(reg, ext_id, &dyn, err, sizeof(err)), -1);
	CHECK_EQ(hw_ext_dnr_remove_dynamic_rule(reg, ext_id, 100), 0);
	CHECK_EQ(hw_ext_dnr_rule_count(reg, ext_id), 5);
	printf("ok dynamic_rules\n");

	// 5. match_all
	hw_ext_match_result all[4];
	CHECK_EQ(hw_ext_match_all(reg, "https://blocked.example/", HW_EXT_RES_MAIN_FRAME, all, 4), 1);
	CHECK_EQ(all[0].action, HW_EXT_DNR_BLOCK);
	printf("ok match_all\n");

	// 6. Safe resource read + traversal block
	uint8_t *buf = NULL;
	size_t blen = 0;
	CHECK_EQ(hw_ext_read_resource(reg, ext_id, "policy.txt", &buf, &blen), 0);
	CHECK_STR((const char *)buf, "hello-ext");
	free(buf);
	CHECK_EQ(hw_ext_read_resource(reg, ext_id, "../etc/passwd", &buf, &blen), -1);
	CHECK_EQ(hw_ext_read_resource(reg, ext_id, "/etc/passwd", &buf, &blen), -1);
	printf("ok resource_sandbox\n");

	// 7. Storage + onChanged callback (without holding lock)
	// Reset count after mock_js_init / mock_js_req session storage writes above.
	slog.count = 0;
	char sval[128] = {0};
	CHECK_EQ(hw_ext_storage_set(reg, ext_id, HW_EXT_STORAGE_MANAGED, "tenant", "\"x\""), -1);
	CHECK_EQ(hw_ext_storage_seed_managed(reg, ext_id, "tenant", "\"district-a\""), 0);
	CHECK_EQ(slog.count, 1);
	CHECK_EQ(slog.last_area, HW_EXT_STORAGE_MANAGED);
	CHECK_EQ(slog.last_old_is_null, 1);
	CHECK_STR(slog.last_new, "\"district-a\"");
	CHECK_EQ(slog.read_rc, 1);
	CHECK_STR(slog.read_inside_cb, "\"district-a\"");
	CHECK_EQ(hw_ext_storage_get(reg, ext_id, HW_EXT_STORAGE_MANAGED, "tenant", sval, sizeof(sval)), 1);
	CHECK_STR(sval, "\"district-a\"");
	CHECK_EQ(hw_ext_storage_remove(reg, ext_id, HW_EXT_STORAGE_MANAGED, "tenant"), -1);
	CHECK_EQ(hw_ext_storage_clear(reg, ext_id, HW_EXT_STORAGE_MANAGED), -1);

	CHECK_EQ(hw_ext_storage_set(reg, ext_id, HW_EXT_STORAGE_LOCAL, "mode", "\"strict\""), 0);
	CHECK_EQ(slog.count, 2);
	CHECK_EQ(hw_ext_storage_set(reg, ext_id, HW_EXT_STORAGE_LOCAL, "mode", "\"strict\""), 0);
	CHECK_EQ(slog.count, 2); // unchanged value does not re-fire
	CHECK_EQ(hw_ext_storage_set(reg, ext_id, HW_EXT_STORAGE_LOCAL, "mode", "\"lenient\""), 0);
	CHECK_EQ(slog.count, 3);
	CHECK_EQ(slog.last_old_is_null, 0);
	CHECK_STR(slog.last_old, "\"strict\"");
	CHECK_STR(slog.last_new, "\"lenient\"");
	CHECK_EQ(hw_ext_storage_remove(reg, ext_id, HW_EXT_STORAGE_LOCAL, "mode"), 0);
	CHECK_EQ(slog.count, 4);
	CHECK_EQ(slog.last_new_is_null, 1);
	CHECK_STR(slog.last_old, "\"lenient\"");
	CHECK_EQ(hw_ext_storage_remove(reg, ext_id, HW_EXT_STORAGE_LOCAL, "missing"), 0);
	CHECK_EQ(slog.count, 4);
	CHECK_EQ(hw_ext_storage_set(reg, ext_id, HW_EXT_STORAGE_LOCAL, "k1", "1"), 0);
	CHECK_EQ(hw_ext_storage_set(reg, ext_id, HW_EXT_STORAGE_LOCAL, "k2", "2"), 0);
	CHECK_EQ(hw_ext_storage_clear(reg, ext_id, HW_EXT_STORAGE_LOCAL), 0);
	CHECK_EQ(slog.count, 8);
	CHECK_EQ(slog.last_new_is_null, 1);
	CHECK_EQ(hw_ext_storage_get(reg, ext_id, HW_EXT_STORAGE_LOCAL, "k1", sval, sizeof(sval)), 0);
	printf("ok storage_and_onchanged\n");

	// 8. Virtual alarms (periodic + one-shot)
	CHECK_EQ(hw_ext_alarms_create(reg, ext_id, "sync", 0.0, 10.0), 0);
	CHECK_EQ(hw_ext_alarms_advance_ms(reg, ext_id, 5 * 60000ULL), 0);
	CHECK_EQ(hw_ext_alarms_advance_ms(reg, ext_id, 20 * 60000ULL), 2);
	CHECK_EQ(g_alarm_fires, 2);
	CHECK_STR(g_last_alarm, "sync");
	CHECK_EQ(js_st.alarm_calls, 2);
	CHECK_EQ(hw_ext_alarms_clear(reg, ext_id, "sync"), 1);
	CHECK_EQ(hw_ext_alarms_advance_ms(reg, ext_id, 30 * 60000ULL), 0);
	printf("ok alarms\n");

	// 9. Uninstall & cleanup
	CHECK_EQ(hw_ext_uninstall(reg, ext_id), 0);
	CHECK_EQ(js_st.destroy_calls, 1);
	CHECK_EQ(hw_ext_list(reg, NULL, 0), 0);
	hw_ext_registry_free(reg);

	// 10. New feature suites
	RUN(test_fast_domain_vs_regex);
	RUN(test_dnr_manifest_key_spellings);
	RUN(test_manifest_key_derives_chrome_id);
	RUN(test_mv2_app_and_page_scripts);
	RUN(test_staged_bundles_id_and_permissions);
	test_session_rules_and_limit(dir);
	printf("ok session_rules_and_limit\n");
	test_global_registry_and_rwlock(dir);
	printf("ok global_registry_and_rwlock\n");
	test_runtime_ctrl_ext_endpoints(dir);
	printf("ok runtime_ctrl_ext_endpoints\n");

	unlink(manifest_path);
	unlink(rules_path);
	unlink(asset_path);
	rmdir(dir);

	printf("ALL %d CHECKS PASSED\n", g_checks);
	return 0;
}
