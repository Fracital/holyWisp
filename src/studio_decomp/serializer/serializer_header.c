/*
 * Header detection and load dispatch reconstructed from RobloxStudioBeta.exe:
 *   0x01665C60: Serializer::checkHeaderForXML (133 bytes)
 *   0x01665E80: validateXmlHeader (110 bytes)
 *   0x01665EF0: Serializer::load (121 bytes)
 */

#include "serializer_types.h"

#include <stdio.h>
#include <string.h>

static void set_err(hw_serializer_error_t *err, const char *msg)
{
    if (!err)
        return;
    err->has_error = true;
    snprintf(err->message, sizeof(err->message), "%s", msg);
}

/* VA 0x01665C60: returns true when the first 8 bytes do NOT match "<roblox!". */
bool hw_serializer_check_header_for_xml(hw_serializer_stream_t *stream,
                                        hw_serializer_error_t *err)
{
    uint8_t header[HW_RBXM_MAGIC_LEN];

    if (!stream || !stream->read || stream->read(stream->ctx, header, sizeof(header)) != sizeof(header)) {
        set_err(err, "Serializer::checkHeaderForXML can't read header");
        return false;
    }
    if (stream->clear_error)
        stream->clear_error(stream->ctx);
    if (stream->seek_set)
        stream->seek_set(stream->ctx, 0);

    return memcmp(header, HW_RBXM_MAGIC, HW_RBXM_MAGIC_LEN) != 0;
}

/* VA 0x01665E80: checks whether the first byte in the stream is '<' (0x3C). */
bool hw_validate_xml_header(hw_serializer_stream_t *stream,
                            hw_serializer_error_t *err)
{
    uint8_t ch = 0;

    if (!stream || !stream->read || stream->read(stream->ctx, &ch, 1) != 1) {
        set_err(err, "Can't read validation data");
        return false;
    }
    if (stream->clear_error)
        stream->clear_error(stream->ctx);
    if (stream->seek_set)
        stream->seek_set(stream->ctx, 0);

    return ch == '<';
}

/* VA 0x01665EF0: dispatches binary vs XML deserialization based on header bytes. */
bool hw_serializer_load(hw_serializer_stream_t *stream,
                        void *out_instances,
                        bool is_place,
                        bool validate_xml_flag,
                        const hw_binary_callbacks_t *cb,
                        hw_serializer_error_t *err)
{
    uint32_t flags = is_place ? 0u : HW_LOAD_FLAG_IS_MODEL;
    bool is_xml;

    if (err) {
        err->has_error = false;
        err->message[0] = '\0';
    }

    is_xml = hw_serializer_check_header_for_xml(stream, err);
    if (err && err->has_error)
        return false;

    if (!is_xml)
        return hw_serializer_binary_deserialize(stream, cb, err);

    if (validate_xml_flag) {
        bool valid = hw_validate_xml_header(stream, err);
        if (err && err->has_error)
            return false;
        if (!valid) {
            set_err(err, "Invalid XML");
            return false;
        }
    }

    if (cb && cb->load_xml)
        return cb->load_xml(cb->ctx, stream, out_instances, flags, err);

    set_err(err, "XML loader callback not set");
    return false;
}
