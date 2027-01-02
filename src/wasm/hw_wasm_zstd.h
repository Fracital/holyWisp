/*
 * hw_wasm_zstd.h - freestanding RFC 8878 Zstandard (Zstd) streaming & one-shot decoder.
 *
 * Pure ISO C11, zero host imports, bounded reusable 8-slot pool (0 B growth across reuse).
 */
#ifndef HW_WASM_ZSTD_H
#define HW_WASM_ZSTD_H

#include <stdint.h>

#define HW_ZSTD_MAX_OUT    65536u
#define HW_ZSTD_MAX_WIN    (16u * 1024u * 1024u)

#define HW_ZSTD_OK         0
#define HW_ZSTD_ERR        (-1)
#define HW_ZSTD_ERR_LEN    (-2)
#define HW_ZSTD_ERR_CAP    (-3)

// Streaming return codes for hw_zstd_stream_pull():
//   > 0 : decompressed bytes written to dst[0..n)
//     0 : need more compressed input (also returned at clean frame boundaries so concatenated frames may follow)
//    -1 : fatal error (corrupt stream, bad magic/trailing junk, checksum/FCS mismatch, invalid id/bounds)
//    -2 : clean EOF (matches hw_wasm_inflate.h HW_STREAM_EOF; reserved for finalized streams)
#define HW_ZSTD_STREAM_ERR (-1)
#define HW_ZSTD_STREAM_EOF (-2)

// One-shot RFC 8878 decoder (supports multi-frame, skippable frames, checksums, zero trailing bytes).
// Enforces dst_cap <= HW_ZSTD_MAX_OUT.
int hw_zstd_decompress(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_cap, uint32_t *out_len);

// Internal pool reset invoked by hw_wasm_tls_reset_pool() when wasm_reset() rewinds the bump heap.
void hw_wasm_zstd_reset_pool(void);

// Internal zero-heap direct decoder for single-segment checksum-free frames (e.g. Brotli static dict).
int hw_wasm_zstd_decompress_direct(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_cap,
                                   uint32_t *out_len);

// Exported WASM API (0 host imports).
int32_t hw_inflate_zstd(uint32_t src_ptr, uint32_t src_len, uint32_t dst_ptr, uint32_t dst_cap);
uint32_t hw_zstd_stream_new(void);
int32_t hw_zstd_stream_feed(uint32_t id, uint32_t in_ptr, uint32_t in_len);
int32_t hw_zstd_stream_pull(uint32_t id, uint32_t dst_ptr, uint32_t dst_cap);
void hw_zstd_stream_free(uint32_t id);

#endif
