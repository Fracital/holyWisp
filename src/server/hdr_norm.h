/*
 * server/hdr_norm.h - Response header canonicalizer, deduplicator, and RFC 9110 HTTP date and
 * conditional request helpers. Pure value types with no heap allocation and no thread state.
 */
#ifndef HOLYWISP_SERVER_HDR_NORM_H
#define HOLYWISP_SERVER_HDR_NORM_H

#include <stddef.h>
#include <stdint.h>

#define HW_HDR_LIST_MAX 64
#define HW_HDR_NAME_MAX 80
#define HW_HDR_VAL_MAX  4096

typedef struct hw_hdr_entry {
	char name[HW_HDR_NAME_MAX];
	char value[HW_HDR_VAL_MAX];
} hw_hdr_entry;

typedef struct hw_hdr_list {
	hw_hdr_entry items[HW_HDR_LIST_MAX];
	size_t count;
} hw_hdr_list;

// Initialize an empty response header list.
void hw_hdr_list_init(hw_hdr_list *hl);

// Add a header to the list with injection checks, software-disclosure stripping, Vary token
// merging, and singleton last-writer-wins deduplication. Multi-value headers (Set-Cookie, Link,
// Warning, WWW-Authenticate, and other non-singletons) are preserved in order.
// Returns 0 on success (including stripped headers), -1 on invalid input or capacity overflow.
int hw_hdr_list_add(hw_hdr_list *hl, const char *name, const char *value);

// Format the header list as `Name: Value\r\n` lines into `out` (NUL-terminated).
// Writes the byte length (excluding the NUL terminator) to `len_out` if non-NULL.
// Returns 0 on success, -1 on invalid arguments or insufficient capacity.
int hw_hdr_list_format(const hw_hdr_list *hl, char *out, size_t cap, size_t *len_out);

// Parse an upstream HTTP/1.1 response head (status line, headers, and terminating `\r\n\r\n`),
// normalize and deduplicate all headers, and emit a clean HTTP/1.1 response head into `out`.
// Writes the output byte length to `out_len` if non-NULL.
// Returns 0 on success, -1 on malformed input, injection attempt, or insufficient capacity.
int hw_hdr_normalize_http1_head(const uint8_t *raw_head, size_t raw_len, uint8_t *out, size_t out_cap, size_t *out_len);

// Format `unix_sec` as an RFC 9110 IMF-fixdate (e.g. "Mon, 14 Dec 2026 22:57:06 GMT") using
// thread-safe gmtime_r. Requires `cap >= 30`. Returns 0 on success, -1 on failure.
int hw_http_format_date(int64_t unix_sec, char *out, size_t cap);

// Parse an RFC 9110 IMF-fixdate ("Mon, 14 Dec 2026 22:57:06 GMT") into UTC Unix seconds without
// locale or timezone dependence. Returns 0 on success, -1 on invalid syntax or calendar date.
int hw_http_parse_date(const char *s, int64_t *unix_sec_out);

// Evaluate an `If-Modified-Since` header against `mtime_sec` (RFC 9110 Section 13.1.3).
// Returns 1 if the resource is not modified (mtime_sec <= ims_sec), 0 otherwise or on parse error.
int hw_http_if_modified_since_304(const char *ims_hdr, int64_t mtime_sec);

// Evaluate an `If-Range` header against `etag` and `mtime_sec` (RFC 9110 Section 13.1.5).
// Matches only on strong ETag equality (never weak `W/` tags) or exact Last-Modified date equality.
// Returns 1 if 206 Partial Content is allowed, 0 if the server must send a full 200 OK response.
int hw_http_if_range_matches(const char *if_range_hdr, const char *etag, int64_t mtime_sec);

#endif
