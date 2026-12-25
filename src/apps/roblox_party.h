/*
 * apps/roblox_party.h - Pure-C11 Party / Squads & Party Voice backend for Roblox.
 *
 * Implements thread-safe party/squad lifecycle, invite management, coordinated RCC room launch,
 * deterministic Cloudflare Realtime SFU voice room allocation (`party:<id>`) compatible with
 * `src/apps/roblox_voice.c`'s `/v1/voice/` endpoints, and Roblox Squads / Presence v1 routes.
 */
#ifndef HOLYWISP_ROBLOX_PARTY_H
#define HOLYWISP_ROBLOX_PARTY_H

#include "holywisp/app.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_PARTY_MAX_PARTIES    128u
#define HW_ROBLOX_PARTY_MAX_MEMBERS    16u
#define HW_ROBLOX_PARTY_MAX_INVITES    32u
#define HW_ROBLOX_PARTY_ID_LEN         64u
#define HW_ROBLOX_PARTY_ROOM_LEN       64u
#define HW_ROBLOX_PARTY_NAME_LEN       64u
#define HW_ROBLOX_PARTY_VOICE_ROOM_LEN 80u
#define HW_ROBLOX_PARTY_MAX_BODY       (64u * 1024u)

/* Snapshot of a user's active party for cross-module presence/launch integration. */
typedef struct hw_roblox_party_info {
	char id[HW_ROBLOX_PARTY_ID_LEN];
	char channel_id[HW_ROBLOX_PARTY_ID_LEN];
	char room_id[HW_ROBLOX_PARTY_ROOM_LEN];
	char voice_room_id[HW_ROBLOX_PARTY_VOICE_ROOM_LEN];
	int64_t leader_user_id;
	int64_t place_id;
	int voice_active;
	int member_in_voice;
	size_t member_count;
} hw_roblox_party_info;

/* Optional caller identity resolver (e.g. wired to roblox_accounts session lookup).
 * Returns 1 if an authenticated user was found and *user_id_out / display_name_out were filled,
 * 0 if unauthenticated, or -1 on error. */
typedef int (*hw_roblox_party_session_fn)(void *ud, const hw_app_http_req *req, int64_t *user_id_out,
                                          char *display_name_out, size_t display_name_cap);

/* Route handler called from roblox_api_compat.c or roblox_accounts.c.
 * Returns 1 if `path` matched a party/squads route and `resp` was populated, 0 otherwise. */
int hw_roblox_party_handle_http(const char *path, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head);

/* Lookup the active party for `user_id`. Returns 1 if found and `out` populated, 0 otherwise. */
int hw_roblox_party_get_user_party(int64_t user_id, hw_roblox_party_info *out);

/* Return 1 if `voice_room_id` is not a `party:` room, or if `user_id` is a member/invitee
 * of that party. Return 0 otherwise (deny access to unauthorized callers). */
int hw_roblox_party_user_can_access_voice_room(const char *voice_room_id, int64_t user_id);

/* Register or clear (pass NULL) the caller identity resolver callback. */
void hw_roblox_party_set_session_fn(hw_roblox_party_session_fn fn, void *ud);

/* Reset all in-memory party state (for unit tests). */
void hw_roblox_party_reset_for_test(void);

#ifdef __cplusplus
}
#endif

#endif
