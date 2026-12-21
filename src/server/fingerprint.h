/*
 * server/fingerprint.h - Inbound TLS (JA3/JA4) and HTTP (JA4H) client fingerprinting,
 * bot-likelihood scoring, and outbound browser-mimic HTTP request header formatting.
 *
 * Pure value types and stateless functions with no heap allocation and no thread state; safe to
 * call from any worker thread.
 */
#ifndef HOLYWISP_SERVER_FINGERPRINT_H
#define HOLYWISP_SERVER_FINGERPRINT_H

#include <stddef.h>
#include <stdint.h>

#define HW_FP_MAX_CIPHERS 64
#define HW_FP_MAX_EXTS    64
#define HW_FP_MAX_GROUPS  32
#define HW_FP_MAX_EC_FMTS 16
#define HW_FP_MAX_SIGALGS 32
#define HW_FP_MAX_ALPN    8
#define HW_FP_ALPN_NAME   32
#define HW_FP_SNI_MAX     256

#define HW_FP_MAX_HEADERS  64
#define HW_FP_HDR_NAME_MAX 64
#define HW_FP_HDR_VAL_MAX  256
#define HW_FP_MAX_COOKIES  32
#define HW_FP_COOKIE_MAX   64

#define HW_FP_MAX_SIGNALS 24
#define HW_FP_SHA256_HEX  65
#define HW_FP_JA3_RAW_MAX 1024
#define HW_FP_JA4_TLS_MAX 64
#define HW_FP_JA4H_MAX    80

typedef enum {
	HW_FP_TRANSPORT_HTTP1 = 0,
	HW_FP_TRANSPORT_TLS_HTTP1 = 1,
	HW_FP_TRANSPORT_TLS_HTTP2 = 2,
	HW_FP_TRANSPORT_QUIC_H3 = 3,
} hw_fp_transport;

typedef struct hw_fp_tls {
	int present;
	int from_raw_hello; // 1 if parsed from ClientHello bytes, 0 if populated from metadata only
	int is_quic;        // 1 if parsed from a raw QUIC TLS 1.3 handshake message (no record header)

	uint16_t legacy_version; // ClientHello.client_version (typically 0x0303)
	uint16_t max_version;    // Highest non-GREASE version from supported_versions or legacy_version

	uint16_t ciphers[HW_FP_MAX_CIPHERS];
	size_t cipher_count;

	uint16_t extensions[HW_FP_MAX_EXTS];
	size_t extension_count;

	uint16_t groups[HW_FP_MAX_GROUPS];
	size_t group_count;

	uint8_t ec_point_formats[HW_FP_MAX_EC_FMTS];
	size_t ec_point_format_count;

	uint16_t sig_algs[HW_FP_MAX_SIGALGS];
	size_t sig_alg_count;

	char alpn[HW_FP_MAX_ALPN][HW_FP_ALPN_NAME];
	size_t alpn_count;

	char sni[HW_FP_SNI_MAX];
	int has_sni;
	int has_alpn;
	int grease_count;

	char ja3_raw[HW_FP_JA3_RAW_MAX];
	char ja3_sha256[HW_FP_SHA256_HEX];
	char ja4_tls[HW_FP_JA4_TLS_MAX];
} hw_fp_tls;

typedef struct hw_fp_hdr {
	char name[HW_FP_HDR_NAME_MAX];       // original wire casing
	char name_lower[HW_FP_HDR_NAME_MAX]; // ASCII-lowercased name
	char value[HW_FP_HDR_VAL_MAX];       // trimmed value (truncated if longer)
} hw_fp_hdr;

typedef struct hw_fp_http {
	int present;
	hw_fp_transport transport;

	char method[16];
	char version[16];

	hw_fp_hdr headers[HW_FP_MAX_HEADERS];
	size_t header_count;

	char cookie_names[HW_FP_MAX_COOKIES][HW_FP_COOKIE_MAX];
	size_t cookie_count;

	char user_agent[HW_FP_HDR_VAL_MAX];
	char accept_lang[16]; // 4-char JA4H language tag (e.g. "enus" or "0000")

	int has_host;
	int has_accept;
	int has_accept_encoding;
	int has_accept_language;
	int has_sec_fetch_site;
	int has_sec_fetch_mode;
	int has_sec_ch_ua;
	int has_sec_ch_ua_mobile;
	int has_sec_ch_ua_platform;
	int has_upgrade_insecure;
	int has_referer;
	int has_cookie;
	int host_index;       // -1 if absent
	int user_agent_index; // -1 if absent
	int accept_index;     // -1 if absent

	char header_order_hash[HW_FP_SHA256_HEX];
	char ja4h[HW_FP_JA4H_MAX];
} hw_fp_http;

typedef struct hw_fp_client {
	hw_fp_tls tls;
	hw_fp_http http;
	char combined_hash[HW_FP_SHA256_HEX];
} hw_fp_client;

typedef enum {
	HW_FP_VERDICT_HUMAN = 0,
	HW_FP_VERDICT_SUSPECT = 1,
	HW_FP_VERDICT_BOT = 2,
} hw_fp_verdict;

typedef struct hw_fp_signal {
	const char *id;
	int weight;
	int hard;
	char detail[128];
} hw_fp_signal;

typedef struct hw_fp_profile {
	int suspect_threshold; // default 35
	int bot_threshold;     // default 80
	int max_score;         // default 45 (aligned with estrogen detect.ts maxScore policy)
	int require_tls;       // 0 = score HTTP-only without penalty; 1 = penalize missing TLS
} hw_fp_profile;

typedef struct hw_fp_score_result {
	int score;              // 0..100 clamped bot-likelihood score
	int raw_score;          // unclamped sum of triggered signal weights
	int hard_fail;          // 1 if any hard automation indicator fired
	int challenge_required; // 1 if hard_fail || score > profile.max_score
	hw_fp_verdict verdict;
	char signals_hash[17]; // 16-hex SHA-256 of triggered "id:weight" list (matches estrogen detect.ts)
	hw_fp_signal signals[HW_FP_MAX_SIGNALS];
	size_t signal_count;
} hw_fp_score_result;

typedef enum {
	HW_FP_MIMIC_OFF = 0,
	HW_FP_MIMIC_CHROME_WIN = 1,
	HW_FP_MIMIC_CHROME_LINUX = 2,
} hw_fp_mimic_mode;

typedef struct hw_fp_mimic_config {
	hw_fp_mimic_mode mode;
	uint32_t ua_rotation_seed;
	int include_sec_fetch;
	const char *sec_fetch_site;
	const char *sec_fetch_mode;
	const char *sec_fetch_dest;
	const char *accept_lang;
} hw_fp_mimic_config;

typedef struct hw_fp_mimic_profile {
	const char *name;
	const char *platform;
	const char *const *header_order;
	size_t header_order_count;
	const char *alpn_csv;
	const uint16_t *tls_ciphers;
	size_t tls_cipher_count;
	const uint16_t *tls_extensions;
	size_t tls_extension_count;
	const uint16_t *tls_groups;
	size_t tls_group_count;
	const uint16_t *tls_sig_algs;
	size_t tls_sig_alg_count;
	uint16_t min_tls_version;
} hw_fp_mimic_profile;

// Parse a raw TLS ClientHello (either a full TLS 0x16 record or a raw 0x01 handshake message as
// carried by QUIC) and compute its JA3-style and JA4-style fingerprints.
// Returns 1 on complete parse, 0 if truncated/incomplete, -1 on malformed input.
int hw_fp_tls_parse(const uint8_t *buf, size_t len, hw_fp_tls *out);

// Populate a metadata-only TLS fingerprint when raw ClientHello bytes are unavailable (e.g.
// post-handshake OpenSSL SNI + negotiated ALPN). Returns 0 on success, -1 on invalid arguments.
int hw_fp_tls_from_meta(const char *sni, const char *alpn, uint16_t tls_version, hw_fp_tls *out);

// Parse a raw HTTP/1.x request head (before any parser reorders or normalizes headers), extract
// header order + casing and cookie order, and compute a JA4H-style HTTP fingerprint.
// Returns 0 on success, -1 on malformed or incomplete request head.
int hw_fp_http_parse(const uint8_t *raw, size_t len, hw_fp_transport transport, hw_fp_http *out);

// Combine TLS (if present) and HTTP (if present) fingerprints into `fp->combined_hash`.
// Returns 0 on success, -1 if neither TLS nor HTTP is present or `fp` is NULL.
int hw_fp_client_finalize(hw_fp_client *fp);

// Fill `profile` with the default scoring thresholds (suspect=35, bot=80, max_score=45).
void hw_fp_profile_defaults(hw_fp_profile *profile);

// Evaluate `fp` against `profile` (or defaults if NULL), populating `out` with the 0..100 score,
// verdict, and triggered signals. Returns the 0..100 score on success, or -1 on invalid arguments.
int hw_fingerprint_score(const hw_fp_client *fp, const hw_fp_profile *profile, hw_fp_score_result *out);

// Fill `cfg` with default outbound mimic settings (mode=OFF, Chrome navigation hints).
void hw_fp_mimic_config_defaults(hw_fp_mimic_config *cfg);

// Return the static browser profile metadata for `mode` (or NULL if `mode == HW_FP_MIMIC_OFF`).
const hw_fp_mimic_profile *hw_fp_mimic_get_profile(hw_fp_mimic_mode mode);

// Select a version-matched User-Agent and sec-ch-ua pair for `mode` and `seed`.
// Returns 0 on success, -1 if mode is OFF or out-of-range.
int hw_fp_mimic_select_ua(hw_fp_mimic_mode mode, uint32_t seed, const char **ua_out, const char **sec_ch_ua_out,
                          const char **platform_out);

// Format an outbound HTTP/1.1 request head into `out[0..cap)` using the configured mimic mode.
// When `cfg->mode != HW_FP_MIMIC_OFF`, headers are emitted in exact Chrome wire order and casing,
// with caller-supplied `extra` headers overriding matching slots in-place or appended after the
// standard Chrome header block. Rejects CRLF injection.
// Returns 0 on success (writing byte count to `*out_len`), -1 on invalid input or small buffer.
int hw_fp_mimic_format_http1(const hw_fp_mimic_config *cfg, const char *method, const char *path, const char *host,
                             const hw_fp_hdr *extra, size_t extra_count, char *out, size_t cap, size_t *out_len);

#endif
