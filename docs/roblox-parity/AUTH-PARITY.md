# Roblox Auth, Login, Signup & Guest Session Parity (`roblox.in.net`)

## Scope & Hard Security Boundaries

- **Zero real Roblox credentials**: This site (`https://roblox.in.net`) stores and authenticates **only its own local accounts** in Postgres (`roblox_accounts` / `roblox_sessions`). It never captures, logs, proxies, or stores any `roblox.com` username/password or `.ROBLOSECURITY` from a user.
- **Canonical session cookie**: Per swarm collision decision (`#572`, `#574`, `#579`), `hw_roblox_sid` (`include/holywisp/roblox_session.h`) remains the single canonical `HttpOnly; SameSite=Lax; Secure` session cookie shared across `roblox_accounts`, `roblox_catalog`, `roblox_market`, `roblox_creator`, and `rcc_rooms`. No shadow `roblox_auth.c` or split `RBXAuthenticationContext` cookie is mounted.
- **Read-only CDP reference capture**: Live DOM geometry, labels, placeholders, IDs, and button order were captured read-only from `https://www.roblox.com/login` and `https://www.roblox.com/CreateAccount` via headless Chrome CDP with zero credential entry and zero challenge interaction.

## 1. Captured Page Parity (`roblox.com` vs `roblox.in.net`)

### Login (`/login` -> `tools/roblox-astro/src/pages/login.astro`)

| Element | Real `roblox.com/login` (CDP capture) | `roblox.in.net/login` | Status |
| --- | --- | --- | --- |
| `<title>` | `Log in to Roblox` | `Log in to Roblox` | PASS |
| Card container | `.section-content.login-section` (`362px` width, `15px` padding, `0px` radius) | `.rbx-login-section` (`max-width: 362px`, `padding: 15px`, `border-radius: 0`) | PASS |
| Heading | `h1.login-header` `"Login to Roblox"` (`32px`, `800`) | `h1.rbx-login-header` `"Login to Roblox"` (`32px`, `800`) | PASS |
| Field 1 | `input#login-username[type=text]`, placeholder `"Username/Email/Phone"`, `autocomplete="username webauthn"`, `38px` height, `8px` radius, `sr-only` label | Exact match (`#login-username`) | PASS |
| Field 2 | `input#login-password[type=password]`, placeholder `"Password"`, `38px` height, `8px` radius, `sr-only` label | Exact match (`#login-password`) | PASS |
| Submit CTA | `button#login-button` `"Log In"` (`36px` height, outlined `8px` radius) | Exact match (`#login-button`) | PASS |
| Recovery link | `"Forgot Password or Username?"` | `"Forgot Password or Username?"` -> `/support` | PASS |
| Alt actions | `button#otp-login-button` `"Email Me a One-Time Code"`, `button#cross-device-login-button` `"Quick Sign-in"` (`36px` height, subtle fill) | Exact match (`#otp-login-button`, `#cross-device-login-button`) | PASS |
| Footer | `"Don't have an account? Sign Up"` | Exact match -> `/signup` | PASS |

### Sign Up (`/signup` -> `tools/roblox-astro/src/pages/signup.astro`)

| Element | Real `roblox.com/CreateAccount` (CDP capture) | `roblox.in.net/signup` | Status |
| --- | --- | --- | --- |
| Heading | `"SIGN UP AND START HAVING FUN!"` | `"SIGN UP AND START HAVING FUN!"` | PASS |
| Birthday | `#MonthDropdown`, `#DayDropdown`, `#YearDropdown` (`Month` / `Day` / `Year`) | Exact IDs, names, order & date validation | PASS |
| Username | `#signup-username`, label `"Username"`, placeholder `"Don't use your real name"` | Exact ID, placeholder, live + server validation | PASS |
| Password | `#signup-password`, label `"Password"`, placeholder `"At least 8 characters"` | Exact ID, placeholder, live + server validation | PASS |
| Gender | `"Gender (optional)"` with `#FemaleButton`, `#MaleButton` | Exact IDs & toggleable `aria-pressed` | PASS |
| Legal copy | `"By clicking Sign Up, you are agreeing to our Terms of Use (including arbitration) and acknowledge our Privacy Policy. If you are under 18..."` | Exact copy linked to `/info/terms` & `/info/privacy` | PASS |
| Guest claim integration | N/A | Auto-detects active guest session via `GET /roblox/account/me` and upgrades via `POST /roblox/account/claim` | PASS |

### Log Out (`/logout` -> `tools/roblox-astro/src/pages/logout.astro`)

- Calls `POST /roblox/account/logout` (revokes session in Postgres and clears `hw_roblox_sid`), then redirects to safe same-origin `ReturnUrl` or `/login`.

## 2. Backend Session, Guest & Validation Contract (`src/apps/roblox_accounts.c`)

### Endpoints

- `POST /roblox/account/guest` — Mints (or returns existing) Guest account (`Guest ####`), sets `hw_roblox_sid` (`HttpOnly; SameSite=Lax; Secure`), returns `200`:
  ```json
  {
    "authenticated": false,
    "isGuest": true,
    "canTransact": false,
    "userId": "1001",
    "accountId": 1001,
    "username": "Guest 4806",
    "displayName": "Guest 4806",
    "thumbnail": "",
    "avatar": { "thumbnailUrl": "", "gender": "classic" },
    "guest": { "id": 1001, "username": "Guest 4806", "gender": "classic" }
  }
  ```
- `POST /roblox/account/claim` — Requires active guest session; validates Roblox username & password rules; upgrades account in-place (`is_guest = FALSE`) and updates active sessions atomically; returns `200` claimed session payload. Subsequent `GET /roblox/account/me` immediately reflects `authenticated: true, isGuest: false`.
- `GET /roblox/account/me` (alias `/roblox/account/session`) — Returns `200` with `authenticated`, `isGuest`, `canTransact`, `userId`, `accountId`, `username`, `displayName`, `thumbnail`, `avatar` (and `guest` for guests; `sessionId`/`expiresAt`/`lastRefreshedAt` for claimed users), or `401` with Roblox error envelope when unauthenticated.
- `POST /roblox/account/login` (alias `/roblox/account/session`) — Accepts `{account|username|cvalue, credential|password}`; constant-time HMAC-SHA256 verification; rate-limit + lockout; returns `200` claimed session or `401` with `"Incorrect username or password. Please try again."`.
- `POST /roblox/account/signup` — Validates Roblox username/password rules; creates local account (`201`) or `409` `"This username is already in use."`.
- `POST /roblox/account/logout` — Revokes session in Postgres, clears `hw_roblox_sid` (`Max-Age=0`), returns `204`.

### Guest Write Gating & Error Envelope

- Guest writes to `PATCH /roblox/account/me` and `POST /roblox/account/password` (as well as catalog/market/creator writes across sibling modules) are gated with `403`:
  ```json
  {
    "error": "claim_required",
    "code": "GUEST_ACCOUNT_UNCLAIMED",
    "message": "Claim your Guest account to perform this action.",
    "errors": [{ "code": 403, "message": "Claim your Guest account to perform this action.", "userFacingMessage": "Claim your Guest account to perform this action." }]
  }
  ```
- All auth error responses include both the legacy top-level `error` string (for existing `ApiError` clients) and the Roblox `errors: [{ code, message, userFacingMessage }]` envelope.

### Username & Password Rules (enforced client-side & server-side)

- **Username**: 3–20 characters (`"Must be 3 to 20 characters long."`), letters/numbers/`_` only (`"Only contains letters, numbers, and _"`), no leading/trailing `_` (`"Cannot start or end with _"`), at most one `_` (`"Can have at most one _"`).
- **Password**: At least 8 characters (`"Must be at least 8 characters."`), cannot equal username (`"Password cannot be the same as your username."`), rejects repeated-character and common weak passwords (`"Please create a more complex password."`).

## 3. Verification

- Unit tests: `tests/test_roblox_auth.c` (`test_roblox_auth`) wired in `CMakeLists.txt` — covers unauthenticated `/me` (`401` + `errors[]`), `POST /roblox/account/guest`, guest `GET /me`, guest write gate (`403 claim_required`), invalid username/password claim rejections, valid `POST /roblox/account/claim`, post-claim `GET /me` refresh, `POST /roblox/account/logout`, and signup/login validation rules.
- Build: `cmake --build build/release -j --target test_roblox_auth holywisp-bin` (`0` warnings under `-Werror`).
- Test suite: `ctest --test-dir build/release -R 'roblox|rcc' --output-on-failure` (`12/12` pass).
