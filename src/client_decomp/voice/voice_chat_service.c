/*
 * voice_chat_service.c: Pure C11 VoiceChatService / VoiceChatInternal
 * implementation targeting both x86-64 desktop (PE32+) and wasm32-freestanding.
 */
#include "voice_chat_service.h"

RBX_EXPORT int rbx_client_is_wasm_target(void) {
    return RBX_TARGET_WASM;
}

RBX_EXPORT int rbx_client_is_desktop_target(void) {
    return RBX_TARGET_DESKTOP;
}

RBX_EXPORT RBX_MSABI void rbx_vc_init(
    rbx_voice_chat_service_t *svc, uint64_t local_user_id) {
    if (svc == NULL) {
        return;
    }
    rbx_mem_zero(svc, sizeof(*svc));
    svc->state = RBX_VC_STATE_IDLE;
#if RBX_TARGET_WASM
    svc->backend = RBX_VC_BACKEND_WASM_WEBRTC;
#else
    svc->backend = RBX_VC_BACKEND_DESKTOP_AUDIO;
#endif
    svc->rolloff_mode = RBX_VC_ROLLOFF_INVERSE;
    svc->local_user_id = local_user_id;
    svc->voice_enabled = 1u;
    svc->min_distance = 7.0f;
    svc->max_distance = 80.0f;
    svc->rolloff_factor = 1.0f;
    svc->max_reconnect_attempts = 5u;
    svc->reconnect_backoff_ms = 1000u;
    svc->calling_queue_size = 32u;
}

RBX_EXPORT RBX_MSABI int rbx_vc_begin_join(
    rbx_voice_chat_service_t *svc, const char *session_id) {
    if (svc == NULL || session_id == NULL || session_id[0] == '\0') {
        return RBX_ERR_INVALID;
    }
    if (!svc->voice_enabled) {
        return RBX_ERR_STATE;
    }
    if (svc->state != RBX_VC_STATE_IDLE && svc->state != RBX_VC_STATE_ERROR &&
        svc->state != RBX_VC_STATE_RECONNECTING) {
        return RBX_ERR_STATE;
    }
    rbx_str_copy(svc->session_id, sizeof(svc->session_id), session_id);
    svc->state = RBX_VC_STATE_CONNECTING;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_complete_join(rbx_voice_chat_service_t *svc) {
    if (svc == NULL) {
        return RBX_ERR_INVALID;
    }
    if (svc->state != RBX_VC_STATE_CONNECTING &&
        svc->state != RBX_VC_STATE_RECONNECTING) {
        return RBX_ERR_STATE;
    }
    svc->state = RBX_VC_STATE_JOINED;
    svc->reconnect_attempts = 0u;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_trigger_reconnect(rbx_voice_chat_service_t *svc) {
    if (svc == NULL) {
        return RBX_ERR_INVALID;
    }
    if (svc->state != RBX_VC_STATE_JOINED &&
        svc->state != RBX_VC_STATE_CONNECTING) {
        return RBX_ERR_STATE;
    }
    if (svc->reconnect_attempts >= svc->max_reconnect_attempts) {
        svc->state = RBX_VC_STATE_ERROR;
        return RBX_ERR_STATE;
    }
    svc->reconnect_attempts++;
    svc->state = RBX_VC_STATE_RECONNECTING;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_leave(rbx_voice_chat_service_t *svc) {
    uint32_t i;
    if (svc == NULL) {
        return RBX_ERR_INVALID;
    }
    svc->state = RBX_VC_STATE_LEAVING;
    svc->session_id[0] = '\0';
    svc->reconnect_attempts = 0u;
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        svc->participants[i].active = 0u;
        svc->sfu_tracks[i].active = 0u;
    }
    svc->participant_count = 0u;
    svc->state = RBX_VC_STATE_IDLE;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI rbx_vc_state_t rbx_vc_get_state(
    const rbx_voice_chat_service_t *svc) {
    if (svc == NULL) {
        return RBX_VC_STATE_ERROR;
    }
    return svc->state;
}

RBX_EXPORT RBX_MSABI void rbx_vc_set_local_muted(
    rbx_voice_chat_service_t *svc, uint8_t muted) {
    if (svc == NULL) {
        return;
    }
    svc->local_muted = muted ? 1u : 0u;
}

RBX_EXPORT RBX_MSABI void rbx_vc_set_local_deafened(
    rbx_voice_chat_service_t *svc, uint8_t deafened) {
    if (svc == NULL) {
        return;
    }
    svc->local_deafened = deafened ? 1u : 0u;
    rbx_vc_update_spatial_gains(svc);
}

RBX_EXPORT RBX_MSABI void rbx_vc_set_listener_position(
    rbx_voice_chat_service_t *svc, float x, float y, float z) {
    if (svc == NULL) {
        return;
    }
    svc->listener_position = rbx_vec3_make(x, y, z);
    rbx_vc_update_spatial_gains(svc);
}

RBX_EXPORT RBX_MSABI void rbx_vc_set_rolloff(
    rbx_voice_chat_service_t *svc,
    rbx_vc_rolloff_mode_t mode,
    float min_distance,
    float max_distance,
    float rolloff_factor) {
    if (svc == NULL) {
        return;
    }
    svc->rolloff_mode = mode;
    svc->min_distance = (min_distance > 0.01f) ? min_distance : 0.01f;
    svc->max_distance = (max_distance > svc->min_distance)
                            ? max_distance
                            : svc->min_distance;
    svc->rolloff_factor = (rolloff_factor >= 0.0f) ? rolloff_factor : 0.0f;
    rbx_vc_update_spatial_gains(svc);
}

RBX_EXPORT RBX_MSABI float rbx_vc_compute_attenuation(
    rbx_vc_rolloff_mode_t mode,
    float distance,
    float min_distance,
    float max_distance,
    float rolloff_factor) {
    if (distance < 0.0f) {
        distance = 0.0f;
    }
    if (min_distance < 0.01f) {
        min_distance = 0.01f;
    }
    if (max_distance <= min_distance) {
        return (distance <= min_distance) ? 1.0f : 0.0f;
    }
    /* Hard cutoff beyond max_distance (matches spatial voice culling). */
    if (distance >= max_distance) {
        return 0.0f;
    }
    if (distance <= min_distance) {
        return 1.0f;
    }
    if (rolloff_factor <= 0.0f) {
        return 1.0f;
    }

    switch (mode) {
    case RBX_VC_ROLLOFF_LINEAR: {
        float span = max_distance - min_distance;
        float norm = (distance - min_distance) / span;
        return rbx_clampf(1.0f - rolloff_factor * norm, 0.0f, 1.0f);
    }
    case RBX_VC_ROLLOFF_EXPONENTIAL: {
        float ratio = distance / min_distance;
        float att = rbx_pow_positive(ratio, -rolloff_factor);
        return rbx_clampf(att, 0.0f, 1.0f);
    }
    case RBX_VC_ROLLOFF_INVERSE:
    default: {
        float denom = min_distance + rolloff_factor * (distance - min_distance);
        if (denom <= 0.0001f) {
            return 1.0f;
        }
        return rbx_clampf(min_distance / denom, 0.0f, 1.0f);
    }
    }
}

RBX_EXPORT RBX_MSABI int rbx_vc_add_participant(
    rbx_voice_chat_service_t *svc, uint64_t user_id) {
    uint32_t i;
    int free_idx = -1;
    if (svc == NULL || user_id == 0u) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        if (svc->participants[i].active) {
            if (svc->participants[i].user_id == user_id) {
                return RBX_OK;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (free_idx < 0) {
        return RBX_ERR_FULL;
    }
    rbx_mem_zero(&svc->participants[free_idx], sizeof(rbx_vc_participant_t));
    svc->participants[free_idx].active = 1u;
    svc->participants[free_idx].user_id = user_id;
    svc->participants[free_idx].volume = 1.0f;
    svc->participants[free_idx].attenuation = 1.0f;
    svc->participants[free_idx].effective_gain = svc->local_deafened ? 0.0f : 1.0f;
    svc->participant_count++;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_remove_participant(
    rbx_voice_chat_service_t *svc, uint64_t user_id) {
    uint32_t i;
    if (svc == NULL || user_id == 0u) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        if (svc->participants[i].active && svc->participants[i].user_id == user_id) {
            if (svc->participants[i].has_sfu_track) {
                rbx_vc_unmap_sfu_track(svc, svc->participants[i].sfu_track_id);
            }
            rbx_mem_zero(&svc->participants[i], sizeof(rbx_vc_participant_t));
            if (svc->participant_count > 0u) {
                svc->participant_count--;
            }
            return RBX_OK;
        }
    }
    return RBX_ERR_NOT_FOUND;
}

RBX_EXPORT RBX_MSABI rbx_vc_participant_t *rbx_vc_find_participant(
    rbx_voice_chat_service_t *svc, uint64_t user_id) {
    uint32_t i;
    if (svc == NULL || user_id == 0u) {
        return NULL;
    }
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        if (svc->participants[i].active && svc->participants[i].user_id == user_id) {
            return &svc->participants[i];
        }
    }
    return NULL;
}

static void rbx_vc_recompute_participant_gain(
    const rbx_voice_chat_service_t *svc, rbx_vc_participant_t *p) {
    rbx_vec3_t delta = rbx_vec3_sub(p->position, svc->listener_position);
    float dist = rbx_vec3_len(delta);
    p->attenuation = rbx_vc_compute_attenuation(
        svc->rolloff_mode, dist, svc->min_distance, svc->max_distance,
        svc->rolloff_factor);
    if (svc->local_deafened || p->muted || p->local_muted) {
        p->effective_gain = 0.0f;
        p->speaking = 0u;
    } else {
        p->effective_gain = rbx_clampf(p->volume, 0.0f, 1.0f) * p->attenuation;
    }
}

RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_position(
    rbx_voice_chat_service_t *svc, uint64_t user_id, float x, float y, float z) {
    rbx_vc_participant_t *p = rbx_vc_find_participant(svc, user_id);
    if (p == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    p->position = rbx_vec3_make(x, y, z);
    rbx_vc_recompute_participant_gain(svc, p);
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_muted(
    rbx_voice_chat_service_t *svc, uint64_t user_id, uint8_t muted) {
    rbx_vc_participant_t *p = rbx_vc_find_participant(svc, user_id);
    if (p == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    p->muted = muted ? 1u : 0u;
    rbx_vc_recompute_participant_gain(svc, p);
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_local_muted(
    rbx_voice_chat_service_t *svc, uint64_t user_id, uint8_t local_muted) {
    rbx_vc_participant_t *p = rbx_vc_find_participant(svc, user_id);
    if (p == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    p->local_muted = local_muted ? 1u : 0u;
    rbx_vc_recompute_participant_gain(svc, p);
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_volume(
    rbx_voice_chat_service_t *svc, uint64_t user_id, float volume) {
    rbx_vc_participant_t *p = rbx_vc_find_participant(svc, user_id);
    if (p == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    p->volume = rbx_clampf(volume, 0.0f, 1.0f);
    rbx_vc_recompute_participant_gain(svc, p);
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI void rbx_vc_update_spatial_gains(
    rbx_voice_chat_service_t *svc) {
    uint32_t i;
    if (svc == NULL) {
        return;
    }
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        if (svc->participants[i].active) {
            rbx_vc_recompute_participant_gain(svc, &svc->participants[i]);
        }
    }
}

RBX_EXPORT RBX_MSABI int rbx_vc_map_sfu_track(
    rbx_voice_chat_service_t *svc,
    uint64_t user_id,
    uint32_t track_id,
    const char *track_name,
    uint32_t ssrc) {
    rbx_vc_participant_t *p;
    uint32_t i;
    int free_idx = -1;
    if (svc == NULL || user_id == 0u || track_id == 0u) {
        return RBX_ERR_INVALID;
    }
    p = rbx_vc_find_participant(svc, user_id);
    if (p == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        if (svc->sfu_tracks[i].active) {
            if (svc->sfu_tracks[i].track_id == track_id) {
                svc->sfu_tracks[i].user_id = user_id;
                svc->sfu_tracks[i].ssrc = ssrc;
                rbx_str_copy(svc->sfu_tracks[i].track_name,
                             RBX_VC_MAX_TRACK_NAME, track_name);
                p->has_sfu_track = 1u;
                p->sfu_track_id = track_id;
                p->last_ssrc = ssrc;
                return RBX_OK;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }
    if (free_idx < 0) {
        return RBX_ERR_FULL;
    }
    rbx_mem_zero(&svc->sfu_tracks[free_idx], sizeof(rbx_vc_sfu_track_t));
    svc->sfu_tracks[free_idx].active = 1u;
    svc->sfu_tracks[free_idx].track_id = track_id;
    svc->sfu_tracks[free_idx].user_id = user_id;
    svc->sfu_tracks[free_idx].ssrc = ssrc;
    rbx_str_copy(svc->sfu_tracks[free_idx].track_name,
                 RBX_VC_MAX_TRACK_NAME, track_name);
    p->has_sfu_track = 1u;
    p->sfu_track_id = track_id;
    p->last_ssrc = ssrc;
    return RBX_OK;
}

RBX_EXPORT RBX_MSABI int rbx_vc_unmap_sfu_track(
    rbx_voice_chat_service_t *svc, uint32_t track_id) {
    uint32_t i;
    if (svc == NULL || track_id == 0u) {
        return RBX_ERR_INVALID;
    }
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        if (svc->sfu_tracks[i].active &&
            svc->sfu_tracks[i].track_id == track_id) {
            uint64_t uid = svc->sfu_tracks[i].user_id;
            rbx_vc_participant_t *p = rbx_vc_find_participant(svc, uid);
            if (p != NULL && p->has_sfu_track && p->sfu_track_id == track_id) {
                p->has_sfu_track = 0u;
                p->sfu_track_id = 0u;
            }
            rbx_mem_zero(&svc->sfu_tracks[i], sizeof(rbx_vc_sfu_track_t));
            return RBX_OK;
        }
    }
    return RBX_ERR_NOT_FOUND;
}

RBX_EXPORT RBX_MSABI uint64_t rbx_vc_find_user_by_sfu_track(
    const rbx_voice_chat_service_t *svc, uint32_t track_id) {
    uint32_t i;
    if (svc == NULL || track_id == 0u) {
        return 0u;
    }
    for (i = 0; i < RBX_VC_MAX_PARTICIPANTS; ++i) {
        if (svc->sfu_tracks[i].active &&
            svc->sfu_tracks[i].track_id == track_id) {
            return svc->sfu_tracks[i].user_id;
        }
    }
    return 0u;
}

RBX_EXPORT RBX_MSABI uint8_t rbx_opus_pack_toc(
    uint8_t config, uint8_t stereo, uint8_t frame_code) {
    return (uint8_t)(((config & 0x1Fu) << 3) |
                     ((stereo ? 1u : 0u) << 2) |
                     (frame_code & 0x03u));
}

RBX_EXPORT RBX_MSABI void rbx_opus_parse_toc(
    uint8_t toc, uint8_t *out_config, uint8_t *out_stereo, uint8_t *out_frame_code) {
    if (out_config != NULL) {
        *out_config = (uint8_t)((toc >> 3) & 0x1Fu);
    }
    if (out_stereo != NULL) {
        *out_stereo = (uint8_t)((toc >> 2) & 0x01u);
    }
    if (out_frame_code != NULL) {
        *out_frame_code = (uint8_t)(toc & 0x03u);
    }
}

RBX_EXPORT RBX_MSABI int rbx_vc_ingest_opus_packet(
    rbx_voice_chat_service_t *svc,
    uint64_t user_id,
    const rbx_opus_packet_header_t *hdr) {
    rbx_vc_participant_t *p;
    if (svc == NULL || hdr == NULL || svc->state != RBX_VC_STATE_JOINED) {
        return RBX_ERR_STATE;
    }
    p = rbx_vc_find_participant(svc, user_id);
    if (p == NULL) {
        return RBX_ERR_NOT_FOUND;
    }
    /* Muted or deafened participants drop incoming audio energy immediately. */
    if (svc->local_deafened || p->muted || p->local_muted) {
        p->speaking = 0u;
        return RBX_OK;
    }
    if (p->has_seq) {
        uint16_t delta = (uint16_t)(hdr->seq - p->last_seq);
        if (delta == 0u || delta > 0x8000u) {
            /* Duplicate or out-of-order old packet. */
            return RBX_OK;
        }
        if (delta > 1u) {
            p->packets_lost += (uint32_t)(delta - 1u);
        }
    }
    p->has_seq = 1u;
    p->last_seq = hdr->seq;
    p->last_ssrc = hdr->ssrc;
    p->packets_received++;
    p->bytes_received += (uint32_t)hdr->payload_len;
    rbx_vc_recompute_participant_gain(svc, p);
    p->speaking = (hdr->payload_len > 0u && p->effective_gain > 0.0f) ? 1u : 0u;
    return RBX_OK;
}
