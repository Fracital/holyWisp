/*
 * tests/test_nginx_conf.c - unit tests for OpenResty/Nginx config parser, first-class holyWisp
 * directives, server_name and location priority, upstream LB + failover, keepalive pool, and
 * HTTP/1.1 upstream request serialization.
 */
#include "holywisp/hw.h"
#include "holywisp/ws.h"

#include "server/nginx_conf.h"
#include "server/site.h"
#include "server/upstream.h"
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

static void test_full_openresty_parse_and_lua_hooks(void) {
	const char *conf = "worker_processes auto;\n"
	                   "events { worker_connections 4096; }\n"
	                   "redis_ssl {\n"
	                   "    url \"redis://127.0.0.1:6379/0\";\n"
	                   "    key_prefix \"ssl:\";\n"
	                   "    pubsub \"ssl:updates\";\n"
	                   "    acme on;\n"
	                   "}\n"
	                   "http {\n"
	                   "    client_max_body_size 32m;\n"
	                   "    limit_req_zone $binary_remote_addr zone=api_limit:10m rate=100r/s;\n"
	                   "    map $http_upgrade $connection_upgrade {\n"
	                   "        default close;\n"
	                   "        ~*websocket upgrade;\n"
	                   "        \"\" close;\n"
	                   "    }\n"
	                   "    upstream app_pool {\n"
	                   "        least_conn;\n"
	                   "        keepalive 64;\n"
	                   "        server 127.0.0.1:9001 weight=3 max_fails=2 fail_timeout=15s;\n"
	                   "        server 127.0.0.1:9002 weight=1 max_fails=2 fail_timeout=15s;\n"
	                   "        server 127.0.0.1:9099 backup;\n"
	                   "    }\n"
	                   "    upstream sticky_pool {\n"
	                   "        ip_hash;\n"
	                   "        server 10.0.0.1:8080;\n"
	                   "        server 10.0.0.2:8080;\n"
	                   "    }\n"
	                   "    server {\n"
	                   "        listen 443 ssl http2 quic reuseport default_server;\n"
	                   "        server_name fracit.al *.fracit.al;\n"
	                   "        root /var/www/fracital;\n"
	                   "        error_page 404 /custom_404.html;\n"
	                   "        add_header Strict-Transport-Security \"max-age=31536000\" always;\n"
	                   "        add_header X-Custom-Edge \"holyWisp\";\n"
	                   "        rewrite ^/old/(.*)$ /new/$1 permanent;\n"
	                   "        ssl_certificate_by_lua_block {\n"
	                   "            -- auto-ssl dynamic cert lookup with nested braces\n"
	                   "            local opts = { domain = ngx.var.host }\n"
	                   "            auto_ssl:ssl_certificate(opts)\n"
	                   "        }\n"
	                   "        access_by_lua_block {\n"
	                   "            -- byod + limit.req check\n"
	                   "            local lim = require('resty.limit.req')\n"
	                   "            if ngx.var.host == 'byod.example' then return end\n"
	                   "        }\n"
	                   "        location = /healthz {\n"
	                   "            return 200 \"ok\";\n"
	                   "        }\n"
	                   "        location ^~ /api/ {\n"
	                   "            limit_req zone=api_limit burst=20 nodelay;\n"
	                   "            proxy_pass http://app_pool;\n"
	                   "            proxy_http_version 1.1;\n"
	                   "            proxy_buffering off;\n"
	                   "            proxy_set_header Host $host;\n"
	                   "            proxy_set_header X-Real-IP $remote_addr;\n"
	                   "            proxy_set_header Upgrade $http_upgrade;\n"
	                   "            proxy_set_header Connection $connection_upgrade;\n"
	                   "        }\n"
	                   "        location /lua {\n"
	                   "            content_by_lua_block {\n"
	                   "                ngx.say(\"hello {world}\")\n"
	                   "            }\n"
	                   "        }\n"
	                   "    }\n"
	                   "}\n";

	char err[256] = {0};
	hw_nginx_config *cfg = hw_nginx_config_parse_str(conf, "openresty.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "parse failed: %s", err);

	// Redis SSL
	CHECK_EQ(cfg->redis_ssl.enabled, 1);
	CHECK_STR(cfg->redis_ssl.url, "redis://127.0.0.1:6379/0");
	CHECK_STR(cfg->redis_ssl.key_prefix, "ssl:");
	CHECK_STR(cfg->redis_ssl.pubsub, "ssl:updates");
	CHECK_EQ(cfg->redis_ssl.acme, 1);

	// HTTP-level client_max_body_size, limit_req_zone, map
	CHECK_EQ(cfg->has_client_max_body_size, 1);
	CHECK_EQ(cfg->client_max_body_size, 32ULL * 1024ULL * 1024ULL);
	CHECK_EQ(cfg->limit_zone_count, 1);
	CHECK_STR(cfg->limit_zones[0].name, "api_limit");
	CHECK_EQ(cfg->limit_zones[0].size_bytes, 10ULL * 1024ULL * 1024ULL);
	CHECK(cfg->limit_zones[0].rate_per_sec > 99.9 && cfg->limit_zones[0].rate_per_sec < 100.1, "rate=100r/s");

	CHECK_EQ(cfg->map_count, 1);
	CHECK_STR(hw_nginx_map_eval(&cfg->maps[0], "WebSocket"), "upgrade");
	CHECK_STR(hw_nginx_map_eval(&cfg->maps[0], "other"), "close");

	// Upstreams compiled into hw_upstream_table
	CHECK(cfg->upstreams != NULL, "upstreams table compiled");
	CHECK_EQ(cfg->upstreams->count, 2);
	const hw_upstream_pool *ap = hw_upstream_table_find_const(cfg->upstreams, "app_pool");
	CHECK(ap != NULL, "found app_pool");
	CHECK_EQ(ap->lb_mode, HW_LB_LEAST_CONN);
	CHECK_EQ(ap->keepalive_max, 64);
	CHECK_EQ(ap->backend_count, 3);
	CHECK_STR(ap->backends[0].host, "127.0.0.1");
	CHECK_EQ(ap->backends[0].port, 9001);
	CHECK_EQ(ap->backends[0].weight, 3);
	CHECK_EQ(ap->backends[0].max_fails, 2);
	CHECK_EQ(ap->backends[0].fail_timeout_s, 15);
	CHECK_EQ(ap->backends[0].backup, 0);
	CHECK_EQ(ap->backends[0].resolved, 1);
	CHECK_EQ(ap->backends[2].backup, 1);

	const hw_upstream_pool *sp = hw_upstream_table_find_const(cfg->upstreams, "sticky_pool");
	CHECK(sp != NULL, "found sticky_pool");
	CHECK_EQ(sp->lb_mode, HW_LB_IP_HASH);

	// Server + Lua hook flags
	CHECK_EQ(cfg->server_count, 1);
	const hw_nginx_server *srv = &cfg->servers[0];
	CHECK_EQ(srv->listen_count, 1);
	CHECK_EQ(srv->listens[0].port, 443);
	CHECK_EQ(srv->listens[0].ssl, 1);
	CHECK_EQ(srv->listens[0].http2, 1);
	CHECK_EQ(srv->listens[0].quic, 1);
	CHECK_EQ(srv->listens[0].reuseport, 1);
	CHECK_EQ(srv->listens[0].default_server, 1);
	CHECK_EQ(srv->rewrite_count, 1);
	CHECK_EQ(srv->rewrites[0].flag, HW_REWRITE_PERMANENT);

	CHECK_EQ(cfg->lua_hook_count, 3);
	CHECK((cfg->lua_hook_mask & HW_LUA_HOOK_AUTO_SSL) != 0, "auto-ssl hook detected");
	CHECK((cfg->lua_hook_mask & HW_LUA_HOOK_BYOD) != 0, "byod hook detected");
	CHECK((cfg->lua_hook_mask & HW_LUA_HOOK_RATE_LIMIT) != 0, "rate-limit hook detected");
	CHECK((cfg->lua_hook_mask & HW_LUA_HOOK_CONTENT) != 0, "content_by_lua hook detected");

	// Compiled hw_site_table compatibility
	CHECK(cfg->sites != NULL, "sites table compiled");
	CHECK_EQ(cfg->sites->count, 1);
	const hw_site *site = hw_site_match_host(cfg->sites, "app.fracit.al:443");
	CHECK(site != NULL, "hw_site_match_host matched wildcard");
	CHECK_STR(site->root, "/var/www/fracital");
	CHECK_STR(site->error_404, "custom_404.html");
	CHECK_STR(site->hsts, "max-age=31536000");

	const hw_site_route *rt_health = hw_site_match_route(site, "/healthz");
	CHECK(rt_health != NULL, "matched /healthz");
	CHECK_EQ(rt_health->action, HW_ACTION_STATUS);
	CHECK_EQ(rt_health->status_code, 200);

	const hw_site_route *rt_api = hw_site_match_route(site, "/api/v1/users");
	CHECK(rt_api != NULL, "matched /api/v1/users");
	CHECK_EQ(rt_api->action, HW_ACTION_PROXY);
	CHECK_STR(rt_api->target, "app_pool");

	hw_nginx_config_free(cfg);
}

static void test_first_class_holywisp_directives_and_dump(void) {
	const char *conf = "server {\n"
	                   "    listen 443 ssl http2 quic;\n"
	                   "    server_name play.holyunb.locker;\n"
	                   "    coop_coep on;\n"
	                   "    safari_compat on;\n"
	                   "    site /srv/fracital {\n"
	                   "        preset astro;\n"
	                   "        prebake {\n"
	                   "            astro on;\n"
	                   "            lightningcss on;\n"
	                   "            estrogen \"dist/style.css\";\n"
	                   "            precompress zstd br gzip;\n"
	                   "        }\n"
	                   "        safari_compat on;\n"
	                   "    }\n"
	                   "    wisp /wisp/ {\n"
	                   "        protocols ws wt;\n"
	                   "        webrtc_fallback on;\n"
	                   "        x_real_ip on;\n"
	                   "        egress public-only;\n"
	                   "        transparent_http on;\n"
	                   "        domains \"*.example.com\";\n"
	                   "        bandwidth_per_ip 10m;\n"
	                   "        krunk_udp 127.0.0.1:40000-40100;\n"
	                   "        flood { rate 50; burst 100; }\n"
	                   "        reputation { ban_s 300; }\n"
	                   "    }\n"
	                   "    bare_server /bare/ http://127.0.0.1:8081;\n"
	                   "    scramjet_assets /scram/ /srv/assets/scramjet;\n"
	                   "    epoxy_assets /epoxy/ /srv/assets/epoxy;\n"
	                   "}\n";

	char err[256] = {0};
	hw_nginx_config *cfg = hw_nginx_config_parse_str(conf, "holywisp.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "parse failed: %s", err);
	CHECK_EQ(cfg->server_count, 1);

	const hw_nginx_server *srv = &cfg->servers[0];
	CHECK_EQ(srv->coop_coep, 1);
	CHECK_EQ(srv->safari_compat, 1);
	CHECK_EQ(srv->site_spec.configured, 1);
	CHECK_STR(srv->site_spec.preset, "astro");
	CHECK_EQ(srv->site_spec.prebake_astro, 1);
	CHECK_EQ(srv->site_spec.prebake_lightningcss, 1);
	CHECK_STR(srv->site_spec.prebake_estrogen, "dist/style.css");
	CHECK_STR(srv->site_spec.prebake_precompress, "zstd br gzip");

	CHECK_EQ(srv->wisp_count, 1);
	CHECK_STR(srv->wisps[0].path, "/wisp/");
	CHECK_STR(srv->wisps[0].protocols, "ws wt");
	CHECK_EQ(srv->wisps[0].webrtc_fallback, 1);
	CHECK_EQ(srv->wisps[0].x_real_ip, 1);
	CHECK_EQ(srv->wisps[0].transparent_http, 1);
	CHECK_EQ(srv->wisps[0].bandwidth_per_ip, 10ULL * 1024ULL * 1024ULL);
	CHECK_STR(srv->wisps[0].krunk_udp, "127.0.0.1:40000-40100");

	const hw_site *site = hw_site_match_host(cfg->sites, "play.holyunb.locker");
	CHECK(site != NULL, "matched site");
	CHECK_EQ(site->mode, HW_SITE_ASTRO);
	CHECK_STR(site->coop, "same-origin");
	CHECK_STR(site->coep, "require-corp");
	CHECK_EQ(site->prebake_lightningcss, 1);
	CHECK_EQ(site->prebake_estrogen, 1);

	const hw_site_route *rw = hw_site_match_route(site, "/wisp/");
	CHECK(rw != NULL && rw->action == HW_ACTION_WISP, "wisp route compiled");
	const hw_site_route *rb = hw_site_match_route(site, "/bare/v3/");
	CHECK(rb != NULL && rb->action == HW_ACTION_PROXY, "bare_server route compiled");
	const hw_site_route *rs = hw_site_match_route(site, "/scram/bundle.js");
	CHECK(rs != NULL && rs->action == HW_ACTION_STATIC, "scramjet_assets route compiled");
	CHECK_STR(rs->target, "/srv/assets/scramjet");
	const hw_site_route *re = hw_site_match_route(site, "/epoxy/index.mjs");
	CHECK(re != NULL && re->action == HW_ACTION_STATIC, "epoxy_assets route compiled");
	CHECK_STR(re->target, "/srv/assets/epoxy");

	// Verify hw_nginx_dump writes valid merged output
	char dump_buf[4096];
	FILE *mf = tmpfile();
	CHECK(mf != NULL, "tmpfile");
	hw_nginx_dump(cfg, mf);
	CHECK(fseek(mf, 0, SEEK_SET) == 0, "fseek");
	size_t dn = fread(dump_buf, 1, sizeof(dump_buf) - 1, mf);
	dump_buf[dn] = '\0';
	fclose(mf);
	CHECK(strstr(dump_buf, "play.holyunb.locker") != NULL, "dump contains server_name");
	CHECK(strstr(dump_buf, "coop_coep on;") != NULL, "dump contains coop_coep");
	CHECK(strstr(dump_buf, "native wisp mount") != NULL, "dump contains wisp mount");

	hw_nginx_config_free(cfg);
}

static void test_includes_and_depth_limit(void) {
	char tmpdir[128];
	snprintf(tmpdir, sizeof(tmpdir), "/tmp/holywisp_nginx_inc_%d", (int)getpid());
	mk_dir(tmpdir);
	char sub[200];
	snprintf(sub, sizeof(sub), "%s/conf.d", tmpdir);
	mk_dir(sub);

	char main_conf[256], inc_a[256], inc_b[256], loop_a[256];
	snprintf(main_conf, sizeof(main_conf), "%s/nginx.conf", tmpdir);
	snprintf(inc_a, sizeof(inc_a), "%s/01-up.conf", sub);
	snprintf(inc_b, sizeof(inc_b), "%s/02-srv.conf", sub);
	snprintf(loop_a, sizeof(loop_a), "%s/loop.conf", tmpdir);

	write_file_str(inc_a, "upstream inc_pool { server 127.0.0.1:7001; }\n");
	write_file_str(inc_b, "server { listen 80; server_name inc.test; location / { proxy_pass http://inc_pool; } }\n");
	write_file_str(main_conf, "http {\n    include conf.d/*.conf;\n}\n");

	char err[256] = {0};
	hw_nginx_config *cfg = hw_nginx_config_load_file(main_conf, err, sizeof(err));
	CHECK(cfg != NULL, "include glob load failed: %s", err);
	CHECK_EQ(cfg->server_count, 1);
	CHECK(hw_upstream_table_find_const(cfg->upstreams, "inc_pool") != NULL, "included upstream found");
	CHECK(hw_nginx_match_server(cfg, "inc.test", 80) != NULL, "included server found");
	hw_nginx_config_free(cfg);

	// Recursive self-include must fail cleanly at depth > 8
	write_file_str(loop_a, "include loop.conf;\n");
	err[0] = '\0';
	cfg = hw_nginx_config_load_file(loop_a, err, sizeof(err));
	CHECK(cfg == NULL, "recursive include must fail");
	CHECK(strstr(err, "include depth") != NULL, "error mentions include depth: %s", err);

	unlink(inc_a);
	unlink(inc_b);
	unlink(main_conf);
	unlink(loop_a);
	rmdir(sub);
	rmdir(tmpdir);
}

static void test_server_name_priority(void) {
	const char *conf = "http {\n"
	                   "    server { listen 80 default_server; server_name _; root /srv/default; }\n"
	                   "    server { listen 80; server_name ~^api-[0-9]+\\.example\\.com$; root /srv/regex; }\n"
	                   "    server { listen 80; server_name *.example.com; root /srv/wild_short; }\n"
	                   "    server { listen 80; server_name *.sub.example.com; root /srv/wild_long; }\n"
	                   "    server { listen 80; server_name exact.sub.example.com; root /srv/exact; }\n"
	                   "}\n";

	char err[256] = {0};
	hw_nginx_config *cfg = hw_nginx_config_parse_str(conf, "vhosts.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "parse failed: %s", err);

	const hw_nginx_server *s;
	s = hw_nginx_match_server(cfg, "exact.sub.example.com:80", 80);
	CHECK(s != NULL, "exact match");
	CHECK_STR(s->root, "/srv/exact");

	s = hw_nginx_match_server(cfg, "foo.sub.example.com", 80);
	CHECK(s != NULL, "longest wildcard match");
	CHECK_STR(s->root, "/srv/wild_long");

	s = hw_nginx_match_server(cfg, "bar.example.com", 80);
	CHECK(s != NULL, "shorter wildcard match");
	CHECK_STR(s->root, "/srv/wild_short");

	// Wildcard *.example.com beats regex for api-42.example.com in Nginx!
	s = hw_nginx_match_server(cfg, "api-42.example.com", 80);
	CHECK(s != NULL, "wildcard beats regex");
	CHECK_STR(s->root, "/srv/wild_short");

	// Unmatched host falls back to default_server
	s = hw_nginx_match_server(cfg, "unknown.invalid", 80);
	CHECK(s != NULL, "default_server fallback");
	CHECK_STR(s->root, "/srv/default");

	hw_nginx_config_free(cfg);

	// Verify regex wins when no exact or wildcard matches
	const char *conf2 = "http {\n"
	                    "    server { listen 80 default_server; server_name _; root /srv/default; }\n"
	                    "    server { listen 80; server_name ~^tenant-[0-9]+\\.app\\.io$; root /srv/regex; }\n"
	                    "}\n";
	cfg = hw_nginx_config_parse_str(conf2, "regex_vhost.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "parse failed: %s", err);
	s = hw_nginx_match_server(cfg, "tenant-99.app.io", 80);
	CHECK(s != NULL, "regex vhost match");
	CHECK_STR(s->root, "/srv/regex");
	hw_nginx_config_free(cfg);
}

static void test_location_priority(void) {
	const char *conf = "server {\n"
	                   "    listen 80;\n"
	                   "    server_name loc.test;\n"
	                   "    location / { return 200 \"root\"; }\n"
	                   "    location /images/ { return 200 \"prefix_images\"; }\n"
	                   "    location ^~ /static/ { return 200 \"stop_static\"; }\n"
	                   "    location = /static/logo.png { return 200 \"exact_logo\"; }\n"
	                   "    location ~ \\.php$ { return 200 \"regex_php\"; }\n"
	                   "    location ~* \\.(png|jpg)$ { return 200 \"regex_img\"; }\n"
	                   "}\n";

	char err[256] = {0};
	hw_nginx_config *cfg = hw_nginx_config_parse_str(conf, "loc.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "parse failed: %s", err);
	const hw_nginx_server *srv = &cfg->servers[0];

	const hw_nginx_location *loc;
	// 1. Exact (=) beats ^~ and ~*
	loc = hw_nginx_match_location(srv, "/static/logo.png?v=1");
	CHECK(loc != NULL, "exact logo");
	CHECK_STR(loc->return_body, "exact_logo");

	// 2. ^~ beats ~* regex
	loc = hw_nginx_match_location(srv, "/static/hero.PNG");
	CHECK(loc != NULL, "caret-tilde stops regex");
	CHECK_STR(loc->return_body, "stop_static");

	// 3. ~* regex beats plain prefix /images/
	loc = hw_nginx_match_location(srv, "/images/cat.JPG");
	CHECK(loc != NULL, "icase regex beats prefix");
	CHECK_STR(loc->return_body, "regex_img");

	// 4. Case-sensitive ~ regex matches .php, does not match .PHP
	loc = hw_nginx_match_location(srv, "/images/index.php");
	CHECK(loc != NULL, "cs regex matches .php");
	CHECK_STR(loc->return_body, "regex_php");

	loc = hw_nginx_match_location(srv, "/images/index.PHP");
	CHECK(loc != NULL, "cs regex skips .PHP -> longest prefix");
	CHECK_STR(loc->return_body, "prefix_images");

	// 5. Fallback to shortest prefix /
	loc = hw_nginx_match_location(srv, "/about");
	CHECK(loc != NULL, "root prefix fallback");
	CHECK_STR(loc->return_body, "root");

	hw_nginx_config_free(cfg);
}

static void test_upstream_lb_and_failover(void) {
	// 1. Weighted Round-Robin (weight 3 vs 1) + failover to backup
	hw_upstream_pool rr;
	hw_upstream_pool_init(&rr, "rr_pool");
	CHECK_EQ(hw_upstream_pool_add_backend(&rr, "127.0.0.1", 8001, 3, 2, 30, 0), 0);
	CHECK_EQ(hw_upstream_pool_add_backend(&rr, "127.0.0.1", 8002, 1, 1, 30, 0), 0);
	CHECK_EQ(hw_upstream_pool_add_backend(&rr, "127.0.0.1", 8099, 1, 1, 30, 1), 0);

	int c1 = 0, c2 = 0, cb = 0;
	for (int i = 0; i < 8; i++) {
		hw_upstream_backend *b = hw_upstream_pick(&rr, "203.0.113.5");
		CHECK(b != NULL, "rr pick");
		if (b->port == 8001) {
			c1++;
		} else if (b->port == 8002) {
			c2++;
		} else if (b->port == 8099) {
			cb++;
		}
	}
	CHECK_EQ(c1, 6);
	CHECK_EQ(c2, 2);
	CHECK_EQ(cb, 0);

	// Fail backend 8001 once (max_fails=2 -> still healthy)
	hw_upstream_mark_fail(&rr.backends[0]);
	CHECK_EQ(atomic_load(&rr.backends[0].healthy), 1);
	// Second failure marks 8001 unhealthy -> only 8002 picked
	hw_upstream_mark_fail(&rr.backends[0]);
	CHECK_EQ(atomic_load(&rr.backends[0].healthy), 0);
	for (int i = 0; i < 4; i++) {
		hw_upstream_backend *b = hw_upstream_pick(&rr, "203.0.113.5");
		CHECK(b != NULL && b->port == 8002, "failover to remaining primary");
	}
	// Fail backend 8002 -> automatic failover to backup 8099
	hw_upstream_mark_fail(&rr.backends[1]);
	hw_upstream_backend *bk = hw_upstream_pick(&rr, "203.0.113.5");
	CHECK(bk != NULL && bk->port == 8099, "failover to backup backend");

	// Fail backup -> no healthy backend available
	hw_upstream_mark_fail(&rr.backends[2]);
	CHECK(hw_upstream_pick(&rr, "203.0.113.5") == NULL, "all backends down returns NULL");

	// Recover primary 8001
	hw_upstream_mark_ok(&rr.backends[0]);
	hw_upstream_backend *rec = hw_upstream_pick(&rr, "203.0.113.5");
	CHECK(rec != NULL && rec->port == 8001, "recovered primary picked");

	// 2. Least-conn selection
	hw_upstream_pool lc;
	hw_upstream_pool_init(&lc, "lc_pool");
	lc.lb_mode = HW_LB_LEAST_CONN;
	CHECK_EQ(hw_upstream_pool_add_backend(&lc, "127.0.0.1", 9101, 1, 1, 10, 0), 0);
	CHECK_EQ(hw_upstream_pool_add_backend(&lc, "127.0.0.1", 9102, 1, 1, 10, 0), 0);
	hw_upstream_conn_acquire(&lc.backends[0]);
	hw_upstream_conn_acquire(&lc.backends[0]);
	hw_upstream_conn_acquire(&lc.backends[1]);
	hw_upstream_backend *picked_lc = hw_upstream_pick(&lc, "198.51.100.1");
	CHECK(picked_lc != NULL && picked_lc->port == 9102, "least_conn picks fewer active_conns");
	hw_upstream_conn_release(&lc.backends[0]);
	hw_upstream_conn_release(&lc.backends[0]);
	hw_upstream_conn_release(&lc.backends[1]);

	// 3. Consistent IP-hash selection + failover
	hw_upstream_pool ih;
	hw_upstream_pool_init(&ih, "ih_pool");
	ih.lb_mode = HW_LB_IP_HASH;
	CHECK_EQ(hw_upstream_pool_add_backend(&ih, "10.1.0.1", 8080, 1, 1, 30, 0), 0);
	CHECK_EQ(hw_upstream_pool_add_backend(&ih, "10.1.0.2", 8080, 1, 1, 30, 0), 0);
	CHECK_EQ(hw_upstream_pool_add_backend(&ih, "10.1.0.3", 8080, 1, 1, 30, 0), 0);

	hw_upstream_backend *first = hw_upstream_pick(&ih, "198.51.100.77");
	CHECK(first != NULL, "ip_hash first pick");
	for (int i = 0; i < 10; i++) {
		hw_upstream_backend *again = hw_upstream_pick(&ih, "198.51.100.77");
		CHECK(again == first, "ip_hash deterministic for same IP");
	}
	hw_upstream_mark_fail(first);
	hw_upstream_backend *failover = hw_upstream_pick(&ih, "198.51.100.77");
	CHECK(failover != NULL && failover != first, "ip_hash fails over to another healthy backend");
}

static void test_keepalive_fd_pool(void) {
	hw_up_keepalive_pool kp;
	hw_up_keepalive_init(&kp, 2, 60000);

	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(8080);
	inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);

	int pair1[2], pair2[2];
	CHECK_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair1), 0);
	CHECK_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair2), 0);

	CHECK_EQ(hw_up_keepalive_put(&kp, pair1[0], (const struct sockaddr *)&sa, sizeof(sa)), 0);
	CHECK_EQ(hw_up_keepalive_put(&kp, pair2[0], (const struct sockaddr *)&sa, sizeof(sa)), 0);

	// LIFO returns pair2[0] first while alive
	int got = hw_up_keepalive_get(&kp, (const struct sockaddr *)&sa, sizeof(sa));
	CHECK_EQ(got, pair2[0]);
	close(got);
	close(pair2[1]);

	// Closing peer end of pair1 makes pair1[0] readable (EOF). Backdate idle_since_ms past the
	// 100 ms fast-path window so get runs poll() and discards the dead socket.
	close(pair1[1]);
	kp.slots[0].idle_since_ms -= 200;
	got = hw_up_keepalive_get(&kp, (const struct sockaddr *)&sa, sizeof(sa));
	CHECK_EQ(got, -1);

	hw_up_keepalive_drain(&kp);
	CHECK_EQ(kp.count, 0);
}

static void test_upstream_format_request_x_real_ip_and_ws(void) {
	// Client tries to spoof X-Real-IP and X-Forwarded-For
	const char *raw_req = "GET /api/chat HTTP/1.1\r\n"
	                      "Host: app.fracit.al\r\n"
	                      "X-Real-IP: 127.0.0.1\r\n"
	                      "X-Forwarded-For: 10.0.0.1, 127.0.0.1\r\n"
	                      "X-Forwarded-Proto: http\r\n"
	                      "User-Agent: TestClient/1.0\r\n"
	                      "Upgrade: websocket\r\n"
	                      "Connection: Upgrade\r\n"
	                      "Sec-WebSocket-Version: 13\r\n"
	                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	                      "\r\n";

	hw_http_request req;
	int parsed = hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req);
	CHECK(parsed > 0, "http request parsed");
	CHECK_EQ(req.is_websocket, 1);

	hw_proxy_header overrides[2];
	memset(overrides, 0, sizeof(overrides));
	snprintf(overrides[0].name, sizeof(overrides[0].name), "X-Real-IP");
	snprintf(overrides[0].value, sizeof(overrides[0].value), "$remote_addr");
	snprintf(overrides[1].name, sizeof(overrides[1].name), "X-Forwarded-For");
	snprintf(overrides[1].value, sizeof(overrides[1].value), "$proxy_add_x_forwarded_for");

	char out[4096];
	size_t n = hw_upstream_format_request(&req, NULL, "203.0.113.42", "https", overrides, 2, 1, out, sizeof(out));
	CHECK(n > 0, "formatted upstream request");

	// Spoofed IPs must be gone
	CHECK(strstr(out, "127.0.0.1") == NULL, "spoofed 127.0.0.1 stripped");
	CHECK(strstr(out, "10.0.0.1") == NULL, "spoofed 10.0.0.1 stripped");

	// Verified client IP and scheme must be stamped
	CHECK(strstr(out, "X-Real-IP: 203.0.113.42\r\n") != NULL, "verified X-Real-IP stamped");
	CHECK(strstr(out, "X-Forwarded-For: 203.0.113.42\r\n") != NULL, "verified X-Forwarded-For stamped");
	CHECK(strstr(out, "X-Forwarded-Proto: https\r\n") != NULL, "X-Forwarded-Proto stamped");

	// WebSocket Upgrade / Connection and Sec-WebSocket-Key preserved
	CHECK(strstr(out, "Upgrade: websocket\r\n") != NULL, "Upgrade header preserved");
	CHECK(strstr(out, "Connection: upgrade\r\n") != NULL, "Connection: upgrade emitted");
	CHECK(strstr(out, "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n") != NULL, "Sec-WebSocket-Key preserved");
	CHECK(strstr(out, "User-Agent: TestClient/1.0\r\n") != NULL, "User-Agent preserved");
}

static void test_krunk_7_vhosts_and_edge_headers(void) {
	char err[512];
	hw_nginx_config *cfg = hw_nginx_config_load_file("deploy/etc/holywisp/sites-available/krunk.io.conf", err,
	                                                 sizeof(err));
	CHECK(cfg != NULL, "krunk.io.conf parsed: %s", err);
	CHECK_EQ(cfg->server_count, 6);
	CHECK(cfg->upstreams != NULL && cfg->upstreams->count >= 4, "krunk upstreams loaded");

	// 1. krunk.io has COOP/COEP enabled
	const hw_nginx_server *s_root = hw_nginx_match_server(cfg, "krunk.io", 443);
	CHECK(s_root != NULL && s_root->coop_coep == 1, "krunk.io coop_coep on");
	// Port 443 modern defaults: ssl + http2 + quic + reuseport on automatically
	CHECK(s_root->listen_count == 1 && s_root->listens[0].ssl == 1 && s_root->listens[0].http2 == 1 &&
	          s_root->listens[0].quic == 1 && s_root->listens[0].reuseport == 1,
	      "krunk.io modern defaults on 443");

	// 2. coordinator.krunk.io + alias coordinator.krunker.party (no COOP/COEP for Discord OAuth)
	const hw_nginx_server *s_coord = hw_nginx_match_server(cfg, "coordinator.krunk.io", 443);
	CHECK(s_coord != NULL && s_coord == hw_nginx_match_server(cfg, "coordinator.krunker.party", 443),
	      "coordinator alias");
	CHECK_EQ(s_coord->coop_coep, 0);

	// 3. matchmaker.krunk.io + alias matchmaker.krunker.party
	const hw_nginx_server *s_mm = hw_nginx_match_server(cfg, "matchmaker.krunk.io", 443);
	CHECK(s_mm != NULL && s_mm == hw_nginx_match_server(cfg, "matchmaker.krunker.party", 443), "matchmaker alias");

	// 4. play.krunk.io has krunk_raw_udp /knet/ 127.0.0.1:21015-21064 + /wisp/, and ZERO legacy /rtc or /native routes
	const hw_nginx_server *s_play = hw_nginx_match_server(cfg, "play.krunk.io", 443);
	CHECK(s_play != NULL && s_play->wisp_count == 1, "play.krunk.io wisp mount");
	CHECK_EQ(s_play->krunk_raw_udp.enabled, 1);
	CHECK_STR(s_play->krunk_raw_udp.path, "/knet/");
	CHECK_STR(s_play->krunk_raw_udp.host, "127.0.0.1");
	CHECK_EQ(s_play->krunk_raw_udp.port_lo, 21015u);
	CHECK_EQ(s_play->krunk_raw_udp.port_hi, 21064u);
	CHECK(hw_nginx_match_location(s_play, "/rtc") == NULL, "legacy /rtc route retired");
	CHECK(hw_nginx_match_location(s_play, "/native") == NULL, "legacy /native route retired");

	// 5. assets.krunk.io is hosted on Cloudflare Pages (not edge)
	CHECK(hw_site_match_explicit_host(cfg->sites, "assets.krunk.io", 15) == NULL,
	      "assets.krunk.io not explicitly served by edge");

	// 6. dl.krunk.io (no COEP)
	const hw_nginx_server *s_dl = hw_nginx_match_server(cfg, "dl.krunk.io", 443);
	CHECK(s_dl != NULL && s_dl->coop_coep == 0, "dl.krunk.io matched");

	// 7. krunker.party 301 redirect
	const hw_nginx_server *s_party = hw_nginx_match_server(cfg, "krunker.party", 443);
	CHECK(s_party != NULL && s_party->has_return && s_party->return_code == 301, "krunker.party 301");

	// Verify env-expanded X-KN-Edge + X-KN-Edge-Token strip client spoofing and stamp real values
	setenv("KN_EDGE_NAME", "edge-us-east-1", 1);
	setenv("KN_EDGE_TOKEN", "super-secret-kn-token", 1);
	const char *raw_req = "GET /mm/seek-game HTTP/1.1\r\n"
	                      "Host: matchmaker.krunk.io\r\n"
	                      "X-KN-Edge: spoofed-edge\r\n"
	                      "X-KN-Edge-Token: spoofed-token\r\n"
	                      "X-Real-IP: 127.0.0.1\r\n"
	                      "\r\n";
	hw_http_request req;
	CHECK(hw_http_parse_request((const uint8_t *)raw_req, strlen(raw_req), &req) > 0, "parse kn req");
	const hw_nginx_location *mm_loc = hw_nginx_match_location(s_mm, "/mm/seek-game");
	CHECK(mm_loc != NULL, "mm location matched");

	char out[4096];
	size_t n = hw_upstream_format_request(&req, NULL, "198.51.100.77", "https", mm_loc->proxy_headers,
	                                      mm_loc->proxy_header_count, 1, out, sizeof(out));
	CHECK(n > 0, "formatted kn request");
	CHECK(strstr(out, "spoofed-edge") == NULL, "spoofed X-KN-Edge stripped");
	CHECK(strstr(out, "spoofed-token") == NULL, "spoofed X-KN-Edge-Token stripped");
	CHECK(strstr(out, "X-KN-Edge: edge-us-east-1\r\n") != NULL, "real KN_EDGE_NAME stamped");
	CHECK(strstr(out, "X-KN-Edge-Token: super-secret-kn-token\r\n") != NULL, "real KN_EDGE_TOKEN stamped");
	CHECK(strstr(out, "X-Real-IP: 198.51.100.77\r\n") != NULL, "real X-Real-IP stamped");
	unsetenv("KN_EDGE_NAME");
	unsetenv("KN_EDGE_TOKEN");

	hw_nginx_config_free(cfg);
}

static void test_reviq_directive_and_ads_txt_route(void) {
	const char *conf = "server {\n"
	                   "    listen 443;\n"
	                   "    server_name fracit.al;\n"
	                   "    reviq on;\n"
	                   "    location / { return 200 \"ok\"; }\n"
	                   "}\n"
	                   "server {\n"
	                   "    listen 443;\n"
	                   "    server_name override.example;\n"
	                   "    reviq on;\n"
	                   "    location = /ads.txt { return 301 https://custom.example/ads.txt; }\n"
	                   "}\n";
	char err[256] = {0};
	hw_nginx_config *cfg = hw_nginx_config_parse_str(conf, "reviq.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "reviq parse failed: %s", err);
	CHECK(cfg->servers[0].reviq == 1, "reviq parsed on");

	const hw_site *s0 = hw_site_match_host(cfg->sites, "fracit.al");
	CHECK(s0 != NULL, "fracit.al site compiled");
	const hw_site_route *r_ads = hw_site_match_route(s0, "/ads.txt");
	CHECK(r_ads != NULL, "/ads.txt matched");
	CHECK_EQ(r_ads->match, HW_ROUTE_EXACT);
	CHECK_EQ(r_ads->action, HW_ACTION_REDIRECT);
	CHECK_EQ(r_ads->status_code, 302);
	CHECK_STR(r_ads->target, "https://rev.iq/$host/ads.txt");
	CHECK(s0->coep[0] == '\0', "reviq on does not inject COEP header");

	// Verify /ads.txt redirect expansion across fleet + BYOD + FQDN trailing dot + explicit :port.
	char loc[256];
	CHECK_EQ(hw_site_expand_redirect(r_ads->target, "fracit.al", "/ads.txt", "https", loc, sizeof(loc)), 0);
	CHECK_STR(loc, "https://rev.iq/fracit.al/ads.txt");
	CHECK_EQ(hw_site_expand_redirect(r_ads->target, "fracit.al.", "/ads.txt", "https", loc, sizeof(loc)), 0);
	CHECK_STR(loc, "https://rev.iq/fracit.al/ads.txt");
	CHECK_EQ(hw_site_expand_redirect(r_ads->target, "abstracteducation.loan", "/ads.txt", "https", loc, sizeof(loc)),
	         0);
	CHECK_STR(loc, "https://rev.iq/abstracteducation.loan/ads.txt");
	CHECK_EQ(hw_site_expand_redirect(r_ads->target, "holyunb.locker", "/ads.txt", "https", loc, sizeof(loc)), 0);
	CHECK_STR(loc, "https://rev.iq/holyunb.locker/ads.txt");
	CHECK_EQ(hw_site_expand_redirect(r_ads->target, "byod.example.org:443", "/ads.txt", "https", loc, sizeof(loc)), 0);
	CHECK_STR(loc, "https://rev.iq/byod.example.org/ads.txt");

	const hw_site *s1 = hw_site_match_host(cfg->sites, "override.example");
	CHECK(s1 != NULL, "override.example site compiled");
	const hw_site_route *r_ovr = hw_site_match_route(s1, "/ads.txt");
	CHECK(r_ovr != NULL && r_ovr->status_code == 301, "explicit /ads.txt preserved");
	CHECK_STR(r_ovr->target, "https://custom.example/ads.txt");

	char *dumped = NULL;
	size_t dlen = 0;
	FILE *mf = open_memstream(&dumped, &dlen);
	CHECK(mf != NULL, "open_memstream");
	hw_nginx_dump(cfg, mf);
	fclose(mf);
	CHECK(dumped != NULL && strstr(dumped, "reviq on;") != NULL, "dump contains reviq on;");
	free(dumped);

	hw_nginx_config_free(cfg);
}

static void test_oneline_site_and_framework_autodetect(void) {
	char tmp[128];
	snprintf(tmp, sizeof(tmp), "/tmp/hw_fw_auto_%d", (int)getpid());
	char d_next[256], d_astro[256], d_spa[256], sub[300];
	snprintf(d_next, sizeof(d_next), "%s/next", tmp);
	snprintf(d_astro, sizeof(d_astro), "%s/astro", tmp);
	snprintf(d_spa, sizeof(d_spa), "%s/spa", tmp);
	mkdir(tmp, 0755);
	mkdir(d_next, 0755);
	snprintf(sub, sizeof(sub), "%s/.next", d_next);
	mkdir(sub, 0755);
	snprintf(sub, sizeof(sub), "%s/.next/BUILD_ID", d_next);
	FILE *f = fopen(sub, "wb");
	if (f) {
		fputs("auto1", f);
		fclose(f);
	}
	mkdir(d_astro, 0755);
	snprintf(sub, sizeof(sub), "%s/_astro", d_astro);
	mkdir(sub, 0755);
	mkdir(d_spa, 0755);
	snprintf(sub, sizeof(sub), "%s/assets", d_spa);
	mkdir(sub, 0755);
	snprintf(sub, sizeof(sub), "%s/index.html", d_spa);
	f = fopen(sub, "wb");
	if (f) {
		fputs("<html></html>", f);
		fclose(f);
	}

	char conf[2048];
	snprintf(conf, sizeof(conf),
	         "http {\n"
	         "  server { listen 80; server_name next.test; site %s; }\n"
	         "  server { listen 80; server_name astro.test; site %s; }\n"
	         "  server { listen 80; server_name spa.test; root %s; }\n"
	         "}\n",
	         d_next, d_astro, d_spa);

	char err[256] = {0};
	hw_nginx_config *cfg = hw_nginx_config_parse_str(conf, "fw_auto.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "fw_auto.conf parsed: %s", err);
	CHECK(cfg->sites != NULL && cfg->sites->count == 3, "3 sites compiled");

	const hw_site *s_next = hw_site_match_host(cfg->sites, "next.test");
	CHECK(s_next != NULL && s_next->mode == HW_SITE_NEXTJS && s_next->nextjs != NULL,
	      "one-line site auto-detects Next.js");
	const hw_site *s_astro = hw_site_match_host(cfg->sites, "astro.test");
	CHECK(s_astro != NULL && s_astro->mode == HW_SITE_ASTRO, "one-line site auto-detects Astro");
	const hw_site *s_spa = hw_site_match_host(cfg->sites, "spa.test");
	CHECK(s_spa != NULL && s_spa->mode == HW_SITE_SPA, "plain root auto-detects Vite/SPA");

	hw_nginx_config_free(cfg);
	// Verify shipped 1-line GitHub repo site config (snootyrecords.conf).
	setenv("SNOOTY_WEBHOOK_SECRET", "test-ci-secret-123", 1);
	hw_nginx_config *scfg = hw_nginx_config_load_file("deploy/etc/holywisp/sites-available/snootyrecords.conf", err,
	                                                  sizeof(err));
	CHECK(scfg != NULL, "snootyrecords.conf parsed: %s", err);
	CHECK_EQ(scfg->server_count, 1);
	CHECK(scfg->sites != NULL && scfg->sites->count == 1, "snootyrecords site compiled");
	const hw_site *sn = hw_site_match_host(scfg->sites, "snootyrecords.fracit.al");
	CHECK(sn != NULL, "snootyrecords.fracit.al matched");
	CHECK_STR(sn->git_sync_url, "https://github.com/Fracital/snootyrecords");
	CHECK_STR(sn->git_sync_branch, "main");
	CHECK_STR(sn->git_sync_secret, "test-ci-secret-123");
	CHECK(sn->git_sync != NULL, "git_sync controller created");
	CHECK(scfg->sites->watcher != NULL, "real-time worktree watcher attached");
	hw_nginx_config_free(scfg);

	// Cleanup temp files
	snprintf(sub, sizeof(sub), "%s/.next/BUILD_ID", d_next);
	unlink(sub);
	snprintf(sub, sizeof(sub), "%s/.next", d_next);
	rmdir(sub);
	rmdir(d_next);
	snprintf(sub, sizeof(sub), "%s/_astro", d_astro);
	rmdir(sub);
	rmdir(d_astro);
	snprintf(sub, sizeof(sub), "%s/index.html", d_spa);
	unlink(sub);
	snprintf(sub, sizeof(sub), "%s/assets", d_spa);
	rmdir(sub);
	rmdir(d_spa);
	rmdir(tmp);
}

static void test_abstract_conf_topology_and_git_autobake_parse(void) {
	char err[512] = {0};
	hw_nginx_config *cfg = hw_nginx_config_load_file("deploy/etc/holywisp/sites-available/abstract.conf", err,
	                                                 sizeof(err));
	CHECK(cfg != NULL, "abstract.conf parsed cleanly: %s", err);
	CHECK_EQ(cfg->server_count, 1);
	CHECK(cfg->sites != NULL && cfg->sites->count == 1, "abstract site compiled");

	// All 4 canonical + wildcard server_name entries resolve to Abstract.
	const hw_nginx_server *srv = hw_nginx_match_server(cfg, "abstracteducation.loan", 443);
	CHECK(srv != NULL, "abstracteducation.loan matched");
	CHECK(hw_nginx_match_server(cfg, "sub.abstracteducation.loan", 443) == srv, "*.abstracteducation.loan matched");
	CHECK(hw_nginx_match_server(cfg, "abstract.fracit.al", 443) == srv, "abstract.fracit.al matched");
	CHECK(hw_nginx_match_server(cfg, "play.abstract.fracit.al", 443) == srv, "*.abstract.fracit.al matched");

	const hw_site *site = hw_site_match_host(cfg->sites, "abstracteducation.loan");
	CHECK(site != NULL, "hw_site_match_host abstracteducation.loan");
	CHECK(hw_site_match_host(cfg->sites, "abstract.fracit.al") == site, "hw_site_match_host abstract.fracit.al");

	// Global COEP must NOT be forced on / (would break Rev.IQ ads and cross-origin game iframes).
	CHECK_EQ(srv->coop_coep, 0);
	CHECK_STR(site->coep, "");
	CHECK_STR(site->coop, "");

	// Scramjet SW static files under /api/ must resolve to static site root, NOT abstract_api proxy.
	static const char *const sw_files[] = {"/api/worker.js", "/api/handler.js", "/api/inject.js"};
	for (size_t i = 0; i < sizeof(sw_files) / sizeof(sw_files[0]); i++) {
		const hw_site_route *rt_sw = hw_site_match_route(site, sw_files[i]);
		CHECK(rt_sw != NULL, "matched route for %s", sw_files[i]);
		CHECK_EQ(rt_sw->match, HW_ROUTE_EXACT);
		CHECK_EQ(rt_sw->action, HW_ACTION_STATIC);
		CHECK_STR(rt_sw->target, "");

		const hw_nginx_location *loc_sw = hw_nginx_match_location(srv, sw_files[i]);
		CHECK(loc_sw != NULL && loc_sw->match == HW_LOC_EXACT && loc_sw->proxy_pass[0] == '\0',
		      "nginx location %s is exact static", sw_files[i]);
	}

	// Dynamic companion API routes under /api/ still route to abstract_api.
	const hw_site_route *rt_ping = hw_site_match_route(site, "/api/ping");
	CHECK(rt_ping != NULL && rt_ping->action == HW_ACTION_PROXY, "/api/ping proxies");
	CHECK_STR(rt_ping->target, "abstract_api");

	const hw_site_route *rt_rooms = hw_site_match_route(site, "/api/chat/rooms");
	CHECK(rt_rooms != NULL && rt_rooms->action == HW_ACTION_PROXY, "/api/chat/rooms proxies");
	CHECK_STR(rt_rooms->target, "abstract_api");

	// Per-city Mullvad SOCKS5 Wisp & stream routes proxy to abstract_api with WebSocket upgrade headers.
	const hw_site_route *rt_mwisp = hw_site_match_route(site, "/mwisp/us-nyc");
	CHECK(rt_mwisp != NULL && rt_mwisp->action == HW_ACTION_PROXY, "/mwisp/ proxies");
	CHECK_STR(rt_mwisp->target, "abstract_api");

	const hw_site_route *rt_stream = hw_site_match_route(site, "/api/stream/se-mma");
	CHECK(rt_stream != NULL && rt_stream->action == HW_ACTION_PROXY, "/api/stream/ proxies");
	CHECK_STR(rt_stream->target, "abstract_api");

	// All 3 native Wisp endpoints (/wisp/, /api/ws/, /fairs/) are mounted as HW_ACTION_WISP.
	CHECK_EQ(srv->wisp_count, 3);
	static const char *const wisp_paths[] = {"/wisp/", "/api/ws/", "/fairs/"};
	for (size_t i = 0; i < sizeof(wisp_paths) / sizeof(wisp_paths[0]); i++) {
		const hw_site_route *rt_w = hw_site_match_route(site, wisp_paths[i]);
		CHECK(rt_w != NULL && rt_w->action == HW_ACTION_WISP, "wisp route mounted at %s", wisp_paths[i]);
		const hw_nginx_location *loc_w = hw_nginx_match_location(srv, wisp_paths[i]);
		CHECK(loc_w != NULL && loc_w->is_wisp == 1, "nginx wisp location at %s", wisp_paths[i]);
	}

	// /blox/ sets Document-Isolation-Policy: isolate-and-require-corp without global COEP.
	const hw_nginx_location *loc_blox = hw_nginx_match_location(srv, "/blox/blox.html");
	CHECK(loc_blox != NULL && loc_blox->match == HW_LOC_PREFIX_STOP, "/blox/ ^~ location matched");
	int found_dip = 0;
	for (int i = 0; i < loc_blox->add_header_count; i++) {
		if (strcasecmp(loc_blox->add_headers[i].name, "Document-Isolation-Policy") == 0 &&
		    strcmp(loc_blox->add_headers[i].value, "isolate-and-require-corp") == 0) {
			found_dip = 1;
		}
	}
	CHECK_EQ(found_dip, 1);

	const hw_site_route *rt_blox = hw_site_match_route(site, "/blox/blox.html");
	CHECK(rt_blox != NULL && rt_blox->action == HW_ACTION_STATIC, "/blox/blox.html served statically");

	hw_nginx_config_free(cfg);

	// Also verify 1-line and block `site <git-url> ... auto_bake=on build="..." env_file="..."` parsing.
	const char *git_conf = "http {\n"
	                       "  server {\n"
	                       "    listen 443;\n"
	                       "    server_name abstract-one.test;\n"
	                       "    site git@github.com:abstractsvg/abstract.git branch=main interval=45s auto_bake=on "
	                       "build=\"npm run build\" env_file=\"/etc/holywisp/abstract.env\";\n"
	                       "  }\n"
	                       "  server {\n"
	                       "    listen 443;\n"
	                       "    server_name abstract-block.test;\n"
	                       "    site https://github.com/abstractsvg/abstract branch=main {\n"
	                       "      preset vite-spa;\n"
	                       "      auto_bake on;\n"
	                       "      build \"npm run build\";\n"
	                       "    }\n"
	                       "  }\n"
	                       "}\n";
	err[0] = '\0';
	hw_nginx_config *gcfg = hw_nginx_config_parse_str(git_conf, "git_autobake.conf", NULL, err, sizeof(err));
	CHECK(gcfg != NULL, "git_autobake.conf parsed: %s", err);
	const hw_site *gs1 = hw_site_match_host(gcfg->sites, "abstract-one.test");
	CHECK(gs1 != NULL && gs1->git_sync != NULL, "1-line git auto_bake site compiled");
	CHECK_STR(gs1->git_sync_url, "git@github.com:abstractsvg/abstract.git");
	CHECK_STR(gs1->git_sync_branch, "main");
	CHECK_EQ(gs1->git_sync_poll_s, 45u);
	CHECK(strstr(gs1->root, "abstractsvg-abstract/current") != NULL, "auto_bake root points to .../current: %s",
	      gs1->root);

	const hw_site *gs2 = hw_site_match_host(gcfg->sites, "abstract-block.test");
	CHECK(gs2 != NULL && gs2->git_sync != NULL && gs2->mode == HW_SITE_SPA, "block git auto_bake site compiled");
	CHECK(strstr(gs2->root, "abstractsvg-abstract/current") != NULL, "block auto_bake root points to .../current: %s",
	      gs2->root);
	hw_nginx_config_free(gcfg);
}

static void test_server_name_many_hosts_and_check_only(void) {
	// 1. Single server_name line with 64 cloak domains (>1500 bytes, >32 args): zero truncation.
	char conf[8192];
	size_t off = (size_t)snprintf(conf, sizeof(conf), "http {\n  server {\n    listen 443 ssl;\n    server_name");
	for (int i = 0; i < 64; i++) {
		off += (size_t)snprintf(conf + off, sizeof(conf) - off, " cloak-domain-%02d.example.org", i);
	}
	snprintf(conf + off, sizeof(conf) - off,
	         ";\n"
	         "    ssl_certificate /tmp/fake-cert.pem;\n"
	         "    ssl_certificate_key /tmp/fake-key.pem;\n"
	         "    use wispbaby;\n"
	         "  }\n"
	         "}\n");

	char err[512] = "";
	hw_nginx_config *cfg = hw_nginx_config_parse_str_ex(conf, "cloaks-fracital.conf", NULL, 1, err, sizeof(err));
	CHECK(cfg != NULL, "64-domain server_name parsed cleanly: %s", err);
	CHECK_EQ(cfg->server_count, 1);
	CHECK_EQ(cfg->servers[0].name_count, 64);
	CHECK(cfg->sites != NULL && cfg->sites->count == 1, "site compiled");

	// First, middle, and last hostnames must all resolve via both nginx matcher and site matcher.
	const char *probes[] = {"cloak-domain-00.example.org", "cloak-domain-31.example.org",
	                        "cloak-domain-32.example.org", "cloak-domain-63.example.org"};
	for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
		CHECK(hw_nginx_match_server(cfg, probes[i], 443) == &cfg->servers[0], "nginx matched %s", probes[i]);
		CHECK(hw_site_match_host(cfg->sites, probes[i]) == &cfg->sites->sites[0], "site matched %s", probes[i]);
	}

	// check_only=1 must NOT invoke mod->init() (zero registered runtime apps, zero DB side effects).
	CHECK(cfg->sites->sites[0].apps == NULL || hw_app_registry_count(cfg->sites->sites[0].apps) == 0,
	      "check_only skipped app init()");

	// watched_paths must record ssl_certificate and ssl_certificate_key for SIGHUP change detection.
	int saw_cert = 0, saw_key = 0;
	for (int i = 0; i < cfg->watched_path_count; i++) {
		if (strcmp(cfg->watched_paths[i], "/tmp/fake-cert.pem") == 0) saw_cert = 1;
		if (strcmp(cfg->watched_paths[i], "/tmp/fake-key.pem") == 0) saw_key = 1;
	}
	CHECK_EQ(saw_cert, 1);
	CHECK_EQ(saw_key, 1);
	hw_nginx_config_free(cfg);

	// 2. Overlong hostname (>255 bytes) in server_name must fail loudly instead of silently truncating.
	char long_host[300];
	memset(long_host, 'a', 260);
	long_host[260] = '\0';
	snprintf(conf, sizeof(conf), "http { server { listen 80; server_name %s.org; } }\n", long_host);
	err[0] = '\0';
	hw_nginx_config *bad = hw_nginx_config_parse_str_ex(conf, "bad_sname.conf", NULL, 1, err, sizeof(err));
	CHECK(bad == NULL, "overlong server_name refused");
	CHECK(strstr(err, "exceeds maximum length") != NULL, "loud error message: %s", err);
}

static void test_location_add_headers_preserved(void) {
	const char *conf =
	    "http {\n"
	    "  server {\n"
	    "    listen 443;\n"
	    "    server_name pages.eli.gift;\n"
	    "    add_header Cross-Origin-Opener-Policy \"same-origin\" always;\n"
	    "    add_header Cross-Origin-Resource-Policy \"same-origin\" always;\n"
	    "    add_header Origin-Agent-Cluster \"?1\" always;\n"
	    "    location ^~ /vibedos/ {\n"
	    "      add_header Access-Control-Allow-Origin \"*\" always;\n"
	    "      add_header Access-Control-Allow-Headers \"Range, If-Range, If-None-Match, If-Modified-Since\" always;\n"
	    "      add_header Access-Control-Expose-Headers \"Content-Range, Content-Length, Accept-Ranges, ETag, Last-Modified\" always;\n"
	    "      add_header Cross-Origin-Resource-Policy \"cross-origin\" always;\n"
	    "      add_header Origin-Agent-Cluster \"?0\" always;\n"
	    "      add_header Cache-Control \"public, max-age=86400\" always;\n"
	    "    }\n"
	    "    location / {\n"
	    "      add_header Cache-Control \"no-cache\" always;\n"
	    "    }\n"
	    "  }\n"
	    "}\n";

	char err[512] = "";
	hw_nginx_config *cfg = hw_nginx_config_parse_str_ex(conf, "pages_cors.conf", NULL, 1, err, sizeof(err));
	CHECK(cfg != NULL, "pages_cors.conf parsed cleanly: %s", err);
	const hw_site *site = hw_site_match_host(cfg->sites, "pages.eli.gift");
	CHECK(site != NULL, "pages.eli.gift site compiled");

	const hw_site_route *rt_vibe = hw_site_match_route(site, "/vibedos/win98.vds.br");
	CHECK(rt_vibe != NULL, "matched /vibedos/ route");
	CHECK_STR(rt_vibe->cache_control, "public, max-age=86400");
	CHECK_EQ(rt_vibe->header_count, 5);
	CHECK_EQ(hw_site_route_has_header(rt_vibe, "Access-Control-Allow-Origin"), 1);
	CHECK_EQ(hw_site_route_has_header(rt_vibe, "Cross-Origin-Resource-Policy"), 1);

	char buf[2048] = "";
	size_t n = hw_site_format_headers_for_route(site, rt_vibe, "https://vibeos.fracit.al", 0, buf, sizeof(buf));
	CHECK(n > 0, "formatted headers non-empty");
	CHECK(strstr(buf, "Access-Control-Allow-Origin: *\r\n") != NULL, "route ACAO emitted: %s", buf);
	CHECK(strstr(buf, "Access-Control-Allow-Headers: Range, If-Range, If-None-Match, If-Modified-Since\r\n") != NULL,
	      "route ACAH emitted: %s", buf);
	CHECK(strstr(buf, "Access-Control-Expose-Headers: Content-Range, Content-Length, Accept-Ranges, ETag, Last-Modified\r\n") !=
	          NULL,
	      "route ACEH emitted: %s", buf);
	CHECK(strstr(buf, "Cross-Origin-Resource-Policy: cross-origin\r\n") != NULL, "route CORP emitted: %s", buf);
	CHECK(strstr(buf, "Cross-Origin-Resource-Policy: same-origin\r\n") == NULL, "server CORP overridden: %s", buf);
	CHECK(strstr(buf, "Cross-Origin-Opener-Policy: same-origin\r\n") != NULL, "unrelated server COOP kept: %s", buf);
	CHECK(strstr(buf, "Origin-Agent-Cluster: ?0\r\n") != NULL, "route custom header override emitted: %s", buf);
	CHECK(strstr(buf, "Origin-Agent-Cluster: ?1\r\n") == NULL, "server custom header overridden: %s", buf);

	const hw_site_route *rt_root = hw_site_match_route(site, "/index.html");
	CHECK(rt_root != NULL, "matched / route");
	CHECK_STR(rt_root->cache_control, "no-cache");
	CHECK_EQ(rt_root->header_count, 0);
	buf[0] = '\0';
	n = hw_site_format_headers_for_route(site, rt_root, "https://vibeos.fracit.al", 0, buf, sizeof(buf));
	CHECK(n > 0, "root headers non-empty");
	CHECK(strstr(buf, "Access-Control-Allow-Origin:") == NULL, "root does not inherit /vibedos/ ACAO: %s", buf);
	CHECK(strstr(buf, "Cross-Origin-Resource-Policy: same-origin\r\n") != NULL, "root keeps server CORP: %s", buf);

	hw_nginx_config_free(cfg);
}

static void test_js_tenant_isolation_directives(void) {
	const char *conf =
	    "http {\n"
	    "  server {\n"
	    "    listen 8080;\n"
	    "    server_name tenant.example.com;\n"
	    "    root /tmp;\n"
	    "    js_runtime /usr/local/lib/libhw_v8.so;\n"
	    "    js_pg_role tenant_role;\n"
	    "    js_pg_dsn postgres://tenant@terp.db/tenant;\n"
	    "    js_secrets_file /etc/holywisp/secrets/tenant.env;\n"
	    "    js_exec_timeout_ms 45000;\n"
	    "    js_ws_route /ws/desk;\n"
	    "    js_ws_route /api/live;\n"
	    "  }\n"
	    "}\n";
	char err[256] = "";
	hw_nginx_config *cfg = hw_nginx_config_parse_str_ex(conf, "tenant.conf", NULL, 1, err, sizeof(err));
	CHECK(cfg != NULL, "parsed tenant isolation conf: %s", err);
	CHECK_EQ(cfg->server_count, 1);
	const hw_nginx_server *s = &cfg->servers[0];
	CHECK_STR(s->js_runtime, "/usr/local/lib/libhw_v8.so");
	CHECK_STR(s->pg_role, "tenant_role");
	CHECK_STR(s->pg_dsn, "postgres://tenant@terp.db/tenant");
	CHECK_STR(s->secrets_file, "/etc/holywisp/secrets/tenant.env");
	CHECK_EQ(s->js_exec_timeout_ms, (uint32_t)45000);
	CHECK_EQ(s->js_ws_route_count, 2);
	CHECK_STR(s->js_ws_routes[0], "/ws/desk");
	CHECK_STR(s->js_ws_routes[1], "/api/live");
	hw_nginx_config_free(cfg);
}

int main(void) {
	RUN(test_full_openresty_parse_and_lua_hooks);
	RUN(test_first_class_holywisp_directives_and_dump);
	RUN(test_includes_and_depth_limit);
	RUN(test_server_name_priority);
	RUN(test_location_priority);
	RUN(test_upstream_lb_and_failover);
	RUN(test_keepalive_fd_pool);
	RUN(test_upstream_format_request_x_real_ip_and_ws);
	RUN(test_krunk_7_vhosts_and_edge_headers);
	RUN(test_reviq_directive_and_ads_txt_route);
	RUN(test_oneline_site_and_framework_autodetect);
	RUN(test_abstract_conf_topology_and_git_autobake_parse);
	RUN(test_server_name_many_hosts_and_check_only);
	RUN(test_location_add_headers_preserved);
	RUN(test_js_tenant_isolation_directives);
	return 0;
}
