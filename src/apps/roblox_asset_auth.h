/*
 * src/apps/roblox_asset_auth.h - Authenticated Roblox assetdelivery session and fetcher.
 *
 * Manages an in-memory Roblox `.ROBLOSECURITY` session cookie loaded with strict source
 * precedence (env ROBLOX_SESSION_COOKIE -> /etc/holywisp/roblox-session.conf -> explicit path)
 * and a static-file permission guard (refuses world-accessible session files). Performs HTTPS
 * GET requests to assetdelivery.roblox.com and thumbnails.roblox.com via runtime dlopen(libcurl)
 * with zero compile-time or link-time third-party dependency.
 *
 * Thread safety: all public functions are safe to call from any thread. Session state and the
 * failing-ID list are guarded by internal mutexes, and libcurl is initialized once via
 * pthread_once. The cookie value is never logged, echoed, or written to stdout/stderr, and is
 * scrubbed from memory on free.
 */
#ifndef HOLYWISP_ROBLOX_ASSET_AUTH_H
#define HOLYWISP_ROBLOX_ASSET_AUTH_H

#include <stddef.h>
#include <stdint.h>

#define HW_ROBLOX_SESSION_ENV     "ROBLOX_SESSION_COOKIE"
#define HW_ROBLOX_SESSION_CONF    "/etc/holywisp/roblox-session.conf"
#define HW_ROBLOX_THUMB_BATCH_MAX 20U

typedef struct hw_roblox_asset_failure {
	uint64_t asset_id;
	long http_status; // 0 when transport/libcurl error occurred before an HTTP status
	int err_no;
} hw_roblox_asset_failure;

// Load the Roblox session cookie into memory following source precedence:
//   1. Environment variable ROBLOX_SESSION_COOKIE
//   2. Default config file /etc/holywisp/roblox-session.conf (mode 0600, must not be world-accessible)
//   3. Caller-supplied `path` (optional, may be NULL; must not be world-accessible)
// Accepts `ROBLOSECURITY=<value>` and legacy `.ROBLOSECURITY=<value>` lines. Never logs the
// secret. Returns 0 on success, -1 on failure (with errno set).
int hw_roblox_asset_session_load(const char *path);

// Format the HTTP Cookie request header ("Cookie: .ROBLOSECURITY=<value>") into `out` (capacity
// `outsz` bytes, NUL-terminated). Never prints or logs the secret. Returns 0 on success, -1 on
// failure (ENOENT if no session is loaded, ENOBUFS if `outsz` is too small, EINVAL on bad args).
int hw_roblox_asset_cookie_header(char *out, size_t outsz);

// GET https://assetdelivery.roblox.com/v1/asset/?id=<asset_id> (or /v1/asset/?hash=<asset_id>
// when `use_hash` is non-zero), following up to 5 redirects with User-Agent "Roblox/WinInet" and
// the loaded Cookie header (tries ".ROBLOSECURITY" first, falls back once to "ROBLOSECURITY" on
// HTTP 401). On 2xx, allocates `*out_buf` (caller frees with free()) and sets `*out_len`,
// returning 0. On failure or non-2xx status, records the failing ID, sets `*out_buf = NULL`,
// `*out_len = 0`, and returns -1.
// Note: for 64-bit Roblox asset IDs (> INT_MAX, e.g. 7108851308 or 112672322113504), use
// hw_roblox_asset_fetch_id().
int hw_roblox_asset_fetch(int asset_id, int use_hash, char **out_buf, size_t *out_len);

// 64-bit asset ID variant of hw_roblox_asset_fetch() for modern Roblox asset IDs exceeding
// 32-bit INT_MAX (e.g. 7108851308, 112672322113504). Same ownership and return contract.
int hw_roblox_asset_fetch_id(uint64_t asset_id, int use_hash, char **out_buf, size_t *out_len);

// GET https://assetdelivery.roblox.com/v2/assetId/<asset_id> (JSON metadata). Same ownership,
// cookie fallback, and failing-ID tracking contract as hw_roblox_asset_fetch_id().
int hw_roblox_asset_fetch_metadata(uint64_t asset_id, char **out_buf, size_t *out_len);

// GET https://assetdelivery.roblox.com/v1/asset/?hash=<hash>, following up to 5 redirects
// with the loaded Cookie header. Same ownership and return contract as hw_roblox_asset_fetch().
int hw_roblox_asset_fetch_by_hash(const char *hash, char **out_buf, size_t *out_len);

// GET https://thumbnails.roblox.com/v1/assets?assetIds=<asset_id>&size=<size>x<size>&format=Png&isCircular=false
// with bounded backoff on HTTP 429. Same ownership and return contract.
int hw_roblox_asset_fetch_thumbnail(uint64_t asset_id, int size, char **out_buf, size_t *out_len);

// Batched thumbnail GET for 1..HW_ROBLOX_THUMB_BATCH_MAX (20) asset IDs per request with bounded
// backoff on HTTP 429. Returns -1 (EINVAL) if count == 0 or count > HW_ROBLOX_THUMB_BATCH_MAX.
int hw_roblox_asset_fetch_thumbnails_batch(const uint64_t *asset_ids, size_t count, int size, char **out_buf,
                                           size_t *out_len);

// Copy recorded failing asset IDs into `out` (up to `max_out` entries) and return the number
// copied, or return the total count of recorded failures when `out == NULL` or `max_out == 0`.
size_t hw_roblox_asset_failures_get(hw_roblox_asset_failure *out, size_t max_out);

// Return 1 if `asset_id` is currently recorded in the failing-ID list, 0 otherwise.
int hw_roblox_asset_is_failed(uint64_t asset_id);

// Clear the recorded failing-ID list.
void hw_roblox_asset_failures_clear(void);

// Scrub and release the in-memory Roblox session cookie and clear recorded failures.
void hw_roblox_asset_session_free(void);

#endif
