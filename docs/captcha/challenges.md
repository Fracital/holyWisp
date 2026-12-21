# holyWisp Captcha Challenge Families & Verification

`src/apps/captcha_challenge.{h,c}` implements the server-side challenge families, challenge envelope,
anti-scraping signed image tokens, adaptive difficulty scaling, and constant-time verification core
for holyWisp.

It layers real image challenges on top of the `@sysce/estrogen` firewall shape (14-bit SHA-256 PoW,
max client bot score of 45, 120 s challenge TTL, 24 h HMAC-signed clearance cookie `__estrogen_fw`)
without modifying the HTTP layer directly.

## Challenge Families

All four families share the single `hw_captcha_challenge` envelope, a 3x3 tile grid (indices `0..8`
in row-major order), and the 8-shape procedural tile vocabulary (`circle`, `ring`, `square`,
`triangle`, `cross`, `arc`, `bar`, `dot`). Each family is solvable by a human in under 10 seconds
and has an exact server-side ground truth derived from a private 64-bit `tile_seed`.

| Family enum | Wire name | Prompt example | Expected count | Ordered | Ground truth |
|---|---|---|---|---|---|
| `HW_CAPTCHA_FAMILY_GRID_SELECT` | `grid-select` | `"Select all tiles containing a circle"` | `0..9` (configurable) | No | Canonical sorted set of matching tile indices |
| `HW_CAPTCHA_FAMILY_DOT_TARGET` | `dot-target` | `"Select the tile containing the circle"` | `1` | No | Single target tile index among 8 visually similar decoys |
| `HW_CAPTCHA_FAMILY_ODD_ONE_OUT` | `odd-one-out` | `"Select the tile that differs"` | `1` | No | Single differing tile index among 8 uniform tiles |
| `HW_CAPTCHA_FAMILY_SEQUENCE` | `sequence` | `"Select in order: circle, then triangle, then square"` | `2..4` | Yes | Exact ordered sequence of tile indices |

## Envelope & Anti-Scraping

`hw_captcha_challenge` separates server-only state from the client-safe `hw_captcha_payload`:

- **`id`** (`uint8_t[16]` / 32-char lowercase hex `id_hex`): 128-bit CSPRNG identifier (`hw_sys_random`).
- **`solution_hash`**: `HMAC-SHA256(secret, "sol:" || id_hex || ":" || family || ":" || count || ":" || canonical_indices)`.
- **`render`** (`hw_captcha_render_spec`): server-only `tile_seed` (derived via `HMAC-SHA256(secret, "seed:" || id_hex)`),
  `tile_classes[9]`, `target_shape`, `sequence_shapes[4]`, `decoy_similarity`, and `tile_size_px`.
  Passed to `@captcha-generator` when rendering the image; **never** serialized into client JSON.
- **`payload`** (`hw_captcha_payload`): strictly client-safe description (`image_ref`, `query`, `grid_rows`,
  `grid_cols`, `tile_size_px`, `expected_count`, `ordered`, `difficulty`, `pow_bits`, `max_attempts`, `expires_at`).

### Private Image Serving (`/captcha/image/<id>?exp=<unix>&sig=<hmac>`)

Images are never exposed under a guessable static path or directory listing:

1. Every challenge's `image_ref` carries a 128-bit random `id_hex`, an explicit expiry `exp`, and a
   64-char hex `sig = HMAC-SHA256(secret, "img:" || id_hex || ":" || exp)`.
2. The HTTP image handler calls `hw_captcha_verify_image_url(store, req_url, id_hex, &reason)` before
   rendering bytes from `ch->render`.
3. `hw_captcha_verify_image_ref` checks the HMAC in constant time (`hw_ct_equal`), enforces `now <= exp`,
   and rejects already-solved IDs (`HW_CAPTCHA_REJECT_REPLAY`) so every image reference is single-purpose.

## Verification & Reason Codes

`hw_captcha_verify(ch, answer, client_facts, out_result)` enforces, in order:

1. **Replay protection** (`HW_CAPTCHA_REJECT_REPLAY`): rejects if `ch->solved` or `ch->id` is in the
   store's 8,192-slot mutex-guarded solved-ID ring (even if the caller replays a copy of `ch`).
2. **Per-client lockout** (`HW_CAPTCHA_REJECT_LOCKED_OUT`): rejects if `client_key` is currently in
   exponential backoff lockout (triggered after 10 consecutive failures; 15 s doubling up to 300 s).
3. **Expiry** (`HW_CAPTCHA_REJECT_EXPIRED`): rejects when `now > expires_at` or `now < created_at`.
4. **Attempt limit** (`HW_CAPTCHA_REJECT_ATTEMPTS_EXHAUSTED`): rejects once `attempts >= max_attempts` (default `3`).
5. **Optional server-derived client facts** (client-reported scores are **never trusted** and always ignored):
   - `server_bot_score > max_bot_score` (default `45`, computed server-side from TLS/HTTP fingerprint) -> `HW_CAPTCHA_REJECT_BOT_SCORE`
   - `elapsed_ms < min_solve_ms` (default `150` ms) -> `HW_CAPTCHA_REJECT_TOO_FAST`
   - Invalid SHA-256 PoW (`ray_id:nonce:counter` leading zero bits, default `16` bits) -> `HW_CAPTCHA_REJECT_BAD_POW`
6. **Answer validation** (`HW_CAPTCHA_REJECT_MALFORMED_ANSWER`): indices must be in `0..8` with no duplicates.
7. **Constant-time hash comparison** (`hw_ct_equal` over 32-byte `HMAC-SHA256`): mismatch returns
   `HW_CAPTCHA_REJECT_WRONG_ANSWER`; match consumes the challenge (`solved = 1`, records ID in replay ring)
   and returns `HW_CAPTCHA_OK`.

## Adaptive Difficulty Scaling

`hw_captcha_store` tracks per-client failure rate and consecutive failures (keyed by a 128-bit SHA-256
prefix of `client_key`, e.g., client IP or subnet) in a bounded 2,048-slot table. `hw_captcha_difficulty_for_client`
maps failure rate + streak onto a `0..100` difficulty score (baseline `20`), and
`hw_captcha_difficulty_params_for` derives:

- `match_count`: `2` (easy) up to `6` (hard) for `grid-select` (unless explicitly overridden `0..9`)
- `decoy_similarity`: `20` (easy) up to `90` (hard)
- `tile_size_px`: `96` px (easy) down to `64` px (hard)
- `sequence_len`: `2` (`<40`), `3` (`40..74`), `4` (`>=75`)
- `pow_bits`: `16` (hardened above estrogen's 14-bit baseline) up to `20`

## HTTP Layer Integration Contract

A later HTTP worker wires three endpoints to `captcha_challenge.h` and `captcha_gen.h`:

### 1. Issue Challenge — `POST /captcha/challenge`

Request JSON:
```json
{
  "family": "grid-select"
}
```
(`family` is optional; omit or rotate across `grid-select`, `dot-target`, `odd-one-out`, `sequence`.)

Response `200 OK` (produced by `hw_captcha_payload_to_json`):
```json
{
  "id": "9f86d081884c7d659a2feaa0c55ad015",
  "family": "grid-select",
  "image_ref": "/captcha/image/9f86d081884c7d659a2feaa0c55ad015?exp=1700000120&sig=...",
  "query": "Select all tiles containing a circle",
  "grid_rows": 3,
  "grid_cols": 3,
  "tile_size_px": 90,
  "expected_count": 3,
  "ordered": false,
  "difficulty": 20,
  "pow_bits": 14,
  "max_attempts": 3,
  "expires_at": 1700000120
}
```

### 2. Serve Private Challenge Image — `GET /captcha/image/<challenge_id>?exp=<unix>&sig=<hmac>`

- Validate URL via `hw_captcha_verify_image_url(store, req_url, id_hex, &reason)`.
- On failure, return `403 Forbidden` (for `bad_signature`) or `410 Gone` (for `expired` / `replay`) with
  `Cache-Control: no-store`.
- On success, look up the active `hw_captcha_challenge` by `id_hex`, render its `ch->render` spec via
  `@captcha-generator` into PNG, and return `200 OK` with `Content-Type: image/png` and
  `Cache-Control: private, no-store, max-age=0`.

### 3. Verify Answer — `POST /captcha/verify`

Request JSON:
```json
{
  "id": "9f86d081884c7d659a2feaa0c55ad015",
  "indices": [1, 4, 7],
  "bot_score": 12,
  "elapsed_ms": 2450,
  "pow": {
    "ray_id": "a1b2c3d4e5f60718",
    "nonce": "0123456789abcdef",
    "counter": 19482
  }
}
```

Response `200 OK` (accepted; HTTP layer mints `__estrogen_fw` 24 h clearance cookie):
```json
{
  "accepted": true,
  "reason": "ok",
  "attempts_used": 1,
  "attempts_remaining": 2,
  "next_difficulty": 20
}
```

Response `403 Forbidden` (rejected):
```json
{
  "accepted": false,
  "reason": "wrong_answer",
  "attempts_used": 1,
  "attempts_remaining": 2,
  "next_difficulty": 44
}
```
