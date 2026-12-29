/*
 * apps/roblox_voice.h - Pure-C11 Cloudflare Realtime SFU + TURN voice backend for Roblox.
 *
 * Mirrors kewl's Cloudflare Calls SFU (`https://rtc.live.cloudflare.com/v1/apps/<appId>/sessions`)
 * and ephemeral TURN (`https://rtc.live.cloudflare.com/v1/turn/keys/<keyId>/credentials/generate-ice-servers`)
 * API contract with a self-contained lazy `dlopen` `libcurl` transport, thread-safe per-place/job
 * room registry, 3D speaker positions, mute state, and published SFU track tracking.
 */
#ifndef HOLYWISP_ROBLOX_VOICE_H
#define HOLYWISP_ROBLOX_VOICE_H

#include "holywisp/app.h"
#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_VOICE_MAX_PEERS             256u
#define HW_ROBLOX_VOICE_MAX_CALLS             128u
#define HW_ROBLOX_VOICE_MAX_CALL_PARTICIPANTS 16u
#define HW_ROBLOX_VOICE_ID_LEN                64u
#define HW_ROBLOX_VOICE_SESSION_LEN           128u
#define HW_ROBLOX_VOICE_TRACK_LEN             128u
#define HW_ROBLOX_VOICE_MID_LEN               64u
#define HW_ROBLOX_VOICE_MAX_BODY              (128u * 1024u)
#define HW_ROBLOX_VOICE_TURN_TTL_SEC          3600
#define HW_ROBLOX_VOICE_DEFAULT_STUN          "stun:stun.cloudflare.com:3478"

typedef struct hw_roblox_voice_sub_source {
	const char *session_id;
	const char *track_name;
} hw_roblox_voice_sub_source;

/* Optional HTTP hook for unit tests to inspect outgoing Cloudflare SFU/TURN requests.
 * Returns 0 on success with *status_out and resp_out filled, or -1 on transport failure. */
typedef int (*hw_roblox_voice_http_fn)(void *ud, const char *method, const char *url, const char *bearer_token,
                                       const char *json_body, size_t body_len, long *status_out, hw_buf *resp_out);

/* Route handler called from roblox_api_compat.c.
 * Returns 1 if `path` matched a voice route and `resp` was populated, 0 otherwise. */
int hw_roblox_voice_handle_http(const char *path, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head);

/* Pure JSON serializers matching kewl's Cloudflare Realtime SFU API contract. */
int hw_roblox_voice_serialize_publish_req(hw_buf *out, const char *mid, const char *track_name,
                                          const char *sdp_obj_json, size_t sdp_obj_len);
int hw_roblox_voice_serialize_subscribe_req(hw_buf *out, const hw_roblox_voice_sub_source *sources, size_t count);
int hw_roblox_voice_serialize_answer_req(hw_buf *out, const char *sdp_obj_json, size_t sdp_obj_len);
int hw_roblox_voice_serialize_close_req(hw_buf *out, const char *const *mids, size_t count);

/* Return 1 if `room_id` is not a `call:` room, or if `user_id` is a participant
 * of that active/ringing call. Return 0 otherwise (deny access to non-participants). */
int hw_roblox_voice_user_can_access_call_room(const char *room_id, int64_t user_id);

/* Credential override and test helpers. */
void hw_roblox_voice_set_credentials(const char *app_id, const char *app_secret, const char *turn_key_id,
                                     const char *turn_api_token);
void hw_roblox_voice_set_http_hook(hw_roblox_voice_http_fn fn, void *ud);
void hw_roblox_voice_reset_for_test(void);

#ifdef __cplusplus
}
#endif

#endif
