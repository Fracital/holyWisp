/*
 * server/acme_client.h - native C11 ACME v2 (RFC 8555) HTTP-01 certificate issuer and renewer.
 *
 * Uses OpenSSL (libcrypto/libssl) for P-256 account/leaf keys, ES256 JWS, CSR with SAN, and
 * HTTPS/HTTP ACME directory communication. Coordinates across edge instances via
 * hw_cert_cache_lock_acquire/release, publishes HTTP-01 challenges via hw_cert_cache_acme_set,
 * stores OpenResty-compatible JSON in Redis `auto-ssl:<domain>:latest`, and invalidates local
 * TCP/QUIC SNI caches on issuance.
 *
 * Threads: hw_acme_client_enqueue() and hw_acme_client_challenge_get() are safe from any thread
 * and never block on network or Redis I/O. Issuance, linkroute:v1 eligibility checks, and periodic
 * 30-day renewal checks run on a dedicated background thread (`hw-acme`).
 */
#ifndef HOLYWISP_SERVER_ACME_CLIENT_H
#define HOLYWISP_SERVER_ACME_CLIENT_H

#include "redis_cert.h"
#include "site.h"
#include "tls_tcp.h"

#include <stddef.h>
#include <stdint.h>

#define HW_ACME_DEFAULT_DIRECTORY          "https://acme-v02.api.letsencrypt.org/directory"
#define HW_ACME_RENEW_WINDOW_S             (30LL * 86400LL)
#define HW_ACME_DEFAULT_LOCK_TTL_MS        120000ULL
#define HW_ACME_DEFAULT_POLL_MS            1000U
#define HW_ACME_DEFAULT_POLL_TIMEOUT_MS    60000U
#define HW_ACME_DEFAULT_HTTP_TIMEOUT_MS    10000U
#define HW_ACME_DEFAULT_RENEW_INTERVAL_S   3600U
#define HW_ACME_DEFAULT_BACKOFF_MIN_MS     60000U
#define HW_ACME_DEFAULT_BACKOFF_MAX_MS     86400000U
#define HW_ACME_DEFAULT_DNS_BACKOFF_MIN_MS 3600000U
#define HW_ACME_MAX_SELF_IPS               8

typedef void (*hw_acme_invalidate_cb)(void *ud, const char *domain);

typedef struct hw_acme_config {
	char directory_url[256];             // ACME v2 directory URL (default Let's Encrypt v2)
	char contact_email[128];             // optional contact email for newAccount registration
	char redis_cert_pattern[128];        // Redis key pattern (default "auto-ssl:%s:latest")
	char linkroute_key[128];             // Redis hash key for BYOD domain gate (default "linkroute:v1")
	char account_key_redis[128];         // Redis key for persisted P-256 account PEM
	char account_key_pem[4096];          // optional caller-supplied P-256 account PEM
	const char *ca_file;                 // optional CA PEM path for HTTPS directory (NULL = system)
	int verify_tls;                      // 1 to verify ACME server TLS cert (default 1), 0 for local tests
	hw_cert_cache *cert_cache;           // non-owning cert cache for locks + HTTP-01 challenge store
	hw_redis *redis;                     // optional non-owning Redis client (defaults to cert_cache redis)
	hw_site_table *sites;                // optional site table (refcounted by acme_client)
	hw_tls_tcp_ctx *tls_ctx;             // optional non-owning TCP TLS ctx to invalidate on issuance
	hw_acme_invalidate_cb on_cert_ready; // optional callback (e.g. QUIC SNI cache invalidation)
	void *on_cert_ready_ud;
	uint32_t renew_before_s;                     // renew certificates expiring within this window (default 30d)
	uint32_t renew_check_interval_s;             // periodic renewal scan interval (default 3600s)
	uint32_t poll_interval_ms;                   // challenge/order poll interval (default 1000ms)
	uint32_t poll_timeout_ms;                    // max wait for challenge/order (default 60000ms)
	uint32_t http_timeout_ms;                    // HTTP request timeout (default 10000ms)
	uint32_t backoff_min_ms;                     // per-domain failure backoff base (default 60000ms)
	uint32_t backoff_max_ms;                     // per-domain failure backoff cap (default 86400000ms / 24h)
	uint32_t dns_backoff_min_ms;                 // DNS preflight mismatch backoff base (default 3600000ms / 1h)
	char expected_ips[HW_ACME_MAX_SELF_IPS][64]; // optional edge public IPs (from `self-ip`)
	int expected_ip_count;
} hw_acme_config;

typedef struct hw_acme_client hw_acme_client;

void hw_acme_config_defaults(hw_acme_config *cfg);

hw_acme_client *hw_acme_client_new(const hw_acme_config *cfg);
void hw_acme_client_free(hw_acme_client *c);

// Thread-safe runtime wiring updates (safe before or while worker thread runs).
void hw_acme_client_set_sites(hw_acme_client *c, hw_site_table *sites);
void hw_acme_client_set_tls_ctx(hw_acme_client *c, hw_tls_tcp_ctx *tls_ctx);
void hw_acme_client_set_invalidate_cb(hw_acme_client *c, hw_acme_invalidate_cb cb, void *ud);

// Validate and normalize a DNS hostname (lowercase, single trailing dot stripped).
// Rejects IPv4/IPv6 literals, wildcards, ports, underscores, control chars, and single-label names.
// Returns 0 on success (`out` filled), -1 on invalid domain.
int hw_acme_validate_domain(const char *domain, char out[256]);

// Domain eligibility gate: checks DNS syntax, then checks whether `domain` matches a configured
// server_name in `sites` or exists in the Redis `linkroute:v1` hash.
// Returns:
//   1  eligible (writes normalized domain to `norm_out` when non-NULL)
//   0  ineligible (IP literal, invalid hostname, or unknown domain)
//  -1  transient error (e.g. Redis outage while checking linkroute:v1).
int hw_acme_domain_eligible(hw_acme_client *c, const char *domain, char norm_out[256]);

// Non-blocking enqueue of `domain` for background ACME issuance/renewal.
// Validates DNS syntax locally and skips domains currently queued or in failure backoff.
// Returns 0 if queued/tracked, -1 if client is NULL or domain syntax is invalid.
int hw_acme_client_enqueue(hw_acme_client *c, const char *domain);

// Process a single domain synchronously on the caller's thread (primarily for tests and renewal).
// Returns 1 if a new certificate was issued and stored, 0 if skipped (ineligible, valid >30d, or
// lock held by another node), or -1 on error.
int hw_acme_client_process_domain(hw_acme_client *c, const char *domain);

// Check all tracked domains and configured explicit server_names for certs expiring within
// `renew_before_s` and renew them. Returns number of renewed certs (>= 0), or -1 on invalid arg.
int hw_acme_client_check_renewals(hw_acme_client *c);

// Lookup an active in-memory HTTP-01 challenge key authorization by token.
// Returns 1 if found, 0 if not found, -1 on invalid arguments.
int hw_acme_client_challenge_get(hw_acme_client *c, const char *token, char *out, size_t out_cap);

// Check whether `domain` resolves to a public IP (and matches `expected_ips` when configured).
// Returns 1 if DNS matches, 0 if NXDOMAIN/NODATA/mismatch, -1 on transient resolver error.
int hw_acme_dns_preflight(hw_acme_client *c, const char *domain);

#endif
