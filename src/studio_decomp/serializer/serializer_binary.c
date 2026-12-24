/*
 * Binary chunk parsers and top-level deserializer reconstructed from
 * RobloxStudioBeta.exe:
 *   0x01586650: SerializerBinary::readMeta (866 bytes)
 *   0x015859B0: SerializerBinary::readInst (3225 bytes)
 *   0x01586E70: SerializerBinary::readProp (413 bytes)
 *   0x015869C0: SerializerBinary::readPrnt (1199 bytes)
 *   0x01587010: SerializerBinary::readSign (995 bytes)
 *   0x015874B0: SerializerBinary::deserialize (7109 bytes)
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

/* VA 0x01586650: reads META chunk key/value string pairs. */
bool hw_serializer_binary_read_meta(hw_rbxm_buffer_t *buf,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err)
{
    uint32_t count = 0;
    uint32_t i;

    if (!hw_rbxm_buf_read_u32(buf, &count, err)) {
        set_errf(err, " << length");
        return false;
    }

    for (i = 0; i < count; i++) {
        const uint8_t *key = NULL;
        const uint8_t *val = NULL;
        uint32_t key_len = 0;
        uint32_t val_len = 0;

        if (!hw_rbxm_buf_read_string(buf, &key, &key_len, err)) {
            set_errf(err, " << string name %u/%u", i, count);
            return false;
        }
        if (!hw_rbxm_buf_read_string(buf, &val, &val_len, err)) {
            set_errf(err, " << string value %u/%u", i, count);
            return false;
        }
        if (cb && cb->on_meta)
            cb->on_meta(cb->ctx, (const char *)key, key_len,
                        (const char *)val, val_len);
    }
    return true;
}

/* VA 0x015859B0: reads INST chunk class descriptor, format, referents, and service flags. */
bool hw_serializer_binary_read_inst(hw_rbxm_buffer_t *buf,
                                    uint32_t class_index,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err)
{
    const uint8_t *class_name = NULL;
    uint32_t class_name_len = 0;
    uint8_t format = 0;
    uint32_t count = 0;
    int32_t *referents = NULL;
    uint8_t *is_service = NULL;
    bool ok = true;

    if (!hw_rbxm_buf_read_string(buf, &class_name, &class_name_len, err)) {
        set_errf(err, " << typeName");
        return false;
    }
    if (!hw_rbxm_buf_read(buf, &format, 1, err)) {
        set_errf(err, " << format");
        return false;
    }
    if (format != 0 && format != 1) {
        set_errf(err, "Unrecognized object format %d (expected %d or %d)",
                 (int)format, 0, 1);
        return false;
    }
    if (!hw_rbxm_buf_read_u32(buf, &count, err)) {
        set_errf(err, " << idCount");
        return false;
    }

    if (count > 0) {
        referents = (int32_t *)malloc((size_t)count * sizeof(int32_t));
        if (!referents) {
            set_errf(err, "Out of memory for %u referents", count);
            return false;
        }
        if (!hw_rbxm_buf_read_interleaved_i32(buf, referents, count, err)) {
            set_errf(err, " << ids, size=%u", count);
            free(referents);
            return false;
        }
    }

    if (format == 1 && count > 0) {
        is_service = (uint8_t *)malloc(count);
        if (!is_service) {
            set_errf(err, "Out of memory for %u service flags", count);
            free(referents);
            return false;
        }
        if (!hw_rbxm_buf_read(buf, is_service, count, err)) {
            set_errf(err, " << isServiceRooted %u/%u", count, count);
            free(is_service);
            free(referents);
            return false;
        }
    }

    if (cb && cb->on_inst) {
        ok = cb->on_inst(cb->ctx, class_index, (const char *)class_name,
                         class_name_len, format, referents, count,
                         is_service, err);
    }

    free(is_service);
    free(referents);
    return ok;
}

/* VA 0x01586E70: reads PROP chunk property name and hands payload slice to callback. */
bool hw_serializer_binary_read_prop(hw_rbxm_buffer_t *buf,
                                    uint32_t class_index,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err)
{
    const uint8_t *prop_name = NULL;
    uint32_t prop_name_len = 0;

    if (!hw_rbxm_buf_read_string(buf, &prop_name, &prop_name_len, err))
        return false;

    if (cb && cb->on_prop) {
        return cb->on_prop(cb->ctx, class_index, (const char *)prop_name,
                           prop_name_len, buf->data + buf->pos,
                           buf->size - buf->pos, err);
    }
    return true;
}

/* VA 0x015869C0: reads PRNT chunk parent-child referent link arrays. */
bool hw_serializer_binary_read_prnt(hw_rbxm_buffer_t *buf,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err)
{
    uint8_t format = 0;
    uint32_t count = 0;
    int32_t *child_ids = NULL;
    int32_t *parent_ids = NULL;
    bool ok = true;

    if (!hw_rbxm_buf_read(buf, &format, 1, err)) {
        set_errf(err, " << format");
        return false;
    }
    if (format != 0) {
        set_errf(err, "Unrecognized parent link format %d (expected %d)",
                 (int)format, 0);
        return false;
    }
    if (!hw_rbxm_buf_read_u32(buf, &count, err)) {
        set_errf(err, " << linkCount");
        return false;
    }

    if (count > 0) {
        child_ids = (int32_t *)malloc((size_t)count * sizeof(int32_t));
        parent_ids = (int32_t *)malloc((size_t)count * sizeof(int32_t));
        if (!child_ids || !parent_ids) {
            set_errf(err, "Out of memory for %u parent links", count);
            free(parent_ids);
            free(child_ids);
            return false;
        }
        if (!hw_rbxm_buf_read_interleaved_i32(buf, child_ids, count, err)) {
            set_errf(err, " << oids, size=%u", count);
            free(parent_ids);
            free(child_ids);
            return false;
        }
        if (!hw_rbxm_buf_read_interleaved_i32(buf, parent_ids, count, err)) {
            set_errf(err, " << pids, size=%u", count);
            free(parent_ids);
            free(child_ids);
            return false;
        }
    }

    if (cb && cb->on_prnt)
        ok = cb->on_prnt(cb->ctx, format, child_ids, parent_ids, count, err);

    free(parent_ids);
    free(child_ids);
    return ok;
}

/* VA 0x01587010: reads SIGN chunk signature entries. */
bool hw_serializer_binary_read_sign(hw_rbxm_buffer_t *buf,
                                    const hw_binary_callbacks_t *cb,
                                    hw_serializer_error_t *err)
{
    uint32_t count = 0;
    uint32_t i;

    if (!hw_rbxm_buf_read_u32(buf, &count, err)) {
        set_errf(err, " << length");
        return false;
    }

    for (i = 0; i < count; i++) {
        uint32_t sig_type = 0;
        uint64_t public_key_id = 0;
        const uint8_t *sig_bytes = NULL;
        uint32_t sig_len = 0;

        if (!hw_rbxm_buf_read_u32(buf, &sig_type, err)) {
            set_errf(err, " << type");
            return false;
        }
        if (!hw_rbxm_buf_read(buf, &public_key_id, sizeof(public_key_id), err)) {
            set_errf(err, " << publicKeyId");
            return false;
        }
        if (!hw_rbxm_buf_read_string(buf, &sig_bytes, &sig_len, err)) {
            set_errf(err, " << value");
            return false;
        }
        if (cb && cb->on_sign &&
            !cb->on_sign(cb->ctx, sig_type, public_key_id, sig_bytes, sig_len, err)) {
            return false;
        }
    }
    return true;
}

/* VA 0x015874B0: validates the 32-byte RBXM header and loops over chunks until END. */
bool hw_serializer_binary_deserialize(hw_serializer_stream_t *stream,
                                      const hw_binary_callbacks_t *cb,
                                      hw_serializer_error_t *err)
{
    static const uint8_t k_expected_sig[HW_RBXM_SIG_LEN] = HW_RBXM_SIG_BYTES;
    hw_rbxm_header_t file_hdr;
    hw_rbxm_buffer_t chunk_buf = { NULL, 0, 0 };
    uint32_t chunk_index = 0;
    bool seen_meta = false;
    bool seen_sstr = false;
    bool seen_sign = false;
    bool ok = false;

    memset(&file_hdr, 0, sizeof(file_hdr));
    if (!stream || !stream->read ||
        stream->read(stream->ctx, &file_hdr, HW_RBXM_HEADER_SIZE) != HW_RBXM_HEADER_SIZE) {
        set_errf(err, " << header");
        return false;
    }

    if (memcmp(file_hdr.magic, HW_RBXM_MAGIC, HW_RBXM_MAGIC_LEN) != 0) {
        set_errf(err, "Unrecognized format: %.8s", file_hdr.magic);
        return false;
    }
    if (memcmp(file_hdr.signature, k_expected_sig, HW_RBXM_SIG_LEN) != 0) {
        set_errf(err, "The file header is corrupted, unexpected signature");
        return false;
    }
    if (file_hdr.version != 0) {
        set_errf(err, "Unrecognized version %u", (unsigned)file_hdr.version);
        return false;
    }

    for (;;) {
        hw_rbxm_chunk_header_t chdr;

        memset(&chdr, 0, sizeof(chdr));
        if (!hw_serializer_binary_read_chunk(stream, &chdr, &chunk_buf, cb, err)) {
            if (err && !err->has_error)
                set_errf(err, "Unexpected end of file after reading %u chunks", chunk_index);
            goto out;
        }

        if (memcmp(chdr.name, "INST", 4) == 0) {
            uint32_t class_index = 0;

            if (!hw_rbxm_buf_read_u32(&chunk_buf, &class_index, err))
                goto out;
            if (class_index >= file_hdr.class_count) {
                set_errf(err, "chunk#%u[INST], type index %u out of bounds %u",
                         chunk_index, class_index, file_hdr.class_count);
                goto out;
            }
            if (!hw_serializer_binary_read_inst(&chunk_buf, class_index, cb, err))
                goto out;
        } else if (memcmp(chdr.name, "PROP", 4) == 0) {
            uint32_t class_index = 0;

            if (!hw_rbxm_buf_read_u32(&chunk_buf, &class_index, err)) {
                set_errf(err, " << chunk#%u[PROP], typeIndex", chunk_index);
                goto out;
            }
            if (class_index >= file_hdr.class_count) {
                set_errf(err, "chunk#%u[PROP], type index %u out of bounds %u",
                         chunk_index, class_index, file_hdr.class_count);
                goto out;
            }
            if (!hw_serializer_binary_read_prop(&chunk_buf, class_index, cb, err))
                goto out;
        } else if (memcmp(chdr.name, "PRNT", 4) == 0) {
            if (!hw_serializer_binary_read_prnt(&chunk_buf, cb, err))
                goto out;
        } else if (memcmp(chdr.name, "META", 4) == 0) {
            if (seen_meta) {
                set_errf(err, "chunk#%u[META], unexpected metadata chunk", chunk_index);
                goto out;
            }
            seen_meta = true;
            if (!hw_serializer_binary_read_meta(&chunk_buf, cb, err))
                goto out;
        } else if (memcmp(chdr.name, "SSTR", 4) == 0) {
            uint32_t sstr_version = 0;
            uint32_t sstr_count = 0;
            uint32_t i;

            if (seen_sstr) {
                set_errf(err, "chunk#%u[SSTR], unexpected second shared strings chunk", chunk_index);
                goto out;
            }
            seen_sstr = true;
            if (!hw_rbxm_buf_read_u32(&chunk_buf, &sstr_version, err)) {
                set_errf(err, " << chunk#%u[SSTR], version", chunk_index);
                goto out;
            }
            if (sstr_version != 0) {
                set_errf(err, "chunk#%u[SSTR], unknown shared string dictionary version: %d",
                         chunk_index, (int)sstr_version);
                goto out;
            }
            if (!hw_rbxm_buf_read_u32(&chunk_buf, &sstr_count, err)) {
                set_errf(err, " << chunk#%u[SSTR], count", chunk_index);
                goto out;
            }
            for (i = 0; i < sstr_count; i++) {
                uint8_t md5[16];
                const uint8_t *sdata = NULL;
                uint32_t slen = 0;

                if (!hw_rbxm_buf_read(&chunk_buf, md5, sizeof(md5), err)) {
                    set_errf(err, " << chunk#%u[SSTR], shared string md5 %u/%u",
                             chunk_index, i, sstr_count);
                    goto out;
                }
                if (!hw_rbxm_buf_read_string(&chunk_buf, &sdata, &slen, err)) {
                    set_errf(err, " << chunk#%u[SSTR], shared string value %u/%u",
                             chunk_index, i, sstr_count);
                    goto out;
                }
                if (cb && cb->on_sstr &&
                    !cb->on_sstr(cb->ctx, sstr_version, md5, sdata, slen, err)) {
                    goto out;
                }
            }
        } else if (memcmp(chdr.name, "SIGN", 4) == 0) {
            if (seen_sign) {
                set_errf(err, "chunk#%u[SIGN], unexpected second signatures chunk", chunk_index);
                goto out;
            }
            seen_sign = true;
            if (!hw_serializer_binary_read_sign(&chunk_buf, cb, err))
                goto out;
        } else if (memcmp(chdr.name, "END\0", 4) == 0) {
            ok = true;
            goto out;
        }

        chunk_index++;
    }

out:
    free(chunk_buf.data);
    return ok;
}
