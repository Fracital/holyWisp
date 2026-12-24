/*
 * voice_chat_service.h: Reconstructed C11 VoiceChatService / VoiceChatInternal
 * state machine, participant table, 3D spatial rolloff attenuation, mute/deafen
 * enforcement, Cloudflare SFU track mapping, and Opus frame header/packet state.
 *
 * Grounded in strings from RobloxPlayerBeta.exe (PE32+ x86-64):
 *   VoiceChatService, VoiceChatInternal, VoiceChatAutoReconnectAttempts,
 *   VoiceChatAutoReconnectBackoffMs, VoiceChatCallingQueueSize,
 *   OpusCodec, OpusAudioEncoder, OpusAudioDecoder, OpusDynamicPacketLoss.
 */
#ifndef CLIENT_DECOMP_VOICE_CHAT_SERVICE_H
#define CLIENT_DECOMP_VOICE_CHAT_SERVICE_H

#include "../client_abi.h"

#define RBX_VC_MAX_PARTICIPANTS 64
#define RBX_VC_MAX_TRACK_NAME   64
#define RBX_VC_MAX_SESSION_ID   64

typedef enum rbx_vc_state {
    RBX_VC_STATE_IDLE = 0,
    RBX_VC_STATE_CONNECTING = 1,
    RBX_VC_STATE_JOINED = 2,
    RBX_VC_STATE_RECONNECTING = 3,
    RBX_VC_STATE_LEAVING = 4,
    RBX_VC_STATE_ERROR = 5
} rbx_vc_state_t;

typedef enum rbx_vc_rolloff_mode {
    RBX_VC_ROLLOFF_INVERSE = 0,
    RBX_VC_ROLLOFF_LINEAR = 1,
    RBX_VC_ROLLOFF_EXPONENTIAL = 2
} rbx_vc_rolloff_mode_t;

typedef enum rbx_vc_backend {
    RBX_VC_BACKEND_DESKTOP_AUDIO = 0,
    RBX_VC_BACKEND_WASM_WEBRTC = 1
} rbx_vc_backend_t;

/* RFC 6716 Opus packet TOC header and RTP-like sequence/loss state. */
typedef struct rbx_opus_packet_header {
    uint8_t toc;        /* [config:5 | stereo:1 | code:2] */
    uint8_t config;     /* 0..31 */
    uint8_t stereo;     /* 0 = mono, 1 = stereo */
    uint8_t frame_code; /* 0..3 */
    uint16_t seq;
    uint32_t timestamp;
    uint32_t ssrc;
    uint16_t payload_len;
} rbx_opus_packet_header_t;

typedef struct rbx_vc_sfu_track {
    uint8_t active;
    uint32_t track_id;
    char track_name[RBX_VC_MAX_TRACK_NAME];
    uint64_t user_id;
    uint32_t ssrc;
} rbx_vc_sfu_track_t;

typedef struct rbx_vc_participant {
    uint8_t active;
    uint64_t user_id;
    rbx_vec3_t position;
    float volume;          /* 0.0 .. 1.0 user gain */
    float attenuation;     /* computed 0.0 .. 1.0 spatial factor */
    float effective_gain;  /* 0.0 when muted/deafened/out-of-range */
    uint8_t muted;         /* remote/server mute */
    uint8_t local_muted;   /* local user mute override */
    uint8_t speaking;
    uint8_t has_sfu_track;
    uint32_t sfu_track_id;
    uint32_t last_ssrc;
    uint16_t last_seq;
    uint8_t has_seq;
    uint32_t packets_received;
    uint32_t packets_lost;
    uint32_t bytes_received;
} rbx_vc_participant_t;

typedef struct rbx_voice_chat_service {
    rbx_vc_state_t state;
    rbx_vc_backend_t backend;
    rbx_vc_rolloff_mode_t rolloff_mode;

    uint64_t local_user_id;
    char session_id[RBX_VC_MAX_SESSION_ID];

    uint8_t local_muted;
    uint8_t local_deafened;
    uint8_t voice_enabled;

    rbx_vec3_t listener_position;
    float min_distance;
    float max_distance;
    float rolloff_factor;

    uint32_t reconnect_attempts;
    uint32_t max_reconnect_attempts;
    uint32_t reconnect_backoff_ms;
    uint32_t calling_queue_size;

    uint32_t participant_count;
    rbx_vc_participant_t participants[RBX_VC_MAX_PARTICIPANTS];
    rbx_vc_sfu_track_t sfu_tracks[RBX_VC_MAX_PARTICIPANTS];
} rbx_voice_chat_service_t;

/* Lifecycle and state machine */
RBX_EXPORT RBX_MSABI void rbx_vc_init(
    rbx_voice_chat_service_t *svc, uint64_t local_user_id);
RBX_EXPORT RBX_MSABI int rbx_vc_begin_join(
    rbx_voice_chat_service_t *svc, const char *session_id);
RBX_EXPORT RBX_MSABI int rbx_vc_complete_join(
    rbx_voice_chat_service_t *svc);
RBX_EXPORT RBX_MSABI int rbx_vc_trigger_reconnect(
    rbx_voice_chat_service_t *svc);
RBX_EXPORT RBX_MSABI int rbx_vc_leave(
    rbx_voice_chat_service_t *svc);
RBX_EXPORT RBX_MSABI rbx_vc_state_t rbx_vc_get_state(
    const rbx_voice_chat_service_t *svc);

/* Local mute/deafen and spatial listener config */
RBX_EXPORT RBX_MSABI void rbx_vc_set_local_muted(
    rbx_voice_chat_service_t *svc, uint8_t muted);
RBX_EXPORT RBX_MSABI void rbx_vc_set_local_deafened(
    rbx_voice_chat_service_t *svc, uint8_t deafened);
RBX_EXPORT RBX_MSABI void rbx_vc_set_listener_position(
    rbx_voice_chat_service_t *svc, float x, float y, float z);
RBX_EXPORT RBX_MSABI void rbx_vc_set_rolloff(
    rbx_voice_chat_service_t *svc,
    rbx_vc_rolloff_mode_t mode,
    float min_distance,
    float max_distance,
    float rolloff_factor);

/* Spatial attenuation math */
RBX_EXPORT RBX_MSABI float rbx_vc_compute_attenuation(
    rbx_vc_rolloff_mode_t mode,
    float distance,
    float min_distance,
    float max_distance,
    float rolloff_factor);

/* Participant slots */
RBX_EXPORT RBX_MSABI int rbx_vc_add_participant(
    rbx_voice_chat_service_t *svc, uint64_t user_id);
RBX_EXPORT RBX_MSABI int rbx_vc_remove_participant(
    rbx_voice_chat_service_t *svc, uint64_t user_id);
RBX_EXPORT RBX_MSABI rbx_vc_participant_t *rbx_vc_find_participant(
    rbx_voice_chat_service_t *svc, uint64_t user_id);
RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_position(
    rbx_voice_chat_service_t *svc, uint64_t user_id, float x, float y, float z);
RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_muted(
    rbx_voice_chat_service_t *svc, uint64_t user_id, uint8_t muted);
RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_local_muted(
    rbx_voice_chat_service_t *svc, uint64_t user_id, uint8_t local_muted);
RBX_EXPORT RBX_MSABI int rbx_vc_set_participant_volume(
    rbx_voice_chat_service_t *svc, uint64_t user_id, float volume);
RBX_EXPORT RBX_MSABI void rbx_vc_update_spatial_gains(
    rbx_voice_chat_service_t *svc);

/* Cloudflare SFU track mapping */
RBX_EXPORT RBX_MSABI int rbx_vc_map_sfu_track(
    rbx_voice_chat_service_t *svc,
    uint64_t user_id,
    uint32_t track_id,
    const char *track_name,
    uint32_t ssrc);
RBX_EXPORT RBX_MSABI int rbx_vc_unmap_sfu_track(
    rbx_voice_chat_service_t *svc, uint32_t track_id);
RBX_EXPORT RBX_MSABI uint64_t rbx_vc_find_user_by_sfu_track(
    const rbx_voice_chat_service_t *svc, uint32_t track_id);

/* Opus TOC header & packet state */
RBX_EXPORT RBX_MSABI uint8_t rbx_opus_pack_toc(
    uint8_t config, uint8_t stereo, uint8_t frame_code);
RBX_EXPORT RBX_MSABI void rbx_opus_parse_toc(
    uint8_t toc, uint8_t *out_config, uint8_t *out_stereo, uint8_t *out_frame_code);
RBX_EXPORT RBX_MSABI int rbx_vc_ingest_opus_packet(
    rbx_voice_chat_service_t *svc,
    uint64_t user_id,
    const rbx_opus_packet_header_t *hdr);

#endif /* CLIENT_DECOMP_VOICE_CHAT_SERVICE_H */
