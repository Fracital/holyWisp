/*
 * holywisp/localhost_dns.h - Loopback UDP DNS responder for RFC 6761 `*.localhost`
 * and system getaddrinfo() resolution.
 *
 * Pure C11 port of powerMouse/demo/localhostDns.js: binds a UDP4 socket on 127.0.0.1:0
 * and answers A (1) and AAAA (28) questions with TTL 30s. Names equal to `localhost`
 * or ending in `.localhost` always resolve to loopback (127.0.0.1 / ::1); other names
 * are resolved via getaddrinfo().
 */
#ifndef HOLYWISP_LOCALHOST_DNS_H
#define HOLYWISP_LOCALHOST_DNS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_LOCALHOST_DNS_TTL     30u
#define HW_LOCALHOST_DNS_UDP_MAX 512u

typedef struct hw_localhost_dns hw_localhost_dns;

/* Start a background UDP DNS responder bound to 127.0.0.1:0. Returns NULL on error. */
hw_localhost_dns *hw_localhost_dns_start(void);

/* Bound UDP port in host byte order, or 0 if srv is NULL. */
uint16_t hw_localhost_dns_port(const hw_localhost_dns *srv);

/* Bound address string "127.0.0.1:<port>", or "" if srv is NULL. */
const char *hw_localhost_dns_addr(const hw_localhost_dns *srv);

/* Stop the responder thread, close its socket, and free resources. */
void hw_localhost_dns_stop(hw_localhost_dns *srv);

/*
 * Build a DNS reply for a raw UDP query into `out` (at most `out_cap` bytes,
 * capped at HW_LOCALHOST_DNS_UDP_MAX). Returns the reply length in bytes, or 0
 * if the query should be ignored (malformed, QDCOUNT != 1, non-A/AAAA, or transient error).
 */
size_t hw_localhost_dns_handle_query(const uint8_t *query, size_t query_len, uint8_t *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif
