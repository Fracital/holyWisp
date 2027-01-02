/*
 * server/config.h implementation.
 */
#include "config.h"

#include "holywisp/dns.h"
#include "holywisp/hw.h"
#include "holywisp/limits.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/quic.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_bool(const char *v, int *out) {
	switch (v[0]) {
	case '1':
		if (v[1] == '\0') {
			*out = 1;
			return 0;
		}
		return -1;
	case '0':
		if (v[1] == '\0') {
			*out = 0;
			return 0;
		}
		return -1;
	case 't':
		if (!strcmp(v, "true")) {
			*out = 1;
			return 0;
		}
		return -1;
	case 'y':
		if (!strcmp(v, "yes")) {
			*out = 1;
			return 0;
		}
		return -1;
	case 'f':
		if (!strcmp(v, "false")) {
			*out = 0;
			return 0;
		}
		return -1;
	case 'n':
		if (!strcmp(v, "no")) {
			*out = 0;
			return 0;
		}
		return -1;
	case 'o':
		if (v[1] == 'n' && v[2] == '\0') {
			*out = 1;
			return 0;
		}
		if (v[1] == 'f' && v[2] == 'f' && v[3] == '\0') {
			*out = 0;
			return 0;
		}
		return -1;
	default:
		return -1;
	}
}

// long long, not long: the size limits below reach 2^31, which a 32-bit long (Windows) cannot hold.
static int parse_long(const char *v, long long min, long long max, long long *out) {
	char *end;
	errno = 0;
	long long n = strtoll(v, &end, 10);
	if (errno || end == v || *end || n < min || n > max) return -1;
	*out = n;
	return 0;
}

static int set_str(char *dst, size_t cap, const char *v) {
	size_t n = strlen(v);
	if (n >= cap) return -1;
	memcpy(dst, v, n + 1);
	return 0;
}

static int is_wt_host_char(unsigned char ch) {
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' ||
	       ch == '_' || ch == ':' || ch == '[' || ch == ']' || ch == '*';
}

static int validate_warp_bypass_star(const char *value) {
	const char *star = strchr(value, '*');
	if (!star) return 0;
	const char *lead = value;
	while (*lead == ' ' || *lead == '\t') lead++;
	if (star != lead || star[1] != '.') return -1;
	int has_host_char = 0;
	for (const char *p = star + 2; *p; p++) {
		if (*p == '*') return -1;
		if (*p != '.' && *p != ' ' && *p != '\t') has_host_char = 1;
	}
	return has_host_char ? 0 : -1;
}

static int load_hostlist_file(hw_hostlist *l, const char *path, char *err, size_t err_cap) {
	FILE *f = fopen(path, "r");
	if (!f) {
		snprintf(err, err_cap, "cannot open hostlist '%s': %s", path, strerror(errno));
		return -1;
	}
	char line[512];
	while (fgets(line, sizeof(line), f)) {
		char *p = line;
		while (*p == ' ' || *p == '\t') p++;
		size_t n = 0;
		while (p[n] && p[n] != '#') n++;
		while (n > 0 && (p[n - 1] == '\r' || p[n - 1] == '\n' || p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
		p[n] = '\0';
		if (n == 0) continue;
		if (hw_hostlist_add(l, p) != 0) {
			fclose(f);
			snprintf(err, err_cap, "invalid or too many entries in hostlist '%s'", path);
			return -1;
		}
	}
	fclose(f);
	return 0;
}

int hw_config_set(hw_server_config *cfg, const char *key, const char *value, char *err, size_t err_cap) {
	long long n;
	int b;
	hw_hostlist *hl = NULL;
#define BOOL_KEY(name, field)                           \
	if (!strcmp(key, name)) {                           \
		if (parse_bool(value, &b) != 0) goto bad_value; \
		cfg->field = b;                                 \
		return 0;                                       \
	}
#define INT_KEY(name, field, lo, hi)                            \
	if (!strcmp(key, name)) {                                   \
		if (parse_long(value, lo, hi, &n) != 0) goto bad_value; \
		cfg->field = (__typeof__(cfg->field))n;                 \
		return 0;                                               \
	}
#define STR_KEY(name, field)                                                     \
	if (!strcmp(key, name)) {                                                    \
		if (set_str(cfg->field, sizeof(cfg->field), value) != 0) goto bad_value; \
		return 0;                                                                \
	}
#define DBL_KEY(name, field, lo, hi)                                          \
	if (!strcmp(key, name)) {                                                 \
		char *dend;                                                           \
		double dv = strtod(value, &dend);                                     \
		if (dend == value || *dend || dv < (lo) || dv > (hi)) goto bad_value; \
		cfg->field = dv;                                                      \
		return 0;                                                             \
	}

	switch (key[0]) {
	case 'a':
		BOOL_KEY("allow-tcp", allow_tcp)
		BOOL_KEY("allow-udp", allow_udp)
		BOOL_KEY("allow-direct-ip", allow_direct_ip)
		BOOL_KEY("allow-private", allow_private)
		BOOL_KEY("allow-loopback", allow_loopback)
		BOOL_KEY("allow-link-local", allow_link_local)
		if (!strcmp(key, "allow-host")) {
			hl = &cfg->allow_hosts;
			goto add_hostlist;
		}
		if (!strcmp(key, "allow-port")) {
			if (hw_portset_add(&cfg->allow_ports, value) != 0) goto bad_value;
			return 0;
		}
		if (!strcmp(key, "allow-origin")) {
			if (cfg->allow_origin_count >= HW_MAX_ORIGINS) {
				snprintf(err, err_cap, "too many allow-origin entries");
				return -1;
			}
			// What a browser sends: scheme://host[:port], nothing after it.
			const char *rest = strstr(value, "://");
			if (!rest || rest == value || rest[3] == '\0' || strpbrk(rest + 3, "/ \t") != NULL) {
				snprintf(err, err_cap, "allow-origin: expected scheme://host[:port], as in https://example.com");
				return -1;
			}
			if (set_str(cfg->allow_origins[cfg->allow_origin_count], 128, value) != 0) goto bad_value;
			cfg->allow_origin_count++;
			return 0;
		}
		if (!strcmp(key, "adult-host")) {
			hl = &cfg->block_adult_hosts;
			goto add_hostlist;
		}
		if (!strcmp(key, "adult-hosts-file")) {
			return load_hostlist_file(&cfg->block_adult_hosts, value, err, err_cap);
		}
		break;
	case 'b':
		INT_KEY("bandwidth-limit-kbps", bandwidth_limit_kbps, 0, 1000000000)
		INT_KEY("buffer-remaining", buffer_remaining, 1, 1 << 24)
		INT_KEY("busy-poll-us", busy_poll_us, 0, 10000)
		if (!strcmp(key, "block-host")) {
			hl = &cfg->block_hosts;
			goto add_hostlist;
		}
		if (!strcmp(key, "block-port")) {
			if (hw_portset_add(&cfg->block_ports, value) != 0) goto bad_value;
			return 0;
		}
		break;
	case 'c':
		INT_KEY("connections-limit-per-ip", connections_limit_per_ip, 0, 1 << 24)
		INT_KEY("connection-window-s", connection_window_s, 0, 86400)
		INT_KEY("conn-queue-max", conn_queue_max, 4096, 1LL << 31)
		INT_KEY("client-recv-buffer", client_recv_buffer, 0, 1LL << 30)
		INT_KEY("connect-timeout-ms", connect_timeout_ms, 100, 600000)
		INT_KEY("client-write-timeout-s", client_write_timeout_s, 0, 86400)
		break;
	case 'd':
		INT_KEY("dns-ttl-s", dns_ttl_s, 0, 604800)
		INT_KEY("dns-negative-ttl-s", dns_negative_ttl_s, 0, 604800)
		INT_KEY("dns-timeout-ms", dns_timeout_ms, 100, 60000)
		INT_KEY("drain-timeout-s", drain_timeout_s, 0, 3600)
		if (!strcmp(key, "direct-backend")) {
			if (hw_server_config_add_internal_route(cfg, value) != 0) goto bad_value;
			return 0;
		}
		if (!strcmp(key, "dns-order")) {
			if (!strcmp(value, "ipv4first")) {
				cfg->dns_order = HW_DNS_IPV4_FIRST;
			} else if (!strcmp(value, "ipv6first")) {
				cfg->dns_order = HW_DNS_IPV6_FIRST;
			} else if (!strcmp(value, "verbatim")) {
				cfg->dns_order = HW_DNS_VERBATIM;
			} else {
				goto bad_value;
			}
			return 0;
		}
		if (!strcmp(key, "dns-server")) {
			if (cfg->dns_server_count >= HW_MAX_DNS_SERVERS) {
				snprintf(err, err_cap, "too many dns-server entries");
				return -1;
			}
			// Refused here, not skipped at start: a server left out would put the lookups on the
			// system resolver, or on the other servers alone, which is not what was asked for.
			struct sockaddr_storage ss;
			socklen_t sl;
			if (hw_addr_parse_endpoint(value, 53, &ss, &sl) != 0) {
				snprintf(err, err_cap,
				         "dns-server: '%s' is not an IP address with an optional port (1.1.1.1, 1.1.1.1:53, "
				         "[2606:4700:4700::1111]:53)",
				         value);
				return -1;
			}
			if (set_str(cfg->dns_servers[cfg->dns_server_count], 64, value) != 0) goto bad_value;
			cfg->dns_server_count++;
			return 0;
		}
		break;
	case 'e':
		BOOL_KEY("enable-v2", enable_v2)
		BOOL_KEY("enable-twisp", enable_twisp)
		STR_KEY("egress-source-pool", egress_source_pool)
		break;
	case 'f':
		BOOL_KEY("flood-protection", flood.enabled)
		INT_KEY("family-fallback-ms", family_fallback_ms, 0, 600000)
		break;
	case 'h':
		STR_KEY("host", host)
		INT_KEY("handshake-timeout-ms", handshake_timeout_ms, 100, 600000)
		INT_KEY("http-port", http_port, 0, 65535)
		INT_KEY("https-port", https_port, 0, 65535)
		break;
	case 'i':
		INT_KEY("idle-timeout-s", idle_timeout_s, 0, 86400 * 30)
		if (!strcmp(key, "internal-route")) {
			if (hw_server_config_add_internal_route(cfg, value) != 0) goto bad_value;
			return 0;
		}
		break;
	case 'l':
		BOOL_KEY("log-blocked-dials", flood.log_blocked_dials)
		INT_KEY("listen-backlog", listen_backlog, 1, 65535)
		BOOL_KEY("local-runtime", local_runtime)
		STR_KEY("log-dir", log_dir)
		INT_KEY("log-retention-days", log_retention_days, 0, 3650)
		if (!strcmp(key, "log-level")) {
			int lvl = hw_log_level_parse(value);
			if (lvl < 0) goto bad_value;
			cfg->log_level = lvl;
			return 0;
		}
		break;
	case 'm':
		STR_KEY("motd", motd)
		INT_KEY("max-connects-per-source-per-second", flood.max_connects_per_source_per_second, 0, 1 << 24)
		INT_KEY("max-connects-per-dest-per-second", flood.max_connects_per_dest_per_second, 0, 1 << 24)
		INT_KEY("max-connects-per-dest-per-minute", flood.max_connects_per_dest_per_minute, 0, 1 << 24)
		INT_KEY("max-in-flight-syns", flood.max_in_flight_syns, 0, 1 << 24)
		INT_KEY("max-in-flight-syns-per-ip", flood.max_in_flight_syns_per_ip, 0, 1 << 24)
		INT_KEY("max-concurrent-connections", flood.max_concurrent_connections, 0, 1 << 24)
		INT_KEY("max-concurrent-connections-per-ip", flood.max_concurrent_connections_per_ip, 0, 1 << 24)
		INT_KEY("max-handshakes-per-ip", flood.max_handshakes_per_ip, 0, 1 << 24)
		INT_KEY("max-pending-lookups-per-ip", max_pending_lookups_per_ip, 0, 1 << 24)
		INT_KEY("max-message-size", max_message_size, 1024, 1LL << 30)
		INT_KEY("max-streams-per-conn", max_streams_per_conn, 0, 1 << 20)
		break;
	case 'n':
		STR_KEY("non-ws-response", non_ws_response)
		STR_KEY("nginx-config", nginx_config)
		break;
	case 'p':
		INT_KEY("port", port, 0, 65535)
		BOOL_KEY("password-required", password_required)
		BOOL_KEY("parse-real-ip", parse_real_ip)
		STR_KEY("proxy", proxy)
		BOOL_KEY("proxy-client-key", proxy_client_key)
		STR_KEY("proxy-client-key-secret", proxy_client_key_secret)
		STR_KEY("policy-file", policy_file)
		if (!strcmp(key, "proxy-udp")) {
			if (!strcmp(value, "direct")) {
				cfg->proxy_udp_direct = 1;
			} else if (!strcmp(value, "refuse")) {
				cfg->proxy_udp_direct = 0;
			} else {
				goto bad_value;
			}
			return 0;
		}
		if (!strcmp(key, "proxy-only-to")) {
			if (cfg->proxy_only_to_count >= HW_MAX_CIDRS) {
				snprintf(err, err_cap, "too many proxy-only-to entries");
				return -1;
			}
			if (hw_cidr_parse(value, &cfg->proxy_only_to[cfg->proxy_only_to_count]) != 0) goto bad_value;
			cfg->proxy_only_to_count++;
			return 0;
		}
		if (!strcmp(key, "proxy-hosts-file")) {
			return load_hostlist_file(&cfg->proxy_hosts, value, err, err_cap);
		}
		if (!strcmp(key, "proxy-host")) {
			hl = &cfg->proxy_hosts;
			goto add_hostlist;
		}
		if (!strcmp(key, "password-user")) {
			// The value holds a password: an error names the key, never the value.
			const char *colon = strchr(value, ':');
			char user[64];
			size_t ulen = colon ? (size_t)(colon - value) : 0;
			if (!colon || colon == value || ulen >= sizeof(user)) {
				snprintf(err, err_cap, "password-user: expected USER:PASS with a user name of 1 to 63 bytes");
				return -1;
			}
			memcpy(user, value, ulen);
			user[ulen] = '\0';
			if (hw_server_config_add_user(cfg, user, colon + 1) != 0) {
				snprintf(err, err_cap, "password-user: %s",
				         errno == ENOSPC ? "too many users" : "the password is empty, or a field is too long");
				return -1;
			}
			return 0;
		}
		break;
	case 'r':
		BOOL_KEY("reputation", reputation_enabled)
		STR_KEY("reputation-store", reputation.store_path)
		INT_KEY("reputation-save-interval-s", reputation.save_interval_s, 0, 86400)
		INT_KEY("reputation-decay-per-hour", reputation.decay_per_hour, 0, 100)
		INT_KEY("reputation-evict-after-days", reputation.evict_after_days, 0, 3650)
		INT_KEY("reputation-warn", reputation.warn, 0, 100)
		INT_KEY("reputation-throttle", reputation.throttle, 0, 100)
		INT_KEY("reputation-strict", reputation.strict, 0, 100)
		BOOL_KEY("reuseport-replace", reuseport_replace)
		STR_KEY("ready-file", ready_file)
		INT_KEY("resolver-threads", resolver_threads, 1, 256)
		if (!strcmp(key, "reputation-weight") || !strcmp(key, "reputation-dest-weight")) {
			const char *colon = strrchr(value, ':');
			if (!colon) goto bad_value;
			char name[32];
			size_t nl = (size_t)(colon - value);
			if (nl >= sizeof(name)) goto bad_value;
			memcpy(name, value, nl);
			name[nl] = '\0';
			int ev = hw_rep_event_parse(name);
			if (ev < 0) {
				snprintf(err, err_cap, "%s: unknown event '%s'", key, name);
				return -1;
			}
			char *wend;
			long w = strtol(colon + 1, &wend, 10);
			if (wend == colon + 1 || *wend || w < -100 || w > 100) goto bad_value;
			if (key[11] == 'd') {
				cfg->reputation.dest_weights[ev] = (int)w;
			} else {
				cfg->reputation.source_weights[ev] = (int)w;
			}
			return 0;
		}
		break;
	case 's':
		BOOL_KEY("stream-credit", stream_credit)
		BOOL_KEY("syn-signature", flood.syn_signature_enabled)
		INT_KEY("syn-signature-window-ms", flood.syn_signature_window_ms, 1, 600000)
		INT_KEY("syn-signature-min-samples", flood.syn_signature_min_samples, 1, HW_SIGDET_RING)
		DBL_KEY("syn-signature-failed-ratio", flood.syn_signature_failed_ratio, 0.0, 1.0)
		INT_KEY("stream-queue-max", stream_queue_max, 4096, 1LL << 31)
		INT_KEY("server-queue-max", server_queue_max, 0, 1LL << 50)
		INT_KEY("server-queue-max-per-ip", server_queue_max_per_ip, 0, 1LL << 50)
		INT_KEY("socket-buffer-size", socket_buffer_size, 0, 1LL << 30)
		BOOL_KEY("serve-webclient", serve_webclient)
		BOOL_KEY("stop-on-stdin-eof", stop_on_stdin_eof)
		STR_KEY("site-dir", site_dir)
		INT_KEY("stream-sni-port", stream_sni_port, 0, 65535)
		STR_KEY("stream-sni-default", stream_sni_default)
		if (!strcmp(key, "stream-sni-route")) {
			if (!*value || !strchr(value, '=')) goto bad_value;
			if (cfg->stream_sni_route_count < 8) {
				snprintf(cfg->stream_sni_routes[cfg->stream_sni_route_count++], 192, "%s", value);
			}
			return 0;
		}
		if (!strcmp(key, "self-ip")) {
			if (cfg->self_ip_count >= HW_MAX_SELF_IPS) {
				snprintf(err, err_cap, "too many self-ip entries");
				return -1;
			}
			struct sockaddr_storage ss;
			socklen_t sl = 0;
			if (hw_addr_parse(value, 80, &ss, &sl) != 1 || strlen(value) >= sizeof(cfg->self_ips[0])) goto bad_value;
			snprintf(cfg->self_ips[cfg->self_ip_count++], sizeof(cfg->self_ips[0]), "%s", value);
			return 0;
		}
		if (!strcmp(key, "shady-hosts-file")) {
			return load_hostlist_file(&cfg->proxy_hosts, value, err, err_cap);
		}
		if (!strcmp(key, "shady-host")) {
			hl = &cfg->proxy_hosts;
			goto add_hostlist;
		}
		if (!strcmp(key, "site-config")) {
			if (cfg->site_config_count >= HW_MAX_SITES) {
				snprintf(err, err_cap, "too many site-config entries (max %d)", HW_MAX_SITES);
				return -1;
			}
			if (set_str(cfg->site_configs[cfg->site_config_count], 256, value) != 0) goto bad_value;
			cfg->site_config_count++;
			return 0;
		}
		break;
	case 't':
		STR_KEY("transparent-backend", transparent_backend)
		STR_KEY("transparent-ad-origin", transparent_ad_origin)
		BOOL_KEY("transparent-insecure", transparent_insecure)
		INT_KEY("transparent-timeout-ms", transparent_timeout_ms, 100, 600000)
		BOOL_KEY("tcp-warp", tcp_warp)
		STR_KEY("trusted-proxy-secret", trusted_proxy_secret)
		BOOL_KEY("tcp-nodelay", tcp_nodelay)
		BOOL_KEY("tcp-quickack", tcp_quickack)
		if (!strcmp(key, "tcp-warp-fallback")) {
			if (!strcmp(value, "direct")) {
				cfg->tcp_warp_fallback_direct = 1;
			} else if (!strcmp(value, "refuse")) {
				cfg->tcp_warp_fallback_direct = 0;
			} else {
				goto bad_value;
			}
			return 0;
		}
		if (!strcmp(key, "transparent-domain")) {
			hl = &cfg->transparent_domains;
			goto add_hostlist;
		}
		if (!strcmp(key, "trusted-proxy")) {
			if (cfg->trusted_proxy_count >= HW_MAX_CIDRS) {
				snprintf(err, err_cap, "too many trusted-proxy entries");
				return -1;
			}
			if (hw_cidr_parse(value, &cfg->trusted_proxies[cfg->trusted_proxy_count]) != 0) goto bad_value;
			cfg->trusted_proxy_count++;
			return 0;
		}
		if (!strcmp(key, "trusted-header")) {
			if (cfg->trusted_header_count >= HW_MAX_TRUSTED_HEADERS) {
				snprintf(err, err_cap, "too many trusted-header entries");
				return -1;
			}
			if (set_str(cfg->trusted_headers[cfg->trusted_header_count], 64, value) != 0) goto bad_value;
			cfg->trusted_header_count++;
			return 0;
		}
		// A boolean like the others: on empties the list where it stands (the file's lines before it,
		// or as a flag, applied after the file, every line of the file), off does nothing. It used to
		// empty the list whatever its value; every config seen in use writes on or true.
		if (!strcmp(key, "trusted-headers-reset")) {
			if (parse_bool(value, &b) != 0) goto bad_value;
			if (b) cfg->trusted_header_count = 0;
			return 0;
		}
		break;
	case 'u':
		BOOL_KEY("upload-credit", upload_credit)
		STR_KEY("udp-warp-state", udp_warp_state)
		INT_KEY("udp-warp-state-max-age-s", udp_warp_state_max_age_s, 0, 86400)
		INT_KEY("upload-window", upload_window, 0, 1LL << 31)
		INT_KEY("udp-recv-buffer", udp_recv_buffer, 0, 1LL << 30)
		INT_KEY("udp-recv-buffer-per-conn", udp_recv_buffer_per_conn, 0, 1LL << 34)
		INT_KEY("udp-recv-buffer-total", udp_recv_buffer_total, 0, 1LL << 38)
		INT_KEY("udp-recv-buffer-per-ip", udp_recv_buffer_per_ip, 0, 1LL << 34)
		if (!strcmp(key, "udp-warp-marks")) {
			int count = hw_warp_marks_parse(value, cfg->udp_warp_marks, HW_WARP_MAX_TUNNELS);
			if (count < 0) goto bad_value;
			cfg->udp_warp_mark_count = count;
			return 0;
		}
		if (!strcmp(key, "udp-warp-fallback")) {
			if (!strcmp(value, "direct")) {
				cfg->udp_warp_fallback_direct = 1;
			} else if (!strcmp(value, "refuse")) {
				cfg->udp_warp_fallback_direct = 0;
			} else {
				goto bad_value;
			}
			return 0;
		}
		break;
	case 'v':
		BOOL_KEY("vlan", vlan)
		STR_KEY("vlan-prefix", vlan_prefix)
		INT_KEY("vlan-room-members", vlan_room_members, 2, 65534)
		INT_KEY("vlan-lobby-members", vlan_lobby_members, 2, 65534)
		INT_KEY("vlan-max-rooms", vlan_max_rooms, 1, 1 << 20)
		INT_KEY("vlan-joins-per-ip-per-minute", vlan_joins_per_ip_per_minute, 0, 1 << 20)
		INT_KEY("vlan-listeners", vlan_listeners, 1, 1024)
		INT_KEY("vlan-services", vlan_services, 0, 256)
		INT_KEY("vlan-announces-per-minute", vlan_announces_per_minute, 1, 1 << 20)
		INT_KEY("vlan-accepts-per-listener", vlan_accepts_per_listener, 1, 1 << 20)
		INT_KEY("vlan-broadcasts-per-second", vlan_broadcasts_per_second, 0, 1 << 20)
		INT_KEY("vlan-room-list", vlan_room_list, 0, 65536)
		INT_KEY("vlan-room-idle-s", vlan_room_idle_s, 0, 86400 * 30)
		STR_KEY("vlan-id-secret", vlan_id_secret)
		break;
	case 'w':
		INT_KEY("workers", workers, 0, 1024)
		INT_KEY("ws-close-after-violations", flood.ws_close_after_violations, 0, 1 << 24)
		INT_KEY("ws-write-high-water", ws_write_high_water, 4096, 1LL << 31)
		INT_KEY("worker-watchdog-s", worker_watchdog_s, 0, 3600)
		STR_KEY("webclient-wisp-url", webclient_wisp_url)
		BOOL_KEY("webtransport", webtransport)
		STR_KEY("webtransport-host", webtransport_host)
		INT_KEY("webtransport-port", webtransport_port, 0, 65535)
		STR_KEY("webtransport-url", webtransport_url)
		STR_KEY("webtransport-cert", webtransport_cert)
		STR_KEY("webtransport-key", webtransport_key)
		STR_KEY("webtransport-cert-dir", webtransport_cert_dir)
		STR_KEY("webtransport-reset-key-file", webtransport_reset_key_file)
		INT_KEY("webtransport-idle-timeout-s", webtransport_idle_timeout_s, 1, 3600)
		INT_KEY("webtransport-max-handshakes", webtransport_max_handshakes, 1, 1 << 20)
		INT_KEY("webtransport-retry-threshold", webtransport_retry_threshold, 0, 1 << 20)
		INT_KEY("webtransport-lanes", webtransport_lanes, 0, 16)
		if (!strcmp(key, "webtransport-congestion-control")) {
			if (!strcmp(value, "bbr")) {
				cfg->webtransport_congestion = HW_QUIC_CC_BBR;
			} else if (!strcmp(value, "newreno")) {
				cfg->webtransport_congestion = HW_QUIC_CC_NEWRENO;
			} else if (!strcmp(value, "bbr2")) {
				cfg->webtransport_congestion = HW_QUIC_CC_BBR2;
			} else {
				goto bad_value;
			}
			return 0;
		}
		if (!strcmp(key, "warp-bypass-host")) {
			hl = &cfg->warp_bypass_hosts;
			goto add_hostlist;
		}
		if (!strcmp(key, "webtransport-path")) {
			// [host] /path. The path may hold a gate key: it is never repeated in a message.
			if (cfg->webtransport_path_count >= HW_MAX_WT_PATHS) {
				snprintf(err, err_cap, "too many webtransport-path entries");
				return -1;
			}
			const char *path = value, *sp = strpbrk(value, " \t");
			size_t hlen = 0;
			if (sp) {
				hlen = (size_t)(sp - value);
				path = sp;
				while (*path == ' ' || *path == '\t') path++;
			}
			int ok = path[0] == '/' && hlen < 256;
			size_t plen = 0;
			for (const char *p = path; ok && *p; p++) {
				unsigned char ch = (unsigned char)*p;
				if (++plen >= 256 || ch <= ' ' || ch >= 0x7f || ch == '?' || ch == '#') ok = 0;
			}
			for (size_t i = 0; ok && i < hlen; i++) {
				if (!is_wt_host_char((unsigned char)value[i])) ok = 0;
			}
			if (!ok) {
				snprintf(err, err_cap,
				         "webtransport-path: expected [host] /path, the path without spaces, '?' or '#' (not shown: "
				         "it may hold a key)");
				return -1;
			}
			int i = cfg->webtransport_path_count++;
			memcpy(cfg->webtransport_paths[i].host, value, hlen);
			cfg->webtransport_paths[i].host[hlen] = '\0';
			memcpy(cfg->webtransport_paths[i].path, path, plen + 1);
			return 0;
		}
		break;
	default:
		break;
	}
#undef BOOL_KEY
#undef INT_KEY
#undef STR_KEY
#undef DBL_KEY

	snprintf(err, err_cap, "unknown option '%s'", key);
	return -1;
add_hostlist: {
	/* The edge router reads the same list and takes only a leading "*." as a wildcard; a
	 * '*' anywhere else is refused on both sides, so the two cannot disagree about it. */
	int bad_star = (hl == &cfg->warp_bypass_hosts) && validate_warp_bypass_star(value) != 0;
	if (bad_star || hw_hostlist_add(hl, value) != 0) {
		snprintf(err, err_cap, "%s: list full or invalid host '%s'", key, value);
		return -1;
	}
	return 0;
}
bad_value:
	// A value that may hold a credential is never repeated: this text goes to the log.
	if (!strcmp(key, "proxy") || !strcmp(key, "trusted-proxy-secret") || !strcmp(key, "proxy-client-key-secret") ||
	    !strcmp(key, "vlan-id-secret")) {
		snprintf(err, err_cap, "bad value for '%s' (not shown: it may hold a secret)", key);
	} else {
		snprintf(err, err_cap, "bad value '%s' for '%s'", value, key);
	}
	return -1;
}

static char *trim_span(char *s, size_t len, size_t *out_len) {
	while (len > 0 && (*s == ' ' || *s == '\t')) {
		s++;
		len--;
	}
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) len--;
	s[len] = '\0';
	*out_len = len;
	return s;
}

static int policy_key(const char *key) {
	switch (key[0]) {
	case 'a':
		return !strcmp(key, "allow-host") || !strcmp(key, "allow-port") || !strcmp(key, "allow-origin");
	case 'b':
		return !strcmp(key, "block-host") || !strcmp(key, "block-port");
	case 'w':
		return !strcmp(key, "warp-bypass-host");
	case 't':
		return !strcmp(key, "transparent-domain");
	default:
		return 0;
	}
}

// The config file's reader, and with `policy` set a policy-file's: only POLICY_KEYS. In either, a
// line of more than HW_CONFIG_LINE_MAX bytes before its "\n" or "\r\n" is an error, never two lines:
// the rest of it would be read as a line of its own, and a setting at the end of a long comment
// would be applied.
static int config_load(hw_server_config *cfg, const char *path, int policy, char *err, size_t err_cap) {
	FILE *f = fopen(path, "r");
	if (!f) {
		snprintf(err, err_cap, "%s: %s", path, strerror(errno));
		return -1;
	}
	char line[HW_CONFIG_LINE_MAX + 3]; // the line, "\r\n" and the NUL
	int lineno = 0;
	while (fgets(line, sizeof(line), f)) {
		lineno++;
		size_t n = strlen(line);
		int ended = n > 0 && line[n - 1] == '\n';
		if (ended) n--;
		if (n > 0 && line[n - 1] == '\r') n--;
		// Without its newline before the end of the file, the line did not fit the buffer.
		if (n > HW_CONFIG_LINE_MAX || (!ended && !feof(f))) {
			snprintf(err, err_cap, "%s:%d: line longer than %d bytes", path, lineno, HW_CONFIG_LINE_MAX);
			fclose(f);
			return -1;
		}
		size_t slen = 0;
		char *s = trim_span(line, n, &slen);
		if (!slen || *s == '#') continue;
		char *eq = memchr(s, '=', slen);
		if (!eq) {
			snprintf(err, err_cap, "%s:%d: expected key = value", path, lineno);
			fclose(f);
			return -1;
		}
		size_t key_raw_len = (size_t)(eq - s);
		size_t val_raw_len = slen - key_raw_len - 1;
		*eq = '\0';
		size_t klen = 0, vlen = 0;
		char *key = trim_span(s, key_raw_len, &klen);
		char *value = trim_span(eq + 1, val_raw_len, &vlen);
		(void)klen;
		if (policy && !policy_key(key)) {
			snprintf(err, err_cap,
			         "%s:%d: '%s' is not for a policy file (allow-host, block-host, allow-port, block-port, "
			         "warp-bypass-host and allow-origin are)",
			         path, lineno, key);
			fclose(f);
			return -1;
		}
		if (vlen > 0 && value[0] == '"') {
			// Quoted value: keep everything up to the closing quote (so it may hold '#' or spaces),
			// then drop the quotes. Anything after the close quote (e.g. a comment) is ignored.
			char *close = memchr(value + 1, '"', vlen - 1);
			if (close) {
				*close = '\0';
				value++;
			}
		} else {
			// Strip an inline comment: the first '#' that starts the token or follows whitespace.
			for (size_t i = 0; i < vlen; i++) {
				if (value[i] == '#' && (i == 0 || value[i - 1] == ' ' || value[i - 1] == '\t')) {
					value[i] = '\0';
					vlen = i;
					break;
				}
			}
			while (vlen > 0 && (value[vlen - 1] == ' ' || value[vlen - 1] == '\t')) value[--vlen] = '\0';
		}
		char inner[256];
		if (hw_config_set(cfg, key, value, inner, sizeof(inner)) != 0) {
			snprintf(err, err_cap, "%s:%d: %s", path, lineno, inner);
			fclose(f);
			return -1;
		}
	}
	int failed = ferror(f);
	fclose(f);
	if (failed) { // the lines that were read are only part of the file
		snprintf(err, err_cap, "%s: read error after line %d", path, lineno);
		return -1;
	}
	return 0;
}

int hw_config_load_file(hw_server_config *cfg, const char *path, char *err, size_t err_cap) {
	return config_load(cfg, path, 0, err, err_cap);
}

int hw_config_load_policy(hw_server_config *cfg, const char *path, char *err, size_t err_cap) {
	return config_load(cfg, path, 1, err, err_cap);
}

void hw_config_usage(const char *argv0) {
	printf(
	    "usage: %s [--config FILE] [--KEY VALUE | --KEY=VALUE]...\n"
	    "\n"
	    "A Wisp v1/v2 server. Every KEY below is also a `KEY = VALUE` line in the config file.\n"
	    "\n"
	    "  host, port, workers                       bind address, port (6001), worker threads (0 = usable CPUs)\n"
	    "  allow-tcp, allow-udp                      stream types (both on)\n"
	    "  allow-direct-ip                           literal IPs in CONNECT (off)\n"
	    "  allow-private                             egress to RFC 1918 (10/8, 172.16/12, 192.168/16), CGNAT\n"
	    "                                            (100.64/10) and IPv6 unique local (fc00::/7) (off)\n"
	    "  allow-loopback                            egress to 127/8 and ::1 (off)\n"
	    "  allow-link-local                          egress to 169.254/16 and fe80::/10 (off)\n"
	    "  allow-host, block-host                    hostname allow/block lists; '*.suffix' matches subdomains\n"
	    "  allow-port, block-port                    port allow/block lists; 'N' or 'LO-HI' (repeatable)\n"
	    "  enable-v2, motd                           Wisp v2 handshake (on), message of the day\n"
	    "  enable-twisp                              PTY terminal streams; needs v2 + an authenticated client (off)\n"
	    "  stream-credit                             v2: offer per-stream byte windows the client grants (INFO\n"
	    "                                            0xE2), so a stream reads its remote only as the client reads (on)\n"
	    "  upload-credit                             v2: offer per-stream byte windows for uploads (INFO 0xE4),\n"
	    "                                            granted as the remote takes them, for a client that asks (on)\n"
	    "  password-user USER:PASS                   v2 auth user; PASS may be a crypt(3) hash (repeatable)\n"
	    "  password-required                         refuse unauthenticated v2 clients (off)\n"
	    "  parse-real-ip, trusted-proxy CIDR,        honour proxy headers from trusted sources\n"
	    "  trusted-header NAME                       (default header: X-Forwarded-For)\n"
	    "  trusted-headers-reset BOOL                on: empty the header list before trusted-header adds to it\n"
	    "  trusted-proxy-secret VALUE                a trusted proxy must also send X-HolyWisp-Proxy-Secret: VALUE\n"
	    "  allow-origin ORIGIN                       only pages of these origins may connect, e.g.\n"
	    "                                            https://example.com (repeatable; default: any page)\n"
	    "  policy-file PATH                          more allow/block-host, allow/block-port, warp-bypass-host\n"
	    "                                            and allow-origin lines, read again when the file changes\n"
	    "  connections-limit-per-ip, connection-window-s   new WebSockets per IP per window (200 / 10s)\n"
	    "  bandwidth-limit-kbps                      per-IP bandwidth cap, each direction (0 = off)\n"
	    "  flood-protection                          master switch for the limits below (on)\n",
	    argv0);
	// Three calls: one string literal may not be longer than 4095 bytes.
	printf(
	    "  max-connects-per-source-per-second        per client IP (500)\n"
	    "  max-connects-per-dest-per-second/-minute  per destination ip:port (100 / 3000)\n"
	    "  max-in-flight-syns, max-concurrent-connections   server-wide caps (4096 / 50000)\n"
	    "  max-in-flight-syns-per-ip,                the same per client IP, so one client cannot hold them\n"
	    "  max-concurrent-connections-per-ip         all (512 / 5000)\n"
	    "  max-handshakes-per-ip                     connections of one address still sending their HTTP head;\n"
	    "                                            past it, closed at accept (128; trusted proxies exempt)\n"
	    "  syn-signature, syn-signature-window-ms,   SYN-flood heuristic (on, 2000ms, 128, 0.75)\n"
	    "  syn-signature-min-samples, syn-signature-failed-ratio\n"
	    "  ws-close-after-violations                 drop a client after this many flood hits (64)\n"
	    "  log-blocked-dials                         log every failed dial with the client address (off)\n"
	    "  reputation, reputation-store,             IP reputation scoring, persisted as JSON\n"
	    "  reputation-{warn,throttle,strict},        score thresholds (21 / 51 / 81)\n"
	    "  reputation-save-interval-s                write the store this often (30; 0 = never, not even at stop)\n"
	    "  reputation-decay-per-hour, reputation-evict-after-days,\n"
	    "  reputation-weight EVENT:N, reputation-dest-weight EVENT:N\n"
	    "  proxy URL                                 upstream socks5:// (socks5h://) or http:// for outbound TCP\n"
	    "  proxy-udp direct|refuse                   with a proxy: relay UDP directly, or refuse it (refuse)\n"
	    "  proxy-only-to CIDR                        with a proxy: only TCP that resolved into these goes through it;\n"
	    "                                            the rest is dialled here (repeatable; none = all TCP proxied)\n"
	    "  proxy-client-key BOOL                     give the proxy a key per client as its user name, and pick\n"
	    "                                            a WARP tunnel for UDP by client and site (off)\n"
	    "  proxy-client-key-secret S                 what the keys are made with, 16+ characters (random per start)\n"
	    "  udp-warp-marks M,M,...                    UDP through WARP (Linux, CAP_NET_ADMIN): the tunnels' fwmarks\n"
	    "  udp-warp-state PATH                       the router's healthy tunnels (JSON), re-read when it changes\n"
	    "  udp-warp-state-max-age-s                  an older state file is ignored: UDP goes unmarked (60; 0 = never)\n"
	    "  udp-warp-fallback direct|refuse           no healthy tunnel for the family: unmarked, or refuse (refuse)\n"
	    "  tcp-warp BOOL                             mark TCP dialled here (not proxied) from the same state (off)\n"
	    "  tcp-warp-fallback direct|refuse           TCP with no tunnel, no usable state or no mark (refuse)\n"
	    "  warp-bypass-host NAME                     never through WARP: unmarked ('*.name' = its subdomains)\n"
	    "  dns-server IP[:PORT]                      ask this server, not the system resolver; IPv6 in\n"
	    "                                            brackets, port 53 unless given (repeatable)\n"
	    "  dns-ttl-s, dns-negative-ttl-s, dns-order, dns-timeout-ms\n"
	    "  max-pending-lookups-per-ip                lookups one client IP may have in the resolver at once;\n"
	    "                                            one more closes 0x49, a violation (128; 0 = no limit)\n");
	printf(
	    "  buffer-remaining                          CONTINUE window in packets (128)\n"
	    "  stream-queue-max, conn-queue-max          bytes queued toward remotes: per stream (128 MiB, closes\n"
	    "                                            0x49), per client (256 MiB, pauses its reads)\n"
	    "  server-queue-max, server-queue-max-per-ip bytes queued toward clients and remotes: by every client\n"
	    "                                            (4 GiB), by one client IP (1 GiB); past it, more pauses\n"
	    "  max-message-size, ws-write-high-water, socket-buffer-size\n"
	    "  upload-window                             bytes a client may have in flight toward its remotes,\n"
	    "                                            shared by its streams (0 = ws-write-high-water)\n"
	    "  client-recv-buffer                        SO_RCVBUF for client sockets when the host's rmem_max allows\n"
	    "                                            it (8 MiB; 0 = leave to the kernel)\n"
	    "  udp-recv-buffer                           SO_RCVBUF for each UDP stream's socket, past rmem_max\n"
	    "                                            with CAP_NET_ADMIN (1 MiB; 0 = leave to the kernel)\n"
	    "  udp-recv-buffer-per-conn                  the most one connection's UDP streams ask for together,\n"
	    "                                            at least udp-recv-buffer; the rest keep the kernel's (8 MiB)\n"
	    "  udp-recv-buffer-total, udp-recv-buffer-per-ip\n"
	    "                                            requested buffer budget across the server (64 MiB)\n"
	    "                                            and one client IP (8 MiB); 0 removes either cap\n"
	    "  max-streams-per-conn                      0 = unlimited (2048)\n"
	    "  connect-timeout-ms, handshake-timeout-ms  15000, 10000\n"
	    "  family-fallback-ms                        a connect with the other family still to try: at most (3000)\n"
	    "  client-write-timeout-s                    close a client that has read nothing of what is queued\n"
	    "                                            for it for this long (120; 0 = never)\n"
	    "  idle-timeout-s                            close a client with no streams that sent nothing for\n"
	    "                                            this long (0 = never)\n"
	    "  drain-timeout-s                           on SIGTERM or SIGINT, stop accepting and wait this long at\n"
	    "                                            most for the open streams to end (0 = stop at once)\n"
	    "  worker-watchdog-s                         end the process, with the stuck thread's crash report, when\n"
	    "                                            a worker's loop has not come round for this long (0 = never)\n"
	    "  busy-poll-us                              after a busy loop iteration, poll this many microseconds\n"
	    "                                            before sleeping: lower latency, more CPU (0 = off)\n"
	    "  resolver-threads, tcp-nodelay, tcp-quickack, listen-backlog, non-ws-response\n"
	    "  serve-webclient                           serve the built-in browser client on GET / (on)\n"
	    "  webclient-wisp-url URL                    ws(s):// URL the web client offers by default (its origin)\n"
	    "  log-level                                 debug|info|warn|error|none (info)\n"
	    "  log-dir, log-retention-days               prune persisted log files older than N days (/var/log/holywisp, 7)\n"
	    "  stop-on-stdin-eof                         shut down when stdin closes: for a parent process that\n"
	    "                                            holds a pipe to it, never under a service manager (off)\n");
	printf(
	    "  webtransport                              also listen for WebTransport (HTTP/3 over QUIC, UDP) (off)\n"
	    "  webtransport-host, webtransport-port      UDP bind address and port (host, and port's number)\n"
	    "  webtransport-url URL                      https:// URL GET /webtransport.json names (the page's origin)\n"
	    "  webtransport-cert, webtransport-key       PEM chain and ECDSA P-256 key to use instead of the\n"
	    "                                            rotating self-signed certificate, read again for new\n"
	    "                                            sessions when either file changes (none)\n"
	    "  webtransport-cert-dir DIR                 <host>.pem files (chain and P-256 key) picked by the\n"
	    "                                            client's SNI, read again when they change (none)\n"
	    "  webtransport-path [HOST] /PATH            admit sessions only for this path, and what is under\n"
	    "                                            it (/ alone for /), on HOST or any host; repeatable\n"
	    "                                            (every path)\n"
	    "  webtransport-reset-key-file FILE          the stateless-reset key, kept across restarts; made\n"
	    "                                            (0600) when missing (none: a new key each start)\n"
	    "  webtransport-idle-timeout-s               QUIC idle timeout (30)\n"
	    "  webtransport-max-handshakes               QUIC handshakes in progress per worker (1024)\n"
	    "  webtransport-retry-threshold              handshakes per worker past which every Initial gets a\n"
	    "                                            Retry (64)\n"
	    "  webtransport-congestion-control           bbr, bbr2 or newreno: how fast QUIC sends to a client;\n"
	    "                                            bbr2 also bounds its flight where loss passes 2%% (bbr)\n"
	    "  webtransport-lanes N                      QUIC streams one v2 session's Wisp may ride, the\n"
	    "                                            first included; 0 or 1 for one, at most 16 (8)\n"
	    "  vlan                                      virtual LAN for v2 clients (INFO 0xE6): rooms, a vIP per\n"
	    "                                            member, streams between members (off)\n"
	    "  vlan-prefix CIDR                          the vLAN's IPv4 network, length 8 to 24 (10.66.0.0/16)\n"
	    "  vlan-room-members, vlan-lobby-members     members of a room, of the lobby (64 / 1024)\n"
	    "  vlan-max-rooms                            rooms on the server, idle ones included (4096)\n"
	    "  vlan-joins-per-ip-per-minute              JOINs per client IP (30)\n"
	    "  vlan-listeners, vlan-services             listeners and announced services per member (16 / 8)\n"
	    "  vlan-announces-per-minute                 ANNOUNCE, WITHDRAW, RENAME and owner ops per member (60)\n"
	    "  vlan-accepts-per-listener                 open streams one member has been given by ACCEPT (256)\n"
	    "  vlan-broadcasts-per-second                broadcast and multicast datagrams per member (20)\n"
	    "  vlan-room-list                            entries on a room's whitelist, and on its ban list (256)\n"
	    "  vlan-room-idle-s                          how long an empty room lives (1800)\n"
	    "  vlan-id-secret S                          key of player ids and vIP choice, 16+ characters\n"
	    "                                            (random per start: vIPs then change across restarts)\n"
	    "  transparent-domain HOST                   allow transparent HTTP/S streams (type 0x04, ext 0xE5)\n"
	    "                                            for HOST (wildcards *.example.com); repeatable (off)\n"
	    "  transparent-timeout-ms                    upstream timeout for transparent HTTP/S streams (30000)\n"
	    "  transparent-insecure                      skip upstream TLS cert verification for transparent\n"
	    "                                            streams; for local testing only (off)\n"
	    "  transparent-backend URL                   loopback http:// URL for per-request /_thttp/decide\n"
	    "  transparent-ad-origin ORIGIN              Origin/Referer for ad-network requests (default https://fracit.al, off disables)\n"
	    "                                            policy hooks (used by the Node wrapper; none)\n");
	printf("  site-config FILE                          mount a declarative site/app manifest (repeatable; none)\n"
	       "  site-dir DIR                              load all *.conf site manifests from DIR (none)\n"
	       "  nginx-config FILE                         load an OpenResty/Nginx-style edge config (none)\n"
	       "\n"
	       "  --check-config                            parse and check the configuration as a start would,\n"
	       "                                            bind nothing, and exit 0 (it would start) or 1\n"
	       "  --version, --help\n");
}

int hw_config_parse_args(hw_server_config *cfg, int argc, char **argv, char *err, size_t err_cap) {
	// First pass: --config, so flags given alongside it override the file regardless of order.
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!a) break;
		const char *path = NULL;
		if (!strcmp(a, "--config") || !strcmp(a, "-c")) {
			if (i + 1 >= argc) {
				snprintf(err, err_cap, "--config needs a path");
				return -1;
			}
			path = argv[++i];
		} else if (!strncmp(a, "--config=", 9)) {
			path = a + 9;
		}
		if (path && hw_config_load_file(cfg, path, err, err_cap) != 0) return -1;
	}
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!a) break;
		if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
			hw_config_usage(argv[0]);
			return 1;
		}
		if (!strcmp(a, "--version") || !strcmp(a, "-V")) {
			printf("holywisp %s%s\n", HW_VERSION, HW_VERSION_SUFFIX);
			return 1;
		}
		if (!strcmp(a, "--config") || !strcmp(a, "-c")) {
			i++;
			continue;
		}
		if (!strncmp(a, "--config=", 9)) continue;
		if (strncmp(a, "--", 2) != 0) {
			snprintf(err, err_cap, "unexpected argument '%s'", a);
			return -1;
		}
		char key[64];
		const char *value;
		const char *eq = strchr(a, '=');
		if (eq) {
			size_t kl = (size_t)(eq - a - 2);
			if (kl >= sizeof(key)) {
				snprintf(err, err_cap, "option too long: %s", a);
				return -1;
			}
			memcpy(key, a + 2, kl);
			key[kl] = '\0';
			value = eq + 1;
		} else {
			size_t kl = strlen(a + 2);
			if (kl >= sizeof(key)) {
				snprintf(err, err_cap, "option too long: %s", a);
				return -1;
			}
			memcpy(key, a + 2, kl + 1);
			// Boolean flags may stand alone: --allow-loopback means true.
			if (i + 1 < argc && argv[i + 1] && strncmp(argv[i + 1], "--", 2) != 0) {
				value = argv[++i];
			} else {
				value = "true";
			}
		}
		if (hw_config_set(cfg, key, value, err, err_cap) != 0) return -1;
	}
	return 0;
}
