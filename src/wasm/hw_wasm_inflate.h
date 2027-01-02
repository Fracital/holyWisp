/*
 * hw_wasm_inflate.h - freestanding RFC 1950/1951 zlib and RFC 7932 Brotli decoders
 * for RFC 8879 TLS 1.3 CompressedCertificate (0x19).
 *
 * Pure ISO C11, zero host imports, zero unbounded heap/stack allocations.
 */
#ifndef HW_WASM_INFLATE_H
#define HW_WASM_INFLATE_H

#include <stdint.h>

#define HW_INFLATE_MAX_OUT  65536u

#define HW_CERT_COMP_ZLIB   0x0001u
#define HW_CERT_COMP_BROTLI 0x0002u

#define HW_INFLATE_OK       0
#define HW_INFLATE_ERR      (-1)
#define HW_INFLATE_ERR_LEN  (-2)
#define HW_INFLATE_ERR_CAP  (-3)
#define HW_INFLATE_ERR_ALG  (-4)

// Inflates a complete RFC 1950 zlib stream into dst[0..dst_cap).
// Enforces dst_cap <= HW_INFLATE_MAX_OUT, Adler-32 check, and zero trailing bytes.
int hw_zlib_inflate(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_cap, uint32_t *out_len);

// Decompresses a complete RFC 7932 Brotli stream into dst[0..dst_cap).
// Enforces dst_cap <= HW_INFLATE_MAX_OUT, full static dictionary + transforms, and zero trailing bytes.
int hw_brotli_decompress(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_cap, uint32_t *out_len);

// RFC 8879 CompressedCertificate decompression wrapper.
// Rejects unknown alg, expected_len == 0, expected_len > HW_INFLATE_MAX_OUT,
// length mismatch, truncation, corruption, or trailing junk.
int hw_cert_decompress(uint16_t alg, const uint8_t *src, uint32_t src_len, uint32_t expected_len, uint8_t *dst,
                       uint32_t dst_cap, uint32_t *out_len);

int32_t hw_inflate_zlib(uint32_t src_ptr, uint32_t src_len, uint32_t dst_ptr, uint32_t dst_cap);
int32_t hw_inflate_brotli(uint32_t src_ptr, uint32_t src_len, uint32_t dst_ptr, uint32_t dst_cap);

// Streaming / uncapped HTTP body decompression modes for hw_zlib_stream_new().
#define HW_ZLIB_MODE_ZLIB   0u
#define HW_ZLIB_MODE_GZIP   1u
#define HW_ZLIB_MODE_RAW    2u

// Streaming return codes for hw_{br,zlib}_stream_pull():
//   > 0 : decompressed bytes written to dst[0..n)
//     0 : need more compressed input
//    -1 : fatal error (corrupt stream, CRC/Adler-32/ISIZE mismatch, trailing junk, invalid id/bounds)
//    -2 : clean EOF reached (all output drained and end/trailer verified)
#define HW_STREAM_ERR       (-1)
#define HW_STREAM_EOF       (-2)

uint32_t hw_br_stream_new(void);
int32_t hw_br_stream_feed(uint32_t id, uint32_t in_ptr, uint32_t in_len);
int32_t hw_br_stream_pull(uint32_t id, uint32_t dst_ptr, uint32_t dst_cap);
void hw_br_stream_free(uint32_t id);

uint32_t hw_zlib_stream_new(uint32_t mode);
int32_t hw_zlib_stream_feed(uint32_t id, uint32_t in_ptr, uint32_t in_len);
int32_t hw_zlib_stream_pull(uint32_t id, uint32_t dst_ptr, uint32_t dst_cap);
void hw_zlib_stream_free(uint32_t id);

#endif
