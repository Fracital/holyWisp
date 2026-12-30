/*
 * engine/hwpk.h - HWPK v1 ultra-compressed game & community asset pack format.
 *
 * Pure C11 container with zero hard third-party dependencies: libzstd is loaded lazily via
 * hw_sys_dlopen() with dictionary training + long-distance matching (windowLog up to 27) and
 * transparent uncompressed fallback.
 *
 * Container layout (all fixed-header/TOC/footer integers are little-endian):
 *   [0 .. 79]            Fixed Header (80 bytes)
 *   [strtab_offset ..]   Global String Table (class names, prop names, URLs, identifiers)
 *   [dict_offset ..]     Optional trained Zstd dictionary
 *   [cas_blobs ..]       Global Content-Addressed Store (SHA-256 deduplicated blobs)
 *   [entry_blocks ..]    Independently compressed place / asset blocks (HTTP Range friendly)
 *   [cas_index_offset..] CAS Index Table (cas_count * 64-byte fixed records)
 *   [toc_offset ..]      Entry TOC Table (toc_count * 112-byte fixed records)
 *   [EOF - 80 .. EOF]    Fixed Footer (80 bytes, mirrors offsets + SHA-256 of index metadata)
 *
 * Threading: hw_hwpk_writer is single-threaded. hw_hwpk_reader may be shared across reader
 * threads only with external synchronization (file mode uses pread(2) without seeking, while
 * lazy string-table/dictionary caching is initialized at open time).
 */
#ifndef HOLYWISP_HWPK_H
#define HOLYWISP_HWPK_H

#include "holywisp/buf.h"
#include "holywisp/sha256.h"

#include "../apps/rcc_rooms.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Wire format constants (pinned for v1 interoperability) -----------------------------------

#define HW_HWPK_MAGIC            "HWPK\x01\x00\r\n"
#define HW_HWPK_MAGIC_LEN        8u
#define HW_HWPK_FOOTER_MAGIC     "HWPKEND\x01"
#define HW_HWPK_FOOTER_MAGIC_LEN 8u

#define HW_HWPK_VERSION         1u
#define HW_HWPK_HEADER_SIZE     80u
#define HW_HWPK_FOOTER_SIZE     80u
#define HW_HWPK_CAS_RECORD_SIZE 64u
#define HW_HWPK_TOC_RECORD_SIZE 112u

#define HW_HWPK_STR_NONE       0xFFFFFFFFu
#define HW_HWPK_CAS_NONE       0xFFFFFFFFu
#define HW_HWPK_MAX_WINDOW_LOG 27

// Header flags (uint32_t)
#define HW_HWPK_FLAG_HAS_DICT      (1u << 0)
#define HW_HWPK_FLAG_LDM           (1u << 1)
#define HW_HWPK_FLAG_STRTAB_ZSTD   (1u << 2)
#define HW_HWPK_FLAG_TOC_SORTED_ID (1u << 3)

// Entry flags (uint16_t)
#define HW_HWPK_EFLAG_USES_CAS     (1u << 0)
#define HW_HWPK_EFLAG_COLUMNAR_SOA (1u << 1)

typedef enum hw_hwpk_codec {
	HW_HWPK_CODEC_RAW = 0,
	HW_HWPK_CODEC_ZSTD = 1,
	HW_HWPK_CODEC_ZSTD_DICT = 2
} hw_hwpk_codec;

typedef enum hw_hwpk_entry_kind {
	HW_HWPK_ENTRY_PLACE = 1,
	HW_HWPK_ENTRY_ASSET = 2
} hw_hwpk_entry_kind;

typedef enum hw_hwpk_cas_kind {
	HW_HWPK_CAS_GENERIC = 0,
	HW_HWPK_CAS_SCRIPT = 1,
	HW_HWPK_CAS_SHARED_STRING = 2,
	HW_HWPK_CAS_BINARY_STRING = 3,
	HW_HWPK_CAS_MESH = 4,
	HW_HWPK_CAS_TEXTURE = 5
} hw_hwpk_cas_kind;

// ---- Fixed wire record structs ----------------------------------------------------------------

typedef struct hw_hwpk_header {
	uint16_t version;
	uint16_t header_size;
	uint32_t flags;
	uint64_t strtab_offset;
	uint32_t strtab_comp_len;
	uint32_t strtab_raw_len;
	uint64_t dict_offset;
	uint32_t dict_len;
	uint32_t strtab_count;
	uint64_t cas_index_offset;
	uint32_t cas_count;
	uint32_t toc_count;
	uint64_t toc_offset;
	uint64_t file_size;
} hw_hwpk_header;

typedef struct hw_hwpk_footer {
	uint64_t cas_index_offset;
	uint32_t cas_count;
	uint32_t toc_count;
	uint64_t toc_offset;
	uint64_t strtab_offset;
	uint32_t strtab_comp_len;
	uint32_t strtab_raw_len;
	uint8_t index_sha256[HW_SHA256_LEN];
} hw_hwpk_footer;

typedef struct hw_hwpk_cas_entry {
	uint8_t sha256[HW_SHA256_LEN];
	uint64_t offset;
	uint32_t comp_len;
	uint32_t raw_len;
	uint8_t codec;
	uint8_t kind;
	uint32_t ref_count;
} hw_hwpk_cas_entry;

typedef struct hw_hwpk_toc_entry {
	uint64_t place_id;
	uint64_t offset;
	uint32_t comp_len;
	uint32_t raw_len;
	uint8_t kind;
	uint8_t codec;
	uint16_t flags;
	uint32_t name_str_id;
	uint8_t block_sha256[HW_SHA256_LEN];
	uint8_t content_sha256[HW_SHA256_LEN];
	uint32_t meta0; // PLACE: class_count;         ASSET: mime_str_id
	uint32_t meta1; // PLACE: instance_count;      ASSET: cas_id (or HW_HWPK_CAS_NONE)
	uint32_t meta2; // PLACE: shared_string_count; ASSET: cas_kind
	uint32_t meta3; // reserved
} hw_hwpk_toc_entry;

// Wire decode helpers for external / HTTP Range readers. Return 0 on success, -1 on invalid input.
int hw_hwpk_header_decode(const uint8_t buf[HW_HWPK_HEADER_SIZE], hw_hwpk_header *out);
int hw_hwpk_footer_decode(const uint8_t buf[HW_HWPK_FOOTER_SIZE], hw_hwpk_footer *out);
int hw_hwpk_cas_decode(const uint8_t buf[HW_HWPK_CAS_RECORD_SIZE], hw_hwpk_cas_entry *out);
int hw_hwpk_toc_decode(const uint8_t buf[HW_HWPK_TOC_RECORD_SIZE], hw_hwpk_toc_entry *out);

// ---- Writer API -------------------------------------------------------------------------------

typedef struct hw_hwpk_pack_opts {
	int compression_level; // 0 = default (12), 1..22 = zstd level
	int train_dict;        // 1 = train Zstd dictionary over entry payloads
	size_t dict_max_bytes; // 0 = default (64 KiB)
	int enable_ldm;        // 1 = enable Zstd long-distance matching
	int window_log;        // 0 = auto, up to HW_HWPK_MAX_WINDOW_LOG (27 = 128 MiB)
	int force_raw;         // 1 = disable Zstd even if libzstd is present
} hw_hwpk_pack_opts;

typedef struct hw_hwpk_stats {
	uint64_t entry_count;
	uint64_t place_count;
	uint64_t asset_count;
	uint64_t string_count;
	uint64_t cas_unique_blobs;
	uint64_t cas_total_refs;
	uint64_t cas_raw_bytes;
	uint64_t cas_dedup_saved_bytes;
	uint64_t cas_comp_bytes;
	uint64_t entry_raw_bytes;
	uint64_t entry_comp_bytes;
	uint64_t dict_bytes;
	uint64_t strtab_comp_bytes;
	uint64_t archive_bytes;
} hw_hwpk_stats;

typedef struct hw_hwpk_writer hw_hwpk_writer;

hw_hwpk_writer *hw_hwpk_writer_new(const hw_hwpk_pack_opts *opts);
void hw_hwpk_writer_free(hw_hwpk_writer *w);

// Pack an hw_rcc_place into the archive using columnar SoA + domain-aware structural coding.
// Returns 0 on success, -1 on failure.
int hw_hwpk_pack_place(hw_hwpk_writer *w, uint64_t place_id, const char *name, const hw_rcc_place *place);

// Pack a generic community asset (mesh, texture, audio, script, etc.) with CAS deduplication.
// Returns 0 on success, -1 on failure.
int hw_hwpk_pack_asset(hw_hwpk_writer *w, uint64_t asset_id, const char *name, const char *mime, uint8_t cas_kind,
                       const void *data, size_t len);

// Finalize the archive (dictionary training, compression, TOC/CAS index, footer) into memory or file.
int hw_hwpk_writer_finish_buf(hw_hwpk_writer *w, hw_buf *out);
int hw_hwpk_writer_finish_file(hw_hwpk_writer *w, const char *path);

void hw_hwpk_writer_stats(const hw_hwpk_writer *w, hw_hwpk_stats *out);

// ---- Reader API (O(1) random access) ----------------------------------------------------------

typedef struct hw_hwpk_reader hw_hwpk_reader;

hw_hwpk_reader *hw_hwpk_reader_open_file(const char *path, char *err, size_t err_cap);
hw_hwpk_reader *hw_hwpk_reader_open_mem(const uint8_t *data, size_t len, char *err, size_t err_cap);
void hw_hwpk_reader_close(hw_hwpk_reader *r);

const hw_hwpk_header *hw_hwpk_reader_header(const hw_hwpk_reader *r);
size_t hw_hwpk_reader_entry_count(const hw_hwpk_reader *r);
size_t hw_hwpk_reader_cas_count(const hw_hwpk_reader *r);
const hw_hwpk_toc_entry *hw_hwpk_reader_entry(const hw_hwpk_reader *r, size_t index);
const hw_hwpk_cas_entry *hw_hwpk_reader_cas_entry(const hw_hwpk_reader *r, uint32_t cas_id);
const char *hw_hwpk_reader_string(const hw_hwpk_reader *r, uint32_t str_id, size_t *len_out);

// O(1) lookups. Return 0 and populate out-param if found, -1 if not found.
int hw_hwpk_reader_find_place(const hw_hwpk_reader *r, uint64_t place_id, size_t *index_out);
int hw_hwpk_reader_find_sha256(const hw_hwpk_reader *r, const uint8_t sha256[HW_SHA256_LEN], size_t *index_out);
int hw_hwpk_reader_find_cas(const hw_hwpk_reader *r, const uint8_t sha256[HW_SHA256_LEN], uint32_t *cas_id_out);

// Extract & verify (SHA-256) a single place or asset without unpacking the whole archive.
int hw_hwpk_unpack_place(hw_hwpk_reader *r, size_t toc_index, hw_rcc_place *out, char *err, size_t err_cap);
int hw_hwpk_unpack_place_by_id(hw_hwpk_reader *r, uint64_t place_id, hw_rcc_place *out, char *err, size_t err_cap);
int hw_hwpk_unpack_asset(hw_hwpk_reader *r, size_t toc_index, uint8_t **data_out, size_t *len_out, char *err,
                         size_t err_cap);
int hw_hwpk_unpack_cas(hw_hwpk_reader *r, uint32_t cas_id, uint8_t **data_out, size_t *len_out, char *err,
                       size_t err_cap);

// Returns 1 if libzstd was loaded via dlopen, 0 if running in uncompressed fallback mode.
int hw_hwpk_zstd_available(void);

// ---- Referenced asset-ID manifest extractor ---------------------------------------------------

typedef struct hw_hwpk_asset_refs {
	uint64_t *ids;
	size_t count;
	size_t cap;
} hw_hwpk_asset_refs;

void hw_hwpk_asset_refs_free(hw_hwpk_asset_refs *refs);

// Scan a loaded place for unique positive Roblox asset IDs referenced in MeshPart,
// UnionOperation, Sound, Animation, Decal, Texture, Sky, Shirt, Pants, Accessory, and UI
// properties (rbxassetid://, rbxthumb://, and roblox.com/asset/?id= URIs).
// Output IDs are sorted ascending and deduplicated. Returns 0 on success, -1 on error.
int hw_hwpk_extract_asset_refs(const hw_rcc_place *place, hw_hwpk_asset_refs *out);

#ifdef __cplusplus
}
#endif

#endif
