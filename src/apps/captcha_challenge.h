/*
 * apps/captcha_challenge.h - Captcha challenge families, envelope, anti-scraping image tokens,
 * adaptive difficulty scaling, and constant-time server-side verification for holyWisp.
 *
 * Layers real image challenges on top of the estrogen firewall shape (SHA-256 PoW, bot score,
 * 120 s challenge TTL) without wiring into the HTTP layer directly. All four families share one
 * envelope (`hw_captcha_challenge`) and the 8-shape tile vocabulary of `captcha_gen`.
 *
 * Threading: `hw_captcha_store` is thread-safe (internal mutex guards the replay ring and
 * adaptive-difficulty table). Individual `hw_captcha_challenge` structs are owned by the caller.
 */
#ifndef HOLYWISP_CAPTCHA_CHALLENGE_H
#define HOLYWISP_CAPTCHA_CHALLENGE_H

#include <stddef.h>
#include <stdint.h>

#define HW_CAPTCHA_ID_LEN                16u // 128-bit random challenge identifier
#define HW_CAPTCHA_ID_HEX_LEN            33u // 32 lowercase hex chars + NUL
#define HW_CAPTCHA_HASH_LEN              32u // HMAC-SHA256 solution digest
#define HW_CAPTCHA_SIG_HEX_LEN           65u // 64 lowercase hex chars + NUL
#define HW_CAPTCHA_GRID_ROWS             3u
#define HW_CAPTCHA_GRID_COLS             3u
#define HW_CAPTCHA_GRID_TILES            9u
#define HW_CAPTCHA_MAX_ANSWER_LEN        9u
#define HW_CAPTCHA_SEQ_MIN               2u
#define HW_CAPTCHA_SEQ_MAX               4u
#define HW_CAPTCHA_IMAGE_REF_MAX         160u
#define HW_CAPTCHA_QUERY_MAX             128u
#define HW_CAPTCHA_DEFAULT_TTL_S         120
#define HW_CAPTCHA_DEFAULT_MAX_ATTEMPTS  3u
#define HW_CAPTCHA_DEFAULT_POW_BITS      16u // raised from estrogen's 14-bit baseline
#define HW_CAPTCHA_DEFAULT_MAX_BOT_SCORE 45u
#define HW_CAPTCHA_DEFAULT_MIN_SOLVE_MS  150u
#define HW_CAPTCHA_DEFAULT_LOCKOUT_FAILS 10u // consecutive failures before exponential backoff lockout
#define HW_CAPTCHA_DEFAULT_LOCKOUT_BASE  15  // base lockout duration in seconds (doubles up to 300 s)
#define HW_CAPTCHA_DIFFICULTY_MIN        0u
#define HW_CAPTCHA_DIFFICULTY_MAX        100u

typedef struct hw_captcha_store hw_captcha_store;

// Supported challenge families, all sharing `hw_captcha_challenge`.
typedef enum hw_captcha_family {
	HW_CAPTCHA_FAMILY_GRID_SELECT = 0, // 3x3 grid: select all tiles matching query class (0..9)
	HW_CAPTCHA_FAMILY_DOT_TARGET = 1,  // 3x3 grid: 1 target shape among similar decoys
	HW_CAPTCHA_FAMILY_ODD_ONE_OUT = 2, // 3x3 grid: 1 differing tile among 8 uniform tiles
	HW_CAPTCHA_FAMILY_SEQUENCE = 3,    // 3x3 grid: ordered 2-4 step tile selection
	HW_CAPTCHA_FAMILY_COUNT = 4
} hw_captcha_family;

// Shared tile shape vocabulary (matches `captcha_gen`).
typedef enum hw_captcha_shape {
	HW_CAPTCHA_SHAPE_CIRCLE = 0,
	HW_CAPTCHA_SHAPE_RING = 1,
	HW_CAPTCHA_SHAPE_SQUARE = 2,
	HW_CAPTCHA_SHAPE_TRIANGLE = 3,
	HW_CAPTCHA_SHAPE_CROSS = 4,
	HW_CAPTCHA_SHAPE_ARC = 5,
	HW_CAPTCHA_SHAPE_BAR = 6,
	HW_CAPTCHA_SHAPE_DOT = 7,
	HW_CAPTCHA_SHAPE_COUNT = 8
} hw_captcha_shape;

// Verification and token-validation reason codes.
typedef enum hw_captcha_reason {
	HW_CAPTCHA_OK = 0,
	HW_CAPTCHA_REJECT_INVALID_INPUT = 1,
	HW_CAPTCHA_REJECT_EXPIRED = 2,
	HW_CAPTCHA_REJECT_REPLAY = 3,
	HW_CAPTCHA_REJECT_ATTEMPTS_EXHAUSTED = 4,
	HW_CAPTCHA_REJECT_WRONG_ANSWER = 5,
	HW_CAPTCHA_REJECT_MALFORMED_ANSWER = 6,
	HW_CAPTCHA_REJECT_BAD_POW = 7,
	HW_CAPTCHA_REJECT_BOT_SCORE = 8,
	HW_CAPTCHA_REJECT_TOO_FAST = 9,
	HW_CAPTCHA_REJECT_BAD_SIGNATURE = 10,
	HW_CAPTCHA_REJECT_LOCKED_OUT = 11
} hw_captcha_reason;

// Store configuration. Zero-initialize or call hw_captcha_store_config_default().
typedef struct hw_captcha_store_config {
	const uint8_t *secret; // HMAC key; NULL generates a 32-byte process CSPRNG key
	size_t secret_len;
	int64_t default_ttl_s;         // default 120 s (matches estrogen firewall)
	uint32_t default_max_attempts; // default 3
	uint32_t max_bot_score;        // default 45 (matches estrogen detect.ts; server-derived only)
	uint32_t min_solve_ms;         // minimum human solve time; 0 disables check
	uint32_t default_pow_bits;     // default 16 (harder than estrogen's 14-bit baseline)
	uint32_t lockout_threshold;    // consecutive failures before lockout (default 10; 0 disables)
	int64_t lockout_base_s;        // base exponential backoff seconds (default 15, capped at 300)
	int64_t (*clock_sec)(void *ud);
	void *clock_ud;
} hw_captcha_store_config;

// Concrete generation parameters derived from an adaptive difficulty level (0..100).
typedef struct hw_captcha_difficulty_params {
	uint32_t difficulty;       // clamped 0..100
	uint32_t match_count;      // default grid-select match count (2..6)
	uint32_t decoy_similarity; // 0..100 visual similarity of decoys to target
	uint32_t tile_size_px;     // 96 px (easy) down to 64 px (hard)
	uint32_t sequence_len;     // 2..4 steps for HW_CAPTCHA_FAMILY_SEQUENCE
	uint32_t pow_bits;         // 14..18 leading zero bits for layered PoW
} hw_captcha_difficulty_params;

// Per-challenge issuance options. Zero-initialize for defaults.
typedef struct hw_captcha_issue_opts {
	hw_captcha_family family;
	int has_match_count;    // non-zero to use match_count (0..9) for grid-select
	uint32_t match_count;   // 0..9 when has_match_count != 0
	int has_difficulty;     // non-zero to override adaptive difficulty
	uint32_t difficulty;    // 0..100 when has_difficulty != 0
	int64_t ttl_s;          // <= 0 uses store default
	uint32_t max_attempts;  // 0 uses store default
	const char *client_key; // optional client id / IP hash for adaptive difficulty
} hw_captcha_issue_opts;

// Client-safe challenge description. NEVER contains answers, tile_seed, or tile_classes.
typedef struct hw_captcha_payload {
	char image_ref[HW_CAPTCHA_IMAGE_REF_MAX];  // "/captcha/image/<id_hex>?exp=<ts>&sig=<hmac>"
	char envelope_sig[HW_CAPTCHA_SIG_HEX_LEN]; // HMAC-SHA256 over estrogen-style envelope metadata
	char query[HW_CAPTCHA_QUERY_MAX];          // human-readable prompt
	hw_captcha_family family;
	uint8_t grid_rows;      // 3
	uint8_t grid_cols;      // 3
	uint16_t tile_size_px;  // 64..96
	uint8_t expected_count; // 0..9 (grid-select), 1 (dot-target/odd-one-out), 2..4 (sequence)
	uint8_t ordered;        // 1 for sequence, 0 otherwise
	uint32_t difficulty;    // 0..100
	uint32_t pow_bits;      // 16..20
	uint32_t max_attempts;
	int64_t created_at;
	int64_t expires_at;
} hw_captcha_payload;

// Server-only rendering specification for the image endpoint. Never serialize to clients.
typedef struct hw_captcha_render_spec {
	uint64_t tile_seed;                          // private seed for procedural tile rendering
	uint8_t tile_classes[HW_CAPTCHA_GRID_TILES]; // hw_captcha_shape per tile (0..8)
	uint8_t target_shape;                        // primary target shape (or differing shape)
	uint8_t sequence_shapes[HW_CAPTCHA_SEQ_MAX]; // ordered target shapes for sequence family
	uint8_t sequence_len;                        // 2..4 for sequence, 0 otherwise
	uint8_t decoy_similarity;                    // 0..100
	uint16_t tile_size_px;
} hw_captcha_render_spec;

// Server-side challenge envelope.
typedef struct hw_captcha_challenge {
	uint8_t id[HW_CAPTCHA_ID_LEN];
	char id_hex[HW_CAPTCHA_ID_HEX_LEN];
	hw_captcha_family family;
	int64_t created_at;
	int64_t expires_at;
	hw_captcha_payload payload;
	uint8_t solution_hash[HW_CAPTCHA_HASH_LEN];
	uint32_t attempts;
	uint32_t max_attempts;
	uint32_t difficulty;
	uint8_t solved;
	uint8_t consumed;
	hw_captcha_render_spec render;
	hw_captcha_store *store;
} hw_captcha_challenge;

// Client-submitted answer (tile indices in 0..8).
typedef struct hw_captcha_answer {
	uint8_t indices[HW_CAPTCHA_MAX_ANSWER_LEN];
	size_t count; // 0..9 (0 is valid for 0-match grid-select)
} hw_captcha_answer;

// Optional server-derived telemetry and estrogen-firewall PoW proof checked alongside the image answer.
// NOTE: `client_reported_score` is NEVER trusted (logged/ignored per #344); only `server_bot_score`
// (computed server-side from TLS/HTTP fingerprinting) is enforced against `max_bot_score`.
typedef struct hw_captcha_client_facts {
	const char *client_key; // client id / IP / fingerprint hash for adaptive difficulty & lockout
	int check_server_bot_score;
	uint32_t server_bot_score;      // server-computed 0..100 score; must be <= store->max_bot_score
	uint32_t client_reported_score; // untrusted client claim: ALWAYS ignored by verification
	int check_pow;
	const char *pow_ray_id;
	const char *pow_nonce;
	uint64_t pow_counter;
	uint32_t pow_bits;   // 0 uses ch->payload.pow_bits
	uint64_t elapsed_ms; // 0 skips min_solve_ms check (server-measured elapsed time preferred)
} hw_captcha_client_facts;

// Outcome of hw_captcha_verify().
typedef struct hw_captcha_verify_result {
	int accepted; // 1 on accept, 0 on reject
	hw_captcha_reason reason;
	uint32_t attempts_used;
	uint32_t attempts_remaining;
	uint32_t next_difficulty;
} hw_captcha_verify_result;

// Per-client adaptive difficulty and lockout statistics.
typedef struct hw_captcha_client_stats {
	uint32_t attempts;
	uint32_t failures;
	uint32_t consecutive_failures;
	uint32_t failure_rate_pct; // 0..100
	uint32_t difficulty;       // 0..100
	int64_t locked_until;      // 0 if not locked out, else Unix epoch seconds
} hw_captcha_client_stats;

// Store lifecycle.
void hw_captcha_store_config_default(hw_captcha_store_config *cfg);
hw_captcha_store *hw_captcha_store_create(const hw_captcha_store_config *cfg);
void hw_captcha_store_free(hw_captcha_store *st);

// Issue a new challenge into out_ch. Returns 0 on success, -1 on invalid options or RNG failure.
int hw_captcha_issue(hw_captcha_store *st, const hw_captcha_issue_opts *opts, hw_captcha_challenge *out_ch);

// Verify a client's answer against ch. Constant-time on solution_hash, one-shot, expiry-checked,
// attempt-limited, and replay-proof. Returns 0 when accepted, -1 when rejected.
int hw_captcha_verify(hw_captcha_challenge *ch, const hw_captcha_answer *answer,
                      const hw_captcha_client_facts *client_facts, hw_captcha_verify_result *out_result);

// Validate an image endpoint reference's HMAC signature, expiry, and single-use (not replayed) status.
// Returns 0 when valid, -1 when rejected (sets *out_reason when non-NULL).
int hw_captcha_verify_image_ref(hw_captcha_store *st, const char *id_hex, int64_t exp, const char *sig_hex,
                                hw_captcha_reason *out_reason);

// Parse and validate a full image URL ("/captcha/image/<id_hex>?exp=<unix>&sig=<hmac>").
// On success, writes the 32-char lowercase hex id into out_id_hex (if non-NULL) and returns 0.
int hw_captcha_verify_image_url(hw_captcha_store *st, const char *url, char out_id_hex[HW_CAPTCHA_ID_HEX_LEN],
                                hw_captcha_reason *out_reason);

// Serialize the client-safe payload of ch into JSON. Never includes solution_hash, tile_seed, or
// tile_classes. Returns bytes written (excluding NUL), or -1 if the buffer is too small.
int hw_captcha_payload_to_json(const hw_captcha_challenge *ch, char *buf, size_t cap);

// Adaptive difficulty helpers.
void hw_captcha_difficulty_params_for(uint32_t difficulty, hw_captcha_difficulty_params *out_params);
uint32_t hw_captcha_difficulty_for_client(hw_captcha_store *st, const char *client_key);
void hw_captcha_record_outcome(hw_captcha_store *st, const char *client_key, int success);
int hw_captcha_client_stats_get(hw_captcha_store *st, const char *client_key, hw_captcha_client_stats *out_stats);

// Returns 1 if id has already been solved in st, 0 otherwise.
int hw_captcha_is_replayed(hw_captcha_store *st, const uint8_t id[HW_CAPTCHA_ID_LEN]);

// Stable string names for logging and JSON serialization.
const char *hw_captcha_family_str(hw_captcha_family family);
const char *hw_captcha_shape_str(hw_captcha_shape shape);
const char *hw_captcha_reason_str(hw_captcha_reason reason);

#endif
