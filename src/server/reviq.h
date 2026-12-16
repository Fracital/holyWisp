/*
 * server/reviq.h - Rev.IQ auto-injector and default transparent ad-network domain list.
 *
 * Manages global and per-host Rev.IQ site-ID configuration (with hot-reloadable KV config
 * loading), populates default Rev.IQ and ad-network transparent domains into an hw_hostlist,
 * and idempotently injects the Rev.IQ async script tag into uncompressed HTML <head> blocks
 * with strict token validation against HTML/XSS injection.
 */
#ifndef HOLYWISP_SERVER_REVIQ_H
#define HOLYWISP_SERVER_REVIQ_H

#include "holywisp/filter.h"

#include <stddef.h>
#include <stdint.h>

#define HW_REVIQ_MAX_HOSTS            128
#define HW_REVIQ_HOST_LEN             256
#define HW_REVIQ_SITE_ID_LEN          128
#define HW_REVIQ_SCRIPT_BASE_LEN      256
#define HW_REVIQ_DEFAULT_DOMAIN_COUNT 40
#define HW_REVIQ_DEFAULT_SCRIPT_BASE  "https://cdn.rev.iq/tag.js"

typedef struct hw_reviq_host_entry {
	char host[HW_REVIQ_HOST_LEN];       // normalized lowercase exact host or "*.suffix"
	char site_id[HW_REVIQ_SITE_ID_LEN]; // empty when disabled
	int disabled;                       // 1 to suppress injection for this host
} hw_reviq_host_entry;

typedef struct hw_reviq_cfg {
	int enabled;
	char default_site_id[HW_REVIQ_SITE_ID_LEN];
	char script_base[HW_REVIQ_SCRIPT_BASE_LEN];
	hw_reviq_host_entry hosts[HW_REVIQ_MAX_HOSTS];
	int host_count;
} hw_reviq_cfg;

// Populate dst with the default Rev.IQ and ad-network transparent domains.
// Returns 0 on success, -1 on error (NULL dst or hostlist capacity exceeded).
int hw_reviq_apply_default_domains(hw_hostlist *dst);

// Returns 1 if host matches any ad-network domain in REVIQ_DEFAULT_DOMAINS (excludes diagnostic httpbin.org).
int hw_reviq_is_ad_domain(const char *host, size_t host_len);

// Initialize cfg with defaults (disabled, empty default_site_id, default script_base).
void hw_reviq_cfg_defaults(hw_reviq_cfg *cfg);

// Strictly validate a host or site_id token: non-empty, ASCII [A-Za-z0-9._-] only.
// Returns 1 if valid, 0 otherwise.
int hw_reviq_valid_token(const char *s);

// Set the global default site_id (NULL or "" clears it). Returns 0 on success, -1 if invalid.
int hw_reviq_cfg_set_default_site(hw_reviq_cfg *cfg, const char *site_id);

// Set the script base URL (must start with "https://" and contain only safe URL chars).
// Returns 0 on success, -1 if invalid.
int hw_reviq_cfg_set_script_base(hw_reviq_cfg *cfg, const char *url);

// Add or update a per-host site_id rule. host may be an exact hostname or "*.suffix".
// Passing NULL, "", "off", or "disabled" for site_id disables injection for that host.
// Returns 0 on success, -1 on invalid input or table full.
int hw_reviq_cfg_add_host(hw_reviq_cfg *cfg, const char *host, const char *site_id);

// Parse a KV config text into cfg atomically (cfg is only updated if parsing succeeds).
// Supported keys: enabled, site_id / default_site_id, script_base, host.<domain> = <site_id|off>.
// Returns 0 on success, -1 on parse or validation error.
int hw_reviq_cfg_load_text(hw_reviq_cfg *cfg, const char *text);

// Hot-reload cfg from a KV config file on disk. Preserves existing cfg on error.
// Returns 0 on success, -1 on I/O or parse error.
int hw_reviq_cfg_load_file(hw_reviq_cfg *cfg, const char *path);

// Resolve the active site_id for host into out_site_id.
// Returns 1 if active (out_site_id populated), 0 if disabled/unconfigured, -1 on invalid host/args.
int hw_reviq_resolve_site_id(const hw_reviq_cfg *cfg, const char *host, char *out_site_id, size_t cap);

// Inject the configured Rev.IQ <script async src="https://..."></script> tag into uncompressed HTML
// immediately after <head ...> (skipping <header>) or before </head>.
// Idempotent: skips injection if the Rev.IQ tag is already present, if disabled, or if not HTML.
// Returns 1 if injected (*out is malloc'd, caller frees), 0 if unchanged (no alloc), -1 on error.
int hw_reviq_inject_head(const hw_reviq_cfg *cfg, const char *host, const uint8_t *html, size_t html_len, uint8_t **out,
                         size_t *out_len);

#endif
