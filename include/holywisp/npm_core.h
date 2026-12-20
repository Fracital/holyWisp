/*
 * holywisp/npm_core.h - pure C11 npm core primitives: SRI (sha512-base64), semver & range
 * matching, CRC-32 + RFC 1951/1952 gzip with zip-bomb caps and eStargz-style footer index,
 * HNPK mmap packument sidecar, and safe CAS storage / package name canonicalization.
 */
#ifndef HOLYWISP_NPM_CORE_H
#define HOLYWISP_NPM_CORE_H

#include "holywisp/sha512.h"

#include <stddef.h>
#include <stdint.h>

/* ---- SRI (sha512-<base64>) ---- */

#define HW_SRI_MAX_LEN 128

// Constant-time comparison of two 64-byte SHA-512 digests. Returns 1 if equal, 0 otherwise.
int hw_sri_digest_eq(const uint8_t a[HW_SHA512_LEN], const uint8_t b[HW_SHA512_LEN]);

// Format digest as "sha512-<base64>". Returns 0 on success, -1 if out_cap is too small.
int hw_sri_format_sha512(const uint8_t digest[HW_SHA512_LEN], char *out, size_t out_cap);

// Parse "sha512-<base64>" into 64 raw digest bytes. Returns 0 on success, -1 on invalid input.
int hw_sri_parse_sha512(const char *sri, uint8_t out[HW_SHA512_LEN]);

// Hash data with SHA-512 and compare against SRI string. Returns 0 on match, -1 otherwise.
int hw_sri_verify_sha512(const char *sri, const void *data, size_t len);

/* ---- Semver & range matching ---- */

#define HW_SEMVER_TAG_MAX 64

typedef struct {
	uint64_t major;
	uint64_t minor;
	uint64_t patch;
	int has_pre;
	char pre[HW_SEMVER_TAG_MAX];
	char build[HW_SEMVER_TAG_MAX];
} hw_semver;

typedef struct {
	const char *name;    // package name to match, or "*" for any
	const char *range;   // optional requested range to match (NULL or "*" matches any)
	const char *version; // replacement version or range
} hw_semver_override;

// Parse a semantic version string (optional leading 'v' or '='). Returns 0 on success, -1 on error.
int hw_semver_parse(const char *str, hw_semver *out);

// Compare two semver values per SemVer 2.0.0 (build metadata ignored). Returns <0, 0, or >0.
int hw_semver_cmp(const hw_semver *a, const hw_semver *b);

// Evaluate whether v satisfies range. Supports ^, ~, >=, <=, >, <, =, ||, *, x/X, hyphen ranges,
// and prerelease tags. Returns 1 if satisfied, 0 if not, -1 on malformed range.
int hw_semver_satisfies(const hw_semver *v, const char *range);

// Convenience wrapper parsing ver and checking range. Returns 1, 0, or -1 on parse error.
int hw_semver_satisfies_str(const char *ver, const char *range);

// Look up an override replacement for pkg_name / req_range. Returns replacement string or NULL.
const char *hw_semver_override_lookup(const hw_semver_override *rules, size_t nrules, const char *pkg_name,
                                      const char *req_range);

/* ---- CRC-32, RFC 1951/1952 gzip, and eStargz-style footer index ---- */

#define HW_ESTARGZ_PATH_MAX    256
#define HW_ESTARGZ_TRAILER_LEN 47

typedef struct {
	size_t max_output_bytes; // 0 uses default 64 MiB
	size_t max_ratio;        // 0 uses default 1024x
} hw_gz_limits;

typedef struct {
	char path[HW_ESTARGZ_PATH_MAX];
	uint64_t comp_offset; // byte offset of this file's gzip member
	uint64_t comp_size;   // byte length of this file's gzip member
	uint64_t raw_size;    // uncompressed file content length
	uint8_t sha512[HW_SHA512_LEN];
} hw_estargz_entry;

typedef struct {
	hw_estargz_entry *entries;
	size_t count;
	uint64_t footer_offset;
	uint64_t footer_size;
} hw_estargz_index;

uint32_t hw_crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t hw_crc32(const void *data, size_t len);

// Inflate one or more concatenated RFC 1952 gzip members with zip-bomb caps.
// Caller frees *out. Returns 0 on success, -1 on error (truncated, bad CRC/ISIZE, limit exceeded).
int hw_gz_inflate(const uint8_t *in, size_t in_len, const hw_gz_limits *limits, uint8_t **out, size_t *out_len);

// Write a single RFC 1952 gzip member (stored blocks when use_fixed_huffman == 0,
// fixed-Huffman RFC 1951 deflate otherwise). Caller frees *out. Returns 0 on success, -1 on error.
int hw_gz_write_member(const uint8_t *in, size_t in_len, int use_fixed_huffman, uint8_t **out, size_t *out_len);

// Build a standard tar.gz made of concatenated gzip members (one per file, tar end blocks,
// footer index member, and fixed 47-byte gzip trailer member). Caller frees *out and calls
// hw_estargz_index_clear(out_index). Returns 0 on success, -1 on error.
int hw_estargz_build_tar_gz(const char *const *paths, const uint8_t *const *contents, const size_t *sizes,
                            size_t count, uint8_t **out, size_t *out_len, hw_estargz_index *out_index);

// Read the fixed 47-byte trailer from the tail of an archive built by hw_estargz_build_tar_gz.
// Returns 0 on success, -1 if invalid.
int hw_estargz_read_trailer(const uint8_t *tail, size_t tail_len, uint64_t *footer_offset, uint64_t *footer_size);

// Parse the footer gzip member into out_index. Caller calls hw_estargz_index_clear(out_index).
// Returns 0 on success, -1 on error.
int hw_estargz_parse_footer(const uint8_t *footer_gz, size_t footer_gz_len, hw_estargz_index *out_index);

// Extract a single file's raw contents from its gzip member slice (verified against entry->sha512).
// Caller frees *out. Returns 0 on success, -1 on error.
int hw_estargz_extract_entry(const uint8_t *member_gz, size_t member_gz_len, const hw_estargz_entry *entry,
                             const hw_gz_limits *limits, uint8_t **out, size_t *out_len);

void hw_estargz_index_clear(hw_estargz_index *idx);

/* ---- HNPK mmap packument sidecar ---- */

#define HW_HNPK_VERSION 1

#define HW_HNPK_PUBLIC    ((uint8_t)1)
#define HW_HNPK_R2_SYNCED ((uint8_t)2)
#define HW_HNPK_PINNED    ((uint8_t)4)

typedef struct {
	const char *version;
	uint64_t tarball_size;
	uint8_t sha512[HW_SHA512_LEN];
	uint32_t flags;
} hw_hnpk_version_in;

typedef struct {
	const char *tag;
	uint32_t version_idx;
} hw_hnpk_dist_tag_in;

typedef struct {
	const char *version;
	size_t version_len;
	uint64_t tarball_size;
	const uint8_t *sha512; // 64 raw bytes inside the HNPK buffer
	uint32_t flags;
} hw_hnpk_version_info;

typedef struct {
	const uint8_t *base;
	size_t size;
	const char *pkg_name;
	size_t pkg_name_len;
	uint32_t version_count;
	uint32_t dist_tag_count;
	uint32_t versions_off;
	uint32_t dist_tags_off;
	uint32_t install_json_off;
	uint32_t install_json_len;
	uint32_t strings_off;
	uint32_t strings_len;
} hw_hnpk_view;

typedef struct {
	uint8_t *base;
	size_t size;
	int fd;
	hw_hnpk_view view;
} hw_hnpk_mmap;

// Build an HNPK sidecar image in memory. Caller frees *out. Returns 0 on success, -1 on error.
int hw_hnpk_build(const char *pkg_name, uint8_t flags, const hw_hnpk_version_in *versions, size_t version_count,
                  const hw_hnpk_dist_tag_in *dist_tags, size_t dist_tag_count, const uint8_t *install_json,
                  size_t install_json_len, uint8_t **out, size_t *out_len);

// Validate and attach a read-only view onto an HNPK byte buffer. Returns 0 on success, -1 on error.
int hw_hnpk_open_buf(const uint8_t *buf, size_t len, hw_hnpk_view *out);

// Atomically write an HNPK image to path (temp file + fsync + rename). Returns 0 on success, -1 on error.
int hw_hnpk_write_file(const char *path, const uint8_t *buf, size_t len);

// Mmap an HNPK sidecar file. Returns 0 on success, -1 on error.
int hw_hnpk_mmap_open(const char *path, int writable, hw_hnpk_mmap *out);
void hw_hnpk_mmap_close(hw_hnpk_mmap *m);

// Atomic operations on the HNPK header flags byte.
uint8_t hw_hnpk_get_flags(const hw_hnpk_view *v);
void hw_hnpk_set_flags(uint8_t *base, uint8_t flags);
uint8_t hw_hnpk_or_flags(uint8_t *base, uint8_t mask);

// Lookups inside a validated HNPK view. Return 0 on success, -1 if not found / out of range.
int hw_hnpk_get_version(const hw_hnpk_view *v, uint32_t idx, hw_hnpk_version_info *out);
int hw_hnpk_find_version(const hw_hnpk_view *v, const char *version, hw_hnpk_version_info *out);
int hw_hnpk_find_dist_tag(const hw_hnpk_view *v, const char *tag, uint32_t *out_version_idx);
int hw_hnpk_get_install_json(const hw_hnpk_view *v, const uint8_t **out_ptr, size_t *out_len);

/* ---- CAS paths & package name canonicalization ---- */

#define HW_NPM_NAME_MAX 214
#define HW_CAS_HEX_LEN  (HW_SHA512_LEN * 2 + 1)

// Validate and canonicalize an npm package name (decodes %2f/%2F; rejects "..", "//",
// control chars, whitespace, empty names, malformed scopes, >214 chars). Returns 0 or -1.
int hw_npm_canon_name(const char *raw, char *out, size_t out_cap);

// Encode 64-byte SHA-512 digest as 128 lowercase hex characters + NUL. Returns 0 or -1.
int hw_cas_hex_sha512(const uint8_t sha512[HW_SHA512_LEN], char out[HW_CAS_HEX_LEN]);

// Build "<root>/sha512/<aa>/<bb>/<hex>.tgz". Returns 0 on success, -1 if invalid or too small.
int hw_cas_path(const char *root, const uint8_t sha512[HW_SHA512_LEN], char *out, size_t out_cap);

// Atomically write data into the CAS at "<root>/sha512/<aa>/<bb>/<hex>.tgz" (mkdir -p, temp,
// fsync, rename). If out_path is non-NULL, writes the final path. Returns 0 or -1.
int hw_cas_write_atomic(const char *root, const uint8_t sha512[HW_SHA512_LEN], const uint8_t *data, size_t len,
                        char *out_path, size_t out_cap);

/* ---- Pipeline signing & deterministic tree attestation ---- */

typedef struct {
	const char *path;     // POSIX relative path
	uint32_t mode;        // POSIX mode bits (formatted as octal)
	uint64_t size;        // file byte length
	uint8_t sha512[HW_SHA512_LEN];
} hw_npm_tree_entry;

typedef struct {
	const char *pkg;
	const char *ver;
	uint8_t tarball_sha512[HW_SHA512_LEN];
	uint8_t tree_sha512[HW_SHA512_LEN];
	const char *signer_key_id;
	const char *git_sha;
	uint64_t ts;
	uint8_t sig[64];
} hw_npm_attestation;

// Compute deterministic SHA-512 over file entries sorted by POSIX relative path
// (excluding ".holywisp-attest.json"), hashing "<path>\0<mode_octal>\0<size>\0<file_sha512_hex>\n".
// Returns 0 on success, -1 on error.
int hw_npm_tree_hash(const hw_npm_tree_entry *entries, size_t count, uint8_t out[HW_SHA512_LEN]);

// Format the canonical attestation signing message:
// "holywisp-attest-v1\n<pkg>@<ver>\n<tarball_sha512_hex>\n<tree_sha512_hex>\n<signer_key_id>\n<git_sha>\n<ts>\n"
// Returns bytes written (excluding NUL) on success, -1 on error or truncation.
int hw_npm_attest_format(const hw_npm_attestation *att, char *out, size_t out_cap);

// Verify att->sig against pubkey using Ed25519 over the canonical attestation message.
// Returns 0 when valid, -1 when invalid.
int hw_npm_attest_verify(const hw_npm_attestation *att, const uint8_t pubkey[32]);

#endif
