/*
 * server/holt_guard.h - native Holt client guard (_cv cookie v0x03, cover/gate/scraper/referer
 * checks) and stateless Wisp handshake ticket verification (holt-wisp-v1).
 *
 * Byte-for-byte wire compatible with libhw_holt.so (/home/dev/src/holt/src/c/client_guard.c).
 */
#ifndef HOLYWISP_SERVER_HOLT_GUARD_H
#define HOLYWISP_SERVER_HOLT_GUARD_H

#include <stddef.h>
#include <stdint.h>

#define HW_HOLT_CV_VERSION   0x03u
#define HW_HOLT_CV_PLAIN_LEN 32
#define HW_HOLT_CV_RAW_LEN   (1 + 12 + HW_HOLT_CV_PLAIN_LEN + 16) /* 61 bytes */

#define HW_HOLT_CV_PASS  0x01u
#define HW_HOLT_CV_DTEMP 0x02u
#define HW_HOLT_CV_DPERM 0x03u

typedef struct hw_holt_cv_result {
	uint8_t kind;     /* HW_HOLT_CV_PASS, HW_HOLT_CV_DTEMP, HW_HOLT_CV_DPERM */
	uint32_t exp_sec; /* UTC unix seconds */
} hw_holt_cv_result;

typedef struct hw_holt_ticket_result {
	int ok;
	int ip_match;
	int64_t exp_ms;
	char nonce[32];
	char reason[32];
} hw_holt_ticket_result;

/*
 * Return site_secret if non-empty, else check HOLT_GUARD_SECRET, HOLT_CV_SECRET,
 * and HOLT_SECRET in the environment. Returns NULL when no secret is configured.
 */
const char *hw_holt_resolve_secret(const char *site_secret);

/* Format "<browser>|<os>" matching holt_guard_ua_family() exactly. */
int hw_holt_ua_family(const char *ua, char *out, size_t cap);

/* Classifiers matching holt_guard_is_filter_vendor_referer() and obvious scraper UAs. */
int hw_holt_is_filter_vendor_referer(const char *referer);
int hw_holt_is_obvious_scraper_ua(const char *ua);

/* Returns 1 for guard/API/health/ACME/static-asset paths that bypass the HTML gate. */
int hw_holt_is_bypass_path(const char *path);

/* Extract _cv cookie value from a Cookie header. 0 on success, -1 if absent. */
int hw_holt_read_cv_cookie(const char *cookie_hdr, char *out, size_t cap);

/* Seal a v0x03 _cv cookie (used by unit tests). 0 on success, -1 on error. */
int hw_holt_seal_cv_cookie(const char *secret, uint8_t kind, uint32_t exp_sec, const char *user_agent, char *val_out,
                           size_t val_cap);

/* Open and verify a v0x03 _cv cookie against secret, user_agent, and now_sec (0 = wall clock). */
int hw_holt_open_cv_cookie(const char *secret, const char *val, const char *user_agent, uint32_t now_sec,
                           hw_holt_cv_result *out);

/* Normalize IPv4 -> a.b.c.0/24 or IPv6 -> xxxx:xxxx:xxxx:xxxx::/64 (strips ::ffff:). */
int hw_holt_normalize_wisp_net(const char *raw_ip, char *out, size_t cap);

/* Extract /s/<body.mac> ticket from a request URI. Returns 1 if found, 0 otherwise. */
int hw_holt_extract_wisp_ticket(const char *uri, char *token_out, size_t token_cap);

/* Mint a stateless holt-wisp-v1 ticket (used by unit tests). 0 on success, -1 on error. */
int hw_holt_mint_wisp_ticket(const char *secret, const char *user_agent, const char *ip, uint32_t ttl_sec,
                             int64_t now_ms, char *token_out, size_t token_cap, int64_t *exp_ms_out, char *nonce_out,
                             size_t nonce_cap);

/* Verify a holt-wisp-v1 ticket. Sets out->ok = 1 on pass, or out->reason on rejection. */
void hw_holt_verify_wisp_ticket(const char *raw_token, const char *secret, const char *user_agent, const char *ip,
                                int check_ip, int64_t now_ms, hw_holt_ticket_result *out);

/* Render neutral decoy HTML, lightweight gate HTML, and 403 filter-blocked HTML into buf. Returns bytes written or -1.
 */
int hw_holt_render_cover_html(char *buf, size_t cap);
int hw_holt_render_gate_html(const char *mount_prefix, char *buf, size_t cap);
int hw_holt_render_blocked_html(const char *host, const char *category, char *buf, size_t cap);

#endif
