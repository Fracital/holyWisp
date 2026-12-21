# Roblox v1/v2 Web API Compatibility Router (`roblox_api_compat`)

`roblox_api_compat` is a compiled-in, pure-C11 holyWisp app module (`HW_APP_ABI_VERSION 1`) that
implements authentic Roblox v1/v2 Web API JSON envelopes under `/v1/` and `/v2/` backed by
`roblox_trending`, `rcc_rooms` live room providers / `roblox_health` metrics, `roblox_accounts`
sessions, and thread-safe in-memory state.

## Enabling in config

```nginx
server {
    listen 8080;
    use roblox_api_compat;
}
```

Default mounts: `/v1`, `/v2`. Requests under `/v1` or `/v2` that do not match one of the 36
compatibility endpoints return `0` (pass-through) so other modules remain unaffected.

## Supported Endpoints (36)

### Users & Social (9)
- `GET /v1/users/authenticated` — resolves `roblox_accounts` session (or live `/v2/login` / `/v2/signup` user).
- `GET /v1/users/<id>` — user profile envelope.
- `GET /v1/users/search?keyword=&limit=` — paginated user search.
- `GET /v2/users/<id>/groups/roles` — user group memberships and roles.
- `GET /v1/users/<id>/friends` — user friend list.
- `GET /v1/users/<id>/friends/count` — `{"count": N}`.
- `GET /v1/users/<id>/followers/count` — `{"count": N}`.
- `GET /v1/users/<id>/followings/count` — `{"count": N}`.
- `GET /v1/users/<id>/currency` — `{"robux": N}`.

### Games & Omni (9)
- `GET /v1/games?universeIds=` — universe metadata backed by `roblox_trending`.
- `GET /v1/games/votes?universeIds=` — upvote/downvote counts backed by `roblox_trending`.
- `GET /v1/games/multiget-place-details?placeIds=` — place details array backed by `roblox_trending`.
- `GET /v1/games/<id>/servers/Public` — public game servers backed by `hw_roblox_api_compat_set_rooms_provider()` and `roblox_health` live player metrics.
- `GET /v1/games/<id>/game-passes` — experience game passes.
- `GET /v1/games/<id>/badges` — experience badges.
- `GET /v1/games/recommendations/game/<id>?maxRows=` — recommended experiences from `roblox_trending`.
- `GET|POST /v1/omni-recommendations` — Home carousel sorts and `contentMetadata.Game` map from `roblox_trending`.
- `GET /v1/universes/<id>/places` — places belonging to a universe.

### Avatar (4)
- `GET /v1/avatar` — authenticated user's avatar scales, R6/R15 type, body colors, and worn assets.
- `GET /v1/avatar/avatar-rules` — avatar scale bounds, wearable asset types, and brick color palettes.
- `GET /v1/users/<id>/avatar` — target user's avatar configuration.
- `GET /v1/users/<id>/currently-wearing` — `{"assetIds": [...]}`.

### Catalog & Groups (4)
- `GET|POST /v1/catalog/items/details` — batch catalog item details.
- `GET /v1/search/items?keyword=&limit=` — catalog item search.
- `GET /v1/groups/<id>` — group details.
- `GET /v1/groups/search?keyword=&limit=` — group search.

### Presence, Thumbnails, Badges, Events, Trades, Chat, Notifications, Auth (10)
- `GET|POST /v1/presence/users` — online presence records for requested `userIds`.
- `GET|POST /v1/thumbnails/batch` — batch thumbnail resolution using `roblox_trending` URLs with `/roblox/thumbnails/...` fallback.
- `GET /v1/badges/<id>` — badge details and awarding universe.
- `GET /v1/virtual-events/universes/<id>` — active virtual events for a universe.
- `GET /v1/trades` (and `/v1/trades/<status>`) — paginated trades list.
- `GET /v1/chat/conversations` — paginated chat conversations list.
- `GET /v1/notifications/unread-count` — `{"unreadNotifications": 0, "statusMessage": "Success"}`.
- `POST /v2/login` — authenticates or creates a live user session.
- `POST /v2/signup` — registers a new live user and returns `userId` and `starterPlaceId`.
- `POST /v2/logout` — clears active live session.

## C Integration Hooks (`src/apps/roblox_api_compat.h`)

- `hw_roblox_api_compat_set_rooms_provider(fn, ud)` — attaches a live `rcc_rooms` room query callback for `/v1/games/<id>/servers/Public`.
- `hw_roblox_api_compat_set_session_lookup(fn)` — overrides the default `hw_roblox_account_session_lookup()` callback for `/v1/users/authenticated`.
