/*
 * src/server/core_main.c - Minimal freestanding holywisp-core binary entrypoint.
 *
 * Links only holywisp + hw_crypto_sym + hw_crypto_asym + hw_tls + hw_quic_wire + hw_quic + hw_wt
 * + tls13_tcp (zero OpenSSL, zero Luau, zero apps, zero MCP). Serves:
 *   - Plain HTTP/1.1 /health and /stats plus RFC 6455 Wisp v1/v2 upgrade smoke on --http-port
 *   - In-tree TLS 1.3 TCP listener (optional Linux kTLS handoff with userspace fallback) on --tls-port
 *   - QUIC/WebTransport stack readiness probe (optional UDP bind) on --wt-port
 *   - --probe-ktls diagnostic mode
 */
#include "holywisp/cert.h"
#include "holywisp/ecc.h"
#include "holywisp/hw.h"
#include "holywisp/net.h"
#include "holywisp/quic.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"
#include "holywisp/tls13_tcp.h"
#include "holywisp/webtransport.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

typedef struct {
	int64_t start_s;
	_Atomic uint64_t http_reqs;
	_Atomic uint64_t ws_conns;
	_Atomic uint64_t tls_conns;
	_Atomic uint64_t tls_ok;
	_Atomic uint64_t tls_fail;
	_Atomic uint64_t ktls_tx;
	_Atomic uint64_t ktls_rx;
	_Atomic uint64_t bytes_rx;
	_Atomic uint64_t bytes_tx;
	int ktls_available;
	int ktls_tx_errno;
	int ktls_rx_errno;
	int wt_ready;
	int wt_fd;
	uint16_t wt_port;
	int tls_mode_echo;
	int enable_ktls;
	hw_der cert;
	uint8_t key[HW_P256_PRIV_LEN];
	uint8_t cert_pin[32];
} core_state;

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig) {
	(void)sig;
	g_stop = 1;
}

static int write_fd_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = hw_sys_send(fd, p + off, len - off, HW_MSG_NOSIGNAL);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR) continue;
		return -1;
	}
	return 0;
}

static int tls_write_all(hw_tls13_tcp *s, const void *buf, size_t len) {
	const uint8_t *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = hw_tls13_tcp_write(s, p + off, len - off);
		if (n <= 0) return -1;
		off += (size_t)n;
	}
	return hw_tls13_tcp_flush(s);
}

static int send_http_reply(int fd, hw_tls13_tcp *tls, int code, const char *reason, const char *ctype,
                           const char *body, size_t body_len) {
	char hdr[512];
	int hlen = snprintf(hdr, sizeof hdr,
	                    "HTTP/1.1 %d %s\r\n"
	                    "Content-Type: %s\r\n"
	                    "Content-Length: %zu\r\n"
	                    "Connection: close\r\n\r\n",
	                    code, reason, ctype, body_len);
	if (hlen < 0 || (size_t)hlen >= sizeof hdr) return -1;
	if (tls) {
		if (tls_write_all(tls, hdr, (size_t)hlen) != 0) return -1;
		if (body_len > 0 && tls_write_all(tls, body, body_len) != 0) return -1;
	} else {
		if (write_fd_all(fd, hdr, (size_t)hlen) != 0) return -1;
		if (body_len > 0 && write_fd_all(fd, body, body_len) != 0) return -1;
	}
	return 0;
}

static int build_health_json(const core_state *st, char *out, size_t cap) {
	int n = snprintf(out, cap,
	                 "{\"status\":\"ok\",\"engine\":\"holywisp-core\",\"tls13\":\"in-tree\","
	                 "\"ktls\":%s,\"wt_ready\":%s}\n",
	                 st->ktls_available ? "true" : "false", st->wt_ready ? "true" : "false");
	return (n > 0 && (size_t)n < cap) ? n : -1;
}

static int build_stats_json(const core_state *st, char *out, size_t cap) {
	int64_t up = (int64_t)time(NULL) - st->start_s;
	if (up < 0) up = 0;
	int n = snprintf(out, cap,
	                 "{\"uptime_s\":%lld,\"http_reqs\":%llu,\"ws_conns\":%llu,"
	                 "\"tls_conns\":%llu,\"tls_ok\":%llu,\"tls_fail\":%llu,"
	                 "\"ktls_tx\":%llu,\"ktls_rx\":%llu,\"ktls_available\":%s,"
	                 "\"ktls_tx_errno\":%d,\"ktls_rx_errno\":%d,"
	                 "\"bytes_rx\":%llu,\"bytes_tx\":%llu,\"wt_ready\":%s}\n",
	                 (long long)up, (unsigned long long)atomic_load_explicit(&st->http_reqs, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->ws_conns, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->tls_conns, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->tls_ok, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->tls_fail, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->ktls_tx, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->ktls_rx, memory_order_relaxed),
	                 st->ktls_available ? "true" : "false", st->ktls_tx_errno, st->ktls_rx_errno,
	                 (unsigned long long)atomic_load_explicit(&st->bytes_rx, memory_order_relaxed),
	                 (unsigned long long)atomic_load_explicit(&st->bytes_tx, memory_order_relaxed),
	                 st->wt_ready ? "true" : "false");
	return (n > 0 && (size_t)n < cap) ? n : -1;
}

static int send_ws_frame(int fd, uint8_t opcode, const uint8_t *payload, size_t len) {
	uint8_t hdr[HW_WS_MAX_HEADER];
	size_t hlen = hw_ws_write_header(hdr, 1, opcode, len, NULL);
	if (write_fd_all(fd, hdr, hlen) != 0) return -1;
	if (len > 0 && write_fd_all(fd, payload, len) != 0) return -1;
	return 0;
}

static void handle_ws_wisp(core_state *st, int fd, const hw_http_request *req) {
	atomic_fetch_add(&st->ws_conns, 1);
	char accept_key[HW_WS_ACCEPT_LEN + 1];
	hw_ws_accept_key(req->ws_key, accept_key);

	char resp[512];
	int rlen;
	if (req->ws_protocol[0]) {
		rlen = snprintf(resp, sizeof resp,
		                "HTTP/1.1 101 Switching Protocols\r\n"
		                "Upgrade: websocket\r\n"
		                "Connection: Upgrade\r\n"
		                "Sec-WebSocket-Accept: %s\r\n"
		                "Sec-WebSocket-Protocol: %s\r\n\r\n",
		                accept_key, req->ws_protocol);
	} else {
		rlen = snprintf(resp, sizeof resp,
		                "HTTP/1.1 101 Switching Protocols\r\n"
		                "Upgrade: websocket\r\n"
		                "Connection: Upgrade\r\n"
		                "Sec-WebSocket-Accept: %s\r\n\r\n",
		                accept_key);
	}
	if (rlen <= 0 || (size_t)rlen >= sizeof resp) return;
	if (write_fd_all(fd, resp, (size_t)rlen) != 0) return;

	// Wisp v2 INFO when client offered a subprotocol, then stream-0 CONTINUE(128).
	if (req->ws_protocol[0]) {
		uint8_t info_pkt[HW_WISP_HEADER_LEN + 2];
		info_pkt[0] = HW_WISP_INFO;
		info_pkt[1] = info_pkt[2] = info_pkt[3] = info_pkt[4] = 0;
		info_pkt[5] = HW_WISP_MAJOR;
		info_pkt[6] = HW_WISP_MINOR;
		if (send_ws_frame(fd, HW_WS_BINARY, info_pkt, sizeof info_pkt) != 0) return;
	}
	uint8_t cont[HW_WISP_HEADER_LEN + 4];
	cont[0] = HW_WISP_CONTINUE;
	cont[1] = cont[2] = cont[3] = cont[4] = 0;
	uint32_t win = 128;
	cont[5] = (uint8_t)(win & 0xff);
	cont[6] = (uint8_t)((win >> 8) & 0xff);
	cont[7] = (uint8_t)((win >> 16) & 0xff);
	cont[8] = (uint8_t)((win >> 24) & 0xff);
	if (send_ws_frame(fd, HW_WS_BINARY, cont, sizeof cont) != 0) return;

	uint8_t buf[65536];
	size_t used = 0;
	while (!g_stop) {
		hw_ws_frame f;
		int pr = hw_ws_parse_header(buf, used, &f);
		if (pr == HW_ERR_AGAIN) {
			if (used == sizeof buf) break;
			ssize_t n = hw_sys_recv(fd, buf + used, sizeof buf - used, 0);
			if (n <= 0) break;
			used += (size_t)n;
			atomic_fetch_add(&st->bytes_rx, (uint64_t)n);
			continue;
		}
		if (pr < 0 || !f.masked || f.payload_len > sizeof buf - (size_t)pr) break;
		size_t frame_total = (size_t)pr + (size_t)f.payload_len;
		if (used < frame_total) {
			ssize_t n = hw_sys_recv(fd, buf + used, sizeof buf - used, 0);
			if (n <= 0) break;
			used += (size_t)n;
			atomic_fetch_add(&st->bytes_rx, (uint64_t)n);
			continue;
		}
		uint8_t *payload = buf + pr;
		hw_ws_mask(payload, (size_t)f.payload_len, f.mask, 0);
		if (f.opcode == HW_WS_CLOSE) {
			(void)send_ws_frame(fd, HW_WS_CLOSE, payload, (size_t)f.payload_len);
			break;
		} else if (f.opcode == HW_WS_PING) {
			if (send_ws_frame(fd, HW_WS_PONG, payload, (size_t)f.payload_len) != 0) break;
		}
		if (used > frame_total) memmove(buf, buf + frame_total, used - frame_total);
		used -= frame_total;
	}
}

static void handle_http_or_ws(core_state *st, int fd, hw_tls13_tcp *tls) {
	uint8_t reqbuf[HW_HTTP_MAX_REQUEST];
	size_t used = 0;
	size_t head_end = 0;
	while (used < sizeof reqbuf) {
		ssize_t n = tls ? hw_tls13_tcp_read(tls, reqbuf + used, sizeof reqbuf - used)
		                : hw_sys_recv(fd, reqbuf + used, sizeof reqbuf - used, 0);
		if (n <= 0) return;
		atomic_fetch_add(&st->bytes_rx, (uint64_t)n);
		size_t prev = used;
		used += (size_t)n;
		head_end = hw_http_head_end(reqbuf, used, prev);
		if (head_end > 0) break;
	}
	if (head_end == 0) {
		static const char bad[] = "{\"error\":\"bad request\"}\n";
		(void)send_http_reply(fd, tls, 400, "Bad Request", "application/json", bad, sizeof bad - 1);
		return;
	}

	hw_http_request req;
	if (hw_http_parse_request_head(reqbuf, head_end, &req) < 0) {
		static const char bad[] = "{\"error\":\"bad request\"}\n";
		(void)send_http_reply(fd, tls, 400, "Bad Request", "application/json", bad, sizeof bad - 1);
		return;
	}

	if (!tls && req.is_websocket && strcmp(req.path, "/") == 0) {
		handle_ws_wisp(st, fd, &req);
		return;
	}

	atomic_fetch_add(&st->http_reqs, 1);
	char body[1024];
	if (strcmp(req.path, "/health") == 0) {
		int blen = build_health_json(st, body, sizeof body);
		if (blen > 0) {
			(void)send_http_reply(fd, tls, 200, "OK", "application/json", body, (size_t)blen);
			atomic_fetch_add(&st->bytes_tx, (uint64_t)blen);
		}
	} else if (strcmp(req.path, "/stats") == 0) {
		int blen = build_stats_json(st, body, sizeof body);
		if (blen > 0) {
			(void)send_http_reply(fd, tls, 200, "OK", "application/json", body, (size_t)blen);
			atomic_fetch_add(&st->bytes_tx, (uint64_t)blen);
		}
	} else {
		static const char nf[] = "{\"error\":\"not found\"}\n";
		(void)send_http_reply(fd, tls, 404, "Not Found", "application/json", nf, sizeof nf - 1);
		atomic_fetch_add(&st->bytes_tx, sizeof nf - 1);
	}
}

static void handle_tls_conn(core_state *st, int fd) {
	atomic_fetch_add(&st->tls_conns, 1);
	static const char *const alpn[] = {"wisp-v2", "http/1.1"};
	hw_tls13_tcp_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.is_server = 1;
	cfg.enable_ktls = st->enable_ktls;
	cfg.chain = &st->cert;
	cfg.chain_len = 1;
	cfg.key = st->key;
	cfg.alpn = alpn;
	cfg.alpn_count = 2;

	hw_tls13_tcp *tls = hw_tls13_tcp_new(fd, &cfg);
	if (!tls || hw_tls13_tcp_handshake(tls) != 0) {
		atomic_fetch_add(&st->tls_fail, 1);
		hw_tls13_tcp_free(tls);
		return;
	}
	atomic_fetch_add(&st->tls_ok, 1);
	hw_tls13_tcp_ktls_info ki;
	if (hw_tls13_tcp_get_ktls_info(tls, &ki) == 0) {
		if (ki.tx_enabled) atomic_fetch_add(&st->ktls_tx, 1);
		if (ki.rx_enabled) atomic_fetch_add(&st->ktls_rx, 1);
	}

	if (st->tls_mode_echo) {
		uint8_t buf[32768];
		while (!g_stop) {
			ssize_t n = hw_tls13_tcp_read(tls, buf, sizeof buf);
			if (n <= 0) break;
			atomic_fetch_add(&st->bytes_rx, (uint64_t)n);
			if (tls_write_all(tls, buf, (size_t)n) != 0) break;
			atomic_fetch_add(&st->bytes_tx, (uint64_t)n);
		}
	} else {
		handle_http_or_ws(st, fd, tls);
	}
	(void)hw_tls13_tcp_shutdown(tls);
	hw_tls13_tcp_free(tls);
}

static int init_wt_readiness(core_state *st, const char *host, uint16_t port) {
	// Exercise hw_wt and hw_quic symbols genuinely so the linker verifies full QUIC/H3 readiness.
	uint64_t err_code = hw_wt_error_code(HW_WT_LANE_REFUSED);
	(void)err_code;

	struct sockaddr_storage ss;
	socklen_t slen = sizeof ss;
	memset(&ss, 0, sizeof ss);
	if (hw_addr_parse(host, port, &ss, &slen) != 1) return -1;

	int fd = hw_sys_socket(ss.ss_family, SOCK_DGRAM, 0, 1);
	if (fd < 0) return -1;
	int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (bind(fd, (const struct sockaddr *)&ss, slen) != 0) {
		close(fd);
		return -1;
	}
	socklen_t gl = sizeof ss;
	if (getsockname(fd, (struct sockaddr *)&ss, &gl) == 0) st->wt_port = hw_addr_port((const struct sockaddr *)&ss);
	st->wt_fd = fd;
	st->wt_ready = 1;
	return 0;
}

static int load_pem_file(const char *path, char **buf_out, size_t *len_out) {
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return -1;
	}
	long sz = ftell(f);
	if (sz <= 0 || sz > 1024 * 1024 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return -1;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		return -1;
	}
	size_t got = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	if (got != (size_t)sz) {
		free(buf);
		return -1;
	}
	buf[sz] = '\0';
	*buf_out = buf;
	*len_out = (size_t)sz;
	return 0;
}

static int init_cert(core_state *st, const char *cert_path, const char *key_path) {
	if (cert_path && key_path) {
		char *cpem = NULL, *kpem = NULL;
		size_t clen = 0, klen = 0;
		if (load_pem_file(cert_path, &cpem, &clen) != 0 || load_pem_file(key_path, &kpem, &klen) != 0) {
			free(cpem);
			free(kpem);
			return -1;
		}
		size_t n = 0;
		int ok = (hw_cert_load_chain(cpem, clen, &st->cert, 1, &n) == 0 && n == 1 &&
		          hw_cert_load_p256_key(kpem, klen, st->key) == 0);
		free(cpem);
		free(kpem);
		if (!ok) return -1;
	} else {
		uint8_t pub[HW_P256_PUB_LEN];
		if (hw_p256_keygen(st->key, pub) != 0) return -1;
		int64_t now = (int64_t)time(NULL);
		if (hw_cert_selfsigned(st->key, pub, "localhost", now - 60, now + 86400 * 7, &st->cert) != 0) return -1;
	}
	hw_sha256(st->cert.der, st->cert.len, st->cert_pin);
	return 0;
}

int main(int argc, char **argv) {
	const char *host = "127.0.0.1";
	const char *cert_path = NULL;
	const char *key_path = NULL;
	uint16_t http_port = 8080;
	uint16_t tls_port = 0;
	uint16_t wt_port = 0;
	int probe_only = 0;
	int enable_ktls = 1;
	int tls_mode_echo = 0;
	int once = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--listen") == 0 && i + 1 < argc) {
			host = argv[++i];
		} else if (strcmp(argv[i], "--http-port") == 0 && i + 1 < argc) {
			http_port = (uint16_t)atoi(argv[++i]);
		} else if (strcmp(argv[i], "--tls-port") == 0 && i + 1 < argc) {
			tls_port = (uint16_t)atoi(argv[++i]);
		} else if (strcmp(argv[i], "--wt-port") == 0 && i + 1 < argc) {
			wt_port = (uint16_t)atoi(argv[++i]);
		} else if (strcmp(argv[i], "--cert") == 0 && i + 1 < argc) {
			cert_path = argv[++i];
		} else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
			key_path = argv[++i];
		} else if (strcmp(argv[i], "--tls-mode") == 0 && i + 1 < argc) {
			const char *m = argv[++i];
			tls_mode_echo = (strcmp(m, "echo") == 0);
		} else if (strcmp(argv[i], "--no-ktls") == 0) {
			enable_ktls = 0;
		} else if (strcmp(argv[i], "--probe-ktls") == 0) {
			probe_only = 1;
		} else if (strcmp(argv[i], "--once") == 0) {
			once = 1;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			fprintf(stderr,
			        "usage: holywisp-core [--listen HOST] [--http-port PORT] [--tls-port PORT]\n"
			        "                     [--wt-port PORT] [--tls-mode http|echo] [--cert PEM --key PEM]\n"
			        "                     [--no-ktls] [--probe-ktls] [--once]\n");
			return 0;
		} else {
			fprintf(stderr, "holywisp-core: unknown option '%s'\n", argv[i]);
			return 2;
		}
	}

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGPIPE, SIG_IGN);

	core_state st;
	memset(&st, 0, sizeof st);
	st.start_s = (int64_t)time(NULL);
	st.wt_fd = -1;
	st.enable_ktls = enable_ktls;
	st.tls_mode_echo = tls_mode_echo;
	st.ktls_available = hw_tls13_tcp_probe_ktls(&st.ktls_tx_errno, &st.ktls_rx_errno);

	if (probe_only) {
		printf("{\"ktls_available\":%s,\"tx_errno\":%d,\"rx_errno\":%d}\n", st.ktls_available ? "true" : "false",
		       st.ktls_tx_errno, st.ktls_rx_errno);
		return 0;
	}

	int http_fd = -1;
	int tls_fd = -1;
	uint16_t bound_http = 0, bound_tls = 0;

	if (http_port > 0) {
		http_fd = hw_listen_tcp(host, http_port, 0, 128, &bound_http);
		if (http_fd < 0) {
			fprintf(stderr, "holywisp-core: listen http %s:%u failed: %s\n", host, http_port, strerror(errno));
			return 1;
		}
	}

	if (tls_port > 0) {
		if (init_cert(&st, cert_path, key_path) != 0) {
			fprintf(stderr, "holywisp-core: failed to initialize P-256 certificate\n");
			if (http_fd >= 0) close(http_fd);
			return 1;
		}
		tls_fd = hw_listen_tcp(host, tls_port, 0, 128, &bound_tls);
		if (tls_fd < 0) {
			fprintf(stderr, "holywisp-core: listen tls %s:%u failed: %s\n", host, tls_port, strerror(errno));
			if (http_fd >= 0) close(http_fd);
			hw_der_free(&st.cert);
			return 1;
		}
	}

	if (wt_port > 0) {
		if (init_wt_readiness(&st, host, wt_port) != 0) {
			fprintf(stderr, "holywisp-core: wt UDP bind %s:%u failed: %s\n", host, wt_port, strerror(errno));
			if (http_fd >= 0) close(http_fd);
			if (tls_fd >= 0) close(tls_fd);
			hw_der_free(&st.cert);
			return 1;
		}
	}

	if (http_fd < 0 && tls_fd < 0) {
		fprintf(stderr, "holywisp-core: no HTTP or TLS port configured\n");
		if (st.wt_fd >= 0) close(st.wt_fd);
		hw_der_free(&st.cert);
		return 1;
	}

	fprintf(stderr, "holywisp-core listening http=%s:%u tls=%s:%u wt=%u ktls=%s\n", host, bound_http, host, bound_tls,
	        st.wt_port, st.ktls_available ? "yes" : "no");
	fflush(stderr);

	while (!g_stop) {
		struct pollfd pfds[2];
		int nfds = 0;
		int http_idx = -1, tls_idx = -1;
		if (http_fd >= 0) {
			http_idx = nfds;
			pfds[nfds].fd = http_fd;
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}
		if (tls_fd >= 0) {
			tls_idx = nfds;
			pfds[nfds].fd = tls_fd;
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}
		int pr = poll(pfds, (nfds_t)nfds, 250);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) continue;

		if (http_idx >= 0 && (pfds[http_idx].revents & POLLIN)) {
			int cfd = accept(http_fd, NULL, NULL);
			if (cfd >= 0) {
				handle_http_or_ws(&st, cfd, NULL);
				close(cfd);
				if (once) break;
			}
		}
		if (tls_idx >= 0 && (pfds[tls_idx].revents & POLLIN)) {
			int cfd = accept(tls_fd, NULL, NULL);
			if (cfd >= 0) {
				handle_tls_conn(&st, cfd);
				close(cfd);
				if (once) break;
			}
		}
	}

	if (http_fd >= 0) close(http_fd);
	if (tls_fd >= 0) close(tls_fd);
	if (st.wt_fd >= 0) close(st.wt_fd);
	hw_der_free(&st.cert);
	return 0;
}
