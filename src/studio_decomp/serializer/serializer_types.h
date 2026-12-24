#ifndef STUDIO_DECOMP_SERIALIZER_TYPES_H
#define STUDIO_DECOMP_SERIALIZER_TYPES_H

/*
 * Pure C11 types and struct layouts for RobloxStudioBeta.exe Serializer
 * subsystem (PE32 i386, ImageBase 0x00400000).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HW_RBXM_MAGIC "<roblox!"
#define HW_RBXM_MAGIC_LEN 8u
#define HW_RBXM_SIG_LEN 6u
#define HW_RBXM_HEADER_SIZE 0x20u
#define HW_RBXM_CHUNK_HEADER_SIZE 0x10u
#define HW_ZSTD_MAGIC 0xFD2FB528u

#define HW_RBXM_SIG_BYTES { 0x89u, 0xFFu, 0x0Du, 0x0Au, 0x1Au, 0x0Au }

#define HW_PHYS_DENSITY_MIN 0.01f
#define HW_PHYS_DENSITY_MAX 100.0f
#define HW_PHYS_FRICTION_MIN 0.0f
#define HW_PHYS_FRICTION_MAX 2.0f
#define HW_PHYS_ELASTICITY_MIN 0.0f
#define HW_PHYS_ELASTICITY_MAX 1.0f
#define HW_PHYS_WEIGHT_MIN 0.0f
#define HW_PHYS_WEIGHT_MAX 100.0f

#define HW_LOAD_FLAG_IS_MODEL 0x04u

/* 32-byte binary file header read at VA 0x015874D0 (SerializerBinary::deserialize). */
typedef struct hw_rbxm_header {
    char magic[8];            /* 0x00: "<roblox!" */
    uint8_t signature[6];     /* 0x08: 89 FF 0D 0A 1A 0A */
    uint16_t version;         /* 0x0E: must be 0 */
    uint32_t class_count;     /* 0x10: number of INST chunks */
    uint32_t instance_count;  /* 0x14: total instance count */
    uint8_t reserved[8];      /* 0x18: reserved */
} hw_rbxm_header_t;

_Static_assert(sizeof(hw_rbxm_header_t) == HW_RBXM_HEADER_SIZE,
               "hw_rbxm_header_t must be 32 bytes");
_Static_assert(offsetof(hw_rbxm_header_t, signature) == 0x08,
               "signature offset must be 0x08");
_Static_assert(offsetof(hw_rbxm_header_t, version) == 0x0E,
               "version offset must be 0x0E");
_Static_assert(offsetof(hw_rbxm_header_t, class_count) == 0x10,
               "class_count offset must be 0x10");
_Static_assert(offsetof(hw_rbxm_header_t, instance_count) == 0x14,
               "instance_count offset must be 0x14");

/* 16-byte chunk header read at VA 0x01589A27 (SerializerBinary::readChunk). */
typedef struct hw_rbxm_chunk_header {
    char name[4];                 /* 0x00: INST, PROP, PRNT, META, SSTR, SIGN, END\0 */
    uint32_t compressed_length;   /* 0x04: 0 when stored uncompressed */
    uint32_t uncompressed_length; /* 0x08: expected output byte count */
    uint32_t reserved;            /* 0x0C: reserved */
} hw_rbxm_chunk_header_t;

_Static_assert(sizeof(hw_rbxm_chunk_header_t) == HW_RBXM_CHUNK_HEADER_SIZE,
               "hw_rbxm_chunk_header_t must be 16 bytes");
_Static_assert(offsetof(hw_rbxm_chunk_header_t, compressed_length) == 0x04,
               "compressed_length offset must be 0x04");
_Static_assert(offsetof(hw_rbxm_chunk_header_t, uncompressed_length) == 0x08,
               "uncompressed_length offset must be 0x08");

/* In-memory chunk payload buffer passed to readChunk (VA 0x01589A91). */
typedef struct hw_rbxm_buffer {
    uint8_t *data; /* 0x00 */
    size_t pos;    /* 0x04 */
    size_t size;   /* 0x08 */
} hw_rbxm_buffer_t;

_Static_assert(offsetof(hw_rbxm_buffer_t, data) == 0x00, "data offset must be 0");
_Static_assert(offsetof(hw_rbxm_buffer_t, pos) == sizeof(void *), "pos offset mismatch");
_Static_assert(offsetof(hw_rbxm_buffer_t, size) == sizeof(void *) + sizeof(size_t),
               "size offset mismatch");

/* PhysicalProperties output layout matching VA 0x0158AAA4..0x0158AB28. */
typedef struct hw_physical_properties {
    uint8_t custom;          /* 0x00: 1 if custom properties present, 0 otherwise */
    uint8_t pad[3];          /* 0x01: alignment padding */
    float density;           /* 0x04: clamped [0.01, 100.0] */
    float elasticity;        /* 0x08: clamped [0.0, 1.0] */
    float friction;          /* 0x0C: clamped [0.0, 2.0] */
    float friction_weight;   /* 0x10: clamped [0.0, 100.0] */
    float elasticity_weight; /* 0x14: clamped [0.0, 100.0] */
} hw_physical_properties_t;

_Static_assert(sizeof(hw_physical_properties_t) == 0x18,
               "hw_physical_properties_t must be 24 bytes");
_Static_assert(offsetof(hw_physical_properties_t, density) == 0x04,
               "density offset must be 0x04");
_Static_assert(offsetof(hw_physical_properties_t, elasticity) == 0x08,
               "elasticity offset must be 0x08");
_Static_assert(offsetof(hw_physical_properties_t, friction) == 0x0C,
               "friction offset must be 0x0C");
_Static_assert(offsetof(hw_physical_properties_t, friction_weight) == 0x10,
               "friction_weight offset must be 0x10");
_Static_assert(offsetof(hw_physical_properties_t, elasticity_weight) == 0x14,
               "elasticity_weight offset must be 0x14");

/* Result/error container modeled after the binary's optional<string> return. */
typedef struct hw_serializer_error {
    bool has_error;
    char message[256];
} hw_serializer_error_t;

/* Stream interface backed by caller-provided memory or I/O callbacks. */
typedef struct hw_serializer_stream {
    void *ctx;
    size_t (*read)(void *ctx, void *dst, size_t len);
    bool (*seek_set)(void *ctx, uint64_t offset);
    void (*clear_error)(void *ctx);
} hw_serializer_stream_t;

/* Callback table for binary deserializer actions that touch engine objects. */
typedef struct hw_binary_callbacks {
    void *ctx;
    size_t (*decompress_zstd)(void *ctx, const uint8_t *src, size_t src_len,
                              uint8_t *dst, size_t dst_len);
    size_t (*decompress_lz4)(void *ctx, const uint8_t *src, size_t src_len,
                             uint8_t *dst, size_t dst_len);
    void (*on_meta)(void *ctx, const char *key, size_t key_len,
                    const char *val, size_t val_len);
    bool (*on_inst)(void *ctx, uint32_t class_index, const char *class_name,
                    size_t class_name_len, uint8_t format,
                    const int32_t *referents, uint32_t count,
                    const uint8_t *is_service, hw_serializer_error_t *err);
    bool (*on_prop)(void *ctx, uint32_t class_index, const char *prop_name,
                    size_t prop_name_len, const uint8_t *payload,
                    size_t payload_len, hw_serializer_error_t *err);
    bool (*on_prnt)(void *ctx, uint8_t format, const int32_t *child_ids,
                    const int32_t *parent_ids, uint32_t count,
                    hw_serializer_error_t *err);
    bool (*on_sign)(void *ctx, uint32_t sig_type, uint64_t public_key_id,
                    const uint8_t *sig_bytes, uint32_t sig_len,
                    hw_serializer_error_t *err);
    bool (*on_sstr)(void *ctx, uint32_t version, const uint8_t md5[16],
                    const uint8_t *data, size_t data_len,
                    hw_serializer_error_t *err);
    bool (*load_xml)(void *ctx, hw_serializer_stream_t *stream,
                     void *out_instances, uint32_t flags,
                     hw_serializer_error_t *err);
} hw_binary_callbacks_t;

/* Header functions (serializer_header.c). */
bool hw_serializer_check_header_for_xml(hw_serializer_stream_t *stream,
                                        hw_serializer_error_t *err);
bool hw_validate_xml_header(hw_serializer_stream_t *stream,
                            hw_serializer_error_t *err);
bool hw_serializer_load(hw_serializer_stream_t *stream,
                        void *out_instances,
                        bool is_place,
                        bool validate_xml_flag,
                        const hw_binary_callbacks_t *cb,
                        hw_serializer_error_t *err);

/* Chunk and primitive readers (serializer_chunk.c). */
bool hw_rbxm_buf_read(hw_rbxm_buffer_t *buf, void *dst, size_t len,
                      hw_serializer_error_t *err);
bool hw_rbxm_buf_read_u32(hw_rbxm_buffer_t *buf, uint32_t *out,
                          hw_serializer_error_t *err);
bool hw_rbxm_buf_read_f32(hw_rbxm_buffer_t *buf, float *out,
                          hw_serializer_error_t *err);
bool hw_rbxm_buf_read_string(hw_rbxm_buffer_t *buf,
                             const uint8_t **out_ptr, uint32_t *out_len,
                             hw_serializer_error_t *err);
bool hw_rbxm_buf_read_interleaved_i32(hw_rbxm_buffer_t *buf, int32_t *out,
                                      uint32_t count,
                                      hw_serializer_error_t *err);
bool hw_serializer_binary_read_chunk(hw_serializer_stream_t *stream,
                                     hw_rbxm_chunk_header_t *hdr,
                                     hw_rbxm_buffer_t *out_buf,
                                     const hw_binary_callbacks_t *cb,
                                     hw_serializer_error_t *err);
bool hw_read_physical_properties(hw_rbxm_buffer_t *buf,
                                 hw_physical_properties_t *out,
                                 hw_serializer_error_t *err);

/* Binary chunk parsers and entry point (serializer_binary.c). */
bool hw_serializer_binary_read_meta(hw_rbxm_buffer_t *buf,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err);
bool hw_serializer_binary_read_inst(hw_rbxm_buffer_t *buf,
                                    uint32_t class_index,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err);
bool hw_serializer_binary_read_prop(hw_rbxm_buffer_t *buf,
                                    uint32_t class_index,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err);
bool hw_serializer_binary_read_prnt(hw_rbxm_buffer_t *buf,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err);
bool hw_serializer_binary_read_sign(hw_rbxm_buffer_t *buf,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err);
bool hw_serializer_binary_deserialize(hw_serializer_stream_t *stream,
                                      const hw_binary_callbacks_t *cb,
                                      hw_serializer_error_t *err);

#endif /* STUDIO_DECOMP_SERIALIZER_TYPES_H */
