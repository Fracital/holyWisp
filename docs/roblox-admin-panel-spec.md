# Roblox CS / Moderation Admin Panel Specification

`roblox_admin` (`use roblox_admin;`) is a first-party holyWisp C11 app module paired with an Astro/TypeScript workbench (`/admin`) modeled after classic **Roblox Customer Service (CS) & Moderation Panel** workflows.

## 1. Authentic Roblox CS / Moderation Panel References & Conventions

The layout, terminology, and moderation workflows in this module follow established Roblox Customer Service (`cs.roblox.com`) and internal moderation tool conventions documented across community archives, moderation documentation, and platform security analyses:

1. **Classic CS Workbench Layout** (two-column operational console):
   - **Top CS Command Bar**: Dark-slate operational header displaying the CS badge, authenticated operator identity, auth method (`session` or `token`), quick User ID / Username jump input, and live site kill-switch status indicators.
   - **Left CS Navigation Sidebar**: Fixed vertical tab rail switching between the six operational queues with live badge counters:
     1. **User Lookup & Moderation** (`Users`)
     2. **Asset / Catalog Moderation Queue** (`Asset Queue`)
     3. **Live Game Servers (`rcc_rooms`) Inspector** (`Game Servers`)
     4. **Economy / Robux Grant & Rollback** (`Economy`)
     5. **Site-Wide Banner & Kill-Switches** (`Site & Flags`)
     6. **Immutable Admin Audit Log** (`Audit Log`)
2. **Roblox Moderation Penalty Escalation Ladder**:
   - Reference: Roblox Moderation & Ban System documentation (`roblox.fandom.com/wiki/Moderation`, Roblox Support "Appealing Account Moderation").
   - Standard account states and penalties:
     - `warn` — **Warning**: Account flagged as warned; user must acknowledge terms to reactivate.
     - `ban_1d` — **Ban for 1 Day** (`86,400 s`).
     - `ban_3d` — **Ban for 3 Days** (`259,200 s`).
     - `ban_7d` — **Ban for 7 Days** (`604,800 s`).
     - `ban_14d` — **Ban for 14 Days** (`1,209,600 s`).
     - `poison` — **Account Deleted / Poison Ban**: Permanent account termination combined with hardware/IP/alt-account association flagging (`poisoned = true`), matching Roblox's colloquial "poison ban" terminology for severe platform-evasion exclusions.
     - `unban` — **Lift Moderation / Reactivate**: Restores account to `active`, clears active ban expiry and poison flag, and preserves full historical audit trail.
     - `mod_note` — **Internal Moderator Note**: Attaches a timestamped CS note to the user's dossier without altering ban state, used by agents during ticket reviews and appeals.
3. **Standardized Moderator Note Templates**:
   - Harassment / Abusive Behavior
   - Exploiting / Unauthorized Third-Party Software
   - Scamming / Compromised Account Activity
   - Inappropriate Asset / Content Violation
   - Chargeback / Payment Fraud (Poison Eligible)
   - Appeal Reviewed — Moderation Lifted
4. **Asset / Catalog Moderation Queue**:
   - Reference: Roblox Creator Hub — Moderation & Content Review (`create.roblox.com/docs/production/publishing/content-moderation`).
   - Pending or user-flagged catalog assets, decals, audio, meshes, and places are triaged with **Approve**, **Reject**, or **Delete** plus a moderator note recorded against the asset.
5. **Live Game Server (`rcc_rooms`) Controls**:
   - Mirrors Roblox Experience Server Management & RCC job administration: inspect active room instances, place ID, region, player list, **Kick Player** from a room, or **Shutdown Room** for emergency incident response.
6. **Economy / Robux Grants & Rollbacks**:
   - Customer Service Robux restorations and fraudulent-transaction rollbacks require a **mandatory reason** and strict integer bounds (`[-10,000,000, +10,000,000]`, non-zero), preventing accidental overflow or negative balances.
7. **Site-Wide Alert Banner & Feature Kill-Switches**:
   - Classic Roblox orange/blue/red site-wide maintenance/incident alert banner (`none`, `info`, `warning`, `critical`) plus independent operational circuit breakers (`signups_enabled`, `uploads_enabled`, `market_enabled`, `play_enabled`).
8. **Immutable Audit Log**:
   - Every administrative mutation appends an entry `{seq, ts, actor, action, target, reason, ip, detail}` to an in-memory ring buffer (1,024 entries) and optionally an append-only JSONL file (`O_WRONLY | O_CREAT | O_APPEND`, mode `0600`).
   - Audit entries are **never editable or deletable**; `PUT`, `PATCH`, and `DELETE` on `/roblox/admin/audit*` return `405 Method Not Allowed`.

---

## 2. Security Architecture

### 2.1 Strict RBAC (`401` / `403`)
Every `/roblox/admin/*` route (except the public read-only `GET /roblox/admin/site-status`) enforces strict authentication and admin authorization:
- **Session RBAC**: Resolves `hw_roblox_account_session` via `hw_roblox_account_session_lookup()`.
  - If authenticated and `is_admin != 0`: authorized as `session:<username>` (actor = `username`).
  - If authenticated and `is_admin == 0`: rejected with **`403 Forbidden`**.
- **Admin Token Auth**: Accepts `X-Admin-Token: <secret>` or `Authorization: Bearer <secret>` matched against the configured token (`admin_token=<secret>` in `use roblox_admin <arg>;` or `HOLYWISP_ROBLOX_ADMIN_TOKEN`).
  - Token comparison uses `hw_roblox_admin_const_time_eq()`, a constant-time byte-by-byte comparator that does not short-circuit on mismatch and folds length differences without timing leaks.
- **Unauthenticated / Invalid Token**: Rejected with **`401 Unauthorized`**.

### 2.2 CSRF / Same-Origin Enforcement
Every state-mutating request (`POST`, `PUT`, `PATCH`, `DELETE`) is checked before any handler runs:
1. If `Sec-Fetch-Site` is `cross-site`, reject with **`403 Forbidden`**.
2. If `Origin` is present, it must pass `hw_rcc_same_origin(origin, req->host)`; otherwise reject with **`403 Forbidden`**.
3. If `Origin` is absent and `Referer` is present, its scheme+host[:port] must pass `hw_rcc_same_origin(referer, req->host)`; otherwise reject with **`403 Forbidden`**.
4. Cookie-authenticated mutations (when not using `X-Admin-Token` / `Authorization: Bearer`) must include a verified same-origin `Origin` header **or** `X-Requested-With: XMLHttpRequest` (or matching `X-CSRF-Token`); otherwise reject with **`403 Forbidden`**.

### 2.3 Response Hardening & Zero XSS
- All API responses set `Content-Type: application/json; charset=utf-8`, `X-Content-Type-Options: nosniff`, and `Cache-Control: no-store`.
- All strings rendered in `tools/roblox-astro/src/pages/admin.astro` and `tools/roblox-astro/src/lib/admin.ts` are HTML-escaped via `escapeHtml()` or assigned via `textContent`.

---

## 3. HTTP API Reference

Mount prefix: `/roblox/admin`

| Method | Path | Auth | Description |
| :--- | :--- | :--- | :--- |
| `GET` | `/roblox/admin/site-status` | Public | Current site-wide banner and kill-switch flags |
| `GET` | `/roblox/admin/me` | Admin | Operator identity, auth method, and CSRF token |
| `GET` | `/roblox/admin/overview` | Admin | Dashboard counters (users, bans, pending assets, rooms, audit) |
| `GET` | `/roblox/admin/users?q=&limit=` | Admin | Search users by username, display name, or numeric ID |
| `GET` | `/roblox/admin/users/:id` | Admin | Full user dossier, moderation history, and mod notes |
| `POST` | `/roblox/admin/users/:id/moderate` | Admin + CSRF | Apply `warn`, `ban_1d`, `ban_3d`, `ban_7d`, `ban_14d`, `poison`, `unban`, or `mod_note` |
| `GET` | `/roblox/admin/assets?status=` | Admin | List asset/catalog moderation queue (`pending`, `flagged`, `approved`, `rejected`, `deleted`, `all`) |
| `POST` | `/roblox/admin/assets/:id/review` | Admin + CSRF | Review asset with `approve`, `reject`, or `delete` + note |
| `GET` | `/roblox/admin/rooms` | Admin | Inspect active `rcc_rooms` game servers and connected players |
| `POST` | `/roblox/admin/rooms/:id/kick` | Admin + CSRF | Kick a player (`userId`) from a room with mandatory `reason` |
| `POST` | `/roblox/admin/rooms/:id/shutdown` | Admin + CSRF | Shut down an active room with mandatory `reason` |
| `POST` | `/roblox/admin/economy/adjust` | Admin + CSRF | Grant, deduct, or rollback Robux (`delta` in `[-10000000, 10000000]`, non-zero, mandatory `reason`) |
| `GET` | `/roblox/admin/economy/ledger?userId=&limit=` | Admin | View recent economy grant/rollback ledger entries |
| `GET` | `/roblox/admin/site` | Admin | Read current site banner and kill-switches |
| `POST` | `/roblox/admin/site/banner` | Admin + CSRF | Update site-wide banner (`text`, `level`, `reason`) |
| `POST` | `/roblox/admin/site/flags` | Admin + CSRF | Toggle `signups_enabled`, `uploads_enabled`, `market_enabled`, `play_enabled` with `reason` |
| `GET` | `/roblox/admin/audit?limit=&action=&actor=` | Admin | Read immutable append-only audit log (newest first) |
| `PUT/PATCH/DELETE` | `/roblox/admin/audit*` | Admin | Always returns `405 Method Not Allowed` (immutable) |
