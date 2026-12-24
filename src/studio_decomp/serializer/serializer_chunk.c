/*
 * Binary chunk reader and PhysicalProperties parser reconstructed from
 * RobloxStudioBeta.exe:
 *   0x01589A00: SerializerBinary::readChunk (550 bytes)
 *   0x0158A8D0: readPhysicalProperties (676 bytes)
 */

#include "serializer_types.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_errf(hw_serializer_error_t *err, const char *fmt, ...)
{
    va_list ap;

    if (!err)
        return;
    err->has_error = true;
    va_start(ap, fmt);
    vsnprintf(err->message, sizeof(err->message), fmt, ap);
    va_end(ap);
}

static float clamp_f32(float v, float lo, float hi)
{
    if (v < lo)
        v = lo;
    if (v > hi)
        v = hi;
    return v;
}

bool hw_rbxm_buf_read(hw_rbxm_buffer_t *buf, void *dst, size_t len,
                      hw_serializer_error_t *err)
{
    if (!buf || len > buf->size - buf->pos) {
        set_errf(err, "Unexpected end of chunk buffer");
        return false;
    }
    if (len > 0)
        memcpy(dst, buf->data + buf->pos, len);
    buf->pos += len;
    return true;
}

bool hw_rbxm_buf_read_u32(hw_rbxm_buffer_t *buf, uint32_t *out,
                          hw_serializer_error_t *err)
{
    uint8_t b[4];

    if (!hw_rbxm_buf_read(buf, b, 4, err))
        return false;
    *out = (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    return true;
}

bool hw_rbxm_buf_read_f32(hw_rbxm_buffer_t *buf, float *out,
                          hw_serializer_error_t *err)
{
    uint32_t bits = 0;

    if (!hw_rbxm_buf_read_u32(buf, &bits, err))
        return false;
    memcpy(out, &bits, sizeof(*out));
    return true;
}

bool hw_rbxm_buf_read_string(hw_rbxm_buffer_t *buf,
                             const uint8_t **out_ptr, uint32_t *out_len,
                             hw_serializer_error_t *err)
{
    uint32_t len = 0;

    if (!hw_rbxm_buf_read_u32(buf, &len, err))
        return false;
    if (len > buf->size - buf->pos) {
        set_errf(err, "String length %u exceeds chunk bounds", len);
        return false;
    }
    *out_ptr = buf->data + buf->pos;
    *out_len = len;
    buf->pos += len;
    return true;
}

/* Reads byte-transposed, zigzag-encoded, delta-accumulated int32 referents. */
bool hw_rbxm_buf_read_interleaved_i32(hw_rbxm_buffer_t *buf, int32_t *out,
                                      uint32_t count,
                                      hw_serializer_error_t *err)
{
    size_t byte_len = (size_t)count * 4u;
    const uint8_t *src;
    int32_t acc = 0;
    uint32_t i;

    if (!buf || byte_len > buf->size - buf->pos) {
        set_errf(err, "Interleaved array length %zu exceeds chunk bounds", byte_len);
        return false;
    }
    src = buf->data + buf->pos;
    buf->pos += byte_len;

    for (i = 0; i < count; i++) {
        uint32_t raw = ((uint32_t)src[i] << 24) |
                       ((uint32_t)src[count + i] << 16) |
                       ((uint32_t)src[2u * count + i] << 8) |
                       (uint32_t)src[3u * count + i];
        int32_t delta = (int32_t)((raw >> 1) ^ (uint32_t)-(int32_t)(raw & 1u));
        acc += delta;
        out[i] = acc;
    }
    return true;
}

/*
 * VA 0x01589A00: reads a 16-byte chunk header and populates out_buf with either
 * raw plain data or LZ4/Zstd decompressed bytes.
 */
bool hw_serializer_binary_read_chunk(hw_serializer_stream_t *stream,
                                     hw_rbxm_chunk_header_t *hdr,
                                     hw_rbxm_buffer_t *out_buf,
                                     const hw_binary_callbacks_t *cb,
                                     hw_serializer_error_t *err)
{
    uint8_t *comp = NULL;
    size_t got;

    if (!stream || !stream->read ||
        stream->read(stream->ctx, hdr, HW_RBXM_CHUNK_HEADER_SIZE) != HW_RBXM_CHUNK_HEADER_SIZE) {
        set_errf(err, " << header");
        return false;
    }

    free(out_buf->data);
    out_buf->data = NULL;
    out_buf->pos = 0;
    out_buf->size = hdr->uncompressed_length;

    if (hdr->uncompressed_length == 0)
        return true;

    out_buf->data = (uint8_t *)malloc(hdr->uncompressed_length);
    if (!out_buf->data) {
        set_errf(err, "Out of memory allocating %u bytes", hdr->uncompressed_length);
        return false;
    }

    if (hdr->compressed_length == 0) {
        if (stream->read(stream->ctx, out_buf->data, hdr->uncompressed_length) !=
            hdr->uncompressed_length) {
            set_errf(err, " << plain data");
            return false;
        }
        return true;
    }

    comp = (uint8_t *)malloc(hdr->compressed_length);
    if (!comp) {
        set_errf(err, "Out of memory allocating %u compressed bytes", hdr->compressed_length);
        return false;
    }

    if (stream->read(stream->ctx, comp, hdr->compressed_length) != hdr->compressed_length) {
        free(comp);
        set_errf(err, " << compressed data");
        return false;
    }

    if (hdr->compressed_length > 4 && memcmp(comp, "\x28\xB5\x2F\xFD", 4) == 0) {
        if (!cb || !cb->decompress_zstd) {
            free(comp);
            set_errf(err, "Zstd decompressor callback not set");
            return false;
        }
        got = cb->decompress_zstd(cb->ctx, comp, hdr->compressed_length,
                                  out_buf->data, hdr->uncompressed_length);
    } else {
        if (!cb || !cb->decompress_lz4) {
            free(comp);
            set_errf(err, "LZ4 decompressor callback not set");
            return false;
        }
        got = cb->decompress_lz4(cb->ctx, comp, hdr->compressed_length,
                                 out_buf->data, hdr->uncompressed_length);
    }

    free(comp);
    if (got != hdr->uncompressed_length) {
        set_errf(err, "Malformed data (%zu != %u)", got, hdr->uncompressed_length);
        return false;
    }
    return true;
}

/*
 * VA 0x0158A8D0: parses PhysicalProperties.
 * At VA 0x0158A953 the binary checks `cmp byte ptr [ebp-0Dh], 0` (i.e. != 0),
 * not `(flag & 1) != 0`.
 */
bool hw_read_physical_properties(hw_rbxm_buffer_t *buf,
                                 hw_physical_properties_t *out,
                                 hw_serializer_error_t *err)
{
    uint8_t custom_prop = 0;
    float density = 0.0f;
    float friction = 0.0f;
    float elasticity = 0.0f;
    float friction_weight = 0.0f;
    float elasticity_weight = 0.0f;

    if (!hw_rbxm_buf_read(buf, &custom_prop, 1, err)) {
        set_errf(err, " << customizeProp");
        return false;
    }

    if (custom_prop == 0) {
        memset(out, 0, sizeof(*out));
        return true;
    }

    if (!hw_rbxm_buf_read_f32(buf, &density, err)) {
        set_errf(err, " << density");
        return false;
    }
    if (!hw_rbxm_buf_read_f32(buf, &friction, err)) {
        set_errf(err, " << friction");
        return false;
    }
    if (!hw_rbxm_buf_read_f32(buf, &elasticity, err)) {
        set_errf(err, " << elasticity");
        return false;
    }
    if (!hw_rbxm_buf_read_f32(buf, &friction_weight, err)) {
        set_errf(err, " << frictionWeight");
        return false;
    }
    if (!hw_rbxm_buf_read_f32(buf, &elasticity_weight, err)) {
        set_errf(err, " << elasticityWeight");
        return false;
    }

    out->custom = 1;
    out->pad[0] = 0;
    out->pad[1] = 0;
    out->pad[2] = 0;
    out->density = clamp_f32(density, HW_PHYS_DENSITY_MIN, HW_PHYS_DENSITY_MAX);
    out->elasticity = clamp_f32(elasticity, HW_PHYS_ELASTICITY_MIN, HW_PHYS_ELASTICITY_MAX);
    out->friction = clamp_f32(friction, HW_PHYS_FRICTION_MIN, HW_PHYS_FRICTION_MAX);
    out->friction_weight = clamp_f32(friction_weight, HW_PHYS_WEIGHT_MIN, HW_PHYS_WEIGHT_MAX);
    out->elasticity_weight = clamp_f32(elasticity_weight, HW_PHYS_WEIGHT_MIN, HW_PHYS_WEIGHT_MAX);
    return true;
}
