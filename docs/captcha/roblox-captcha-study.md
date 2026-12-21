# Roblox Captcha & Challenge Architecture Study (Design Reference)

> **Scope & Research Ethics:** This is a read-only architectural and protocol design study based on
> public, unauthenticated `GET`/`HEAD` probes (recorded 2026-12-20 via
> `tools/captcha-research/probe_captcha.py`), public static JavaScript bundles served by Roblox's CDN,
> and public security documentation. It contains **no** captcha solver, bypass, or evasion code.
> Its sole purpose is to extract concrete, defensible design requirements for holyWisp's own
> anti-bot challenge system (building on `estrogen`'s firewall envelope/PoW baseline while fixing
> its known weaknesses).

---

## 1. Verified Live Endpoint Probes

All probes used an identifiable User-Agent (`holyWisp-captcha-research/1.0 (read-only design study)`),
polite inter-request delays (`>= 0.3s`), and unauthenticated `GET`/`HEAD` requests only.

| # | Method & Endpoint | Observed HTTP | Key Headers | Observed Response Shape |
|---|---|---|---|---|
| 1 | `GET https://apis.roblox.com/captcha/v1/metadata` | `200 OK` | `content-type: application/json`, `grpc-metadata-content-type: application/grpc`, `x-ratelimit-limit: 10000, 10000;w=60` | 968 B JSON with `funCaptchaPublicKeys` (13 action types), `captchaVersion: ""`, `disableCaptchaVersionExperiment: false` |
| 2 | `GET https://www.roblox.com/captcha` | `404 Not Found` | `set-cookie: rbx-ip2, RBXEventTrackerV2, GuestData`, `roblox-machine-id: <uuid>`, `x-ratelimit-limit: 100, 100;w=60` | 70,993 B HTML error page (no standalone `/captcha` web route; challenges render inline/modal via `Challenge.js`) |
| 3 | `GET https://www.roblox.com/login` | `200 OK` | Same cookies + `roblox-machine-id`, `x-ratelimit-limit: 50, 50;w=60, 67500;w=1`, rich `content-security-policy` | 74,676 B HTML embedding `<meta name="csrf-token">`, `<meta name="hardware-backed-authentication-data">`, `Challenge.js`, `CoreUtilities.js`, `client.px-cloud.net/PXbf8PROpW/main.min.js` |
| 4 | `GET https://www.roblox.com/` | `200 OK` | Same cookies + `roblox-machine-id` | 117,028 B signup/landing HTML (`<head data-machine-id="...">`) |
| 5 | `GET https://apis.roblox.com/turnstile-service/v1/metadata` | `400 Bad Request` | `content-type: application/json; charset=utf-8` | `{"error":"challenge_id is required"}` |
| 6 | `GET https://apis.roblox.com/proof-of-work-service/v1/pow-puzzle` | `404 Not Found` | `content-type: application/json; charset=utf-8` | `{"statusCode":404,"statusText":"Not Found","errors":[{"code":3,"message":"session not found or inactive"}]}` |
| 7 | `GET https://apis.roblox.com/challenge/v1/continue` | `404 Not Found` | `content-type: application/json` | `{"errors":[{"code":0,"message":""}]}` (POST-only endpoint) |
| 8 | `GET https://apis.roblox.com/v2/captcha` | `404 Not Found` | `content-type: application/json` | `{"errors":[{"code":0,"message":""}]}` (POST-only endpoint for CaptchaV2/PX) |
| 9 | `GET https://apis.roblox.com/rostile/v1/verify` | `404 Not Found` | `content-type: application/json` | `{"errors":[{"code":0,"message":""}]}` (POST-only endpoint for Rostile) |
| 10 | `HEAD https://arkoselabs.roblox.com/v2/476068BF-9607-4799-B53D-966BE98E2B81/api.js` | `200 OK` | `server: cloudfront`, `capi-worker-type: cloudfront`, `alt-svc: h3=":443"; ma=86400`, `cache-control: no-store`, `accept-ch` (13 Client Hints) | 261,683 B Arkose enforcement loader JS |

### Exact `GET https://apis.roblox.com/captcha/v1/metadata` Payload

```json
{
  "funCaptchaPublicKeys": {
    "ACTION_TYPE_ASSET_COMMENT": "63E4117F-E727-42B4-6DAA-C8448E9B137F",
    "ACTION_TYPE_CLOTHING_ASSET_UPLOAD": "63E4117F-E727-42B4-6DAA-C8448E9B137F",
    "ACTION_TYPE_FOLLOW_USER": "63E4117F-E727-42B4-6DAA-C8448E9B137F",
    "ACTION_TYPE_GENERIC_CHALLENGE": "CC30DB96-0C88-4DEB-86E5-6601927ACBB4",
    "ACTION_TYPE_GROUP_JOIN": "63E4117F-E727-42B4-6DAA-C8448E9B137F",
    "ACTION_TYPE_GROUP_WALL_POST": "63E4117F-E727-42B4-6DAA-C8448E9B137F",
    "ACTION_TYPE_MARKETPLACE": "63E4117F-E727-42B4-6DAA-C8448E9B137F",
    "ACTION_TYPE_PASSIVE": "EA7F44A3-D0DF-460D-A66F-1775B978E5E1",
    "ACTION_TYPE_SUPPORT_REQUEST": "63E4117F-E727-42B4-6DAA-C8448E9B137F",
    "ACTION_TYPE_WEB_GAMECARD_REDEMPTION": "1B154715-ACB4-2706-19ED-0DC7E3F7D855",
    "ACTION_TYPE_WEB_LOGIN": "476068BF-9607-4799-B53D-966BE98E2B81",
    "ACTION_TYPE_WEB_RESET_PASSWORD": "476068BF-9607-4799-B53D-966BE98E2B81",
    "ACTION_TYPE_WEB_SIGNUP": "A2A14B1D-1AF3-C791-9BBC-EE33CC7A0A6F"
  },
  "captchaVersion": "",
  "disableCaptchaVersionExperiment": false
}
```

**Design observation:** Roblox partitions Arkose public keys by risk surface (login/reset, signup,
gamecard redemption, generic challenge, passive background, and social/marketplace actions) so each
action can have independent difficulty tuning, telemetry, and kill switches.

---

## 2. Roblox Generic Challenge Service & Token Flow

From Roblox's shipped production bundle
`https://js.rbxcdn.com/594475027a591d41f1e35fd64356f67161e5cf39df0648b5aa5c7c5b5d6ae932-Challenge.js`
(913,424 bytes), Roblox decouples *challenge enforcement* from *application endpoints* via a
header-driven **Generic Challenge Service** (`AccountIntegrityChallengeService`, `@912634`):

### 2.1 Challenge Interception Headers (`Challenge.js@757707`)

```js
xM = "rblx-challenge-id",
xF = "rblx-challenge-type",
xU = "rblx-challenge-metadata";
```

1. Client sends a protected request (e.g., `POST auth.roblox.com/v2/login`).
2. Gateway/backend rejects with `403 Forbidden` (or `401`) and attaches:
   - `rblx-challenge-id`: opaque server-issued UUID/session identifier for this challenge attempt.
   - `rblx-challenge-type`: one of the 17 enum values in `ChallengeType` (`@650652`).
   - `rblx-challenge-metadata`: base64-encoded JSON blob carrying challenge-specific parameters
     (e.g., `unifiedCaptchaId`, `dataExchangeBlob`, `actionType`, `puzzleType`).
3. Client renders the matching challenge module (`AccountIntegrityChallengeService.<Type>`).
4. On completion, the client calls **`POST https://apis.roblox.com/challenge/v1/continue`** (`Challenge.js@194862`):
   ```json
   {
     "challengeId": "<rblx-challenge-id>",
     "challengeType": "captcha",
     "challengeMetadata": "{\"unifiedCaptchaId\":\"...\",\"captchaToken\":\"...\",\"actionType\":\"Login\"}"
   }
   ```
   (with `withCredentials: true` and `X-Csrf-Token`).
5. On `200 OK`, the backend marks the challenge ID redeemed (one-shot), and the client retries the
   original protected request attaching the same `rblx-challenge-id`, `rblx-challenge-type`, and
   `rblx-challenge-metadata` headers so the gateway verifies server-side completion.

### 2.2 Complete `ChallengeType` Enum (`Challenge.js@650652`)

Roblox ships **17** challenge types in `Challenge.js` (plus `chef` in `CoreUtilities.js@379000`):

| Category | `rblx-challenge-type` | Backend / Vendor | Purpose |
|---|---|---|---|
| **Visual / Interactive Captcha** | `captcha` | Arkose Labs FunCaptcha (`arkoselabs.roblox.com`) | Interactive MatchKey / 3D rotation / image-grid / audio puzzle |
| **Behavioral Hold-to-Confirm** | `captchav2` | HUMAN / PerimeterX (`POST /v2/captcha`, `px-captcha`) | Invisible sensor + fallback "Press & Hold to Confirm" interstitial |
| **First-Party Behavioral** | `rostile` | Roblox (`POST /rostile/v1/verify`) | Visible click-box with mouse/timing telemetry, or invisible passive check |
| **Third-Party Turnstile** | `turnstile` | Cloudflare (`GET /turnstile-service/v1/metadata`, `challenges.cloudflare.com`) | Passive / minimal-interaction managed widget |
| **Compute / Memory PoW** | `proofofwork` | Roblox (`GET`/`POST /proof-of-work-service/v1/pow-puzzle`) | Client-side computational puzzle |
| **Compute / Memory PoS** | `proofofspace` | Roblox (`POST /proof-of-space/v1/verify`) | Memory-hard proof-of-space puzzle |
| **Cryptographic Attestation** | `privateaccesstoken` | Roblox / Privacy Pass (`POST /private-access-token/v1/getPATToken`) | RFC 9576 Private Access Token (OS/platform attestation) |
| **Device Attestation** | `deviceintegrity` | Roblox mobile/native integrity | Play Integrity / App Attest style check |
| **Rotating JS Challenge** | `chef` | Roblox (`GET /rotating-client-service/v1/prelude/latest`) | Dynamically rotated obfuscated JS thunks + signed output (`CoreUtilities.js@379000`) |
| **Account Step-Up** | `twostepverification`, `securityquestions`, `phoneverification`, `emailverification`, `biometric`, `forceauthenticator`, `forcetwostepverification`, `forcepasswordlesslogin`, `blocksession` | Roblox Account Security | Auth step-up / hard block |

---

## 3. Challenge Mechanics, Wire Shapes & Widget/Network Behavior

### 3.1 `captcha` — Arkose Labs FunCaptcha (`Challenge.js@262290..@268500`)

- **Initialization (`@264668`, `@265544`):**
  - Host: `arkoselabs.roblox.com` (production) or `arkoselabs.<sitetest>.robloxlabs.com`.
  - Loader: `https://arkoselabs.roblox.com/v2/<publicKey>/api.js` (261 KB, served via CloudFront with `cache-control: no-store`, HTTP/3 `alt-svc`, and 13 `Accept-CH` client hints).
  - Config passed to enforcement widget:
    ```js
    e.setConfig({
      selector: "#" + s,
      mode: u ? "lightbox" : "inline",
      styleTheme: u ? "modal" : "Inline",
      noSuppress: o?.fc_nosuppress === "1",
      data: { blob: dataExchangeBlob },
      onCompleted: (e) => { /* e.token -> captchaToken */ }
    });
    ```
  - `dataExchangeBlob` is an encrypted server-generated blob tying the Arkose session to the Roblox
    `unifiedCaptchaId` and server-side risk context.
- **Challenge types served by FunCaptcha:**
  1. **MatchKey / Icon-Grid ("Select the image that matches X" / "Pick the object facing the same direction as the hand")**: composite grids (typically 3x2 = 6 tiles or 3x3 = 9 tiles) or 1x6 rotation strips.
  2. **3D Spatial / Orientation ("Rotate the animal/object to face the direction of the hand")**: discrete rotation steps (typically 6–8 angles) over 3D-rendered meshes with randomized backgrounds/lighting.
  3. **Counting / Dice / Pair-Matching**: visual arithmetic or semantic matching across composite tiles.
  4. **Audio Fallback**: spoken digits/phrases with background noise for accessibility.
- **Widget & Image Network Behavior:**
  - CSP on `arkoselabs.roblox.com/v2/.../api.js` restricts assets to `'self' *.arkoselabs.com *.funcaptcha.com data:`.
  - Challenge images are served dynamically via `/fc/a/` / `/fc/get_image/` (or CDN-backed signed URLs) carrying **cryptographically signed, short-lived expiring query parameters** (`sig`/`expire` or session-bound opaque handles) to prevent hotlinking and static path enumeration.
  - Composite puzzle panels are commonly **300x200 px** (3x2 grid of 100x100 sub-tiles) or **300x300 px** (3x3 grid), with focal/MatchKey reference tiles at **200x200 px**, encoded as JPEG/PNG/WebP.
  - Multi-wave escalation: high-risk sessions require multiple consecutive rounds (e.g., 3–10+ waves); a single wrong wave invalidates the round.
- **Token Lifecycle (`captchaToken` / `fc-token`):**
  - Pipe-delimited session token returned by `onCompleted(e.token)`, submitted alongside `unifiedCaptchaId` and `actionType` to `POST /challenge/v1/continue`.
  - **One-shot** on Roblox's `/challenge/v1/continue`, short-lived (typically 1–3 minutes at Arkose's verify API), and bound to the `unifiedCaptchaId` via `dataExchangeBlob`.

### 3.2 `captchav2` — HUMAN / PerimeterX "Press & Hold" (`Challenge.js@96304`, `@318909..@325968`)

- **Flow:**
  1. Background sensor `https://client.px-cloud.net/PXbf8PROpW/main.min.js` runs on page load.
  2. Client calls `POST https://apis.roblox.com/v2/captcha` with `{ "challenge_id": "<id>" }` (`@96304`).
  3. If the passive sensor passes, the server returns `200 OK` with `{ "redemption_token": "..." }` immediately (zero user friction).
  4. If the passive sensor flags the session, the server returns `403 Forbidden` with a block payload parsed by `parseBlockResponse` (`@96304`):
     ```json
     {
       "appId": "PXbf8PROpW",
       "jsClientSrc": "...",
       "firstPartyEnabled": true,
       "vid": "...",
       "uuid": "...",
       "hostUrl": "...",
       "blockScript": "...",
       "blockedUrl": "..."
     }
     ```
  5. Client renders the `px-captcha` **"Press & Hold to Confirm"** (`Content.HoldToConfirm`) interstitial (`@319959`), which collects pointer-down/hold duration, micro-jitter, and timing telemetry before re-submitting `POST /v2/captcha` to obtain `redemption_token`.

### 3.3 `rostile` — Roblox First-Party Behavioral Challenge (`Challenge.js@104968`, `@475500..@483210`)

- **Modes (`@475539`):** `ROSTILE_PUZZLE_TYPE_VISIBLE` and `ROSTILE_PUZZLE_TYPE_INVISIBLE`.
- **Endpoint:** `POST https://apis.roblox.com/rostile/v1/verify` with `{ "challengeId": "<id>", "solution": { ... } }`.
- **Visible mode payload (`@479705`):**
  ```json
  {
    "buttonClicked": true,
    "click": { "x": 0, "y": 0, "timestamp": 0, "duration": 0 },
    "completionTime": 0,
    "mouseMovements": [/* sampled pointer coordinates + timestamps */],
    "screenSize": { "width": 0, "height": 0 },
    "buttonLocation": { "x": 0, "y": 0, "width": 0, "height": 0 },
    "windowSize": { "width": 0, "height": 0 },
    "isMobile": false
  }
  ```
- **Invisible mode (`@482710`):** Immediately posts an empty `{}` solution (relying on session/cookie/header signals) without displaying a modal.

### 3.4 `turnstile`, `proofofwork`, `proofofspace`, `privateaccesstoken`

- **Turnstile (`@107418`, `@633732`):** Fetches sitekey/config from `GET /turnstile-service/v1/metadata?challenge_id=<id>`, dynamically loads `https://challenges.cloudflare.com/turnstile/v0/api.js?onload=...&render=explicit`, supports `normal` (300x65), `compact` (150x140), `invisible` (0x0), `flexible`, and `interactionOnly` modes.
- **Proof of Work (`@104222`):** `GET /proof-of-work-service/v1/pow-puzzle?sessionID=<id>` fetches puzzle parameters; `POST /proof-of-work-service/v1/pow-puzzle` submits `{ sessionID, solution }`.
- **Proof of Space (`@103800`):** `POST /proof-of-space/v1/verify` submits `{ challengeId, solution }`.
- **Private Access Token (`@194536`):** `POST /private-access-token/v1/getPATToken` submits `{ challengeId }`.

---

## 4. Cloudflare-Style & Grid-Style Challenge Semantics & Known Weaknesses

This section analyzes challenge **semantics** and **structural failure modes** (no solver code)
across the two dominant interactive models plus passive interstitials:

### 4.1 Interaction Models Compared

| Model | Examples | User Task Semantics | Typical Failure Modes |
|---|---|---|---|
| **Click the target among decoys** (dot / pictogram / MatchKey) | FunCaptcha MatchKey, icon-order click, rotated-object pick | Locate 1 (or N ordered) semantic/spatial target(s) among 5–8 visual decoys; often multi-wave | Small static icon/mesh corpus allows hash/embedding memorization; fixed click coordinates leak if not randomized per challenge |
| **Select all squares matching X** (image grid) | hCaptcha, reCAPTCHA v2, 3x3 / 4x4 tile grids | Binary classification per tile across 9–16 squares (either independent tiles or a single image sliced into a grid) | Off-the-shelf vision/VLM classifiers achieve high accuracy on everyday object classes; edge-case ambiguity hurts human pass rate |
| **Behavioral / Managed Interstitial** | Cloudflare Turnstile, Roblox Rostile, PX Hold-to-Confirm | Click a checkbox or press-and-hold while JS probes browser integrity + pointer dynamics | Relies heavily on browser-environment checks; headless browsers with patched globals + synthetic Bezier trajectories can pass if server-side fingerprint/TLS binding is weak |

### 4.2 Structural Weaknesses to Defend Against

1. **Tile Corpus Scrapeability & Precomputation:**
   - If tile URLs are static, guessable, unauthenticated, or long-lived, an adversary can crawl the
     CDN, build a local perceptual-hash / CLIP-embedding database of tiles and answers, and solve
     future challenges via O(1) lookup without real-time inference.
   - *Defense:* Never expose a static tile pool; serve images only via **HMAC-signed, single-purpose,
     short-TTL** references; continuously rotate/regenerate tiles via an in-process background
     conveyor with per-challenge random transforms (crop/jitter/color-shift/occlusion/noise) so no
     two challenges share identical pixel hashes.
2. **Decoy Similarity vs. Human Usability:**
   - Weak decoys (obviously different color histogram, background, or silhouette) make trivial
     heuristic or tiny-CNN filtering succeed. Overly ambiguous decoys cause human frustration and
     false rejects.
   - *Defense:* Generate targets and decoys from the **same** procedural/domain distribution
     (matching lighting, palette, noise floor, and stroke/mesh style) so low-level pixel statistics
     cannot separate target from decoy, while preserving clear semantic/spatial distinction for humans.
3. **Client-Side Answer Leakage:**
   - Any leakage in HTML/JSON (predictable filenames like `bus_03.png`, consistent tile ordering,
     distinct file sizes/EXIF headers, DOM `alt`/`aria-label` hints, or sending plaintext target
     coordinates/indices to the client) completely breaks the challenge.
   - *Defense:* Strip all metadata, normalize byte/dimension/encoding profiles across all tiles in a
     challenge, shuffle tile order with a CSPRNG, and store **only** `solution_hash` (or server-side
     encrypted truth) — never transmit the answer or seed to the client.
4. **Token Replay, Farming & Pooling:**
   - If a clearance token or challenge nonce is not atomically consumed once, or is bound only to a
     truncated User-Agent hash (as in `estrogen`'s baseline `server.ts:212-214`), an attacker can
     solve once in a browser farm and replay across thousands of lightweight HTTP clients.
   - *Defense:* Atomic one-shot nonce consumption in a shared bounded TTL store (e.g., Postgres /
     shared cache), short challenge TTL (<= 120 s), and clearance cookie MAC bound to a strong
     **server-derived** client fingerprint (TLS/HTTP2/IP-prefix/header profile), never just UA.
5. **Timing & Synthetic Interaction Analysis:**
   - Bots either answer impossibly fast (`< 250 ms` for a visual grid) or replay canned trajectories
     with uniform inter-event intervals and missing auxiliary events (`pointermove` -> `mousedown` -> `mouseup` -> `click`).
   - *Defense:* Enforce server-side minimum/maximum solve-time windows (`now - issuedAt`), track
     per-IP and per-fingerprint failure counts with exponential backoff/lockout, and never trust
     a client-computed `score` or `verdict` (`estrogen` weakness #1).

---

## 5. Numbered Design Requirements for holyWisp's Captcha System

These requirements extend `estrogen`'s baseline envelope/PoW format (`#343`, `#344`) and conveyor
resource caps (`#345`) with the lessons from Roblox and Cloudflare:

1. **R1 — Unified Challenge Envelope (Estrogen-Compatible Extension):**
   Every issued challenge MUST use an HMAC-SHA256-signed envelope extending `estrogen`'s format:
   `{ rayId, nonce, family, difficulty, attempts, issuedAt, expiresAt, imageRef, imageSig, signature }`
   where `signature = HMAC(K_server, "ch:" + rayId + ":" + nonce + ":" + family + ":" + difficulty + ":" + issuedAt + ":" + expiresAt)`.
   Default TTL MUST be `<= 120 s`.
2. **R2 — Strict Server-Side Truth (Zero Client-Visible Answers):**
   The ground-truth answer (target tile indices, target coordinates + tolerance radius, or rotation
   step) MUST be stored server-side only (or as a keyed `solution_hash` bound to `rayId:nonce`)
   and MUST NEVER appear in HTML, JSON, image filenames, EXIF metadata, or PRNG seeds sent to the
   client.
3. **R3 — Private, Signed, Expiring Image References:**
   Captcha images MUST NOT be served from static/guessable web paths or directory listings. Each
   image reference MUST carry an HMAC signature bound to `(rayId, nonce, tileId, expiresAt)` with a
   short TTL (`<= 120 s`), validated on every image `GET`, and served with `Cache-Control: no-store`.
4. **R4 — Multi-Family Challenge Diversity:**
   Support at least three distinct challenge families selectable by risk tier (mirroring Roblox's
   layered escalation):
   - **Tier 0 (Low Risk):** Tunable SHA-256 leading-zero-bits PoW (`rayId:nonce:counter`, higher
     default difficulty than `estrogen`'s 14 bits, dynamically scalable up to 20–22 bits).
   - **Tier 1 (Medium Risk):** Single-wave visual challenge — either **"click the target among
     decoys"** (pictogram/dot target with randomized coordinates) or **"select all matching tiles"**
     (3x3 grid), paired with PoW.
   - **Tier 2 (High Risk):** Multi-wave visual challenge (2–3 consecutive waves; any wrong wave
     invalidates the challenge and increments failure backoff) + harder PoW.
5. **R5 — Anti-Scraping & Procedural Tile Rotation (Conveyor):**
   The in-process background conveyor (`<= 128 MiB` RAM hard cap, `1` low-priority thread, `0`
   web-servable disk writes per `#345`) MUST continuously recycle the tile pool and apply
   per-challenge randomized visual perturbations (micro-rotation, noise, palette jitter, crop
   offset) so pixel hashes and static embeddings do not repeat across challenges.
6. **R6 — Uniform Tile Encoding & Shuffled Order:**
   All tiles in a challenge MUST share identical dimensions, format, and normalized encoding profile
   (no metadata/EXIF), and their grid positions MUST be CSPRNG-shuffled per challenge so file size,
   dimensions, or index never leak the answer.
7. **R7 — Atomic One-Shot Nonce & Challenge Redemption:**
   Each `(rayId, nonce)` MUST be marked consumed atomically in a shared, bounded, TTL-indexed
   store (shared across all holyWisp workers, e.g., via `hw_app_pg_pool` or shared lock-free table)
   before issuing a clearance cookie. Replay of a consumed or expired nonce MUST fail closed.
8. **R8 — Server-Side Timing & Attempt Enforcement:**
   Verify `issuedAt <= now <= expiresAt` and enforce a minimum human solve-time floor on visual
   challenges (e.g., `>= 400 ms`) using server-side wall clock (`now - issuedAt`), ignoring
   client-reported `elapsedMs` for pass decisions (log it as a discrepancy signal only).
9. **R9 — Per-IP & Per-Fingerprint Rate Limiting, Backoff & Lockout:**
   Track challenge issuance and verification failures per IP (`/24` IPv4 / `/48` IPv6 + exact IP)
   and per server-derived fingerprint. Escalate difficulty automatically on repeated failures and
   enforce temporary lockout (`429 Too Many Requests` with `Retry-After`) past threshold.
10. **R10 — Never Trust Client-Reported Scores or Reversible Obfuscation:**
    Any client-reported `score`, `verdict`, or `trusted` boolean MUST be ignored for authorization
    (logged only for telemetry). Challenge security MUST rely on server-side cryptography, private
    visual ground truth, and server-derived fingerprinting — never on reversible JS XOR obfuscation.
