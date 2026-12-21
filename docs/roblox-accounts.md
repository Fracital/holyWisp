# roblox_accounts

First-party holyWisp app module (`use roblox_accounts;`) for Roblox account sessions behind the estrogen PoW gate.

Files:
- `include/holywisp/roblox_session.h`: shared cross-module session struct (`hw_roblox_account_session`) and lookup API (`hw_roblox_accounts_lookup_session`, `hw_roblox_account_session_lookup`).
- `src/apps/roblox_accounts.h`: module entry (`hw_app_roblox_accounts_v1`), `hw_roblox_profile`, and test fetcher hook.
- `src/apps/roblox_accounts.c`: HTTP handlers, Postgres migrations and queries, rate limits and lockout, audit logger, and runtime `hw_sys_dlopen(libcurl)` Roblox profile fetcher.

## Routes and Cookie Contract

All account, social, avatar, group, chat, and message routes mount under `/roblox/account`, `/roblox/social`, `/roblox/avatar`, `/roblox/groups`, `/roblox/chat`, and `/roblox/messages` (`src/apps/roblox_accounts.c:4596`):

| Method | Path | Behavior |
|---|---|---|
| `POST` | `/roblox/account/signup` | Create local account (salted HMAC-SHA256, min 8-char credential), open session, return `201` JSON + `Set-Cookie` |
| `POST` | `/roblox/account/session` (alias `/roblox/account/login`) | Authenticate credential (local or operator `.ROBLOSECURITY`-backed), persist session in Postgres, return `200` JSON + `Set-Cookie` |
| `GET` | `/roblox/account/session` (alias `/roblox/account/me`) | Validate `hw_roblox_sid` (or `Authorization: Bearer <token>`) and UA binding, return `200` JSON or `401 {"error":"not signed in"}` |
| `PATCH` | `/roblox/account/me` | Authenticated update of `displayName`, `bio`, and `theme` (`light` or `dark`) |
| `POST` | `/roblox/account/password` | Authenticated password rotation (constant-time current credential check, new salt and hash) |
| `GET` | `/roblox/account/users/<account_id>` | Public user profile JSON (`id`, `name`, `displayName`, `description`, `bio`, `thumbnail`, `createdAt`, `isBanned`) |
| `POST` | `/roblox/account/users/batch` | Batch public profile fetch (`{"userIds":[...]}` -> `{"data":[...]}`) |
| `GET` | `/roblox/account/sessions` | List caller's active non-revoked sessions |
| `DELETE` | `/roblox/account/sessions/<session_id>` | Revoke a caller-owned session by ID (`204`) |
| `POST` | `/roblox/account/refresh` | Re-validate profile (local or upstream `.ROBLOSECURITY`), atomically rotate `token_hash` in Postgres, return `200` JSON + new `Set-Cookie` |
| `POST` | `/roblox/account/logout` | Set `revoked_at` in Postgres, clear cookie (`Max-Age=0`), return `204` |
| `GET` | `/roblox/social/friends` (`?online=true`) & `/roblox/social/friends/online` | List accepted friends with live presence (`userPresenceType`, `placeId`, `roomId`, `lastLocation`) |
| `GET` | `/roblox/social/friends/count` | Accepted friend count (`{"count":N}`) |
| `GET` | `/roblox/social/friends/requests` | Pending inbound friend requests (`{"data":[...]}`) |
| `POST` | `/roblox/social/friends/request` | Send friend request (`{"targetUserId":N}`); auto-accepts mutual pending requests |
| `POST` | `/roblox/social/friends/<id>/accept` & `/decline` | Accept or decline a pending inbound friend request |
| `DELETE` | `/roblox/social/friends/<id>` | Remove friendship (`204`) |
| `POST` / `DELETE` / `GET` | `/roblox/social/follow/<id>` | Follow, unfollow, or fetch `followersCount`/`followingCount` |
| `GET` | `/roblox/social/followers/<id>` & `/roblox/social/following/<id>` | List followers or following users (`{"data":[...]}`) |
| `POST` | `/roblox/social/presence/heartbeat` | Upsert caller presence (`offline`, `online`, `in_game`, `in_studio`, `placeId`, `roomId`, `lastLocation`) |
| `POST` | `/roblox/social/presence/users` | Batch presence lookup (`{"userIds":[...]}` -> `{"userPresences":[...]}` matching `presence.roblox.com/v1/presence/users`) |
| `GET` | `/roblox/social/notifications` & `POST /roblox/social/notifications/<id>/read` | List persistent notifications and mark one notification as read |
| `GET` | `/roblox/social/notifications/unread-count` | Unread notifications + pending inbound friend request count (`{"unreadNotifications":N,"statusMessage":"Success"}`) |
| `GET` | `/roblox/social/messages/unread-count` & `/roblox/messages/unread/count` | Unread non-archived private message count (`{"count":N}`) |
| `GET` | `/roblox/avatar/rules` | Avatar rules (`playerAvatarTypes`, `scales`, `wearableAssetTypes`, `bodyColorsPalette`, `maxOutfits`) matching `avatar.roblox.com/v1/avatar-rules` |
| `GET` / `PUT` / `PATCH` | `/roblox/avatar/me` & `GET /roblox/avatar/users/<id>` | Read or update equipped items (ownership-checked against `roblox_market_ownership` -> `403` if unowned), `bodyColors`, `rigType` (`R6`/`R15`), and `scales` |
| `GET` / `POST` | `/roblox/avatar/outfits`, `POST /roblox/avatar/outfits/<id>/wear`, `DELETE /roblox/avatar/outfits/<id>` | List, snapshot, wear, and delete saved outfits (max 50 per account) |
| `GET` / `POST` | `/roblox/groups` (`?q=`) & `GET /roblox/groups/<id>` | Browse/search, create (with Member/Admin/Owner roles), and inspect groups matching `groups.roblox.com/v1/*` |
| `POST` | `/roblox/groups/<id>/join` & `/leave`, `GET /roblox/groups/<id>/roles` | Join/leave public groups and list group roles |
| `GET` / `PATCH` | `/roblox/groups/<id>/members` | List group members with roles; change member role (owner or rank >= 200) |
| `GET` / `POST` / `DELETE` | `/roblox/groups/<id>/wall`, `/roblox/groups/<id>/wall/<postId>`, `PATCH /roblox/groups/<id>/shout` | Read/post/delete group wall posts (author, owner, or rank >= 200) and update shout |
| `GET` / `POST` / `WS` | `/roblox/chat/conversations`, `/roblox/chat/conversations/<id>/messages`, `WS /roblox/chat/ws` | Platform Chat conversations, messages, and live WebSocket push broadcast (`ra_on_ws`, auth via `?token=<sid>` or Bearer) |
| `GET` / `POST` | `/roblox/messages` (`?tab=inbox\|sent\|archive`), `POST /roblox/messages/<id>/read` & `/archive` | Private messages inbox/sent/archive, compose, mark read, and archive matching `privatemessages.roblox.com/v1/*` |

Every response carries `Cache-Control: no-store` (`src/apps/roblox_accounts.c:1558`).

### Session Cookie

- Name: `hw_roblox_sid` (`include/holywisp/roblox_session.h:26`)
- Value: 64 lowercase hex characters (32 bytes from `hw_sys_random`)
- Attributes: `Path=/; Max-Age=3600; HttpOnly; SameSite=Lax; Secure` (`src/apps/roblox_accounts.c:907-909`)
- Database representation: `roblox_sessions.token_hash` stores lowercase SHA-256 hex of the cookie value; the raw token is never persisted.

### Response JSON Shape (`200 OK`)

```json
{
  "userId": "123456",
  "username": "example_user",
  "displayName": "Example User",
  "thumbnail": "https://tr.rbxcdn.com/...",
  "sessionId": "0123456789abcdef0123456789abcdef",
  "accountId": 1,
  "expiresAt": 1797747600,
  "lastRefreshedAt": 1797744000
}
```

## Estrogen Gate Mechanism

`src/apps/estrogen_gate.c:164-178` defines `is_exempt_path()`, which exempts `/.well-known/`, `/health`, `/favicon.ico`, `/favicon.svg`, `/icon.svg`, `/robots.txt`, `/ads.txt`, `/sw.js`, `/_/v`, `/api/`, `/pipe/`, `/wisp/`, `/assets/`, `/vendor/`, `/libs/`, and `/_astro/`.

`/roblox/account/` is absent from that exempt list (`exempt = false`, with no edit to `estrogen_gate.c`). When `use estrogen_gate;` is registered before `use roblox_accounts;` in the vhost block, `hw_app_registry_dispatch_http` (`src/server/app_registry.c:251-257`) runs `estrogen_gate` first on every `/roblox/account/*` request (login, profile reads, refresh, and logout). `estrogen_gate`'s `on_http` returns non-zero (`403` PoW challenge with `window.__EG_CHAL`) for any request without a valid `__estrogen_fw` clearance cookie, and returns `0` (pass-through) once the client verifies via `POST /__estrogen_fw/verify`.

`roblox_accounts` does not duplicate `__estrogen_fw` HMAC verification. Regardless of gate state, `GET /roblox/account/session` and `POST /roblox/account/refresh` always return `401 {"error":"not signed in"}` when `hw_roblox_sid` is missing, expired, revoked, or UA-mismatched (`src/apps/roblox_accounts.c:1165-1208,1252-1305`).

## Secret Boundary and Upstream Hosts

- `.ROBLOSECURITY` is read server-side from the operator file configured by `ROBLOX_COOKIE_PATH` or `use roblox_accounts cookie_path=<path>;` (default `/home/dev/src/roblox/.roblosecurity`, `src/apps/roblox_accounts.h:25`, `src/apps/roblox_accounts.c:576-647`).
- `ra_read_cookie_file` opens with `O_RDONLY | O_CLOEXEC | O_NOFOLLOW` and requires `S_ISREG`.
- `req_contains_roblosecurity` (`src/apps/roblox_accounts.c:254-268`) rejects any browser request with `roblosecurity` in its body, query, or headers with `400` and logs a `denied` audit row.
- Outbound Roblox calls (`src/apps/roblox_accounts.c:836-899`) load `libcurl` via `hw_sys_dlopen`/`hw_sys_dlsym`/`hw_sys_dlclose` (`include/holywisp/sys.h:241-243`) and target fixed hosts only, with `CURLOPT_FOLLOWLOCATION = 0`, `CURLOPT_SSL_VERIFYPEER = 1`, and `CURLOPT_SSL_VERIFYHOST = 2`:
  - `users.roblox.com` (`/v1/users/authenticated`): carries operator `.ROBLOSECURITY` cookie (`roblox_accounts`).
  - `thumbnails.roblox.com` (`/v1/users/avatar-headshot`): avatar headshot URL fetch, no cookie (`roblox_accounts`). Game icon thumbnails on `thumbnails.rbxcdn.com` stay separate and belong to `roblox_web`.
- All secret buffers (`.ROBLOSECURITY`, login credentials, raw tokens, HMAC pepper) are wiped via `ra_secure_zero` (`src/apps/roblox_accounts.c:96-100`).
- `SIGHUP` triggers `ra_on_reload` (`src/apps/roblox_accounts.c:1593-1610`) to reload the operator cookie file under `cookie_mu`.

## Request Flow

1. Client hits `/roblox/account/session`.
2. `estrogen_gate` (first in vhost registry) checks `__estrogen_fw`. If absent or invalid, it returns `403` with `window.__EG_CHAL`.
3. Client solves PoW and calls `POST /__estrogen_fw/verify`, which sets `__estrogen_fw`.
4. Client sends `POST /roblox/account/session` with `{"account":"default","credential":"<operator_cred>"}` (or `Authorization: Bearer <operator_cred>`).
5. `ra_on_http` rejects any `.ROBLOSECURITY` in the request (`400`) and rejects bodies over 4096 bytes (`413`).
6. `handle_login` checks IP burst limit and IP/account lockout (`429` + `Retry-After`).
7. `handle_login` queries `roblox_accounts` by `account_name`, computes `HMAC-SHA256(cred_pepper, salt ":" credential)`, and compares against `cred_hash` with `hw_ct_equal` (`src/apps/roblox_accounts.c:1052-1058`). Missing accounts still execute the HMAC and `hw_ct_equal` against dummy data to avoid timing leaks.
8. On match, `handle_login` loads the operator `.ROBLOSECURITY`, fetches `users.roblox.com` and `thumbnails.roblox.com`, generates a 32-byte random token, inserts `SHA-256(token)` into `roblox_sessions`, clears lockout counters, sets `hw_roblox_sid`, writes a `login` audit record, and returns `200`.
9. `GET /roblox/account/session` looks up `token_hash` where `revoked_at IS NULL AND expires_at > now`, verifies `ua_hash` with `hw_ct_equal`, and rejects mismatched `X-Account-Id` or `?accountId=` with `403`.
10. `POST /roblox/account/refresh` re-fetches profile data from Roblox and runs an atomic `UPDATE ... WHERE session_id = $8 AND account_id = $9 AND token_hash = $10 AND revoked_at IS NULL RETURNING session_id` (`src/apps/roblox_accounts.c:1346-1367`) to rotate `hw_roblox_sid`. A replayed old token matches 0 rows and returns `401`.
11. `POST /roblox/account/logout` sets `revoked_at = now`, clears `hw_roblox_sid`, writes a `logout` audit record, and returns `204`.

## Postgres Storage and Migrations

`roblox_accounts` uses the shared `host->pg` pool (`include/holywisp/app.h:76-80`, `src/server/app_pools.c:498-505`) with parameterized queries (`exec_params` / `exec_params_conn`). `ra_db_migrate` (`src/apps/roblox_accounts.c:414-580`) runs inside a transaction (`BEGIN` / `COMMIT` / `ROLLBACK`) at startup and records versions `1..3` in `roblox_accounts_schema_migrations`:
- v1: `roblox_accounts_schema_migrations`, `roblox_accounts_meta`, `roblox_accounts`, `roblox_sessions`, `roblox_audit_log`.
- v2: `ALTER TABLE roblox_accounts ADD COLUMN IF NOT EXISTS` for `display_name`, `bio`, `avatar_url`, `theme`, `is_local`.
- v3: `roblox_friendships`, `roblox_follows`, `roblox_presence` with indexes on `(addressee_id, status)`, `(followee_id)`, and `(updated_at DESC)`.
- v4: `roblox_avatars`, `roblox_avatar_outfits`, `roblox_groups`, `roblox_group_roles`, `roblox_group_members`, `roblox_group_wall`, `roblox_chat_conversations`, `roblox_chat_participants`, `roblox_chat_messages`, and `roblox_private_messages`.
- v5: `roblox_notifications` with index on `(account_id, is_read, created_at DESC)`.

```sql
CREATE TABLE IF NOT EXISTS roblox_accounts_schema_migrations (
  version INTEGER PRIMARY KEY,
  applied_at BIGINT NOT NULL
);

CREATE TABLE IF NOT EXISTS roblox_accounts_meta (
  key TEXT PRIMARY KEY,
  val TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS roblox_accounts (
  account_id BIGSERIAL PRIMARY KEY,
  account_name TEXT NOT NULL UNIQUE,
  cred_salt TEXT NOT NULL,
  cred_hash TEXT NOT NULL,
  cookie_path TEXT,
  is_admin BOOLEAN NOT NULL DEFAULT FALSE,
  enabled BOOLEAN NOT NULL DEFAULT TRUE,
  created_at BIGINT NOT NULL,
  updated_at BIGINT NOT NULL
);

CREATE TABLE IF NOT EXISTS roblox_sessions (
  session_id TEXT PRIMARY KEY,
  account_id BIGINT NOT NULL REFERENCES roblox_accounts(account_id) ON DELETE CASCADE,
  username TEXT NOT NULL,
  display_name TEXT NOT NULL,
  avatar_url TEXT NOT NULL,
  roblox_user_id BIGINT NOT NULL,
  token_hash TEXT NOT NULL UNIQUE,
  is_admin BOOLEAN NOT NULL DEFAULT FALSE,
  ua_hash TEXT NOT NULL,
  client_ip TEXT NOT NULL,
  created_at BIGINT NOT NULL,
  last_refreshed_at BIGINT NOT NULL,
  expires_at BIGINT NOT NULL,
  revoked_at BIGINT
);

CREATE INDEX IF NOT EXISTS idx_roblox_sessions_account ON roblox_sessions(account_id);
CREATE INDEX IF NOT EXISTS idx_roblox_sessions_expires ON roblox_sessions(expires_at);

CREATE TABLE IF NOT EXISTS roblox_audit_log (
  id BIGSERIAL PRIMARY KEY,
  ts BIGINT NOT NULL,
  action TEXT NOT NULL,
  outcome TEXT NOT NULL,
  account_id BIGINT,
  session_id TEXT,
  client_ip TEXT NOT NULL,
  detail TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_roblox_audit_log_ts ON roblox_audit_log(ts DESC);
```

Sessions survive server restarts because all session rows live in `roblox_sessions`. Each row binds strictly to one `account_id`, one unique `token_hash`, and one `ua_hash`.

## Cross-Module Session Lookup API

Declared in `include/holywisp/roblox_session.h:50-55` and implemented in `src/apps/roblox_accounts.c:1627-1684`:

```c
int hw_roblox_accounts_lookup_session(const hw_app_http_req *req, hw_app_pg_pool *pg,
                                      hw_roblox_account_session *out, char *err, size_t err_cap);
hw_roblox_session_lookup_fn hw_roblox_account_session_lookup(void);
```

Consumers call `hw_roblox_account_session_lookup()(req, host->pg, &s, err, sizeof(err))`.
Return values:
- `1`: active session found; all fields of `hw_roblox_account_session` (`account_id`, `username`, `display_name`, `thumbnail`, `session_id`, `created_at`, `expires_at`, `is_admin`) are populated into caller-owned `out` (fixed char arrays, no dangling pointers).
- `0`: missing cookie/Bearer token, expired or revoked session, or `User-Agent` hash mismatch (empty `User-Agent` is hashed as `""` and compared in constant time via `hw_ct_equal`).
- `-1`: Postgres pool missing or query error; `err` describes the failure.

## Rate Limits, Lockout, and Audit Log

- Burst limit: 20 requests per 60 seconds per client IP on login and refresh (`RA_RL_MAX_BURST`, `src/apps/roblox_accounts.c:673-693`).
- Lockout: 5 failed logins within 60 seconds per IP or per `account_name` triggers a 300-second lockout, doubled per strike up to 3600 seconds (`src/apps/roblox_accounts.c:716-742`). A valid login clears failure counts and strikes (`src/apps/roblox_accounts.c:744-756`).
- Audit log: `ra_audit` (`src/apps/roblox_accounts.c:372-409`) emits every `login`, `refresh`, `logout`, and `denied` event to both `HW_INFO`/`HW_WARN` (tag `roblox_accounts`) and `roblox_audit_log` with `client_ip`, `account_id`, `session_id`, and a reason code. No credential, cookie, or token value is ever logged.

## Failure Modes

| Condition | Status | Response / Behavior |
|---|---|---|
| Missing `host->pg` | init fails | Module refuses to start |
| Browser supplies `.ROBLOSECURITY` anywhere in request | `400` | `{"error":"browser supplied credential forbidden"}` + `denied` audit |
| Request body > 4096 bytes | `413` | `{"error":"request body too large"}` + `denied` audit |
| Missing/expired/invalid `__estrogen_fw` cookie | `403` | Challenge HTML from `estrogen_gate` (first in vhost registry) |
| Burst limit or failed-login lockout active | `429` | `{"error":"rate_limited"|"locked_out","retryAfter":N}` + `Retry-After` + `denied` audit |
| Unknown account, disabled account, or wrong credential | `401` | `{"error":"invalid credentials"}` + `denied` audit (constant-time path) |
| Missing/expired/revoked/UA-mismatched `hw_roblox_sid` | `401` | `{"error":"not signed in"}` + `denied` audit |
| Cross-account `X-Account-Id` or `?accountId=` mismatch | `403` | `{"error":"forbidden"}` + `denied` audit |
| Replayed token on `/roblox/account/refresh` | `401` | `{"error":"session already rotated or revoked"}` + `denied` audit |
| Operator `.ROBLOSECURITY` file missing/unreadable | `503` | `{"error":"operator credential unavailable"}` + `error` audit |
| `users.roblox.com` rejects cookie or times out | `502` | `{"error":"upstream roblox authentication failed"}` + `error` audit |
| Postgres unavailable | `503` | `{"error":"storage unavailable"}` + `error` audit |

## Integrator Wire-Up Snippets

1. `CMakeLists.txt` (in `add_library(holywisp-server STATIC ...)`, after `src/apps/powermouse.c` at line 204):

```cmake
  src/apps/roblox_accounts.c
```

2. `include/holywisp/app.h` (under `// Built-in compiled-in app modules.`, after line 240):

```c
const hw_app_module *hw_app_roblox_accounts_v1(void);
```

3. `src/server/nginx_conf.c` (in the `use` dispatch chain, after line 2990):

```c
} else if (strcmp(u->name, "roblox_accounts") == 0) {
	mod = hw_app_roblox_accounts_v1();
```

4. Vhost configuration (`use estrogen_gate;` MUST appear before `use roblox_accounts;`):

```nginx
server {
    listen 443 ssl;
    server_name roblox.int.eli.gift;

    use estrogen_gate;
    use roblox_accounts cookie_path=/home/dev/src/roblox/.roblosecurity;
}
```

Environment variables:
- `ROBLOX_ACCOUNTS_CREDENTIAL` (optional): bootstrap credential upserted as salted HMAC-SHA256 for account `default` on startup.
- `ROBLOX_ACCOUNTS_PEPPER` (optional): explicit credential HMAC pepper (falls back to `ESTROGEN_FIREWALL_SECRET` if set, otherwise persisted in `roblox_accounts_meta`).
- `ROBLOX_COOKIE_PATH` (optional): overrides default `/home/dev/src/roblox/.roblosecurity`.
- `ROBLOX_ACCOUNTS_SESSION_TTL` (optional): session TTL in seconds (default `3600`, clamped to `60..604800`).
