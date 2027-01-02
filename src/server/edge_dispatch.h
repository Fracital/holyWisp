/*
 * server/edge_dispatch.h - unified HTTP (:80) and HTTPS (:443) edge request dispatcher.
 *
 * Connects hw_nginx_config / hw_site_table, hw_byod_router (linkroute:v1), hw_cert_cache
 * (ACME HTTP-01 challenges), hw_cdn_cache, and hw_hdr_norm so conn.c can serve all edge
 * HTTP/HTTPS traffic cleanly.
 */
#ifndef HOLYWISP_SERVER_EDGE_DISPATCH_H
#define HOLYWISP_SERVER_EDGE_DISPATCH_H

#include "byod_router.h"
#include "cdn_cache.h"
#include "hdr_norm.h"
#include "nginx_conf.h"
#include "redis_cert.h"
#include "rproxy.h"
#include "site.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#define HW_EDGE_MAX_ACME_FORWARDS    16
#define HW_EDGE_DEFAULT_CACHE_TTL_MS 60000ULL

typedef struct hw_edge_acme_forward {
	char host[128];
	char upstream_host[64];
	uint16_t upstream_port;
} hw_edge_acme_forward;

typedef struct hw_acme_client hw_acme_client;

typedef struct hw_edge_dispatcher {
	hw_nginx_config *nginx_cfg;
	hw_site_table *sites;
	int owns_sites_ref;
	int sites_mu_init;
	pthread_mutex_t sites_mu;
	hw_cert_cache *cert_cache;
	hw_acme_client *acme;
	hw_byod_router *byod;
	hw_cdn_cache *cdn;
	hw_edge_acme_forward acme_forwards[HW_EDGE_MAX_ACME_FORWARDS];
	size_t acme_forward_count;
	uint64_t default_cache_ttl_ms;
} hw_edge_dispatcher;

typedef struct hw_edge_route_result {
	const hw_nginx_server *nginx_server;
	const hw_nginx_location *nginx_location;
	const hw_site *site;
	const hw_site_route *site_route;
	int is_byod;
	char byod_site[HW_BYOD_SITE_MAX];
} hw_edge_route_result;

// Zero-initialize `disp`, set default_cache_ttl_ms, and populate the default ACME-forward table
// (divide.eli.gift -> 172.16.5.1:80, 91.199.82.174 -> 172.16.5.48:80).
void hw_edge_dispatcher_init(hw_edge_dispatcher *disp);

// Atomically replace `disp->sites` with a refcounted reference to `sites` (or NULL to release).
void hw_edge_dispatcher_set_sites(hw_edge_dispatcher *disp, hw_site_table *sites);
// Release any refcounted `sites` pointer and destroy `sites_mu` (optional for stack structs with NULL sites).
void hw_edge_dispatcher_destroy(hw_edge_dispatcher *disp);

// Add or update an ACME HTTP-01 forwarding entry for `host` -> `upstream_host:upstream_port`.
// Returns 0 on success, -1 on invalid arguments or table full.
int hw_edge_dispatcher_add_acme_forward(hw_edge_dispatcher *disp, const char *host, const char *upstream_host,
                                        uint16_t upstream_port);

// Look up an ACME HTTP-01 forward entry for `host` (optional :port stripped, case-insensitive).
// Returns the matching entry or NULL if not found.
const hw_edge_acme_forward *hw_edge_lookup_acme_forward(const hw_edge_dispatcher *disp, const char *host);

// Handle a plaintext HTTP (:80) request:
//   - /.well-known/acme-challenge/<token>: looks up token in disp->cert_cache and writes
//     `HTTP/1.1 200 OK` (returns 1). If not found and `host` is in acme_forwards, returns 0 so
//     the caller can forward the challenge upstream; otherwise writes 404 Not Found (returns 1).
//   - Host `divide.eli.gift`: writes 301 redirect to `https://divide.eli.gift:8006<req_uri>` (returns 1).
//   - Any other host: writes 301 redirect to `https://<host><req_uri>` (returns 1).
// Returns 1 if handled (response written to out_buf[0..*out_len)), 0 if caller should forward
// via acme_forwards, or -1 on invalid arguments, header injection, or insufficient out_cap.
int hw_edge_handle_http80(hw_edge_dispatcher *disp, const char *host, const char *path, const char *req_uri,
                          char *out_buf, size_t out_cap, size_t *out_len);

// Resolve an unregistered/BYOD host using `disp->byod` (linkroute:v1), defaulting to "fracital"
// when `disp` or `disp->byod` is NULL or the host is unregistered.
// Returns 0 on success, -1 on invalid arguments or insufficient out_site_cap.
int hw_edge_resolve_byod(hw_edge_dispatcher *disp, const char *host, char *out_site, size_t out_site_cap);

// Match a request against nginx_cfg, sites, and BYOD fallback.
// Returns 0 on success, -1 on invalid arguments.
int hw_edge_resolve_route(hw_edge_dispatcher *disp, const char *host, uint16_t port, const char *req_target,
                          hw_edge_route_result *out);

// Normalize/deduplicate `raw_headers` via hw_hdr_norm, store cacheable 200 responses into
// `disp->cdn` when `cache_key` is non-NULL, and format the complete HTTP/1.1 response
// (status line + normalized headers + CRLF + body) into `out_buf`.
// Returns 0 on success, -1 on invalid arguments, malformed/injected headers, or insufficient out_cap.
int hw_edge_prepare_response(hw_edge_dispatcher *disp, const hw_cdn_key *cache_key, int status, const char *raw_headers,
                             const uint8_t *body, size_t body_len, uint8_t *out_buf, size_t out_cap, size_t *out_len);

// Check `disp->cdn` for a fresh HW_CDN_HIT matching `cache_key` and format a complete
// `HTTP/1.1 200 OK` response with `X-Cache: HIT` into `out_buf`.
// Returns 1 on fresh hit, 0 on miss/stale, or -1 on invalid arguments or insufficient out_cap.
int hw_edge_lookup_cache(hw_edge_dispatcher *disp, const hw_cdn_key *cache_key, uint8_t *out_buf, size_t out_cap,
                         size_t *out_len);

#endif
