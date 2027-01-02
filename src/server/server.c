/*
 * holywisp/server.h implementation: configuration defaults, the shared security machinery
 * (limiters, reputation, DNS cache, upstream proxy), listeners, worker threads, stats.
 *
 * Every worker has its own SO_REUSEPORT listener on the same port, so the kernel spreads incoming
 * connections across threads and no lock is involved in accepting; a worker that has more
 * connections than another then gives the one it just accepted to the one with the fewest (see
 * "Which worker gets a connection"). The limiters, the reputation
 * table and the DNS cache are process-wide and lock internally. One maintenance thread does the
 * periodic evictions, reputation decay and saves, and DNS cache expiry.
 */
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"
#include "holywisp/webtransport.h"
#include "holywisp/wisp.h"

#include "acme_client.h"
#include "app_registry.h"
#include "asset_cache.h"
#include "byod_router.h"
#include "config.h"
#include "dos_shield.h"
#include "edge_dispatch.h"
#include "internal.h"
#include "nextjs.h"
#include "nginx_conf.h"
#include "redis_cert.h"
#include "reviq.h"
#include "rproxy.h"
#include "runtime_ctrl.h"
#include "site.h"
#include "stream_sni.h"
#include "tls_edge_bridge.h"
#include "tls_tcp.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>

void hw_server_config_defaults(hw_server_config *cfg) {
	memset(cfg, 0, sizeof(*cfg));
	cfg->port = 6001;
	cfg->udp_warp_state_max_age_s = 60;
	cfg->workers = 0;
	cfg->worker_watchdog_s = 15;
	cfg->allow_tcp = 1;
	cfg->allow_udp = 1;
	cfg->enable_v2 = 1;
	cfg->stream_credit = 1;
	cfg->upload_credit = 1;
	cfg->transparent_timeout_ms = 30000;
	snprintf(cfg->transparent_ad_origin, sizeof(cfg->transparent_ad_origin), "https://fracit.al");
	cfg->parse_real_ip = 1;
	// One header by default, and the one every proxy rewrites. A header a proxy passes through
	// untouched (CF-Connecting-IP behind anything but Cloudflare) would let the client name itself.
	snprintf(cfg->trusted_headers[0], sizeof(cfg->trusted_headers[0]), "X-Forwarded-For");
	cfg->trusted_header_count = 1;
	cfg->connections_limit_per_ip = 200;
	cfg->connection_window_s = 10;
	cfg->buffer_remaining = 128;
	cfg->max_message_size = 1024 * 1024 + 5; // one max DATA payload plus its Wisp header
	cfg->ws_write_high_water = 8u * 1024 * 1024;
	cfg->stream_queue_max = 128u * 1024 * 1024;
	cfg->conn_queue_max = 256u * 1024 * 1024;
	// A client's queues are bounded per stream and per connection, and connections per IP only by
	// max-concurrent-connections-per-ip: 5000 connections of one address could each queue their
	// 256 MiB. No deployment queues gigabytes for one address, and these bound what one address
	// and every address together can make the server hold.
	cfg->server_queue_max = 4ull * 1024 * 1024 * 1024;
	cfg->server_queue_max_per_ip = 1ull * 1024 * 1024 * 1024;
	cfg->client_recv_buffer = 8u * 1024 * 1024;
	cfg->udp_recv_buffer = 1024u * 1024;
	cfg->udp_recv_buffer_per_conn = 8u * 1024 * 1024;
	cfg->udp_recv_buffer_total = 64u * 1024 * 1024;
	cfg->udp_recv_buffer_per_ip = 8u * 1024 * 1024;
	cfg->max_streams_per_conn = 2048;
	cfg->connect_timeout_ms = 15000;
	cfg->family_fallback_ms = 3000;
	cfg->handshake_timeout_ms = 10000;
	cfg->client_write_timeout_s = 120;
	cfg->resolver_threads = 4;
	cfg->dns_ttl_s = 120;
	cfg->dns_negative_ttl_s = 10;
	cfg->dns_order = HW_DNS_IPV4_FIRST;
	cfg->dns_timeout_ms = 3000;
	cfg->max_pending_lookups_per_ip = 128;
	cfg->tcp_nodelay = 1;
	cfg->tcp_quickack = 0;
	cfg->listen_backlog = 1024;
	snprintf(cfg->log_dir, sizeof(cfg->log_dir), "/var/log/holywisp");
	cfg->log_retention_days = 7;

	// Flood protection on by default, matching wispurr's shipped numbers.
	cfg->flood.enabled = 1;
	cfg->flood.max_connects_per_source_per_second = 500;
	cfg->flood.max_connects_per_dest_per_second = 100;
	cfg->flood.max_connects_per_dest_per_minute = 3000;
	cfg->flood.max_in_flight_syns = 4096;
	cfg->flood.max_in_flight_syns_per_ip = 512;
	cfg->flood.max_concurrent_connections = 50000;
	cfg->flood.max_concurrent_connections_per_ip = 5000;
	cfg->flood.max_handshakes_per_ip = 128;
	cfg->flood.syn_signature_enabled = 1;
	cfg->flood.syn_signature_window_ms = 2000;
	cfg->flood.syn_signature_min_samples = 128;
	cfg->flood.syn_signature_failed_ratio = 0.75;
	cfg->flood.ws_close_after_violations = 64;

	cfg->reputation_enabled = 1;
	hw_reputation_config_defaults(&cfg->reputation);

	static const char banner[] = "holyWisp: a Wisp server. Connect with a WebSocket client.\n";
	memcpy(cfg->non_ws_response, banner, sizeof(banner));
	cfg->serve_webclient = 1;
	cfg->log_level = HW_LOG_INFO;
	cfg->webtransport_idle_timeout_s = 30;
	cfg->webtransport_max_handshakes = 1024;
	cfg->webtransport_retry_threshold = 64;
	cfg->webtransport_lanes = 8;
	snprintf(cfg->vlan_prefix, sizeof(cfg->vlan_prefix), "10.66.0.0/16");
	cfg->vlan_room_members = 64;
	cfg->vlan_lobby_members = 1024;
	cfg->vlan_max_rooms = 4096;
	cfg->vlan_joins_per_ip_per_minute = 30;
	cfg->vlan_listeners = 16;
	cfg->vlan_services = 8;
	cfg->vlan_announces_per_minute = 60;
	cfg->vlan_accepts_per_listener = 256;
	cfg->vlan_broadcasts_per_second = 20;
	cfg->vlan_room_list = 256;
	cfg->vlan_room_idle_s = 1800;
}

int hw_server_config_add_user(hw_server_config *cfg, const char *user, const char *pass) {
	if (cfg->password_user_count >= HW_MAX_PASSWORD_USERS) {
		errno = ENOSPC;
		return -1;
	}
	hw_password_user *u = &cfg->password_users[cfg->password_user_count];
	size_t ulen = strlen(user);
	size_t plen = strlen(pass);
	// An empty password is not a password: it would let anyone who knows the name in.
	if (ulen == 0 || plen == 0 || ulen >= sizeof(u->user) || plen >= sizeof(u->pass)) {
		errno = EINVAL;
		return -1;
	}
	memcpy(u->user, user, ulen + 1);
	memcpy(u->pass, pass, plen + 1);
	cfg->password_user_count++;
	return 0;
}

static int split_host_opt_port(const char *s, size_t len, char *host_out, size_t host_cap, uint16_t *port_out) {
	*port_out = 0;
	if (!s || len == 0) return -1;
	// Bracketed IPv6: "[::1]:8080" or "[::1]"
	if (s[0] == '[') {
		const char *rb = memchr(s, ']', len);
		if (!rb || rb == s + 1) return -1;
		size_t hlen = (size_t)(rb - (s + 1));
		if (hlen >= host_cap) return -1;
		memcpy(host_out, s + 1, hlen);
		host_out[hlen] = '\0';
		size_t rem = len - (size_t)(rb - s) - 1;
		if (rem > 0) {
			if (rb[1] != ':' || rem < 2) return -1;
			unsigned long v = 0;
			for (size_t i = 2; i <= rem; i++) {
				char c = rb[i];
				if (c < '0' || c > '9') return -1;
				v = v * 10 + (unsigned long)(c - '0');
				if (v > 65535) return -1;
			}
			if (v == 0) return -1;
			*port_out = (uint16_t)v;
		}
		return 0;
	}
	// Count colons: if exactly 1, split host:port; if >1 (bare IPv6), no port.
	const char *colon = NULL;
	int colons = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] == ':') {
			colon = s + i;
			colons++;
		}
	}
	size_t hlen = len;
	if (colons == 1 && colon) {
		hlen = (size_t)(colon - s);
		size_t plen = len - hlen - 1;
		if (plen == 0) return -1;
		unsigned long v = 0;
		for (size_t i = 0; i < plen; i++) {
			char c = colon[1 + i];
			if (c < '0' || c > '9') return -1;
			v = v * 10 + (unsigned long)(c - '0');
			if (v > 65535) return -1;
		}
		if (v == 0) return -1;
		*port_out = (uint16_t)v;
	}
	if (hlen == 0 || hlen >= host_cap) return -1;
	memcpy(host_out, s, hlen);
	host_out[hlen] = '\0';
	return 0;
}

int hw_server_config_add_internal_route(hw_server_config *cfg, const char *spec) {
	if (!cfg || !spec) {
		errno = EINVAL;
		return -1;
	}
	if (cfg->internal_route_count >= HW_MAX_INTERNAL_ROUTES) {
		errno = ENOSPC;
		return -1;
	}
	while (*spec == ' ' || *spec == '\t') spec++;
	const char *arrow = strstr(spec, "->");
	const char *lhs = spec;
	size_t lhs_len = 0;
	const char *rhs = NULL;
	if (arrow) {
		lhs_len = (size_t)(arrow - spec);
		while (lhs_len > 0 && (lhs[lhs_len - 1] == ' ' || lhs[lhs_len - 1] == '\t')) lhs_len--;
		rhs = arrow + 2;
	} else {
		const char *sp = spec;
		while (*sp && *sp != ' ' && *sp != '\t') sp++;
		lhs_len = (size_t)(sp - spec);
		rhs = sp;
	}
	while (*rhs == ' ' || *rhs == '\t') rhs++;
	size_t rhs_len = strlen(rhs);
	while (rhs_len > 0 && (rhs[rhs_len - 1] == ' ' || rhs[rhs_len - 1] == '\t')) rhs_len--;
	if (lhs_len == 0 || rhs_len == 0) {
		errno = EINVAL;
		return -1;
	}
	hw_internal_route r;
	memset(&r, 0, sizeof(r));
	if (split_host_opt_port(lhs, lhs_len, r.pattern, sizeof(r.pattern), &r.match_port) != 0 ||
	    split_host_opt_port(rhs, rhs_len, r.target_host, sizeof(r.target_host), &r.target_port) != 0) {
		errno = EINVAL;
		return -1;
	}
	struct sockaddr_storage ss;
	socklen_t sl = 0;
	if (hw_addr_parse(r.target_host, r.target_port ? r.target_port : 80, &ss, &sl) != 1) {
		errno = EINVAL;
		return -1;
	}
	cfg->internal_routes[cfg->internal_route_count++] = r;
	return 0;
}

// "203.0.113.10,203.0.113.11" -> network-order IPv4 addresses. "auto" -> every public IPv4 on UP
// non-loopback interfaces except the host's primary outbound IPv4. Empty clears it.
static int egress_pool_parse(const char *spec, uint32_t out[HW_MAX_EGRESS_SOURCES], int *count_out, char *err,
                             size_t err_cap) {
	int count = 0;
	if (count_out) *count_out = 0;
	if (!spec || !spec[0]) return 0;
	if (strcmp(spec, "auto") == 0) {
		int n = hw_sys_list_public_ipv4(out, HW_MAX_EGRESS_SOURCES);
		if (n < 0) {
			snprintf(err, err_cap, "egress-source-pool = auto: cannot list interfaces");
			return -1;
		}
		if (n == 0) {
			snprintf(err, err_cap, "egress-source-pool = auto found no public IPv4 besides the primary");
			return -1;
		}
		if (count_out) *count_out = n;
		return 0;
	}
	char buf[256];
	snprintf(buf, sizeof(buf), "%s", spec);
	for (char *p = buf; p && *p;) {
		char *comma = strchr(p, ',');
		if (comma) *comma = '\0';
		while (*p == ' ' || *p == '\t') p++;
		char *end = p + strlen(p);
		while (end > p && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
		if (*p) {
			struct in_addr a;
			if (inet_pton(AF_INET, p, &a) != 1) {
				snprintf(err, err_cap, "egress-source-pool: \"%s\" is not an IPv4 address", p);
				return -1;
			}
			if (count >= HW_MAX_EGRESS_SOURCES) {
				snprintf(err, err_cap, "egress-source-pool holds at most %d addresses", HW_MAX_EGRESS_SOURCES);
				return -1;
			}
			out[count++] = a.s_addr;
		}
		p = comma ? comma + 1 : NULL;
	}
	if (count_out) *count_out = count;
	return 0;
}

int hw_server_config_validate(const hw_server_config *cfg, char *err, size_t err_cap) {
	uint32_t egress_tmp[HW_MAX_EGRESS_SOURCES];
	int egress_cnt = 0;
	if (egress_pool_parse(cfg->egress_source_pool, egress_tmp, &egress_cnt, err, err_cap) != 0) return -1;
	if (cfg->vlan) {
		uint32_t net;
		int len;
		if (vlan_prefix_parse(cfg->vlan_prefix, &net, &len) != 0) {
			snprintf(err, err_cap, "vlan-prefix must be an IPv4 network of length 8 to 24, such as 10.66.0.0/16");
			return -1;
		}
		if (cfg->vlan_id_secret[0] && strlen(cfg->vlan_id_secret) < 16) {
			snprintf(err, err_cap, "vlan-id-secret must be at least 16 characters");
			return -1;
		}
		if (!cfg->stream_credit || !cfg->upload_credit || !cfg->enable_v2) {
			snprintf(err, err_cap, "vlan needs enable-v2, stream-credit and upload-credit on");
			return -1;
		}
	}
	if (cfg->buffer_remaining == 0) {
		snprintf(err, err_cap, "buffer-remaining must be greater than zero");
		return -1;
	}
	// The same floor as the config file's: a message that holds a Wisp header and nothing else
	// leaves no room for a payload, and the relay paths divide a read by that room.
	if (cfg->max_message_size < 1024) {
		snprintf(err, err_cap, "max-message-size must be at least 1024");
		return -1;
	}
	if (cfg->conn_queue_max < cfg->stream_queue_max) {
		snprintf(err, err_cap, "conn-queue-max must be at least stream-queue-max");
		return -1;
	}
	// The heartbeat comes every half second and the maintenance thread looks once a second: under
	// two seconds, a loop that is only busy would look stuck.
	if (cfg->worker_watchdog_s != 0 && (cfg->worker_watchdog_s < 2 || cfg->worker_watchdog_s > 3600)) {
		snprintf(err, err_cap, "worker-watchdog-s must be 0 or from 2 to 3600");
		return -1;
	}
	if (cfg->drain_timeout_s < 0 || cfg->drain_timeout_s > 3600) {
		snprintf(err, err_cap, "drain-timeout-s must be from 0 to 3600");
		return -1;
	}
	// The config file's range, for a config filled in by hand: the request is an int to the kernel.
	if (cfg->udp_recv_buffer > (size_t)1 << 30) {
		snprintf(err, err_cap, "udp-recv-buffer must be at most 1 GiB");
		return -1;
	}
	// A connection's share smaller than one stream's request would give no stream a buffer, which
	// is what udp-recv-buffer = 0 says; 0 here does not mean "no cap" as it does for the budgets.
	if (cfg->udp_recv_buffer > 0 && cfg->udp_recv_buffer_per_conn < cfg->udp_recv_buffer) {
		snprintf(err, err_cap, "udp-recv-buffer-per-conn must be at least udp-recv-buffer");
		return -1;
	}
	// The config file refuses these already; a config filled in by hand is held to the same. Each
	// one is used, or the server does not start: one left out would send the lookups elsewhere.
	_Static_assert(HW_MAX_DNS_SERVERS <= HW_DNS_MAX_SERVERS, "the resolver must hold every dns-server");
	if (cfg->dns_server_count < 0 || cfg->dns_server_count > HW_MAX_DNS_SERVERS) {
		snprintf(err, err_cap, "at most %d dns-server entries", HW_MAX_DNS_SERVERS);
		return -1;
	}
	for (int i = 0; i < cfg->dns_server_count; i++) {
		struct sockaddr_storage ss;
		socklen_t sl;
		if (!memchr(cfg->dns_servers[i], '\0', sizeof(cfg->dns_servers[i])) ||
		    hw_addr_parse_endpoint(cfg->dns_servers[i], 53, &ss, &sl) != 0) {
			snprintf(err, err_cap, "dns-server %d is not an IP address with an optional port", i + 1);
			return -1;
		}
	}
	if (cfg->password_required && cfg->password_user_count == 0) {
		snprintf(err, err_cap, "password-required needs at least one password-user");
		return -1;
	}
	for (int i = 0; i < cfg->password_user_count; i++) {
		const char *pass = cfg->password_users[i].pass;
		if (pass[0] != '$' || hw_sys_has_crypt(pass)) continue;
		// Never the value: the config that holds passwords is not logged.
		snprintf(err, err_cap,
		         "password-user '%s': this platform's crypt(3) cannot check a password hashed with this method",
		         cfg->password_users[i].user);
		return -1;
	}
	if (cfg->enable_twisp && cfg->password_user_count == 0) {
		snprintf(err, err_cap, "enable-twisp needs password auth: add a password-user");
		return -1;
	}
	if (cfg->enable_twisp && !hw_sys_has_pty()) {
		snprintf(err, err_cap, "enable-twisp: this platform has no pseudo-terminals");
		return -1;
	}
	if (cfg->enable_twisp && !cfg->enable_v2) {
		snprintf(err, err_cap, "enable-twisp needs enable-v2");
		return -1;
	}
	if ((cfg->udp_warp_mark_count > 0) != (cfg->udp_warp_state[0] != '\0')) {
		snprintf(err, err_cap, "udp-warp-marks and udp-warp-state must both be set or both be empty");
		return -1;
	}
	if (cfg->proxy_client_key && !cfg->proxy[0] && cfg->udp_warp_mark_count == 0) {
		snprintf(err, err_cap, "proxy-client-key needs a proxy or udp-warp-marks to give the key to");
		return -1;
	}
	if (cfg->proxy_client_key_secret[0] && strlen(cfg->proxy_client_key_secret) < 16) {
		// Never the value: it is a secret.
		snprintf(err, err_cap, "proxy-client-key-secret must be at least 16 characters");
		return -1;
	}
	if (cfg->warp_bypass_hosts.count > 0 && cfg->udp_warp_mark_count == 0) {
		snprintf(err, err_cap, "warp-bypass-host needs udp-warp-marks and udp-warp-state: there is no WARP to bypass");
		return -1;
	}
	if (cfg->proxy_only_to_count > 0 && !cfg->proxy[0]) {
		snprintf(err, err_cap, "proxy-only-to needs a proxy");
		return -1;
	}
	if (cfg->tcp_warp && cfg->udp_warp_mark_count == 0) {
		snprintf(err, err_cap, "tcp-warp needs udp-warp-marks and udp-warp-state: they are its tunnels");
		return -1;
	}
	if (cfg->tcp_warp && cfg->proxy[0] && cfg->proxy_only_to_count == 0) {
		snprintf(err, err_cap, "tcp-warp marks TCP dialled here, and with a proxy and no proxy-only-to there is none");
		return -1;
	}
	if (cfg->udp_warp_mark_count > 0 && !hw_sys_has_mark()) {
		snprintf(err, err_cap, "udp-warp-marks: this platform cannot mark sockets");
		return -1;
	}
	if ((cfg->connections_limit_per_ip == 0) != (cfg->connection_window_s == 0)) {
		snprintf(err, err_cap, "connections-limit-per-ip and connection-window-s must both be set or both be zero");
		return -1;
	}
	if (cfg->flood.syn_signature_failed_ratio < 0 || cfg->flood.syn_signature_failed_ratio > 1) {
		snprintf(err, err_cap, "syn-signature-failed-ratio must be between 0 and 1");
		return -1;
	}
	char perr[256];
	if (cfg->webclient_wisp_url[0]) {
		const char *u = cfg->webclient_wisp_url;
		if (strncmp(u, "ws://", 5) != 0 && strncmp(u, "wss://", 6) != 0) {
			snprintf(err, err_cap, "webclient-wisp-url must start with ws:// or wss://");
			return -1;
		}
		// It is spliced into a <script> string literal: nothing that could end the literal, the
		// element, or be a control character.
		for (const char *p = u; *p; p++) {
			if ((unsigned char)*p <= ' ' || *p == '"' || *p == '\'' || *p == '\\' || *p == '<' || *p == '>') {
				snprintf(err, err_cap, "webclient-wisp-url contains a character that cannot go into the page");
				return -1;
			}
		}
	}
	if (!cfg->webtransport_cert[0] != !cfg->webtransport_key[0]) {
		snprintf(err, err_cap, "webtransport-cert and webtransport-key must both be set or both be empty");
		return -1;
	}
	if (cfg->webtransport && cfg->webtransport_idle_timeout_s < 1) {
		// QUIC without an idle timeout keeps a vanished client's state forever (docs/webtransport.md).
		snprintf(err, err_cap, "webtransport-idle-timeout-s must be at least 1");
		return -1;
	}
	if (cfg->webtransport && cfg->webtransport_max_handshakes < 1) {
		snprintf(err, err_cap, "webtransport-max-handshakes must be at least 1");
		return -1;
	}
	if (cfg->webtransport_lanes < 0 || cfg->webtransport_lanes > HW_WT_LANES_MAX) {
		snprintf(err, err_cap, "webtransport-lanes must be 0 to %d", HW_WT_LANES_MAX);
		return -1;
	}
	if (cfg->webtransport_url[0]) {
		const char *u = cfg->webtransport_url;
		if (strncmp(u, "https://", 8) != 0 || !u[8]) {
			snprintf(err, err_cap, "webtransport-url must start with https://");
			return -1;
		}
		// It goes into a JSON string as it is: nothing that could end the string or need escaping.
		for (const char *p = u; *p; p++) {
			if ((unsigned char)*p <= ' ' || (unsigned char)*p >= 0x7f || *p == '"' || *p == '\\' || *p == '<' ||
			    *p == '>') {
				snprintf(err, err_cap, "webtransport-url contains a character that cannot go into the JSON");
				return -1;
			}
		}
	}
	if (cfg->transparent_backend[0]) {
		const char *u = cfg->transparent_backend;
		if (strncmp(u, "http://127.0.0.1:", 17) != 0 && strncmp(u, "http://[::1]:", 13) != 0 &&
		    strncmp(u, "http://localhost:", 17) != 0) {
			snprintf(err, err_cap, "transparent-backend must be a loopback http:// URL");
			return -1;
		}
	}
	hw_proxy_config pc;
	if (proxy_config_parse(cfg->proxy, &pc, perr, sizeof(perr)) != 0) {
		snprintf(err, err_cap, "%s", perr);
		return -1;
	}
	return 0;
}

static hw_server_config *policy_config(const hw_server_config *cfg, char *why, size_t why_cap);

int hw_server_config_check(const hw_server_config *cfg, char *err, size_t err_cap) {
	if (hw_server_config_validate(cfg, err, err_cap) != 0) return -1;
	hw_proxy_config pc;
	char perr[256];
	int rc = 0;
	if (proxy_config_parse(cfg->proxy, &pc, perr, sizeof(perr)) != 0) {
		snprintf(err, err_cap, "%s", perr);
		rc = -1;
	} else if (proxy_config_resolve(&pc) != 0) {
		// Not the host: the proxy's value is never repeated (it may hold a user and password).
		snprintf(err, err_cap, "proxy: its host does not resolve");
		rc = -1;
	}
	memset(&pc, 0, sizeof(pc)); // it held the proxy's password
	if (rc == 0 && wt_config_check(cfg, err, err_cap) != 0) rc = -1;
	// The policy file as policy_init reads it at start: one that does not load, or gives a config
	// that validation refuses, keeps the server from starting.
	if (rc == 0 && cfg->policy_file[0]) {
		char why[512];
		hw_server_config *scratch = policy_config(cfg, why, sizeof(why));
		if (scratch) {
			free(scratch);
		} else {
			snprintf(err, err_cap, "policy-file: %s", why);
			rc = -1;
		}
	}
	if (rc == 0 && (cfg->site_config_count > 0 || cfg->site_dir[0])) {
		hw_site_table *st = hw_site_table_load(cfg, err, err_cap);
		if (!st) {
			rc = -1;
		} else {
			hw_site_table_unref(st);
		}
	}
	if (rc == 0 && cfg->nginx_config[0]) {
		hw_nginx_config *nc = hw_nginx_config_load_file_ex(cfg->nginx_config, 1, err, err_cap);
		if (!nc) {
			rc = -1;
		} else {
			hw_nginx_config_free(nc);
		}
	}
	return rc;
}

// The window is counted in packets but the per-stream queue toward a slow remote is counted in
// bytes. A client that spends a whole window of maximum-size packets into a remote that is not
// draining must land inside stream-queue-max, or it is closed 0x49 before flow control ever slowed
// it (wispurr patch 0004). A CONTINUE is only handed out once the queue is empty (continue_due), so
// the queue never holds more than one window: the whole of stream-queue-max is the budget.
static uint32_t server_ingress_window(const hw_server_config *cfg) {
	size_t payload = cfg->max_message_size > HW_WISP_HEADER_LEN ? cfg->max_message_size - HW_WISP_HEADER_LEN : 1;
	size_t by_mem = cfg->stream_queue_max / payload;
	if (by_mem < 1) by_mem = 1;
	return by_mem < cfg->buffer_remaining ? (uint32_t)by_mem : cfg->buffer_remaining;
}

// Upload credit's initial window, the most a stream may send before its first grant: upload-window,
// within stream-queue-max with room for the one packet a client may start while it has any credit
// left (docs/extensions.md), so a client inside its credit is never closed 0x49. 0 when upload-credit
// is off or the queue has no such room: the extension is then not offered.
static uint32_t server_upload_credit_window(const hw_server_config *cfg) {
	if (!cfg->upload_credit || !cfg->enable_v2) return 0;
	size_t payload = cfg->max_message_size > HW_WISP_HEADER_LEN ? cfg->max_message_size - HW_WISP_HEADER_LEN : 1;
	if (cfg->stream_queue_max < payload + 4 + UPLOAD_CREDIT_MIN) return 0;
	size_t room = cfg->stream_queue_max - payload - 4;
	size_t w = cfg_upload_window(cfg);
	if (w < UPLOAD_CREDIT_MIN) w = UPLOAD_CREDIT_MIN;
	if (w > room) w = room;
	if (w > UINT32_MAX) w = UINT32_MAX;
	return (uint32_t)w;
}

// ---------------------------------------------------------------------------------- socket tuning

// A client that uploads in bursts is served best by a receive window that is large from the first
// byte: the bytes wait in the kernel, arrive here in big reads and leave in few writes. Autotuning
// gets there too, but slowly and per connection. An explicit SO_RCVBUF is capped by
// net.core.rmem_max (and doubled by the kernel), and it switches autotuning off for the socket, so
// on a host with the stock 208 KiB cap it would pin the window small. It is applied only when the
// buffer the kernel will really grant is at least CLIENT_RCVBUF_FLOOR, and never when
// socket-buffer-size already sets both buffers.
#define CLIENT_RCVBUF_FLOOR (4LL * 1024 * 1024)
// An ask no kernel caps (the stock rmem_max is 208 KiB), to learn how it reads a grant back.
#define CLIENT_RCVBUF_PROBE 16384

// The receive buffer fd is granted when it asks for `bytes`, as getsockopt reads it back, or -1.
static long long rcvbuf_granted(int fd, int bytes) {
	if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes)) != 0) return -1;
	int got = 0;
	socklen_t gl = sizeof(got);
	if (getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &got, &gl) != 0) return -1;
	return got;
}

// The SO_RCVBUF to give accepted client sockets, or 0 for none. What the kernel grants is asked of
// the kernel, on a socket made for the purpose: rmem_max in /proc/sys is not there to read under
// the unit's ProcSubset=pid, and reading it left client-recv-buffer unapplied without a word.
// Linux doubles what it grants and reads the doubled value back, another kernel reads back what it
// took: a small ask first says which, so that a grant under the ask is known for one.
static int server_client_rcvbuf(const hw_server_config *cfg) {
	if (cfg->socket_buffer_size > 0 || cfg->client_recv_buffer == 0) return 0;
	int want = cfg->client_recv_buffer > INT32_MAX / 2 ? INT32_MAX / 2 : (int)cfg->client_recv_buffer;
	int fd = hw_sys_socket(AF_INET, SOCK_STREAM, 0, 0);
	if (fd < 0) fd = hw_sys_socket(AF_INET6, SOCK_STREAM, 0, 0);
	if (fd < 0) {
		HW_WARN("server", "client-recv-buffer not applied: no socket to ask the kernel with: %s", strerror(errno));
		return 0;
	}
	long long unit = rcvbuf_granted(fd, CLIENT_RCVBUF_PROBE) / CLIENT_RCVBUF_PROBE;
	long long got = rcvbuf_granted(fd, want);
	int saved = got < 0 ? errno : 0;
	close(fd);
	if (unit < 1) unit = 1;
	if (got < 0) {
		HW_INFO("server", "client-recv-buffer not applied: the kernel refuses a receive buffer of %d: %s", want,
		        strerror(saved));
		return 0;
	}
	if (got < CLIENT_RCVBUF_FLOOR) {
		HW_INFO("server", "client-recv-buffer not applied: the kernel grants %lld bytes for %d (rmem_max), under %lld",
		        got, want, CLIENT_RCVBUF_FLOOR);
		return 0;
	}
	if (got < (long long)want * unit) {
		HW_INFO("server", "client-recv-buffer %d capped to %lld bytes by the kernel (rmem_max)", want, got / unit);
	}
	return want;
}

void server_tune_socket(const hw_server *s, int fd, int is_tcp) {
	if (is_tcp) {
		int one = 1;
		if (s->cfg.tcp_nodelay) setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef TCP_QUICKACK
		if (s->cfg.tcp_quickack) setsockopt(fd, IPPROTO_TCP, TCP_QUICKACK, &one, sizeof(one));
#endif
	}
	if (s->cfg.socket_buffer_size > 0) {
		int sz = (int)s->cfg.socket_buffer_size;
		setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
		setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
	}
}

static inline int wb_host_is_or_sub_len(const char *h, size_t hlen, const char *dom, size_t dlen) {
	if (hlen == dlen && memcmp(h, dom, dlen) == 0) return 1;
	if (hlen > dlen && h[hlen - dlen - 1] == '.' && memcmp(h + hlen - dlen, dom, dlen) == 0) return 1;
	return 0;
}

#define WB_HOST_IS_OR_SUB(h, hlen, lit) wb_host_is_or_sub_len((h), (hlen), (lit), sizeof(lit) - 1)

enum hw_wb_domain hw_wb_classify_host(const hw_worker *w, const char *host) {
	if (!host || !host[0] || host[0] == '[') return HW_WBDOM_OTHER;
	char h[256];
	size_t hlen = 0;
	int has_dot = 0, has_alpha = 0;
	for (const char *p = host; *p && *p != ':' && hlen + 1 < sizeof(h); p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch >= 'A' && ch <= 'Z') {
			ch = (unsigned char)(ch + ('a' - 'A'));
			has_alpha = 1;
		} else if (ch >= 'a' && ch <= 'z') {
			has_alpha = 1;
		} else if (ch == '.') {
			has_dot = 1;
		}
		h[hlen++] = (char)ch;
	}
	int trimmed_dot = 0;
	while (hlen > 0 && h[hlen - 1] == '.') {
		hlen--;
		trimmed_dot = 1;
	}
	h[hlen] = '\0';
	if (hlen == 0) return HW_WBDOM_OTHER;
	if (trimmed_dot && has_dot && memchr(h, '.', hlen) == NULL) has_dot = 0;

	if (has_dot) {
		if (WB_HOST_IS_OR_SUB(h, hlen, "wisp.baby")) return HW_WBDOM_WISPBABY;
		if (WB_HOST_IS_OR_SUB(h, hlen, "stomp.fracit.al")) return HW_WBDOM_STOMP;
		if (WB_HOST_IS_OR_SUB(h, hlen, "abstract.fracit.al") ||
		    WB_HOST_IS_OR_SUB(h, hlen, "abstracteducation.loan") ||
		    (hlen >= 8 && memcmp(h, "abstract", 8) == 0) || strstr(h, ".abstract") != NULL) {
			return HW_WBDOM_ABSTRACT;
		}
		if (WB_HOST_IS_OR_SUB(h, hlen, "fracit.al")) return HW_WBDOM_FRACITAL;
		if (WB_HOST_IS_OR_SUB(h, hlen, "holyunb.locker") ||
		    (hlen >= 14 && memcmp(h, "holyunblocker.", 14) == 0) || strstr(h, ".holyunblocker.") != NULL) {
			return HW_WBDOM_HOLYUNB;
		}
	} else if (hlen >= 8 && memcmp(h, "abstract", 8) == 0) {
		return HW_WBDOM_ABSTRACT;
	}

	if (w && w->server && w->server->edge_byod) {
		char target[HW_BYOD_SITE_MAX];
		if (hw_byod_resolve(w->server->edge_byod, h, target, sizeof(target)) == 0) {
			if (has_dot && has_alpha) hw_wispbaby_record_byod_host(h, hlen);
			switch (target[0]) {
			case 'a':
				if (strcmp(target, "abstract") == 0) return HW_WBDOM_ABSTRACT;
				break;
			case 'f':
				if (strcmp(target, "fracital") == 0) return HW_WBDOM_FRACITAL;
				break;
			case 's':
				if (strcmp(target, "stomp") == 0) return HW_WBDOM_STOMP;
				break;
			case 'h':
				if (strcmp(target, "holy") == 0) return HW_WBDOM_HOLYUNB;
				break;
			default:
				break;
			}
			return HW_WBDOM_OTHER;
		}
	}
	if (has_dot && has_alpha && !(hlen == 9 && memcmp(h, "localhost", 9) == 0)) {
		hw_wispbaby_record_byod_host(h, hlen);
	}
	return HW_WBDOM_OTHER;
}

// ---------------------------------------------------------------------------------- workers

#define ACCEPT_RETRY_MS 100  // how long a listener rests after accept ran out of descriptors
#define SWEEP_MS        5000 // how often, at most, a worker looks for clients to time out, idle pipes and new streams
#define HEARTBEAT_MS    500  // how often a worker's loop shows it is running (hw_stats_worker.loop_age_ms)

static void accept_resume_cb(hw_loop *loop, void *ud) {
	hw_worker *w = ud;
	if (w->listen_fd >= 0) hw_loop_mod_fd(loop, w->listen_fd, HW_EV_READ); // closed meanwhile by a drain
	if (w->tls_listen_fd >= 0) hw_loop_mod_fd(loop, w->tls_listen_fd, HW_EV_READ);
}

static void sweep_cb(hw_loop *loop, void *ud) {
	conn_sweep(ud);
	stream_keepalive_sweep(ud);
}

// The heartbeat. A timer, so it runs only when the loop comes round to its timers: a loop busy in
// one callback for a second makes it a second late (loop_lag), and a loop that never returns from
// one stops it, which any other thread sees as beat_ms growing old (the stats, the watchdog). On
// the way it counts what the worker holds, which no per-packet counter needs to: one walk over
// the worker's connections, twice a second.
// Frames toward WebSocket clients are 384 KiB while the worker's thread is nearly saturated, and
// 128 KiB otherwise. A worker running flat out on one connection spends its time on syscalls per
// frame (a splice and a header send each), and larger frames halve them: on terp.db one stream
// went 5.4% faster and ten streams 4.7% with a fixed 384 KiB cap. But that cap cost devbox's
// 8 connections of 4 streams 7%, where each worker was under half busy and the clients were what
// was short of CPU: there a larger frame only made each client hold more before using any of it.
// Busy is the thread's CPU time over each heartbeat, with hysteresis so a worker near the line
// does not flip every beat. A host short of CPU gives the thread less of it, which reads as less
// busy, so the frames stay small there. WebTransport keeps 128 KiB (HW_WT_SCRATCH_LEN).
#define FRAME_BUSY_ON_PCT  60
#define FRAME_BUSY_OFF_PCT 45

size_t worker_frame_cap(size_t cur, uint64_t cpu_us, uint64_t wall_us) {
	if (wall_us == 0) return cur;
	uint64_t pct = cpu_us * 100 / wall_us;
	if (pct >= FRAME_BUSY_ON_PCT) return HW_FRAME_BUSY_MAX;
	if (pct < FRAME_BUSY_OFF_PCT) return HW_FRAME_MAX;
	return cur;
}

static void worker_frame_tick(hw_worker *w) {
	uint64_t cpu = hw_sys_thread_cpu_us(), wall = hw_now_us();
	uint64_t iters = hw_loop_iterations(w->loop);
	uint64_t bytes = atomic_load_explicit(&w->bytes_in, memory_order_relaxed) +
	                 atomic_load_explicit(&w->bytes_out, memory_order_relaxed);
	if (cpu != 0 && w->busy_wall_us && wall > w->busy_wall_us && cpu >= w->busy_cpu_us) {
		uint64_t dcpu = cpu - w->busy_cpu_us;
		uint64_t dwall = wall - w->busy_wall_us;
		uint64_t diters = iters >= w->beat_iters ? iters - w->beat_iters : 0;
		uint64_t dbytes = bytes >= w->beat_bytes ? bytes - w->beat_bytes : 0;
		uint64_t pct = dcpu * 100 / dwall;
		// O1: detect a spinning worker (>=90% CPU, >100k iterations/beat, <256 bytes/iter for 2 beats).
		int spinning = pct >= 90 && diters >= 100000 && dbytes < diters * 256;
		if (spinning) {
			if (++w->spin_beats >= 2) {
				uint64_t now = hw_now_ms();
				if (now >= w->spin_warn_ms) {
					w->spin_warn_ms = now + 30000;
					HW_WARN("server", "worker %d: possible spin (%llu%% CPU, %llu iters, %llu bytes in %llu ms)",
					        w->index, (unsigned long long)pct, (unsigned long long)diters, (unsigned long long)dbytes,
					        (unsigned long long)(dwall / 1000));
				}
			}
		} else {
			w->spin_beats = 0;
		}
		// R5: only switch to 384 KiB frames when busy AND actually moving significant traffic
		// (>= 4 MiB/beat), so a spinning worker or slow-client storm never widens frames.
		if (spinning || dbytes < (uint64_t)4 * 1024 * 1024) {
			w->frame_max = HW_FRAME_MAX;
		} else {
			w->frame_max = worker_frame_cap(w->frame_max, dcpu, dwall);
		}
	}
	w->busy_cpu_us = cpu;
	w->busy_wall_us = wall;
	w->beat_iters = iters;
	w->beat_bytes = bytes;
}

static void beat_cb(hw_loop *loop, void *ud) {
	hw_worker *w = ud;
	uint64_t now = hw_now_ms();
	if (w->beat_due) stats_hist_add(&w->loop_lag, (now > w->beat_due ? now - w->beat_due : 0) * 1000);
	w->beat_due = now + HEARTBEAT_MS;
	uint64_t streams = 0, queued = 0;
	conn_tally(w, &streams, &queued);
	atomic_store_explicit(&w->beat_streams, streams, memory_order_relaxed);
	atomic_store_explicit(&w->beat_queued, queued, memory_order_relaxed);
	atomic_store_explicit(&w->beat_ms, now, memory_order_relaxed);
	worker_frame_tick(w);
}

// Which worker gets a connection.
//
// Each worker has a listener of its own and the kernel picks one per connection by a hash of its
// addresses. Over thousands of connections that is even. Over eight it is not: two of them on one
// worker while others sit idle is the usual outcome, and those two then share one core for as
// long as they live. So the worker that accepted keeps a connection only if no other worker has
// fewer; otherwise it gives the descriptor, still untouched, to the one with the fewest. The
// connection is created on the loop that receives it and belongs to that loop from then on, so
// nothing about who may touch a connection changes: only a descriptor and an address cross.
//
// A connection re-homed for its first UDP stream (server_udp_home) goes through the same inbox,
// as the hw_conn itself: the worker that had it has taken it off its loop first, and the post is
// what makes everything that worker wrote to it visible here.
typedef struct hw_handoff {
	struct hw_handoff *next;
	int fd;
	uint8_t is_tls;
	struct sockaddr_storage peer;
	hw_conn *conn; // a connection re-homed here, or NULL for a descriptor just accepted
} hw_handoff;

// Loop thread of the receiving worker.
static void inbox_task(hw_loop *loop, void *ud) {
	hw_worker *w = ud;
	pthread_mutex_lock(&w->inbox_lock);
	hw_handoff *h = w->inbox;
	w->inbox = NULL;
	pthread_mutex_unlock(&w->inbox_lock);
	while (h) {
		hw_handoff *next = h->next;
		if (h->conn) {
			conn_arrive(w, h->conn);
		} else if (h->is_tls) {
			conn_accept_tls(w, h->fd, (struct sockaddr *)&h->peer);
		} else {
			conn_accept(w, h->fd, (struct sockaddr *)&h->peer);
		}
		free(h);
		h = next;
	}
}

// After the workers have stopped: a connection still on its way here becomes one of this worker's,
// so that shutdown frees it with the rest (it still holds its slots in the shared limiters).
static void inbox_reclaim(hw_worker *w) {
	hw_handoff **p = &w->inbox;
	while (*p) {
		hw_handoff *h = *p;
		if (!h->conn) {
			p = &h->next;
			continue;
		}
		*p = h->next;
		hw_conn *c = h->conn;
		c->w = w;
		c->lprev = NULL;
		c->lnext = w->conns;
		if (w->conns) w->conns->lprev = c;
		w->conns = c;
		free(h);
	}
}

// What is still in an inbox when the workers have stopped was never anyone's connection.
static void inbox_drop(hw_worker *w) {
	hw_handoff *h = w->inbox;
	w->inbox = NULL;
	while (h) {
		hw_handoff *next = h->next;
		close(h->fd);
		free(h);
		h = next;
	}
}

// 1 when `to` has h, 0 when it could not be posted (h is freed then; one an earlier task has
// taken meanwhile counts as given).
static int inbox_push(hw_worker *to, hw_handoff *h) {
	pthread_mutex_lock(&to->inbox_lock);
	h->next = to->inbox;
	to->inbox = h;
	pthread_mutex_unlock(&to->inbox_lock);
	if (hw_loop_post(to->loop, inbox_task, to) == 0) return 1;
	// No task to announce it. Unless an earlier task has taken it meanwhile, take it back.
	int taken = 1;
	pthread_mutex_lock(&to->inbox_lock);
	for (hw_handoff **p = &to->inbox; *p; p = &(*p)->next) {
		if (*p == h) {
			*p = h->next;
			taken = 0;
			break;
		}
	}
	pthread_mutex_unlock(&to->inbox_lock);
	if (!taken) free(h);
	return taken;
}

// 1 when `to` has the connection (its load already counts it), 0 when it could not be given.
static int hand_off(hw_worker *to, int fd, const struct sockaddr_storage *peer, int is_tls) {
	hw_handoff *h = malloc(sizeof(*h));
	if (!h) return 0;
	h->fd = fd;
	h->is_tls = (uint8_t)(is_tls ? 1 : 0);
	h->peer = *peer;
	h->conn = NULL;
	return inbox_push(to, h);
}

int server_hand_conn(hw_worker *to, hw_conn *c) {
	hw_handoff *h = calloc(1, sizeof(*h));
	if (!h) return 0;
	h->fd = -1;
	h->conn = c;
	return inbox_push(to, h);
}

// UDP connections two to a worker, TCP ones one each.
//
// Least-loaded placement gives each of eight connections a worker of its own, which is what a
// TCP connection wants: packed two to a worker, eight connections of 4 bulk streams lost 11% of
// their throughput and eight churning ones 11% of their streams per second (bench host,
// 2026-11-21). A connection of UDP datagrams is the other way round: alone on a worker it wakes
// it for a few datagrams at a time, and packed two to a worker eight connections of 32 datagrams
// in flight took 13% less CPU per byte at the same rate. Which kind a connection is is known
// only at its first stream, so that is when it is placed again (conn.c, "Re-homing a UDP
// connection"): one whose first stream is UDP joins a worker whose one connection is such a
// connection, and otherwise stays and is the one the next joins. One that opened anything else
// first is never moved.
hw_worker *server_udp_home(hw_worker *self) {
	hw_server *s = self->server;
	for (int i = 0; i < s->nworkers; i++) {
		hw_worker *t = &s->workers[i];
		if (t == self) continue;
		// Taken only while that one UDP connection is all it has. The comparison and both
		// reservations are one RMW: the old UDP connection closing and a TCP one arriving cannot
		// slip between a UDP-count observation and the load CAS. The same nonzero reservation
		// keeps drain_tick from calling this worker drained before the handoff reaches its inbox.
		uint64_t place = worker_placement(t);
		if (worker_udp_reserve(t, place)) return t;
	}
	atomic_fetch_add(&self->placement, HW_WORKER_UDP_ONE);
	return NULL;
}

void server_udp_home_undo(hw_worker *self, hw_worker *to) {
	atomic_fetch_sub(&to->placement, HW_WORKER_UDP_PAIR);
	atomic_fetch_add(&self->placement, HW_WORKER_UDP_ONE);
}

// The worker with the fewest connections, `self` when none has fewer than it.
static hw_worker *least_loaded(hw_worker *self) {
	hw_server *s = self->server;
	hw_worker *best = self;
	int low = worker_load(self);
	for (int i = 0; i < s->nworkers && low > 0; i++) {
		int load = worker_load(&s->workers[i]);
		if (load < low) {
			low = load;
			best = &s->workers[i];
		}
	}
	return best;
}

static void accept_cb_impl(hw_loop *loop, int fd, hw_worker *w, int is_tls) {
	for (;;) {
		struct sockaddr_storage ss;
		socklen_t sl = sizeof(ss);
		int cfd = hw_accept_nb(fd, &ss, &sl);
		if (cfd < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
			if (errno == ECONNABORTED) continue;
			// L3: any non-transient accept error (EMFILE, ENFILE, ENOMEM, ENOBUFS) leaves the
			// pending connection in the backlog and the listener readable: disarm briefly and retry
			// only if the retry timer could be armed, so the worker never spins or stops accepting.
			uint64_t now = hw_now_ms();
			if (now - w->accept_warn_ms >= 5000) {
				w->accept_warn_ms = now;
				HW_WARN("accept", "worker %d: accept failed (%s), pausing briefly", w->index, strerror(errno));
			}
			if (hw_loop_add_timer(loop, ACCEPT_RETRY_MS, 0, accept_resume_cb, w)) {
				hw_loop_mod_fd(loop, fd, 0);
			}
			return;
		}
		// Counted where it is going before it gets there, so that a burst accepted in one pass
		// is spread and not sent to whichever worker was idle when the pass began.
		// Draining, this is the last of a listener's backlog: kept here, never handed to a worker
		// that may have drained already.
		hw_worker *to = atomic_load_explicit(&w->server->draining, memory_order_relaxed) ? w : least_loaded(w);
		atomic_fetch_add(&to->placement, HW_WORKER_LOAD_ONE);
		if (to != w && hand_off(to, cfd, &ss, is_tls)) continue;
		if (to != w) {
			atomic_fetch_sub(&to->placement, HW_WORKER_LOAD_ONE);
			atomic_fetch_add(&w->placement, HW_WORKER_LOAD_ONE);
		}
		if (is_tls) {
			conn_accept_tls(w, cfd, (struct sockaddr *)&ss);
		} else {
			conn_accept(w, cfd, (struct sockaddr *)&ss);
		}
	}
}

static void accept_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	(void)events;
	accept_cb_impl(loop, fd, ud, 0);
}

static void tls_accept_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	(void)events;
	accept_cb_impl(loop, fd, ud, 1);
}

static void *worker_main(void *arg) {
	hw_worker *w = arg;
	char name[16];
	snprintf(name, sizeof(name), "hw-worker-%d", w->index);
	void *stack = hw_sys_thread_begin(name); // what top -H and a crash report call this thread
	if (w->server->nworkers > 1) (void)hw_sys_pin_worker_cpu(w->index);
	HW_DEBUG("worker", "worker %d running", w->index);
	w->busy_cpu_us = hw_sys_thread_cpu_us();
	w->busy_wall_us = hw_now_us();
	atomic_store_explicit(&w->beat_ms, hw_now_ms(), memory_order_relaxed);
	atomic_store_explicit(&w->state, HW_WORKER_RUNNING, memory_order_release);
	// A loop that gives up takes its connections with it; never silently, and never alone: its
	// listener would stay in the group, and every connection the kernel dealt it would wait for
	// nobody. So the server stops, and hw_server_run says it failed.
	if (hw_loop_run(w->loop) != 0) {
		HW_ERROR("worker", "worker %d: event loop failed: %s; stopping the server", w->index, strerror(errno));
		atomic_store_explicit(&w->server->failed, 1, memory_order_release);
		hw_server_stop(w->server);
	}
	atomic_store_explicit(&w->state, HW_WORKER_STOPPED, memory_order_release);
	conn_worker_stop(w); // send WS 1012 Service Restart at once so /knet/ clients migrate cleanly
	wt_worker_stop(w);   // the clients learn of it now, not at their idle timeout
	HW_DEBUG("worker", "worker %d stopped", w->index);
	hw_sys_thread_end(stack);
	return NULL;
}

// The first worker's listener, in the SO_REUSEPORT group the others join. Linux lets any socket of
// the same user join such a group, so a second server started on a port this one holds would bind
// without an error and take a share of its connections (on macOS perhaps all). A listener without
// SO_REUSEPORT is refused wherever any socket listens on the port, so one is bound and closed
// first, and the port counts as taken when it cannot be. That leaves the few calls between the two
// for a server started at the same moment. Port 0 needs no look: the kernel never picks a port
// that is in use.
static int listen_first_port(hw_server *s, uint16_t port, uint16_t *bound_out) {
	if (port != 0 && !s->cfg.reuseport_replace) {
		int probe = hw_listen_tcp(s->cfg.host, port, 0, 1, NULL);
		if (probe < 0) return -1;
		close(probe);
	}
	return hw_listen_tcp(s->cfg.host, port, 1, s->cfg.listen_backlog, bound_out);
}

static int listen_first(hw_server *s, uint16_t port) {
	return listen_first_port(s, port, &s->port);
}

static int worker_init(hw_server *s, hw_worker *w, int index, uint16_t port) {
	w->server = s;
	w->index = index;
	w->listen_fd = -1;
	w->tls_listen_fd = -1;
	for (int i = 0; i < HW_OPEN_FILE_CACHE_SLOTS; i++) w->open_files[i].fd = -1;
	hw_up_keepalive_init(&w->ka_pool, 64, 60000);
	pthread_mutex_init(&w->inbox_lock, NULL);
	w->loop = hw_loop_new();
	w->frame_max = HW_FRAME_MAX;
	if (!w->loop) return -1;
	hw_up_keepalive_set_loop(&w->ka_pool, w->loop);
	hw_loop_set_batch_end(w->loop, conn_batch_end, w);
	hw_loop_set_busy_poll(w->loop, (unsigned)s->cfg.busy_poll_us);
	// The first worker binds the address; the rest get a listener of their own for it.
	w->listen_fd = index == 0 ? listen_first(s, port)
	                          : hw_sys_listen_more(s->workers[0].listen_fd, s->cfg.host, port, s->cfg.listen_backlog);
	if (w->listen_fd < 0) return -1;
	hw_sys_tune_tcp_listener(w->listen_fd, s->cfg.listen_backlog);
	if (hw_loop_add_fd(w->loop, w->listen_fd, HW_EV_READ, accept_cb, w) != 0) return -1;
	if (s->cfg.https_port > 0 && s->edge_tls_ctx != NULL) {
		w->tls_listen_fd = index == 0
		                       ? listen_first_port(s, s->cfg.https_port, &s->https_port_bound)
		                       : hw_sys_listen_more(s->workers[0].tls_listen_fd, s->cfg.host,
		                                            s->https_port_bound ? s->https_port_bound : s->cfg.https_port,
		                                            s->cfg.listen_backlog);
		if (w->tls_listen_fd < 0) return -1;
		hw_sys_tune_tcp_listener(w->tls_listen_fd, s->cfg.listen_backlog);
		if (hw_loop_add_fd(w->loop, w->tls_listen_fd, HW_EV_READ, tls_accept_cb, w) != 0) return -1;
	}
	// Half the shorter of the two timeouts, so that a timeout is never late by more than half of
	// itself, and no more often than a few times a second. With neither, the sweep still gives
	// idle streams' relay pipes back and new streams keepalive, every SWEEP_MS.
	int shortest = s->cfg.client_write_timeout_s;
	if (s->cfg.idle_timeout_s > 0 && (shortest <= 0 || s->cfg.idle_timeout_s < shortest)) {
		shortest = s->cfg.idle_timeout_s;
	}
	uint64_t every = shortest > 0 ? (uint64_t)shortest * 500 : SWEEP_MS;
	if (every > SWEEP_MS) every = SWEEP_MS;
	if (!hw_loop_add_timer(w->loop, every, every, sweep_cb, w)) return -1;
	if (!hw_loop_add_timer(w->loop, HEARTBEAT_MS, HEARTBEAT_MS, beat_cb, w)) return -1;
	return 0;
}

// ---------------------------------------------------------------------------------- drain
//
// hw_server_drain posts drain_task to every worker. Each closes its listener (taking first what
// the kernel has already queued on it, which closing would reset), so the port is free for the
// server that replaces this one, and looks at its connections every DRAIN_TICK_MS (conn_drain):
// one with no streams is closed once its client is quiet, one with streams is left to finish
// them. A worker with none left is drained; the last one to be stops the server. At the deadline
// every worker closes what it has, and the maintenance thread stops the server DRAIN_GRACE_MS
// later whatever a worker did, so a drain always ends.

#define DRAIN_GRACE_MS 5000

static void drain_tick(hw_loop *loop, void *ud) {
	hw_worker *w = ud;
	hw_server *s = w->server;
	conn_drain(w, hw_now_ms() >= atomic_load_explicit(&s->drain_deadline_ms, memory_order_relaxed));
	pthread_mutex_lock(&w->inbox_lock);
	int pending = w->inbox != NULL; // handed over before the other worker's listener closed
	pthread_mutex_unlock(&w->inbox_lock);
	// A re-homed connection is counted at reservation, before its inbox entry exists. Until its
	// arrival or the fallback releases that count, this worker is not empty even with neither a
	// conns entry nor an inbox entry yet. Marking DRAINED is the placement word's exact 0->BIT CAS,
	// so a reservation either wins first and this fails, or sets the bit and fails itself.
	if (!worker_drain_mark(w, pending)) return;
	hw_loop_cancel_timer(loop, w->drain_tmr);
	w->drain_tmr = NULL;
	atomic_store_explicit(&w->state, HW_WORKER_DRAINED, memory_order_release);
	if (atomic_fetch_add(&s->drained, 1) + 1 == s->nworkers) {
		HW_INFO("server", "drained: no connection is left");
		hw_server_stop(s);
	}
}

static void drain_task(hw_loop *loop, void *ud) {
	hw_worker *w = ud;
	if (atomic_load_explicit(&w->state, memory_order_relaxed) != HW_WORKER_RUNNING) return;
	if (w->listen_fd >= 0) {
		accept_cb(loop, w->listen_fd, HW_EV_READ, w);
		hw_loop_del_fd(loop, w->listen_fd);
		close(w->listen_fd);
		w->listen_fd = -1;
	}
	if (w->tls_listen_fd >= 0) {
		tls_accept_cb(loop, w->tls_listen_fd, HW_EV_READ, w);
		hw_loop_del_fd(loop, w->tls_listen_fd);
		close(w->tls_listen_fd);
		w->tls_listen_fd = -1;
	}
	atomic_store_explicit(&w->state, HW_WORKER_DRAINING, memory_order_release);
	w->drain_tmr = hw_loop_add_timer(loop, DRAIN_TICK_MS, DRAIN_TICK_MS, drain_tick, w);
	if (!w->drain_tmr) {
		HW_ERROR("server", "worker %d: no memory for the drain's timer; stopping now", w->index);
		hw_server_stop(w->server);
		return;
	}
	drain_tick(loop, w);
}

void hw_server_drain(hw_server *s, uint64_t timeout_ms) {
	if (timeout_ms == 0 || atomic_load_explicit(&s->stopped, memory_order_relaxed)) {
		hw_server_stop(s);
		return;
	}
	// L5: publish the deadline before the draining flag so the maintenance thread never sees
	// draining == 1 with drain_deadline_ms == 0, without letting a second drain call overwrite it.
	uint64_t zero = 0;
	atomic_compare_exchange_strong(&s->drain_deadline_ms, &zero, hw_now_ms() + timeout_ms);
	if (atomic_exchange(&s->draining, 1)) return;
	// Stop auxiliary TCP listeners immediately so new :80 / :8080 connections route to the
	// replacement instance while workers drain existing relay/HTTPS streams.
	if (s->edge_stream_sni) {
		hw_stream_sni_stop(s->edge_stream_sni);
		s->edge_stream_sni = NULL;
	}
	if (s->edge_bridge) {
		hw_tls_edge_bridge_stop(s->edge_bridge);
		s->edge_bridge = NULL;
	}
	HW_INFO("server", "draining: no new clients, stopping when the %llu open connections have closed, or in %llu s",
	        (unsigned long long)atomic_load_explicit(&s->connections_active, memory_order_relaxed),
	        (unsigned long long)(timeout_ms + 999) / 1000);
	for (int i = 0; i < s->nworkers; i++) {
		if (hw_loop_post(s->workers[i].loop, drain_task, &s->workers[i]) != 0) {
			HW_ERROR("server", "cannot drain worker %d (%s); stopping now", i, strerror(errno));
			hw_server_stop(s);
			return;
		}
	}
}

static void worker_l0_drain(hw_worker *w) {
	for (int i = 0; i < HW_ASSET_L0_SLOTS; i++) {
		if (w->l0_assets[i].entry) {
			hw_asset_entry_unref(w->l0_assets[i].entry);
			w->l0_assets[i].entry = NULL;
			w->l0_assets[i].hash = 0;
		}
	}
}

static void worker_open_files_invalidate(hw_worker *w, int final) {
	for (int i = 0; i < HW_OPEN_FILE_CACHE_SLOTS; i++) {
		hw_open_file_slot *sf = &w->open_files[i];
		if (sf->fd < 0) continue;
		if (sf->in_use == 0 || final) {
			close(sf->fd);
			sf->fd = -1;
			sf->stale = 0;
			sf->in_use = 0;
			sf->key[0] = '\0';
		} else {
			sf->stale = 1;
		}
	}
}

static void worker_destroy(hw_worker *w) {
	inbox_drop(w);
	pthread_mutex_destroy(&w->inbox_lock);
	if (w->listen_fd >= 0) close(w->listen_fd);
	if (w->tls_listen_fd >= 0) close(w->tls_listen_fd);
	hw_up_keepalive_drain(&w->ka_pool);
	hw_rproxy_freelist_drain(w->rproxy_pool);
	w->rproxy_pool = NULL;
	w->rproxy_pool_n = 0;
	worker_l0_drain(w);
	worker_open_files_invalidate(w, 1);
	hw_loop_free(w->loop); // runs any swap still posted, so the last copy is the one to free
	free(w->warp);
	w->warp = NULL;
	policy_unref(w->policy);
	w->policy = NULL;
	hw_site_table_unref(w->sites);
	w->sites = NULL;
	hw_upstream_table_unref(w->upstreams);
	w->upstreams = NULL;
	free(w->scratch);
	free(w->http_req_scratch);
	w->http_req_scratch = NULL;
	hw_sys_udp_rx_free(w->udp_rx);
	stream_pools_free(w);
}

// ---------------------------------------------------------------------------------- policy
//
// The host and port filters, warp-bypass-host and allow-origin are what an operator changes most
// often, and each change used to take a restart that dropped every client. With policy-file their
// lists are the config's plus the file's, and the maintenance thread looks at the file once a
// second: one that changed is read once it has stayed the same for a look (an editor that writes
// in place is not read half-way), and every POLICY_RESCAN_MS in any case (a rewrite in place within
// one second at the same size has the same identity). The reader is the config file's, restricted
// to those keys, and all or nothing: a file that does not load, with any key that sizes or starts
// something, a bad value or a list too full, is logged as an ERROR and the policy in force stays,
// whatever it held. So does a file that has gone. The result is checked as the config is
// (hw_server_config_validate: warp-bypass-host needs WARP), and only one that differs from the
// policy in force is given to the workers, a reference each, as webtransport-cert-dir's table is.

#define POLICY_RESCAN_MS 60000

void policy_unref(hw_policy *p) {
	if (p && atomic_fetch_sub(&p->refs, 1) == 1) free(p);
}

static hw_policy *policy_from(const hw_server_config *cfg) {
	hw_policy *p = calloc(1, sizeof(*p));
	if (!p) return NULL;
	atomic_init(&p->refs, 1);
	// Skip copying empty hostlists (each is ~68 KiB) so calloc's demand-zero pages stay unfaulted.
	if (cfg->allow_hosts.count) p->allow_hosts = cfg->allow_hosts;
	if (cfg->block_hosts.count) p->block_hosts = cfg->block_hosts;
	p->allow_ports = cfg->allow_ports;
	p->block_ports = cfg->block_ports;
	if (cfg->warp_bypass_hosts.count) p->warp_bypass_hosts = cfg->warp_bypass_hosts;
	if (cfg->transparent_domains.count) p->transparent_domains = cfg->transparent_domains;
	if (cfg->allow_origin_count) {
		memcpy(p->allow_origins, cfg->allow_origins, (size_t)cfg->allow_origin_count * sizeof(p->allow_origins[0]));
	}
	p->allow_origin_count = cfg->allow_origin_count;
	return p;
}

// Everything but the count of references.
static int policy_same(const hw_policy *a, const hw_policy *b) {
	size_t from = offsetof(hw_policy, allow_hosts);
	return a && b && memcmp((const char *)a + from, (const char *)b + from, sizeof(*a) - from) == 0;
}

static wt_file_id policy_file_id(const char *path) {
	wt_file_id id;
	memset(&id, 0, sizeof(id));
	struct stat sb;
	if (stat(path, &sb) != 0) return id;
	id.ok = 1;
	id.dev = (uint64_t)sb.st_dev;
	id.ino = (uint64_t)sb.st_ino;
	id.size = (uint64_t)sb.st_size;
	id.mtime = (int64_t)sb.st_mtime;
	return id;
}

static int policy_file_id_same(const wt_file_id *a, const wt_file_id *b) {
	return a->ok == b->ok && a->dev == b->dev && a->ino == b->ino && a->size == b->size && a->mtime == b->mtime;
}

// cfg with policy-file's lists on top, checked as a config is: the copy, for the caller to free, or
// NULL with the reason in why. A start and --check-config both decide by this. The copy is on the
// heap: a config is far larger than a stack frame should be, and the maintenance thread's stack is
// the default.
static hw_server_config *policy_config(const hw_server_config *cfg, char *why, size_t why_cap) {
	hw_server_config *scratch = malloc(sizeof(*scratch));
	if (!scratch) {
		snprintf(why, why_cap, "%s", strerror(ENOMEM));
		return NULL;
	}
	*scratch = *cfg;
	if (hw_config_load_policy(scratch, cfg->policy_file, why, why_cap) != 0 ||
	    hw_server_config_validate(scratch, why, why_cap) != 0) {
		free(scratch);
		return NULL;
	}
	return scratch;
}

// The config's lists with policy-file's on top (policy_config). 0 with the policy in *out, or -1
// with the reason in why.
static int policy_load(const hw_server *s, hw_policy **out, char *why, size_t why_cap) {
	hw_server_config *scratch = policy_config(&s->cfg, why, why_cap);
	if (!scratch) return -1;
	int rc = 0;
	*out = policy_from(scratch);
	if (!*out) {
		snprintf(why, why_cap, "%s", strerror(ENOMEM));
		rc = -1;
	}
	free(scratch);
	return rc;
}

typedef struct {
	hw_worker *w;
	hw_policy *p;
} policy_msg;

static void policy_swap_task(hw_loop *loop, void *ud) {
	(void)loop;
	policy_msg *m = ud;
	policy_unref(m->w->policy);
	m->w->policy = m->p;
	free(m);
}

// s->policy_cur to every worker, a reference each: in place before the loops run, by a posted task
// after. 0, or -1 when a worker kept the one it had (no memory), and the next look tries again.
static int policy_publish(hw_server *s, int running) {
	int rc = 0;
	for (int i = 0; i < s->nworkers; i++) {
		hw_worker *w = &s->workers[i];
		hw_policy *p = s->policy_cur;
		atomic_fetch_add_explicit(&p->refs, 1, memory_order_relaxed);
		if (!running) {
			policy_unref(w->policy);
			w->policy = p;
			continue;
		}
		policy_msg *m = malloc(sizeof(*m));
		if (m) {
			m->w = w;
			m->p = p;
		}
		if (!m || hw_loop_post(w->loop, policy_swap_task, m) != 0) {
			free(m);
			// NOLINTNEXTLINE(clang-analyzer-unix.Malloc) -- atomic refcount (>= 2 here) not modeled by analyzer
			policy_unref(p);
			rc = -1;
		}
	}
	return rc;
}

static void policy_log(const hw_server *s, const hw_policy *p) {
	HW_INFO("policy",
	        "policy-file %s: %d allow-host, %d block-host, %d allow-port, %d block-port, %d warp-bypass-host and %d "
	        "allow-origin entries in force, the config's included",
	        s->cfg.policy_file, p->allow_hosts.count, p->block_hosts.count, p->allow_ports.count, p->block_ports.count,
	        p->warp_bypass_hosts.count, p->allow_origin_count);
}

// The policy the workers start with. Without policy-file, the config's; with it, the file must
// load, since a server that started without the lists it was given would be open where it was
// told to be shut. The file's identity is taken before it is read, so a change while it is read
// is seen by the first look.
static int policy_init(hw_server *s) {
	if (!s->cfg.policy_file[0]) {
		s->policy_cur = policy_from(&s->cfg);
		return s->policy_cur ? 0 : -1;
	}
	s->policy_seen = policy_file_id(s->cfg.policy_file);
	s->policy_tried = s->policy_seen;
	s->policy_rescan_ms = hw_now_ms() + POLICY_RESCAN_MS;
	char why[512];
	if (policy_load(s, &s->policy_cur, why, sizeof(why)) != 0) {
		HW_ERROR("config", "policy-file: %s", why);
		errno = EINVAL;
		return -1;
	}
	policy_log(s, s->policy_cur);
	return 0;
}

void server_policy_tick(hw_server *s) {
	if (!s->cfg.policy_file[0]) return;
	if (s->policy_unpublished) s->policy_unpublished = policy_publish(s, 1) != 0;
	wt_file_id now = policy_file_id(s->cfg.policy_file);
	if (!policy_file_id_same(&now, &s->policy_seen)) {
		s->policy_seen = now; // read once it has stayed so for a look
		return;
	}
	uint64_t ms = hw_now_ms();
	int changed = !policy_file_id_same(&now, &s->policy_tried);
	if (!changed && ms < s->policy_rescan_ms) return;
	s->policy_tried = now;
	s->policy_rescan_ms = ms + POLICY_RESCAN_MS;
	hw_policy *p = NULL;
	char why[512];
	if (policy_load(s, &p, why, sizeof(why)) != 0) {
		// Once per file that fails, not once a minute for the same one.
		if (changed || !s->policy_failed) HW_ERROR("policy", "policy-file: %s; the policy in force stays", why);
		s->policy_failed = 1;
		return;
	}
	s->policy_failed = 0;
	// NOLINTNEXTLINE(clang-analyzer-unix.Malloc) -- s->policy_cur holds a live refcount not modeled by analyzer
	if (policy_same(p, s->policy_cur)) {
		policy_unref(p);
		return;
	}
	policy_unref(s->policy_cur);
	s->policy_cur = p;
	s->policy_unpublished = policy_publish(s, 1) != 0;
	// NOLINTNEXTLINE(clang-analyzer-unix.Malloc) -- s->policy_cur retains a live refcount on p
	policy_log(s, p);
}

// ---------------------------------------------------------------------------------- UDP on WARP
//
// udp-warp-state is the edge router's list of the tunnels that are healthy, per address family.
// The maintenance thread looks at it once a second (one stat), reads it only when it is another
// file than last time (the router replaces it atomically, so a rewrite is a new inode), and gives
// every worker a copy of what it now means whenever that changes, by a posted task: a worker only
// ever reads its own copy, and the data path takes no lock. A file that is missing, unreadable,
// malformed or older than udp-warp-state-max-age-s means no marks at all, which is UDP as it is
// without these keys; the router rewrites the file on every probe round, so an old one means the
// router is not running.

#define WARP_STATE_MAX (64 * 1024)

typedef struct {
	hw_worker *w;
	hw_warp_state *st;
} warp_msg;

static void warp_swap_task(hw_loop *loop, void *ud) {
	(void)loop;
	warp_msg *m = ud;
	free(m->w->warp);
	m->w->warp = m->st;
	free(m);
}

// Every worker its own copy of st (NULL: unmarked): in place before the workers run, by a posted
// task after. 0, or -1 when a copy or a post failed, and the next look tries again.
static int warp_publish(hw_server *s, const hw_warp_state *st, int running) {
	hw_warp_global_set(st);
	int rc = 0;
	for (int i = 0; i < s->nworkers; i++) {
		hw_worker *w = &s->workers[i];
		hw_warp_state *copy = NULL;
		if (st) {
			copy = malloc(sizeof(*copy));
			if (!copy) {
				rc = -1;
				continue;
			}
			memcpy(copy, st, sizeof(*copy));
		}
		if (!running) {
			free(w->warp);
			w->warp = copy;
			continue;
		}
		warp_msg *m = malloc(sizeof(*m));
		if (m) {
			m->w = w;
			m->st = copy;
		}
		if (!m || hw_loop_post(w->loop, warp_swap_task, m) != 0) {
			free(m);
			free(copy);
			rc = -1;
		}
	}
	return rc;
}

// The state file into s->warp_read, or NULL there and the reason in s->warp_why.
static void warp_read_file(hw_server *s) {
	free(s->warp_read);
	s->warp_read = NULL;
	s->warp_why[0] = '\0';
	char *buf = malloc(WARP_STATE_MAX + 1);
	hw_warp_state *st = malloc(sizeof(*st));
	int fd = open(s->cfg.udp_warp_state, O_RDONLY);
	s->warp_why_code = fd < 0 && errno == ENOENT ? HW_WARP_STATUS_MISSING : HW_WARP_STATUS_UNREADABLE;
	if (!buf || !st || fd < 0) {
		snprintf(s->warp_why, sizeof(s->warp_why), "%s", strerror(!buf || !st ? ENOMEM : errno));
		goto done;
	}
	size_t len = 0;
	for (;;) {
		ssize_t n = read(fd, buf + len, WARP_STATE_MAX + 1 - len);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) {
			snprintf(s->warp_why, sizeof(s->warp_why), "%s", strerror(errno));
			goto done;
		}
		if (n == 0) break;
		len += (size_t)n;
		if (len > WARP_STATE_MAX) {
			snprintf(s->warp_why, sizeof(s->warp_why), "larger than %d bytes", WARP_STATE_MAX);
			goto done;
		}
	}
	char err[64];
	if (hw_warp_state_parse(buf, len, st, err, sizeof(err)) != 0) {
		s->warp_why_code = HW_WARP_STATUS_MALFORMED;
		snprintf(s->warp_why, sizeof(s->warp_why), "not a tunnel list (%s)", err);
		goto done;
	}
	int dropped = hw_warp_state_restrict(st, s->cfg.udp_warp_marks, s->cfg.udp_warp_mark_count);
	if (dropped > 0) {
		HW_WARN("warp", "udp-warp-state %s: %d tunnel%s with a mark not in udp-warp-marks ignored",
		        s->cfg.udp_warp_state, dropped, dropped == 1 ? "" : "s");
	}
	s->warp_read = st;
	s->warp_why_code = HW_WARP_STATUS_OK;
	st = NULL;
done:
	if (fd >= 0) close(fd);
	free(buf);
	free(st);
}

void server_warp_refresh(hw_server *s, int running) {
	const hw_server_config *cfg = &s->cfg;
	const hw_warp_state *want = NULL;
	char why[160];
	struct stat sb;
	int status;
	int64_t mtime = 0;
	if (stat(cfg->udp_warp_state, &sb) != 0) {
		status = errno == ENOENT ? HW_WARP_STATUS_MISSING : HW_WARP_STATUS_UNREADABLE;
		snprintf(why, sizeof(why), "%s", strerror(errno));
		s->warp_seen = 0;
		free(s->warp_read);
		s->warp_read = NULL;
	} else {
		mtime = (int64_t)sb.st_mtime;
		if (!s->warp_seen || (int64_t)sb.st_mtime != s->warp_mtime || (uint64_t)sb.st_ino != s->warp_ino ||
		    (uint64_t)sb.st_size != s->warp_size) {
			s->warp_seen = 1;
			s->warp_mtime = (int64_t)sb.st_mtime;
			s->warp_ino = (uint64_t)sb.st_ino;
			s->warp_size = (uint64_t)sb.st_size;
			warp_read_file(s);
		}
		long long age = (long long)time(NULL) - (long long)sb.st_mtime;
		if (!s->warp_read) {
			status = s->warp_why_code;
			snprintf(why, sizeof(why), "%s", s->warp_why);
		} else if (cfg->udp_warp_state_max_age_s > 0 && age > cfg->udp_warp_state_max_age_s) {
			status = HW_WARP_STATUS_STALE;
			snprintf(why, sizeof(why), "not rewritten for %lld s", age);
		} else {
			status = HW_WARP_STATUS_OK;
			want = s->warp_read;
		}
	}
	atomic_store_explicit(&s->warp_stat_status, status, memory_order_relaxed);
	atomic_store_explicit(&s->warp_stat_mtime, mtime, memory_order_relaxed);
	atomic_store_explicit(&s->warp_stat_n4, want ? want->n4 : 0, memory_order_relaxed);
	atomic_store_explicit(&s->warp_stat_n6, want ? want->n6 : 0, memory_order_relaxed);
	int same = want ? s->warp_given && memcmp(want, s->warp_given, sizeof(*want)) == 0 : !s->warp_given;
	if (same && s->warp_published) return;
	if (!same) {
		hw_warp_state *next = NULL;
		if (want) {
			next = malloc(sizeof(*next));
			if (!next) return; // the next look tries again
			memcpy(next, want, sizeof(*next));
			HW_INFO("warp", "udp-warp-state: UDP goes through %d IPv4 and %d IPv6 tunnel%s", want->n4, want->n6,
			        want->n6 == 1 ? "" : "s");
		} else {
			HW_WARN("warp", "udp-warp-state %s: %s; UDP streams go out unmarked", cfg->udp_warp_state, why);
		}
		free(s->warp_given);
		s->warp_given = next;
	}
	s->warp_published = warp_publish(s, s->warp_given, running) == 0;
}

// Marking takes CAP_NET_ADMIN. Without it the server still runs, and its UDP goes out unmarked, as
// it did before these keys existed: refusing to start would take the whole relay down over its
// UDP's exit address. The log says so once, loudly.
static void warp_init(hw_server *s) {
	if (s->cfg.udp_warp_mark_count == 0) return;
	atomic_store_explicit(&s->warp_stat_status, HW_WARP_STATUS_NO_MARK, memory_order_relaxed); // until the capability is shown
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	int ok = fd >= 0 && hw_sys_set_mark(fd, s->cfg.udp_warp_marks[0]) == 0;
	int e = errno;
	if (fd >= 0) close(fd);
	if (!ok) {
		HW_ERROR("warp",
		         "udp-warp-marks: this process cannot mark sockets (%s; it needs CAP_NET_ADMIN), so UDP "
		         "streams go out unmarked%s",
		         strerror(e),
		         !s->cfg.tcp_warp                  ? ""
		         : s->cfg.tcp_warp_fallback_direct ? ", and so does TCP dialled here (tcp-warp-fallback direct)"
		                                           : ", and TCP dialled here is refused (tcp-warp-fallback refuse)");
		return;
	}
	s->warp_on = 1;
	server_warp_refresh(s, 0);
}

// ---------------------------------------------------------------------------------- maintenance

// The first worker whose loop has not come round for limit_ms, or -1. A worker that is not running
// its loop (starting, stopped) is not looked at.
int server_watchdog_stale(const hw_server *s, uint64_t now, uint64_t limit) {
	for (int i = 0; i < s->nworkers; i++) {
		const hw_worker *w = &s->workers[i];
		int st = atomic_load_explicit(&w->state, memory_order_relaxed);
		if (st == HW_WORKER_STARTING || st == HW_WORKER_STOPPED) continue;
		uint64_t beat = atomic_load_explicit(&w->beat_ms, memory_order_relaxed);
		if (beat && now > beat && now - beat >= limit) return i;
	}
	return -1;
}

#define WATCHDOG_GRACE_MS 3000 // a thread that was told to crash and has not: the process ends anyway

// A worker that has stopped will not start again, and the clients it holds wait for nothing. The
// process is ended with that thread's crash report (it is told to take SIGABRT), so the log says
// where it is stuck and a service manager's Restart= brings the server back. A thread the signal
// cannot reach (in the kernel for good) gets WATCHDOG_GRACE_MS, then the process aborts here.
static void server_watchdog(hw_server *s, uint64_t now) {
	if (s->watchdog_ms) {
		if (now - s->watchdog_ms < WATCHDOG_GRACE_MS) return;
		HW_ERROR("watchdog", "the stuck worker did not take its signal; aborting");
		abort();
		_exit(134);
	}
	if (s->cfg.worker_watchdog_s > 0) {
		int i = server_watchdog_stale(s, now, (uint64_t)s->cfg.worker_watchdog_s * 1000);
		if (i >= 0) {
			uint64_t beat = atomic_load_explicit(&s->workers[i].beat_ms, memory_order_relaxed);
			HW_ERROR("watchdog",
			         "worker %d: its loop has not come round for %llu ms (worker-watchdog-s %d); ending the process "
			         "with that thread's crash report",
			         i, (unsigned long long)(now - beat), s->cfg.worker_watchdog_s);
			s->watchdog_ms = now;
			if (hw_sys_crash_thread(s->workers[i].thread) != 0) {
				abort();
				_exit(134);
			}
			return;
		}
	}
	static uint64_t last_sd_ping_ms = 0;
	if (last_sd_ping_ms == 0 || now - last_sd_ping_ms >= 5000u) {
		last_sd_ping_ms = now;
		(void)hw_sys_sd_notify("WATCHDOG=1");
	}
}

typedef struct sites_swap_msg {
	hw_worker *w;
	hw_site_table *sites;
	hw_upstream_table *upstreams;
	int swap_sites;
	int swap_upstreams;
} sites_swap_msg;

static void sites_swap_task(hw_loop *loop, void *ud) {
	(void)loop;
	sites_swap_msg *m = ud;
	hw_worker *w = m->w;
	if (m->swap_sites) {
		worker_l0_drain(w);
		worker_open_files_invalidate(w, 0);
		hw_site_table_unref_async(w->sites);
		w->sites = m->sites;
	}
	if (m->swap_upstreams) {
		hw_upstream_table_unref(w->upstreams);
		w->upstreams = m->upstreams;
	}
	free(m);
}

static void edge_tls_load_nginx_sni(hw_tls_tcp_ctx *tls_ctx, const hw_nginx_config *nc) {
	if (!tls_ctx || !nc) return;
	int loaded = 0;
	int failed = 0;
	for (int si = 0; si < nc->server_count; si++) {
		const hw_nginx_server *srv = &nc->servers[si];
		if (!srv->ssl_certificate[0] || !srv->ssl_certificate_key[0]) continue;
		for (int ni = 0; ni < srv->name_count; ni++) {
			const hw_nginx_server_name *sn = &srv->names[ni];
			if (sn->kind != HW_SNAME_EXACT || !sn->raw[0]) continue;
			if (hw_tls_tcp_ctx_add_sni_cert_file(tls_ctx, sn->raw, srv->ssl_certificate, srv->ssl_certificate_key) ==
			    0) {
				loaded++;
			} else {
				failed++;
			}
		}
	}
	if (loaded > 0 || failed > 0) {
		HW_INFO("edge", "loaded %d static TLS SNI cert%s from nginx-config (%d failed)", loaded,
		        loaded == 1 ? "" : "s", failed);
	}
}

static void edge_tls_load_wt_cert_dir(hw_tls_tcp_ctx *tls_ctx, const char *dir) {
	if (!tls_ctx || !dir || !dir[0]) return;
	size_t dir_len = strlen(dir);
	DIR *d = opendir(dir);
	if (!d) return;
	int loaded = 0;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.') continue;
		size_t n = strlen(e->d_name);
		if (n <= 4 || memcmp(e->d_name + n - 4, ".pem", 4) != 0) continue;
		size_t hlen = n - 4;
		if (hlen == 0 || hlen >= 254) continue;
		if (dir_len + 1 + n >= 1024) continue;
		char host[256];
		memcpy(host, e->d_name, hlen);
		host[hlen] = '\0';
		char path[1024];
		memcpy(path, dir, dir_len);
		path[dir_len] = '/';
		memcpy(path + dir_len + 1, e->d_name, n + 1);
		struct stat sb;
		if (stat(path, &sb) != 0 || !S_ISREG(sb.st_mode)) continue;
		if (hw_tls_tcp_ctx_add_sni_cert_file(tls_ctx, host, path, path) == 0) {
			loaded++;
		}
	}
	closedir(d);
	if (loaded > 0) {
		HW_INFO("edge", "loaded %d static TLS SNI cert%s from webtransport-cert-dir %s", loaded,
		        loaded == 1 ? "" : "s", dir);
	}
}

static uint64_t config_watch_compute_stamp(char *const *paths, int count) {
	uint64_t h = 14695981039346656037ULL;
	const uint64_t prime = 1099511628211ULL;
	for (int i = 0; i < count; i++) {
		const char *p = paths[i];
		if (!p || !p[0]) continue;
		struct stat st;
		if (stat(p, &st) == 0) {
			h = (h ^ 1ULL) * prime;
			h = (h ^ (uint64_t)st.st_dev) * prime;
			h = (h ^ (uint64_t)st.st_ino) * prime;
			h = (h ^ (uint64_t)st.st_size) * prime;
			h = (h ^ (uint64_t)st.st_mtime) * prime;
		} else {
			h *= prime;
			h *= prime;
			h *= prime;
			h *= prime;
			h *= prime;
		}
	}
	return h;
}

static void server_config_watch_free(hw_server *s) {
	if (!s) return;
	for (int i = 0; i < s->config_watch_count; i++) free(s->config_watch_paths[i]);
	free(s->config_watch_paths);
	s->config_watch_paths = NULL;
	s->config_watch_count = 0;
	s->config_watch_stamp = 0;
}

static void server_config_watch_update(hw_server *s, const hw_nginx_config *nc) {
	server_config_watch_free(s);
	if (!nc || nc->watched_path_count <= 0) return;
	char **copy = calloc((size_t)nc->watched_path_count, sizeof(*copy));
	if (!copy) return;
	int n = 0;
	for (int i = 0; i < nc->watched_path_count; i++) {
		if (!nc->watched_paths[i]) continue;
		char *dup = strdup(nc->watched_paths[i]);
		if (!dup) break;
		copy[n++] = dup;
	}
	s->config_watch_paths = copy;
	s->config_watch_count = n;
	s->config_watch_stamp = config_watch_compute_stamp(s->config_watch_paths, s->config_watch_count);
}

static void server_reload_tick(hw_server *s) {
	if (!atomic_exchange(&s->reload_req, 0)) return;
	uint64_t t0_us = hw_now_us();
	hw_site_table *next_sites = NULL;
	hw_upstream_table *next_ups = NULL;
	char rerr[512];
	wt_file_id cur_cfg;
	memset(&cur_cfg, 0, sizeof(cur_cfg));

	if (s->cfg.nginx_config[0]) {
		cur_cfg = policy_file_id(s->cfg.nginx_config);
		int roots_changed = 0;
		if (s->config_watch_count > 0) {
			uint64_t cur_stamp = config_watch_compute_stamp(s->config_watch_paths, s->config_watch_count);
			if (cur_stamp != s->config_watch_stamp) roots_changed = 1;
		}
		if (!roots_changed && s->sites_cur) {
			for (int i = 0; i < s->sites_cur->count; i++) {
				const hw_site *cs = &s->sites_cur->sites[i];
				if (!cs->root[0]) continue;
				if (strstr(cs->root, "/releases/") != NULL) {
					roots_changed = 1;
					break;
				}
				if (cs->has_root_fd && cs->root_fd >= 0) {
					struct stat fd_st, path_st;
					if (fstat(cs->root_fd, &fd_st) != 0 || stat(cs->root, &path_st) != 0 ||
					    fd_st.st_dev != path_st.st_dev || fd_st.st_ino != path_st.st_ino) {
						roots_changed = 1;
						break;
					}
				}
			}
		}
		if (!roots_changed && cur_cfg.ok && s->config_seen.ok && policy_file_id_same(&cur_cfg, &s->config_seen) &&
		    s->sites_cur) {
			// Fast path: config file itself did not change; reload V8/JS bundles in-place
			// without tearing down hw_site_table, Redis/PG pools, or C11 apps.
			static _Atomic uint64_t g_app_reload_gen = 1;
			uint64_t rgen = atomic_fetch_add_explicit(&g_app_reload_gen, 1, memory_order_relaxed);
			if (rgen == 0) rgen = atomic_fetch_add_explicit(&g_app_reload_gen, 1, memory_order_relaxed);
			int reloaded = 0, failed = 0;
			for (int i = 0; i < s->sites_cur->count; i++) {
				if (s->sites_cur->asset_cache && s->sites_cur->sites[i].name[0]) {
					hw_asset_cache_purge_site(s->sites_cur->asset_cache, s->sites_cur->sites[i].name);
				}
				if (s->sites_cur->sites[i].nextjs) {
					if (hw_nextjs_reload_bundles(s->sites_cur->sites[i].nextjs) == 0) {
						reloaded++;
					} else {
						failed++;
					}
				}
				if (s->sites_cur->sites[i].apps && hw_app_registry_count(s->sites_cur->sites[i].apps) > 0) {
					char aerr[256] = "";
					if (hw_app_registry_reload_all_gen(s->sites_cur->sites[i].apps, rgen, aerr, sizeof(aerr)) == 0) {
						reloaded++;
					} else {
						HW_ERROR("reload", "app registry reload failed for site '%s': %s", s->sites_cur->sites[i].name,
						         aerr[0] ? aerr : "unknown error");
						failed++;
					}
				}
			}
			uint64_t dt_us = hw_now_us() - t0_us;
			HW_INFO("reload", "fast bundle reload: %d isolate%s updated, %d kept previous (%.2f ms)", reloaded,
			        reloaded == 1 ? "" : "s", failed, (double)dt_us / 1000.0);
			return;
		}
		hw_nginx_config *nc = hw_nginx_config_load_file(s->cfg.nginx_config, rerr, sizeof(rerr));
		if (!nc) {
			HW_ERROR("reload", "nginx-config reload refused: %s", rerr);
			return;
		}
		if (nc->sites) {
			atomic_fetch_add_explicit(&nc->sites->refs, 1, memory_order_relaxed);
			next_sites = nc->sites;
		}
		if (nc->upstreams) {
			next_ups = hw_upstream_table_ref(nc->upstreams);
		}
		if (s->edge_tls_ctx) {
			edge_tls_load_nginx_sni(s->edge_tls_ctx, nc);
			if (s->cfg.webtransport_cert_dir[0]) {
				edge_tls_load_wt_cert_dir(s->edge_tls_ctx, s->cfg.webtransport_cert_dir);
			}
		}
		server_config_watch_update(s, nc);
		hw_nginx_config_free(nc);
		s->config_seen = cur_cfg;
	} else if (s->cfg.site_config_count > 0 || s->cfg.site_dir[0]) {
		next_sites = hw_site_table_load(&s->cfg, rerr, sizeof(rerr));
		if (!next_sites) {
			HW_ERROR("reload", "site manifests reload refused: %s", rerr);
			return;
		}
	} else {
		HW_INFO("reload", "SIGHUP received (no nginx-config or site-dir configured)");
		return;
	}

	if (next_sites) {
		hw_site_table_stop_watchers(s->sites_cur);
		hw_site_table *old_sites = s->sites_cur;
		s->sites_cur = next_sites;
		if (s->edge_disp) hw_edge_dispatcher_set_sites(s->edge_disp, s->sites_cur);
		if (s->edge_acme) {
			hw_acme_client_set_sites(s->edge_acme, next_sites);
		}
		hw_site_table_unref(old_sites);
		hw_site_table_start_watchers(s->sites_cur);
		(void)hw_sys_sd_notify("READY=1");
	}
	if (next_ups) {
		hw_upstream_table_unref(s->upstreams_cur);
		s->upstreams_cur = next_ups;
	}

	for (int i = 0; i < s->nworkers; i++) {
		sites_swap_msg *m = calloc(1, sizeof(*m));
		if (!m) continue;
		m->w = &s->workers[i];
		m->swap_sites = (next_sites != NULL);
		m->swap_upstreams = (next_ups != NULL);
		if (next_sites) {
			atomic_fetch_add_explicit(&next_sites->refs, 1, memory_order_relaxed);
			m->sites = next_sites;
		}
		if (next_ups) {
			m->upstreams = hw_upstream_table_ref(next_ups);
		}
		if (hw_loop_post(s->workers[i].loop, sites_swap_task, m) != 0) {
			hw_site_table_unref(m->sites);
			hw_upstream_table_unref(m->upstreams);
			free(m);
		}
	}
	HW_INFO("reload", "hot-reloaded %d site%s and %d upstream pool%s across %d worker%s",
	        next_sites ? next_sites->count : 0, (next_sites && next_sites->count == 1) ? "" : "s",
	        next_ups ? next_ups->count : 0, (next_ups && next_ups->count == 1) ? "" : "s", s->nworkers,
	        s->nworkers == 1 ? "" : "s");
	// Run ACME renewal checks after posting worker swaps so failing domains never stall reload.
	if (next_sites && s->edge_acme) {
		(void)hw_acme_client_check_renewals(s->edge_acme);
	}
}

#ifdef __linux__
static double read_psi_some_avg10(const char *path) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1.0;
	char buf[512];
	ssize_t n;
	do {
		n = read(fd, buf, sizeof(buf) - 1);
	} while (n < 0 && errno == EINTR);
	close(fd);
	if (n <= 0) return -1.0;
	buf[n] = '\0';
	const char *line = buf;
	while (line && *line) {
		if (memcmp(line, "some ", 5) == 0) {
			const char *nl = strchr(line, '\n');
			size_t len = nl ? (size_t)(nl - line) : strlen(line);
			const char *p = strstr(line, "avg10=");
			if (p && (size_t)(p - line) < len) return strtod(p + 6, NULL);
			return -1.0;
		}
		const char *nl = strchr(line, '\n');
		line = nl ? nl + 1 : NULL;
	}
	return -1.0;
}
#endif

static void *maint_main(void *arg) {
	hw_server *s = arg;
	void *stack = hw_sys_thread_begin("hw-maint");
	if (s->cfg.log_dir[0]) hw_log_set_event_dir(s->cfg.log_dir);
	for (;;) {
		atomic_store_explicit(&s->maint_beat_ms, hw_now_ms(), memory_order_relaxed);
		pthread_mutex_lock(&s->maint_lock);
		if (!s->maint_stop && !atomic_load_explicit(&s->reload_req, memory_order_relaxed)) {
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += 1;
			pthread_cond_timedwait(&s->maint_cond, &s->maint_lock, &ts);
		}
		int stop = s->maint_stop;
		pthread_mutex_unlock(&s->maint_lock);

		uint64_t now = hw_now_ms();
		if (now - s->maint_last_slow >= 60000 || stop) {
			s->maint_last_slow = now;
			hw_window_evict(s->conn_rate, 2 * (uint64_t)s->cfg.connection_window_s * 1000 + 120000);
			hw_window_evict(s->per_source, 120000);
			hw_window_evict(s->per_dest_sec, 120000);
			hw_window_evict(s->per_dest_min, 120000);
			hw_bandwidth_evict(s->bandwidth, 600000);
			hw_dns_cache_expire(s->dns_cache);
			if (s->reputation) {
				hw_reputation_decay(s->reputation);
				hw_reputation_evict(s->reputation);
			}
#ifdef __GLIBC__
			if (!stop) (void)malloc_trim(0);
#endif
#ifdef __linux__
			double io_psi = read_psi_some_avg10("/proc/pressure/io");
			double mem_psi = read_psi_some_avg10("/proc/pressure/memory");
			if (io_psi >= 15.0 || mem_psi >= 15.0) {
				HW_WARN("io_stall", "resource bog detected: io_psi_avg10=%.2f mem_psi_avg10=%.2f",
				        io_psi >= 0 ? io_psi : 0.0, mem_psi >= 0 ? mem_psi : 0.0);
			}
#endif
		}
		// Reputation save on its own cadence.
		if (s->reputation && s->cfg.reputation.save_interval_s > 0) {
			if (now - s->maint_last_save >= (uint64_t)s->cfg.reputation.save_interval_s * 1000 || stop) {
				s->maint_last_save = now;
				if (hw_reputation_save(s->reputation) != 0) {
					HW_WARN("reputation", "save to %s: %s", s->cfg.reputation.store_path, strerror(errno));
				}
			}
		}
		// Prune expired log files once per hour (and on startup) so old logs never fill disk.
		if (!stop && s->cfg.log_retention_days > 0 &&
		    (s->maint_last_log_prune == 0 || now - s->maint_last_log_prune >= 3600000ULL)) {
			s->maint_last_log_prune = now;
			int pruned = hw_log_prune_dir(s->cfg.log_dir, s->cfg.log_retention_days);
			if (pruned > 0) {
				HW_INFO("log", "pruned %d expired log file(s) older than %d day(s) in %s", pruned,
				        s->cfg.log_retention_days, s->cfg.log_dir);
			}
		}
		if (s->warp_on && !stop) server_warp_refresh(s, 1);
		if (!stop) server_policy_tick(s);
		if (!stop) server_reload_tick(s);
		if (!stop) vlan_maint_tick(s);
		if (!stop) wt_cert_tick(s, 1);
		if (!stop) {
			uint64_t cur = 0, max = 0;
			if (hw_sys_memory(&cur, &max) == 0) {
				atomic_store_explicit(&s->memory_current, cur, memory_order_relaxed);
				atomic_store_explicit(&s->memory_max, max, memory_order_relaxed);
			}
			server_watchdog(s, now);
			if (atomic_load_explicit(&s->draining, memory_order_acquire) &&
			    now >= atomic_load_explicit(&s->drain_deadline_ms, memory_order_relaxed) + DRAIN_GRACE_MS) {
				HW_WARN("server", "drain: past its time and a worker still has connections; stopping");
				hw_server_stop(s);
			}
		}
		if (stop) {
			atomic_store_explicit(&s->maint_beat_ms, 0, memory_order_relaxed);
			hw_sys_thread_end(stack);
			return NULL;
		}
	}
}

// ---------------------------------------------------------------------------------- lifecycle

// The queue budget is how the server keeps its memory bounded by pausing, never closing. A cgroup
// limit under it (a unit's MemoryMax=, a container's) is the kernel's OOM killer arriving first,
// which ends every client at once and reads as a crash of this server. So under a memory.max,
// server-queue-max is held to half of it; the other half is for what the budget does not count:
// the sockets' kernel buffers, the relay pipes, the connections' own buffers.
static void server_memory_fit(hw_server *s) {
	uint64_t cur = 0, max = 0;
	if (hw_sys_memory(&cur, &max) != 0) return;
	atomic_store_explicit(&s->memory_current, cur, memory_order_relaxed);
	atomic_store_explicit(&s->memory_max, max, memory_order_relaxed);
	if (max == 0) return;
	hw_server_config *cfg = &s->cfg;
	uint64_t half = max / 2;
	const unsigned long long mib = 1024 * 1024;
	if (cfg->server_queue_max == 0) {
		HW_WARN("server",
		        "server-queue-max is 0 (no limit) under a cgroup memory.max of %llu MiB: the kernel's OOM killer, "
		        "not the queue budget, decides when the queues are too long",
		        (unsigned long long)max / mib);
		return;
	}
	if (cfg->server_queue_max > half) {
		HW_INFO("server",
		        "server-queue-max %llu MiB capped to %llu MiB: half of this cgroup's memory.max (%llu MiB), so "
		        "the queue budget pauses clients before the kernel kills the process",
		        (unsigned long long)cfg->server_queue_max / mib, (unsigned long long)half / mib,
		        (unsigned long long)max / mib);
		cfg->server_queue_max = half;
	}
	if (cfg->server_queue_max_per_ip > cfg->server_queue_max) cfg->server_queue_max_per_ip = cfg->server_queue_max;
}

static int build_limiters(hw_server *s) {
	const hw_server_config *cfg = &s->cfg;
	if (cfg->connections_limit_per_ip > 0 && cfg->connection_window_s > 0) {
		s->conn_rate = hw_window_new(cfg->connections_limit_per_ip, (uint64_t)cfg->connection_window_s * 1000);
		if (!s->conn_rate) return -1;
	}
	if (cfg->bandwidth_limit_kbps > 0) {
		uint64_t rate = (uint64_t)cfg->bandwidth_limit_kbps * 1000 / 8;
		s->bandwidth = hw_bandwidth_new(rate);
		if (!s->bandwidth) return -1;
		s->bw_quantum = (size_t)HW_MAX(HW_MIN(rate / 100, 64 * 1024), 1);
	}
	if (cfg->server_queue_max > 0 || cfg->server_queue_max_per_ip > 0) {
		s->queue_budget = hw_budget_new(cfg->server_queue_max, cfg->server_queue_max_per_ip);
		if (!s->queue_budget) return -1;
	}
	if (cfg->udp_recv_buffer > 0 && (cfg->udp_recv_buffer_total > 0 || cfg->udp_recv_buffer_per_ip > 0)) {
		s->udp_buffer_budget = hw_budget_new(cfg->udp_recv_buffer_total, cfg->udp_recv_buffer_per_ip);
		if (!s->udp_buffer_budget) return -1;
	}
	if (cfg->flood.enabled) {
		const hw_flood_config *f = &cfg->flood;
		if (f->max_connects_per_source_per_second > 0) {
			s->per_source = hw_window_new(f->max_connects_per_source_per_second, 1000);
			if (!s->per_source) return -1;
		}
		if (f->max_connects_per_dest_per_second > 0) {
			s->per_dest_sec = hw_window_new(f->max_connects_per_dest_per_second, 1000);
			if (!s->per_dest_sec) return -1;
		}
		if (f->max_connects_per_dest_per_minute > 0) {
			s->per_dest_min = hw_window_new(f->max_connects_per_dest_per_minute, 60000);
			if (!s->per_dest_min) return -1;
		}
		hw_semaphore_init(&s->in_flight_syns, f->max_in_flight_syns);
		hw_semaphore_init(&s->connections, f->max_concurrent_connections);
		if (f->max_in_flight_syns_per_ip > 0) {
			s->syns_per_ip = hw_gauge_new(f->max_in_flight_syns_per_ip);
			if (!s->syns_per_ip) return -1;
		}
		if (f->max_concurrent_connections_per_ip > 0) {
			s->conns_per_ip = hw_gauge_new(f->max_concurrent_connections_per_ip);
			if (!s->conns_per_ip) return -1;
		}
		if (f->max_handshakes_per_ip > 0) {
			s->heads_per_ip = hw_gauge_new(f->max_handshakes_per_ip);
			if (!s->heads_per_ip) return -1;
		}
	} else {
		hw_semaphore_init(&s->in_flight_syns, 0);
		hw_semaphore_init(&s->connections, 0);
	}
	if (cfg->reputation_enabled) {
		s->reputation = hw_reputation_new(&cfg->reputation);
		if (!s->reputation) return -1;
		if (hw_reputation_load(s->reputation) != 0) {
			HW_WARN("reputation", "load from %s: %s", cfg->reputation.store_path, strerror(errno));
		}
	}
	return 0;
}

static void acme_invalidate_wt_cb(void *ud, const char *domain) {
	hw_wt_sni_cache_invalidate((hw_wt_sni_cache *)ud, domain);
}

static void tls_tcp_seed_wt_sni_cb(void *ud, const char *sni, hw_cached_cert *cert) {
	hw_wt_sni_cache_seed((hw_wt_sni_cache *)ud, sni, cert);
}

static void cert_cache_pubsub_invalidate_cb(void *ud, const char *domain) {
	hw_server *s = (hw_server *)ud;
	if (!s) return;
	if (s->edge_tls_ctx) hw_tls_tcp_ctx_invalidate_sni(s->edge_tls_ctx, domain);
	if (s->wt_sni_cache) hw_wt_sni_cache_invalidate(s->wt_sni_cache, domain);
}

hw_server *hw_server_new(const hw_server_config *cfg) {
	char err[256];
	if (hw_server_config_validate(cfg, err, sizeof(err)) != 0) {
		HW_ERROR("config", "%s", err);
		errno = EINVAL;
		return NULL;
	}
	hw_server *s = calloc(1, sizeof(*s));
	if (!s) return NULL;
	s->cfg = *cfg;
	if (egress_pool_parse(s->cfg.egress_source_pool, s->cfg.egress_sources, &s->cfg.egress_source_count, err,
	                      sizeof(err)) != 0) {
		free(s);
		errno = EINVAL;
		return NULL;
	}
	s->self_addr_count = 0;
	for (int i = 0; i < cfg->self_ip_count && s->self_addr_count < HW_MAX_SELF_IPS; i++) {
		socklen_t sl = 0;
		if (hw_addr_parse(cfg->self_ips[i], 80, &s->self_addrs[s->self_addr_count], &sl) == 1) {
			s->self_addr_count++;
		}
	}
	s->started_ms = hw_now_ms();
	pthread_mutex_init(&s->maint_lock, NULL);
	pthread_cond_init(&s->maint_cond, NULL);
	hw_nginx_config *startup_nc = NULL;
	hw_log_set_level(cfg->log_level);
	s->nworkers = cfg->workers > 0 ? cfg->workers : hw_sys_cpu_count();
	if (s->nworkers < 1) s->nworkers = 1;
	size_t workers_bytes = (size_t)s->nworkers * sizeof(*s->workers);
	void *workers_mem = hw_sys_aligned_alloc(_Alignof(hw_worker), workers_bytes);
	if (!workers_mem) goto fail;
	memset(workers_mem, 0, workers_bytes);
	s->workers = workers_mem;

	if (proxy_config_parse(cfg->proxy, &s->proxy, err, sizeof(err)) != 0) goto fail;
	if (proxy_config_resolve(&s->proxy) != 0) {
		// The host is not named: the proxy setting may hold credentials, and it is never echoed.
		HW_ERROR("proxy", "cannot resolve the proxy's host (not shown: the proxy setting may hold a secret)");
		goto fail;
	}
	if (cfg->proxy_client_key_secret[0]) {
		s->client_key_secret_len = strlen(cfg->proxy_client_key_secret);
		memcpy(s->client_key_secret, cfg->proxy_client_key_secret, s->client_key_secret_len);
	} else if (cfg->proxy_client_key) {
		s->client_key_secret_len = 32;
		if (hw_sys_random(s->client_key_secret, s->client_key_secret_len) != 0) {
			HW_ERROR("server", "proxy-client-key: no random bytes for its secret");
			goto fail;
		}
		HW_INFO("server", "proxy-client-key: no proxy-client-key-secret, so client keys change with every start");
	}
	server_memory_fit(s);
	if (build_limiters(s) != 0) goto fail;
	if (policy_init(s) != 0) goto fail;
	int acme_enabled = 0;
	char acme_dir[256] = {0};
	char acme_email[128] = {0};
	if (cfg->nginx_config[0]) {
		s->config_seen = policy_file_id(cfg->nginx_config);
		char nerr[512];
		hw_nginx_config *nc = hw_nginx_config_load_file(cfg->nginx_config, nerr, sizeof(nerr));
		if (!nc) {
			HW_ERROR("config", "nginx-config: %s", nerr);
			errno = EINVAL;
			goto fail;
		}
		startup_nc = nc;
		server_config_watch_update(s, nc);
		if (nc->sites && nc->sites->count > 0) {
			atomic_fetch_add_explicit(&nc->sites->refs, 1, memory_order_relaxed);
			hw_site_table_unref(s->sites_cur);
			s->sites_cur = nc->sites;
			HW_INFO("site", "loaded %d server block%s from %s", nc->sites->count, nc->sites->count == 1 ? "" : "s",
			        cfg->nginx_config);
		}
		if (nc->upstreams && nc->upstreams->count > 0) {
			hw_upstream_table_unref(s->upstreams_cur);
			s->upstreams_cur = hw_upstream_table_ref(nc->upstreams);
		}
		const hw_nginx_redis_ssl *rssl = nc->redis_ssl.enabled ? &nc->redis_ssl : NULL;
		if (!rssl) {
			for (int si = 0; si < nc->server_count; si++) {
				if (nc->servers[si].redis_ssl.enabled) {
					rssl = &nc->servers[si].redis_ssl;
					break;
				}
			}
		}
		if (rssl && rssl->enabled && rssl->url[0]) {
			hw_cert_cache_config cc;
			hw_cert_cache_config_defaults(&cc);
			snprintf(cc.redis.url, sizeof(cc.redis.url), "%s", rssl->url);
			if (rssl->key_prefix[0]) {
				snprintf(cc.key_pattern, sizeof(cc.key_pattern), "%.*s%%s:latest", (int)(sizeof(cc.key_pattern) - 12),
				         rssl->key_prefix);
				snprintf(cc.acme_key_pattern, sizeof(cc.acme_key_pattern), "%.*schallenge:%%s",
				         (int)(sizeof(cc.acme_key_pattern) - 15), rssl->key_prefix);
			}
			snprintf(cc.fallback_key_pattern, sizeof(cc.fallback_key_pattern), "auto-ssl:%%s:latest");
			if (rssl->pubsub[0]) {
				snprintf(cc.invalidation_channel, sizeof(cc.invalidation_channel), "%s", rssl->pubsub);
			}
			s->edge_cert_cache = hw_cert_cache_new(&cc);
			if (s->edge_cert_cache) {
				hw_cert_cache_set_invalidate_cb(s->edge_cert_cache, cert_cache_pubsub_invalidate_cb, s);
			}
			hw_redis_config rc;
			hw_redis_config_defaults(&rc);
			if (hw_redis_parse_url(rssl->url, &rc) == 0) {
				s->edge_redis = hw_redis_new(&rc);
				if (s->edge_redis) {
					hw_byod_config bcfg;
					hw_byod_config_defaults(&bcfg);
					s->edge_byod = hw_byod_router_new(s->edge_redis, &bcfg);
				}
				if (rssl->acme) {
					// Dedicated Redis handle for background ACME so ACME locks never block TLS SNI / BYOD.
					s->edge_acme_redis = hw_redis_new(&rc);
				}
			}
			if (rssl->acme) {
				acme_enabled = 1;
				snprintf(acme_dir, sizeof(acme_dir), "%s", rssl->acme_directory);
				snprintf(acme_email, sizeof(acme_email), "%s", rssl->acme_email);
			}
		}
	}
	if (cfg->site_config_count > 0 || cfg->site_dir[0]) {
		char serr[512];
		hw_site_table *loaded_sites = hw_site_table_load(cfg, serr, sizeof(serr));
		if (!loaded_sites) {
			HW_ERROR("config", "site manifests: %s", serr);
			errno = EINVAL;
			goto fail;
		}
		hw_site_table_unref(s->sites_cur);
		s->sites_cur = loaded_sites;
		// Merge any transparent-domain entries declared in site manifests into the live policy.
		for (int i = 0; i < s->sites_cur->count; i++) {
			const hw_hostlist *td = &s->sites_cur->sites[i].transparent_domains;
			for (int j = 0; j < td->count; j++) {
				(void)hw_hostlist_add(&s->policy_cur->transparent_domains, td->pool + td->off[j]);
			}
		}
		HW_INFO("site", "loaded %d site manifest%s", s->sites_cur->count, s->sites_cur->count == 1 ? "" : "s");
	}
	if (webclient_page_build(s) != 0) goto fail;
	s->window = server_ingress_window(cfg);
	s->upload_credit_window = server_upload_credit_window(cfg);
	if (cfg->upload_credit && cfg->enable_v2 && !s->upload_credit_window) {
		HW_INFO("server",
		        "upload-credit not offered: stream-queue-max %zu has no room for a window beside a %zu-byte packet",
		        cfg->stream_queue_max, cfg->max_message_size);
	}
	s->client_rcvbuf = server_client_rcvbuf(cfg);
	if (s->window < cfg->buffer_remaining) {
		HW_WARN("server",
		        "buffer-remaining %u capped to %u: a window of %zu-byte packets must fit in stream-queue-max %zu "
		        "(raise stream-queue-max or lower max-message-size to advertise the full window)",
		        cfg->buffer_remaining, s->window, cfg->max_message_size - HW_WISP_HEADER_LEN, cfg->stream_queue_max);
	}

	s->dns_cache = hw_dns_cache_new((uint32_t)cfg->dns_ttl_s, (uint32_t)cfg->dns_negative_ttl_s, 0);

	hw_resolver_config rc;
	memset(&rc, 0, sizeof(rc));
	rc.threads = cfg->resolver_threads;
	rc.timeout_ms = cfg->dns_timeout_ms;
	rc.max_pending_per_key = cfg->max_pending_lookups_per_ip;
	rc.order = cfg->dns_order;
	rc.cache = s->dns_cache;
	// Every entry parses and there are no more than the resolver holds: validation saw to it.
	for (int i = 0; i < cfg->dns_server_count; i++) {
		if (hw_addr_parse_endpoint(cfg->dns_servers[i], 53, &rc.servers[i], &rc.server_lens[i]) != 0) {
			errno = EINVAL;
			goto fail;
		}
		rc.nservers++;
	}
	s->resolver = hw_resolver_new(&rc);
	if (!s->resolver) goto fail;
	// Hashed passwords are checked on threads of their own (auth.c); a server with none has no use
	// for them.
	for (int i = 0; i < cfg->password_user_count && !s->auth; i++) {
		if (cfg->password_users[i].pass[0] != '$') continue;
		s->auth = auth_new();
		if (!s->auth) goto fail;
	}
	if (s->policy_cur->transparent_domains.count > 0 || cfg->transparent_backend[0]) {
		// Ensure all major ad-network / SSP / GPT / GA4 domains are included whenever 0xE5 transparent HTTP is active.
		(void)hw_reviq_apply_default_domains(&s->policy_cur->transparent_domains);
		if (thttp_has_h3()) {
			s->thttp = thttp_new(cfg);
			if (!s->thttp) goto fail;
		} else {
			HW_WARN("thttp", "transparent-domain configured, but this binary was built without libcurl; 0xE5 disabled");
		}
	}

	if (cfg->vlan) {
		s->vlan = vlan_new(s);
		if (!s->vlan) goto fail;
	}

	if (cfg->https_port > 0) {
		hw_tls_tcp_config tc;
		hw_tls_tcp_config_defaults(&tc);
		tc.cert_cache = s->edge_cert_cache;
		tc.redis = s->edge_redis;
		tc.redis_key_pattern = "auto-ssl:%s:latest";
		if (cfg->webtransport_cert[0] && cfg->webtransport_key[0]) {
			tc.cert_file = cfg->webtransport_cert;
			tc.key_file = cfg->webtransport_key;
		}
		s->edge_tls_ctx = hw_tls_tcp_ctx_new(&tc);
		if (!s->edge_tls_ctx) {
			HW_ERROR("edge", "failed to initialize OpenSSL TCP TLS context");
			errno = EINVAL;
			goto fail;
		}
		if (startup_nc) edge_tls_load_nginx_sni(s->edge_tls_ctx, startup_nc);
		if (cfg->webtransport_cert_dir[0]) edge_tls_load_wt_cert_dir(s->edge_tls_ctx, cfg->webtransport_cert_dir);
	}
	if (startup_nc) {
		hw_nginx_config_free(startup_nc);
		startup_nc = NULL;
	}

	s->port = cfg->port;
	s->https_port_bound = cfg->https_port;
	for (int i = 0; i < s->nworkers; i++) {
		// The first worker may pick an ephemeral port; the rest join it with SO_REUSEPORT.
		if (worker_init(s, &s->workers[i], i, s->port) != 0) {
			int saved = errno;
			for (int j = 0; j <= i; j++) worker_destroy(&s->workers[j]);
			errno = saved;
			goto fail;
		}
	}
	if (s->nworkers > 1) {
		(void)hw_sys_attach_tcp_reuseport_cpu(s->workers[0].listen_fd, s->nworkers);
		if (s->workers[0].tls_listen_fd >= 0) {
			(void)hw_sys_attach_tcp_reuseport_cpu(s->workers[0].tls_listen_fd, s->nworkers);
		}
	}
	policy_publish(s, 0); // in place: it cannot fail
	if (s->sites_cur) {
		for (int i = 0; i < s->nworkers; i++) {
			atomic_fetch_add_explicit(&s->sites_cur->refs, 1, memory_order_relaxed);
			s->workers[i].sites = s->sites_cur;
		}
	}
	if (s->upstreams_cur) {
		for (int i = 0; i < s->nworkers; i++) {
			s->workers[i].upstreams = hw_upstream_table_ref(s->upstreams_cur);
		}
	}
	warp_init(s);
	if (wt_listener_init(s) != 0) {
		for (int i = 0; i < s->nworkers; i++) {
			wt_worker_free(&s->workers[i]);
			worker_destroy(&s->workers[i]);
		}
		free(s->warp_read);
		free(s->warp_given);
		wt_cert_free(s->wt_cert_cur);
		wt_hosts_unref(s->wt_hosts_cur);
		errno = EINVAL;
		goto fail;
	}
	if (s->edge_tls_ctx && s->wt_sni_cache) {
		hw_tls_tcp_ctx_set_sni_seed_cb(s->edge_tls_ctx, tls_tcp_seed_wt_sni_cb, s->wt_sni_cache);
	}
	// Unified C11 edge listeners (TCP :80 HTTP/ACME, TCP :443 TLS 1.2/1.3 SNI, TCP :8080 SNI split).
	if (cfg->http_port > 0 || cfg->https_port > 0) {
		hw_dos_config dc;
		hw_dos_config_defaults(&dc);
		dc.enabled = 1;
		s->edge_dos = hw_dos_shield_new(&dc);
		s->edge_cdn = hw_cdn_cache_new(64ULL * 1024ULL * 1024ULL, 4096);
		s->edge_disp = calloc(1, sizeof(*s->edge_disp));
		if (s->edge_disp) {
			hw_edge_dispatcher_init(s->edge_disp);
			hw_edge_dispatcher_set_sites(s->edge_disp, s->sites_cur);
			s->edge_disp->cert_cache = s->edge_cert_cache;
			s->edge_disp->cdn = s->edge_cdn;
			s->edge_disp->byod = s->edge_byod;
		}
		if (acme_enabled && s->edge_cert_cache) {
			hw_acme_config ac;
			hw_acme_config_defaults(&ac);
			if (acme_dir[0]) snprintf(ac.directory_url, sizeof(ac.directory_url), "%s", acme_dir);
			if (acme_email[0]) snprintf(ac.contact_email, sizeof(ac.contact_email), "%s", acme_email);
			ac.cert_cache = s->edge_cert_cache;
			ac.redis = s->edge_acme_redis ? s->edge_acme_redis : s->edge_redis;
			ac.sites = s->sites_cur;
			ac.tls_ctx = s->edge_tls_ctx;
			for (int i = 0; i < cfg->self_ip_count && ac.expected_ip_count < HW_ACME_MAX_SELF_IPS; i++) {
				snprintf(ac.expected_ips[ac.expected_ip_count++], sizeof(ac.expected_ips[0]), "%s", cfg->self_ips[i]);
			}
			if (s->wt_sni_cache) {
				ac.on_cert_ready = acme_invalidate_wt_cb;
				ac.on_cert_ready_ud = s->wt_sni_cache;
			}
			s->edge_acme = hw_acme_client_new(&ac);
			if (!s->edge_acme) {
				HW_WARN("acme", "failed to initialize ACME v2 HTTP-01 client");
			} else {
				if (s->edge_disp) s->edge_disp->acme = s->edge_acme;
				if (s->edge_tls_ctx) hw_tls_tcp_ctx_set_acme(s->edge_tls_ctx, s->edge_acme);
			}
		}
		if (cfg->http_port > 0) {
			hw_tls_edge_bridge_config bc;
			memset(&bc, 0, sizeof(bc));
			snprintf(bc.bind_host, sizeof(bc.bind_host), "%.*s", (int)(sizeof(bc.bind_host) - 1), cfg->host);
			bc.http_port = cfg->http_port;
			bc.https_port = 0; // handled natively per-worker via w->tls_listen_fd
			bc.backend_port = s->port;
			bc.tls_ctx = s->edge_tls_ctx;
			bc.disp = s->edge_disp;
			bc.dos = s->edge_dos;
			for (int i = 0; i < cfg->self_ip_count && bc.self_ip_count < 16; i++) {
				snprintf(bc.self_ips[bc.self_ip_count++], sizeof(bc.self_ips[0]), "%s", cfg->self_ips[i]);
			}
			s->edge_bridge = hw_tls_edge_bridge_start(&bc);
			if (!s->edge_bridge) {
				HW_ERROR("edge", "failed to start TCP HTTP/80 edge bridge");
				errno = EADDRINUSE;
				goto fail;
			}
		}
	} else if (acme_enabled && s->edge_cert_cache) {
		hw_acme_config ac;
		hw_acme_config_defaults(&ac);
		if (acme_dir[0]) snprintf(ac.directory_url, sizeof(ac.directory_url), "%s", acme_dir);
		if (acme_email[0]) snprintf(ac.contact_email, sizeof(ac.contact_email), "%s", acme_email);
		ac.cert_cache = s->edge_cert_cache;
		ac.redis = s->edge_redis;
		ac.sites = s->sites_cur;
		if (s->wt_sni_cache) {
			ac.on_cert_ready = acme_invalidate_wt_cb;
			ac.on_cert_ready_ud = s->wt_sni_cache;
		}
		s->edge_acme = hw_acme_client_new(&ac);
		if (!s->edge_acme) HW_WARN("acme", "failed to initialize ACME v2 HTTP-01 client");
	}
	if (cfg->webtransport && !s->edge_dos) {
		hw_dos_config dc;
		hw_dos_config_defaults(&dc);
		dc.enabled = 1;
		s->edge_dos = hw_dos_shield_new(&dc);
	}
	if (cfg->stream_sni_port > 0) {
		hw_stream_sni_config sc;
		hw_stream_sni_config_defaults(&sc);
		if (cfg->host[0]) {
			snprintf(sc.bind_host, sizeof(sc.bind_host), "%.*s", (int)(sizeof(sc.bind_host) - 1), cfg->host);
		}
		sc.bind_port = cfg->stream_sni_port;
		if (cfg->stream_sni_default[0]) {
			const char *colon = strrchr(cfg->stream_sni_default, ':');
			if (colon && colon > cfg->stream_sni_default) {
				size_t hl = (size_t)(colon - cfg->stream_sni_default);
				if (hl >= sizeof(sc.default_host)) hl = sizeof(sc.default_host) - 1;
				memcpy(sc.default_host, cfg->stream_sni_default, hl);
				sc.default_host[hl] = '\0';
				sc.default_port = (uint16_t)strtol(colon + 1, NULL, 10);
			}
		}
		for (int i = 0; i < cfg->stream_sni_route_count; i++) {
			const char *eq = strchr(cfg->stream_sni_routes[i], '=');
			const char *colon = eq ? strrchr(eq + 1, ':') : NULL;
			if (eq && colon && colon > eq + 1) {
				char sni_name[128], thost[64];
				size_t sl = (size_t)(eq - cfg->stream_sni_routes[i]);
				if (sl >= sizeof(sni_name)) sl = sizeof(sni_name) - 1;
				memcpy(sni_name, cfg->stream_sni_routes[i], sl);
				sni_name[sl] = '\0';
				size_t hl = (size_t)(colon - (eq + 1));
				if (hl >= sizeof(thost)) hl = sizeof(thost) - 1;
				memcpy(thost, eq + 1, hl);
				thost[hl] = '\0';
				(void)hw_stream_sni_config_add_route(&sc, sni_name, thost, (uint16_t)strtol(colon + 1, NULL, 10));
			}
		}
		s->edge_stream_sni = hw_stream_sni_start(&sc);
		if (!s->edge_stream_sni) {
			HW_ERROR("edge", "failed to start TCP stream SNI splitter on port %u", cfg->stream_sni_port);
			errno = EADDRINUSE;
			goto fail;
		}
	}
	if (cfg->local_runtime || (getenv("HOLYWISP_LOCAL_RUNTIME") && getenv("HOLYWISP_LOCAL_RUNTIME")[0] == '1')) {
		hw_runtime_ctrl_cfg rcc;
		memset(&rcc, 0, sizeof(rcc));
		rcc.http_port = s->port;
		rcc.wt_port = s->wt_port;
		rcc.has_vlan = s->vlan != NULL;
		rcc.has_thttp = s->thttp != NULL;
		s->runtime_ctrl = hw_runtime_ctrl_new(&rcc);
	}
	hw_wispbaby_bind_server(s);
	return s;
fail: {
	int saved = errno;
	hw_nginx_config_free(startup_nc);
	hw_resolver_free(s->resolver);
	auth_free(s->auth);
	thttp_free(s->thttp);
	vlan_free(s->vlan);
	hw_dns_cache_free(s->dns_cache);
	hw_window_free(s->conn_rate);
	hw_window_free(s->per_source);
	hw_window_free(s->per_dest_sec);
	hw_window_free(s->per_dest_min);
	hw_bandwidth_free(s->bandwidth);
	hw_gauge_free(s->syns_per_ip);
	hw_gauge_free(s->conns_per_ip);
	hw_gauge_free(s->heads_per_ip);
	hw_budget_free(s->queue_budget);
	hw_budget_free(s->udp_buffer_budget);
	hw_reputation_free(s->reputation);
	hw_stream_sni_stop(s->edge_stream_sni);
	hw_runtime_ctrl_free(s->runtime_ctrl);
	hw_tls_edge_bridge_stop(s->edge_bridge);
	hw_dos_shield_free(s->edge_dos);
	hw_acme_client_free(s->edge_acme);
	hw_redis_free(s->edge_acme_redis);
	hw_wt_sni_cache_free(s->wt_sni_cache);
	hw_tls_tcp_ctx_free(s->edge_tls_ctx);
	hw_edge_dispatcher_destroy(s->edge_disp);
	free(s->edge_disp);
	hw_cdn_cache_free(s->edge_cdn);
	hw_byod_router_free(s->edge_byod);
	hw_redis_free(s->edge_redis);
	hw_cert_cache_free(s->edge_cert_cache);
	policy_unref(s->policy_cur);
	hw_site_table_unref(s->sites_cur);
	hw_upstream_table_unref(s->upstreams_cur);
	server_config_watch_free(s);
	pthread_mutex_destroy(&s->maint_lock);
	pthread_cond_destroy(&s->maint_cond);
	free(s->webclient_page);
	hw_sys_aligned_free(s->workers);
	free(s);
	errno = saved ? saved : EINVAL;
	return NULL;
}
}

uint16_t hw_server_port(const hw_server *s) {
	return s->port;
}

uint16_t hw_server_wt_port(const hw_server *s) {
	return s->wt_port;
}

void hw_server_wt_renew(hw_server *s) {
	if (!s->cfg.webtransport || s->cfg.webtransport_cert[0]) return;
	s->wt_renew = 1;
	pthread_mutex_lock(&s->maint_lock);
	pthread_cond_signal(&s->maint_cond);
	pthread_mutex_unlock(&s->maint_lock);
}

hw_reputation *hw_server_reputation(const hw_server *s) {
	return s->reputation;
}

int hw_server_start(hw_server *s) {
	if (s->started) return 0;
	hw_wispbaby_bind_server(s);
	signal(SIGPIPE, SIG_IGN);
	s->started = 1;
	if (pthread_create(&s->maint_thread, NULL, maint_main, s) == 0) s->maint_started = 1;
	pthread_attr_t wattr;
	int have_wattr = (pthread_attr_init(&wattr) == 0);
	if (have_wattr) {
		// macOS defaults worker pthreads to a 512 KiB stack, which can overflow when -O3 inlines
		// HTTP request parsing (hw_http_request) alongside static-site / header-normalizer frames.
		(void)pthread_attr_setstacksize(&wattr, 2u * 1024u * 1024u);
	}
	for (int i = 0; i < s->nworkers; i++) {
		hw_worker *w = &s->workers[i];
		if (pthread_create(&w->thread, have_wattr ? &wattr : NULL, worker_main, w) != 0) {
			HW_ERROR("server", "pthread_create: %s", strerror(errno));
			if (have_wattr) pthread_attr_destroy(&wattr);
			hw_server_stop(s);
			return -1;
		}
		w->thread_started = 1;
	}
	if (have_wattr) pthread_attr_destroy(&wattr);
	hw_site_table_start_watchers(s->sites_cur);
	(void)hw_sys_sd_notify("READY=1");
	HW_INFO("server", "listening on %s:%u with %d worker%s%s%s", s->cfg.host[0] ? s->cfg.host : "*", s->port,
	        s->nworkers, s->nworkers == 1 ? "" : "s", s->cfg.flood.enabled ? ", flood protection on" : "",
	        s->reputation ? ", reputation on" : "");
	if (s->cfg.egress_source_count > 0) {
		char list[320];
		size_t at = 0;
		list[0] = '\0';
		for (int i = 0; i < s->cfg.egress_source_count && at + 20 < sizeof(list); i++) {
			struct in_addr a;
			a.s_addr = s->cfg.egress_sources[i];
			char ipbuf[INET_ADDRSTRLEN] = "";
			(void)inet_ntop(AF_INET, &a, ipbuf, sizeof(ipbuf));
			int w = snprintf(list + at, sizeof(list) - at, "%s%s", i ? "," : "", ipbuf);
			if (w > 0) at += (size_t)w;
		}
		HW_INFO("server", "egress source pinned per connection, %d address%s: %s", s->cfg.egress_source_count,
		        s->cfg.egress_source_count == 1 ? "" : "es", list);
	}
	return 0;
}

static void server_join(hw_server *s) {
	for (int i = 0; i < s->nworkers; i++) {
		hw_worker *w = &s->workers[i];
		if (w->thread_started) {
			pthread_join(w->thread, NULL);
			w->thread_started = 0;
		}
	}
}

int hw_server_run(hw_server *s) {
	int r = hw_server_start(s);
	if (r != 0) return r;
	server_join(s);
	return atomic_load_explicit(&s->failed, memory_order_relaxed) ? -1 : 0;
}

void hw_server_stop(hw_server *s) {
	if (atomic_exchange(&s->stopped, 1)) return;
	hw_site_table_stop_watchers(s->sites_cur);
	for (int i = 0; i < s->nworkers; i++) hw_loop_stop(s->workers[i].loop);
	pthread_mutex_lock(&s->maint_lock);
	s->maint_stop = 1;
	pthread_cond_signal(&s->maint_cond);
	pthread_mutex_unlock(&s->maint_lock);
}

void hw_server_reload(hw_server *s) {
	if (!s) return;
	atomic_store_explicit(&s->reload_req, 1, memory_order_release);
	pthread_mutex_lock(&s->maint_lock);
	pthread_cond_signal(&s->maint_cond);
	pthread_mutex_unlock(&s->maint_lock);
}

// Logs a shutdown phase that took long enough to matter: systemd's TimeoutStopSec starts counting at
// SIGTERM, and the drain already spends drain-timeout-s of it, so a slow free here is what turns a
// clean stop into a SIGKILL of the whole cgroup.
static void free_phase(const char *what, uint64_t *mark) {
	uint64_t now = hw_now_ms();
	if (now - *mark >= 250) HW_WARN("server", "shutdown: %s took %llu ms", what, (unsigned long long)(now - *mark));
	*mark = now;
}

void hw_server_free(hw_server *s) {
	if (!s) return;
	uint64_t mark = hw_now_ms();
	hw_server_stop(s);
	server_join(s);
	free_phase("worker join", &mark);
	if (s->maint_started) pthread_join(s->maint_thread, NULL);
	free_phase("maintenance thread join", &mark);
	// The worker threads have joined, so any connection still open was never closed by its peer.
	// Free them in place; nothing else touches these workers now. WebTransport sessions first:
	// their connections are then ordinary ones without a socket.
	vlan_shutdown(s); // no loop runs now: what the closing connections would tell others is dropped
	for (int i = 0; i < s->nworkers; i++) wt_worker_free(&s->workers[i]);
	for (int i = 0; i < s->nworkers; i++) {
		inbox_reclaim(&s->workers[i]);
		while (s->workers[i].conns) conn_shutdown_free(s->workers[i].conns);
	}
	free_phase("connection teardown", &mark);
	hw_wispbaby_unbind_server(s);
	hw_resolver_free(s->resolver);
	free_phase("resolver", &mark);
	auth_free(s->auth);
	thttp_free(s->thttp);
	vlan_free(s->vlan);
	s->vlan = NULL;
	hw_dns_cache_free(s->dns_cache);
	hw_window_free(s->conn_rate);
	hw_window_free(s->per_source);
	hw_window_free(s->per_dest_sec);
	hw_window_free(s->per_dest_min);
	hw_bandwidth_free(s->bandwidth);
	hw_gauge_free(s->syns_per_ip);
	hw_gauge_free(s->conns_per_ip);
	hw_gauge_free(s->heads_per_ip);
	hw_budget_free(s->queue_budget);
	hw_budget_free(s->udp_buffer_budget);
	hw_reputation_free(s->reputation);
	pthread_mutex_destroy(&s->maint_lock);
	pthread_cond_destroy(&s->maint_cond);
	for (int i = 0; i < s->nworkers; i++) worker_destroy(&s->workers[i]);
	free(s->warp_read);
	free(s->warp_given);
	wt_cert_free(s->wt_cert_cur);
	wt_hosts_unref(s->wt_hosts_cur);
	hw_stream_sni_stop(s->edge_stream_sni);
	hw_runtime_ctrl_free(s->runtime_ctrl);
	hw_tls_edge_bridge_stop(s->edge_bridge);
	hw_dos_shield_free(s->edge_dos);
	hw_acme_client_free(s->edge_acme);
	hw_redis_free(s->edge_acme_redis);
	hw_wt_sni_cache_free(s->wt_sni_cache);
	hw_tls_tcp_ctx_free(s->edge_tls_ctx);
	hw_edge_dispatcher_destroy(s->edge_disp);
	free(s->edge_disp);
	hw_cdn_cache_free(s->edge_cdn);
	hw_byod_router_free(s->edge_byod);
	hw_redis_free(s->edge_redis);
	hw_cert_cache_free(s->edge_cert_cache);
	free_phase("edge services", &mark);
	policy_unref(s->policy_cur);
	hw_site_table_unref(s->sites_cur);
	free_phase("site table and app modules", &mark);
	hw_upstream_table_unref(s->upstreams_cur);
	server_config_watch_free(s);
	free(s->webclient_page);
	hw_sys_aligned_free(s->workers);
	free(s);
}

// A worker's histogram added to a sum of them.
static void hist_sum(hw_stats_hist *out, const hw_whist *h) {
	for (int i = 0; i < HW_STATS_HIST_BUCKETS; i++) {
		uint64_t n = atomic_load_explicit(&h->n[i], memory_order_relaxed);
		out->buckets[i] += n;
		out->count += n;
	}
	out->sum_us += atomic_load_explicit(&h->sum_us, memory_order_relaxed);
}

void hw_server_stats_get(const hw_server *s, hw_server_stats *out) {
	memset(out, 0, sizeof(*out));
	uint64_t now = hw_now_ms();
	out->warp_tunnel_count = s->cfg.udp_warp_mark_count;
	out->uptime_s = (now - s->started_ms) / 1000;
	out->connections_total = atomic_load_explicit(&s->connections_total, memory_order_relaxed);
	out->connections_active = atomic_load_explicit(&s->connections_active, memory_order_relaxed);
	out->ws_connections_total = atomic_load_explicit(&s->ws_connections_total, memory_order_relaxed);
	out->ws_connections_active = atomic_load_explicit(&s->ws_connections_active, memory_order_relaxed);
	out->http_replies = atomic_load_explicit(&s->http_replies, memory_order_relaxed);
	out->worker_connections_min = UINT64_MAX;
	out->worker_count = s->nworkers;
	out->worker_loop_age_max_ms = -1;
	uint64_t streams_closed = 0, wt_sessions_closed = 0, wt_hs_started = 0, wt_hs_done = 0;
	int warp_cnt = s->cfg.udp_warp_mark_count < HW_WARP_MAX_TUNNELS ? s->cfg.udp_warp_mark_count : HW_WARP_MAX_TUNNELS;
	for (int i = 0; i < s->nworkers; i++) {
		const hw_worker *w = &s->workers[i];
		out->bytes_in += atomic_load_explicit(&w->bytes_in, memory_order_relaxed);
		out->bytes_out += atomic_load_explicit(&w->bytes_out, memory_order_relaxed);
		const hw_worker_stats *ws = &w->st;
		out->http_replies += atomic_load_explicit(&ws->http_replies, memory_order_relaxed);
		out->streams_total += atomic_load_explicit(&ws->streams_opened, memory_order_relaxed);
		streams_closed += atomic_load_explicit(&ws->streams_closed, memory_order_relaxed);
		out->tcp_proxied += atomic_load_explicit(&ws->tcp_proxied, memory_order_relaxed);
		out->tcp_direct += atomic_load_explicit(&ws->tcp_direct, memory_order_relaxed);
		out->udp_warp_marked += atomic_load_explicit(&ws->udp_warp_marked, memory_order_relaxed);
		out->udp_warp_direct += atomic_load_explicit(&ws->udp_warp_direct, memory_order_relaxed);
		out->udp_warp_refused += atomic_load_explicit(&ws->udp_warp_refused, memory_order_relaxed);
		out->udp_warp_bypassed += atomic_load_explicit(&ws->udp_warp_bypassed, memory_order_relaxed);
		out->tcp_warp_marked += atomic_load_explicit(&ws->tcp_warp_marked, memory_order_relaxed);
		out->tcp_warp_direct += atomic_load_explicit(&ws->tcp_warp_direct, memory_order_relaxed);
		out->tcp_warp_refused += atomic_load_explicit(&ws->tcp_warp_refused, memory_order_relaxed);
		out->tcp_warp_bypassed += atomic_load_explicit(&ws->tcp_warp_bypassed, memory_order_relaxed);
		out->wt_sessions_total += atomic_load_explicit(&ws->wt_sessions_opened, memory_order_relaxed);
		wt_sessions_closed += atomic_load_explicit(&ws->wt_sessions_closed, memory_order_relaxed);
		wt_hs_started += atomic_load_explicit(&ws->wt_handshakes_started, memory_order_relaxed);
		wt_hs_done += atomic_load_explicit(&ws->wt_handshakes_done, memory_order_relaxed);
		out->wt_dropped += atomic_load_explicit(&ws->wt_dropped, memory_order_relaxed);
		out->wt_quic_sessions += atomic_load_explicit(&ws->quic_sessions, memory_order_relaxed);
		out->wt_quic_packets_sent += atomic_load_explicit(&ws->quic_packets_sent, memory_order_relaxed);
		out->wt_quic_packets_received += atomic_load_explicit(&ws->quic_packets_received, memory_order_relaxed);
		out->wt_quic_packets_lost += atomic_load_explicit(&ws->quic_packets_lost, memory_order_relaxed);
		out->wt_quic_spurious_lost += atomic_load_explicit(&ws->quic_spurious_lost, memory_order_relaxed);
		out->wt_quic_bytes_sent += atomic_load_explicit(&ws->quic_bytes_sent, memory_order_relaxed);
		out->wt_quic_bytes_received += atomic_load_explicit(&ws->quic_bytes_received, memory_order_relaxed);
		out->wt_quic_congestion_events += atomic_load_explicit(&ws->quic_congestion_events, memory_order_relaxed);
		out->wt_quic_ptos += atomic_load_explicit(&ws->quic_ptos, memory_order_relaxed);
		out->wt_quic_srtt_us += atomic_load_explicit(&ws->quic_srtt_us, memory_order_relaxed);
		for (int r = 0; r < HW_STATS_REASONS; r++) {
			out->streams_ended[r] += atomic_load_explicit(&ws->stream_ended[r], memory_order_relaxed);
			out->streams_failed[r] += atomic_load_explicit(&ws->stream_failed[r], memory_order_relaxed);
			out->streams_refused[r] += atomic_load_explicit(&ws->stream_refused[r], memory_order_relaxed);
		}
		for (int k = 0; k < 2; k++) {
			out->streams_client_closed[k] += atomic_load_explicit(&ws->stream_client_closed[k], memory_order_relaxed);
			out->streams_conn_closed[k] += atomic_load_explicit(&ws->stream_conn_closed[k], memory_order_relaxed);
		}
		hist_sum(&out->resolve, &ws->resolve);
		hist_sum(&out->tcp_connect, &ws->tcp_connect);
		hist_sum(&out->tcp_first_byte, &ws->tcp_first);
		hist_sum(&out->proxied_connect, &ws->proxied_connect);
		hist_sum(&out->proxied_first_byte, &ws->proxied_first);
		hist_sum(&out->udp_first_byte, &ws->udp_first);
		for (int t = 0; t < warp_cnt; t++) {
			hw_stats_tunnel *o = &out->warp_tunnels[t];
			o->tcp_streams += atomic_load_explicit(&ws->tun[t].tcp_streams, memory_order_relaxed);
			o->tcp_connect_failed += atomic_load_explicit(&ws->tun[t].tcp_connect_failed, memory_order_relaxed);
			o->udp_streams += atomic_load_explicit(&ws->tun[t].udp_streams, memory_order_relaxed);
			hist_sum(&o->tcp_connect, &ws->tun[t].tcp_connect);
			hist_sum(&o->tcp_first_byte, &ws->tun[t].tcp_first);
			hist_sum(&o->udp_first_byte, &ws->tun[t].udp_first);
		}
		int load = worker_load(w);
		uint64_t n = load > 0 ? (uint64_t)load : 0;
		if (n < out->worker_connections_min) out->worker_connections_min = n;
		if (n > out->worker_connections_max) out->worker_connections_max = n;
		uint64_t beat = atomic_load_explicit(&w->beat_ms, memory_order_relaxed);
		int st = atomic_load_explicit(&w->state, memory_order_relaxed);
		if (beat && st != HW_WORKER_STOPPED) {
			int64_t age = now > beat ? (int64_t)(now - beat) : 0;
			if (age > out->worker_loop_age_max_ms) out->worker_loop_age_max_ms = age;
		}
	}
	if (s->nworkers == 0) out->worker_connections_min = 0;
	out->refused_connection_rate = atomic_load_explicit(&s->refused_connection_rate, memory_order_relaxed);
	out->refused_connection_limit = atomic_load_explicit(&s->refused_connection_limit, memory_order_relaxed);
	out->refused_reputation = atomic_load_explicit(&s->refused_reputation, memory_order_relaxed);
	out->blocked_filter = atomic_load_explicit(&s->blocked_filter, memory_order_relaxed);
	out->blocked_egress = atomic_load_explicit(&s->blocked_egress, memory_order_relaxed);
	out->throttled_source = atomic_load_explicit(&s->throttled_source, memory_order_relaxed);
	out->throttled_dest = atomic_load_explicit(&s->throttled_dest, memory_order_relaxed);
	out->throttled_syns = atomic_load_explicit(&s->throttled_syns, memory_order_relaxed);
	out->throttled_lookups = atomic_load_explicit(&s->throttled_lookups, memory_order_relaxed);
	out->queue_budget_held = hw_budget_held(s->queue_budget, NULL);
	out->queue_budget_pauses = atomic_load_explicit(&s->queue_budget_pauses, memory_order_relaxed);
	out->streams_active = out->streams_total > streams_closed ? out->streams_total - streams_closed : 0;
	out->wt_sessions_active = out->wt_sessions_total > wt_sessions_closed ? out->wt_sessions_total - wt_sessions_closed
	                                                                      : 0;
	out->wt_handshakes = wt_hs_started > wt_hs_done ? wt_hs_started - wt_hs_done : 0;
	out->udp_warp_marked += atomic_load_explicit(&s->udp_warp_marked, memory_order_relaxed);
	out->udp_warp_direct += atomic_load_explicit(&s->udp_warp_direct, memory_order_relaxed);
	out->udp_warp_refused += atomic_load_explicit(&s->udp_warp_refused, memory_order_relaxed);
	out->tcp_warp_marked += atomic_load_explicit(&s->tcp_warp_marked, memory_order_relaxed);
	out->tcp_warp_direct += atomic_load_explicit(&s->tcp_warp_direct, memory_order_relaxed);
	out->tcp_warp_refused += atomic_load_explicit(&s->tcp_warp_refused, memory_order_relaxed);
	out->udp_warp_bypassed += atomic_load_explicit(&s->udp_warp_bypassed, memory_order_relaxed);
	out->tcp_warp_bypassed += atomic_load_explicit(&s->tcp_warp_bypassed, memory_order_relaxed);
	out->tcp_proxied += atomic_load_explicit(&s->tcp_proxied, memory_order_relaxed);
	out->tcp_direct += atomic_load_explicit(&s->tcp_direct, memory_order_relaxed);
	out->syn_signatures = atomic_load_explicit(&s->syn_signatures, memory_order_relaxed);
	out->ws_closed_violations = atomic_load_explicit(&s->ws_closed_violations, memory_order_relaxed);
	out->auth_failures = atomic_load_explicit(&s->auth_failures, memory_order_relaxed);
	out->dns_cache_entries = hw_dns_cache_count(s->dns_cache);
	out->wt_sessions_total += atomic_load_explicit(&s->wt_sessions_total, memory_order_relaxed);
	out->wt_retries = atomic_load_explicit(&s->wt_retries, memory_order_relaxed);
	out->wt_refused_handshakes = atomic_load_explicit(&s->wt_refused_handshakes, memory_order_relaxed);
	out->wt_dropped += atomic_load_explicit(&s->wt_dropped, memory_order_relaxed);
	out->warp_state = atomic_load_explicit(&s->warp_stat_status, memory_order_relaxed);
	int64_t mtime = atomic_load_explicit(&s->warp_stat_mtime, memory_order_relaxed);
	out->warp_state_age_s = -1;
	if (mtime > 0) {
		int64_t age = (int64_t)time(NULL) - mtime;
		out->warp_state_age_s = age > 0 ? age : 0; // a file from the future is a new one
	}
	out->warp_tunnels_v4 = (uint64_t)atomic_load_explicit(&s->warp_stat_n4, memory_order_relaxed);
	out->warp_tunnels_v6 = (uint64_t)atomic_load_explicit(&s->warp_stat_n6, memory_order_relaxed);
	out->relay_pipes = atomic_load_explicit(&s->relay_pipes, memory_order_relaxed);
	out->ktls_available = hw_tls_tcp_ktls_available();
	out->ktls_tx_active = hw_tls_tcp_ktls_tx_active();
	vlan_stats(s, &out->vlan_rooms, &out->vlan_members, &out->vlan_streams, &out->vlan_dropped);
	uint64_t mbeat = atomic_load_explicit(&s->maint_beat_ms, memory_order_relaxed);
	out->maintenance_age_ms = mbeat ? (now > mbeat ? (int64_t)(now - mbeat) : 0) : -1;
	out->draining = atomic_load_explicit(&s->draining, memory_order_acquire);
	out->drain_left_ms = -1;
	if (out->draining) {
		uint64_t end = atomic_load_explicit(&s->drain_deadline_ms, memory_order_relaxed);
		out->drain_left_ms = end > now ? (int64_t)(end - now) : 0;
	}
	out->memory_current = atomic_load_explicit(&s->memory_current, memory_order_relaxed);
	out->memory_max = atomic_load_explicit(&s->memory_max, memory_order_relaxed);
	if (s->reputation) {
		size_t src, dst;
		hw_reputation_counts(s->reputation, &src, &dst);
		out->reputation_sources = src;
		out->reputation_dests = dst;
	}
}

int hw_server_stats_workers(const hw_server *s, hw_stats_worker *out, int cap) {
	uint64_t now = hw_now_ms();
	for (int i = 0; i < s->nworkers && i < cap; i++) {
		const hw_worker *w = &s->workers[i];
		hw_stats_worker *o = &out[i];
		memset(o, 0, sizeof(*o));
		o->index = i;
		o->state = atomic_load_explicit(&w->state, memory_order_relaxed);
		int load = worker_load(w);
		o->connections = load > 0 ? (uint64_t)load : 0;
		o->streams = atomic_load_explicit(&w->beat_streams, memory_order_relaxed);
		o->bytes_in = atomic_load_explicit(&w->bytes_in, memory_order_relaxed);
		o->bytes_out = atomic_load_explicit(&w->bytes_out, memory_order_relaxed);
		o->queued_bytes = atomic_load_explicit(&w->beat_queued, memory_order_relaxed);
		uint64_t beat = atomic_load_explicit(&w->beat_ms, memory_order_relaxed);
		o->loop_age_ms = beat ? (now > beat ? (int64_t)(now - beat) : 0) : -1;
		hist_sum(&o->loop_lag, &w->loop_lag);
	}
	return s->nworkers;
}
