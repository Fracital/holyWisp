# Roblox Platform Parity Gap Matrix

Evidence-backed comparison of upstream Roblox client/server surfaces against the current `holyWisp` C11 backend and `tools/roblox-astro` frontend.

## Sources Mined

- `/home/dev/src/Roblox-Client-Tracker/Full-API-Dump.json` (983 classes; 59 matched across social, party, voice, presence, teleport, notification, badge, avatar, and privacy domains)
- `/home/dev/src/Roblox-Client-Tracker/FVariables.txt` (18,268 variables; domain counts: `voice_call` 264, `outfit_emote` 130, `squad_party` 75, `badges_passes_fav` 75, `presence_join` 36, `privacy_settings` 18, `private_server` 5)
- `/home/dev/src/roblox-studio-recon/docs/routes_all.txt` (187 route strings)
- `/home/dev/src/roblox-studio-recon/docs/route_handlers.json` (187 routes, 165 with candidate handlers, 24 admin-gated)
- `src/apps/roblox_*.c` (especially `roblox_voice.c`, `roblox_accounts.c`, `roblox_api_compat.c`, `roblox_catalog.c`, `roblox_web.c`, `roblox_admin.c`)
- `tools/roblox-astro/src/` (pages, components, and client libs)

Note: Statuses use `PRESENT` (implemented end-to-end or functional on the primary path), `PARTIAL` (backend or stub exists without full wiring/UI/persistence), and `MISSING` (no route, table, or UI).

## Summary Matrix

| Domain | Backend Status | Astro UI Status | Primary Gap |
| --- | --- | --- | --- |
| 1. Parties / Squads | MISSING | MISSING | No `squads/v1/*`, party tables, cross-experience party voice room, or party-leader RCC launch |
| 2. Website Voice Calls | PARTIAL | MISSING | In-game spatial voice backend (`roblox_voice.c`) exists; no 1:1/group call signaling, ringing, or ChatDrawer/TopNav UI |
| 3. Live Presence & Join Friend | PARTIAL | PARTIAL | `roblox_accounts.c` has real DB presence; `roblox_api_compat.c` `/v1/presence/users` ignores `placeId`/`gameId`/`roomId` |
| 4a. Private / VIP Servers | PRESENT | PARTIAL | Full `/v1/vip-servers/*` + `/v1/games/vip-servers/*` + `pages/private-server/configure.astro` exist; missing join-ticket parity for `/v1/join-private-game` and `/v1/join-reserved-game` |
| 4b. Notifications Bell | PARTIAL | PARTIAL | `roblox_accounts.c` has `roblox_notifications` table + `/roblox/social/notifications*`; `roblox_api_compat.c` `/v1/notifications/unread-count` returns hardcoded `0` |
| 4c. Badges / Passes / Favorites | PARTIAL | PARTIAL | `roblox_catalog.c` has real DB tables (`roblox_catalog_favorites`, `roblox_catalog_badges`, `roblox_catalog_badge_awards`); `roblox_api_compat.c` badges return synthetic IDs; missing `/v1/users/{userId}/badges/awarded-dates` DB wiring |
| 4d. Saved Outfit Slots | PRESENT | PRESENT | `roblox_avatar_outfits` table + `/roblox/avatar/outfits*` + `pages/my/avatar.astro` panel exist; missing upstream `/v3/outfits/*` and `/v4/outfits/*` aliases |
| 4e. Emotes | MISSING | PARTIAL | `/v1/emotes/set-all-emotes` missing; `roblox_api_compat.c` returns `"emotes":[]` |
| 4f. Quick Login | PRESENT | PRESENT | `/roblox/account/quick-login/*` and `/v1/login/*` aliases exist in `roblox_accounts.c`; wired in `pages/login.astro` and `SignInModal.astro` |
| 4g. Voice & Privacy Settings | PARTIAL | PARTIAL | `roblox_api_compat.c` returns static all-enabled JSON for `/v1/settings/user-settings`, `/voice/v1/settings/*`, and `/v2/chat-settings`; not persisted per user |

## 1. Parties / Squads (`squads/v1/*`, Group-Up, Cross-Experience Party Voice, Shared RCC Launch)

Upstream references:
- `Full-API-Dump.json`: `PartyEmulatorService` (`CreateNewParty`, `DeleteParty`, `GetEmulatedPartyAsync`, `SetPlayerPartyId`), `SocialService.GetPlayersByPartyId`, `VoiceChatInternal.GetGroupId`, `Player.PartyId`
- `routes_all.txt` / `route_handlers.json`: `/v1/join-party-voice`, `/v2/join-party-voice`, `/v1/join-private-party`, `/v1/play-with-party`, `/v1/join-play-together-game`
- `FVariables.txt`: 75 squad/party matches (e.g., `DFFlagFixJoinLeavePartyDevAPILog`, `DFIntGetPartyAsyncThrottledEventThrottleHundredthsPercent`)

| API / Surface | Status | Current Evidence | Gap |
| --- | --- | --- | --- |
| `POST /squads/v1/create-or-join-squad` (or `/roblox/party/*` equivalent) | MISSING | Not present in `src/apps/roblox_*.c` | Need Postgres tables (`roblox_parties`, `roblox_party_members`, `roblox_party_invites`) and CRUD handlers |
| `GET /squads/v1/get-squad-from-id` / `GET /squads/v1/list-squads` | MISSING | Not present | Need member roster, leader ID, current voice room ID, and active place/RCC room |
| `POST /squads/v1/invite-to-squad` / `join-squad` / `leave-squad` | MISSING | Not present | Need invite delivery into `roblox_notifications` + real-time chat notification |
| `POST /v1/join-party-voice` / `POST /v2/join-party-voice` | MISSING | Only in upstream `routes_all.txt` | Need bridge to `roblox_voice.c` using deterministic `roomId = "party:" + partyId` for cross-experience persistence |
| `POST /v1/play-with-party` / `POST /v1/join-private-party` | MISSING | Not present; `roblox_web.c:1425` returns empty `"PartyId":""` | Need party-leader game launch that provisions/reuses one shared RCC room and pushes join signal to party members |
| `POST /v1/join-play-together-game` | PARTIAL | Intercepted in `roblox_web.c:1266` | Must read party's active `roomId` / `placeId` instead of generic solo/public join |
| Party / Squad UI (`TopNav`, `ChatDrawer`, `users/friends.astro`) | MISSING | No party tray or group-up controls in `tools/roblox-astro/src/` | Add party bar/drawer showing members, voice toggle, "Join Leader" / "Launch Together" button |

## 2. Website Voice Calls (1:1 and Group WebRTC Calls via `roblox_voice.c`)

`src/apps/roblox_voice.c` (1,417 lines) is already a pure-C11 Cloudflare Realtime SFU + ephemeral TURN backend (`dlopen("libcurl.so.4")`, fallback `stun:stun.cloudflare.com:3478`, `HW_ROBLOX_VOICE_MAX_PEERS = 256`, `RV_PEER_TTL_SEC = 300`).

Existing voice backend routes (`src/apps/roblox_voice.c:1342-1385`, mounted via `roblox_api_compat.c:4978`):
- `GET /voice/v1/settings`, `GET /v1/voice/settings` (`PRESENT`)
- `GET /v1/voice/ice` (`PRESENT` - Cloudflare TURN credentials + STUN fallback)
- `POST /v1/voice/join` (`PRESENT` - creates Cloudflare Calls session per `roomId`)
- `POST /v1/voice/publish` (`PRESENT`)
- `POST /v1/voice/subscribe` (`PRESENT`)
- `POST /v1/voice/answer` (`PRESENT`)
- `POST /v1/voice/close` (`PRESENT`)
- `POST /v1/voice/position` (`PRESENT` - 3D spatial position for in-experience voice)
- `GET /v1/voice/peers` (`PRESENT`)

Upstream references:
- `routes_all.txt` / `route_handlers.json`: `/api/ice-servers`, `/v1/turn/all-regions`, `/v3/rcc/getroomserver`, `/v3/rcc/turnauth`, `/v3/rcc/platform-muted-users`
- `Full-API-Dump.json`: `VoiceChatService` (72 members), `VoiceChatInternal` (32 members)

| API / Surface | Status | Current Evidence | Gap |
| --- | --- | --- | --- |
| SFU session, ICE, publish/subscribe/answer/close/peers | PRESENT | `src/apps/roblox_voice.c:798-1385` | Reusable directly for website 1:1 and group calls by passing `roomId = "call:<id>"` or `"party:<id>"` |
| Call signaling (`start`, `ring`, `accept`, `decline`, `end`, `active`) | MISSING | Not present in `roblox_accounts.c` or `roblox_voice.c` | Need call state machine table or in-memory registry + chat/notification ring events |
| Call auth / room access check | MISSING | `roblox_voice.c` accepts any `roomId` string | Gate `call:*` and `party:*` rooms on authenticated membership so non-members cannot subscribe |
| `/v3/rcc/turnauth` / `/api/ice-servers` / `/v1/turn/all-regions` aliases | MISSING | Only `/v1/voice/ice` exists | Add compat alias forwarding to `handle_ice` if native client calls them |
| `ChatDrawer.astro` call UI | MISSING | `ChatDrawer.astro` has 0 voice/call/party references | Wire existing `src/lib/roblox-voice.ts` controller (disable HRTF 3D panner for flat call mode) into `ChatDrawer.astro` and `TopNav.astro` |
| Persistent cross-page call bar | MISSING | `roblox-voice.ts` is only used inside `play-frame.astro` | Mount floating call bar in `layouts/Shell.astro` (or iframe/persistent controller) |

## 3. Live Presence & Join Friend

Upstream references:
- `routes_all.txt`: `/v1/presence/users`, `/v1/play-with-user`, `/v2/play-with-user`, `/v1/join-game-instance`
- `FVariables.txt`: `DFFlagPlayerPresenceAPI`, `DFFlagEnableUserPresenceTokenRcc`

| API / Surface | Status | Current Evidence | Gap |
| --- | --- | --- | --- |
| `POST /roblox/social/presence/heartbeat` | PRESENT | `src/apps/roblox_accounts.c:4452` (writes `roblox_presence`, 120s TTL) | Ensure `play-frame.astro` sends heartbeats with active `place_id` + `room_id` |
| `POST /roblox/social/presence/users` | PRESENT | `src/apps/roblox_accounts.c:4508` (queries `roblox_presence`) | Works for web UI when authenticated |
| `POST /v1/presence/users` (compat) | PARTIAL | `src/apps/roblox_api_compat.c:2935-2984` | Hardcodes `"placeId":null,"rootPlaceId":null,"gameId":null,"universeId":null` and only emits `userPresenceType` 0 (Offline) or 1 (Website), never 2 (InGame) or 3 (InStudio) |
| `POST /v1/play-with-user` / `POST /v2/play-with-user` | MISSING | Only in upstream `routes_all.txt` | Need target user lookup in `roblox_presence` -> return join target for their active `room_id` |
| Friends page "Join" button | PRESENT | `tools/roblox-astro/src/pages/users/friends.astro:113-125` | Calls `RccApi.joinRoom(f.roomId)`; add navigation into `play-frame.astro` after join and show presence badge consistently on Profile and Home friend carousels |

## 4. Other Platform Features

| Feature | API / Surface | Status | Evidence | Gap / Next Step |
| --- | --- | --- | --- | --- |
| Private / VIP Servers | `POST /v1/games/vip-servers/{id}`, `GET/PATCH /v1/vip-servers/{id}`, `/permissions`, `/subscription`, `/v1/vip-server/can-invite/{id}` | PRESENT | `src/apps/roblox_api_compat.c:5308-5338`, `pages/private-server/configure.astro` | Wire `/v1/join-private-game`, `/v2/join-private-game`, `/v1/join-reserved-game`, `/v2/join-reserved-game` to validate VIP access codes and launch isolated RCC rooms |
| Notifications Bell | `/roblox/social/notifications`, `/unread-count`, mark-read | PARTIAL | `roblox_accounts.c:792` (`roblox_notifications` table), `components/TopNav.astro:77-87` | Fix `roblox_api_compat.c:3407` (`/v1/notifications/unread-count`) which returns hardcoded `0`; push party invites, incoming calls, and friend joins into `roblox_notifications` |
| Badges | `roblox_catalog_badges` / `roblox_catalog_badge_awards`, `/v1/badges/{id}` | PARTIAL | `roblox_catalog.c:852-876`, `roblox_api_compat.c:3101` | Replace synthetic badge response in `roblox_api_compat.c` with real DB rows; implement `/v1/users/{userId}/badges/awarded-dates` |
| Game Passes | `roblox_catalog_gamepasses`, `handle_gamepass_is_owned`, `handle_gamepass_purchase` | PARTIAL | `roblox_catalog.c:819`, `roblox_api_compat.c:167-169` | Verify batch ownership endpoint matches `Full-API-Dump.json` `MarketplaceService` expectations and surface owned passes on profile/game pages |
| Favorites | `POST/DELETE /roblox/catalog/entries/{id}/favorite`, `GET /roblox/catalog/favorites/me` | PRESENT | `roblox_catalog.c:15-17,2351` | Add compat aliases for `/v1/games/{universeId}/favorites` if needed by native client |
| Saved Outfit Slots | `roblox_avatar_outfits`, `/roblox/avatar/outfits*`, `pages/my/avatar.astro` | PRESENT | `roblox_accounts.c:690`, `pages/my/avatar.astro:196` | Add compat aliases for `/v3/outfits/*` and `/v4/outfits/*` (`routes_all.txt`) |
| Emotes | `/v1/emotes/set-all-emotes` | MISSING | `roblox_api_compat.c:2189,2197` returns `"emotes":[]` | Add equipped emote slots column/table, `POST /v1/emotes/set-all-emotes` handler, and emote picker tab in `pages/my/avatar.astro` |
| Quick Login | `/roblox/account/quick-login/{create,status,cancel,approve,redeem}`, `/v1/login/*` | PRESENT | `roblox_accounts.c:2712-3093`, `pages/login.astro`, `SignInModal.astro` | Complete end-to-end; verify rate limit and audit logging |
| Voice & Privacy Settings | `/v1/settings/user-settings`, `/voice/v1/settings/*`, `/v2/chat-settings`, `account.astro #!/privacy` | PARTIAL | `roblox_api_compat.c:4981-4989`, `roblox_api_compat.c:3170`, `pages/my/account.astro:9,346` | Persist per-user privacy toggles (who can chat, call, invite to party, follow into game, voice enabled) in Postgres and return them from compat routes instead of static all-true JSON |

## Prioritized Next Items

### P0 (Core Party + Call + Live Join Loop)
1. **Unify `/v1/presence/users` (`roblox_api_compat.c`) with `roblox_presence` table** so `userPresenceType=2` (InGame), `placeId`, and `gameId`/`roomId` are real everywhere.
2. **Add Party/Squad backend (`src/apps/roblox_party.c` or inside `roblox_accounts.c`)**: tables (`roblox_parties`, `roblox_party_members`, `roblox_party_invites`), `/squads/v1/*` + `/roblox/party/*` routes, `/v1/join-party-voice`, `/v1/play-with-party`, and `/v1/join-play-together-game` backed by one shared RCC room ID.
3. **Add Website Call Signaling + Room ACL in `roblox_voice.c`**: `call:*` and `party:*` room membership checks, 1:1/group ring/accept/decline/end API, and notification emission into `roblox_notifications`.
4. **Add Party + Call UI in `tools/roblox-astro`**: wire `src/lib/roblox-voice.ts` (flat non-spatial mode) into `ChatDrawer.astro`, `TopNav.astro`, and a persistent call bar in `Shell.astro`, plus party controls on `users/friends.astro` and `games/[placeId].astro`.

### P1 (Platform Polish)
5. **Fix `/v1/notifications/unread-count`** in `roblox_api_compat.c` to query `roblox_notifications` instead of returning hardcoded `0`.
6. **Persist Voice & Privacy Settings** per account (who can message, call, join game, invite to party, mic enabled) and serve them from `/v1/settings/user-settings`, `/voice/v1/settings/*`, and `/v2/chat-settings`.
7. **Wire VIP/Private/Reserved game joins**: `/v1/join-private-game`, `/v2/join-private-game`, `/v1/join-reserved-game`, `/v2/join-reserved-game`.
8. **Friends join UX**: navigate into `play-frame.astro` after `RccApi.joinRoom` succeeds on `users/friends.astro` and expose `/v1/play-with-user`.

### P2 (Catalog & Avatar Parity)
9. **Badges DB wiring**: replace synthetic `handle_badge_by_id` in `roblox_api_compat.c` with `roblox_catalog_badges` and add `/v1/users/{userId}/badges/awarded-dates`.
10. **Emotes**: implement `/v1/emotes/set-all-emotes` and equipped emote persistence + UI tab in `pages/my/avatar.astro`.
11. **Outfit compat aliases**: map `/v3/outfits/*` and `/v4/outfits/*` onto existing `roblox_avatar_outfits`.
