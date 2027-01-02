/*
 * apps/roblox_api_compat.c - Pure-C11 Roblox v1/v2 Web API compatibility router.
 *
 * Routes standard Roblox frontend, client, and game API paths under `/v1/` and `/v2/` to
 * authentic JSON envelopes backed by `roblox_trending`, live `rcc_rooms` providers /
 * `roblox_health` metrics, `roblox_accounts` sessions, and thread-safe in-memory state.
 */
#include "roblox_api_compat.h"

#include "holywisp/base64.h"
#include "holywisp/buf.h"
#include "holywisp/ecc.h"
#include "holywisp/roblox_session.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "roblox_health.h"
#include "roblox_party.h"
#include "roblox_trending.h"
#include "roblox_voice.h"

#include <ctype.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define COMPAT_MAX_USERS           64u
#define COMPAT_MAX_GAMES           64u
#define COMPAT_MAX_USER_ADS        64u
#define COMPAT_MAX_OAUTH_CODES     64u
#define COMPAT_MAX_REVOKED_TOKENS  64u
#define COMPAT_MAX_STUDIO_SESSIONS 64u
#define COMPAT_MAX_EMOTE_SLOTS     8u
#define COMPAT_MAX_USER_EMOTES     64u
#define COMPAT_MAX_USER_SETTINGS   64u
#define COMPAT_MAX_UNIVERSE_CFGS   64u
#define COMPAT_MAX_COLLABORATORS   64u
#define COMPAT_MAX_DEV_PRODUCTS    64u
#define COMPAT_MAX_DS_ENTRIES      64u
#define COMPAT_MAX_SECRETS         32u
#define COMPAT_MAX_BADGE_AWARDS    128u
#define COMPAT_STUDIO_TOKEN_BYTES  32u
#define COMPAT_STUDIO_COOKIE_TTL_S 2592000
#define COMPAT_MAX_BATCH_IDS       64u
#define COMPAT_MAX_BATCH_REQ       32u
#define COMPAT_DEFAULT_ROBUX       1000
#define COMPAT_NEXT_USER_BASE      1001
#define COMPAT_REVIQ_HOST          "fracit.al"
#define COMPAT_REVIQ_WISP_URL      "wss://holywisp.fracit.al/"
#define COMPAT_PRESENCE_TTL_SEC    120

// ---- Internal data types ----------------------------------------------------------------------

typedef struct compat_user {
	int64_t id;
	char name[64];
	char display_name[64];
	char description[256];
	int64_t robux;
	int friends_count;
	int followers_count;
	int followings_count;
	int has_verified_badge;
	int is_online;
} compat_user;

typedef struct compat_game {
	int64_t place_id;
	int64_t universe_id;
	char title[128];
	char creator[64];
	int64_t creator_id;
	char genre[48];
	char description[256];
	int64_t visits;
	int64_t playing;
	int64_t upvotes;
	int64_t downvotes;
	int64_t favorites;
	int max_players;
	char icon_url[256];
	char thumbnail_url[256];
} compat_game;

typedef struct compat_catalog_item {
	int64_t id;
	int asset_type;
	const char *name;
	const char *description;
	const char *creator_name;
	int64_t creator_id;
	int64_t price;
	int64_t favorite_count;
} compat_catalog_item;

typedef struct compat_thumb_req {
	char request_id[128];
	char type[48];
	char size[32];
	char format[16];
	int64_t target_id;
} compat_thumb_req;

typedef struct compat_user_ad {
	int64_t id;
	int ad_type; // 1=leaderboard(728x90), 2=skyscraper(160x600), 3=rectangle(300x250)
	int64_t owner_id;
	char name[128];
	char target_url[256];
	char image_url[256];
	int64_t impressions;
	int64_t clicks;
	int active;
} compat_user_ad;

typedef struct compat_oauth_code {
	char code[96];
	char code_challenge[128];
	int64_t user_id;
	int64_t created_at;
} compat_oauth_code;

typedef struct compat_studio_session {
	char token[COMPAT_STUDIO_TOKEN_BYTES * 2u + 1u];
	int64_t user_id;
	int64_t created_at;
} compat_studio_session;

typedef struct compat_emote_slot {
	int position; // 1..8
	int64_t asset_id;
	char asset_name[64];
} compat_emote_slot;

typedef struct compat_user_emotes {
	int64_t user_id;
	compat_emote_slot slots[COMPAT_MAX_EMOTE_SLOTS];
	size_t count;
} compat_user_emotes;

typedef struct compat_user_settings {
	int64_t user_id;
	char who_can_chat[32];
	char who_can_follow[32];
	char who_can_invite_party[32];
	int voice_enabled;
} compat_user_settings;

typedef struct compat_universe_cfg {
	int64_t id;
	char name[128];
	char description[256];
	char genre[48];
	char privacy_type[32];
	char avatar_type[32];
	int is_for_sale;
	int studio_access_to_apis;
	int allow_private_servers;
	int allow_copying;
	int team_create_enabled;
	int max_player_count;
	int is_active;
} compat_universe_cfg;

typedef struct compat_collaborator {
	int64_t universe_id;
	int64_t user_id;
	char username[64];
	char action[24];
} compat_collaborator;

typedef struct compat_dev_product {
	int64_t id;
	int64_t universe_id;
	char name[96];
	char description[256];
	int64_t price;
} compat_dev_product;

typedef struct compat_ds_entry {
	int64_t universe_id;
	char store[64];
	char scope[32];
	char key[96];
	char value[512];
	int64_t version;
} compat_ds_entry;

typedef struct compat_secret {
	int64_t universe_id;
	char key[64];
	char domain[128];
} compat_secret;

typedef struct compat_badge_award {
	int64_t user_id;
	int64_t badge_id;
	int64_t awarded_at;
} compat_badge_award;

typedef struct compat_state {
	pthread_rwlock_t lock;
	hw_app_pg_pool *pg;
	int64_t (*wall_sec)(void *clock_ud);
	void *clock_ud;
	compat_user users[COMPAT_MAX_USERS];
	size_t user_count;
	int64_t active_user_id;
	int64_t next_user_id;
	compat_user_ad ads[COMPAT_MAX_USER_ADS];
	size_t ad_count;
	int64_t next_ad_id;
	uint64_t ad_impressions;
	uint64_t ad_clicks;
	uint64_t ad_fallback_serves;
	compat_oauth_code oauth_codes[COMPAT_MAX_OAUTH_CODES];
	size_t oauth_code_head;
	_Atomic uint64_t oauth_code_seq;
	char revoked_oauth_tokens[COMPAT_MAX_REVOKED_TOKENS][128];
	size_t revoked_oauth_head;
	compat_studio_session studio_sessions[COMPAT_MAX_STUDIO_SESSIONS];
	size_t studio_session_head;
	compat_user_emotes user_emotes[COMPAT_MAX_USER_EMOTES];
	size_t user_emotes_count;
	compat_user_settings user_settings[COMPAT_MAX_USER_SETTINGS];
	size_t user_settings_count;
	compat_universe_cfg universe_cfgs[COMPAT_MAX_UNIVERSE_CFGS];
	size_t universe_cfg_count;
	compat_collaborator collaborators[COMPAT_MAX_COLLABORATORS];
	size_t collaborator_count;
	compat_dev_product dev_products[COMPAT_MAX_DEV_PRODUCTS];
	size_t dev_product_count;
	int64_t next_dev_product_id;
	compat_ds_entry ds_entries[COMPAT_MAX_DS_ENTRIES];
	size_t ds_entry_count;
	compat_secret secrets[COMPAT_MAX_SECRETS];
	size_t secret_count;
	compat_badge_award badge_awards[COMPAT_MAX_BADGE_AWARDS];
	size_t badge_award_count;
	_Atomic uint64_t reserve_seq;
	uint8_t oauth_ec_priv[HW_P256_PRIV_LEN];
	uint8_t oauth_ec_pub[HW_P256_PUB_LEN];
	int oauth_ec_ready;
	pthread_mutex_t pg_init_mu;
	int vip_schema_ready;
	int giveaway_schema_ready;
	int gamepass_schema_ready;
} compat_state;

// ---- Global optional provider hooks -----------------------------------------------------------

static pthread_rwlock_t g_compat_provider_lock = PTHREAD_RWLOCK_INITIALIZER;
static hw_roblox_compat_rooms_fn g_rooms_provider = NULL;
static void *g_rooms_provider_ud = NULL;
static hw_roblox_session_lookup_fn g_session_lookup = NULL;

// Forward declarations for Postgres helpers defined later in this file.
static void compat_pg_result_free(hw_app_pg_result *res);
static int compat_pg_exec(hw_app_pg_pool *pg, const char *sql, int nparams, const char *const *params,
                          hw_app_pg_result *out);
static int compat_json_extract_bool(const char *json, size_t len, const char *key, int *out);
static int compat_lookup_session(compat_state *st, const hw_app_http_req *req, hw_roblox_account_session *out);
static const char *compat_req_hdr(const hw_app_http_req *req, const char *name);
static int64_t compat_now_sec(const compat_state *st);
static int handle_game_passes(compat_state *st, const hw_app_http_req *req, int64_t game_id, hw_app_http_resp *resp,
                              int is_head);
static int handle_gamepass_is_owned(compat_state *st, int64_t uid, int64_t pass_id, hw_app_http_resp *resp,
                                    int is_head);
static int handle_gamepass_purchase(compat_state *st, const hw_app_http_req *req, int64_t pass_id,
                                    hw_app_http_resp *resp, int is_head);

// ---- Static seed data -------------------------------------------------------------------------

static const compat_game FALLBACK_GAMES[] = {
    {
        .place_id = 1818,
        .universe_id = 1818,
        .title = "Classic: Crossroads",
        .creator = "Roblox",
        .creator_id = 1,
        .genre = "Fighting",
        .description = "The classic Crossroads arena preserved on holyWisp RCC.",
        .visits = 48200000,
        .playing = 42,
        .upvotes = 215000,
        .downvotes = 14200,
        .favorites = 610000,
        .max_players = 30,
        .icon_url = "/roblox/thumbnails/GameIcon/1818?size=150x150",
        .thumbnail_url = "/roblox/thumbnails/GameThumbnail/1818?size=768x432",
    },
    {
        .place_id = 189707,
        .universe_id = 65241,
        .title = "Natural Disaster Survival",
        .creator = "Stickmasterluke",
        .creator_id = 80254,
        .genre = "Survival",
        .description = "Survive random natural disasters on an island.",
        .visits = 2450000000,
        .playing = 128,
        .upvotes = 2300000,
        .downvotes = 190000,
        .favorites = 8900000,
        .max_players = 30,
        .icon_url = "/roblox/thumbnails/GameIcon/189707?size=150x150",
        .thumbnail_url = "/roblox/thumbnails/GameThumbnail/189707?size=768x432",
    },
    {
        .place_id = 192800,
        .universe_id = 47545,
        .title = "Work at a Pizza Place",
        .creator = "Dued1",
        .creator_id = 823472,
        .genre = "Town and City",
        .description = "Work together to run a busy pizzeria.",
        .visits = 4900000000,
        .playing = 96,
        .upvotes = 3100000,
        .downvotes = 210000,
        .favorites = 11200000,
        .max_players = 24,
        .icon_url = "/roblox/thumbnails/GameIcon/192800?size=150x150",
        .thumbnail_url = "/roblox/thumbnails/GameThumbnail/192800?size=768x432",
    },
    {
        .place_id = 155615604,
        .universe_id = 73885730,
        .title = "Prison Life",
        .creator = "Aesthetical",
        .creator_id = 23677610,
        .genre = "Town and City",
        .description = "Classic cops and prisoners roleplay.",
        .visits = 2100000000,
        .playing = 64,
        .upvotes = 1650000,
        .downvotes = 240000,
        .favorites = 7500000,
        .max_players = 24,
        .icon_url = "/roblox/thumbnails/GameIcon/155615604?size=150x150",
        .thumbnail_url = "/roblox/thumbnails/GameThumbnail/155615604?size=768x432",
    },
    {
        .place_id = 1215581239,
        .universe_id = 481538620,
        .title = "Doomspire Brickbattle",
        .creator = "Temple of Brickbattle",
        .creator_id = 156,
        .genre = "Fighting",
        .description = "Destroy the opposing towers using classic brickbattle tools.",
        .visits = 315000000,
        .playing = 51,
        .upvotes = 780000,
        .downvotes = 54000,
        .favorites = 2400000,
        .max_players = 16,
        .icon_url = "/roblox/thumbnails/GameIcon/1215581239?size=150x150",
        .thumbnail_url = "/roblox/thumbnails/GameThumbnail/1215581239?size=768x432",
    },
};

static const compat_catalog_item CATALOG_ITEMS[] = {
    {1028606, 8, "Red Baseball Cap", "A classic Roblox baseball cap.", "Roblox", 1, 50, 145000},
    {63690008, 41, "Pal Hair", "Classic blue pal hair.", "Roblox", 1, 0, 820000},
    {62724852, 41, "Chestnut Bun", "Classic chestnut bun hair.", "Roblox", 1, 0, 640000},
    {48474294, 41, "ROBLOX Girl - Hair", "Classic ROBLOX Girl hair.", "Roblox", 1, 0, 510000},
    {48474313, 8, "ROBLOX 'R' Baseball Cap", "Classic ROBLOX 'R' baseball cap.", "Roblox", 1, 0, 480000},
    {144076358, 11, "Blue and Black Motorcycle Shirt", "Classic starter shirt.", "Roblox", 1, 0, 540000},
    {144076436, 11, "Jean Jacket with White Trim", "Classic denim jacket shirt.", "Roblox", 1, 0, 470000},
    {8561741, 11, "Guest Shirt", "Classic Roblox Guest shirt.", "Roblox", 1, 0, 310000},
    {144076760, 12, "Dark Green Jeans", "Classic starter jeans.", "Roblox", 1, 0, 490000},
    {144076511, 12, "Jeans", "Classic blue jeans.", "Roblox", 1, 0, 430000},
    {144076512, 12, "Jeans", "Classic blue jeans.", "Roblox", 1, 0, 430000},
    {24112667, 8, "Wizard Hat", "A classic Roblox wizard hat.", "Roblox", 1, 0, 290000},
    {1029025, 8, "Classic ROBLOX Fedora", "Iconic black fedora with red band.", "Roblox", 1, 2500, 390000},
    {1365767, 8, "Valkyrie Helm", "Winged helm of classic Roblox lore.", "Roblox", 1, 50000, 610000},
};

// ---- Buffer & JSON helpers --------------------------------------------------------------------

static int buf_puts(hw_buf *b, const char *s) {
	if (!s) return 0;
	return hw_buf_append(b, s, strlen(s));
}

static int buf_printf(hw_buf *b, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	va_list ap2;
	va_copy(ap2, ap);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return -1;
	}
	if ((size_t)n < sizeof(tmp)) {
		va_end(ap2);
		return hw_buf_append(b, tmp, (size_t)n);
	}
	char *dyn = malloc((size_t)n + 1);
	if (!dyn) {
		va_end(ap2);
		return -1;
	}
	vsnprintf(dyn, (size_t)n + 1, fmt, ap2);
	va_end(ap2);
	int rc = hw_buf_append(b, dyn, (size_t)n);
	free(dyn);
	return rc;
}

static int buf_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (!s) return buf_puts(b, "null");
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20u || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		switch (c) {
		case '"':
			if (hw_buf_append(b, "\\\"", 2) != 0) return -1;
			break;
		case '\\':
			if (hw_buf_append(b, "\\\\", 2) != 0) return -1;
			break;
		case '\b':
			if (hw_buf_append(b, "\\b", 2) != 0) return -1;
			break;
		case '\f':
			if (hw_buf_append(b, "\\f", 2) != 0) return -1;
			break;
		case '\n':
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
			break;
		case '\r':
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
			break;
		case '\t':
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
			break;
		default: {
			char uesc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			if (hw_buf_append(b, uesc, 6) != 0) return -1;
			break;
		}
		}
	}
	return hw_buf_append_u8(b, '"');
}

static int buf_json_str_empty(hw_buf *b, const char *s) {
	return buf_json_str(b, s ? s : "");
}

static void add_extra_header(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	size_t len = strlen(line);
	if (len >= HW_APP_MAX_HDR_LINE) len = HW_APP_MAX_HDR_LINE - 1;
	char *dst = resp->extra_headers[resp->extra_header_count++];
	memcpy(dst, line, len);
	dst[len] = '\0';
}

static void add_compat_headers(hw_app_http_resp *resp) {
	add_extra_header(resp, "Cache-Control: no-store");
	add_extra_header(resp, "X-Content-Type-Options: nosniff");
	add_extra_header(resp, "X-Frame-Options: SAMEORIGIN");
	add_extra_header(resp, "X-Roblox-Edge: hw01");
	add_extra_header(resp, "Roblox-Machine-Id: 00000000-0000-4000-8000-000000000001");
	// Access-Control-Allow-Origin is set at server scope in roblox.conf so static files
	// such as /manifest.webmanifest get it without duplicating it here as "*, *".
	add_extra_header(resp, "Access-Control-Allow-Methods: GET, POST, PATCH, HEAD, OPTIONS");
	add_extra_header(resp, "Access-Control-Allow-Headers: Content-Type, X-CSRF-TOKEN");
}

static int resp_send_json(hw_app_http_resp *resp, int status, const hw_buf *b, int is_head) {
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	add_compat_headers(resp);
	if (is_head) return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	return hw_app_http_resp_set_body(resp, b->data, b->len) == 0 ? 1 : -1;
}

static int resp_send_static_json(hw_app_http_resp *resp, int status, const char *json, int is_head) {
	resp->status = status;
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	add_compat_headers(resp);
	if (is_head) return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	return hw_app_http_resp_set_body(resp, json, strlen(json)) == 0 ? 1 : -1;
}

static int resp_send_static_html(hw_app_http_resp *resp, int status, const char *html, int is_head) {
	resp->status = status;
	memcpy(resp->content_type, "text/html; charset=utf-8", sizeof("text/html; charset=utf-8"));
	add_compat_headers(resp);
	if (is_head) return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	return hw_app_http_resp_set_body(resp, html, strlen(html)) == 0 ? 1 : -1;
}

// Emit standard Roblox error envelope matching captured 400/401/404 contracts.
static int resp_send_roblox_error(hw_app_http_resp *resp, int status, int code, const char *message, int has_subcode,
                                  int subcode, const char *user_facing, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b, "{\"errors\":[{\"code\":%d,\"message\":", code);
	if (rc == 0) rc = buf_json_str_empty(&b, message);
	if (rc == 0 && has_subcode) rc = buf_printf(&b, ",\"subcode\":%d", subcode);
	if (rc == 0 && user_facing) {
		rc = buf_puts(&b, ",\"userFacingMessage\":");
		if (rc == 0) rc = buf_json_str_empty(&b, user_facing);
	}
	if (rc == 0 && buf_puts(&b, "}]}") == 0)
		rc = resp_send_json(resp, status, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int resp_send_options(hw_app_http_resp *resp) {
	resp->status = 204;
	resp->content_type[0] = '\0';
	add_compat_headers(resp);
	return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
}

static const char *compat_req_scheme(const hw_app_http_req *req) {
	const char *proto = compat_req_hdr(req, "X-Forwarded-Proto");
	if (proto && strcasecmp(proto, "http") == 0) return "http";
	return "https";
}

static const char *compat_req_host(const hw_app_http_req *req) {
	const char *host = (req && req->host && req->host[0]) ? req->host : "roblox.int.eli.gift";
	for (const char *p = host; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
		      c == ':')) {
			return "roblox.int.eli.gift";
		}
	}
	return host;
}

static void compat_abs_thumb_url(const hw_app_http_req *req, const char *raw, char *out, size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	if (!raw || !raw[0]) return;
	if (raw[0] != '/' || raw[1] == '/') {
		snprintf(out, cap, "%s", raw);
		return;
	}
	snprintf(out, cap, "https://%s%s", compat_req_host(req), raw);
}

// ---- String, query, and minimal JSON request parsing helpers ----------------------------------

static int hex_val(char ch) {
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

static int str_icontains(const char *haystack, const char *needle) {
	if (!needle || !needle[0]) return 1;
	if (!haystack) return 0;
	size_t nlen = strlen(needle);
	for (const char *p = haystack; *p; p++) {
		size_t i = 0;
		while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static int parse_i64_slice(const char *s, size_t len, int64_t *out) {
	if (!s || len == 0 || len > 19) return -1;
	uint64_t acc = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		uint64_t digit = (uint64_t)(s[i] - '0');
		if (acc > (UINT64_MAX - digit) / 10u) return -1;
		acc = acc * 10u + digit;
	}
	if (acc > (uint64_t)INT64_MAX) return -1;
	*out = (int64_t)acc;
	return 0;
}

static int query_get_param(const char *query, const char *key, char *out, size_t out_cap) {
	if (!query || !key || !out || out_cap == 0) return 0;
	out[0] = '\0';
	size_t klen = strlen(key);
	const char *p = query;
	if (*p == '?') p++;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		const char *eq = memchr(p, '=', seg_len);
		size_t name_len = eq ? (size_t)(eq - p) : seg_len;
		if (name_len == klen && strncasecmp(p, key, klen) == 0) {
			if (!eq) return 1;
			const char *val = eq + 1;
			size_t vlen = seg_len - name_len - 1;
			size_t o = 0;
			for (size_t i = 0; i < vlen && o + 1 < out_cap; i++) {
				if (val[i] == '+') {
					out[o++] = ' ';
				} else if (val[i] == '%' && i + 2 < vlen) {
					int hi = hex_val(val[i + 1]);
					int lo = hex_val(val[i + 2]);
					if (hi >= 0 && lo >= 0) {
						out[o++] = (char)((hi << 4) | lo);
						i += 2;
					} else {
						out[o++] = val[i];
					}
				} else {
					out[o++] = val[i];
				}
			}
			out[o] = '\0';
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

// Extract raw (un-decoded) query parameter value for byte-identical echoing (e.g. OAuth2 state).
static int query_get_param_raw(const char *query, const char *key, char *out, size_t out_cap) {
	if (!query || !key || !out || out_cap == 0) return 0;
	out[0] = '\0';
	size_t klen = strlen(key);
	const char *p = query;
	if (*p == '?') p++;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		const char *eq = memchr(p, '=', seg_len);
		size_t name_len = eq ? (size_t)(eq - p) : seg_len;
		if (name_len == klen && strncasecmp(p, key, klen) == 0) {
			if (!eq) return 1;
			const char *val = eq + 1;
			size_t vlen = seg_len - name_len - 1;
			size_t o = 0;
			for (size_t i = 0; i < vlen && o + 1 < out_cap; i++) {
				if (val[i] == '\r' || val[i] == '\n') break;
				out[o++] = val[i];
			}
			out[o] = '\0';
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static size_t parse_id_csv(const char *csv, int64_t *out, size_t max_out) {
	if (!csv || !out || max_out == 0) return 0;
	size_t count = 0;
	const char *p = csv;
	while (*p && count < max_out) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
		int64_t id = 0;
		if (parse_i64_slice(start, (size_t)(p - start), &id) == 0 && id > 0) out[count++] = id;
	}
	return count;
}

static size_t parse_signed_id_csv(const char *csv, int64_t *out, size_t max_out) {
	if (!csv || !out || max_out == 0) return 0;
	size_t count = 0;
	const char *p = csv;
	while (*p && count < max_out) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
		size_t len = (size_t)(p - start);
		int neg = 0;
		if (len > 1 && start[0] == '-') {
			neg = 1;
			start++;
			len--;
		}
		int64_t id = 0;
		if (parse_i64_slice(start, len, &id) == 0 && id > 0) out[count++] = neg ? -id : id;
	}
	return count;
}

static int query_get_limit(const char *query, int def_val, int max_val) {
	char buf[32];
	if (!query_get_param(query, "limit", buf, sizeof(buf))) return def_val;
	int64_t v = 0;
	if (parse_i64_slice(buf, strlen(buf), &v) != 0 || v <= 0) return def_val;
	if (v > max_val) return max_val;
	return (int)v;
}

// Find `"key"` in a JSON slice and point `*val_out` past the `:` and whitespace.
static int json_find_key_val(const char *json, size_t len, const char *key, const char **val_out) {
	if (!json || !key || !val_out) return 0;
	size_t klen = strlen(key);
	const char *end = json + len;
	const char *p = json;
	while (p < end) {
		if (*p != '"') {
			p++;
			continue;
		}
		const char *q = p + 1;
		while (q < end && *q != '"') {
			if (*q == '\\' && q + 1 < end)
				q += 2;
			else
				q++;
		}
		if (q >= end) break;
		size_t slen = (size_t)(q - (p + 1));
		const char *after = q + 1;
		while (after < end && (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n')) after++;
		if (after < end && *after == ':' && slen == klen && memcmp(p + 1, key, klen) == 0) {
			after++;
			while (after < end && (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n')) after++;
			*val_out = after;
			return 1;
		}
		p = q + 1;
	}
	return 0;
}

static int json_parse_quoted(const char *p, const char *end, char *out, size_t out_cap) {
	if (!p || p >= end || *p != '"' || !out || out_cap == 0) return 0;
	p++;
	size_t o = 0;
	while (p < end && *p != '"') {
		if (*p == '\\' && p + 1 < end) {
			p++;
			char ch = *p;
			if (ch == 'n')
				ch = '\n';
			else if (ch == 'r')
				ch = '\r';
			else if (ch == 't')
				ch = '\t';
			if (o + 1 < out_cap) out[o++] = ch;
			p++;
		} else {
			if (o + 1 < out_cap) out[o++] = *p;
			p++;
		}
	}
	out[o] = '\0';
	return (p < end && *p == '"') ? 1 : 0;
}

static int json_extract_str(const char *json, size_t len, const char *key, char *out, size_t out_cap) {
	const char *val = NULL;
	if (!json_find_key_val(json, len, key, &val)) return 0;
	return json_parse_quoted(val, json + len, out, out_cap);
}

static int json_extract_i64(const char *json, size_t len, const char *key, int64_t *out) {
	const char *val = NULL;
	if (!json_find_key_val(json, len, key, &val)) return 0;
	const char *end = json + len;
	if (val >= end) return 0;
	if (*val == '"') {
		val++;
		const char *s = val;
		while (val < end && *val != '"') val++;
		return parse_i64_slice(s, (size_t)(val - s), out) == 0 ? 1 : 0;
	}
	const char *s = val;
	while (val < end && *val >= '0' && *val <= '9') val++;
	return parse_i64_slice(s, (size_t)(val - s), out) == 0 ? 1 : 0;
}

static size_t json_extract_i64_array(const char *json, size_t len, const char *key, int64_t *out, size_t max_out) {
	const char *val = NULL;
	if (!json_find_key_val(json, len, key, &val)) return 0;
	const char *end = json + len;
	if (val >= end || *val != '[') return 0;
	val++;
	size_t count = 0;
	while (val < end && *val != ']' && count < max_out) {
		while (val < end && (*val == ' ' || *val == '\t' || *val == '\r' || *val == '\n' || *val == ',' || *val == '"'))
			val++;
		if (val >= end || *val == ']') break;
		const char *s = val;
		while (val < end && *val >= '0' && *val <= '9') val++;
		int64_t id = 0;
		if (val > s && parse_i64_slice(s, (size_t)(val - s), &id) == 0 && id > 0) {
			out[count++] = id;
		} else {
			val++;
		}
	}
	return count;
}

// ---- Trending dataset bridge ------------------------------------------------------------------

// Parse one JSON object `{...}` produced by `hw_roblox_trending_query_json` into `compat_game`.
static void parse_trending_entry(const char *obj, size_t len, compat_game *g) {
	memset(g, 0, sizeof(*g));
	json_extract_i64(obj, len, "placeId", &g->place_id);
	if (!json_extract_i64(obj, len, "universeId", &g->universe_id) || g->universe_id <= 0) g->universe_id = g->place_id;
	json_extract_str(obj, len, "title", g->title, sizeof(g->title));
	json_extract_str(obj, len, "creator", g->creator, sizeof(g->creator));
	if (!json_extract_i64(obj, len, "creatorUserId", &g->creator_id) || g->creator_id <= 0) g->creator_id = 1;
	json_extract_str(obj, len, "genre", g->genre, sizeof(g->genre));
	json_extract_str(obj, len, "description", g->description, sizeof(g->description));
	json_extract_i64(obj, len, "visits", &g->visits);
	json_extract_i64(obj, len, "playing", &g->playing);
	json_extract_i64(obj, len, "upvotes", &g->upvotes);
	json_extract_i64(obj, len, "downvotes", &g->downvotes);
	json_extract_i64(obj, len, "favoritesCount", &g->favorites);
	int64_t mp = 0;
	if (json_extract_i64(obj, len, "maxPlayers", &mp) && mp > 0 && mp <= 1000)
		g->max_players = (int)mp;
	else
		g->max_players = 30;
	json_extract_str(obj, len, "iconUrl", g->icon_url, sizeof(g->icon_url));
	json_extract_str(obj, len, "thumbnailUrl", g->thumbnail_url, sizeof(g->thumbnail_url));
	if (!g->title[0]) snprintf(g->title, sizeof(g->title), "Experience #%" PRId64, g->place_id);
	if (!g->creator[0]) memcpy(g->creator, "Roblox", sizeof("Roblox"));
	if (!g->genre[0]) memcpy(g->genre, "All", sizeof("All"));
	if (!g->icon_url[0]) {
		snprintf(g->icon_url, sizeof(g->icon_url), "/roblox/thumbnails/GameIcon/%" PRId64 "?size=150x150", g->place_id);
	}
	if (!g->thumbnail_url[0]) {
		snprintf(g->thumbnail_url, sizeof(g->thumbnail_url),
		         "/roblox/thumbnails/GameThumbnail/%" PRId64 "?size=768x432", g->place_id);
	}
}

static size_t load_games_snapshot(compat_game *out, size_t max_out) {
	if (!out || max_out == 0) return 0;
	hw_buf raw;
	hw_buf_init(&raw);
	size_t count = 0;
	if (hw_roblox_trending_query_json("all", "trending", 1, (int)max_out, &raw) == 0 && raw.len > 0) {
		const char *json = (const char *)raw.data;
		const char *end = json + raw.len;
		const char *arr = NULL;
		if (json_find_key_val(json, raw.len, "entries", &arr) && arr < end && *arr == '[') {
			const char *p = arr + 1;
			while (p < end && count < max_out) {
				while (p < end && *p != '{' && *p != ']') p++;
				if (p >= end || *p == ']') break;
				const char *obj_start = p;
				int depth = 0;
				int in_str = 0;
				while (p < end) {
					if (*p == '"' && (p == obj_start || *(p - 1) != '\\')) {
						in_str = !in_str;
					} else if (!in_str) {
						if (*p == '{')
							depth++;
						else if (*p == '}') {
							depth--;
							if (depth == 0) {
								p++;
								break;
							}
						}
					}
					p++;
				}
				if (depth == 0) {
					compat_game g;
					parse_trending_entry(obj_start, (size_t)(p - obj_start), &g);
					if (g.place_id > 0) out[count++] = g;
				}
			}
		}
	}
	hw_buf_free(&raw);

	if (count == 0) {
		size_t n = sizeof(FALLBACK_GAMES) / sizeof(FALLBACK_GAMES[0]);
		if (n > max_out) n = max_out;
		memcpy(out, FALLBACK_GAMES, n * sizeof(compat_game));
		count = n;
	}
	return count;
}

static void find_or_synth_game(const compat_game *games, size_t count, int64_t id, compat_game *out) {
	for (size_t i = 0; i < count; i++) {
		if (games[i].universe_id == id || games[i].place_id == id) {
			*out = games[i];
			return;
		}
	}
	memset(out, 0, sizeof(*out));
	out->place_id = id > 0 ? id : 1818;
	out->universe_id = out->place_id;
	snprintf(out->title, sizeof(out->title), "Experience #%" PRId64, out->place_id);
	memcpy(out->creator, "Roblox", sizeof("Roblox"));
	out->creator_id = 1;
	memcpy(out->genre, "All", sizeof("All"));
	memcpy(out->description, "Hosted experience on holyWisp RCC.", sizeof("Hosted experience on holyWisp RCC."));
	out->visits = 1000;
	out->playing = 1;
	out->upvotes = 95;
	out->downvotes = 5;
	out->favorites = 120;
	out->max_players = 30;
	snprintf(out->icon_url, sizeof(out->icon_url), "/roblox/thumbnails/GameIcon/%" PRId64 "?size=150x150",
	         out->place_id);
	snprintf(out->thumbnail_url, sizeof(out->thumbnail_url),
	         "/roblox/thumbnails/GameThumbnail/%" PRId64 "?size=768x432", out->place_id);
}

// ---- User directory & session helpers ---------------------------------------------------------

static void seed_default_users(compat_state *st) {
	static const compat_user SEEDS[] = {
	    {1, "Roblox", "Roblox", "Welcome to the Roblox profile.", 1000000, 3, 9500000, 12, 1, 1},
	    {2, "JohnDoe", "JohnDoe", "Classic test account.", 500, 2, 125000, 4, 0, 0},
	    {156, "Builderman", "Builderman", "Builder of worlds.", 250000, 3, 4200000, 8, 1, 1},
	    {261, "Shedletsky", "Shedletsky", "Sword fighter and creator.", 120000, 3, 1800000, 15, 1, 1},
	    {1000, "Guest", "Guest", "Guest account on holyWisp.", COMPAT_DEFAULT_ROBUX, 3, 12, 4, 0, 1},
	};
	st->user_count = sizeof(SEEDS) / sizeof(SEEDS[0]);
	memcpy(st->users, SEEDS, sizeof(SEEDS));
	st->active_user_id = 0;
	st->next_user_id = COMPAT_NEXT_USER_BASE;
}

static void resolve_user_locked(const compat_state *st, int64_t id, compat_user *out) {
	for (size_t i = 0; i < st->user_count; i++) {
		if (st->users[i].id == id) {
			*out = st->users[i];
			return;
		}
	}
	memset(out, 0, sizeof(*out));
	out->id = id > 0 ? id : 1;
	snprintf(out->name, sizeof(out->name), "Player%" PRId64, out->id);
	snprintf(out->display_name, sizeof(out->display_name), "Player%" PRId64, out->id);
	memcpy(out->description, "Roblox player on holyWisp.", sizeof("Roblox player on holyWisp."));
	out->robux = COMPAT_DEFAULT_ROBUX;
	out->friends_count = 3;
	out->followers_count = 42;
	out->followings_count = 7;
	out->has_verified_badge = 0;
	out->is_online = 1;
}

static int compat_extract_cookie(const hw_app_http_req *req, const char *name, char *out, size_t out_cap) {
	if (!req || !name || !out || out_cap == 0) return 0;
	const char *hdr = compat_req_hdr(req, "Cookie");
	if (!hdr) return 0;
	size_t nlen = strlen(name);
	const char *p = hdr;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		const char *semi = strchr(p, ';');
		const char *end = semi ? semi : (p + strlen(p));
		const char *eq = memchr(p, '=', (size_t)(end - p));
		if (eq && (size_t)(eq - p) == nlen && memcmp(p, name, nlen) == 0) {
			const char *val = eq + 1;
			size_t vlen = (size_t)(end - val);
			while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) vlen--;
			if (vlen > 0 && vlen < out_cap) {
				memcpy(out, val, vlen);
				out[vlen] = '\0';
				return 1;
			}
			return 0;
		}
		if (!semi) break;
		p = semi + 1;
	}
	return 0;
}

static int compat_consttime_eq_str(const char *a, const char *b) {
	size_t la = strlen(a);
	size_t lb = strlen(b);
	if (la != lb) return 0;
	unsigned char diff = 0;
	for (size_t i = 0; i < la; i++) diff |= (unsigned char)(a[i] ^ b[i]);
	return diff == 0;
}

static int compat_issue_studio_session(compat_state *st, int64_t uid, char *tok_out, size_t tok_cap) {
	static const char HEX[] = "0123456789abcdef";
	if (!tok_out || tok_cap < COMPAT_STUDIO_TOKEN_BYTES * 2u + 1u) return -1;
	uint8_t raw[COMPAT_STUDIO_TOKEN_BYTES];
	if (hw_sys_random(raw, sizeof(raw)) != 0) return -1;
	for (size_t i = 0; i < sizeof(raw); i++) {
		tok_out[i * 2u] = HEX[(raw[i] >> 4u) & 0x0fu];
		tok_out[i * 2u + 1u] = HEX[raw[i] & 0x0fu];
	}
	tok_out[sizeof(raw) * 2u] = '\0';
	if (st) {
		int64_t now = compat_now_sec(st);
		pthread_rwlock_wrlock(&st->lock);
		compat_studio_session *slot = &st->studio_sessions[st->studio_session_head % COMPAT_MAX_STUDIO_SESSIONS];
		st->studio_session_head = (st->studio_session_head + 1u) % COMPAT_MAX_STUDIO_SESSIONS;
		snprintf(slot->token, sizeof(slot->token), "%s", tok_out);
		slot->user_id = uid > 0 ? uid : 1;
		slot->created_at = now;
		pthread_rwlock_unlock(&st->lock);
	}
	return 0;
}

static int compat_find_studio_session_locked(const compat_state *st, const char *token, int64_t now, int64_t *uid_out) {
	if (!st || !token || !token[0] || !uid_out) return 0;
	for (size_t i = 0; i < COMPAT_MAX_STUDIO_SESSIONS; i++) {
		const compat_studio_session *s = &st->studio_sessions[i];
		if (!s->token[0] || s->user_id <= 0) continue;
		if (now - s->created_at > COMPAT_STUDIO_COOKIE_TTL_S) continue;
		if (compat_consttime_eq_str(s->token, token)) {
			*uid_out = s->user_id;
			return 1;
		}
	}
	return 0;
}

static void resolve_authenticated_user(compat_state *st, const hw_app_http_req *req, compat_user *out) {
	pthread_rwlock_rdlock(&g_compat_provider_lock);
	hw_roblox_session_lookup_fn lookup = g_session_lookup;
	pthread_rwlock_unlock(&g_compat_provider_lock);

	if (!lookup && st->pg) lookup = hw_roblox_account_session_lookup();
	if (lookup) {
		hw_roblox_account_session sess;
		char serr[128];
		memset(&sess, 0, sizeof(sess));
		serr[0] = '\0';
		if (lookup(req, st->pg, &sess, serr, sizeof(serr)) == 1 && sess.account_id > 0) {
			memset(out, 0, sizeof(*out));
			out->id = sess.account_id;
			snprintf(out->name, sizeof(out->name), "%s", sess.username[0] ? sess.username : "Player");
			snprintf(out->display_name, sizeof(out->display_name), "%s",
			         sess.display_name[0] ? sess.display_name : out->name);
			memcpy(out->description, "Authenticated holyWisp session.", sizeof("Authenticated holyWisp session."));
			out->robux = COMPAT_DEFAULT_ROBUX;
			out->friends_count = 3;
			out->followers_count = 128;
			out->followings_count = 12;
			out->has_verified_badge = sess.is_admin ? 1 : 0;
			out->is_online = 1;
			return;
		}
	}

	char rbx_cookie[COMPAT_STUDIO_TOKEN_BYTES * 2u + 1u];
	int has_rbx_cookie = compat_extract_cookie(req, ".ROBLOSECURITY", rbx_cookie, sizeof(rbx_cookie));
	int64_t now = compat_now_sec(st);

	pthread_rwlock_rdlock(&st->lock);
	int64_t uid = 0;
	if (!has_rbx_cookie || !compat_find_studio_session_locked(st, rbx_cookie, now, &uid)) {
		uid = st->active_user_id > 0 ? st->active_user_id : 1;
	}
	resolve_user_locked(st, uid, out);
	pthread_rwlock_unlock(&st->lock);
}

static void format_iso_sec(int64_t sec_i64, char *out, size_t out_cap) {
	time_t sec = (time_t)sec_i64;
	struct tm tm_utc;
	if (gmtime_r(&sec, &tm_utc)) {
		strftime(out, out_cap, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
	} else {
		snprintf(out, out_cap, "2026-01-01T00:00:00Z");
	}
}

static void format_iso_now(compat_state *st, char *out, size_t out_cap) {
	int64_t sec = (st && st->wall_sec) ? st->wall_sec(st->clock_ud) : (int64_t)time(NULL);
	format_iso_sec(sec, out, out_cap);
}

// ---- Route path helpers -----------------------------------------------------------------------

// Match `/prefix/<id>/suffix` (with `suffix == ""` meaning `/prefix/<id>`).
static int match_id_path(const char *path, const char *prefix, const char *suffix, int64_t *id_out) {
	size_t plen = strlen(prefix);
	size_t slen = strlen(suffix);
	size_t total = strlen(path);
	if (total <= plen + slen) return 0;
	if (memcmp(path, prefix, plen) != 0) return 0;
	if (slen > 0 && memcmp(path + total - slen, suffix, slen) != 0) return 0;
	const char *id_start = path + plen;
	size_t id_len = total - plen - slen;
	if (memchr(id_start, '/', id_len) != NULL) return 0;
	return parse_i64_slice(id_start, id_len, id_out) == 0 && *id_out > 0;
}

// ---- JSON serializers for shared Roblox objects -----------------------------------------------

static int append_game_obj(hw_buf *b, const compat_game *g) {
	if (buf_printf(b, "{\"id\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"name\":", g->universe_id, g->place_id) != 0 ||
	    buf_json_str_empty(b, g->title) != 0 || buf_puts(b, ",\"description\":") != 0 ||
	    buf_json_str_empty(b, g->description) != 0 ||
	    buf_puts(b, ",\"sourceName\":null,\"sourceDescription\":null,") != 0 ||
	    buf_printf(b, "\"canonicalUrlPath\":\"/games/%" PRId64 "\",\"creator\":{\"id\":%" PRId64 ",\"name\":",
	               g->place_id, g->creator_id) != 0 ||
	    buf_json_str_empty(b, g->creator) != 0 ||
	    buf_puts(b, ",\"type\":\"User\",\"isRNVAccount\":false,\"hasVerifiedBadge\":true},\"price\":null,"
	                "\"allowedGearGenres\":[\"All\"],\"allowedGearCategories\":[],\"isGenreEnforced\":true,"
	                "\"copyingAllowed\":true,") != 0 ||
	    buf_printf(b,
	               "\"playing\":%" PRId64 ",\"visits\":%" PRId64 ",\"maxPlayers\":%d,"
	               "\"created\":\"2010-01-01T00:00:00Z\",\"updated\":\"2026-01-01T00:00:00Z\","
	               "\"studioAccessToApisAllowed\":true,\"createVipServersAllowed\":false,"
	               "\"universeAvatarType\":\"MorphToR6\",\"genre\":",
	               g->playing, g->visits, g->max_players) != 0 ||
	    buf_json_str_empty(b, g->genre) != 0 || buf_puts(b, ",\"genre_l1\":") != 0 ||
	    buf_json_str_empty(b, g->genre) != 0 || buf_puts(b, ",\"untranslated_genre_l1\":") != 0 ||
	    buf_json_str_empty(b, g->genre) != 0 ||
	    buf_printf(b,
	               ",\"genre_l2\":\"\",\"isAllGenre\":false,\"isFavoritedByUser\":false,\"favoritedCount\":%" PRId64
	               ",\"isCommunityLicensed\":false,\"isContentRestricted\":false,\"isOfficiallyLicensed\":false}",
	               g->favorites) != 0) {
		return -1;
	}
	return 0;
}

static int append_badge_obj(hw_buf *b, int64_t badge_id, const compat_game *g) {
	if (buf_printf(b,
	               "{\"id\":%" PRId64
	               ",\"name\":\"Welcome!\",\"description\":\"Played the experience for the first time.\","
	               "\"displayName\":\"Welcome!\",\"displayDescription\":\"Played the experience for the first time.\","
	               "\"enabled\":true,\"iconImageId\":%" PRId64 ",\"displayIconImageId\":%" PRId64 ","
	               "\"created\":\"2010-01-01T00:00:00Z\",\"updated\":\"2026-01-01T00:00:00Z\","
	               "\"statistics\":{\"pastDayAwardedCount\":14,\"awardedCount\":5120,\"winRatePercentage\":92},"
	               "\"awardingUniverse\":{\"id\":%" PRId64 ",\"name\":",
	               badge_id, g->place_id, g->place_id, g->universe_id) != 0 ||
	    buf_json_str_empty(b, g->title) != 0 || buf_printf(b, ",\"rootPlaceId\":%" PRId64 "}}", g->place_id) != 0) {
		return -1;
	}
	return 0;
}

// ---- Endpoint handlers: Users & Social --------------------------------------------------------

static int handle_users_authenticated(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", u.id) != 0 || buf_json_str_empty(&b, u.name) != 0 ||
	    buf_puts(&b, ",\"displayName\":") != 0 || buf_json_str_empty(&b, u.display_name) != 0 ||
	    hw_buf_append_u8(&b, '}') != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_users_account_info(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"UserId\":%" PRId64 ",\"Username\":", u.id) != 0 || buf_json_str_empty(&b, u.name) != 0 ||
	    buf_puts(&b, ",\"DisplayName\":") != 0 || buf_json_str_empty(&b, u.display_name) != 0 ||
	    buf_printf(&b,
	               ",\"RobuxBalance\":%" PRId64 ",\"IsPremium\":false,\"IsAnyBuildersClubMember\":false,"
	               "\"MembershipType\":0,\"AgeBracket\":0,\"Roles\":[]}",
	               u.robux) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_my_settings_json(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"UserId\":%" PRId64 ",\"Name\":", u.id) != 0 || buf_json_str_empty(&b, u.name) != 0 ||
	    buf_puts(&b, ",\"DisplayName\":") != 0 || buf_json_str_empty(&b, u.display_name) != 0 ||
	    buf_puts(&b, ",\"AccountAgeInDays\":3650,\"UseSuperSafeChat\":false,\"IsAnyBC\":false,\"IsOBC\":false,"
	                 "\"IsTBC\":false,\"IsPremium\":false}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int parse_signed_i64_slice(const char *s, size_t len, int64_t *out) {
	if (!s || len == 0 || len > 20) return -1;
	int neg = 0;
	if (s[0] == '-') {
		neg = 1;
		s++;
		len--;
		if (len == 0 || len > 19) return -1;
	}
	uint64_t acc = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		uint64_t digit = (uint64_t)(s[i] - '0');
		if (acc > (UINT64_MAX - digit) / 10u) return -1;
		acc = acc * 10u + digit;
	}
	if (neg) {
		if (acc > (uint64_t)INT64_MAX) return -1;
		*out = -(int64_t)acc;
	} else {
		if (acc > (uint64_t)INT64_MAX) return -1;
		*out = (int64_t)acc;
	}
	return 0;
}

static size_t json_extract_signed_i64_array(const char *json, size_t len, const char *key, int64_t *out,
                                            size_t max_out) {
	const char *val = NULL;
	if (!json_find_key_val(json, len, key, &val)) return 0;
	const char *end = json + len;
	if (val >= end || *val != '[') return 0;
	val++;
	size_t count = 0;
	while (val < end && *val != ']' && count < max_out) {
		while (val < end && (*val == ' ' || *val == '\t' || *val == '\r' || *val == '\n' || *val == ',' || *val == '"'))
			val++;
		if (val >= end || *val == ']') break;
		const char *s = val;
		if (*val == '-') val++;
		while (val < end && *val >= '0' && *val <= '9') val++;
		int64_t id = 0;
		if (val > s && parse_signed_i64_slice(s, (size_t)(val - s), &id) == 0 && id != 0) {
			out[count++] = id;
		} else {
			val++;
		}
	}
	return count;
}

static int match_signed_id_path(const char *path, const char *prefix, const char *suffix, int64_t *id_out) {
	size_t plen = strlen(prefix);
	size_t slen = strlen(suffix);
	size_t total = strlen(path);
	if (total <= plen + slen) return 0;
	if (memcmp(path, prefix, plen) != 0) return 0;
	if (slen > 0 && memcmp(path + total - slen, suffix, slen) != 0) return 0;
	const char *id_start = path + plen;
	size_t id_len = total - plen - slen;
	if (memchr(id_start, '/', id_len) != NULL) return 0;
	return parse_signed_i64_slice(id_start, id_len, id_out) == 0 && *id_out != 0;
}

static int compat_load_user_pg(compat_state *st, int64_t uid, compat_user *out) {
	if (uid <= 0 && out) {
		uint64_t abs_id = (uid == 0) ? 0u : (uint64_t)(-(uid));
		memset(out, 0, sizeof(*out));
		out->id = uid;
		snprintf(out->name, sizeof(out->name), "Guest %" PRIu64, abs_id);
		snprintf(out->display_name, sizeof(out->display_name), "Guest %" PRIu64, abs_id);
		out->description[0] = '\0';
		out->has_verified_badge = 0;
		out->is_online = 1;
		return 1;
	}
	if (!st || !st->pg || !out) return 0;
	char uid_s[32];
	snprintf(uid_s, sizeof(uid_s), "%" PRId64, uid);
	const char *params[1] = {uid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (compat_pg_exec(st->pg,
	                   "SELECT account_id::text, account_name, COALESCE(display_name, ''), "
	                   "COALESCE(bio, ''), COALESCE(is_admin, FALSE)::text, COALESCE(is_guest, FALSE)::text "
	                   "FROM roblox_accounts WHERE account_id = $1::bigint LIMIT 1",
	                   1, params, &res) != 0 ||
	    res.row_count == 0 || res.rows[0].col_count < 6) {
		compat_pg_result_free(&res);
		if (uid == 1000001) {
			memset(out, 0, sizeof(*out));
			out->id = uid;
			snprintf(out->name, sizeof(out->name), "Guest %" PRId64, uid);
			snprintf(out->display_name, sizeof(out->display_name), "Guest %" PRId64, uid);
			out->description[0] = '\0';
			out->has_verified_badge = 0;
			out->is_online = 1;
			return 1;
		}
		return 0;
	}
	memset(out, 0, sizeof(*out));
	out->id = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : uid;
	int is_guest = (res.rows[0].cols[5] && res.rows[0].cols[5][0] == 't') ? 1 : 0;
	if (res.rows[0].cols[1] && res.rows[0].cols[1][0]) {
		snprintf(out->name, sizeof(out->name), "%s", res.rows[0].cols[1]);
	} else if (is_guest) {
		snprintf(out->name, sizeof(out->name), "Guest %" PRId64, out->id);
	}
	snprintf(out->display_name, sizeof(out->display_name), "%s",
	         (res.rows[0].cols[2] && res.rows[0].cols[2][0]) ? res.rows[0].cols[2] : out->name);
	snprintf(out->description, sizeof(out->description), "%s", res.rows[0].cols[3] ? res.rows[0].cols[3] : "");
	out->has_verified_badge = (res.rows[0].cols[4] && res.rows[0].cols[4][0] == 't') ? 1 : 0;
	out->robux = COMPAT_DEFAULT_ROBUX;
	out->is_online = 1;
	compat_pg_result_free(&res);
	return 1;
}

static int handle_user_by_id(compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	if (!compat_load_user_pg(st, uid, &u)) {
		pthread_rwlock_rdlock(&st->lock);
		resolve_user_locked(st, uid, &u);
		pthread_rwlock_unlock(&st->lock);
	}

	const char *created = (u.id < 0) ? "2020-01-01T00:00:00Z" : "2006-02-27T21:06:40.3Z";
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"description\":") != 0 || buf_json_str_empty(&b, u.description) != 0 ||
	    buf_printf(&b,
	               ",\"created\":\"%s\",\"isBanned\":false,"
	               "\"externalAppDisplayName\":null,\"hasVerifiedBadge\":%s,\"id\":%" PRId64 ",\"name\":",
	               created, u.has_verified_badge ? "true" : "false", u.id) != 0 ||
	    buf_json_str_empty(&b, u.name) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
	    buf_json_str_empty(&b, u.display_name) != 0 || hw_buf_append_u8(&b, '}') != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int compat_load_user_by_name_pg(compat_state *st, const char *name, compat_user *out) {
	if (!st || !st->pg || !name || !name[0] || !out) return 0;
	const char *params[1] = {name};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (compat_pg_exec(st->pg,
	                   "SELECT account_id::text, account_name, COALESCE(display_name, ''), "
	                   "COALESCE(bio, ''), COALESCE(is_admin, FALSE)::text "
	                   "FROM roblox_accounts WHERE LOWER(account_name) = LOWER($1) LIMIT 1",
	                   1, params, &res) != 0 ||
	    res.row_count == 0 || res.rows[0].col_count < 5) {
		compat_pg_result_free(&res);
		return 0;
	}
	memset(out, 0, sizeof(*out));
	out->id = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : 0;
	snprintf(out->name, sizeof(out->name), "%.*s", (int)(sizeof(out->name) - 1),
	         res.rows[0].cols[1] ? res.rows[0].cols[1] : name);
	snprintf(out->display_name, sizeof(out->display_name), "%.*s", (int)(sizeof(out->display_name) - 1),
	         (res.rows[0].cols[2] && res.rows[0].cols[2][0]) ? res.rows[0].cols[2] : out->name);
	snprintf(out->description, sizeof(out->description), "%.*s", (int)(sizeof(out->description) - 1),
	         res.rows[0].cols[3] ? res.rows[0].cols[3] : "");
	out->has_verified_badge = (res.rows[0].cols[4] && res.rows[0].cols[4][0] == 't') ? 1 : 0;
	out->robux = COMPAT_DEFAULT_ROBUX;
	out->is_online = 1;
	compat_pg_result_free(&res);
	return out->id > 0 ? 1 : 0;
}

static size_t json_extract_str_array(const char *json, size_t len, const char *key, char out[][64], size_t max_out) {
	const char *val = NULL;
	if (!json_find_key_val(json, len, key, &val)) return 0;
	const char *end = json + len;
	if (val >= end || *val != '[') return 0;
	val++;
	size_t count = 0;
	while (val < end && *val != ']' && count < max_out) {
		while (val < end && (*val == ' ' || *val == '\t' || *val == '\r' || *val == '\n' || *val == ',')) val++;
		if (val >= end || *val == ']') break;
		if (*val != '"') break;
		if (!json_parse_quoted(val, end, out[count], 64)) break;
		if (out[count][0]) count++;
		val++;
		while (val < end && *val != '"') {
			if (*val == '\\' && val + 1 < end)
				val += 2;
			else
				val++;
		}
		if (val < end && *val == '"') val++;
	}
	return count;
}

static int handle_usernames_batch(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char names[COMPAT_MAX_BATCH_IDS][64];
	size_t count = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		count = json_extract_str_array((const char *)req->body, req->body_len, "usernames", names,
		                               COMPAT_MAX_BATCH_IDS);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	size_t emitted = 0;
	for (size_t i = 0; rc == 0 && i < count; i++) {
		compat_user u;
		int found = compat_load_user_by_name_pg(st, names[i], &u);
		if (!found) {
			pthread_rwlock_rdlock(&st->lock);
			for (size_t k = 0; k < st->user_count; k++) {
				if (strcasecmp(st->users[k].name, names[i]) == 0) {
					u = st->users[k];
					found = 1;
					break;
				}
			}
			pthread_rwlock_unlock(&st->lock);
		}
		if (!found) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_puts(&b, "{\"requestedUsername\":") != 0 || buf_json_str_empty(&b, names[i]) != 0 ||
		    buf_printf(&b, ",\"hasVerifiedBadge\":%s,\"id\":%" PRId64 ",\"name\":",
		               u.has_verified_badge ? "true" : "false", u.id) != 0 ||
		    buf_json_str_empty(&b, u.name) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
		    buf_json_str_empty(&b, u.display_name) != 0 || hw_buf_append_u8(&b, '}') != 0) {
			rc = -1;
			break;
		}
		emitted++;
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_profiles_batch(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      int is_head) {
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t count = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		count = json_extract_signed_i64_array((const char *)req->body, req->body_len, "userIds", ids,
		                                      COMPAT_MAX_BATCH_IDS);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"profileDetails\":[");
	for (size_t i = 0; rc == 0 && i < count; i++) {
		compat_user u;
		if (!compat_load_user_pg(st, ids[i], &u)) {
			pthread_rwlock_rdlock(&st->lock);
			resolve_user_locked(st, ids[i], &u);
			pthread_rwlock_unlock(&st->lock);
		}
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		const char *disp = u.display_name[0] ? u.display_name : u.name;
		if (buf_printf(&b, "{\"userId\":%" PRId64 ",\"names\":{\"combinedName\":", u.id) != 0 ||
		    buf_json_str_empty(&b, disp) != 0 || buf_puts(&b, ",\"username\":") != 0 ||
		    buf_json_str_empty(&b, u.name) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
		    buf_json_str_empty(&b, disp) != 0 || buf_puts(&b, ",\"alias\":\"\",\"contactName\":\"\"}}") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_users_batch(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t count = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		count = json_extract_signed_i64_array((const char *)req->body, req->body_len, "userIds", ids,
		                                      COMPAT_MAX_BATCH_IDS);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < count; i++) {
		compat_user u;
		if (!compat_load_user_pg(st, ids[i], &u)) {
			pthread_rwlock_rdlock(&st->lock);
			resolve_user_locked(st, ids[i], &u);
			pthread_rwlock_unlock(&st->lock);
		}
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_puts(&b, "{\"requestedUsername\":") != 0 || buf_json_str_empty(&b, u.name) != 0 ||
		    buf_printf(&b, ",\"hasVerifiedBadge\":%s,\"id\":%" PRId64 ",\"name\":",
		               u.has_verified_badge ? "true" : "false", u.id) != 0 ||
		    buf_json_str_empty(&b, u.name) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
		    buf_json_str_empty(&b, u.display_name) != 0 || hw_buf_append_u8(&b, '}') != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_users_search(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char kw[128] = {0};
	query_get_param(req->query, "keyword", kw, sizeof(kw));
	int limit = query_get_limit(req->query, 10, 100);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}

	pthread_rwlock_rdlock(&st->lock);
	int emitted = 0;
	for (size_t i = 0; i < st->user_count && emitted < limit; i++) {
		const compat_user *u = &st->users[i];
		if (!str_icontains(u->name, kw) && !str_icontains(u->display_name, kw)) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b, "{\"previousUsernames\":[],\"hasVerifiedBadge\":%s,\"id\":%" PRId64 ",\"name\":",
		               u->has_verified_badge ? "true" : "false", u->id) != 0 ||
		    buf_json_str_empty(&b, u->name) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
		    buf_json_str_empty(&b, u->display_name) != 0 || hw_buf_append_u8(&b, '}') != 0) {
			rc = -1;
			break;
		}
		emitted++;
	}
	pthread_rwlock_unlock(&st->lock);

	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_groups_roles(const compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	if (buf_puts(&b, "{\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	if (st && st->pg && uid > 0) {
		char uid_s[32];
		snprintf(uid_s, sizeof(uid_s), "%" PRId64, uid);
		const char *params[1] = {uid_s};
		hw_app_pg_result res = {0};
		if (compat_pg_exec(st->pg,
		                   "SELECT g.group_id, g.name, g.description, g.owner_id, oa.account_name, "
		                   "       (SELECT COUNT(*) FROM roblox_group_members gm WHERE gm.group_id = g.group_id), "
		                   "       g.public_entry, g.shout_body, r.role_id, r.name, r.rank "
		                   "FROM roblox_group_members m "
		                   "JOIN roblox_groups g ON g.group_id = m.group_id "
		                   "JOIN roblox_accounts oa ON oa.account_id = g.owner_id "
		                   "JOIN roblox_group_roles r ON r.role_id = m.role_id "
		                   "WHERE m.account_id = $1::bigint ORDER BY g.group_id ASC LIMIT 100",
		                   1, params, &res) == 0) {
			for (size_t i = 0; i < res.row_count; i++) {
				if (res.rows[i].col_count < 11) continue;
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					compat_pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
				int64_t gid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
				const char *gname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
				const char *gdesc = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
				int64_t owner_id = res.rows[i].cols[3] ? strtoll(res.rows[i].cols[3], NULL, 10) : 0;
				const char *oname = res.rows[i].cols[4] ? res.rows[i].cols[4] : "";
				int64_t mcnt = res.rows[i].cols[5] ? strtoll(res.rows[i].cols[5], NULL, 10) : 0;
				int pub = (res.rows[i].cols[6] && res.rows[i].cols[6][0] == 't') ? 1 : 0;
				const char *shout = res.rows[i].cols[7] ? res.rows[i].cols[7] : "";
				int64_t rid = res.rows[i].cols[8] ? strtoll(res.rows[i].cols[8], NULL, 10) : 0;
				const char *rname = res.rows[i].cols[9] ? res.rows[i].cols[9] : "";
				int rank = res.rows[i].cols[10] ? atoi(res.rows[i].cols[10]) : 0;
				if (buf_printf(&b, "{\"group\":{\"id\":%" PRId64 ",\"name\":", gid) != 0 ||
				    buf_json_str_empty(&b, gname) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
				    buf_json_str_empty(&b, gdesc) != 0 ||
				    buf_printf(&b, ",\"owner\":{\"hasVerifiedBadge\":false,\"userId\":%" PRId64 ",\"username\":",
				               owner_id) != 0 ||
				    buf_json_str_empty(&b, oname) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
				    buf_json_str_empty(&b, oname) != 0 || buf_puts(&b, "},\"shout\":") != 0) {
					compat_pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
				if (shout[0]) {
					if (buf_puts(&b, "{\"body\":") != 0 || buf_json_str_empty(&b, shout) != 0 ||
					    buf_puts(&b, "}") != 0) {
						compat_pg_result_free(&res);
						hw_buf_free(&b);
						return -1;
					}
				} else if (buf_puts(&b, "null") != 0) {
					compat_pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
				if (buf_printf(&b,
				               ",\"memberCount\":%" PRId64
				               ",\"isBuildersClubOnly\":false,\"publicEntryAllowed\":%s,\"hasVerifiedBadge\":false},"
				               "\"role\":{\"id\":%" PRId64 ",\"name\":",
				               mcnt, pub ? "true" : "false", rid) != 0 ||
				    buf_json_str_empty(&b, rname) != 0 || buf_printf(&b, ",\"rank\":%d}}", rank) != 0) {
					compat_pg_result_free(&res);
					hw_buf_free(&b);
					return -1;
				}
			}
		}
		compat_pg_result_free(&res);
	}
	int rc = buf_puts(&b, "]}") == 0 ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_friends(compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	pthread_rwlock_rdlock(&st->lock);
	int emitted = 0;
	for (size_t i = 0; i < st->user_count && emitted < 10; i++) {
		const compat_user *u = &st->users[i];
		if (u->id == uid) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b,
		               "{\"isOnline\":%s,\"isDeleted\":false,\"friendFrequentScore\":0,"
		               "\"friendFrequentRank\":%d,\"hasVerifiedBadge\":%s,\"description\":",
		               u->is_online ? "true" : "false", emitted + 1, u->has_verified_badge ? "true" : "false") != 0 ||
		    buf_json_str_empty(&b, u->description) != 0 ||
		    buf_printf(&b,
		               ",\"created\":\"2006-02-27T21:06:40.3Z\",\"isBanned\":false,"
		               "\"externalAppDisplayName\":null,\"id\":%" PRId64 ",\"name\":",
		               u->id) != 0 ||
		    buf_json_str_empty(&b, u->name) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
		    buf_json_str_empty(&b, u->display_name) != 0 || hw_buf_append_u8(&b, '}') != 0) {
			rc = -1;
			break;
		}
		emitted++;
	}
	pthread_rwlock_unlock(&st->lock);
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_count_or_currency(compat_state *st, int64_t uid, int kind, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	pthread_rwlock_rdlock(&st->lock);
	resolve_user_locked(st, uid, &u);
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (kind == 0)
		rc = buf_printf(&b, "{\"count\":%d}", u.friends_count);
	else if (kind == 1)
		rc = buf_printf(&b, "{\"count\":%d}", u.followers_count);
	else if (kind == 2)
		rc = buf_printf(&b, "{\"count\":%d}", u.followings_count);
	else
		rc = buf_printf(&b, "{\"robux\":%" PRId64 "}", u.robux);
	if (rc == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

// ---- Endpoint handlers: Games & Omni ----------------------------------------------------------

static int handle_games(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	char csv[512] = {0};
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t id_count = 0;
	if (query_get_param(req->query, "universeIds", csv, sizeof(csv))) {
		id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	if (rc == 0) {
		if (id_count > 0) {
			for (size_t i = 0; i < id_count; i++) {
				compat_game g;
				find_or_synth_game(games, gcount, ids[i], &g);
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (append_game_obj(&b, &g) != 0) {
					rc = -1;
					break;
				}
			}
		} else {
			size_t limit = gcount > 20 ? 20 : gcount;
			for (size_t i = 0; i < limit; i++) {
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (append_game_obj(&b, &games[i]) != 0) {
					rc = -1;
					break;
				}
			}
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_games_votes(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	char csv[512] = {0};
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t id_count = 0;
	if (query_get_param(req->query, "universeIds", csv, sizeof(csv))) {
		id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	if (rc == 0) {
		if (id_count > 0) {
			for (size_t i = 0; i < id_count; i++) {
				compat_game g;
				find_or_synth_game(games, gcount, ids[i], &g);
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (buf_printf(&b, "{\"id\":%" PRId64 ",\"upVotes\":%" PRId64 ",\"downVotes\":%" PRId64 "}",
				               g.universe_id, g.upvotes, g.downvotes) != 0) {
					rc = -1;
					break;
				}
			}
		} else {
			size_t limit = gcount > 20 ? 20 : gcount;
			for (size_t i = 0; i < limit; i++) {
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (buf_printf(&b, "{\"id\":%" PRId64 ",\"upVotes\":%" PRId64 ",\"downVotes\":%" PRId64 "}",
				               games[i].universe_id, games[i].upvotes, games[i].downvotes) != 0) {
					rc = -1;
					break;
				}
			}
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int append_place_detail_obj(hw_buf *b, const compat_game *g) {
	if (buf_printf(b, "{\"placeId\":%" PRId64 ",\"name\":", g->place_id) != 0 || buf_json_str_empty(b, g->title) != 0 ||
	    buf_puts(b, ",\"description\":") != 0 || buf_json_str_empty(b, g->description) != 0 ||
	    buf_puts(b, ",\"sourceName\":") != 0 || buf_json_str_empty(b, g->title) != 0 ||
	    buf_puts(b, ",\"sourceDescription\":") != 0 || buf_json_str_empty(b, g->description) != 0 ||
	    buf_printf(b, ",\"url\":\"/games/%" PRId64 "\",\"builder\":", g->place_id) != 0 ||
	    buf_json_str_empty(b, g->creator) != 0 ||
	    buf_printf(b,
	               ",\"builderId\":%" PRId64
	               ",\"hasVerifiedBadge\":true,\"isPlayable\":true,\"reasonProhibited\":\"None\","
	               "\"universeId\":%" PRId64 ",\"universeRootPlaceId\":%" PRId64
	               ",\"price\":0,\"imageToken\":\"T_%" PRId64 "\"}",
	               g->creator_id, g->universe_id, g->place_id, g->place_id) != 0) {
		return -1;
	}
	return 0;
}

static int handle_multiget_place_details(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	char csv[512] = {0};
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t id_count = 0;
	if (query_get_param(req->query, "placeIds", csv, sizeof(csv)) ||
	    query_get_param(req->query, "universeIds", csv, sizeof(csv)) ||
	    query_get_param(req->query, "assetIds", csv, sizeof(csv))) {
		id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = hw_buf_append_u8(&b, '[');
	if (rc == 0) {
		if (id_count > 0) {
			for (size_t i = 0; i < id_count; i++) {
				compat_game g;
				find_or_synth_game(games, gcount, ids[i], &g);
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (append_place_detail_obj(&b, &g) != 0) {
					rc = -1;
					break;
				}
			}
		} else if (gcount > 0) {
			rc = append_place_detail_obj(&b, &games[0]);
		}
	}
	if (rc == 0 && hw_buf_append_u8(&b, ']') == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_game_servers_public(int64_t place_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      int is_head) {
	int limit = query_get_limit(req->query, 10, (int)HW_ROBLOX_API_COMPAT_MAX_ROOMS_RESP);
	hw_roblox_compat_room rooms[HW_ROBLOX_API_COMPAT_MAX_ROOMS_RESP];
	size_t room_count = 0;

	pthread_rwlock_rdlock(&g_compat_provider_lock);
	hw_roblox_compat_rooms_fn prov = g_rooms_provider;
	void *prov_ud = g_rooms_provider_ud;
	pthread_rwlock_unlock(&g_compat_provider_lock);

	if (prov) {
		room_count = prov(prov_ud, place_id, rooms, (size_t)limit);
		if (room_count > (size_t)limit) room_count = (size_t)limit;
	}

	if (room_count == 0) {
		hw_roblox_metrics_snapshot snap;
		hw_roblox_metrics_snapshot_get(&snap, 0);
		int playing = snap.active_players > 0 ? (int)(snap.active_players > 30 ? 30 : snap.active_players) : 1;
		memset(&rooms[0], 0, sizeof(rooms[0]));
		snprintf(rooms[0].id, sizeof(rooms[0].id), "rcc-room-%" PRId64 "-1", place_id);
		rooms[0].place_id = place_id;
		rooms[0].max_players = 30;
		rooms[0].playing = playing;
		rooms[0].fps = 60.0;
		rooms[0].ping = 24;
		room_count = 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[");
	for (size_t i = 0; rc == 0 && i < room_count; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_puts(&b, "{\"id\":") != 0 || buf_json_str_empty(&b, rooms[i].id) != 0 ||
		    buf_printf(&b,
		               ",\"maxPlayers\":%d,\"playing\":%d,\"playerTokens\":[],\"players\":[],"
		               "\"fps\":%.2f,\"ping\":%d}",
		               rooms[i].max_players > 0 ? rooms[i].max_players : 30, rooms[i].playing,
		               rooms[i].fps > 0.0 ? rooms[i].fps : 60.0, rooms[i].ping > 0 ? rooms[i].ping : 24) != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_game_badges(int64_t universe_id, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	compat_game g;
	find_or_synth_game(games, gcount, universe_id, &g);
	free(games);

	int64_t badge_id = 2124000000 + (g.universe_id % 1000000);
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[") != 0 ||
	    append_badge_obj(&b, badge_id, &g) != 0 || buf_puts(&b, "]}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_game_recommendations(int64_t universe_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	char max_rows_s[32] = {0};
	int max_rows = 6;
	if (query_get_param(req->query, "maxRows", max_rows_s, sizeof(max_rows_s))) {
		int64_t v = 0;
		if (parse_i64_slice(max_rows_s, strlen(max_rows_s), &v) == 0 && v > 0 && v <= 50) max_rows = (int)v;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"games\":[");
	int emitted = 0;
	for (size_t i = 0; rc == 0 && i < gcount && emitted < max_rows; i++) {
		if (gcount > 1 && (games[i].universe_id == universe_id || games[i].place_id == universe_id)) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		const compat_game *g = &games[i];
		if (buf_printf(&b, "{\"creatorId\":%" PRId64 ",\"creatorName\":", g->creator_id) != 0 ||
		    buf_json_str_empty(&b, g->creator) != 0 ||
		    buf_printf(&b,
		               ",\"creatorType\":\"User\",\"creatorHasVerifiedBadge\":true,"
		               "\"totalUpVotes\":%" PRId64 ",\"totalDownVotes\":%" PRId64 ",\"universeId\":%" PRId64
		               ",\"name\":",
		               g->upvotes, g->downvotes, g->universe_id) != 0 ||
		    buf_json_str_empty(&b, g->title) != 0 ||
		    buf_printf(&b,
		               ",\"placeId\":%" PRId64 ",\"playerCount\":%" PRId64 ",\"imageToken\":\"T_%" PRId64
		               "\",\"isSponsored\":false,\"nativeAdData\":\"\",\"isShowSponsoredLabel\":false,"
		               "\"price\":null,\"analyticsIdentifier\":null,\"gameDescription\":",
		               g->place_id, g->playing, g->place_id) != 0 ||
		    buf_json_str_empty(&b, g->description) != 0 || buf_puts(&b, ",\"genre\":") != 0 ||
		    buf_json_str_empty(&b, g->genre) != 0 || hw_buf_append_u8(&b, '}') != 0) {
			rc = -1;
			break;
		}
		emitted++;
	}
	if (rc == 0 && buf_puts(&b, "],\"nextPaginationKey\":null}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_omni_recommendations(hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	if (gcount > 12) gcount = 12;

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"pageType\":\"Home\",\"requestId\":\"hw-omni-v1\",\"sorts\":["
	                      "{\"topic\":\"Trending Classics\",\"topicId\":100000001,\"treatmentType\":\"Carousel\","
	                      "\"recommendationList\":[");
	for (size_t i = 0; rc == 0 && i < gcount; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b, "{\"contentType\":\"Game\",\"contentId\":%" PRId64 ",\"contentStringId\":\"%" PRId64 "\"}",
		               games[i].universe_id, games[i].universe_id) != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0) {
		rc = buf_puts(&b, "],\"nextPageTreatmentType\":null,\"numberOfRows\":1}],\"contentMetadata\":{\"Game\":{");
	}
	for (size_t i = 0; rc == 0 && i < gcount; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		const compat_game *g = &games[i];
		if (buf_printf(&b, "\"%" PRId64 "\":{\"universeId\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"name\":",
		               g->universe_id, g->universe_id, g->place_id) != 0 ||
		    buf_json_str_empty(&b, g->title) != 0 ||
		    buf_printf(&b,
		               ",\"playerCount\":%" PRId64 ",\"totalUpVotes\":%" PRId64 ",\"totalDownVotes\":%" PRId64
		               ",\"nativeAdData\":\"\",\"isSponsored\":false}",
		               g->playing, g->upvotes, g->downvotes) != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "}},\"nextPageToken\":null,\"isSessionExpired\":false}") == 0) {
		rc = resp_send_json(resp, 200, &b, is_head);
	} else {
		rc = -1;
	}
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_universe_places(int64_t universe_id, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	compat_game g;
	find_or_synth_game(games, gcount, universe_id, &g);
	free(games);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":["
	               "{\"id\":%" PRId64 ",\"universeId\":%" PRId64 ",\"name\":",
	               g.place_id, g.universe_id) != 0 ||
	    buf_json_str_empty(&b, g.title) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
	    buf_json_str_empty(&b, g.description) != 0 || buf_puts(&b, "}]}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_universe_by_id(int64_t universe_id, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	compat_game g;
	find_or_synth_game(games, gcount, universe_id, &g);
	free(games);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"id\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"name\":", g.universe_id, g.place_id) != 0 ||
	    buf_json_str_empty(&b, g.title) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
	    buf_json_str_empty(&b, g.description) != 0 ||
	    buf_puts(&b, ",\"creatorType\":\"User\",\"creatorTargetId\":") != 0 ||
	    buf_printf(&b, "%" PRId64, g.creator_id) != 0 || buf_puts(&b, ",\"creatorName\":") != 0 ||
	    buf_json_str_empty(&b, g.creator) != 0 ||
	    buf_puts(&b, ",\"isActive\":true,\"privacyType\":\"Public\",\"isArchived\":false}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_user_games_v2(int64_t user_id, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[");
	size_t emitted = 0;
	for (size_t i = 0; rc == 0 && i < gcount; i++) {
		const compat_game *g = &games[i];
		if (g->creator_id != user_id && user_id != 1) continue;
		if (emitted > 0) rc |= buf_puts(&b, ",");
		rc |= buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", g->universe_id);
		rc |= buf_json_str_empty(&b, g->title);
		rc |= buf_puts(&b, ",\"description\":");
		rc |= buf_json_str_empty(&b, g->description);
		rc |= buf_printf(&b,
		                 ",\"creator\":{\"id\":%" PRId64 ",\"type\":\"User\"},\"rootPlace\":{\"id\":%" PRId64
		                 ",\"type\":\"Place\"},\"created\":\"2006-02-27T21:06:40.3Z\","
		                 "\"updated\":\"2026-12-24T00:00:00Z\",\"placeVisits\":%" PRId64 "}",
		                 g->creator_id, g->place_id, g->visits);
		emitted++;
		if (emitted >= 10) break;
	}
	free(games);
	rc |= buf_puts(&b, "]}");
	if (rc == 0) rc = resp_send_json(resp, 200, &b, is_head);
	hw_buf_free(&b);
	return rc;
}

// ---- Endpoint handlers: Avatar ----------------------------------------------------------------

static int str_contains_ci_span(const char *start, const char *end, const char *needle) {
	if (!start || !end || !needle || !needle[0] || end <= start) return 0;
	size_t span = (size_t)(end - start);
	size_t nlen = strlen(needle);
	if (nlen > span) return 0;
	for (size_t off = 0; off <= span - nlen; off++) {
		size_t i = 0;
		while (i < nlen && tolower((unsigned char)start[off + i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static int classify_wearing_asset_type(const char *start, const char *end) {
	if (!start || !end || end <= start) return 8;
	const char *fields[2] = {"\"assetType\"", "\"category\""};
	for (int fi = 0; fi < 2; fi++) {
		const char *fld = strstr(start, fields[fi]);
		if (!fld || fld >= end) continue;
		const char *fend = fld + strlen(fields[fi]);
		while (fend < end && (*fend == ' ' || *fend == '\t' || *fend == ':')) fend++;
		const char *val_end = end;
		if (fend < end && *fend == '{') {
			const char *close_b = strchr(fend, '}');
			if (close_b && close_b < val_end) val_end = close_b;
		} else {
			const char *comma = strchr(fend, ',');
			if (comma && comma < val_end) val_end = comma;
		}
		if (str_contains_ci_span(fend, val_end, "hair")) return 41;
		if (str_contains_ci_span(fend, val_end, "t-shirt") || str_contains_ci_span(fend, val_end, "tshirt")) return 2;
		if (str_contains_ci_span(fend, val_end, "shirt")) return 11;
		if (str_contains_ci_span(fend, val_end, "pants")) return 12;
		if (str_contains_ci_span(fend, val_end, "faceaccessory")) return 42;
		if (str_contains_ci_span(fend, val_end, "neckaccessory")) return 43;
		if (str_contains_ci_span(fend, val_end, "shoulderaccessory")) return 44;
		if (str_contains_ci_span(fend, val_end, "frontaccessory")) return 45;
		if (str_contains_ci_span(fend, val_end, "backaccessory")) return 46;
		if (str_contains_ci_span(fend, val_end, "waistaccessory")) return 47;
		if (str_contains_ci_span(fend, val_end, "face")) return 18;
		if (str_contains_ci_span(fend, val_end, "head")) return 17;
		if (str_contains_ci_span(fend, val_end, "torso")) return 27;
		if (str_contains_ci_span(fend, val_end, "rightarm")) return 28;
		if (str_contains_ci_span(fend, val_end, "leftarm")) return 29;
		if (str_contains_ci_span(fend, val_end, "leftleg")) return 30;
		if (str_contains_ci_span(fend, val_end, "rightleg")) return 31;
	}
	return 8;
}

static int compat_append_user_emotes(compat_state *st, int64_t uid, hw_buf *b) {
	compat_user_emotes copy;
	memset(&copy, 0, sizeof(copy));
	if (st && uid > 0) {
		pthread_rwlock_rdlock(&st->lock);
		for (size_t i = 0; i < st->user_emotes_count; i++) {
			if (st->user_emotes[i].user_id == uid) {
				copy = st->user_emotes[i];
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
	}
	if (hw_buf_append_u8(b, '[') != 0) return -1;
	for (size_t i = 0; i < copy.count; i++) {
		if (i > 0 && hw_buf_append_u8(b, ',') != 0) return -1;
		if (buf_printf(b, "{\"assetId\":%" PRId64 ",\"assetName\":", copy.slots[i].asset_id) != 0 ||
		    buf_json_str_empty(b, copy.slots[i].asset_name) != 0 ||
		    buf_printf(b, ",\"position\":%d}", copy.slots[i].position) != 0) {
			return -1;
		}
	}
	return hw_buf_append_u8(b, ']');
}

static int compat_append_avatar_from_pg_ex(compat_state *st, int64_t uid, int gender_override, hw_buf *b,
                                           int is_fetch_format) {
	const char *rig = "R15";
	const char *colors = "{\"headColorId\":194,\"torsoColorId\":194,\"rightArmColorId\":194,"
	                     "\"leftArmColorId\":194,\"rightLegColorId\":194,\"leftLegColorId\":194}";
	const char *scales =
	    "{\"height\":1.0,\"width\":1.0,\"head\":1.0,\"depth\":1.0,\"proportion\":0.0,\"bodyType\":0.0}";
	const char *wearing = "[]";
	int gender = (gender_override >= 0 && gender_override <= 2) ? gender_override : 0;
	int is_guest = (uid < 0) ? 1 : 0;
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int got_row = 0;
	if (st && st->pg && uid > 0) {
		char uid_s[32];
		snprintf(uid_s, sizeof(uid_s), "%" PRId64, uid);
		const char *params[1] = {uid_s};
		if (compat_pg_exec(st->pg,
		                   "SELECT v.rig_type, v.body_colors_json, v.scales_json, v.wearing_json, "
		                   "       COALESCE(a.guest_gender, 0)::text, COALESCE(a.is_guest, FALSE)::text "
		                   "FROM roblox_accounts a "
		                   "LEFT JOIN roblox_avatars v ON v.account_id = a.account_id "
		                   "WHERE a.account_id = $1::bigint LIMIT 1",
		                   1, params, &res) == 0 &&
		    res.row_count == 1 && res.rows[0].col_count >= 6) {
			if (res.rows[0].cols[0] && res.rows[0].cols[0][0]) rig = res.rows[0].cols[0];
			if (res.rows[0].cols[1] && res.rows[0].cols[1][0]) colors = res.rows[0].cols[1];
			if (res.rows[0].cols[2] && res.rows[0].cols[2][0]) scales = res.rows[0].cols[2];
			if (res.rows[0].cols[3] && res.rows[0].cols[3][0]) wearing = res.rows[0].cols[3];
			if (gender_override < 0 && res.rows[0].cols[4] && res.rows[0].cols[4][0]) {
				gender = (int)strtol(res.rows[0].cols[4], NULL, 10);
			}
			if (res.rows[0].cols[5] && (res.rows[0].cols[5][0] == 't' || res.rows[0].cols[5][0] == '1')) {
				is_guest = 1;
			}
			got_row = 1;
		}
	}

	// Build asset list: classic Guests (Classic/Boy/Girl) or signed-in user's wearing_json / starter look.
	const char *fetch_assets = NULL;
	const char *avatar_assets = NULL;
	char parsed_fetch_assets[1024];
	parsed_fetch_assets[0] = '\0';
	if (is_guest) {
		rig = "R6";
		colors = "{\"headColorId\":1,\"torsoColorId\":26,\"rightArmColorId\":26,"
		         "\"leftArmColorId\":26,\"rightLegColorId\":26,\"leftLegColorId\":26}";
		if (gender == 1) {
			fetch_assets = "[{\"assetId\":8561741,\"assetTypeId\":11},{\"assetId\":48474313,\"assetTypeId\":8}]";
			avatar_assets =
			    "[{\"id\":8561741,\"name\":\"Guest Shirt\",\"assetType\":{\"id\":11,\"name\":\"Shirt\"}},"
			    "{\"id\":48474313,\"name\":\"ROBLOX 'R' Baseball Cap\",\"assetType\":{\"id\":8,\"name\":\"Hat\"}}]";
		} else if (gender == 2) {
			fetch_assets = "[{\"assetId\":8561741,\"assetTypeId\":11},{\"assetId\":48474294,\"assetTypeId\":41}]";
			avatar_assets =
			    "[{\"id\":8561741,\"name\":\"Guest Shirt\",\"assetType\":{\"id\":11,\"name\":\"Shirt\"}},"
			    "{\"id\":48474294,\"name\":\"ROBLOX Girl - Hair\",\"assetType\":{\"id\":41,\"name\":\"HairAccessory\"}}]";
		} else {
			fetch_assets = "[{\"assetId\":8561741,\"assetTypeId\":11}]";
			avatar_assets = "[{\"id\":8561741,\"name\":\"Guest Shirt\",\"assetType\":{\"id\":11,\"name\":\"Shirt\"}}]";
		}
	} else {
		const char *starter_assets = (gender == 2) ? "[{\"assetId\":62724852,\"assetTypeId\":41},"
		                                             "{\"assetId\":144076436,\"assetTypeId\":11},"
		                                             "{\"assetId\":144076511,\"assetTypeId\":12}]"
		                                           : "[{\"assetId\":63690008,\"assetTypeId\":41},"
		                                             "{\"assetId\":144076358,\"assetTypeId\":11},"
		                                             "{\"assetId\":144076760,\"assetTypeId\":12}]";
		if (is_fetch_format && wearing && wearing[0] == '[' && strcmp(wearing, "[]") != 0) {
			size_t out_len = 0;
			int first = 1;
			out_len += (size_t)snprintf(parsed_fetch_assets + out_len, sizeof(parsed_fetch_assets) - out_len, "[");
			const char *scan = wearing;
			while (*scan && out_len + 48 < sizeof(parsed_fetch_assets)) {
				const char *kp = strstr(scan, "\"id\"");
				if (!kp) break;
				kp += 4;
				while (*kp && (*kp == ' ' || *kp == ':' || *kp == '\t')) kp++;
				char *endp = NULL;
				int64_t aid = strtoll(kp, &endp, 10);
				if (endp == kp || aid <= 0) {
					scan = kp + 1;
					continue;
				}
				int atype = 8;
				if (aid == 144076436 || aid == 144076358 || aid == 8561741)
					atype = 11;
				else if (aid == 144076511 || aid == 144076760)
					atype = 12;
				else if (aid == 62724852 || aid == 62234425 || aid == 63690008 || aid == 48474294)
					atype = 41;
				else if (aid == 48474313)
					atype = 8;
				else {
					const char *obj_end = strchr(endp, '}');
					if (obj_end) {
						atype = classify_wearing_asset_type(endp, obj_end);
					}
				}
				out_len += (size_t)snprintf(parsed_fetch_assets + out_len, sizeof(parsed_fetch_assets) - out_len,
				                            "%s{\"assetId\":%" PRId64 ",\"assetTypeId\":%d}", first ? "" : ",", aid,
				                            atype);
				first = 0;
				scan = endp;
			}
			if (!first && out_len + 2 < sizeof(parsed_fetch_assets)) {
				parsed_fetch_assets[out_len++] = ']';
				parsed_fetch_assets[out_len] = '\0';
				fetch_assets = parsed_fetch_assets;
			}
		}
		if (!fetch_assets) fetch_assets = starter_assets;
		avatar_assets = wearing;
	}
	int rc = 0;
	if (is_fetch_format) {
		// Match the server's R6 template rig so equipped tools raise Right Shoulder automatically.
		rc = (buf_puts(b, "{\"resolvedAvatarType\":\"R6\"") == 0 &&
		      buf_puts(b, ",\"equippedGearVersionIds\":[],\"backpackGearVersionIds\":[],"
		                  "\"assetAndAssetTypeIds\":") == 0 &&
		      buf_puts(b, fetch_assets) == 0 && buf_puts(b, ",\"animationAssetIds\":{},\"bodyColors\":") == 0 &&
		      buf_puts(b, colors) == 0 && buf_puts(b, ",\"scales\":") == 0 && buf_puts(b, scales) == 0 &&
		      buf_puts(b, ",\"emotes\":") == 0 && compat_append_user_emotes(st, uid, b) == 0 &&
		      hw_buf_append_u8(b, '}') == 0)
		         ? 0
		         : -1;
	} else {
		rc = (buf_puts(b, "{\"scales\":") == 0 && buf_puts(b, scales) == 0 &&
		      buf_puts(b, ",\"playerAvatarType\":") == 0 && buf_json_str_empty(b, rig) == 0 &&
		      buf_puts(b, ",\"bodyColors\":") == 0 && buf_puts(b, colors) == 0 && buf_puts(b, ",\"assets\":") == 0 &&
		      buf_puts(b, avatar_assets) == 0 &&
		      buf_puts(b, ",\"defaultShirtApplied\":false,\"defaultPantsApplied\":false,\"emotes\":") == 0 &&
		      compat_append_user_emotes(st, uid, b) == 0 && hw_buf_append_u8(b, '}') == 0)
		         ? 0
		         : -1;
	}
	if (got_row) compat_pg_result_free(&res);
	return rc;
}

static int handle_emotes_set_all(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);

	compat_emote_slot by_pos[COMPAT_MAX_EMOTE_SLOTS];
	memset(by_pos, 0, sizeof(by_pos));

	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		const char *body = (const char *)req->body;
		size_t blen = req->body_len;
		const char *end = body + blen;
		const char *arr = NULL;
		if (json_find_key_val(body, blen, "emotes", &arr) && arr < end && *arr == '[') {
			const char *p = arr + 1;
			while (p < end && *p != ']') {
				while (p < end && *p != '{' && *p != ']') p++;
				if (p >= end || *p == ']') break;
				const char *obj_start = p;
				int depth = 0;
				int in_str = 0;
				while (p < end) {
					if (*p == '"' && (p == obj_start || *(p - 1) != '\\')) {
						in_str = !in_str;
					} else if (!in_str) {
						if (*p == '{')
							depth++;
						else if (*p == '}') {
							depth--;
							if (depth == 0) {
								p++;
								break;
							}
						}
					}
					p++;
				}
				size_t olen = (size_t)(p - obj_start);
				int64_t aid = 0;
				if (!json_extract_i64(obj_start, olen, "assetId", &aid) || aid <= 0) continue;
				int64_t pos = 0;
				if (!json_extract_i64(obj_start, olen, "position", &pos)) {
					(void)json_extract_i64(obj_start, olen, "slot", &pos);
				}
				if (pos < 1 || pos > (int64_t)COMPAT_MAX_EMOTE_SLOTS) {
					for (size_t s = 0; s < COMPAT_MAX_EMOTE_SLOTS; s++) {
						if (by_pos[s].asset_id == 0) {
							pos = (int64_t)(s + 1);
							break;
						}
					}
				}
				if (pos < 1 || pos > (int64_t)COMPAT_MAX_EMOTE_SLOTS) continue;
				compat_emote_slot *slot = &by_pos[pos - 1];
				slot->position = (int)pos;
				slot->asset_id = aid;
				slot->asset_name[0] = '\0';
				if (!json_extract_str(obj_start, olen, "assetName", slot->asset_name, sizeof(slot->asset_name))) {
					(void)json_extract_str(obj_start, olen, "name", slot->asset_name, sizeof(slot->asset_name));
				}
				if (!slot->asset_name[0]) {
					snprintf(slot->asset_name, sizeof(slot->asset_name), "Emote #%" PRId64, aid);
				}
			}
		} else {
			for (size_t s = 0; s < COMPAT_MAX_EMOTE_SLOTS; s++) {
				char key[4];
				snprintf(key, sizeof(key), "%zu", s + 1);
				int64_t aid = 0;
				if (json_extract_i64(body, blen, key, &aid) && aid > 0) {
					by_pos[s].position = (int)(s + 1);
					by_pos[s].asset_id = aid;
					snprintf(by_pos[s].asset_name, sizeof(by_pos[s].asset_name), "Emote #%" PRId64, aid);
				}
			}
		}
	}

	compat_user_emotes next;
	memset(&next, 0, sizeof(next));
	next.user_id = u.id;
	for (size_t s = 0; s < COMPAT_MAX_EMOTE_SLOTS; s++) {
		if (by_pos[s].asset_id > 0) {
			next.slots[next.count++] = by_pos[s];
		}
	}

	pthread_rwlock_wrlock(&st->lock);
	size_t idx = st->user_emotes_count;
	for (size_t i = 0; i < st->user_emotes_count; i++) {
		if (st->user_emotes[i].user_id == u.id) {
			idx = i;
			break;
		}
	}
	if (idx == st->user_emotes_count) {
		if (st->user_emotes_count < COMPAT_MAX_USER_EMOTES) {
			st->user_emotes_count++;
		} else {
			idx = 0;
		}
	}
	st->user_emotes[idx] = next;
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = (buf_puts(&b, "{\"success\":true,\"emotes\":") == 0 && compat_append_user_emotes(st, u.id, &b) == 0 &&
	          hw_buf_append_u8(&b, '}') == 0)
	             ? resp_send_json(resp, 200, &b, is_head)
	             : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_avatar_self(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	hw_buf b;
	hw_buf_init(&b);
	int rc = compat_append_avatar_from_pg_ex(st, u.id, -1, &b, 0) == 0 ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_avatar_rules(hw_app_http_resp *resp, int is_head) {
	static const char RULES_JSON[] =
	    "{\"playerAvatarTypes\":[\"R6\",\"R15\"],"
	    "\"scales\":{\"height\":{\"min\":0.9,\"max\":1.05,\"increment\":0.01},"
	    "\"width\":{\"min\":0.7,\"max\":1.0,\"increment\":0.01},"
	    "\"head\":{\"min\":0.95,\"max\":1.0,\"increment\":0.01},"
	    "\"proportion\":{\"min\":0.0,\"max\":1.0,\"increment\":0.01},"
	    "\"bodyType\":{\"min\":0.0,\"max\":1.0,\"increment\":0.01}},"
	    "\"wearableAssetTypes\":["
	    "{\"maxNumber\":3,\"id\":8,\"name\":\"Hat\"},"
	    "{\"maxNumber\":1,\"id\":11,\"name\":\"Shirt\"},"
	    "{\"maxNumber\":1,\"id\":12,\"name\":\"Pants\"},"
	    "{\"maxNumber\":1,\"id\":18,\"name\":\"Face\"},"
	    "{\"maxNumber\":10,\"id\":41,\"name\":\"HairAccessory\"}],"
	    "\"bodyColorsPalette\":["
	    "{\"brickColorId\":24,\"hexColor\":\"#F5CD30\",\"name\":\"Bright yellow\"},"
	    "{\"brickColorId\":23,\"hexColor\":\"#0D69AC\",\"name\":\"Bright blue\"},"
	    "{\"brickColorId\":119,\"hexColor\":\"#A4BD47\",\"name\":\"Br. yellowish green\"}],"
	    "\"basicBodyColorsPalette\":["
	    "{\"brickColorId\":24,\"hexColor\":\"#F5CD30\",\"name\":\"Bright yellow\"},"
	    "{\"brickColorId\":23,\"hexColor\":\"#0D69AC\",\"name\":\"Bright blue\"},"
	    "{\"brickColorId\":119,\"hexColor\":\"#A4BD47\",\"name\":\"Br. yellowish green\"}],"
	    "\"minimumDeltaEBodyColorDifference\":11.4,"
	    "\"proportionsAndBodyTypeEnabledForUser\":true,"
	    "\"defaultClothingAssetLists\":{\"defaultShirtAssetIds\":[144076358],\"defaultPantsAssetIds\":[144076760]},"
	    "\"bundlesEnabledForUser\":true,\"emotesEnabledForUser\":true}";
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, RULES_JSON) == 0 ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_avatar(compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = compat_append_avatar_from_pg_ex(st, uid, -1, &b, 0) == 0 ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_currently_wearing(const compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	int got_pg = 0;
	if (st && st->pg && uid > 0) {
		char uid_buf[32];
		snprintf(uid_buf, sizeof(uid_buf), "%" PRId64, uid);
		const char *params[1] = {uid_buf};
		hw_app_pg_result res = {0};
		if (compat_pg_exec(
		        st->pg, "SELECT COALESCE(wearing_json, '[]') FROM roblox_avatars WHERE account_id = $1::bigint LIMIT 1",
		        1, params, &res) == 0 &&
		    res.row_count == 1 && res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
			const char *wj = res.rows[0].cols[0];
			rc = buf_puts(&b, "{\"assetIds\":[");
			int first = 1;
			const char *p = wj;
			while (rc == 0 && *p) {
				while (*p && (*p < '0' || *p > '9')) p++;
				if (!*p) break;
				long long aid = strtoll(p, (char **)&p, 10);
				if (aid > 1000) {
					rc |= buf_printf(&b, "%s%lld", first ? "" : ",", aid);
					first = 0;
				}
			}
			rc |= buf_puts(&b, "]}");
			got_pg = 1;
		}
		compat_pg_result_free(&res);
	}
	if (!got_pg) {
		rc = buf_puts(&b, "{\"assetIds\":[63690008,144076358,144076760]}");
	}
	if (rc == 0) rc = resp_send_json(resp, 200, &b, is_head);
	hw_buf_free(&b);
	return rc;
}

static int handle_avatar_fetch(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	int64_t uid = u.id;
	int gender_override = -1;
	char qbuf[32] = {0};
	if (query_get_param(req->query, "userId", qbuf, sizeof(qbuf)) && qbuf[0]) {
		int64_t parsed = strtoll(qbuf, NULL, 10);
		if (parsed != 0) uid = parsed;
	}
	if (query_get_param(req->query, "gender", qbuf, sizeof(qbuf)) && qbuf[0]) {
		int g = (int)strtol(qbuf, NULL, 10);
		if (g >= 0 && g <= 2) gender_override = g;
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = compat_append_avatar_from_pg_ex(st, uid, gender_override, &b, 1) == 0
	             ? resp_send_json(resp, 200, &b, is_head)
	             : -1;
	hw_buf_free(&b);
	return rc;
}

static int compat_append_account_avatar_url(compat_state *st, const hw_app_http_req *req, int64_t account_id,
                                            hw_buf *out) {
	int wrote = 0;
	int is_guest = (account_id < 0) ? 1 : 0;
	int guest_gender = 0;
	if (st && st->pg && account_id > 0) {
		char uid_s[32];
		snprintf(uid_s, sizeof(uid_s), "%" PRId64, account_id);
		const char *p[1] = {uid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(st->pg,
		                   "SELECT COALESCE(avatar_url, ''), COALESCE(is_guest, FALSE)::text, "
		                   "       COALESCE(guest_gender, 0)::text "
		                   "FROM roblox_accounts WHERE account_id = $1::bigint LIMIT 1",
		                   1, p, &res) == 0 &&
		    res.row_count == 1) {
			if (res.rows[0].cols[1] && (res.rows[0].cols[1][0] == 't' || res.rows[0].cols[1][0] == '1')) {
				is_guest = 1;
			}
			if (res.rows[0].cols[2] && res.rows[0].cols[2][0]) {
				guest_gender = (int)strtol(res.rows[0].cols[2], NULL, 10);
			}
			if (res.rows[0].cols[0] && res.rows[0].cols[0][0]) {
				const char *raw = res.rows[0].cols[0];
				if (strncmp(raw, "data:", 5) == 0) {
					// WebClient.wasm ContentProvider rejects data: URIs; resolve a real HTTPS PNG thumbnail.
					const char *thumb_path = "/thumbs/guest-classic.png";
					hw_app_pg_result ares;
					memset(&ares, 0, sizeof(ares));
					if (compat_pg_exec(st->pg,
					                   "SELECT COALESCE(wearing_json, '') FROM roblox_avatars "
					                   "WHERE account_id = $1::bigint LIMIT 1",
					                   1, p, &ares) == 0 &&
					    ares.row_count == 1 && ares.rows[0].cols[0]) {
						const char *wj = ares.rows[0].cols[0];
						if (strstr(wj, "62724852") || strstr(wj, "144076436")) {
							thumb_path = "/thumbs/preset-girl.png";
						} else if (strstr(wj, "63690008") || strstr(wj, "144076760")) {
							thumb_path = "/thumbs/preset-boy.png";
						}
					}
					compat_pg_result_free(&ares);
					char abs_url[512];
					compat_abs_thumb_url(req, thumb_path, abs_url, sizeof(abs_url));
					if (buf_json_str_empty(out, abs_url) != 0) {
						compat_pg_result_free(&res);
						return -1;
					}
					wrote = 1;
				} else if (raw[0] != '/' || raw[1] == '/') {
					if (buf_json_str_empty(out, raw) != 0) {
						compat_pg_result_free(&res);
						return -1;
					}
					wrote = 1;
				} else {
					char abs_url[2200];
					compat_abs_thumb_url(req, raw, abs_url, sizeof(abs_url));
					if (buf_json_str_empty(out, abs_url) != 0) {
						compat_pg_result_free(&res);
						return -1;
					}
					wrote = 1;
				}
			}
		}
		compat_pg_result_free(&res);
	}
	if (!wrote) {
		const char *fallback = "/thumbs/avatar-default.png";
		if (is_guest) {
			if (guest_gender == 1)
				fallback = "/thumbs/guest-boy.png";
			else if (guest_gender == 2)
				fallback = "/thumbs/guest-girl.png";
			else
				fallback = "/thumbs/guest-classic.png";
		}
		char abs_url[512];
		compat_abs_thumb_url(req, fallback, abs_url, sizeof(abs_url));
		return buf_json_str_empty(out, abs_url);
	}
	return 0;
}

static int handle_thumbnails_user_avatars(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                          int is_head) {
	char csv[512] = {0};
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t count = 0;
	if (query_get_param(req->query, "userIds", csv, sizeof(csv)) && csv[0]) {
		count = parse_signed_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < count; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b, "{\"targetId\":%" PRId64 ",\"state\":\"Completed\",\"imageUrl\":", ids[i]) != 0 ||
		    compat_append_account_avatar_url(st, req, ids[i], &b) != 0 || buf_puts(&b, ",\"version\":\"TN3\"}") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

// ---- Endpoint handlers: Catalog & Groups ------------------------------------------------------

static const compat_catalog_item *find_catalog_item(int64_t id) {
	size_t n = sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]);
	for (size_t i = 0; i < n; i++) {
		if (CATALOG_ITEMS[i].id == id) return &CATALOG_ITEMS[i];
	}
	return NULL;
}

static int append_catalog_detail(hw_buf *b, int64_t id, const char *item_type) {
	const compat_catalog_item *it = find_catalog_item(id);
	char synth_name[64];
	const char *name = it ? it->name : synth_name;
	if (!it) snprintf(synth_name, sizeof(synth_name), "Catalog Item #%" PRId64, id);
	const char *desc = it ? it->description : "Classic catalog item on holyWisp.";
	const char *creator = it ? it->creator_name : "Roblox";
	int64_t creator_id = it ? it->creator_id : 1;
	int asset_type = it ? it->asset_type : 8;
	int64_t price = it ? it->price : 100;
	int64_t favs = it ? it->favorite_count : 1000;
	const char *itype = (item_type && item_type[0]) ? item_type : "Asset";

	if (buf_printf(b, "{\"id\":%" PRId64 ",\"itemType\":", id) != 0 || buf_json_str_empty(b, itype) != 0 ||
	    buf_printf(b, ",\"assetType\":%d,\"name\":", asset_type) != 0 || buf_json_str_empty(b, name) != 0 ||
	    buf_puts(b, ",\"description\":") != 0 || buf_json_str_empty(b, desc) != 0 ||
	    buf_printf(b,
	               ",\"productId\":%" PRId64 ",\"itemStatus\":[],\"itemRestrictions\":[],"
	               "\"creatorHasVerifiedBadge\":true,\"creatorType\":\"User\",\"creatorTargetId\":%" PRId64
	               ",\"creatorName\":",
	               id, creator_id) != 0 ||
	    buf_json_str_empty(b, creator) != 0 ||
	    buf_printf(b,
	               ",\"price\":%" PRId64 ",\"lowestPrice\":%" PRId64 ",\"favoriteCount\":%" PRId64
	               ",\"offSaleDeadline\":null}",
	               price, price, favs) != 0) {
		return -1;
	}
	return 0;
}

static int handle_catalog_items_details(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (req->method && strcasecmp(req->method, "GET") != 0 && strcasecmp(req->method, "HEAD") != 0 &&
	    strcasecmp(req->method, "POST") != 0) {
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	int64_t ids[COMPAT_MAX_BATCH_REQ];
	size_t id_count = 0;

	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		const char *p = (const char *)req->body;
		const char *end = p + req->body_len;
		while (p < end && id_count < COMPAT_MAX_BATCH_REQ) {
			const char *val = NULL;
			if (!json_find_key_val(p, (size_t)(end - p), "id", &val)) break;
			const char *s = val;
			while (val < end && *val >= '0' && *val <= '9') val++;
			int64_t id = 0;
			if (val > s && parse_i64_slice(s, (size_t)(val - s), &id) == 0 && id > 0) ids[id_count++] = id;
			p = (val > s) ? val : s + 1;
		}
	}
	if (id_count == 0) {
		char csv[256] = {0};
		if (query_get_param(req->query, "ids", csv, sizeof(csv))) {
			id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_REQ);
		}
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	if (rc == 0) {
		if (id_count > 0) {
			for (size_t i = 0; i < id_count; i++) {
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (append_catalog_detail(&b, ids[i], "Asset") != 0) {
					rc = -1;
					break;
				}
			}
		} else {
			size_t n = sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]);
			for (size_t i = 0; i < n; i++) {
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (append_catalog_detail(&b, CATALOG_ITEMS[i].id, "Asset") != 0) {
					rc = -1;
					break;
				}
			}
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_search_items(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char kw[128] = {0};
	query_get_param(req->query, "keyword", kw, sizeof(kw));
	int limit = query_get_limit(req->query, 30, 120);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"keyword\":") != 0 || buf_json_str(&b, kw[0] ? kw : NULL) != 0 ||
	    buf_puts(&b, ",\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}

	size_t n = sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]);
	int emitted = 0;
	for (size_t i = 0; i < n && emitted < limit; i++) {
		if (!str_icontains(CATALOG_ITEMS[i].name, kw) && !str_icontains(CATALOG_ITEMS[i].description, kw)) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b, "{\"id\":%" PRId64 ",\"itemType\":\"Asset\"}", CATALOG_ITEMS[i].id) != 0) {
			rc = -1;
			break;
		}
		emitted++;
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_group_by_id(const compat_state *st, int64_t gid, hw_app_http_resp *resp, int is_head) {
	if (!st || !st->pg || gid <= 0) {
		return resp_send_roblox_error(resp, 404, 1, "Group is invalid or does not exist.", 0, 0, NULL, is_head);
	}
	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	const char *params[1] = {gid_s};
	hw_app_pg_result res = {0};
	if (compat_pg_exec(st->pg,
	                   "SELECT g.group_id, g.name, g.description, g.owner_id, oa.account_name, "
	                   "       g.shout_body, g.shout_updated_at, g.public_entry, "
	                   "       (SELECT COUNT(*) FROM roblox_group_members gm WHERE gm.group_id = g.group_id) "
	                   "FROM roblox_groups g JOIN roblox_accounts oa ON oa.account_id = g.owner_id "
	                   "WHERE g.group_id = $1::bigint LIMIT 1",
	                   1, params, &res) != 0) {
		compat_pg_result_free(&res);
		return resp_send_roblox_error(resp, 503, 0, "Storage unavailable.", 0, 0, NULL, is_head);
	}
	if (res.row_count != 1 || res.rows[0].col_count < 9) {
		compat_pg_result_free(&res);
		return resp_send_roblox_error(resp, 404, 1, "Group is invalid or does not exist.", 0, 0, NULL, is_head);
	}
	const char *gname = res.rows[0].cols[1] ? res.rows[0].cols[1] : "";
	const char *gdesc = res.rows[0].cols[2] ? res.rows[0].cols[2] : "";
	int64_t owner_id = res.rows[0].cols[3] ? strtoll(res.rows[0].cols[3], NULL, 10) : 0;
	const char *oname = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
	const char *shout = res.rows[0].cols[5] ? res.rows[0].cols[5] : "";
	int64_t shout_at = res.rows[0].cols[6] ? strtoll(res.rows[0].cols[6], NULL, 10) : 0;
	int pub = (res.rows[0].cols[7] && res.rows[0].cols[7][0] == 't') ? 1 : 0;
	int64_t mcnt = res.rows[0].cols[8] ? strtoll(res.rows[0].cols[8], NULL, 10) : 0;

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", gid) != 0 || buf_json_str_empty(&b, gname) != 0 ||
	    buf_puts(&b, ",\"description\":") != 0 || buf_json_str_empty(&b, gdesc) != 0 ||
	    buf_printf(&b, ",\"owner\":{\"hasVerifiedBadge\":false,\"userId\":%" PRId64 ",\"username\":", owner_id) != 0 ||
	    buf_json_str_empty(&b, oname) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
	    buf_json_str_empty(&b, oname) != 0 || buf_puts(&b, "},\"shout\":") != 0) {
		rc = -1;
	} else if (shout[0]) {
		if (buf_puts(&b, "{\"body\":") != 0 || buf_json_str_empty(&b, shout) != 0 ||
		    buf_printf(&b, ",\"updated\":%" PRId64 "}", shout_at) != 0) {
			rc = -1;
		}
	} else if (buf_puts(&b, "null") != 0) {
		rc = -1;
	}
	if (rc == 0 && buf_printf(&b,
	                          ",\"memberCount\":%" PRId64
	                          ",\"isBuildersClubOnly\":false,\"publicEntryAllowed\":%s,\"hasVerifiedBadge\":false}",
	                          mcnt, pub ? "true" : "false") == 0) {
		rc = resp_send_json(resp, 200, &b, is_head);
	} else {
		rc = -1;
	}
	compat_pg_result_free(&res);
	hw_buf_free(&b);
	return rc;
}

static int handle_group_roles_v1(const compat_state *st, int64_t gid, hw_app_http_resp *resp, int is_head) {
	if (gid <= 0) {
		return resp_send_roblox_error(resp, 404, 1, "Group is invalid or does not exist.", 0, 0, NULL, is_head);
	}
	if (!st || !st->pg) {
		char json[384];
		snprintf(json, sizeof(json),
		         "{\"groupId\":%" PRId64 ",\"roles\":["
		         "{\"id\":0,\"name\":\"Guest\",\"description\":\"\",\"rank\":0,\"memberCount\":0},"
		         "{\"id\":1,\"name\":\"Member\",\"description\":\"\",\"rank\":1,\"memberCount\":0},"
		         "{\"id\":255,\"name\":\"Owner\",\"description\":\"\",\"rank\":255,\"memberCount\":1}]}",
		         gid);
		return resp_send_static_json(resp, 200, json, is_head);
	}
	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
	const char *gparams[1] = {gid_s};
	hw_app_pg_result gres = {0};
	if (compat_pg_exec(st->pg, "SELECT 1 FROM roblox_groups WHERE group_id = $1::bigint LIMIT 1", 1, gparams, &gres) !=
	    0) {
		compat_pg_result_free(&gres);
		return resp_send_roblox_error(resp, 503, 0, "Storage unavailable.", 0, 0, NULL, is_head);
	}
	int exists = (gres.row_count == 1);
	compat_pg_result_free(&gres);
	if (!exists) {
		return resp_send_roblox_error(resp, 404, 1, "Group is invalid or does not exist.", 0, 0, NULL, is_head);
	}

	hw_app_pg_result res = {0};
	if (compat_pg_exec(st->pg,
	                   "SELECT r.role_id, r.name, r.rank, r.description, "
	                   "       (SELECT COUNT(*) FROM roblox_group_members m WHERE m.role_id = r.role_id) "
	                   "FROM roblox_group_roles r WHERE r.group_id = $1::bigint ORDER BY r.rank ASC",
	                   1, gparams, &res) != 0) {
		compat_pg_result_free(&res);
		return resp_send_roblox_error(resp, 503, 0, "Storage unavailable.", 0, 0, NULL, is_head);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b, "{\"groupId\":%" PRId64 ",\"roles\":[", gid);
	for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
		if (res.rows[i].col_count < 5) continue;
		if (i > 0) rc |= hw_buf_append_u8(&b, ',');
		int64_t rid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
		const char *rname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
		int rank = res.rows[i].cols[2] ? atoi(res.rows[i].cols[2]) : 0;
		const char *rdesc = res.rows[i].cols[3] ? res.rows[i].cols[3] : "";
		int64_t mcnt = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
		rc |= buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", rid);
		rc |= buf_json_str_empty(&b, rname);
		rc |= buf_puts(&b, ",\"description\":");
		rc |= buf_json_str_empty(&b, rdesc);
		rc |= buf_printf(&b, ",\"rank\":%d,\"memberCount\":%" PRId64 "}", rank, mcnt);
	}
	rc |= buf_puts(&b, "]}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	compat_pg_result_free(&res);
	hw_buf_free(&b);
	return out;
}

static int handle_groups_search(const compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                int is_head) {
	char kw[128] = {0};
	query_get_param(req->query, "keyword", kw, sizeof(kw));
	int limit = query_get_limit(req->query, 10, 100);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"keyword\":") != 0 || buf_json_str(&b, kw[0] ? kw : NULL) != 0 ||
	    buf_puts(&b, ",\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}

	int emitted = 0;
	if (st && st->pg) {
		char lim_s[16];
		snprintf(lim_s, sizeof(lim_s), "%d", limit);
		hw_app_pg_result res = {0};
		int qrc;
		if (kw[0]) {
			char pattern[140];
			snprintf(pattern, sizeof(pattern), "%%%s%%", kw);
			const char *params[2] = {pattern, lim_s};
			qrc = compat_pg_exec(st->pg,
			                     "SELECT g.group_id, g.name, g.description, g.public_entry, "
			                     "       (SELECT COUNT(*) FROM roblox_group_members gm WHERE gm.group_id = g.group_id) "
			                     "FROM roblox_groups g WHERE g.name ILIKE $1 OR g.description ILIKE $1 "
			                     "ORDER BY g.group_id DESC LIMIT $2::int",
			                     2, params, &res);
		} else {
			const char *params[1] = {lim_s};
			qrc = compat_pg_exec(st->pg,
			                     "SELECT g.group_id, g.name, g.description, g.public_entry, "
			                     "       (SELECT COUNT(*) FROM roblox_group_members gm WHERE gm.group_id = g.group_id) "
			                     "FROM roblox_groups g ORDER BY g.group_id DESC LIMIT $1::int",
			                     1, params, &res);
		}
		if (qrc == 0) {
			for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
				if (res.rows[i].col_count < 5) continue;
				if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				int64_t gid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
				const char *gname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
				const char *gdesc = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
				int pub = (res.rows[i].cols[3] && res.rows[i].cols[3][0] == 't') ? 1 : 0;
				int64_t mcnt = res.rows[i].cols[4] ? strtoll(res.rows[i].cols[4], NULL, 10) : 0;
				if (buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", gid) != 0 || buf_json_str_empty(&b, gname) != 0 ||
				    buf_puts(&b, ",\"description\":") != 0 || buf_json_str_empty(&b, gdesc) != 0 ||
				    buf_printf(&b,
				               ",\"memberCount\":%" PRId64 ",\"previousName\":\"\",\"publicEntryAllowed\":%s,"
				               "\"hasVerifiedBadge\":false}",
				               mcnt, pub ? "true" : "false") != 0) {
					rc = -1;
					break;
				}
				emitted++;
			}
		}
		compat_pg_result_free(&res);
	}
	if (rc == 0 && buf_printf(&b, "],\"totalResults\":%d}", emitted) == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_groups_v2_batch(const compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                  int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	if (rc == 0 && st && st->pg && req->query) {
		char csv[512] = {0};
		int64_t gids[COMPAT_MAX_BATCH_IDS];
		size_t n = 0;
		if (query_get_param(req->query, "groupIds", csv, sizeof(csv)) && csv[0]) {
			n = parse_signed_id_csv(csv, gids, COMPAT_MAX_BATCH_IDS);
		}
		int emitted = 0;
		for (size_t i = 0; rc == 0 && i < n; i++) {
			if (gids[i] <= 0) continue;
			char gid_s[32];
			snprintf(gid_s, sizeof(gid_s), "%" PRId64, gids[i]);
			const char *params[1] = {gid_s};
			hw_app_pg_result res = {0};
			if (compat_pg_exec(st->pg,
			                   "SELECT g.group_id, g.name, g.description, g.owner_id, oa.account_name, "
			                   "       (SELECT COUNT(*) FROM roblox_group_members gm WHERE gm.group_id = g.group_id), "
			                   "       g.public_entry "
			                   "FROM roblox_groups g JOIN roblox_accounts oa ON oa.account_id = g.owner_id "
			                   "WHERE g.group_id = $1::bigint LIMIT 1",
			                   1, params, &res) == 0 &&
			    res.row_count == 1 && res.rows[0].col_count >= 7) {
				if (emitted > 0) rc |= hw_buf_append_u8(&b, ',');
				int64_t gid = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : 0;
				const char *gname = res.rows[0].cols[1] ? res.rows[0].cols[1] : "";
				const char *gdesc = res.rows[0].cols[2] ? res.rows[0].cols[2] : "";
				int64_t owner_id = res.rows[0].cols[3] ? strtoll(res.rows[0].cols[3], NULL, 10) : 0;
				const char *oname = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
				int64_t mcnt = res.rows[0].cols[5] ? strtoll(res.rows[0].cols[5], NULL, 10) : 0;
				int pub = (res.rows[0].cols[6] && res.rows[0].cols[6][0] == 't') ? 1 : 0;
				rc |= buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", gid);
				rc |= buf_json_str_empty(&b, gname);
				rc |= buf_puts(&b, ",\"description\":");
				rc |= buf_json_str_empty(&b, gdesc);
				rc |= buf_printf(&b, ",\"owner\":{\"id\":%" PRId64 ",\"name\":", owner_id);
				rc |= buf_json_str_empty(&b, oname);
				rc |= buf_printf(&b,
				                 "},\"memberCount\":%" PRId64 ",\"publicEntryAllowed\":%s,\"hasVerifiedBadge\":false}",
				                 mcnt, pub ? "true" : "false");
				emitted++;
			}
			compat_pg_result_free(&res);
		}
	}
	rc |= buf_puts(&b, "]}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_group_users_v2(const compat_state *st, int64_t gid, const hw_app_http_req *req,
                                 hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[");
	if (rc == 0 && st && st->pg && gid > 0) {
		char gid_s[32];
		snprintf(gid_s, sizeof(gid_s), "%" PRId64, gid);
		int limit = query_get_limit(req->query, 50, 100);
		char lim_s[16];
		snprintf(lim_s, sizeof(lim_s), "%d", limit);

		char user_csv[512] = {0};
		int64_t uids[COMPAT_MAX_BATCH_IDS];
		size_t n_uids = 0;
		if (req->query && query_get_param(req->query, "userIds", user_csv, sizeof(user_csv)) && user_csv[0]) {
			n_uids = parse_signed_id_csv(user_csv, uids, COMPAT_MAX_BATCH_IDS);
		}

		int emitted = 0;
		if (n_uids > 0) {
			for (size_t i = 0; rc == 0 && i < n_uids; i++) {
				if (uids[i] <= 0) continue;
				char uid_s[32];
				snprintf(uid_s, sizeof(uid_s), "%" PRId64, uids[i]);
				const char *params[2] = {gid_s, uid_s};
				hw_app_pg_result res = {0};
				if (compat_pg_exec(st->pg,
				                   "SELECT m.account_id, a.account_name, a.display_name, r.role_id, r.name, r.rank "
				                   "FROM roblox_group_members m "
				                   "JOIN roblox_accounts a ON a.account_id = m.account_id "
				                   "JOIN roblox_group_roles r ON r.role_id = m.role_id "
				                   "WHERE m.group_id = $1::bigint AND m.account_id = $2::bigint LIMIT 1",
				                   2, params, &res) == 0 &&
				    res.row_count == 1 && res.rows[0].col_count >= 6) {
					if (emitted > 0) rc |= hw_buf_append_u8(&b, ',');
					int64_t qid = res.rows[0].cols[0] ? strtoll(res.rows[0].cols[0], NULL, 10) : 0;
					const char *uname = res.rows[0].cols[1] ? res.rows[0].cols[1] : "";
					const char *dname = (res.rows[0].cols[2] && res.rows[0].cols[2][0]) ? res.rows[0].cols[2] : uname;
					int64_t rid = res.rows[0].cols[3] ? strtoll(res.rows[0].cols[3], NULL, 10) : 0;
					const char *rname = res.rows[0].cols[4] ? res.rows[0].cols[4] : "";
					int rank = res.rows[0].cols[5] ? atoi(res.rows[0].cols[5]) : 0;
					rc |= buf_printf(&b,
					                 "{\"userId\":%" PRId64 ",\"groupId\":%" PRId64 ",\"user\":{\"userId\":%" PRId64
					                 ",\"username\":",
					                 qid, gid, qid);
					rc |= buf_json_str_empty(&b, uname);
					rc |= buf_puts(&b, ",\"displayName\":");
					rc |= buf_json_str_empty(&b, dname);
					rc |= buf_printf(&b, "},\"role\":{\"id\":%" PRId64 ",\"name\":", rid);
					rc |= buf_json_str_empty(&b, rname);
					rc |= buf_printf(&b, ",\"rank\":%d}}", rank);
					emitted++;
				}
				compat_pg_result_free(&res);
			}
		} else {
			char role_param[32] = {0};
			int64_t filter_rid = 0;
			if (req->query && query_get_param(req->query, "roleId", role_param, sizeof(role_param)) && role_param[0]) {
				filter_rid = strtoll(role_param, NULL, 10);
			}
			hw_app_pg_result res = {0};
			int qrc;
			if (filter_rid > 0) {
				char rid_s[32];
				snprintf(rid_s, sizeof(rid_s), "%" PRId64, filter_rid);
				const char *params[3] = {gid_s, rid_s, lim_s};
				qrc = compat_pg_exec(st->pg,
				                     "SELECT m.account_id, a.account_name, a.display_name, r.role_id, r.name, r.rank "
				                     "FROM roblox_group_members m "
				                     "JOIN roblox_accounts a ON a.account_id = m.account_id "
				                     "JOIN roblox_group_roles r ON r.role_id = m.role_id "
				                     "WHERE m.group_id = $1::bigint AND m.role_id = $2::bigint "
				                     "ORDER BY r.rank DESC, m.joined_at ASC LIMIT $3::int",
				                     3, params, &res);
			} else {
				const char *params[2] = {gid_s, lim_s};
				qrc = compat_pg_exec(
				    st->pg,
				    "SELECT m.account_id, a.account_name, a.display_name, r.role_id, r.name, r.rank "
				    "FROM roblox_group_members m "
				    "JOIN roblox_accounts a ON a.account_id = m.account_id "
				    "JOIN roblox_group_roles r ON r.role_id = m.role_id "
				    "WHERE m.group_id = $1::bigint ORDER BY r.rank DESC, m.joined_at ASC LIMIT $2::int",
				    2, params, &res);
			}
			if (qrc == 0) {
				for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
					if (res.rows[i].col_count < 6) continue;
					if (emitted > 0) rc |= hw_buf_append_u8(&b, ',');
					int64_t qid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
					const char *uname = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
					const char *dname = (res.rows[i].cols[2] && res.rows[i].cols[2][0]) ? res.rows[i].cols[2] : uname;
					int64_t rid = res.rows[i].cols[3] ? strtoll(res.rows[i].cols[3], NULL, 10) : 0;
					const char *rname = res.rows[i].cols[4] ? res.rows[i].cols[4] : "";
					int rank = res.rows[i].cols[5] ? atoi(res.rows[i].cols[5]) : 0;
					rc |= buf_printf(&b,
					                 "{\"userId\":%" PRId64 ",\"groupId\":%" PRId64 ",\"user\":{\"userId\":%" PRId64
					                 ",\"username\":",
					                 qid, gid, qid);
					rc |= buf_json_str_empty(&b, uname);
					rc |= buf_puts(&b, ",\"displayName\":");
					rc |= buf_json_str_empty(&b, dname);
					rc |= buf_printf(&b, "},\"role\":{\"id\":%" PRId64 ",\"name\":", rid);
					rc |= buf_json_str_empty(&b, rname);
					rc |= buf_printf(&b, ",\"rank\":%d}}", rank);
					emitted++;
				}
			}
			compat_pg_result_free(&res);
		}
	}
	rc |= buf_puts(&b, "]}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

// ---- Endpoint handlers: Presence, Thumbnails, Badges, Events, Trades, Chat, Auth --------------

typedef struct compat_presence {
	int found;
	int user_presence_type; // 0=Offline, 1=Online, 2=InGame, 3=InStudio
	int64_t place_id;
	int64_t root_place_id;
	int64_t universe_id;
	char room_id[64];
	char last_location[128];
	int64_t updated_at;
} compat_presence;

static int compat_presence_type_code(const char *status) {
	if (!status) return 0;
	if (strcmp(status, "online") == 0) return 1;
	if (strcmp(status, "in_game") == 0) return 2;
	if (strcmp(status, "in_studio") == 0) return 3;
	return 0;
}

static int compat_lookup_user_presence(compat_state *st, int64_t user_id, compat_presence *out) {
	memset(out, 0, sizeof(*out));
	if (!st || !st->pg || user_id <= 0) return 0;

	char uid_s[32];
	snprintf(uid_s, sizeof(uid_s), "%" PRId64, user_id);
	const char *params[1] = {uid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	if (compat_pg_exec(st->pg,
	                   "SELECT status, place_id, room_id, last_location, updated_at "
	                   "FROM roblox_presence WHERE account_id = $1::bigint LIMIT 1",
	                   1, params, &res) != 0) {
		compat_pg_result_free(&res);
		return 0;
	}
	if (res.row_count < 1 || res.rows[0].col_count < 5) {
		compat_pg_result_free(&res);
		return 0;
	}

	int64_t now = compat_now_sec(st);
	int64_t cutoff = now - COMPAT_PRESENCE_TTL_SEC;
	int64_t updated_at = res.rows[0].cols[4] ? strtoll(res.rows[0].cols[4], NULL, 10) : 0;
	out->found = 1;
	out->updated_at = updated_at;

	if (updated_at >= cutoff && res.rows[0].cols[0]) {
		int ptype = compat_presence_type_code(res.rows[0].cols[0]);
		out->user_presence_type = ptype;
		int64_t pid = res.rows[0].cols[1] ? strtoll(res.rows[0].cols[1], NULL, 10) : 0;
		if (pid > 0 && (ptype == 2 || ptype == 3)) {
			out->place_id = pid;
			out->root_place_id = pid;
			out->universe_id = pid;
		}
		if (res.rows[0].cols[2] && res.rows[0].cols[2][0] && (ptype == 2 || ptype == 3)) {
			snprintf(out->room_id, sizeof(out->room_id), "%s", res.rows[0].cols[2]);
		}
		if (res.rows[0].cols[3] && res.rows[0].cols[3][0]) {
			snprintf(out->last_location, sizeof(out->last_location), "%s", res.rows[0].cols[3]);
		} else if (ptype == 2) {
			memcpy(out->last_location, "Playing", sizeof("Playing"));
		} else if (ptype == 3) {
			memcpy(out->last_location, "Roblox Studio", sizeof("Roblox Studio"));
		} else if (ptype == 1) {
			memcpy(out->last_location, "Website", sizeof("Website"));
		} else {
			memcpy(out->last_location, "Offline", sizeof("Offline"));
		}
	} else {
		out->user_presence_type = 0;
		memcpy(out->last_location, "Offline", sizeof("Offline"));
	}
	compat_pg_result_free(&res);
	return 1;
}

static int handle_presence_users(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t id_count = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		id_count = json_extract_i64_array((const char *)req->body, req->body_len, "userIds", ids, COMPAT_MAX_BATCH_IDS);
	}
	if (id_count == 0) {
		char csv[256] = {0};
		if (query_get_param(req->query, "userIds", csv, sizeof(csv))) {
			id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
		}
	}
	if (id_count == 0) {
		ids[0] = 1;
		id_count = 1;
	}

	char ts[32];
	format_iso_now(st, ts, sizeof(ts));

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"userPresences\":[");
	for (size_t i = 0; rc == 0 && i < id_count; i++) {
		compat_user u;
		pthread_rwlock_rdlock(&st->lock);
		resolve_user_locked(st, ids[i], &u);
		pthread_rwlock_unlock(&st->lock);
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		hw_roblox_party_info pi;
		if (hw_roblox_party_get_user_party(u.id, &pi)) {
			int ptype = (pi.place_id > 0) ? 2 : 1;
			const char *loc = (pi.place_id > 0) ? "Playing" : (pi.voice_active ? "In Party Voice" : "In Party");
			if (pi.place_id > 0) {
				if (buf_printf(&b,
				               "{\"userPresenceType\":%d,\"lastLocation\":\"%s\",\"placeId\":%" PRId64
				               ",\"rootPlaceId\":%" PRId64 ",\"gameId\":\"%s\",\"roomId\":\"%s\","
				               "\"universeId\":%" PRId64 ",\"userId\":%" PRId64
				               ",\"lastOnline\":\"%s\",\"partyId\":\"%s\"",
				               ptype, loc, pi.place_id, pi.place_id, pi.room_id, pi.room_id, pi.place_id, u.id, ts,
				               pi.id) != 0) {
					rc = -1;
					break;
				}
			} else {
				if (buf_printf(&b,
				               "{\"userPresenceType\":%d,\"lastLocation\":\"%s\",\"placeId\":null,"
				               "\"rootPlaceId\":null,\"gameId\":null,\"roomId\":null,\"universeId\":null,"
				               "\"userId\":%" PRId64 ",\"lastOnline\":\"%s\",\"partyId\":\"%s\"",
				               ptype, loc, u.id, ts, pi.id) != 0) {
					rc = -1;
					break;
				}
			}
			if (pi.voice_active && pi.voice_room_id[0]) {
				if (buf_printf(&b, ",\"voiceRoomId\":\"%s\"", pi.voice_room_id) != 0) {
					rc = -1;
					break;
				}
			}
			if (hw_buf_append_u8(&b, '}') != 0) {
				rc = -1;
				break;
			}
			continue;
		}

		compat_presence pr;
		if (compat_lookup_user_presence(st, u.id, &pr)) {
			char last_ts[32];
			if (pr.updated_at > 0)
				format_iso_sec(pr.updated_at, last_ts, sizeof(last_ts));
			else
				snprintf(last_ts, sizeof(last_ts), "%s", ts);

			rc |= buf_printf(&b, "{\"userPresenceType\":%d,\"lastLocation\":", pr.user_presence_type);
			rc |= buf_json_str_empty(&b, pr.last_location);
			if (pr.place_id > 0) {
				rc |= buf_printf(&b, ",\"placeId\":%" PRId64 ",\"rootPlaceId\":%" PRId64, pr.place_id,
				                 pr.root_place_id);
			} else {
				rc |= buf_puts(&b, ",\"placeId\":null,\"rootPlaceId\":null");
			}
			if (pr.room_id[0]) {
				rc |= buf_puts(&b, ",\"gameId\":");
				rc |= buf_json_str_empty(&b, pr.room_id);
				rc |= buf_puts(&b, ",\"roomId\":");
				rc |= buf_json_str_empty(&b, pr.room_id);
			} else {
				rc |= buf_puts(&b, ",\"gameId\":null,\"roomId\":null");
			}
			if (pr.universe_id > 0) {
				rc |= buf_printf(&b, ",\"universeId\":%" PRId64, pr.universe_id);
			} else {
				rc |= buf_puts(&b, ",\"universeId\":null");
			}
			rc |= buf_printf(&b, ",\"userId\":%" PRId64 ",\"lastOnline\":\"%s\"}", u.id, last_ts);
			if (rc != 0) break;
			continue;
		}

		int ptype = u.is_online ? 1 : 0;
		const char *loc = u.is_online ? "Website" : "Offline";
		if (buf_printf(&b,
		               "{\"userPresenceType\":%d,\"lastLocation\":\"%s\",\"placeId\":null,"
		               "\"rootPlaceId\":null,\"gameId\":null,\"roomId\":null,\"universeId\":null,\"userId\":%" PRId64
		               ",\"lastOnline\":\"%s\"}",
		               ptype, loc, u.id, ts) != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_play_with_user(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int64_t target_uid = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		if (!json_extract_i64((const char *)req->body, req->body_len, "userIdToFollow", &target_uid) ||
		    target_uid <= 0) {
			if (!json_extract_i64((const char *)req->body, req->body_len, "userId", &target_uid) || target_uid <= 0) {
				(void)json_extract_i64((const char *)req->body, req->body_len, "targetUserId", &target_uid);
			}
		}
	}
	if (target_uid <= 0) {
		char qbuf[32] = {0};
		if (query_get_param(req->query, "userIdToFollow", qbuf, sizeof(qbuf)) ||
		    query_get_param(req->query, "userId", qbuf, sizeof(qbuf))) {
			target_uid = strtoll(qbuf, NULL, 10);
		}
	}
	if (target_uid <= 0) {
		return resp_send_static_json(
		    resp, 400,
		    "{\"jobId\":null,\"status\":4,\"statusData\":null,\"joinScriptUrl\":null,"
		    "\"authenticationUrl\":null,\"authenticationTicket\":null,"
		    "\"message\":\"Invalid userIdToFollow.\",\"joinScript\":null,\"queuePosition\":0}",
		    is_head);
	}

	int64_t place_id = 0;
	char room_id[64] = {0};
	hw_roblox_party_info pi;
	if (hw_roblox_party_get_user_party(target_uid, &pi) && pi.place_id > 0) {
		place_id = pi.place_id;
		snprintf(room_id, sizeof(room_id), "%s", pi.room_id);
	} else {
		compat_presence pr;
		if (compat_lookup_user_presence(st, target_uid, &pr) && pr.user_presence_type == 2 && pr.place_id > 0) {
			place_id = pr.place_id;
			snprintf(room_id, sizeof(room_id), "%s", pr.room_id);
		}
	}

	if (place_id <= 0) {
		return resp_send_static_json(
		    resp, 200,
		    "{\"jobId\":null,\"status\":10,\"statusData\":null,\"joinScriptUrl\":null,"
		    "\"authenticationUrl\":null,\"authenticationTicket\":null,"
		    "\"message\":\"User you tried to join has left the game.\",\"joinScript\":null,\"queuePosition\":0}",
		    is_head);
	}

	if (!room_id[0]) {
		pthread_rwlock_rdlock(&g_compat_provider_lock);
		hw_roblox_compat_rooms_fn rfn = g_rooms_provider;
		void *rud = g_rooms_provider_ud;
		pthread_rwlock_unlock(&g_compat_provider_lock);
		if (rfn) {
			hw_roblox_compat_room r;
			if (rfn(rud, place_id, &r, 1) > 0 && r.id[0]) {
				snprintf(room_id, sizeof(room_id), "%s", r.id);
			}
		}
	}
	if (!room_id[0]) {
		snprintf(room_id, sizeof(room_id), "local-room-%" PRId64, place_id);
	}

	compat_user me;
	resolve_authenticated_user(st, req, &me);

	const char *origin_host = (req && req->host && req->host[0]) ? req->host : "roblox.int.eli.gift";
	for (const char *p = origin_host; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
		      c == ':')) {
			origin_host = "roblox.int.eli.gift";
			break;
		}
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	rc |= buf_puts(&b, "{\"jobId\":");
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_printf(&b,
	                 ",\"status\":2,\"statusData\":null,\"joinScriptUrl\":null,"
	                 "\"authenticationUrl\":\"https://%s/\",\"authenticationTicket\":\"local-ticket\","
	                 "\"message\":\"Success\",\"placeId\":%" PRId64 ",\"roomId\":",
	                 origin_host, place_id);
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_printf(&b,
	                 ",\"joinScript\":{\"ClientPort\":0,\"MachineAddress\":\"91.199.82.174\",\"ServerPort\":443,"
	                 "\"GameFqdn\":\"%s\",\"UserId\":%" PRId64 ",\"UserName\":",
	                 origin_host, me.id);
	rc |= buf_json_str_empty(&b, me.name);
	rc |= buf_puts(&b, ",\"DisplayName\":");
	rc |= buf_json_str_empty(&b, me.display_name);
	rc |= buf_puts(&b, ",\"GameId\":");
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_printf(&b,
	                 ",\"PlaceId\":%" PRId64 ",\"UniverseId\":%" PRId64 ",\"FollowUserId\":%" PRId64
	                 ",\"BaseUrl\":\"https://%s/\",\"SessionId\":",
	                 place_id, place_id, target_uid, origin_host);
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_printf(&b, ",\"WebTransportRelayUrl\":\"wss://%s/wt-relay?room=", origin_host);
	rc |= buf_puts(&b, room_id);
	rc |= buf_puts(&b, "&ticket=local-ticket\",\"UseWebTransport\":true,\"IsLocalJoin\":true},\"queuePosition\":0}");

	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_join_private_or_reserved_game(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                                int is_head, int is_reserved) {
	int64_t place_id = 0;
	char access_code[96] = {0};
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		(void)json_extract_i64((const char *)req->body, req->body_len, "placeId", &place_id);
		if (!json_extract_str((const char *)req->body, req->body_len, "accessCode", access_code, sizeof(access_code)) ||
		    !access_code[0]) {
			if (!json_extract_str((const char *)req->body, req->body_len, "linkCode", access_code,
			                      sizeof(access_code)) ||
			    !access_code[0]) {
				if (!json_extract_str((const char *)req->body, req->body_len, "privateServerLinkCode", access_code,
				                      sizeof(access_code)) ||
				    !access_code[0]) {
					(void)json_extract_str((const char *)req->body, req->body_len, "reservedServerAccessCode",
					                       access_code, sizeof(access_code));
				}
			}
		}
	}
	if (place_id <= 0) {
		char qbuf[32] = {0};
		if (query_get_param(req->query, "placeId", qbuf, sizeof(qbuf))) {
			place_id = strtoll(qbuf, NULL, 10);
		}
	}
	if (!access_code[0]) {
		if (!query_get_param(req->query, "accessCode", access_code, sizeof(access_code)) || !access_code[0]) {
			if (!query_get_param(req->query, "linkCode", access_code, sizeof(access_code)) || !access_code[0]) {
				if (!query_get_param(req->query, "privateServerLinkCode", access_code, sizeof(access_code)) ||
				    !access_code[0]) {
					(void)query_get_param(req->query, "reservedServerAccessCode", access_code, sizeof(access_code));
				}
			}
		}
	}
	if (place_id <= 0 || !access_code[0]) {
		return resp_send_static_json(
		    resp, 400,
		    "{\"jobId\":null,\"status\":4,\"statusData\":null,\"joinScriptUrl\":null,"
		    "\"authenticationUrl\":null,\"authenticationTicket\":null,"
		    "\"message\":\"Invalid placeId or accessCode.\",\"joinScript\":null,\"queuePosition\":0}",
		    is_head);
	}

	char safe_code[40];
	size_t sc_len = 0;
	for (size_t i = 0; access_code[i] && sc_len + 1 < sizeof(safe_code); i++) {
		unsigned char c = (unsigned char)access_code[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
			safe_code[sc_len++] = (char)c;
		}
	}
	safe_code[sc_len] = '\0';
	if (sc_len == 0) {
		return resp_send_static_json(
		    resp, 400,
		    "{\"jobId\":null,\"status\":4,\"statusData\":null,\"joinScriptUrl\":null,"
		    "\"authenticationUrl\":null,\"authenticationTicket\":null,"
		    "\"message\":\"Invalid accessCode format.\",\"joinScript\":null,\"queuePosition\":0}",
		    is_head);
	}

	char room_id[64] = {0};
	int64_t vip_server_id = 0;
	if (!is_reserved && st && st->pg) {
		char pid_s[32];
		snprintf(pid_s, sizeof(pid_s), "%" PRId64, place_id);
		const char *params[2] = {access_code, pid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		int qrc = compat_pg_exec(
		    st->pg,
		    "SELECT id::text, active::text FROM roblox_vip_servers "
		    "WHERE join_code = $1 AND place_id = $2::bigint LIMIT 1",
		    2, params, &res);
		if (qrc != 0 || res.row_count == 0) {
			compat_pg_result_free(&res);
			return resp_send_static_json(
			    resp, 403,
			    "{\"jobId\":null,\"status\":12,\"statusData\":null,\"joinScriptUrl\":null,"
			    "\"authenticationUrl\":null,\"authenticationTicket\":null,"
			    "\"message\":\"Private server not found or access code is invalid.\",\"joinScript\":null,"
			    "\"queuePosition\":0}",
			    is_head);
		}
		int active = (res.rows[0].col_count >= 2 && res.rows[0].cols[1] &&
		              (res.rows[0].cols[1][0] == 't' || res.rows[0].cols[1][0] == '1'));
		if (res.rows[0].col_count >= 1 && res.rows[0].cols[0]) {
			vip_server_id = strtoll(res.rows[0].cols[0], NULL, 10);
		}
		compat_pg_result_free(&res);
		if (!active) {
			return resp_send_static_json(
			    resp, 403,
			    "{\"jobId\":null,\"status\":12,\"statusData\":null,\"joinScriptUrl\":null,"
			    "\"authenticationUrl\":null,\"authenticationTicket\":null,"
			    "\"message\":\"Private server is inactive.\",\"joinScript\":null,\"queuePosition\":0}",
			    is_head);
		}
		snprintf(room_id, sizeof(room_id), "vip-%" PRId64, vip_server_id > 0 ? vip_server_id : place_id);
	} else {
		snprintf(room_id, sizeof(room_id), "%s-%" PRId64 "-%.16s", is_reserved ? "res" : "vip", place_id, safe_code);
	}

	compat_user me;
	resolve_authenticated_user(st, req, &me);

	const char *origin_host = (req && req->host && req->host[0]) ? req->host : "roblox.int.eli.gift";
	for (const char *p = origin_host; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
		      c == ':')) {
			origin_host = "roblox.int.eli.gift";
			break;
		}
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	rc |= buf_puts(&b, "{\"jobId\":");
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_printf(&b,
	                 ",\"status\":2,\"statusData\":null,\"joinScriptUrl\":null,"
	                 "\"authenticationUrl\":\"https://%s/\",\"authenticationTicket\":\"local-ticket\","
	                 "\"message\":\"Success\",\"placeId\":%" PRId64 ",\"roomId\":",
	                 origin_host, place_id);
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_puts(&b, ",\"accessCode\":");
	rc |= buf_json_str_empty(&b, safe_code);
	rc |= buf_printf(&b,
	                 ",\"joinScript\":{\"ClientPort\":0,\"MachineAddress\":\"91.199.82.174\",\"ServerPort\":443,"
	                 "\"GameFqdn\":\"%s\",\"UserId\":%" PRId64 ",\"UserName\":",
	                 origin_host, me.id);
	rc |= buf_json_str_empty(&b, me.name);
	rc |= buf_puts(&b, ",\"DisplayName\":");
	rc |= buf_json_str_empty(&b, me.display_name);
	rc |= buf_puts(&b, ",\"GameId\":");
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_printf(&b,
	                 ",\"PlaceId\":%" PRId64 ",\"UniverseId\":%" PRId64 ",\"IsPrivateServer\":%s,"
	                 "\"IsReservedServer\":%s,\"PrivateServerId\":%" PRId64 ",\"BaseUrl\":\"https://%s/\","
	                 "\"SessionId\":",
	                 place_id, place_id, is_reserved ? "false" : "true", is_reserved ? "true" : "false", vip_server_id,
	                 origin_host);
	rc |= buf_json_str_empty(&b, room_id);
	rc |= buf_printf(&b, ",\"WebTransportRelayUrl\":\"wss://%s/wt-relay?room=", origin_host);
	rc |= buf_puts(&b, room_id);
	rc |= buf_puts(&b, "&accessCode=");
	rc |= buf_puts(&b, safe_code);
	rc |= buf_puts(&b, "&ticket=local-ticket\",\"UseWebTransport\":true,\"IsLocalJoin\":true},\"queuePosition\":0}");

	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static size_t parse_thumb_requests(const char *body, size_t len, compat_thumb_req *out, size_t max_out) {
	if (!body || len == 0 || !out || max_out == 0) return 0;
	const char *p = body;
	const char *end = body + len;
	size_t count = 0;
	while (p < end && count < max_out) {
		while (p < end && *p != '{') p++;
		if (p >= end) break;
		const char *start = p;
		int depth = 0;
		int in_str = 0;
		while (p < end) {
			if (*p == '"' && (p == start || *(p - 1) != '\\'))
				in_str = !in_str;
			else if (!in_str) {
				if (*p == '{')
					depth++;
				else if (*p == '}') {
					depth--;
					if (depth == 0) {
						p++;
						break;
					}
				}
			}
			p++;
		}
		if (depth == 0) {
			compat_thumb_req r;
			memset(&r, 0, sizeof(r));
			size_t olen = (size_t)(p - start);
			json_extract_str(start, olen, "requestId", r.request_id, sizeof(r.request_id));
			json_extract_str(start, olen, "type", r.type, sizeof(r.type));
			json_extract_str(start, olen, "size", r.size, sizeof(r.size));
			json_extract_str(start, olen, "format", r.format, sizeof(r.format));
			json_extract_i64(start, olen, "targetId", &r.target_id);
			if (!r.type[0]) memcpy(r.type, "GameIcon", sizeof("GameIcon"));
			if (!r.size[0]) memcpy(r.size, "150x150", sizeof("150x150"));
			if (!r.request_id[0]) {
				snprintf(r.request_id, sizeof(r.request_id), "%" PRId64 ":%s:%s", r.target_id, r.type, r.size);
			}
			out[count++] = r;
		}
	}
	return count;
}

static int handle_thumbnails_batch(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	compat_thumb_req treqs[COMPAT_MAX_BATCH_REQ];
	size_t tcount = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		tcount = parse_thumb_requests((const char *)req->body, req->body_len, treqs, COMPAT_MAX_BATCH_REQ);
	}
	if (tcount == 0 && gcount > 0) {
		memset(&treqs[0], 0, sizeof(treqs[0]));
		treqs[0].target_id = games[0].place_id;
		memcpy(treqs[0].type, "GameIcon", sizeof("GameIcon"));
		memcpy(treqs[0].size, "150x150", sizeof("150x150"));
		snprintf(treqs[0].request_id, sizeof(treqs[0].request_id), "%" PRId64 ":GameIcon:150x150", games[0].place_id);
		tcount = 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < tcount; i++) {
		char img_url[320];
		img_url[0] = '\0';
		for (size_t j = 0; j < gcount; j++) {
			if (games[j].place_id == treqs[i].target_id || games[j].universe_id == treqs[i].target_id) {
				if (strcasecmp(treqs[i].type, "GameThumbnail") == 0) {
					snprintf(img_url, sizeof(img_url), "%s", games[j].thumbnail_url);
				} else if (strcasecmp(treqs[i].type, "GameIcon") == 0) {
					snprintf(img_url, sizeof(img_url), "%s", games[j].icon_url);
				}
				break;
			}
		}
		if (!img_url[0]) {
			snprintf(img_url, sizeof(img_url), "/roblox/thumbnails/%s/%" PRId64 "?size=%s", treqs[i].type,
			         treqs[i].target_id, treqs[i].size);
		}
		char abs_url[512];
		compat_abs_thumb_url(req, img_url, abs_url, sizeof(abs_url));
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		int is_avatar = (strcasecmp(treqs[i].type, "AvatarHeadShot") == 0 ||
		                 strcasecmp(treqs[i].type, "AvatarBust") == 0 || strcasecmp(treqs[i].type, "Avatar") == 0);
		if (buf_puts(&b, "{\"requestId\":") != 0 || buf_json_str_empty(&b, treqs[i].request_id) != 0 ||
		    buf_printf(&b,
		               ",\"errorCode\":0,\"errorMessage\":\"\",\"targetId\":%" PRId64
		               ",\"state\":\"Completed\",\"imageUrl\":",
		               treqs[i].target_id) != 0 ||
		    (is_avatar ? compat_append_account_avatar_url(st, req, treqs[i].target_id, &b)
		               : buf_json_str_empty(&b, abs_url)) != 0 ||
		    buf_puts(&b, ",\"version\":\"TN3\"}") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_badge_by_id(compat_state *st, int64_t badge_id, hw_app_http_resp *resp, int is_head) {
	if (st && st->pg && badge_id > 0) {
		char bid_s[32];
		snprintf(bid_s, sizeof(bid_s), "%" PRId64, badge_id);
		const char *params[1] = {bid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		const char *sql = "SELECT badge_id::text, place_id::text, name, description, enabled::text, "
		                  "awarded_count::text, "
		                  "to_char(created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
		                  "to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
		                  "FROM roblox_catalog_badges WHERE badge_id = $1::bigint LIMIT 1";
		if (compat_pg_exec(st->pg, sql, 1, params, &res) == 0 && res.row_count == 1 && res.rows[0].col_count >= 8) {
			const hw_app_pg_row *r = &res.rows[0];
			int64_t db_bid = (r->cols[0] && r->cols[0][0]) ? strtoll(r->cols[0], NULL, 10) : badge_id;
			int64_t place_id = (r->cols[1] && r->cols[1][0]) ? strtoll(r->cols[1], NULL, 10) : 1818;
			const char *name = (r->cols[2] && r->cols[2][0]) ? r->cols[2] : "Badge";
			const char *desc = r->cols[3] ? r->cols[3] : "";
			int enabled = (r->cols[4] && (r->cols[4][0] == 't' || r->cols[4][0] == '1'));
			int64_t awarded = (r->cols[5] && r->cols[5][0]) ? strtoll(r->cols[5], NULL, 10) : 0;
			const char *created = (r->cols[6] && r->cols[6][0]) ? r->cols[6] : "2026-01-01T00:00:00Z";
			const char *updated = (r->cols[7] && r->cols[7][0]) ? r->cols[7] : created;

			compat_game g;
			memset(&g, 0, sizeof(g));
			compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
			if (games) {
				size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
				find_or_synth_game(games, gcount, place_id, &g);
				free(games);
			} else {
				g.place_id = place_id;
				g.universe_id = place_id;
				snprintf(g.title, sizeof(g.title), "Experience #%" PRId64, place_id);
			}

			hw_buf b;
			hw_buf_init(&b);
			int ok = (buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", db_bid) == 0 &&
			          buf_json_str_empty(&b, name) == 0 && buf_puts(&b, ",\"description\":") == 0 &&
			          buf_json_str_empty(&b, desc) == 0 && buf_puts(&b, ",\"displayName\":") == 0 &&
			          buf_json_str_empty(&b, name) == 0 && buf_puts(&b, ",\"displayDescription\":") == 0 &&
			          buf_json_str_empty(&b, desc) == 0 &&
			          buf_printf(&b,
			                     ",\"enabled\":%s,\"iconImageId\":%" PRId64 ",\"displayIconImageId\":%" PRId64
			                     ",\"created\":",
			                     enabled ? "true" : "false", place_id, place_id) == 0 &&
			          buf_json_str_empty(&b, created) == 0 && buf_puts(&b, ",\"updated\":") == 0 &&
			          buf_json_str_empty(&b, updated) == 0 &&
			          buf_printf(&b,
			                     ",\"statistics\":{\"pastDayAwardedCount\":0,\"awardedCount\":%" PRId64
			                     ",\"winRatePercentage\":0},\"awardingUniverse\":{\"id\":%" PRId64 ",\"name\":",
			                     awarded, g.universe_id) == 0 &&
			          buf_json_str_empty(&b, g.title) == 0 &&
			          buf_printf(&b, ",\"rootPlaceId\":%" PRId64 "}}", place_id) == 0);
			compat_pg_result_free(&res);
			int rc = ok ? resp_send_json(resp, 200, &b, is_head) : -1;
			hw_buf_free(&b);
			return rc;
		}
		compat_pg_result_free(&res);
	}

	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	int64_t target_uid = (badge_id > 2124000000 && badge_id < 2125000000) ? (badge_id - 2124000000)
	                                                                    : (gcount > 0 ? games[0].universe_id : 1818);
	compat_game g;
	find_or_synth_game(games, gcount, target_uid, &g);
	free(games);

	hw_buf b;
	hw_buf_init(&b);
	int rc = append_badge_obj(&b, badge_id, &g) == 0 ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_badge_awarded_dates(compat_state *st, int64_t uid, const hw_app_http_req *req,
                                           hw_app_http_resp *resp, int is_head) {
	if (st && st->pg && uid > 0 && req && req->query) {
		char csv[1024] = {0};
		int64_t badge_ids[COMPAT_MAX_BATCH_IDS];
		size_t bcount = 0;
		if (query_get_param(req->query, "badgeIds", csv, sizeof(csv)) && csv[0]) {
			bcount = parse_id_csv(csv, badge_ids, COMPAT_MAX_BATCH_IDS);
		}
		if (bcount > 0) {
			char arr_buf[1400];
			size_t pos = 0;
			arr_buf[pos++] = '{';
			for (size_t i = 0; i < bcount && pos + 24 < sizeof(arr_buf); i++) {
				if (i > 0) arr_buf[pos++] = ',';
				int n = snprintf(arr_buf + pos, sizeof(arr_buf) - pos, "%" PRId64, badge_ids[i]);
				if (n > 0) pos += (size_t)n;
			}
			arr_buf[pos++] = '}';
			arr_buf[pos] = '\0';

			char uid_s[32];
			snprintf(uid_s, sizeof(uid_s), "%" PRId64, uid);
			const char *params[2] = {uid_s, arr_buf};
			hw_app_pg_result res;
			memset(&res, 0, sizeof(res));
			const char *sql =
			    "SELECT badge_id::text, "
			    "to_char(awarded_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
			    "FROM roblox_catalog_badge_awards "
			    "WHERE account_id = $1::bigint AND badge_id = ANY($2::bigint[]) "
			    "ORDER BY awarded_at DESC";
			if (compat_pg_exec(st->pg, sql, 2, params, &res) == 0) {
				hw_buf b;
				hw_buf_init(&b);
				int ok = (buf_puts(&b, "{\"data\":[") == 0);
				int first = 1;
				for (size_t i = 0; ok && i < res.row_count; i++) {
					if (res.rows[i].col_count < 2 || !res.rows[i].cols[0]) continue;
					int64_t bid = strtoll(res.rows[i].cols[0], NULL, 10);
					if (bid <= 0) continue;
					const char *dt = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
					if (!first && hw_buf_append_u8(&b, ',') != 0) {
						ok = 0;
						break;
					}
					first = 0;
					ok = (buf_printf(&b, "{\"badgeId\":%" PRId64 ",\"awardedDate\":", bid) == 0 &&
					      buf_json_str_empty(&b, dt) == 0 && hw_buf_append_u8(&b, '}') == 0);
				}
				if (ok) ok = (buf_puts(&b, "]}") == 0);
				compat_pg_result_free(&res);
				int rc = ok ? resp_send_json(resp, 200, &b, is_head) : -1;
				hw_buf_free(&b);
				return rc;
			}
			compat_pg_result_free(&res);
		}
	}
	if (st && uid > 0 && req && req->query) {
		char csv[1024] = {0};
		int64_t badge_ids[COMPAT_MAX_BATCH_IDS];
		size_t bcount = 0;
		if (query_get_param(req->query, "badgeIds", csv, sizeof(csv)) && csv[0]) {
			bcount = parse_id_csv(csv, badge_ids, COMPAT_MAX_BATCH_IDS);
		}
		if (bcount > 0) {
			hw_buf b;
			hw_buf_init(&b);
			int ok = (buf_puts(&b, "{\"data\":[") == 0);
			int first = 1;
			pthread_rwlock_rdlock(&st->lock);
			for (size_t bi = 0; ok && bi < bcount; bi++) {
				for (size_t ai = 0; ai < st->badge_award_count; ai++) {
					if (st->badge_awards[ai].user_id == uid && st->badge_awards[ai].badge_id == badge_ids[bi]) {
						char dt[32];
						format_iso_sec(st->badge_awards[ai].awarded_at, dt, sizeof(dt));
						if (!first && hw_buf_append_u8(&b, ',') != 0) {
							ok = 0;
							break;
						}
						first = 0;
						ok = (buf_printf(&b, "{\"badgeId\":%" PRId64 ",\"awardedDate\":", badge_ids[bi]) == 0 &&
						      buf_json_str_empty(&b, dt) == 0 && hw_buf_append_u8(&b, '}') == 0);
						break;
					}
				}
			}
			pthread_rwlock_unlock(&st->lock);
			if (ok) ok = (buf_puts(&b, "]}") == 0);
			int rc = ok ? resp_send_json(resp, 200, &b, is_head) : -1;
			hw_buf_free(&b);
			return rc;
		}
	}
	return resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
}

static int handle_badge_award(compat_state *st, int64_t uid, int64_t badge_id, const hw_app_http_req *req,
                              hw_app_http_resp *resp, int is_head) {
	if (!req->method || strcasecmp(req->method, "POST") != 0) {
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	if (uid <= 0) {
		compat_user me;
		resolve_authenticated_user(st, req, &me);
		uid = me.id > 0 ? me.id : 1;
	}
	if (badge_id <= 0) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid badgeId.", 0, 0, NULL, is_head);
	}
	int64_t now = compat_now_sec(st);
	pthread_rwlock_wrlock(&st->lock);
	compat_badge_award *slot = NULL;
	for (size_t i = 0; i < st->badge_award_count; i++) {
		if (st->badge_awards[i].user_id == uid && st->badge_awards[i].badge_id == badge_id) {
			slot = &st->badge_awards[i];
			break;
		}
	}
	if (!slot && st->badge_award_count < COMPAT_MAX_BADGE_AWARDS) {
		slot = &st->badge_awards[st->badge_award_count++];
		slot->user_id = uid;
		slot->badge_id = badge_id;
		slot->awarded_at = now;
	} else if (slot) {
		now = slot->awarded_at;
	}
	pthread_rwlock_unlock(&st->lock);
	char dt[32];
	format_iso_sec(now, dt, sizeof(dt));
	char json[160];
	snprintf(json, sizeof(json),
	         "{\"success\":true,\"userId\":%" PRId64 ",\"badgeId\":%" PRId64 ",\"awardedDate\":\"%s\"}", uid, badge_id,
	         dt);
	return resp_send_static_json(resp, 200, json, is_head);
}

static int handle_user_badge_awarded_date(compat_state *st, int64_t uid, int64_t badge_id, hw_app_http_resp *resp,
                                          int is_head) {
	int64_t awarded_at = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; i < st->badge_award_count; i++) {
		if (st->badge_awards[i].user_id == uid && st->badge_awards[i].badge_id == badge_id) {
			awarded_at = st->badge_awards[i].awarded_at;
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
	if (awarded_at <= 0) {
		return resp_send_roblox_error(resp, 404, 1, "Badge not awarded.", 0, 0, NULL, is_head);
	}
	char dt[32];
	format_iso_sec(awarded_at, dt, sizeof(dt));
	char json[128];
	snprintf(json, sizeof(json), "{\"badgeId\":%" PRId64 ",\"awardedDate\":\"%s\"}", badge_id, dt);
	return resp_send_static_json(resp, 200, json, is_head);
}

static int handle_user_badges_list(compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int ok = (buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[") == 0);
	int first = 1;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; ok && i < st->badge_award_count; i++) {
		if (st->badge_awards[i].user_id != uid) continue;
		int64_t bid = st->badge_awards[i].badge_id;
		char dt[32];
		format_iso_sec(st->badge_awards[i].awarded_at, dt, sizeof(dt));
		if (!first) ok = (hw_buf_append_u8(&b, ',') == 0);
		first = 0;
		if (ok) {
			ok = (buf_printf(&b,
			                 "{\"id\":%" PRId64 ",\"name\":\"Badge %" PRId64 "\",\"description\":\"\","
			                 "\"displayName\":\"Badge %" PRId64 "\",\"displayDescription\":\"\","
			                 "\"enabled\":true,\"iconImageId\":%" PRId64 ",\"displayIconImageId\":%" PRId64 ","
			                 "\"created\":\"%s\",\"updated\":\"%s\"}",
			                 bid, bid, bid, bid, bid, dt, dt) == 0);
		}
	}
	pthread_rwlock_unlock(&st->lock);
	if (ok) ok = (buf_puts(&b, "]}") == 0);
	int rc = ok ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_reserve_server(compat_state *st, int64_t place_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head) {
	if (!req->method || strcasecmp(req->method, "POST") != 0) {
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	if (place_id <= 0 && req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		if (!json_extract_i64((const char *)req->body, req->body_len, "placeId", &place_id)) {
			(void)json_extract_i64((const char *)req->body, req->body_len, "PlaceId", &place_id);
		}
	}
	if (place_id <= 0) {
		return resp_send_roblox_error(resp, 400, 1, "placeId is required.", 0, 0, NULL, is_head);
	}
	uint64_t seq = atomic_fetch_add_explicit(&st->reserve_seq, 1, memory_order_relaxed) + 1u;
	int64_t now = compat_now_sec(st);
	char code[64];
	snprintf(code, sizeof(code), "res_%" PRId64 "_%" PRId64 "_%" PRIu64, place_id, now, seq);
	char json[256];
	snprintf(json, sizeof(json),
	         "{\"reservedServerAccessCode\":\"%s\",\"accessCode\":\"%s\","
	         "\"privateServerId\":\"%" PRIu64 "\",\"placeId\":%" PRId64 "}",
	         code, code, seq, place_id);
	return resp_send_static_json(resp, 200, json, is_head);
}

static int handle_text_filter_v2(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char text[512] = "";
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		if (!json_extract_str((const char *)req->body, req->body_len, "text", text, sizeof(text))) {
			(void)json_extract_str((const char *)req->body, req->body_len, "inputText", text, sizeof(text));
		}
	}
	if (!text[0] && req->query) {
		(void)query_get_param(req->query, "text", text, sizeof(text));
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":{\"AgeUnder13\":");
	rc |= buf_json_str_empty(&b, text);
	rc |= buf_puts(&b, ",\"Age13OrOver\":");
	rc |= buf_json_str_empty(&b, text);
	rc |= buf_puts(&b, "},\"filteredText\":");
	rc |= buf_json_str_empty(&b, text);
	rc |= buf_puts(&b, ",\"isFiltered\":false}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_virtual_events(int64_t universe_id, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	compat_game g;
	find_or_synth_game(games, gcount, universe_id, &g);
	free(games);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":["
	               "{\"id\":\"ve-%" PRId64
	               "-1\",\"title\":\"Live Revival Session\",\"displayTitle\":\"Live Revival Session\","
	               "\"subtitle\":\"Hosted on holyWisp RCC\",\"displaySubtitle\":\"Hosted on holyWisp RCC\","
	               "\"description\":\"Join players live in ",
	               g.universe_id) != 0 ||
	    buf_puts(&b, "this classic Roblox experience.\",\"displayDescription\":\"Join players live in this classic "
	                 "Roblox experience.\",\"eventTime\":{\"startUtc\":\"2026-01-01T00:00:00Z\","
	                 "\"endUtc\":\"2027-01-01T00:00:00Z\"},") != 0 ||
	    buf_printf(&b, "\"universeId\":%" PRId64 ",\"placeId\":%" PRId64 ",\"eventStatus\":\"active\",\"host\":{",
	               g.universe_id, g.place_id) != 0 ||
	    buf_puts(&b, "\"hostName\":") != 0 || buf_json_str_empty(&b, g.creator) != 0 ||
	    buf_printf(&b, ",\"hostHasVerifiedBadge\":true,\"hostType\":\"user\",\"hostId\":%" PRId64 "}}]}",
	               g.creator_id) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_trades(hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}") == 0
	             ? resp_send_json(resp, 200, &b, is_head)
	             : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_chat_conversations(hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}") == 0
	             ? resp_send_json(resp, 200, &b, is_head)
	             : -1;
	hw_buf_free(&b);
	return rc;
}

static void compat_load_user_settings(compat_state *st, int64_t uid, compat_user_settings *out) {
	memset(out, 0, sizeof(*out));
	out->user_id = uid;
	memcpy(out->who_can_chat, "AllUsers", sizeof("AllUsers"));
	memcpy(out->who_can_follow, "AllUsers", sizeof("AllUsers"));
	memcpy(out->who_can_invite_party, "AllUsers", sizeof("AllUsers"));
	out->voice_enabled = 1;
	if (!st || uid <= 0) return;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; i < st->user_settings_count; i++) {
		if (st->user_settings[i].user_id == uid) {
			*out = st->user_settings[i];
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
}

static int compat_normalize_privacy_setting(const char *raw, char *out, size_t out_cap) {
	if (!raw || !raw[0] || !out || out_cap == 0) return 0;
	switch ((unsigned char)raw[0] | 0x20u) {
	case 'a':
		if (strcasecmp(raw, "AllUsers") == 0) {
			snprintf(out, out_cap, "AllUsers");
			return 1;
		}
		break;
	case 'e':
		if (strcasecmp(raw, "Everyone") == 0) {
			snprintf(out, out_cap, "AllUsers");
			return 1;
		}
		break;
	case 'f':
		if (strcasecmp(raw, "Friends") == 0) {
			snprintf(out, out_cap, "Friends");
			return 1;
		}
		if (strcasecmp(raw, "Following") == 0) {
			snprintf(out, out_cap, "Following");
			return 1;
		}
		if (strcasecmp(raw, "Followers") == 0) {
			snprintf(out, out_cap, "Followers");
			return 1;
		}
		break;
	case 'n':
		if (strcasecmp(raw, "NoOne") == 0) {
			snprintf(out, out_cap, "NoOne");
			return 1;
		}
		break;
	case 'o':
		if (strcasecmp(raw, "Off") == 0) {
			snprintf(out, out_cap, "NoOne");
			return 1;
		}
		break;
	default:
		break;
	}
	return 0;
}

static int handle_user_settings(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	compat_user_settings cur;
	compat_load_user_settings(st, u.id, &cur);

	int is_write = (req->method && (strcasecmp(req->method, "POST") == 0 || strcasecmp(req->method, "PATCH") == 0));
	if (is_write && req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		const char *body = (const char *)req->body;
		size_t blen = req->body_len;
		char val[32];
		if ((json_extract_str(body, blen, "whoCanChatWithMeInApp", val, sizeof(val)) ||
		     json_extract_str(body, blen, "whoCanChat", val, sizeof(val)) ||
		     json_extract_str(body, blen, "chatPrivacy", val, sizeof(val))) &&
		    val[0]) {
			(void)compat_normalize_privacy_setting(val, cur.who_can_chat, sizeof(cur.who_can_chat));
		}
		if ((json_extract_str(body, blen, "whoCanFollowMe", val, sizeof(val)) ||
		     json_extract_str(body, blen, "whoCanFollow", val, sizeof(val)) ||
		     json_extract_str(body, blen, "followPrivacy", val, sizeof(val))) &&
		    val[0]) {
			(void)compat_normalize_privacy_setting(val, cur.who_can_follow, sizeof(cur.who_can_follow));
		}
		if ((json_extract_str(body, blen, "whoCanInviteMeToParty", val, sizeof(val)) ||
		     json_extract_str(body, blen, "whoCanInviteToParty", val, sizeof(val)) ||
		     json_extract_str(body, blen, "partyInvitePrivacy", val, sizeof(val))) &&
		    val[0]) {
			(void)compat_normalize_privacy_setting(val, cur.who_can_invite_party, sizeof(cur.who_can_invite_party));
		}
		int vflag = 0;
		if (compat_json_extract_bool(body, blen, "isVoiceEnabled", &vflag) ||
		    compat_json_extract_bool(body, blen, "voiceEnabled", &vflag) ||
		    compat_json_extract_bool(body, blen, "isUserOptIn", &vflag) ||
		    compat_json_extract_bool(body, blen, "isVoiceOn", &vflag)) {
			cur.voice_enabled = vflag ? 1 : 0;
		}

		pthread_rwlock_wrlock(&st->lock);
		size_t idx = st->user_settings_count;
		for (size_t i = 0; i < st->user_settings_count; i++) {
			if (st->user_settings[i].user_id == u.id) {
				idx = i;
				break;
			}
		}
		if (idx == st->user_settings_count) {
			if (st->user_settings_count < COMPAT_MAX_USER_SETTINGS) {
				st->user_settings_count++;
			} else {
				idx = 0;
			}
		}
		cur.user_id = u.id;
		st->user_settings[idx] = cur;
		pthread_rwlock_unlock(&st->lock);
	}

	const char *vstr = cur.voice_enabled ? "true" : "false";
	hw_buf b;
	hw_buf_init(&b);
	int ok = (buf_printf(&b,
	                     "{\"isVoiceEnabled\":%s,\"isUserOptIn\":%s,\"isVerifiedForVoice\":true,"
	                     "\"isUniverseEnabledForVoice\":true,\"isPlaceEnabledForVoice\":true,"
	                     "\"isVoiceOn\":%s,\"isBanned\":false,\"bannedUntil\":null,"
	                     "\"canVerifyAgeForVoice\":false,\"isUserEligible\":true,\"isOptInDisabled\":false,"
	                     "\"whoCanChatWithMeInApp\":",
	                     vstr, vstr, vstr) == 0 &&
	          buf_json_str_empty(&b, cur.who_can_chat) == 0 && buf_puts(&b, ",\"whoCanFollowMe\":") == 0 &&
	          buf_json_str_empty(&b, cur.who_can_follow) == 0 && buf_puts(&b, ",\"whoCanInviteMeToParty\":") == 0 &&
	          buf_json_str_empty(&b, cur.who_can_invite_party) == 0 && hw_buf_append_u8(&b, '}') == 0);
	int rc = ok ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_chat_v2_settings(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	compat_user_settings cur;
	compat_load_user_settings(st, u.id, &cur);
	int chat_enabled = (strcasecmp(cur.who_can_chat, "NoOne") != 0);
	const char *cstr = chat_enabled ? "true" : "false";
	hw_buf b;
	hw_buf_init(&b);
	int ok = (buf_printf(&b, "{\"chatEnabled\":%s,\"isActiveChatUser\":%s,\"whoCanChatWithMeInApp\":", cstr, cstr) ==
	              0 &&
	          buf_json_str_empty(&b, cur.who_can_chat) == 0 && hw_buf_append_u8(&b, '}') == 0);
	int rc = ok ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_chat_v2_user_conversations(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                             int is_head) {
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess) || sess.account_id <= 0 || !st->pg) {
		return resp_send_static_json(resp, 200, "[]", is_head);
	}
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *p[1] = {aid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	hw_buf b;
	hw_buf_init(&b);
	int rc = hw_buf_append_u8(&b, '[');
	if (rc == 0 && compat_pg_exec(st->pg,
	                              "SELECT c.conversation_id::text, c.title, c.conv_type, c.updated_at::text, "
	                              "EXISTS(SELECT 1 FROM roblox_chat_messages m "
	                              "       WHERE m.conversation_id = c.conversation_id "
	                              "         AND m.sender_id <> $1::bigint "
	                              "         AND m.created_at > p.last_read_at)::text "
	                              "FROM roblox_chat_conversations c "
	                              "JOIN roblox_chat_participants p ON p.conversation_id = c.conversation_id "
	                              "WHERE p.account_id = $1::bigint "
	                              "ORDER BY c.updated_at DESC LIMIT 50",
	                              1, p, &res) == 0) {
		for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
			int64_t cid = res.rows[i].cols[0] ? strtoll(res.rows[i].cols[0], NULL, 10) : 0;
			const char *title = res.rows[i].cols[1] ? res.rows[i].cols[1] : "";
			const char *ctype = (res.rows[i].cols[2] && strcmp(res.rows[i].cols[2], "multi_user") == 0)
			                        ? "MultiUserConversation"
			                        : "OneToOneConversation";
			int unread = (res.rows[i].cols[4] && res.rows[i].cols[4][0] == 't') ? 1 : 0;
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				rc = -1;
				break;
			}
			if (buf_printf(&b, "{\"id\":%" PRId64 ",\"title\":", cid) != 0 || buf_json_str_empty(&b, title) != 0 ||
			    buf_printf(&b, ",\"conversationType\":\"%s\",\"hasUnreadMessages\":%s,\"participants\":[]}", ctype,
			               unread ? "true" : "false") != 0) {
				rc = -1;
				break;
			}
		}
	}
	compat_pg_result_free(&res);
	if (rc == 0 && hw_buf_append_u8(&b, ']') == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_chat_v2_get_messages(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       int is_head) {
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess) || sess.account_id <= 0 || !st->pg) {
		return resp_send_static_json(resp, 200, "[]", is_head);
	}
	char cid_s[32] = {0};
	if (!query_get_param(req->query, "conversationId", cid_s, sizeof(cid_s)) || !cid_s[0]) {
		return resp_send_static_json(resp, 200, "[]", is_head);
	}
	int64_t cid = 0;
	if (parse_i64_slice(cid_s, strlen(cid_s), &cid) != 0 || cid <= 0) {
		return resp_send_static_json(resp, 200, "[]", is_head);
	}
	int limit = query_get_limit(req->query, 50, 100);
	char aid_s[32], lim_s[16];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(lim_s, sizeof(lim_s), "%d", limit);
	const char *p[3] = {cid_s, aid_s, lim_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	hw_buf b;
	hw_buf_init(&b);
	int rc = hw_buf_append_u8(&b, '[');
	if (rc == 0 && compat_pg_exec(st->pg,
	                              "SELECT m.message_id::text, m.sender_id::text, m.content, m.created_at::text "
	                              "FROM roblox_chat_messages m "
	                              "JOIN roblox_chat_participants p ON p.conversation_id = m.conversation_id "
	                              "WHERE m.conversation_id = $1::bigint AND p.account_id = $2::bigint "
	                              "ORDER BY m.created_at DESC LIMIT $3::int",
	                              3, p, &res) == 0) {
		for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
			const char *mid = res.rows[i].cols[0] ? res.rows[i].cols[0] : "0";
			int64_t sid = res.rows[i].cols[1] ? strtoll(res.rows[i].cols[1], NULL, 10) : 0;
			const char *content = res.rows[i].cols[2] ? res.rows[i].cols[2] : "";
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				rc = -1;
				break;
			}
			if (buf_puts(&b, "{\"id\":") != 0 || buf_json_str_empty(&b, mid) != 0 ||
			    buf_printf(&b, ",\"senderTargetId\":%" PRId64 ",\"content\":", sid) != 0 ||
			    buf_json_str_empty(&b, content) != 0 ||
			    buf_puts(&b, ",\"read\":true,\"messageType\":\"PlainText\"}") != 0) {
				rc = -1;
				break;
			}
		}
	}
	compat_pg_result_free(&res);
	if (rc == 0 && hw_buf_append_u8(&b, ']') == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_chat_v2_send_message(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       int is_head) {
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess) || sess.account_id <= 0) {
		return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 1, 0, NULL,
		                              is_head);
	}
	if (!st->pg || !req->body || req->body_len == 0) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid message request.", 0, 0, NULL, is_head);
	}
	int64_t cid = 0;
	char msg[512] = {0};
	if (!json_extract_i64((const char *)req->body, req->body_len, "conversationId", &cid) || cid <= 0 ||
	    !json_extract_str((const char *)req->body, req->body_len, "message", msg, sizeof(msg)) || !msg[0]) {
		return resp_send_roblox_error(resp, 400, 1, "Missing conversationId or message.", 0, 0, NULL, is_head);
	}
	char cid_s[32], aid_s[32], now_s[32];
	int64_t now = (st->wall_sec ? st->wall_sec(st->clock_ud) : (int64_t)time(NULL));
	snprintf(cid_s, sizeof(cid_s), "%" PRId64, cid);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	snprintf(now_s, sizeof(now_s), "%" PRId64, now);
	const char *chk_p[2] = {cid_s, aid_s};
	hw_app_pg_result chk;
	memset(&chk, 0, sizeof(chk));
	int is_member = (compat_pg_exec(st->pg,
	                                "SELECT 1 FROM roblox_chat_participants "
	                                "WHERE conversation_id = $1::bigint AND account_id = $2::bigint LIMIT 1",
	                                2, chk_p, &chk) == 0 &&
	                 chk.row_count > 0);
	compat_pg_result_free(&chk);
	if (!is_member) {
		return resp_send_roblox_error(resp, 403, 1, "Not a conversation participant.", 0, 0, NULL, is_head);
	}
	const char *ins_p[4] = {cid_s, aid_s, msg, now_s};
	hw_app_pg_result ires;
	memset(&ires, 0, sizeof(ires));
	char mid_s[32] = "0";
	if (compat_pg_exec(st->pg,
	                   "INSERT INTO roblox_chat_messages (conversation_id, sender_id, content, created_at) "
	                   "VALUES ($1::bigint, $2::bigint, $3, $4::bigint) RETURNING message_id::text",
	                   4, ins_p, &ires) != 0 ||
	    ires.row_count == 0) {
		compat_pg_result_free(&ires);
		return resp_send_roblox_error(resp, 500, 0, "Failed to send message.", 0, 0, NULL, is_head);
	}
	if (ires.rows[0].cols[0]) snprintf(mid_s, sizeof(mid_s), "%s", ires.rows[0].cols[0]);
	compat_pg_result_free(&ires);

	const char *up_p[2] = {now_s, cid_s};
	hw_app_pg_result ures;
	memset(&ures, 0, sizeof(ures));
	(void)compat_pg_exec(
	    st->pg, "UPDATE roblox_chat_conversations SET updated_at = $1::bigint WHERE conversation_id = $2::bigint", 2,
	    up_p, &ures);
	compat_pg_result_free(&ures);

	hw_buf b;
	hw_buf_init(&b);
	int rc =
	    (buf_puts(&b, "{\"content\":") == 0 && buf_json_str_empty(&b, msg) == 0 &&
	     buf_puts(&b, ",\"filteredForReceivers\":false,\"messageId\":") == 0 && buf_json_str_empty(&b, mid_s) == 0 &&
	     buf_puts(&b, ",\"messageType\":\"PlainText\",\"resultType\":\"Success\",\"statusMessage\":\"Success\"}") == 0)
	        ? resp_send_json(resp, 200, &b, is_head)
	        : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_chat_v2_unread_count(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       int is_head) {
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess) || sess.account_id <= 0 || !st->pg) {
		return resp_send_static_json(resp, 200, "{\"count\":0}", is_head);
	}
	char aid_s[32];
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *p[1] = {aid_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int64_t count = 0;
	if (compat_pg_exec(
	        st->pg,
	        "SELECT COUNT(DISTINCT p.conversation_id)::text "
	        "FROM roblox_chat_participants p "
	        "JOIN roblox_chat_messages m ON m.conversation_id = p.conversation_id "
	        "WHERE p.account_id = $1::bigint AND m.sender_id <> $1::bigint AND m.created_at > p.last_read_at",
	        1, p, &res) == 0 &&
	    res.row_count > 0 && res.rows[0].cols[0]) {
		count = strtoll(res.rows[0].cols[0], NULL, 10);
	}
	compat_pg_result_free(&res);
	char out[64];
	snprintf(out, sizeof(out), "{\"count\":%" PRId64 "}", count);
	return resp_send_static_json(resp, 200, out, is_head);
}

static int handle_chat_v2_mark_read(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess) || sess.account_id <= 0) {
		return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 1, 0, NULL,
		                              is_head);
	}
	if (st->pg && req->body && req->body_len > 0) {
		int64_t cid = 0;
		if (json_extract_i64((const char *)req->body, req->body_len, "conversationId", &cid) && cid > 0) {
			char now_s[32], cid_s[32], aid_s[32];
			int64_t now = (st->wall_sec ? st->wall_sec(st->clock_ud) : (int64_t)time(NULL));
			snprintf(now_s, sizeof(now_s), "%" PRId64, now);
			snprintf(cid_s, sizeof(cid_s), "%" PRId64, cid);
			snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
			const char *p[3] = {now_s, cid_s, aid_s};
			hw_app_pg_result res;
			memset(&res, 0, sizeof(res));
			(void)compat_pg_exec(st->pg,
			                     "UPDATE roblox_chat_participants SET last_read_at = $1::bigint "
			                     "WHERE conversation_id = $2::bigint AND account_id = $3::bigint",
			                     3, p, &res);
			compat_pg_result_free(&res);
		}
	}
	return resp_send_static_json(resp, 200, "{\"resultType\":\"Success\"}", is_head);
}

static int handle_notifications_unread_count(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                             int is_head) {
	int64_t count = 0;
	hw_roblox_account_session sess;
	if (st && st->pg && compat_lookup_session(st, req, &sess) && sess.account_id > 0) {
		char aid_s[32];
		snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
		const char *p[1] = {aid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(
		        st->pg,
		        "SELECT ((SELECT COUNT(*) FROM roblox_notifications "
		        "WHERE account_id = $1::bigint AND is_read = FALSE) + "
		        "(SELECT COUNT(*) FROM roblox_friendships "
		        "WHERE addressee_id = $1::bigint AND status = 'pending'))::text",
		        1, p, &res) == 0 &&
		    res.row_count > 0 && res.rows[0].cols[0]) {
			count = strtoll(res.rows[0].cols[0], NULL, 10);
			compat_pg_result_free(&res);
		} else {
			compat_pg_result_free(&res);
			memset(&res, 0, sizeof(res));
			if (compat_pg_exec(
			        st->pg,
			        "SELECT COUNT(*)::text FROM roblox_notifications WHERE account_id = $1::bigint AND is_read = FALSE",
			        1, p, &res) == 0 &&
			    res.row_count > 0 && res.rows[0].cols[0]) {
				count = strtoll(res.rows[0].cols[0], NULL, 10);
			}
			compat_pg_result_free(&res);
		}
		if (count < 0) count = 0;
	}
	char out[96];
	snprintf(out, sizeof(out), "{\"unreadNotifications\":%" PRId64 ",\"statusMessage\":\"Success\"}", count);
	return resp_send_static_json(resp, 200, out, is_head);
}

static int upsert_user_locked(compat_state *st, const char *username, compat_user *out) {
	char clean[64];
	size_t o = 0;
	if (username) {
		for (const char *p = username; *p && o + 1 < sizeof(clean); p++) {
			if (isalnum((unsigned char)*p) || *p == '_' || *p == '-') clean[o++] = *p;
		}
	}
	clean[o] = '\0';
	if (!clean[0]) snprintf(clean, sizeof(clean), "Player%" PRId64, st->next_user_id);

	for (size_t i = 0; i < st->user_count; i++) {
		if (strcasecmp(st->users[i].name, clean) == 0) {
			st->users[i].is_online = 1;
			st->active_user_id = st->users[i].id;
			*out = st->users[i];
			return 0;
		}
	}

	size_t slot = st->user_count < COMPAT_MAX_USERS ? st->user_count++ : COMPAT_MAX_USERS - 1;
	compat_user *u = &st->users[slot];
	memset(u, 0, sizeof(*u));
	u->id = st->next_user_id++;
	snprintf(u->name, sizeof(u->name), "%s", clean);
	snprintf(u->display_name, sizeof(u->display_name), "%s", clean);
	memcpy(u->description, "Player registered on holyWisp.", sizeof("Player registered on holyWisp."));
	u->robux = COMPAT_DEFAULT_ROBUX;
	u->friends_count = 3;
	u->followers_count = 1;
	u->followings_count = 3;
	u->has_verified_badge = 0;
	u->is_online = 1;
	st->active_user_id = u->id;
	*out = *u;
	return 0;
}

static int handle_auth_login(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char uname[64] = {0};
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		if (!json_extract_str((const char *)req->body, req->body_len, "cvalue", uname, sizeof(uname))) {
			json_extract_str((const char *)req->body, req->body_len, "username", uname, sizeof(uname));
		}
	}
	if (!uname[0]) memcpy(uname, "Roblox", sizeof("Roblox"));

	compat_user u;
	pthread_rwlock_wrlock(&st->lock);
	upsert_user_locked(st, uname, &u);
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"user\":{\"id\":%" PRId64 ",\"name\":", u.id) != 0 || buf_json_str_empty(&b, u.name) != 0 ||
	    buf_puts(&b, ",\"displayName\":") != 0 || buf_json_str_empty(&b, u.display_name) != 0 ||
	    buf_puts(&b, "},\"isBanned\":false}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_auth_signup(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char uname[64] = {0};
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		json_extract_str((const char *)req->body, req->body_len, "username", uname, sizeof(uname));
	}

	compat_user u;
	pthread_rwlock_wrlock(&st->lock);
	upsert_user_locked(st, uname, &u);
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"userId\":%" PRId64 ",\"starterPlaceId\":1818,\"user\":{\"id\":%" PRId64 ",\"name\":", u.id,
	               u.id) != 0 ||
	    buf_json_str_empty(&b, u.name) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
	    buf_json_str_empty(&b, u.display_name) != 0 || buf_puts(&b, "}}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_auth_logout(compat_state *st, hw_app_http_resp *resp, int is_head) {
	pthread_rwlock_wrlock(&st->lock);
	st->active_user_id = 0;
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{}") == 0 ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

// ---- Captured Roblox API parity handlers (docs/roblox-parity/api-contracts.json) --------------

static int handle_games_playability_status(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char csv[512] = {0};
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t id_count = 0;
	if (query_get_param(req->query, "universeIds", csv, sizeof(csv))) {
		id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	if (id_count == 0) {
		ids[0] = 1818;
		id_count = 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = hw_buf_append_u8(&b, '[');
	for (size_t i = 0; rc == 0 && i < id_count; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b,
		               "{\"playabilityStatus\":\"Playable\",\"isPlayable\":true,\"universeId\":%" PRId64
		               ",\"unplayableDisplayText\":null,\"playableUxTreatment\":null,"
		               "\"upsellUxTreatment\":null,\"privatePlaytestInfo\":null}",
		               ids[i]) != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && hw_buf_append_u8(&b, ']') == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_games_media_v2(int64_t universe_id, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
	compat_game g;
	find_or_synth_game(games, gcount, universe_id, &g);
	free(games);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"data\":[{\"assetTypeId\":1,\"assetType\":\"Image\",\"imageId\":%" PRId64
	               ",\"videoHash\":null,\"videoTitle\":null,\"approved\":true,\"altText\":",
	               g.place_id) != 0 ||
	    buf_json_str_empty(&b, g.title) != 0 || buf_puts(&b, "}]}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_thumbnails_games_multiget(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	char csv[512] = {0};
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t id_count = 0;
	if (query_get_param(req->query, "universeIds", csv, sizeof(csv))) {
		id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	if (id_count == 0 && gcount > 0) {
		ids[0] = games[0].universe_id;
		id_count = 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < id_count; i++) {
		compat_game g;
		find_or_synth_game(games, gcount, ids[i], &g);
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		char abs_thumb[512];
		compat_abs_thumb_url(req, g.thumbnail_url, abs_thumb, sizeof(abs_thumb));
		if (buf_printf(&b,
		               "{\"universeId\":%" PRId64 ",\"error\":null,\"thumbnails\":[{\"targetId\":%" PRId64
		               ",\"state\":\"Completed\",\"imageUrl\":",
		               g.universe_id, g.place_id) != 0 ||
		    buf_json_str_empty(&b, abs_thumb) != 0 || buf_puts(&b, ",\"version\":\"TN3\"}]}") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_thumbnails_place_gameicons(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	char csv[512] = {0};
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t id_count = 0;
	if (query_get_param(req->query, "placeIds", csv, sizeof(csv)) ||
	    query_get_param(req->query, "universeIds", csv, sizeof(csv)) ||
	    query_get_param(req->query, "assetIds", csv, sizeof(csv))) {
		id_count = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	if (id_count == 0 && gcount > 0) {
		ids[0] = games[0].place_id;
		id_count = 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < id_count; i++) {
		compat_game g;
		find_or_synth_game(games, gcount, ids[i], &g);
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		char abs_icon[512];
		compat_abs_thumb_url(req, g.icon_url, abs_icon, sizeof(abs_icon));
		if (buf_printf(&b, "{\"targetId\":%" PRId64 ",\"state\":\"Completed\",\"imageUrl\":", g.place_id) != 0 ||
		    buf_json_str_empty(&b, abs_icon) != 0 || buf_puts(&b, ",\"version\":\"TN3\"}") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_catalog_metadata(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"LCEnabledInEditorAndCatalog\":true,\"autocompleteAvatarSearchNumToDisplay\":5,"
	    "\"autocompleteOmniSearchNumToDisplay\":5,\"categoryOptimizationEnabled\":true,"
	    "\"is3dInEachItemCardAbTestingEnabled\":false,\"is3dInEachItemCardEnabled\":false,"
	    "\"isAutocompleteEnabled\":true,\"isCatalogAdsRowOnRecommendedPageEnabled\":false,"
	    "\"isCatalogSortsFromApiEnabled\":true,\"isCategoryReorgEnabled\":true,\"isCollectiblesEnabled\":true,"
	    "\"isCurrentUserAllowedToCreateShares\":false,\"isDynamicHeadsEnabled\":true,\"isJustinUiChangesEnabled\":true,"
	    "\"isPremiumIconOnItemTilesEnabled\":true,\"isPremiumPriceOnItemTilesEnabled\":true,"
	    "\"isPremiumSortEnabled\":true,\"isRecentMarketplaceUser\":false,\"isRemoveAllSubcategoryEnabled\":false,"
	    "\"numberOfCatalogItemsToDisplayOnSplash\":20,\"numberOfCatalogItemsToDisplayOnSplashOnPhone\":12,"
	    "\"timeoutOn3dThumbnailRequestInMs\":5000}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_catalog_nav_menu(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"allCategories\":1,\"categories\":[{\"category\":\"Featured\",\"taxonomy\":\"tGiqq5ecCRz59b52726269\","
	    "\"assetTypeIds\":[8,41,42,43,44,45,46,47],\"bundleTypeIds\":[1,4],\"categoryId\":0,\"name\":\"Featured\","
	    "\"orderIndex\":0,\"isSearchable\":true,\"subcategories\":[{\"subcategory\":\"Featured\","
	    "\"taxonomy\":\"tGiqq5ecCRz59b52726269\",\"assetTypeIds\":[8],\"bundleTypeIds\":[],\"subcategoryId\":0,"
	    "\"name\":\"All Featured\",\"shortName\":null}]}],\"categoriesWithCreator\":[0,1,2,3],"
	    "\"creatorFilters\":[{\"userId\":1,\"name\":\"Roblox\",\"isSelected\":false}],"
	    "\"customRobuxFilter\":5,\"defaultCategory\":0,\"defaultCategoryIdForRecommendedSearch\":0,"
	    "\"defaultCreator\":0,\"defaultCurrency\":0,\"defaultGearSubcategory\":0,\"defaultSortAggregation\":5,"
	    "\"defaultSortType\":0,\"freeFilter\":3,\"gearSubcategory\":5,\"genres\":[{\"genre\":0,\"name\":\"All\","
	    "\"isSelected\":true}],\"isGenreAllowed\":true,\"priceFilters\":[{\"currencyType\":0,\"name\":\"Any\","
	    "\"excludePriceSorts\":false}],\"robloxUserId\":1,\"robloxUserName\":\"Roblox\",\"robuxFilter\":1,"
	    "\"salesTypeFilters\":[{\"filter\":1,\"name\":\"All\"}],\"sortMenu\":{\"sortAggregations\":"
	    "[{\"sortAggregation\":5,\"name\":\"All Time\",\"isSelected\":true,\"hasSubMenu\":false,"
	    "\"isPriceRelated\":false}],\"sortOptions\":[{\"sortType\":0,\"sortOrder\":0,\"name\":\"Relevance\","
	    "\"isSelected\":true,\"hasSubMenu\":false,\"isPriceRelated\":false}]}}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_catalog_topics(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] = "{\"topics\":[{\"displayName\":\"Classic Hats\",\"originalTopicName\":\"classic_hats\"},"
	                           "{\"displayName\":\"Accessories\",\"originalTopicName\":\"accessories\"}],"
	                           "\"error\":null,\"queries\":null}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_catalog_search_v2(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char kw[128] = {0};
	query_get_param(req->query, "keyword", kw, sizeof(kw));
	int limit = query_get_limit(req->query, 30, 120);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"keyword\":") != 0 || buf_json_str(&b, kw[0] ? kw : NULL) != 0 ||
	    buf_puts(&b, ",\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[") != 0) {
		hw_buf_free(&b);
		return -1;
	}

	size_t n = sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]);
	int emitted = 0;
	for (size_t i = 0; i < n && emitted < limit; i++) {
		const compat_catalog_item *it = &CATALOG_ITEMS[i];
		if (!str_icontains(it->name, kw) && !str_icontains(it->description, kw)) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b,
		               "{\"id\":%" PRId64 ",\"itemType\":\"Asset\",\"assetType\":%d,\"bundleType\":0,"
		               "\"bundledItems\":[{\"id\":%" PRId64 ",\"name\":",
		               it->id, it->asset_type, it->id) != 0 ||
		    buf_json_str_empty(&b, it->name) != 0 ||
		    buf_printf(&b,
		               ",\"type\":\"Asset\",\"assetType\":%d,\"supportsHeadShapes\":false}],"
		               "\"collectibleItemId\":\"\",\"name\":",
		               it->asset_type) != 0 ||
		    buf_json_str_empty(&b, it->name) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
		    buf_json_str_empty(&b, it->description) != 0 ||
		    buf_printf(&b,
		               ",\"productId\":%" PRId64 ",\"itemStatus\":[],\"itemRestrictions\":[\"None\"],"
		               "\"creatorHasVerifiedBadge\":true,\"creatorType\":\"User\",\"creatorTargetId\":%" PRId64
		               ",\"creatorName\":",
		               it->id + 50000000, it->creator_id) != 0 ||
		    buf_json_str_empty(&b, it->creator_name) != 0 ||
		    buf_printf(&b,
		               ",\"price\":%" PRId64 ",\"lowestPrice\":%" PRId64 ",\"lowestResalePrice\":%" PRId64
		               ",\"favoriteCount\":%" PRId64 ",\"hasResellers\":false,\"isRecolorable\":false,"
		               "\"itemCreatedUtc\":\"2012-01-01T00:00:00Z\",\"offSaleDeadline\":null,"
		               "\"saleLocationType\":\"ShopAndAllGames\",\"taxonomy\":[{\"taxonomyId\":\"tGiqq5ec\","
		               "\"taxonomyName\":\"Accessories\"}],\"totalQuantity\":0,"
		               "\"unitsAvailableForConsumption\":0}",
		               it->price, it->price, it->price, it->favorite_count) != 0) {
			rc = -1;
			break;
		}
		emitted++;
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_economy_asset_details_v2(const compat_state *st, int64_t asset_id, hw_app_http_resp *resp,
                                           int is_head) {
	const compat_catalog_item *found = NULL;
	size_t n = sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]);
	for (size_t i = 0; i < n; i++) {
		if (CATALOG_ITEMS[i].id == asset_id) {
			found = &CATALOG_ITEMS[i];
			break;
		}
	}
	compat_catalog_item synth;
	char synth_name[128];
	char synth_desc[256];
	int got_db = 0;
	int is_place = 0;
	int64_t icon_asset_id = 0;
	if (!found) {
		size_t ng = sizeof(FALLBACK_GAMES) / sizeof(FALLBACK_GAMES[0]);
		for (size_t i = 0; i < ng; i++) {
			if (FALLBACK_GAMES[i].place_id == asset_id) {
				snprintf(synth_name, sizeof(synth_name), "%s",
				         asset_id == 1818 ? "Crossroads" : FALLBACK_GAMES[i].title);
				snprintf(synth_desc, sizeof(synth_desc), "%s", FALLBACK_GAMES[i].description);
				synth.id = asset_id;
				synth.asset_type = 9; // Place
				synth.name = synth_name;
				synth.description = synth_desc;
				synth.creator_name = FALLBACK_GAMES[i].creator;
				synth.creator_id = FALLBACK_GAMES[i].creator_id;
				synth.price = 0;
				synth.favorite_count = 0;
				found = &synth;
				is_place = 1;
				if (asset_id == 1818) icon_asset_id = 80122906740766LL;
				break;
			}
		}
	}
	if (!found && st && st->pg && asset_id > 0) {
		char id_buf[32];
		snprintf(id_buf, sizeof(id_buf), "%" PRId64, asset_id);
		const char *params[1] = {id_buf};
		hw_app_pg_result res = {0};
		if (compat_pg_exec(st->pg,
		                   "SELECT name, COALESCE(description, ''), COALESCE(price_robux, 0)::text "
		                   "FROM roblox_market_listings WHERE item_key = $1 OR roblox_asset_id::text = $1 LIMIT 1",
		                   1, params, &res) == 0 &&
		    res.row_count == 1 && res.rows[0].col_count >= 3 && res.rows[0].cols[0] && res.rows[0].cols[0][0]) {
			snprintf(synth_name, sizeof(synth_name), "%s", res.rows[0].cols[0]);
			snprintf(synth_desc, sizeof(synth_desc), "%s",
			         res.rows[0].cols[1] ? res.rows[0].cols[1] : "Classic Roblox asset preserved on holyWisp.");
			synth.id = asset_id;
			synth.asset_type = 8;
			synth.name = synth_name;
			synth.description = synth_desc;
			synth.creator_name = "Roblox";
			synth.creator_id = 1;
			synth.price = res.rows[0].cols[2] ? (int)strtol(res.rows[0].cols[2], NULL, 10) : 0;
			synth.favorite_count = 100;
			found = &synth;
			got_db = 1;
		}
		compat_pg_result_free(&res);
	}
	if (!found && !got_db) {
		snprintf(synth_name, sizeof(synth_name), "Asset #%" PRId64, asset_id);
		synth.id = asset_id;
		synth.asset_type = 8;
		synth.name = synth_name;
		synth.description = "Classic Roblox asset preserved on holyWisp.";
		synth.creator_name = "Roblox";
		synth.creator_id = 1;
		synth.price = 0;
		synth.favorite_count = 100;
		found = &synth;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	int64_t target_id = is_place ? 0 : found->id;
	int64_t product_id = is_place ? 0 : (found->id + 50000000);
	const char *created_iso = is_place ? "2007-05-01T01:07:04.78Z" : "2012-01-01T00:00:00Z";
	const char *is_pub_domain = is_place ? "false" : "true";
	if (buf_printf(&b,
	               "{\"TargetId\":%" PRId64 ",\"ProductType\":null,\"AssetId\":%" PRId64 ",\"ProductId\":%" PRId64
	               ",\"Name\":",
	               target_id, found->id, product_id) != 0 ||
	    buf_json_str_empty(&b, found->name) != 0 || buf_puts(&b, ",\"Description\":") != 0 ||
	    buf_json_str_empty(&b, found->description) != 0 ||
	    buf_printf(&b, ",\"AssetTypeId\":%d,\"Creator\":{\"Id\":%" PRId64 ",\"Name\":", found->asset_type,
	               found->creator_id) != 0 ||
	    buf_json_str_empty(&b, found->creator_name) != 0 ||
	    buf_printf(&b,
	               ",\"CreatorType\":\"User\",\"CreatorTargetId\":%" PRId64 ",\"HasVerifiedBadge\":true},"
	               "\"IconImageAssetId\":%" PRId64 ",\"Created\":\"%s\",\"Updated\":\"2026-01-01T00:00:00Z\","
	               "\"PriceInRobux\":null,\"PriceInTickets\":null,\"Sales\":%" PRId64 ",\"IsNew\":false,"
	               "\"IsForSale\":false,\"IsPublicDomain\":%s,\"IsLimited\":false,\"IsLimitedUnique\":false,"
	               "\"Remaining\":null,\"MinimumMembershipLevel\":0,\"ContentRatingTypeId\":0,"
	               "\"SaleAvailabilityLocations\":null,\"SaleLocation\":null,\"CollectibleItemId\":null,"
	               "\"CollectibleProductId\":null,\"CollectiblesItemDetails\":null,\"TimedOptions\":null}",
	               found->creator_id, icon_asset_id, created_iso, found->favorite_count, is_pub_domain) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_groups_metadata(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"groupLimit\":100,\"currentGroupCount\":0,\"groupStatusMaxLength\":255,"
	    "\"areProfileGroupsHidden\":false,\"areGroupBansEnabled\":true,\"canEnableGroupNotifications\":true,"
	    "\"isGroupDetailsPolicyEnabled\":true,\"showPreviousGroupNames\":true}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_groups_search_metadata(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"SuggestedGroupKeywords\":[\"Building\",\"Roleplay\",\"Classic\",\"Development\",\"Studios\"],"
	    "\"ShowFriendsGroupsSort\":false}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_locales(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"data\":[{\"locale\":{\"id\":1,\"locale\":\"en_us\",\"name\":\"English(US)\","
	    "\"nativeName\":\"English\",\"language\":{\"id\":41,\"name\":\"English\",\"nativeName\":\"English\","
	    "\"languageCode\":\"en\",\"isRightToLeft\":false}},\"isEnabledForFullExperience\":true,"
	    "\"isEnabledForSignupAndLogin\":true,\"isEnabledForInGameUgc\":true}]}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_locales_user_locus(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"signupAndLogin\":{\"id\":1,\"locale\":\"en_us\",\"name\":\"English(US)\","
	    "\"nativeName\":\"English\",\"language\":{\"id\":41,\"name\":\"English\",\"nativeName\":\"English\","
	    "\"languageCode\":\"en\",\"isRightToLeft\":false}},\"generalExperience\":{\"id\":1,\"locale\":\"en_us\","
	    "\"name\":\"English(US)\",\"nativeName\":\"English\",\"language\":{\"id\":41,\"name\":\"English\","
	    "\"nativeName\":\"English\",\"languageCode\":\"en\",\"isRightToLeft\":false}},"
	    "\"ugc\":{\"id\":1,\"locale\":\"en_us\",\"name\":\"English(US)\",\"nativeName\":\"English\","
	    "\"language\":{\"id\":41,\"name\":\"English\",\"nativeName\":\"English\",\"languageCode\":\"en\","
	    "\"isRightToLeft\":false}},\"showRobloxTranslations\":true}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_explore_sort_ids(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"genreToSortId\":{\"action\":\"top-playing-now\",\"adventure\":\"top-playing-now\","
	    "\"entertainment\":\"top-playing-now\",\"obby_and_platformer\":\"top-playing-now\","
	    "\"party_and_casual\":\"top-playing-now\",\"puzzle\":\"top-playing-now\","
	    "\"roleplay_and_avatar_sim\":\"top-playing-now\",\"rpg\":\"top-playing-now\","
	    "\"shooter\":\"top-playing-now\",\"shopping\":\"top-playing-now\",\"simulation\":\"top-playing-now\","
	    "\"sports_and_racing\":\"top-playing-now\",\"strategy\":\"top-playing-now\","
	    "\"survival\":\"top-playing-now\"}}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_explore_sorts(hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(
	    &b,
	    "{\"header\":{\"layoutData\":{},\"sorts\":null},\"nextSortsPageToken\":\"\",\"sorts\":[{\"appliedFilters\":"
	    "\"\",\"contentType\":\"Games\",\"filters\":[{\"defaultOptionId\":\"all\",\"filterDisplayName\":\"Device\","
	    "\"filterId\":\"device\",\"filterLayoutData\":{},\"filterOptions\":[{\"optionContextTag\":\"\","
	    "\"optionDisplayName\":\"All\",\"optionId\":\"all\"}],\"filterType\":\"Dropdown\",\"inactiveOptionIds\":[\"\"],"
	    "\"selectedOptionId\":\"all\"}],\"gameSetTargetId\":0,\"gameSetTypeId\":23,\"games\":[");
	size_t limit = gcount > 12 ? 12 : gcount;
	for (size_t i = 0; rc == 0 && i < limit; i++) {
		const compat_game *g = &games[i];
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_puts(&b, "{\"ageRecommendationDisplayName\":\"All Ages\",\"contentMaturity\":\"minimal\","
		                 "\"genreL1\":") != 0 ||
		    buf_json_str_empty(&b, g->genre) != 0 ||
		    buf_puts(&b, ",\"isSponsored\":false,\"minimumAge\":0,\"name\":") != 0 ||
		    buf_json_str_empty(&b, g->title) != 0 ||
		    buf_printf(&b,
		               ",\"nativeAdData\":\"\",\"playerCount\":%" PRId64 ",\"rootPlaceId\":%" PRId64
		               ",\"totalDownVotes\":%" PRId64 ",\"totalUpVotes\":%" PRId64 ",\"universeId\":%" PRId64 "}",
		               g->playing, g->place_id, g->downvotes, g->upvotes, g->universe_id) != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && buf_puts(&b, "],\"id\":\"top-playing-now\",\"primarySortId\":1,\"secondarySortId\":0,"
	                            "\"sortDisplayName\":\"Top Playing Now\",\"sortId\":\"top-playing-now\","
	                            "\"subtitle\":\"Popular on holyWisp\",\"topicLayoutData\":{\"infoText\":\"\","
	                            "\"playButtonStyle\":\"Default\"},\"treatmentType\":\"Carousel\"}]}") == 0) {
		rc = resp_send_json(resp, 200, &b, is_head);
	} else {
		rc = -1;
	}
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_omni_search(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
	if (!games) return -1;
	size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);

	char kw[128] = {0};
	query_get_param(req->query, "searchQuery", kw, sizeof(kw));

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(
	    &b, "{\"filteredSearchQuery\":null,\"nextPageToken\":\"\",\"paginationMethod\":\"Offset\",\"sdui\":null,"
	        "\"searchResults\":[{\"contentGroupType\":\"Game\",\"topicId\":\"experiences\",\"contents\":[");
	int emitted = 0;
	for (size_t i = 0; rc == 0 && i < gcount && emitted < 16; i++) {
		const compat_game *g = &games[i];
		if (kw[0] && !str_icontains(g->title, kw) && !str_icontains(g->creator, kw) && !str_icontains(g->genre, kw))
			continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_printf(&b,
		               "{\"ageRecommendationDisplayName\":\"All Ages\",\"canonicalUrlPath\":\"/games/%" PRId64
		               "\",\"contentId\":%" PRId64 ",\"contentMaturity\":\"minimal\",\"contentType\":\"Game\","
		               "\"creatorHasVerifiedBadge\":true,\"creatorId\":%" PRId64 ",\"creatorName\":",
		               g->place_id, g->universe_id, g->creator_id) != 0 ||
		    buf_json_str_empty(&b, g->creator) != 0 ||
		    buf_puts(&b, ",\"defaultLayoutData\":{},\"description\":") != 0 ||
		    buf_json_str_empty(&b, g->description) != 0 ||
		    buf_puts(&b, ",\"emphasis\":false,\"isSponsored\":false,\"minimumAge\":0,\"name\":") != 0 ||
		    buf_json_str_empty(&b, g->title) != 0 ||
		    buf_printf(&b,
		               ",\"nativeAdData\":\"\",\"playerCount\":%" PRId64 ",\"primaryWideVideoAssetId\":null,"
		               "\"rootPlaceId\":%" PRId64 ",\"totalDownVotes\":%" PRId64 ",\"totalUpVotes\":%" PRId64
		               ",\"universeId\":%" PRId64 "}",
		               g->playing, g->place_id, g->downvotes, g->upvotes, g->universe_id) != 0) {
			rc = -1;
			break;
		}
		emitted++;
	}
	if (rc == 0 && buf_puts(&b, "]}],\"sorts\":[{\"feedItemKey\":null,\"topicId\":\"experiences\",\"topicLayoutData\":{"
	                            "\"componentType\":\"Grid\",\"containedTile\":false,\"enableCollectionGrid\":true,"
	                            "\"enableCollectionLayout\":true,\"minNumOfRows\":1,\"numOfRows\":4,"
	                            "\"personalizedRecommendationsSurfaceKey\":\"search\"},\"treatmentType\":null}],"
	                            "\"vertical\":\"all\"}") == 0) {
		rc = resp_send_json(resp, 200, &b, is_head);
	} else {
		rc = -1;
	}
	hw_buf_free(&b);
	free(games);
	return rc;
}

static int handle_experience_guidelines(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"ageRecommendationDetails\":{\"descriptorUsages\":[{\"contains\":false,"
	    "\"descriptor\":{\"complianceApiSupported\":true,\"displayName\":\"Mild Violence\","
	    "\"iconUrl\":\"/icons/roblox/verified.svg\",\"name\":\"violence\"},"
	    "\"descriptorDimensionUsages\":[{\"dimensionName\":\"presence\",\"dimensionValue\":\"none\"}],"
	    "\"followsComplianceApi\":true,\"name\":\"violence\"}],\"summary\":{\"ageRecommendation\":{"
	    "\"contentMaturity\":\"minimal\",\"displayName\":\"Minimal\",\"displayNameWithHeaderShort\":\"Maturity: Minimal\","
	    "\"minimumAge\":0,\"minimumAgeDisplay\":\"All Ages\"}}},\"contentLanguage\":\"en\","
	    "\"headerDisplayName\":\"Content Maturity\",\"headerDisplayNameShort\":\"Maturity\"}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static const char COMPAT_POLICY_SAFE_JSON[] =
    "{\"isSubjectToChinaPolicies\":false,\"IsSubjectToChinaPolicies\":false,"
    "\"isLuobuServer\":false,\"IsLuobuServer\":false,"
    "\"isLuobu\":false,\"IsLuobu\":false,"
    "\"UseLuobuDefault\":false,\"useLuobuDefault\":false,"
    "\"IsChinaPolicy\":false,\"isChinaPolicy\":false,"
    "\"useLuobuAuthentication\":false,\"UseLuobuAuthentication\":false,"
    "\"useWechatQQAuthentication\":false,\"UseWechatQQAuthentication\":false,"
    "\"shouldShowLuobuWarning\":false,\"ShouldShowLuobuWarning\":false,"
    "\"showLuobuWarningToast\":false,\"ShowLuobuWarningToast\":false,"
    "\"disableLuobuWarningToast\":true,\"DisableLuobuWarningToast\":true,"
    "\"enableLuobu\":false,\"EnableLuobu\":false,"
    "\"enableLuobuInGameUpsell\":false,\"EnableLuobuInGameUpsell\":false,"
    "\"DisplayCheckboxUpdate\":false,\"displayCheckboxUpdate\":false,"
    "\"ShouldShowEducationalPopup\":false,\"shouldShowEducationalPopup\":false,"
    "\"ShouldShowInGameWarning\":false,\"shouldShowInGameWarning\":false,"
    "\"ShowInGameWarning\":false,\"showInGameWarning\":false,"
    "\"ShouldShowReminderOfNorms\":false,\"shouldShowReminderOfNorms\":false,"
    "\"ShowReminderOfNorms\":false,\"showReminderOfNorms\":false,"
    "\"EnableReminderOfNorms\":false,\"enableReminderOfNorms\":false,"
    "\"IsReminderOfNormsEnabled\":false,\"isReminderOfNormsEnabled\":false,"
    "\"shouldShow\":false,\"enabled\":false,\"reminderEnabled\":false,\"showReminder\":false,"
    "\"ShouldShowVng\":false,\"shouldShowVng\":false,"
    "\"isSubjectToVngPolicies\":false,\"IsSubjectToVngPolicies\":false,"
    "\"isTencentLinkingEnabled\":false,\"IsTencentLinkingEnabled\":false,"
    "\"arePaidRandomItemsRestricted\":false,\"isPaidItemTradingAllowed\":true,"
    "\"isEligibleToPurchaseCommerceProduct\":false,\"isEligibleToPurchaseSubscription\":false,"
    "\"isContentSharingAllowed\":true,\"areAdsAllowed\":false,"
    "\"allowedExternalLinkReferences\":[\"Discord\",\"YouTube\",\"Twitch\",\"Guilded\"],"
    "\"isPhotoToAvatarAllowed\":false,\"canUseChat\":true,\"canUseVoice\":true,"
    "\"MarketplaceDisabledCategories\":\"\","
    "\"LoginManager\":{\"UserFacingWebsite\":\"https://roblox.int.eli.gift\"},"
    "\"WhatsNewWindow\":{\"Enabled\":false},"
    "\"Toolbox\":{\"Enabled\":true,\"DisableMarketplaceAndRecents\":false,"
    "\"MarketplaceDisabledCategories\":\"\",\"MarketplaceShouldUsePluginCreatorWhitelist\":false,"
    "\"DisableRatings\":false,\"HideNonRelevanceSorts\":false,\"HideVerifiedCreatorBadges\":false,"
    "\"DisableAutocomplete\":false,\"MaxAudioLength\":420,\"ShowRobloxCreatedAssets\":false}}";

static int handle_guac_bundle(const char *bundle, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (strcmp(bundle, "studio") == 0) {
		const char *scheme = compat_req_scheme(req);
		const char *host = compat_req_host(req);
		hw_buf b;
		hw_buf_init(&b);
		int rc = buf_printf(
		    &b,
		    "{\"isSubjectToChinaPolicies\":false,\"IsSubjectToChinaPolicies\":false,"
		    "\"ArePaidRandomItemsRestricted\":false,\"IsPaidItemTradingAllowed\":true,"
		    "\"IsContentSharingAllowed\":true,\"IsEligibleToPurchaseSubscription\":true,"
		    "\"MarketplaceDisabledCategories\":\"\","
		    "\"LoginManager\":{\"UserFacingWebsite\":\"%s://%s\"},"
		    "\"WhatsNewWindow\":{\"Enabled\":false},"
		    "\"Toolbox\":{\"Enabled\":true,\"DisableMarketplaceAndRecents\":false,"
		    "\"MarketplaceDisabledCategories\":\"\",\"MarketplaceShouldUsePluginCreatorWhitelist\":false,"
		    "\"DisableRatings\":false,\"HideNonRelevanceSorts\":false,\"HideVerifiedCreatorBadges\":false,"
		    "\"DisableAutocomplete\":false,\"MaxAudioLength\":420,\"ShowRobloxCreatedAssets\":false}}",
		    scheme, host);
		int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
		hw_buf_free(&b);
		return out;
	}
	if (strcmp(bundle, "app-policy") == 0 || strcmp(bundle, "in-experience") == 0 ||
	    strcmp(bundle, "core-scripts") == 0 || strcmp(bundle, "player-policy") == 0) {
		static const char JSON[] =
		    "{\"AboutPageType\":\"Default\",\"AccountPickerEnabled\":false,\"AccountProviderName\":\"Roblox\","
		    "\"AccountSwitcherEnabled\":false,\"AccountType\":\"Standard\","
		    "\"AddUserAgreementIdsToSignupRequest\":false,\"AlwaysFetchFriendRecommendations\":false,"
		    "\"AmpV2VpcExcludedRequestTypes\":[],\"AppThemesAccess\":\"All\","
		    "\"AvatarEditorShowBuyRobuxOnTopBar\":true,"
		    "\"isSubjectToChinaPolicies\":false,\"IsSubjectToChinaPolicies\":false,"
		    "\"isLuobuServer\":false,\"IsLuobuServer\":false,"
		    "\"isLuobu\":false,\"IsLuobu\":false,"
		    "\"UseLuobuDefault\":false,\"useLuobuDefault\":false,"
		    "\"IsChinaPolicy\":false,\"isChinaPolicy\":false,"
		    "\"useLuobuAuthentication\":false,\"UseLuobuAuthentication\":false,"
		    "\"useWechatQQAuthentication\":false,\"UseWechatQQAuthentication\":false,"
		    "\"shouldShowLuobuWarning\":false,\"ShouldShowLuobuWarning\":false,"
		    "\"showLuobuWarningToast\":false,\"ShowLuobuWarningToast\":false,"
		    "\"disableLuobuWarningToast\":true,\"DisableLuobuWarningToast\":true,"
		    "\"enableLuobu\":false,\"EnableLuobu\":false,"
		    "\"enableLuobuInGameUpsell\":false,\"EnableLuobuInGameUpsell\":false,"
		    "\"DisplayCheckboxUpdate\":false,\"displayCheckboxUpdate\":false,"
		    "\"ShouldShowEducationalPopup\":false,\"shouldShowEducationalPopup\":false,"
		    "\"ShouldShowInGameWarning\":false,\"shouldShowInGameWarning\":false,"
		    "\"ShowInGameWarning\":false,\"showInGameWarning\":false,"
		    "\"ShouldShowReminderOfNorms\":false,\"shouldShowReminderOfNorms\":false,"
		    "\"ShowReminderOfNorms\":false,\"showReminderOfNorms\":false,"
		    "\"EnableReminderOfNorms\":false,\"enableReminderOfNorms\":false,"
		    "\"IsReminderOfNormsEnabled\":false,\"isReminderOfNormsEnabled\":false,"
		    "\"shouldShow\":false,\"enabled\":false,\"reminderEnabled\":false,\"showReminder\":false,"
		    "\"ShouldShowVng\":false,\"shouldShowVng\":false,"
		    "\"isSubjectToVngPolicies\":false,\"IsSubjectToVngPolicies\":false,"
		    "\"isTencentLinkingEnabled\":false,\"IsTencentLinkingEnabled\":false,"
		    "\"MarketplaceDisabledCategories\":\"\","
		    "\"LoginManager\":{\"UserFacingWebsite\":\"https://roblox.int.eli.gift\"},"
		    "\"WhatsNewWindow\":{\"Enabled\":false},"
		    "\"Toolbox\":{\"Enabled\":true,\"DisableMarketplaceAndRecents\":false,"
		    "\"MarketplaceDisabledCategories\":\"\",\"MarketplaceShouldUsePluginCreatorWhitelist\":false,"
		    "\"DisableRatings\":false,\"HideNonRelevanceSorts\":false,\"HideVerifiedCreatorBadges\":false,"
		    "\"DisableAutocomplete\":false,\"MaxAudioLength\":420,\"ShowRobloxCreatedAssets\":false}}";
		return resp_send_static_json(resp, 200, JSON, is_head);
	}
	if (strcmp(bundle, "content-rating-logo") == 0) {
		return resp_send_static_json(resp, 200, "{\"displayBrazilRatingLogo\":false,\"displayItalyRatingLogo\":false}",
		                             is_head);
	}
	if (strcmp(bundle, "cookie-policy") == 0) {
		static const char JSON[] = "{\"EssentialCookieList\":[],\"NonEssentialCookieList\":[\"RBXSessionTracker\"],"
		                           "\"RestrictNonEssentialTrackingConsent\":false,\"ShouldCallEvidon\":false,"
		                           "\"ShouldDisplayCookieBannerV3\":false}";
		return resp_send_static_json(resp, 200, JSON, is_head);
	}
	if (strcmp(bundle, "creator-hub-footer-link") == 0) {
		return resp_send_static_json(resp, 200, "{\"showGermanyOnlyLink\":false}", is_head);
	}
	if (strcmp(bundle, "creator-hub-store") == 0) {
		return resp_send_static_json(resp, 200, "{\"showCreatorStoreLink\":true}", is_head);
	}
	if (strcmp(bundle, "footer-ui") == 0) {
		return resp_send_static_json(resp, 200, "{\"IsPrivacyChoiceModalEnabled\":false}", is_head);
	}
	if (strcmp(bundle, "intl-auth-compliance") == 0) {
		return resp_send_static_json(
		    resp, 200,
		    "{\"disableSignupCheckbox\":false,\"isSubjectToChinaPolicies\":false,\"IsSubjectToChinaPolicies\":false,"
		    "\"disableLuobuWarningToast\":true,\"DisableLuobuWarningToast\":true}",
		    is_head);
	}
	if (strcmp(bundle, "vng-buy-robux") == 0) {
		return resp_send_static_json(
		    resp, 200,
		    "{\"shouldShowVng\":false,\"ShouldShowVng\":false,\"isSubjectToVngPolicies\":false,"
		    "\"isSubjectToChinaPolicies\":false,\"IsSubjectToChinaPolicies\":false}",
		    is_head);
	}
	if (strcmp(bundle, "web-plus-identity-badge") == 0) {
		return resp_send_static_json(resp, 200, "{\"plusIdentityBadgeEnabled\":false}", is_head);
	}
	if (strcmp(bundle, "web-rename-friends") == 0) {
		return resp_send_static_json(
		    resp, 200, "{\"connectionsToFriendsRenameEnabled\":false,\"renameFriendsToConnections\":false}", is_head);
	}
	return resp_send_static_json(resp, 200, COMPAT_POLICY_SAFE_JSON, is_head);
}

static int handle_pep_layer(const char *layer, hw_app_http_resp *resp, int is_head) {
	if (strcmp(layer, "CreatorHub.CreatorDocumentation.Search.UserId") == 0) {
		return resp_send_static_json(resp, 200, "{\"searchVersion\":null}", is_head);
	}
	if (strcmp(layer, "CreatorHub.Navigation.User") == 0) {
		static const char JSON[] = "{\"UpdatedIA\":null,\"creatorEventsVariant\":null,\"disableProducts\":null,"
		                           "\"enableAssistant\":null,\"enableLuobu\":false,\"enableNotificationsM2\":null}";
		return resp_send_static_json(resp, 200, JSON, is_head);
	}
	if (strcmp(layer, "CreatorHub.Navigation") == 0) {
		static const char JSON[] = "{\"UpdatedIA\":null,\"creatorEventsVariant\":null,\"disableProducts\":[\"none\"],"
		                           "\"enableAssistant\":null,\"enableLuobu\":false,\"enableNotificationsM2\":null}";
		return resp_send_static_json(resp, 200, JSON, is_head);
	}
	if (strcmp(layer, "CreatorHub.TalentHub.UserId") == 0) {
		return resp_send_static_json(resp, 200, "{\"enableTalentHubV2M2\":null}", is_head);
	}
	if (strcmp(layer, "Website.Login.CrossDeviceLogin.DisplayCode") == 0) {
		static const char JSON[] =
		    "{\"alt_device_specific_instruction\":null,\"alt_instruction\":null,\"alt_title\":null}";
		return resp_send_static_json(resp, 200, JSON, is_head);
	}
	return resp_send_static_json(resp, 200, "{}", is_head);
}

static int handle_pep_values(int64_t project_id, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(
	    &b,
	    "{\"layers\":{\"AccountManagement.VerifiedParentalConsent.ChildExperience\":{\"experimentName\":null,"
	    "\"experimentVariant\":\"default\",\"holdoutGroupExperimentName\":null,\"isAudienceMember\":null,"
	    "\"isAudienceSpecified\":false,\"parameters\":{},\"primaryUnit\":\"BrowserTrackerId\","
	    "\"primaryUnitValue\":null,\"reassignedExperimentVariant\":null,\"segment\":0},"
	    "\"Website.Login\":{\"experimentName\":null,\"experimentVariant\":\"default\","
	    "\"holdoutGroupExperimentName\":null,\"isAudienceMember\":null,\"isAudienceSpecified\":false,"
	    "\"parameters\":{\"IsLoginBackgroundImageEnabled\":true,\"IsLoginUiUpdatesEnabled\":true,"
	    "\"IsLoginWithOtpEnabled\":false,\"LandingBackgroundClass\":\"default\",\"LoginBackgroundClass\":\"default\","
	    "\"generatedExperimentVariantDistributionVariable\":0,\"loginSilentUpgradeBrowserCheck\":0,"
	    "\"shouldDisplayBrazilAgeRating\":false,\"variant\":0},\"primaryUnit\":\"BrowserTrackerId\","
	    "\"primaryUnitValue\":1,\"reassignedExperimentVariant\":null,\"segment\":0}");

	// Dynamically echo every requested layer key from {"layers":{"LayerName":{...},...}}
	if (rc == 0 && req && req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		const char *layers_val = NULL;
		const char *body = (const char *)req->body;
		const char *end = body + req->body_len;
		if (json_find_key_val(body, req->body_len, "layers", &layers_val) && layers_val < end && *layers_val == '{') {
			const char *p = layers_val + 1;
			int emitted = 0;
			while (p < end && emitted < 32 && rc == 0) {
				while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
				if (p >= end || *p == '}') break;
				if (*p == '"') {
					char lname[128] = "";
					if (!json_parse_quoted(p, end, lname, sizeof(lname))) break;
					p++;
					while (p < end && *p != '"') {
						if (*p == '\\' && p + 1 < end)
							p += 2;
						else
							p++;
					}
					if (p < end) p++;
					while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
					if (p < end && *p == ':') {
						p++;
						if (lname[0] &&
						    strcmp(lname, "AccountManagement.VerifiedParentalConsent.ChildExperience") != 0 &&
						    strcmp(lname, "Website.Login") != 0) {
							rc |= hw_buf_append_u8(&b, ',');
							rc |= buf_json_str_empty(&b, lname);
							rc |= buf_puts(
							    &b,
							    ":{\"experimentName\":null,\"experimentVariant\":\"default\","
							    "\"holdoutGroupExperimentName\":null,\"isAudienceMember\":false,"
							    "\"isAudienceSpecified\":false,\"parameters\":{},\"primaryUnit\":\"MachineId\","
							    "\"primaryUnitValue\":null,\"reassignedExperimentVariant\":null,\"segment\":0}");
							emitted++;
						}
						while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
						if (p < end && *p == '{') {
							int vdepth = 0;
							int in_str = 0;
							while (p < end) {
								if (*p == '"' && *(p - 1) != '\\')
									in_str = !in_str;
								else if (!in_str) {
									if (*p == '{')
										vdepth++;
									else if (*p == '}') {
										vdepth--;
										if (vdepth == 0) {
											p++;
											break;
										}
									}
								}
								p++;
							}
						} else {
							while (p < end && *p != ',' && *p != '}') p++;
						}
					}
				} else {
					p++;
				}
			}
		}
	}

	if (rc == 0) {
		rc = buf_printf(&b,
		                "},\"platformType\":\"Web\",\"platformTypeId\":1,\"projectId\":%" PRId64
		                ",\"publishedAt\":1770000000,\"userAgent\":\"holyWisp\",\"version\":1}",
		                project_id);
	}
	if (rc == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int64_t compat_now_sec(const compat_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static size_t compat_b64url_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
	size_t n = hw_base64_encode(in, len, out, out_cap);
	if (n == 0) return 0;
	for (size_t i = 0; i < n; i++) {
		if (out[i] == '+')
			out[i] = '-';
		else if (out[i] == '/')
			out[i] = '_';
	}
	while (n > 0 && out[n - 1] == '=') {
		out[--n] = '\0';
	}
	return n;
}

static int buf_append_url_encoded(hw_buf *b, const char *s) {
	if (!s) return 0;
	static const unsigned char SAFE[256] = {
	    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
	    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1,
	    ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1,
	    ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1,
	    ['y'] = 1, ['z'] = 1, ['-'] = 1, ['_'] = 1, ['.'] = 1, ['~'] = 1,
	};
	static const char HEX[] = "0123456789ABCDEF";
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		const unsigned char *run = p;
		while (*p && SAFE[*p]) p++;
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		char esc[3] = {'%', HEX[c >> 4], HEX[c & 0x0f]};
		if (hw_buf_append(b, esc, 3) != 0) return -1;
	}
	return 0;
}

static int handle_oidc_config(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	const char *scheme = compat_req_scheme(req);
	const char *host = compat_req_host(req);
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"issuer\":\"%s://%s/oauth/\","
	               "\"authorization_endpoint\":\"%s://%s/oauth/v1/authorize\","
	               "\"token_endpoint\":\"%s://%s/oauth/v1/token\","
	               "\"introspection_endpoint\":\"%s://%s/oauth/v1/token/introspect\","
	               "\"revocation_endpoint\":\"%s://%s/oauth/v1/token/revoke\","
	               "\"resources_endpoint\":\"%s://%s/oauth/v1/token/resources\","
	               "\"userinfo_endpoint\":\"%s://%s/oauth/v1/userinfo\","
	               "\"jwks_uri\":\"%s://%s/oauth/v1/certs\","
	               "\"registration_endpoint\":\"%s://%s/oauth/v1/register\","
	               "\"service_documentation\":\"%s://%s/docs\","
	               "\"scopes_supported\":[\"openid\",\"profile\"],\"response_types_supported\":[\"code\"],"
	               "\"subject_types_supported\":[\"public\"],\"id_token_signing_alg_values_supported\":[\"ES256\"],"
	               "\"claims_supported\":[\"sub\",\"name\",\"nickname\",\"preferred_username\","
	               "\"created_at\",\"profile\"],"
	               "\"token_endpoint_auth_methods_supported\":[\"client_secret_basic\",\"client_secret_post\"],"
	               "\"code_challenge_methods_supported\":[\"S256\"]}",
	               scheme, host, scheme, host, scheme, host, scheme, host, scheme, host, scheme, host, scheme, host,
	               scheme, host, scheme, host, scheme, host) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int compat_is_oauth_token_revoked(compat_state *st, const char *tok) {
	if (!st || !tok || !tok[0]) return 0;
	int revoked = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; i < COMPAT_MAX_REVOKED_TOKENS; i++) {
		if (st->revoked_oauth_tokens[i][0] && strcmp(st->revoked_oauth_tokens[i], tok) == 0) {
			revoked = 1;
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
	return revoked;
}

static void compat_revoke_oauth_token(compat_state *st, const char *tok) {
	if (!st || !tok || !tok[0]) return;
	pthread_rwlock_wrlock(&st->lock);
	size_t slot = st->revoked_oauth_head % COMPAT_MAX_REVOKED_TOKENS;
	st->revoked_oauth_head = (st->revoked_oauth_head + 1u) % COMPAT_MAX_REVOKED_TOKENS;
	snprintf(st->revoked_oauth_tokens[slot], sizeof(st->revoked_oauth_tokens[slot]), "%s", tok);
	pthread_rwlock_unlock(&st->lock);
}

// Resolves only an authenticated session (session lookup callback or valid .ROBLOSECURITY
// studio session cookie). Returns 1 on success, 0 when unauthenticated.
static int resolve_strict_session_user(compat_state *st, const hw_app_http_req *req, compat_user *out) {
	pthread_rwlock_rdlock(&g_compat_provider_lock);
	hw_roblox_session_lookup_fn lookup = g_session_lookup;
	pthread_rwlock_unlock(&g_compat_provider_lock);

	if (!lookup && st->pg) lookup = hw_roblox_account_session_lookup();
	if (lookup) {
		hw_roblox_account_session sess;
		char serr[128];
		memset(&sess, 0, sizeof(sess));
		serr[0] = '\0';
		if (lookup(req, st->pg, &sess, serr, sizeof(serr)) == 1 && sess.account_id > 0) {
			memset(out, 0, sizeof(*out));
			out->id = sess.account_id;
			snprintf(out->name, sizeof(out->name), "%s", sess.username[0] ? sess.username : "Player");
			snprintf(out->display_name, sizeof(out->display_name), "%s",
			         sess.display_name[0] ? sess.display_name : out->name);
			memcpy(out->description, "Authenticated holyWisp session.", sizeof("Authenticated holyWisp session."));
			out->robux = COMPAT_DEFAULT_ROBUX;
			out->friends_count = 3;
			out->followers_count = 128;
			out->followings_count = 12;
			out->has_verified_badge = sess.is_admin ? 1 : 0;
			out->is_online = 1;
			return 1;
		}
	}

	char rbx_cookie[COMPAT_STUDIO_TOKEN_BYTES * 2u + 1u];
	if (compat_extract_cookie(req, ".ROBLOSECURITY", rbx_cookie, sizeof(rbx_cookie))) {
		int64_t now = compat_now_sec(st);
		int64_t uid = 0;
		pthread_rwlock_rdlock(&st->lock);
		int found = compat_find_studio_session_locked(st, rbx_cookie, now, &uid);
		if (found && uid > 0) {
			resolve_user_locked(st, uid, out);
		}
		pthread_rwlock_unlock(&st->lock);
		if (found && uid > 0) return 1;
	}

	const char *auth_hdr = compat_req_hdr(req, "Authorization");
	if (auth_hdr && strncasecmp(auth_hdr, "Bearer ", 7) == 0) {
		const char *tok = auth_hdr + 7;
		while (*tok == ' ' || *tok == '\t') tok++;
		if (strncmp(tok, "hw_at_", 6) == 0 && !compat_is_oauth_token_revoked(st, tok)) {
			char *endp = NULL;
			long long parsed_uid = strtoll(tok + 6, &endp, 10);
			if (parsed_uid > 0 && endp && *endp == '_') {
				int64_t uid = (int64_t)parsed_uid;
				pthread_rwlock_rdlock(&st->lock);
				resolve_user_locked(st, uid, out);
				pthread_rwlock_unlock(&st->lock);
				return 1;
			}
		}
	}

	memset(out, 0, sizeof(*out));
	return 0;
}

// Matches RobloxStudioBeta.exe OAuth /oauth/v1/userinfo parser (0xe8a41d..0xe8a74d) and
// AccountInfoRequest validator (0x908a52..0x908c58): sub != "0", non-empty preferred_username,
// age_bracket == "Age13OrOver", roles array, internal_user bool, plus id and exp.
static int handle_oauth_userinfo(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	if (!resolve_strict_session_user(st, req, &u) || u.id <= 0) {
		return resp_send_static_json(
		    resp, 401, "{\"errors\":[{\"code\":0,\"message\":\"Authorization has been denied for this request.\"}]}",
		    is_head);
	}
	int64_t now = compat_now_sec(st);
	int64_t exp = now + 86400;

	const char *scheme = compat_req_scheme(req);
	const char *host = compat_req_host(req);
	char email_host[128];
	snprintf(email_host, sizeof(email_host), "%s", host);
	char *colon = strchr(email_host, ':');
	if (colon) *colon = '\0';
	if (!email_host[0]) memcpy(email_host, "roblox.int.eli.gift", sizeof("roblox.int.eli.gift"));

	char email_buf[192];
	snprintf(email_buf, sizeof(email_buf), "%s@%s", u.name[0] ? u.name : "player", email_host);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"sub\":\"%" PRId64 "\",\"id\":%" PRId64 ",\"name\":", u.id, u.id) != 0 ||
	    buf_json_str_empty(&b, u.display_name[0] ? u.display_name : u.name) != 0 ||
	    buf_puts(&b, ",\"nickname\":") != 0 ||
	    buf_json_str_empty(&b, u.display_name[0] ? u.display_name : u.name) != 0 ||
	    buf_puts(&b, ",\"preferred_username\":") != 0 || buf_json_str_empty(&b, u.name[0] ? u.name : "Player") != 0 ||
	    buf_printf(&b,
	               ",\"created_at\":1325376000,\"exp\":%" PRId64
	               ",\"profile\":\"%s://%s/users/%" PRId64 "/profile\",\"email\":",
	               exp, scheme, host, u.id) != 0 ||
	    buf_json_str_empty(&b, email_buf) != 0 ||
	    buf_puts(&b, ",\"email_verified\":true,\"verified\":true,\"age_bracket\":\"Age13OrOver\","
	                 "\"premium\":false,\"roles\":[],\"internal_user\":false}") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

// Matches RobloxStudioBeta.exe /studio-login/v1/login parser (0x9080a4..0x908389):
// root.user.{UserId, Username, AgeBracket, Roles, Email.{value, isVerified}, IsBanned}.
static int handle_studio_login(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	char req_user[64] = "";
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		if (!json_extract_str((const char *)req->body, req->body_len, "username", req_user, sizeof(req_user))) {
			(void)json_extract_str((const char *)req->body, req->body_len, "cvalue", req_user, sizeof(req_user));
		}
	}
	if (req_user[0]) {
		pthread_rwlock_wrlock(&st->lock);
		compat_user *found = NULL;
		for (size_t i = 0; i < st->user_count; i++) {
			if (strcasecmp(st->users[i].name, req_user) == 0) {
				found = &st->users[i];
				break;
			}
		}
		if (!found && st->user_count < COMPAT_MAX_USERS) {
			found = &st->users[st->user_count++];
			memset(found, 0, sizeof(*found));
			found->id = st->next_user_id++;
			snprintf(found->name, sizeof(found->name), "%s", req_user);
			snprintf(found->display_name, sizeof(found->display_name), "%s", req_user);
			memcpy(found->description, "Studio user on holyWisp.", sizeof("Studio user on holyWisp."));
			found->robux = COMPAT_DEFAULT_ROBUX;
			found->is_online = 1;
		}
		if (found) {
			found->is_online = 1;
			st->active_user_id = found->id;
			u = *found;
		} else {
			resolve_user_locked(st, st->active_user_id, &u);
		}
		pthread_rwlock_unlock(&st->lock);
	} else {
		resolve_authenticated_user(st, req, &u);
	}
	if (u.id <= 0) u.id = 1;

	const char *host = compat_req_host(req);
	char email_host[128];
	snprintf(email_host, sizeof(email_host), "%s", host);
	char *colon = strchr(email_host, ':');
	if (colon) *colon = '\0';
	if (!email_host[0]) memcpy(email_host, "roblox.int.eli.gift", sizeof("roblox.int.eli.gift"));

	char email_buf[192];
	snprintf(email_buf, sizeof(email_buf), "%s@%s", u.name[0] ? u.name : "player", email_host);

	char tok[COMPAT_STUDIO_TOKEN_BYTES * 2u + 1u];
	if (compat_issue_studio_session(st, u.id, tok, sizeof(tok)) != 0) {
		return resp_send_roblox_error(resp, 500, 0, "InternalServerError", 0, 0, "Failed to issue session token.",
		                              is_head);
	}
	char cookie_hdr[256];
	if (strcmp(host, "roblox.int.eli.gift") == 0 || strstr(host, ".roblox.int.eli.gift") != NULL) {
		snprintf(cookie_hdr, sizeof(cookie_hdr),
		         "Set-Cookie: .ROBLOSECURITY=%s; Domain=.roblox.int.eli.gift; Path=/; Max-Age=%d; Secure; "
		         "HttpOnly; SameSite=Lax",
		         tok, COMPAT_STUDIO_COOKIE_TTL_S);
	} else {
		snprintf(cookie_hdr, sizeof(cookie_hdr),
		         "Set-Cookie: .ROBLOSECURITY=%s; Path=/; Max-Age=%d; Secure; HttpOnly; SameSite=Lax", tok,
		         COMPAT_STUDIO_COOKIE_TTL_S);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"success\":true,\"user\":{\"UserId\":%" PRId64 ",\"Username\":", u.id) != 0 ||
	    buf_json_str_empty(&b, u.name[0] ? u.name : "Player") != 0 ||
	    buf_puts(&b, ",\"AgeBracket\":0,\"Roles\":[],\"Email\":{\"value\":") != 0 ||
	    buf_json_str_empty(&b, email_buf) != 0 || buf_puts(&b, ",\"isVerified\":true},\"IsBanned\":false}}") != 0) {
		rc = -1;
	} else {
		add_extra_header(resp, cookie_hdr);
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static void compat_issue_oauth_code(compat_state *st, int64_t uid, int64_t now, const char *code_challenge,
                                    char *code_out, size_t code_cap) {
	uint64_t seq = st ? (atomic_fetch_add_explicit(&st->oauth_code_seq, 1, memory_order_relaxed) + 1u) : 1u;
	snprintf(code_out, code_cap, "hw_code_%" PRId64 "_%" PRId64 "_%" PRIu64, uid, now, seq);
	if (!st) return;
	pthread_rwlock_wrlock(&st->lock);
	compat_oauth_code *slot = &st->oauth_codes[st->oauth_code_head % COMPAT_MAX_OAUTH_CODES];
	st->oauth_code_head = (st->oauth_code_head + 1u) % COMPAT_MAX_OAUTH_CODES;
	snprintf(slot->code, sizeof(slot->code), "%s", code_out);
	snprintf(slot->code_challenge, sizeof(slot->code_challenge), "%s", code_challenge ? code_challenge : "");
	slot->user_id = uid;
	slot->created_at = now;
	pthread_rwlock_unlock(&st->lock);
}

static int der_ecdsa_to_raw64(const uint8_t *der, size_t der_len, uint8_t raw[64]) {
	if (!der || der_len < 8 || der[0] != 0x30) return -1;
	size_t pos = 2;
	size_t seq_len = der[1];
	if (seq_len & 0x80u) {
		if (seq_len != 0x81u || der_len < 9) return -1;
		seq_len = der[2];
		pos = 3;
	}
	if (pos + seq_len > der_len) return -1;
	memset(raw, 0, 64);
	for (int part = 0; part < 2; part++) {
		if (pos + 2 > der_len || der[pos] != 0x02) return -1;
		size_t ilen = der[pos + 1];
		pos += 2;
		if (ilen == 0 || pos + ilen > der_len) return -1;
		const uint8_t *ibytes = der + pos;
		pos += ilen;
		while (ilen > 0 && *ibytes == 0x00) {
			ibytes++;
			ilen--;
		}
		if (ilen > 32) return -1;
		memcpy(raw + (size_t)part * 32u + (32u - ilen), ibytes, ilen);
	}
	return 0;
}

static int handle_oauth_authorize(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	if (u.id <= 0) u.id = 1;
	int64_t now = compat_now_sec(st);

	char state_val[256] = "";
	int state_is_raw = 0;
	char redir_val[256] = "";
	char challenge_val[128] = "";
	if (req->query) {
		if (query_get_param_raw(req->query, "state", state_val, sizeof(state_val)) && state_val[0]) {
			state_is_raw = 1;
		}
		(void)query_get_param(req->query, "redirect_uri", redir_val, sizeof(redir_val));
		(void)query_get_param(req->query, "code_challenge", challenge_val, sizeof(challenge_val));
	}
	if (req->body && req->body_len > 0) {
		if (!state_val[0]) {
			(void)json_extract_str((const char *)req->body, req->body_len, "state", state_val, sizeof(state_val));
		}
		if (!redir_val[0]) {
			if (!json_extract_str((const char *)req->body, req->body_len, "redirectUri", redir_val,
			                      sizeof(redir_val))) {
				(void)json_extract_str((const char *)req->body, req->body_len, "redirect_uri", redir_val,
				                       sizeof(redir_val));
			}
		}
		if (!challenge_val[0]) {
			if (!json_extract_str((const char *)req->body, req->body_len, "codeChallenge", challenge_val,
			                      sizeof(challenge_val))) {
				(void)json_extract_str((const char *)req->body, req->body_len, "code_challenge", challenge_val,
				                       sizeof(challenge_val));
			}
		}
	}
	for (char *p = redir_val; *p; p++) {
		if (*p == '\r' || *p == '\n') {
			*p = '\0';
			break;
		}
	}
	if (!state_val[0]) memcpy(state_val, "holywisp", sizeof("holywisp"));
	if (!redir_val[0]) memcpy(redir_val, "roblox-studio-auth:/", sizeof("roblox-studio-auth:/"));

	char code_val[96];
	compat_issue_oauth_code(st, u.id, now, challenge_val, code_val, sizeof(code_val));

	hw_buf loc;
	hw_buf_init(&loc);
	int rc = 0;
	const char *sep = strchr(redir_val, '?') ? "&" : "?";
	if (buf_puts(&loc, "Location: ") != 0 || buf_puts(&loc, redir_val) != 0 ||
	    buf_printf(&loc, "%scode=%s&state=", sep, code_val) != 0 ||
	    (state_is_raw ? buf_puts(&loc, state_val) : buf_append_url_encoded(&loc, state_val)) != 0 ||
	    hw_buf_append_u8(&loc, '\0') != 0) {
		rc = -1;
	} else {
		resp->status = 302;
		resp->content_type[0] = '\0';
		add_extra_header(resp, (const char *)loc.data);
		add_compat_headers(resp);
		(void)is_head;
		rc = hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	}
	hw_buf_free(&loc);
	return rc;
}

// Matches RobloxStudioBeta.exe OAuth2AuthorizeHttpRequest parser (0x919136..0x919945):
// reads JSON body {"state", "redirectUri", ...} and returns {"location": "<redirectUri>?code=...&state=..."}.
static int handle_oauth_authorizations(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	if (u.id <= 0) u.id = 1;
	int64_t now = compat_now_sec(st);

	char state_val[256] = "";
	int state_is_raw = 0;
	char redir_val[256] = "";
	char challenge_val[128] = "";
	if (req->body && req->body_len > 0) {
		(void)json_extract_str((const char *)req->body, req->body_len, "state", state_val, sizeof(state_val));
		if (!json_extract_str((const char *)req->body, req->body_len, "redirectUri", redir_val, sizeof(redir_val))) {
			(void)json_extract_str((const char *)req->body, req->body_len, "redirect_uri", redir_val,
			                       sizeof(redir_val));
		}
		if (!json_extract_str((const char *)req->body, req->body_len, "codeChallenge", challenge_val,
		                      sizeof(challenge_val))) {
			(void)json_extract_str((const char *)req->body, req->body_len, "code_challenge", challenge_val,
			                       sizeof(challenge_val));
		}
	}
	if (req->query) {
		if (!state_val[0] && query_get_param_raw(req->query, "state", state_val, sizeof(state_val)) && state_val[0]) {
			state_is_raw = 1;
		}
		if (!redir_val[0]) {
			(void)query_get_param(req->query, "redirect_uri", redir_val, sizeof(redir_val));
		}
		if (!challenge_val[0]) {
			(void)query_get_param(req->query, "code_challenge", challenge_val, sizeof(challenge_val));
		}
	}
	if (!state_val[0]) memcpy(state_val, "holywisp", sizeof("holywisp"));
	if (!redir_val[0]) memcpy(redir_val, "roblox-studio-auth:/", sizeof("roblox-studio-auth:/"));

	char code_val[96];
	compat_issue_oauth_code(st, u.id, now, challenge_val, code_val, sizeof(code_val));

	hw_buf loc;
	hw_buf_init(&loc);
	int rc = 0;
	const char *sep = strchr(redir_val, '?') ? "&" : "?";
	if (buf_puts(&loc, redir_val) != 0 || buf_printf(&loc, "%scode=%s&state=", sep, code_val) != 0 ||
	    (state_is_raw ? buf_puts(&loc, state_val) : buf_append_url_encoded(&loc, state_val)) != 0 ||
	    hw_buf_append_u8(&loc, '\0') != 0) {
		rc = -1;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (rc == 0) {
		if (buf_puts(&b, "{\"location\":") != 0 || buf_json_str_empty(&b, (const char *)loc.data) != 0 ||
		    hw_buf_append_u8(&b, '}') != 0) {
			rc = -1;
		} else {
			rc = resp_send_json(resp, 200, &b, is_head);
		}
	}
	hw_buf_free(&b);
	hw_buf_free(&loc);
	return rc;
}

static int handle_oauth_certs(compat_state *st, hw_app_http_resp *resp, int is_head) {
	if (!st || !st->oauth_ec_ready) {
		return resp_send_static_json(resp, 200, "{\"keys\":[]}", is_head);
	}
	char x_b64[64];
	char y_b64[64];
	if (compat_b64url_encode(st->oauth_ec_pub + 1, 32, x_b64, sizeof(x_b64)) == 0 ||
	    compat_b64url_encode(st->oauth_ec_pub + 33, 32, y_b64, sizeof(y_b64)) == 0) {
		return -1;
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"keys\":[{\"kty\":\"EC\",\"crv\":\"P-256\",\"use\":\"sig\",\"alg\":\"ES256\","
	               "\"kid\":\"hw-roblox-1\",\"x\":\"%s\",\"y\":\"%s\"}]}",
	               x_b64, y_b64) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int compat_parse_oauth_token_uid_iat(const char *tok, const char *prefix, int64_t *uid_out, int64_t *iat_out) {
	if (!tok || !prefix) return 0;
	size_t plen = strlen(prefix);
	if (strncmp(tok, prefix, plen) != 0) return 0;
	char *end1 = NULL;
	long long uid = strtoll(tok + plen, &end1, 10);
	if (uid <= 0 || !end1 || *end1 != '_') return 0;
	char *end2 = NULL;
	long long iat = strtoll(end1 + 1, &end2, 10);
	if (iat <= 0 || !end2 || (*end2 != '\0' && *end2 != '_')) return 0;
	if (uid_out) *uid_out = (int64_t)uid;
	if (iat_out) *iat_out = (int64_t)iat;
	return 1;
}

static int compat_lookup_oauth_code(compat_state *st, const char *code, char *challenge_out, size_t challenge_cap,
                                    int64_t *uid_out) {
	if (!st || !code || !code[0]) return 0;
	if (challenge_out && challenge_cap > 0) challenge_out[0] = '\0';
	if (uid_out) *uid_out = 0;
	int found = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; i < COMPAT_MAX_OAUTH_CODES; i++) {
		if (st->oauth_codes[i].code[0] && strcmp(st->oauth_codes[i].code, code) == 0) {
			if (challenge_out && challenge_cap > 0) {
				snprintf(challenge_out, challenge_cap, "%s", st->oauth_codes[i].code_challenge);
			}
			if (uid_out) *uid_out = st->oauth_codes[i].user_id;
			found = 1;
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
	return found;
}

static void compat_oauth_extract_param(const hw_app_http_req *req, const char *body_str, const char *key, char *out,
                                       size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	if (body_str && body_str[0]) {
		if (body_str[0] == '{') {
			(void)json_extract_str(body_str, strlen(body_str), key, out, cap);
		} else {
			(void)query_get_param(body_str, key, out, cap);
		}
	}
	if (!out[0] && req && req->query) {
		(void)query_get_param(req->query, key, out, cap);
	}
}

// Matches RobloxStudioBeta.exe AuthTokenManager token parser (0x210690..0x210720):
// returns access_token, refresh_token, id_token (JWT with sub claim), token_type, expires_in, scope.
static int handle_oauth_token(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int64_t now = compat_now_sec(st);
	int64_t exp = now + 3600;

	char body_str[2048] = "";
	if (req->body && req->body_len > 0) {
		size_t blen = req->body_len < sizeof(body_str) - 1 ? req->body_len : sizeof(body_str) - 1;
		memcpy(body_str, req->body, blen);
		body_str[blen] = '\0';
	}
	char grant_type[64] = "";
	char code_val[128] = "";
	char refresh_val[128] = "";
	char verifier_val[256] = "";
	char client_id_val[128] = "";
	char scope_val[128] = "";
	compat_oauth_extract_param(req, body_str, "grant_type", grant_type, sizeof(grant_type));
	compat_oauth_extract_param(req, body_str, "code", code_val, sizeof(code_val));
	compat_oauth_extract_param(req, body_str, "refresh_token", refresh_val, sizeof(refresh_val));
	compat_oauth_extract_param(req, body_str, "code_verifier", verifier_val, sizeof(verifier_val));
	compat_oauth_extract_param(req, body_str, "client_id", client_id_val, sizeof(client_id_val));
	compat_oauth_extract_param(req, body_str, "scope", scope_val, sizeof(scope_val));

	int64_t bound_uid = 0;
	if (code_val[0]) {
		char stored_challenge[128] = "";
		int64_t code_uid = 0;
		if (compat_lookup_oauth_code(st, code_val, stored_challenge, sizeof(stored_challenge), &code_uid)) {
			if (code_uid > 0) bound_uid = code_uid;
			if (stored_challenge[0]) {
				int pkce_ok = 0;
				if (verifier_val[0]) {
					uint8_t vhash[HW_SHA256_LEN];
					hw_sha256(verifier_val, strlen(verifier_val), vhash);
					char calc_challenge[64];
					if (compat_b64url_encode(vhash, sizeof(vhash), calc_challenge, sizeof(calc_challenge)) > 0 &&
					    strcmp(calc_challenge, stored_challenge) == 0) {
						pkce_ok = 1;
					}
				}
				if (!pkce_ok) {
					return resp_send_static_json(
					    resp, 400,
					    "{\"error\":\"invalid_grant\",\"error_description\":\"PKCE code_verifier mismatch\"}", is_head);
				}
			}
		} else {
			(void)compat_parse_oauth_token_uid_iat(code_val, "hw_code_", &bound_uid, NULL);
		}
	} else if (strcmp(grant_type, "refresh_token") == 0 && refresh_val[0]) {
		(void)compat_parse_oauth_token_uid_iat(refresh_val, "hw_rt_", &bound_uid, NULL);
	}

	compat_user u;
	if (bound_uid > 0) {
		pthread_rwlock_rdlock(&st->lock);
		resolve_user_locked(st, bound_uid, &u);
		pthread_rwlock_unlock(&st->lock);
	} else {
		resolve_authenticated_user(st, req, &u);
	}
	if (u.id <= 0) u.id = 1;

	const char *aud_val = client_id_val[0] ? client_id_val : "7968549422692352298";
	const char *scope_out = scope_val[0] ? scope_val : "openid profile";
	const char *scheme = compat_req_scheme(req);
	const char *host = compat_req_host(req);
	static const char JWT_HDR_ES256[] = "{\"alg\":\"ES256\",\"typ\":\"JWT\",\"kid\":\"hw-roblox-1\"}";
	static const char JWT_HDR_NONE[] = "{\"alg\":\"none\",\"typ\":\"JWT\"}";
	const char *jwt_hdr = (st && st->oauth_ec_ready) ? JWT_HDR_ES256 : JWT_HDR_NONE;
	size_t jwt_hdr_len = strlen(jwt_hdr);

	hw_buf pay_buf;
	hw_buf_init(&pay_buf);
	if (buf_printf(&pay_buf, "{\"sub\":\"%" PRId64 "\",\"iss\":\"%s://%s/oauth/\",\"aud\":", u.id, scheme, host) != 0 ||
	    buf_json_str_empty(&pay_buf, aud_val) != 0 ||
	    buf_printf(&pay_buf, ",\"iat\":%" PRId64 ",\"exp\":%" PRId64 ",\"nonce\":\"id-roblox\"}", now, exp) != 0) {
		hw_buf_free(&pay_buf);
		return -1;
	}

	char hdr_b64[96];
	char pay_b64[600];
	size_t hdr_n = compat_b64url_encode((const uint8_t *)jwt_hdr, jwt_hdr_len, hdr_b64, sizeof(hdr_b64));
	size_t pay_n = compat_b64url_encode(pay_buf.data, pay_buf.len, pay_b64, sizeof(pay_b64));
	hw_buf_free(&pay_buf);
	if (hdr_n == 0 || pay_n == 0) return -1;

	char sig_b64[128] = "";
	if (st && st->oauth_ec_ready) {
		char signing_in[768];
		int sin = snprintf(signing_in, sizeof(signing_in), "%s.%s", hdr_b64, pay_b64);
		if (sin <= 0 || (size_t)sin >= sizeof(signing_in)) return -1;
		uint8_t digest[HW_SHA256_LEN];
		hw_sha256(signing_in, (size_t)sin, digest);
		uint8_t der_sig[HW_P256_SIG_DER_MAX];
		int der_len = hw_p256_sign(st->oauth_ec_priv, digest, der_sig);
		uint8_t raw_sig[64];
		if (der_len <= 0 || der_ecdsa_to_raw64(der_sig, (size_t)der_len, raw_sig) != 0 ||
		    compat_b64url_encode(raw_sig, sizeof(raw_sig), sig_b64, sizeof(sig_b64)) == 0) {
			return -1;
		}
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"access_token\":\"hw_at_%" PRId64 "_%" PRId64 "\","
	               "\"refresh_token\":\"hw_rt_%" PRId64 "_%" PRId64 "\","
	               "\"id_token\":\"%s.%s.%s\","
	               "\"token_type\":\"Bearer\",\"expires_in\":3600,\"scope\":",
	               u.id, now, u.id, now, hdr_b64, pay_b64, sig_b64) != 0 ||
	    buf_json_str_empty(&b, scope_out) != 0 || hw_buf_append_u8(&b, '}') != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_oauth_introspect(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char body_str[2048] = "";
	if (req->body && req->body_len > 0) {
		size_t blen = req->body_len < sizeof(body_str) - 1 ? req->body_len : sizeof(body_str) - 1;
		memcpy(body_str, req->body, blen);
		body_str[blen] = '\0';
	}
	char tok[256] = "";
	char client_id[128] = "";
	compat_oauth_extract_param(req, body_str, "token", tok, sizeof(tok));
	compat_oauth_extract_param(req, body_str, "client_id", client_id, sizeof(client_id));
	if (!tok[0]) {
		const char *auth_hdr = compat_req_hdr(req, "Authorization");
		if (auth_hdr && strncasecmp(auth_hdr, "Bearer ", 7) == 0) {
			const char *p = auth_hdr + 7;
			while (*p == ' ' || *p == '\t') p++;
			snprintf(tok, sizeof(tok), "%s", p);
		}
	}

	int64_t uid = 0;
	int64_t iat = 0;
	int valid = !compat_is_oauth_token_revoked(st, tok) &&
	            (compat_parse_oauth_token_uid_iat(tok, "hw_at_", &uid, &iat) ||
	             compat_parse_oauth_token_uid_iat(tok, "hw_rt_", &uid, &iat));
	if (!valid || uid <= 0) {
		return resp_send_static_json(resp, 200, "{\"active\":false}", is_head);
	}
	int64_t now = compat_now_sec(st);
	if (iat <= 0) iat = now;
	int64_t exp = iat + 3600;
	const char *cid = client_id[0] ? client_id : "7968549422692352298";

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"active\":true,\"client_id\":") != 0 || buf_json_str_empty(&b, cid) != 0 ||
	    buf_printf(&b,
	               ",\"sub\":\"%" PRId64 "\",\"token_type\":\"Bearer\",\"scope\":\"openid profile\","
	               "\"iat\":%" PRId64 ",\"exp\":%" PRId64 "}",
	               uid, iat, exp) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_oauth_revoke(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char body_str[2048] = "";
	if (req->body && req->body_len > 0) {
		size_t blen = req->body_len < sizeof(body_str) - 1 ? req->body_len : sizeof(body_str) - 1;
		memcpy(body_str, req->body, blen);
		body_str[blen] = '\0';
	}
	char tok[256] = "";
	compat_oauth_extract_param(req, body_str, "token", tok, sizeof(tok));
	if (!tok[0]) {
		const char *auth_hdr = compat_req_hdr(req, "Authorization");
		if (auth_hdr && strncasecmp(auth_hdr, "Bearer ", 7) == 0) {
			const char *p = auth_hdr + 7;
			while (*p == ' ' || *p == '\t') p++;
			snprintf(tok, sizeof(tok), "%s", p);
		}
	}
	if (tok[0]) compat_revoke_oauth_token(st, tok);
	return resp_send_static_json(resp, 200, "{}", is_head);
}

static int handle_oauth_resources(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char body_str[2048] = "";
	if (req->body && req->body_len > 0) {
		size_t blen = req->body_len < sizeof(body_str) - 1 ? req->body_len : sizeof(body_str) - 1;
		memcpy(body_str, req->body, blen);
		body_str[blen] = '\0';
	}
	char tok[256] = "";
	compat_oauth_extract_param(req, body_str, "token", tok, sizeof(tok));
	int64_t uid = 0;
	if (tok[0]) {
		(void)compat_parse_oauth_token_uid_iat(tok, "hw_at_", &uid, NULL);
		if (uid <= 0) (void)compat_parse_oauth_token_uid_iat(tok, "hw_rt_", &uid, NULL);
	}
	if (uid <= 0) {
		compat_user u;
		if (resolve_strict_session_user(st, req, &u) && u.id > 0) uid = u.id;
	}
	if (uid <= 0) {
		return resp_send_static_json(
		    resp, 401, "{\"errors\":[{\"code\":0,\"message\":\"Authorization has been denied for this request.\"}]}",
		    is_head);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"resource_infos\":[{\"owner\":{\"id\":\"%" PRId64
	               "\",\"type\":\"User\"},\"resources\":{\"creator\":{\"ids\":[\"%" PRId64 "\"]}}}]}",
	               uid, uid) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_client_version_windows(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] = "{\"version\":\"0.751.0.7511605\",\"clientVersionUpload\":\"version-d9ee426f8fd444d9\","
	                           "\"bootstrapperVersion\":\"1, 6, 0, 7511605\"}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_client_settings_pc(hw_app_http_resp *resp, int is_head) {
	static const char PART1[] = "{\"applicationSettings\":{"
	                            "\"AllowVideoPreRoll\":\"False\","
	                            "\"FFlagDebugGraphicsPreferVulkan\":\"False\","
	                            "\"FFlagWebClientWasmEnabled\":\"True\","
	                            "\"FFlagEnableVoiceDefaultChannel\":\"True\","
	                            "\"FFlagEnableVoiceDefaultServerScript\":\"True\","
	                            "\"FFlagEnableSeamlessVoiceFeature\":\"True\","
	                            "\"FFlagEnableSeamlessVoiceUX2\":\"True\","
	                            "\"FFlagEnableInExpVoiceUpsell8\":\"False\","
	                            "\"FFlagEnableInExpPhoneVoiceUpsellEntrypoints2\":\"False\","
	                            "\"DFFlagVoiceChat4\":\"True\","
	                            "\"DFFlagVoiceChatEnablePlatformMuting2\":\"True\","
	                            "\"DFFlagAvatarChatServiceEnableVoiceEnabledV1\":\"True\","
	                            "\"DFFlagAvatarChatServiceUserPermissionsAudioEligible\":\"True\","
	                            "\"DFFlagAvatarChatServiceUserPermissionsAudioOptIn\":\"True\","
	                            "\"FFlagReplaceJoinVoiceIconToMuted\":\"False\","
	                            "\"FFlagIsSquadEnabledAMP4\":\"False\","
	                            "\"FFlagIsSquadLobbySessionEnabled\":\"False\","
	                            "\"FFlagEnableSquadLobbyBanners\":\"False\","
	                            "\"FFlagEnableSquadTopBannerWideMode\":\"False\","
	                            "\"FFlagLuaAppEnablePlaySquadButton3\":\"False\","
	                            "\"FFlagLuaAppUnifiedPlayButtonSquadMenuDirection\":\"False\","
	                            "\"FFlagAppChatInExpConnectIconEnableSquadIndicator2\":\"False\","
	                            "\"FFlagAppChatAddConnectUnibarForActiveSquad\":\"False\","
	                            "\"FFlagAppChatDisableSquadButtonIfOSANotAcknowledged\":\"False\","
	                            "\"FFlagAppChatEnableSquadPromptFocusFixes\":\"False\","
	                            "\"FFlagAppChatNewSquadJoinButtonLookIconless\":\"False\","
	                            "\"FFlagAppChatSquadButtonColorUpdate\":\"False\","
	                            "\"FFlagAppChatSquadButtonHideGamepadIconOnTvRemote\":\"False\","
	                            "\"FFlagAppChatSquadJoinButtonOSA1\":\"False\","
	                            "\"FFlagAppChatSquadJoinButtonU13OSA1\":\"False\","
	                            "\"FFlagIsSquadCoordinationExperienceJoinExperimentExposureEnabled\":\"False\","
	                            "\"FFlagEnableScheduledSquads6\":\"False\","
	                            "\"FFlagEnableScheduledSquads3\":\"False\","
	                            "\"FFlagEnableV2SquadJoinButton\":\"False\","
	                            "\"FFlagEnableV2SquadJoinButton2\":\"False\","
	                            "\"FFlagEnableDialogAfterSquadJoin1\":\"False\","
	                            "\"FFlagEnableRecordSquadExperienceInviteChanges\":\"False\","
	                            "\"FFlagEnableSquadDeeplinkWithChatId\":\"False\","
	                            "\"FFlagEnableSquadJoinButtonSelectable\":\"False\","
	                            "\"FFlagEnableSquadJoinButtonShortcut\":\"False\","
	                            "\"FFlagEnableSquadCoplayAnalytic\":\"False\","
	                            "\"FFlagEnableSquadCoplayDependencyArray\":\"False\","
	                            "\"FFlagEnableSquadPromptAnalytics\":\"False\","
	                            "\"FFlagEnableSquadPageChatBadgeFix\":\"False\",";
	static const char PART2[] = "\"FFlagEnableSquadRegroupExperimentationSmallScreenFix\":\"False\","
	                            "\"FFlagEnableSquadRegroupServerCapacityCheck\":\"False\","
	                            "\"FFlagEnableSquadUserCardHoverFix\":\"False\","
	                            "\"FFlagSquadAppChatRTNFixWithSquadMainFlag\":\"False\","
	                            "\"FFlagSquadDisableJoinButtonSameInstance\":\"False\","
	                            "\"FFlagSquadExperienceInviteRetryAfter2\":\"False\","
	                            "\"FFlagSquadStartedCardBgFixEnabled\":\"False\","
	                            "\"FFlagSquadThirdPartySettingsChangesEnabled2\":\"False\","
	                            "\"FFlagSquadsPresenceStoreMigration\":\"False\","
	                            "\"FFlagSquadsUseProfileFrameThumbnail\":\"False\","
	                            "\"FFlagRenderSquadLobbyOnlyWhenVisible\":\"False\","
	                            "\"FFlagLeaveSquadIfChatDisabled\":\"False\","
	                            "\"FFlagEmptySquadIdReinviteCheckEnabled\":\"False\","
	                            "\"FFlagDisallowSquadLobbyBannersInlineButtons\":\"False\","
	                            "\"FFlagDismissSquadNudgeToast\":\"False\","
	                            "\"FFlagAddSnoozeSupportForSquadNudgeToasts\":\"False\","
	                            "\"FFlagEnablePartyCoordinationUiChanges3\":\"False\","
	                            "\"FFlagPartyCoordinationUIExposureEnabled\":\"False\","
	                            "\"FFlagPartyFormationCreateUserExposureEnabled\":\"False\","
	                            "\"FFlagEnablePartyQuickStartButton3\":\"False\","
	                            "\"FFlagEnablePartyQuickStartChanges2\":\"False\","
	                            "\"FFlagEnablePartyQuickStartExperimentation2\":\"False\","
	                            "\"FFlagEnablePartyInviteChangesExperimentation5\":\"False\","
	                            "\"FFlagEnableNewPartyInviteChanges10\":\"False\","
	                            "\"FFlagEnablePartyNudgeAfterJoin2\":\"False\","
	                            "\"FFlagEnablePartyNudgeNotification3\":\"False\","
	                            "\"FFlagEnablePartyPageCarouselExperimentation\":\"False\","
	                            "\"FFlagEnablePartyPageCarouselExperimentation4\":\"False\","
	                            "\"FFlagPartySocialCarouselChangesEnabled\":\"False\","
	                            "\"FFlagEnableArgoPartyExperimentation7\":\"False\","
	                            "\"FFlagForceEnableArgoPartyChanges7\":\"False\","
	                            "\"FFlagEnablePlayerPartyId3\":\"False\","
	                            "\"FFlagEnableGameJoinParamsPartyId3\":\"False\","
	                            "\"DFFlagEnablePartyDevAPI4\":\"False\","
	                            "\"FFlagVoiceEnabledForPartyIfUserEligible\":\"False\","
	                            "\"FFlagVoiceEnabledForPartyIfUserEligibleClient\":\"False\","
	                            "\"FFlagEnablePartyVoiceOnlyForEligibleUsers\":\"False\","
	                            "\"FFlagEnablePartyVoiceOnlyForUnfilteredThreads\":\"False\","
	                            "\"FFlagEnablePartyVoiceVolume2\":\"False\","
	                            "\"FFlagEnablePartyVoiceVolumeOnlyWhenInEligibleParty\":\"False\","
	                            "\"FFlagJoinCrossExpVoiceWithPartyId\":\"False\","
	                            "\"FFlagIntroduceTopBannerPartyStates3\":\"False\","
	                            "\"FFlagEnableDisconnectPartyVoiceIfNeeded\":\"False\","
	                            "\"FFlagPCGDKPartyVoiceEnabled\":\"False\","
	                            "\"FFlagLuaAppEnablePartySurfaceForFetchSearchLandingPage\":\"False\","
	                            "\"FFlagEnableFriendsLandingChallengeInterceptor\":\"False\","
	                            "\"FFlagGateEducationalPopupVisibilityViaGUAC\":\"False\"}}";
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (hw_buf_append(&b, PART1, sizeof(PART1) - 1) != 0 || hw_buf_append(&b, PART2, sizeof(PART2) - 1) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_client_settings_studio(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] = "{\"applicationSettings\":{"
	                           "\"AllowVideoPreRoll\":\"False\","
	                           "\"FFlagDebugGraphicsDisableDirect3D11\":\"False\","
	                           "\"FFlagDebugGraphicsDisableOpenGL\":\"False\","
	                           "\"FFlagDebugGraphicsDisableVulkan\":\"False\","
	                           "\"FFlagDebugGraphicsPreferVulkan\":\"False\","
	                           "\"FFlagWebClientWasmEnabled\":\"True\","
	                           "\"FFlagStudioEnableOAuth2Login\":\"True\","
	                           "\"FFlagStudioAutoLogin\":\"True\"}}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

static int handle_client_settings_app(const char *app_suffix, hw_app_http_resp *resp, int is_head) {
	if (app_suffix && (strncmp(app_suffix, "PCStudioApp", 11) == 0 || strncmp(app_suffix, "StudioApp", 9) == 0 ||
	                   strncmp(app_suffix, "WindowsStudio", 13) == 0 || strncmp(app_suffix, "MacStudio", 9) == 0)) {
		return handle_client_settings_studio(resp, is_head);
	}
	return handle_client_settings_pc(resp, is_head);
}

static int handle_lms_recipe(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] =
	    "{\"ctx\":{},\"name\":\"holywisp-lms\",\"next\":300,\"pulse_delay\":1000,\"pulse_timeout\":3000,"
	    "\"pulses\":1,\"targets\":[{\"name\":\"edge\",\"target\":\"/roblox/healthz\"}],\"type\":\"http\"}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

// ---- HTTP router dispatch ---------------------------------------------------------------------

// ---- Forward declarations for Roblox Ad API handlers ------------------------------------------

static int parse_ad_slot_type_str(const char *s);
static int handle_ads_configuration(compat_state *st, hw_app_http_resp *resp, int is_head);
static int handle_ads_serve_json(compat_state *st, int slot_type, hw_app_http_resp *resp, int is_head);
static int handle_user_sponsorship(compat_state *st, const hw_app_http_req *req, int slot_type, hw_app_http_resp *resp,
                                   int is_head);
static int handle_ads_list_user(compat_state *st, hw_app_http_resp *resp, int is_head);
static int handle_ads_create_user(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head);
static int handle_ads_event(compat_state *st, const hw_app_http_req *req, int is_click, hw_app_http_resp *resp,
                            int is_head);
static int handle_ads_txt_redirect(hw_app_http_resp *resp, int is_head);

// ---- Forward declarations for Private Server Manager & Giveaway handlers ----------------------

static int handle_vip_server_create(compat_state *st, int64_t universe_id, const hw_app_http_req *req,
                                    hw_app_http_resp *resp, int is_head);
static int handle_vip_server_get(compat_state *st, int64_t vip_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head);
static int handle_vip_server_patch(compat_state *st, int64_t vip_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   int is_head);
static int handle_vip_server_permissions(compat_state *st, int64_t vip_id, const hw_app_http_req *req,
                                         hw_app_http_resp *resp, int is_head);
static int handle_vip_server_subscription(compat_state *st, int64_t vip_id, const hw_app_http_req *req,
                                          hw_app_http_resp *resp, int is_head);
static int handle_vip_server_can_invite(int64_t user_id, hw_app_http_resp *resp, int is_head);
static int handle_game_instance_shutdown(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                         int is_head);
static int handle_game_servers_vip(compat_state *st, int64_t place_id, const hw_app_http_req *req,
                                   hw_app_http_resp *resp, int is_head);
static int handle_giveaways_list(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head);
static int handle_giveaways_create(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head);
static int handle_giveaways_enter(compat_state *st, int64_t giveaway_id, const hw_app_http_req *req,
                                  hw_app_http_resp *resp, int is_head);
static int handle_giveaways_draw(compat_state *st, int64_t giveaway_id, const hw_app_http_req *req,
                                 hw_app_http_resp *resp, int is_head);
static int handle_rewards_signup_bonus(hw_app_http_resp *resp, int is_head);

static int compat_is_local_stomp_rule(const char *rule) {
	static const char *const k_local[] = {
	    "users",
	    "avatar",
	    "thumbnails",
	    "chat",
	    "friends",
	    "presence",
	    "api",
	    "legacyapi",
	    "economy",
	    "inventory",
	    "groups",
	    "badges",
	    "privatemessages",
	    "notifications",
	    "auth",
	    "accountsettings",
	    "preset-chat",
	    "apis",
	    "user-profile-api",
	    "player-policy",
	    "policy-api",
	    "universal-app-configuration",
	    "guac-v2",
	    "games",
	    "catalog",
	    "locale",
	    "gameinternationalization",
	    "develop",
	    "clientsettings",
	    "trades",
	    "tracing",
	    "voice",
	    "assetdelivery",
	    "gamejoin",
	    "bundles",
	};
	for (size_t i = 0; i < sizeof(k_local) / sizeof(k_local[0]); i++) {
		if (strcmp(rule, k_local[i]) == 0) return 1;
	}
	return 0;
}

static int match_id_version_path(const char *path, const char *prefix, int64_t *id_out, int64_t *ver_out) {
	if (!path || !prefix || !id_out || !ver_out) return 0;
	size_t plen = strlen(prefix);
	if (strncmp(path, prefix, plen) != 0) return 0;
	const char *p = path + plen;
	const char *vseg = strstr(p, "/version/");
	if (!vseg || vseg == p) return 0;
	int64_t aid = 0;
	if (parse_i64_slice(p, (size_t)(vseg - p), &aid) != 0 || aid <= 0) return 0;
	const char *vstart = vseg + 9;
	if (!vstart[0] || strchr(vstart, '/') != NULL) return 0;
	int64_t ver = 0;
	if (parse_i64_slice(vstart, strlen(vstart), &ver) != 0 || ver <= 0) return 0;
	*id_out = aid;
	*ver_out = ver;
	return 1;
}

static int handle_asset_delivery_single(const hw_app_http_req *req, int64_t asset_id, int64_t version,
                                        hw_app_http_resp *resp, int is_head) {
	const char *scheme = compat_req_scheme(req);
	const char *host = compat_req_host(req);
	char url[320];
	if (version > 0) {
		snprintf(url, sizeof(url), "%s://%s/v1/asset/?id=%" PRId64 "&version=%" PRId64, scheme, host, asset_id,
		         version);
	} else {
		snprintf(url, sizeof(url), "%s://%s/v1/asset/?id=%" PRId64, scheme, host, asset_id);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_puts(&b, "{\"location\":") != 0 || buf_json_str_empty(&b, url) != 0 ||
	    buf_puts(&b, ",\"locations\":[{\"assetFormat\":\"source\",\"location\":") != 0 ||
	    buf_json_str_empty(&b, url) != 0 ||
	    buf_printf(&b, "}],\"requestId\":\"%" PRId64 "\",\"isArchived\":false,\"isRecordable\":true}", asset_id) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_asset_delivery_batch(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!req->method || strcasecmp(req->method, "POST") != 0) {
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	const char *scheme = compat_req_scheme(req);
	const char *host = compat_req_host(req);
	hw_buf b;
	hw_buf_init(&b);
	int rc = hw_buf_append_u8(&b, '[');
	if (rc == 0 && req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		const char *p = (const char *)req->body;
		const char *end = p + req->body_len;
		size_t count = 0;
		while (p < end && count < COMPAT_MAX_BATCH_REQ && rc == 0) {
			while (p < end && *p != '{') p++;
			if (p >= end) break;
			const char *start = p;
			int depth = 0;
			int in_str = 0;
			while (p < end) {
				if (*p == '"' && (p == start || *(p - 1) != '\\')) {
					in_str = !in_str;
				} else if (!in_str) {
					if (*p == '{') {
						depth++;
					} else if (*p == '}') {
						depth--;
						if (depth == 0) {
							p++;
							break;
						}
					}
				}
				p++;
			}
			if (depth != 0) break;
			size_t olen = (size_t)(p - start);
			char req_id[128] = "";
			int64_t aid = 0;
			int64_t ver = 0;
			(void)json_extract_str(start, olen, "requestId", req_id, sizeof(req_id));
			if (!json_extract_i64(start, olen, "assetId", &aid)) {
				(void)json_extract_i64(start, olen, "id", &aid);
			}
			(void)json_extract_i64(start, olen, "version", &ver);
			if (!req_id[0]) snprintf(req_id, sizeof(req_id), "%zu", count);
			if (count > 0 && hw_buf_append_u8(&b, ',') != 0) {
				rc = -1;
				break;
			}
			if (aid <= 0) {
				if (buf_puts(&b, "{\"requestId\":") != 0 || buf_json_str_empty(&b, req_id) != 0 ||
				    buf_puts(&b, ",\"errors\":[{\"code\":400,\"message\":\"Invalid assetId\"}]}") != 0) {
					rc = -1;
				}
			} else {
				char url[320];
				if (ver > 0) {
					snprintf(url, sizeof(url), "%s://%s/v1/asset/?id=%" PRId64 "&version=%" PRId64, scheme, host, aid,
					         ver);
				} else {
					snprintf(url, sizeof(url), "%s://%s/v1/asset/?id=%" PRId64, scheme, host, aid);
				}
				if (buf_puts(&b, "{\"requestId\":") != 0 || buf_json_str_empty(&b, req_id) != 0 ||
				    buf_puts(&b, ",\"location\":") != 0 || buf_json_str_empty(&b, url) != 0 ||
				    buf_puts(&b, ",\"locations\":[{\"assetFormat\":\"source\",\"location\":") != 0 ||
				    buf_json_str_empty(&b, url) != 0 ||
				    buf_puts(&b, "}],\"isArchived\":false,\"isRecordable\":true}") != 0) {
					rc = -1;
				}
			}
			count++;
		}
	}
	if (rc == 0 && hw_buf_append_u8(&b, ']') == 0) {
		rc = resp_send_json(resp, 200, &b, is_head);
	} else {
		rc = -1;
	}
	hw_buf_free(&b);
	return rc;
}

static const char *compat_template_name(int64_t place_id) {
	switch (place_id) {
	case 95206881LL:
		return "Baseplate";
	case 6560363541LL:
		return "Classic Baseplate";
	case 95206192LL:
		return "Flat Terrain";
	case 520390648LL:
		return "Village";
	case 203810088LL:
		return "Castle";
	case 366130569LL:
		return "Suburban";
	case 264719325LL:
		return "Pirate Island";
	case 13165709401LL:
		return "Modern City";
	case 203812057LL:
		return "Classic Obby";
	case 16078915506LL:
		return "Racing";
	case 17823017290LL:
		return "FPS System";
	case 17823019220LL:
		return "Laser Tag";
	case 18636963376LL:
		return "Platformer";
	default:
		break;
	}
	for (size_t i = 0; i < sizeof(FALLBACK_GAMES) / sizeof(FALLBACK_GAMES[0]); i++) {
		if (FALLBACK_GAMES[i].place_id == place_id || FALLBACK_GAMES[i].universe_id == place_id) {
			return FALLBACK_GAMES[i].title;
		}
	}
	return "Studio Place";
}

static void compat_universe_cfg_default(int64_t id, compat_universe_cfg *out) {
	memset(out, 0, sizeof(*out));
	out->id = id;
	snprintf(out->name, sizeof(out->name), "%s", compat_template_name(id));
	out->description[0] = '\0';
	memcpy(out->genre, "All", sizeof("All"));
	memcpy(out->privacy_type, "Public", sizeof("Public"));
	memcpy(out->avatar_type, "MorphToR6", sizeof("MorphToR6"));
	out->is_for_sale = 0;
	out->studio_access_to_apis = 1;
	out->allow_private_servers = 0;
	out->allow_copying = 1;
	out->team_create_enabled = 0;
	out->max_player_count = 30;
	out->is_active = 1;
}

static compat_universe_cfg *compat_universe_cfg_get_or_create_locked(compat_state *st, int64_t id) {
	for (size_t i = 0; i < st->universe_cfg_count; i++) {
		if (st->universe_cfgs[i].id == id) return &st->universe_cfgs[i];
	}
	size_t idx = st->universe_cfg_count < COMPAT_MAX_UNIVERSE_CFGS ? st->universe_cfg_count++
	                                                               : (size_t)(id % COMPAT_MAX_UNIVERSE_CFGS);
	compat_universe_cfg_default(id, &st->universe_cfgs[idx]);
	return &st->universe_cfgs[idx];
}

static void compat_copy_cstr(char *dst, size_t dst_cap, const char *src) {
	if (!dst || dst_cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= dst_cap) n = dst_cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static int handle_universe_configuration(compat_state *st, int64_t uid, const hw_app_http_req *req,
                                         hw_app_http_resp *resp, int is_head) {
	compat_universe_cfg cfg;
	int is_mut = (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0));
	if (is_mut) {
		pthread_rwlock_wrlock(&st->lock);
		compat_universe_cfg *c = compat_universe_cfg_get_or_create_locked(st, uid);
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			const char *js = (const char *)req->body;
			char tmp[256];
			int bval = 0;
			if (json_extract_str(js, req->body_len, "name", tmp, sizeof(tmp)) && tmp[0]) {
				compat_copy_cstr(c->name, sizeof(c->name), tmp);
			}
			if (json_extract_str(js, req->body_len, "description", tmp, sizeof(tmp))) {
				compat_copy_cstr(c->description, sizeof(c->description), tmp);
			}
			if (json_extract_str(js, req->body_len, "genre", tmp, sizeof(tmp)) && tmp[0]) {
				compat_copy_cstr(c->genre, sizeof(c->genre), tmp);
			}
			if (json_extract_str(js, req->body_len, "privacyType", tmp, sizeof(tmp)) && tmp[0]) {
				compat_copy_cstr(c->privacy_type, sizeof(c->privacy_type), tmp);
				c->is_active = (strcasecmp(tmp, "Private") != 0);
			}
			if (json_extract_str(js, req->body_len, "universeAvatarType", tmp, sizeof(tmp)) && tmp[0]) {
				compat_copy_cstr(c->avatar_type, sizeof(c->avatar_type), tmp);
			}
			if (compat_json_extract_bool(js, req->body_len, "isForSale", &bval)) c->is_for_sale = bval;
			if (compat_json_extract_bool(js, req->body_len, "studioAccessToApisAllowed", &bval))
				c->studio_access_to_apis = bval;
			if (compat_json_extract_bool(js, req->body_len, "allowPrivateServers", &bval))
				c->allow_private_servers = bval;
			if (compat_json_extract_bool(js, req->body_len, "isCopyingAllowed", &bval)) c->allow_copying = bval;
		}
		cfg = *c;
		pthread_rwlock_unlock(&st->lock);
	} else {
		pthread_rwlock_rdlock(&st->lock);
		int found = 0;
		for (size_t i = 0; i < st->universe_cfg_count; i++) {
			if (st->universe_cfgs[i].id == uid) {
				cfg = st->universe_cfgs[i];
				found = 1;
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
		if (!found) compat_universe_cfg_default(uid, &cfg);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"id\":%" PRId64 ",\"name\":", cfg.id) != 0 || buf_json_str_empty(&b, cfg.name) != 0 ||
	    buf_puts(&b, ",\"description\":") != 0 || buf_json_str_empty(&b, cfg.description) != 0 ||
	    buf_puts(&b, ",\"genre\":") != 0 || buf_json_str_empty(&b, cfg.genre) != 0 ||
	    buf_puts(&b, ",\"privacyType\":") != 0 || buf_json_str_empty(&b, cfg.privacy_type) != 0 ||
	    buf_puts(&b, ",\"universeAvatarType\":") != 0 || buf_json_str_empty(&b, cfg.avatar_type) != 0 ||
	    buf_printf(&b,
	               ",\"isForSale\":%s,\"studioAccessToApisAllowed\":%s,\"allowPrivateServers\":%s,"
	               "\"isCopyingAllowed\":%s,\"isActive\":%s,\"playableDevices\":[\"Computer\",\"Phone\",\"Tablet\","
	               "\"Console\",\"VR\"]}",
	               cfg.is_for_sale ? "true" : "false", cfg.studio_access_to_apis ? "true" : "false",
	               cfg.allow_private_servers ? "true" : "false", cfg.allow_copying ? "true" : "false",
	               cfg.is_active ? "true" : "false") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_place_v1_v2(compat_state *st, int64_t place_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                              int is_head) {
	compat_universe_cfg cfg;
	int is_mut = (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0));
	if (is_mut) {
		pthread_rwlock_wrlock(&st->lock);
		compat_universe_cfg *c = compat_universe_cfg_get_or_create_locked(st, place_id);
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			const char *js = (const char *)req->body;
			char tmp[256];
			int64_t mp = 0;
			int bval = 0;
			if (json_extract_str(js, req->body_len, "name", tmp, sizeof(tmp)) && tmp[0]) {
				compat_copy_cstr(c->name, sizeof(c->name), tmp);
			}
			if (json_extract_str(js, req->body_len, "description", tmp, sizeof(tmp))) {
				compat_copy_cstr(c->description, sizeof(c->description), tmp);
			}
			if (json_extract_i64(js, req->body_len, "maxPlayerCount", &mp) && mp >= 1 && mp <= 700) {
				c->max_player_count = (int)mp;
			}
			if (compat_json_extract_bool(js, req->body_len, "allowCopying", &bval)) c->allow_copying = bval;
			if (compat_json_extract_bool(js, req->body_len, "allowPrivateServers", &bval))
				c->allow_private_servers = bval;
		}
		cfg = *c;
		pthread_rwlock_unlock(&st->lock);
	} else {
		pthread_rwlock_rdlock(&st->lock);
		int found = 0;
		for (size_t i = 0; i < st->universe_cfg_count; i++) {
			if (st->universe_cfgs[i].id == place_id) {
				cfg = st->universe_cfgs[i];
				found = 1;
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
		if (!found) compat_universe_cfg_default(place_id, &cfg);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b, "{\"id\":%" PRId64 ",\"universeId\":%" PRId64 ",\"name\":", cfg.id, cfg.id) != 0 ||
	    buf_json_str_empty(&b, cfg.name) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
	    buf_json_str_empty(&b, cfg.description) != 0 ||
	    buf_printf(&b,
	               ",\"maxPlayerCount\":%d,\"allowPrivateServers\":%s,\"allowCopying\":%s,"
	               "\"isRootPlace\":true,\"currentSavedVersion\":1}",
	               cfg.max_player_count, cfg.allow_private_servers ? "true" : "false",
	               cfg.allow_copying ? "true" : "false") != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_cloud_v2_place(compat_state *st, int64_t uid, int64_t pid, const hw_app_http_req *req,
                                 hw_app_http_resp *resp, int is_head) {
	compat_universe_cfg cfg;
	int is_mut = (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0));
	if (is_mut) {
		pthread_rwlock_wrlock(&st->lock);
		compat_universe_cfg *c = compat_universe_cfg_get_or_create_locked(st, pid);
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			const char *js = (const char *)req->body;
			char tmp[256];
			int64_t sz = 0;
			if (json_extract_str(js, req->body_len, "displayName", tmp, sizeof(tmp)) && tmp[0]) {
				compat_copy_cstr(c->name, sizeof(c->name), tmp);
			}
			if (json_extract_str(js, req->body_len, "description", tmp, sizeof(tmp))) {
				compat_copy_cstr(c->description, sizeof(c->description), tmp);
			}
			if (json_extract_i64(js, req->body_len, "serverSize", &sz) && sz >= 1 && sz <= 700) {
				c->max_player_count = (int)sz;
			}
		}
		cfg = *c;
		pthread_rwlock_unlock(&st->lock);
	} else {
		pthread_rwlock_rdlock(&st->lock);
		int found = 0;
		for (size_t i = 0; i < st->universe_cfg_count; i++) {
			if (st->universe_cfgs[i].id == pid) {
				cfg = st->universe_cfgs[i];
				found = 1;
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
		if (!found) compat_universe_cfg_default(pid, &cfg);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"path\":\"universes/%" PRId64 "/places/%" PRId64 "\",\"createTime\":\"2006-05-01T00:00:00Z\","
	               "\"updateTime\":\"2026-12-29T00:00:00Z\",\"displayName\":",
	               uid, pid) != 0 ||
	    buf_json_str_empty(&b, cfg.name) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
	    buf_json_str_empty(&b, cfg.description) != 0 ||
	    buf_printf(&b, ",\"serverSize\":%d}", cfg.max_player_count) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_cloud_v2_universe(compat_state *st, int64_t uid, const hw_app_http_req *req, hw_app_http_resp *resp,
                                    int is_head) {
	compat_universe_cfg cfg;
	int is_mut = (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0));
	if (is_mut) {
		pthread_rwlock_wrlock(&st->lock);
		compat_universe_cfg *c = compat_universe_cfg_get_or_create_locked(st, uid);
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			const char *js = (const char *)req->body;
			char tmp[256];
			if (json_extract_str(js, req->body_len, "displayName", tmp, sizeof(tmp)) && tmp[0]) {
				compat_copy_cstr(c->name, sizeof(c->name), tmp);
			}
			if (json_extract_str(js, req->body_len, "description", tmp, sizeof(tmp))) {
				compat_copy_cstr(c->description, sizeof(c->description), tmp);
			}
			if (json_extract_str(js, req->body_len, "visibility", tmp, sizeof(tmp)) && tmp[0]) {
				int is_priv = (strcasecmp(tmp, "PRIVATE") == 0);
				snprintf(c->privacy_type, sizeof(c->privacy_type), "%s", is_priv ? "Private" : "Public");
				c->is_active = is_priv ? 0 : 1;
			}
		}
		cfg = *c;
		pthread_rwlock_unlock(&st->lock);
	} else {
		pthread_rwlock_rdlock(&st->lock);
		int found = 0;
		for (size_t i = 0; i < st->universe_cfg_count; i++) {
			if (st->universe_cfgs[i].id == uid) {
				cfg = st->universe_cfgs[i];
				found = 1;
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
		if (!found) compat_universe_cfg_default(uid, &cfg);
	}
	const char *vis = (strcasecmp(cfg.privacy_type, "Private") == 0) ? "PRIVATE" : "PUBLIC";
	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (buf_printf(&b,
	               "{\"path\":\"universes/%" PRId64 "\",\"createTime\":\"2006-05-01T00:00:00Z\","
	               "\"updateTime\":\"2026-12-29T00:00:00Z\",\"displayName\":",
	               uid) != 0 ||
	    buf_json_str_empty(&b, cfg.name) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
	    buf_json_str_empty(&b, cfg.description) != 0 ||
	    buf_printf(&b,
	               ",\"user\":\"users/1\",\"visibility\":\"%s\",\"voiceChatEnabled\":true,"
	               "\"desktopEnabled\":true,\"mobileEnabled\":true,\"tabletEnabled\":true,"
	               "\"consoleEnabled\":true,\"vrEnabled\":true}",
	               vis) != 0) {
		rc = -1;
	} else {
		rc = resp_send_json(resp, 200, &b, is_head);
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_game_templates(hw_app_http_resp *resp, int is_head) {
	static const struct {
		const char *type;
		int64_t id;
		const char *name;
		const char *desc;
	} K_TEMPLATES[] = {
	    {"Generic", 95206881LL, "Baseplate", "A flat baseplate template"},
	    {"Generic", 6560363541LL, "Classic Baseplate", "Classic Roblox baseplate template"},
	    {"Generic", 95206192LL, "Flat Terrain", "Flat terrain template"},
	    {"Theme", 520390648LL, "Village", "Medieval village theme template"},
	    {"Theme", 203810088LL, "Castle", "Castle theme template"},
	    {"Theme", 366130569LL, "Suburban", "Suburban neighborhood theme template"},
	    {"Theme", 264719325LL, "Pirate Island", "Pirate island theme template"},
	    {"Theme", 13165709401LL, "Modern City", "Modern city theme template"},
	    {"Gameplay", 203812057LL, "Classic Obby", "Classic obstacle course template"},
	    {"Gameplay", 16078915506LL, "Racing", "Racing gameplay template"},
	    {"Gameplay", 17823017290LL, "FPS System", "FPS system gameplay template"},
	    {"Gameplay", 17823019220LL, "Laser Tag", "Laser tag gameplay template"},
	    {"Gameplay", 18636963376LL, "Platformer", "Platformer gameplay template"},
	};
	hw_buf tb;
	hw_buf_init(&tb);
	int rc = buf_puts(&tb, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < sizeof(K_TEMPLATES) / sizeof(K_TEMPLATES[0]); i++) {
		if (i > 0 && hw_buf_append_u8(&tb, ',') != 0) {
			rc = -1;
			break;
		}
		rc = buf_printf(
		    &tb,
		    "{\"gameTemplateType\":\"%s\",\"hasTutorials\":false,\"universe\":{"
		    "\"id\":%" PRId64 ",\"name\":\"%s\",\"description\":\"%s\","
		    "\"isArchived\":false,\"rootPlaceId\":%" PRId64 ",\"isActive\":true,\"privacyType\":\"Public\","
		    "\"creatorType\":\"User\",\"creatorTargetId\":1,\"creatorName\":\"Roblox\","
		    "\"created\":\"2006-05-01T00:00:00.000Z\",\"updated\":\"2026-12-23T00:00:00.000Z\"}}",
		    K_TEMPLATES[i].type, K_TEMPLATES[i].id, K_TEMPLATES[i].name, K_TEMPLATES[i].desc, K_TEMPLATES[i].id);
	}
	if (rc == 0 && buf_puts(&tb, "]}") == 0)
		rc = resp_send_json(resp, 200, &tb, is_head);
	else
		rc = -1;
	hw_buf_free(&tb);
	return rc;
}

static int handle_join_game(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!req->method || strcasecmp(req->method, "POST") != 0) {
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	int64_t place_id = 0;
	char game_id[64] = "";
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		(void)json_extract_i64((const char *)req->body, req->body_len, "placeId", &place_id);
		if (place_id <= 0) (void)json_extract_i64((const char *)req->body, req->body_len, "PlaceId", &place_id);
		(void)json_extract_str((const char *)req->body, req->body_len, "gameId", game_id, sizeof(game_id));
	}
	if (place_id <= 0 && req->query) {
		char pid_s[32] = "";
		if (query_get_param(req->query, "placeId", pid_s, sizeof(pid_s)) && pid_s[0]) {
			(void)parse_i64_slice(pid_s, strlen(pid_s), &place_id);
		}
	}
	if (place_id <= 0) {
		return resp_send_static_json(
		    resp, 400,
		    "{\"jobId\":null,\"status\":4,\"statusData\":null,\"joinScriptUrl\":null,"
		    "\"authenticationUrl\":null,\"authenticationTicket\":null,"
		    "\"message\":\"placeId is required.\",\"joinScript\":null,\"queuePosition\":0}",
		    is_head);
	}
	if (!game_id[0]) {
		snprintf(game_id, sizeof(game_id), "rcc-room-%" PRId64 "-public", place_id);
	}
	compat_user me;
	resolve_authenticated_user(st, req, &me);
	const char *origin_host = compat_req_host(req);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	rc |= buf_puts(&b, "{\"jobId\":");
	rc |= buf_json_str_empty(&b, game_id);
	rc |= buf_printf(&b,
	                 ",\"status\":2,\"statusData\":null,\"joinScriptUrl\":null,"
	                 "\"authenticationUrl\":\"https://%s/\",\"authenticationTicket\":\"local-ticket\","
	                 "\"message\":\"Success\",\"placeId\":%" PRId64 ",\"roomId\":",
	                 origin_host, place_id);
	rc |= buf_json_str_empty(&b, game_id);
	rc |= buf_printf(&b,
	                 ",\"joinScript\":{\"ClientPort\":0,\"MachineAddress\":\"127.0.0.1\",\"ServerPort\":443,"
	                 "\"GameFqdn\":\"%s\",\"UserId\":%" PRId64 ",\"UserName\":",
	                 origin_host, me.id);
	rc |= buf_json_str_empty(&b, me.name);
	rc |= buf_puts(&b, ",\"DisplayName\":");
	rc |= buf_json_str_empty(&b, me.display_name);
	rc |= buf_puts(&b, ",\"GameId\":");
	rc |= buf_json_str_empty(&b, game_id);
	rc |= buf_printf(&b,
	                 ",\"PlaceId\":%" PRId64 ",\"UniverseId\":%" PRId64
	                 ",\"IsPrivateServer\":false,\"IsReservedServer\":false,\"BaseUrl\":\"https://%s/\","
	                 "\"SessionId\":",
	                 place_id, place_id, origin_host);
	rc |= buf_json_str_empty(&b, game_id);
	rc |= buf_printf(&b,
	                 ",\"WebTransportRelayUrl\":\"wss://%s/wt-relay?room=%s&ticket=local-ticket\","
	                 "\"UseWebTransport\":true,\"IsLocalJoin\":true},\"queuePosition\":0}",
	                 origin_host, game_id);
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_presence_last_online(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       int is_head) {
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t n = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		n = json_extract_i64_array((const char *)req->body, req->body_len, "userIds", ids, COMPAT_MAX_BATCH_IDS);
	}
	char ts[32];
	format_iso_sec(compat_now_sec(st), ts, sizeof(ts));
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"lastOnlineTimestamps\":[");
	for (size_t i = 0; rc == 0 && i < n; i++) {
		char user_ts[32];
		snprintf(user_ts, sizeof(user_ts), "%s", ts);
		compat_presence pr;
		if (compat_lookup_user_presence(st, ids[i], &pr) && pr.updated_at > 0) {
			format_iso_sec(pr.updated_at, user_ts, sizeof(user_ts));
		}
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc = buf_printf(&b, "{\"userId\":%" PRId64 ",\"lastOnline\":\"%s\"}", ids[i], user_ts);
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_voice_user_opt_in(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (!req->method || (strcasecmp(req->method, "POST") != 0 && strcasecmp(req->method, "PATCH") != 0)) {
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	compat_user me;
	resolve_authenticated_user(st, req, &me);
	int opt_in = 1;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		int bval = 1;
		if (compat_json_extract_bool((const char *)req->body, req->body_len, "isUserOptIn", &bval)) {
			opt_in = bval;
		} else if (compat_json_extract_bool((const char *)req->body, req->body_len, "isVoiceEnabled", &bval)) {
			opt_in = bval;
		}
	}
	pthread_rwlock_wrlock(&st->lock);
	compat_user_settings *us = NULL;
	for (size_t i = 0; i < st->user_settings_count; i++) {
		if (st->user_settings[i].user_id == me.id) {
			us = &st->user_settings[i];
			break;
		}
	}
	if (!us) {
		size_t idx = st->user_settings_count < COMPAT_MAX_USER_SETTINGS ? st->user_settings_count++
		                                                                : (size_t)(me.id % COMPAT_MAX_USER_SETTINGS);
		us = &st->user_settings[idx];
		memset(us, 0, sizeof(*us));
		us->user_id = me.id;
		memcpy(us->who_can_chat, "AllUsers", sizeof("AllUsers"));
		memcpy(us->who_can_follow, "AllUsers", sizeof("AllUsers"));
		memcpy(us->who_can_invite_party, "AllUsers", sizeof("AllUsers"));
	}
	us->voice_enabled = opt_in ? 1 : 0;
	pthread_rwlock_unlock(&st->lock);
	char json[64];
	snprintf(json, sizeof(json), "{\"isUserOptIn\":%s}", opt_in ? "true" : "false");
	return resp_send_static_json(resp, 200, json, is_head);
}

static int handle_voice_user_settings(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      int is_head) {
	compat_user me;
	resolve_authenticated_user(st, req, &me);
	int voice_on = 1;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; i < st->user_settings_count; i++) {
		if (st->user_settings[i].user_id == me.id) {
			voice_on = st->user_settings[i].voice_enabled;
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
	char json[384];
	snprintf(json, sizeof(json),
	         "{\"isVoiceEnabled\":%s,\"isUserOptIn\":%s,\"isVerifiedForVoice\":true,"
	         "\"isBanned\":false,\"bannedUntil\":null,\"canVerifyAgeForVoice\":false,"
	         "\"isUserEligible\":true,\"isOptInDisabled\":false,\"isAvatarVideoOptIn\":false,"
	         "\"isAvatarVideoOptInDisabled\":true,\"isAvatarVideoEligible\":false}",
	         voice_on ? "true" : "false", voice_on ? "true" : "false");
	return resp_send_static_json(resp, 200, json, is_head);
}

static int handle_following_exists(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t n = 0;
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		n = json_extract_i64_array((const char *)req->body, req->body_len, "targetUserIds", ids, COMPAT_MAX_BATCH_IDS);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"followings\":[");
	for (size_t i = 0; rc == 0 && i < n; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc = buf_printf(&b, "{\"isFollowing\":false,\"isFollowed\":false,\"userId\":%" PRId64 "}", ids[i]);
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_thumbnails_icon_ids(const hw_app_http_req *req, const char *qkey, const char *kind,
                                      hw_app_http_resp *resp, int is_head) {
	char csv[512] = "";
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t n = 0;
	if (req->query && query_get_param(req->query, qkey, csv, sizeof(csv)) && csv[0]) {
		n = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	const char *scheme = compat_req_scheme(req);
	const char *host = compat_req_host(req);
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < n; i++) {
		char url[320];
		snprintf(url, sizeof(url), "%s://%s/roblox/thumbnails/%s/%" PRId64 "?size=150x150", scheme, host, kind, ids[i]);
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc |= buf_printf(&b, "{\"targetId\":%" PRId64 ",\"state\":\"Completed\",\"imageUrl\":", ids[i]);
		rc |= buf_json_str_empty(&b, url);
		rc |= buf_puts(&b, ",\"version\":\"TN3\"}");
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_private_server_enabled(compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	int allowed = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; i < st->universe_cfg_count; i++) {
		if (st->universe_cfgs[i].id == uid) {
			allowed = st->universe_cfgs[i].allow_private_servers;
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
	char json[96];
	snprintf(json, sizeof(json), "{\"privateServersEnabled\":%s,\"price\":0}", allowed ? "true" : "false");
	return resp_send_static_json(resp, 200, json, is_head);
}

static int handle_thumbnail_3d(const hw_app_http_req *req, int is_avatar, hw_app_http_resp *resp, int is_head) {
	int64_t tid = 1;
	char qid[32] = "";
	if (req->query && (query_get_param(req->query, is_avatar ? "userId" : "assetId", qid, sizeof(qid)) ||
	                   query_get_param(req->query, "id", qid, sizeof(qid)))) {
		int64_t parsed = 0;
		if (parse_i64_slice(qid, strlen(qid), &parsed) == 0 && parsed > 0) tid = parsed;
	}
	const char *scheme = compat_req_scheme(req);
	const char *host = compat_req_host(req);
	char url[320];
	snprintf(url, sizeof(url), "%s://%s/roblox/thumbnails/%s/%" PRId64 "?size=420x420", scheme, host,
	         is_avatar ? "Avatar" : "Asset", tid);
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b, "{\"targetId\":%" PRId64 ",\"state\":\"Completed\",\"imageUrl\":", tid);
	rc |= buf_json_str_empty(&b, url);
	rc |= buf_puts(&b, ",\"version\":\"TN3\"}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_studio_text_filter(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char text[512] = "";
	if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
		if (!json_extract_str((const char *)req->body, req->body_len, "text", text, sizeof(text))) {
			(void)json_extract_str((const char *)req->body, req->body_len, "inputText", text, sizeof(text));
		}
	}
	if (!text[0] && req->query) {
		(void)query_get_param(req->query, "text", text, sizeof(text));
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"filteredText\":");
	rc |= buf_json_str_empty(&b, text);
	rc |= buf_puts(&b, ",\"isFiltered\":false}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_datastores_list(compat_state *st, int64_t uid, const hw_app_http_req *req, hw_app_http_resp *resp,
                                  int is_head) {
	char prefix[64] = "";
	if (req->query) (void)query_get_param(req->query, "prefix", prefix, sizeof(prefix));
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"datastores\":[");
	size_t emitted = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; rc == 0 && i < st->ds_entry_count; i++) {
		const compat_ds_entry *e = &st->ds_entries[i];
		if (e->universe_id != uid) continue;
		if (prefix[0] && strncmp(e->store, prefix, strlen(prefix)) != 0) continue;
		int dup = 0;
		for (size_t j = 0; j < i; j++) {
			if (st->ds_entries[j].universe_id == uid && strcmp(st->ds_entries[j].store, e->store) == 0) {
				dup = 1;
				break;
			}
		}
		if (dup) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc |= buf_puts(&b, "{\"name\":");
		rc |= buf_json_str_empty(&b, e->store);
		rc |= buf_puts(&b, ",\"createdTime\":\"2026-12-29T00:00:00Z\"}");
		emitted++;
	}
	pthread_rwlock_unlock(&st->lock);
	rc |= buf_puts(&b, "],\"nextPageCursor\":\"\"}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_secrets_store(compat_state *st, int64_t uid, const hw_app_http_req *req, hw_app_http_resp *resp,
                                int is_head) {
	if (req->method && strcasecmp(req->method, "POST") == 0) {
		char skey[64] = "";
		char sdom[128] = "*";
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			(void)json_extract_str((const char *)req->body, req->body_len, "key", skey, sizeof(skey));
			if (!json_extract_str((const char *)req->body, req->body_len, "domain", sdom, sizeof(sdom)) || !sdom[0]) {
				snprintf(sdom, sizeof(sdom), "*");
			}
		}
		if (!skey[0]) {
			return resp_send_roblox_error(resp, 400, 1, "key is required.", 0, 0, NULL, is_head);
		}
		pthread_rwlock_wrlock(&st->lock);
		compat_secret *slot = NULL;
		for (size_t i = 0; i < st->secret_count; i++) {
			if (st->secrets[i].universe_id == uid && strcmp(st->secrets[i].key, skey) == 0) {
				slot = &st->secrets[i];
				break;
			}
		}
		if (!slot && st->secret_count < COMPAT_MAX_SECRETS) {
			slot = &st->secrets[st->secret_count++];
		}
		if (slot) {
			slot->universe_id = uid;
			snprintf(slot->key, sizeof(slot->key), "%s", skey);
			snprintf(slot->domain, sizeof(slot->domain), "%s", sdom);
		}
		pthread_rwlock_unlock(&st->lock);
	} else if (req->method && strcasecmp(req->method, "DELETE") == 0) {
		char skey[64] = "";
		if (req->query) (void)query_get_param(req->query, "key", skey, sizeof(skey));
		if (!skey[0] && req->body && req->body_len > 0) {
			(void)json_extract_str((const char *)req->body, req->body_len, "key", skey, sizeof(skey));
		}
		if (skey[0]) {
			pthread_rwlock_wrlock(&st->lock);
			for (size_t i = 0; i < st->secret_count; i++) {
				if (st->secrets[i].universe_id == uid && strcmp(st->secrets[i].key, skey) == 0) {
					st->secrets[i] = st->secrets[st->secret_count - 1];
					st->secret_count--;
					break;
				}
			}
			pthread_rwlock_unlock(&st->lock);
		}
		return resp_send_static_json(resp, 200, "{}", is_head);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"secrets\":[");
	size_t emitted = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; rc == 0 && i < st->secret_count; i++) {
		if (st->secrets[i].universe_id != uid) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc |= buf_puts(&b, "{\"key\":");
		rc |= buf_json_str_empty(&b, st->secrets[i].key);
		rc |= buf_puts(&b, ",\"domain\":");
		rc |= buf_json_str_empty(&b, st->secrets[i].domain);
		rc |= hw_buf_append_u8(&b, '}');
		emitted++;
	}
	pthread_rwlock_unlock(&st->lock);
	rc |= buf_puts(&b, "]}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_datastores_entries(compat_state *st, int64_t uid, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     int is_head) {
	char store[64] = "";
	char scope[32] = "global";
	char prefix[64] = "";
	if (req->query) {
		(void)query_get_param(req->query, "datastoreName", store, sizeof(store));
		if (!query_get_param(req->query, "scope", scope, sizeof(scope)) || !scope[0]) {
			memcpy(scope, "global", sizeof("global"));
		}
		(void)query_get_param(req->query, "prefix", prefix, sizeof(prefix));
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"keys\":[");
	size_t emitted = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; rc == 0 && i < st->ds_entry_count; i++) {
		const compat_ds_entry *e = &st->ds_entries[i];
		if (e->universe_id != uid) continue;
		if (store[0] && strcmp(e->store, store) != 0) continue;
		if (strcmp(e->scope, scope) != 0) continue;
		if (prefix[0] && strncmp(e->key, prefix, strlen(prefix)) != 0) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc |= buf_puts(&b, "{\"scope\":");
		rc |= buf_json_str_empty(&b, e->scope);
		rc |= buf_puts(&b, ",\"key\":");
		rc |= buf_json_str_empty(&b, e->key);
		rc |= hw_buf_append_u8(&b, '}');
		emitted++;
	}
	pthread_rwlock_unlock(&st->lock);
	rc |= buf_puts(&b, "],\"nextPageCursor\":\"\"}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_datastores_entry(compat_state *st, int64_t uid, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   int is_head) {
	char store[64] = "";
	char scope[32] = "global";
	char key[96] = "";
	if (req->query) {
		(void)query_get_param(req->query, "datastoreName", store, sizeof(store));
		if (!query_get_param(req->query, "scope", scope, sizeof(scope)) || !scope[0]) {
			memcpy(scope, "global", sizeof("global"));
		}
		(void)query_get_param(req->query, "entryKey", key, sizeof(key));
	}
	if (!store[0] || !key[0]) {
		return resp_send_roblox_error(resp, 400, 1, "datastoreName and entryKey required.", 0, 0, NULL, is_head);
	}
	if (req->method && strcasecmp(req->method, "POST") == 0) {
		char val[512] = "null";
		if (req->body && req->body_len > 0) {
			size_t n = req->body_len < sizeof(val) - 1 ? req->body_len : sizeof(val) - 1;
			memcpy(val, req->body, n);
			val[n] = '\0';
		}
		int64_t ver = 1;
		pthread_rwlock_wrlock(&st->lock);
		compat_ds_entry *slot = NULL;
		for (size_t i = 0; i < st->ds_entry_count; i++) {
			compat_ds_entry *e = &st->ds_entries[i];
			if (e->universe_id == uid && strcmp(e->store, store) == 0 && strcmp(e->scope, scope) == 0 &&
			    strcmp(e->key, key) == 0) {
				slot = e;
				break;
			}
		}
		if (!slot && st->ds_entry_count < COMPAT_MAX_DS_ENTRIES) {
			slot = &st->ds_entries[st->ds_entry_count++];
			memset(slot, 0, sizeof(*slot));
		}
		if (slot) {
			slot->universe_id = uid;
			snprintf(slot->store, sizeof(slot->store), "%s", store);
			snprintf(slot->scope, sizeof(slot->scope), "%s", scope);
			snprintf(slot->key, sizeof(slot->key), "%s", key);
			snprintf(slot->value, sizeof(slot->value), "%s", val);
			slot->version++;
			ver = slot->version;
		}
		pthread_rwlock_unlock(&st->lock);
		char json[192];
		snprintf(json, sizeof(json),
		         "{\"version\":\"%" PRId64 "\",\"deleted\":false,\"contentLength\":%zu,"
		         "\"createdTime\":\"2026-12-29T00:00:00Z\",\"objectCreatedTime\":\"2026-12-29T00:00:00Z\"}",
		         ver, strlen(val));
		return resp_send_static_json(resp, 200, json, is_head);
	}
	if (req->method && strcasecmp(req->method, "DELETE") == 0) {
		pthread_rwlock_wrlock(&st->lock);
		for (size_t i = 0; i < st->ds_entry_count; i++) {
			compat_ds_entry *e = &st->ds_entries[i];
			if (e->universe_id == uid && strcmp(e->store, store) == 0 && strcmp(e->scope, scope) == 0 &&
			    strcmp(e->key, key) == 0) {
				st->ds_entries[i] = st->ds_entries[st->ds_entry_count - 1];
				st->ds_entry_count--;
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
		return resp_send_static_json(resp, 200, "{}", is_head);
	}

	char val[512] = "";
	int found = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; i < st->ds_entry_count; i++) {
		const compat_ds_entry *e = &st->ds_entries[i];
		if (e->universe_id == uid && strcmp(e->store, store) == 0 && strcmp(e->scope, scope) == 0 &&
		    strcmp(e->key, key) == 0) {
			snprintf(val, sizeof(val), "%s", e->value);
			found = 1;
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
	if (!found) {
		return resp_send_roblox_error(resp, 404, 0, "Entry not found.", 0, 0, NULL, is_head);
	}
	return resp_send_static_json(resp, 200, val, is_head);
}

static int handle_teamcreate_collaborators(compat_state *st, int64_t uid, const hw_app_http_req *req,
                                           hw_app_http_resp *resp, int is_head) {
	if (req->method && strcasecmp(req->method, "POST") == 0) {
		int64_t sub_id = 0;
		char uname[64] = "";
		char act[24] = "Edit";
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			const char *js = (const char *)req->body;
			if (!json_extract_i64(js, req->body_len, "subjectId", &sub_id)) {
				(void)json_extract_i64(js, req->body_len, "userId", &sub_id);
			}
			(void)json_extract_str(js, req->body_len, "username", uname, sizeof(uname));
			if (!json_extract_str(js, req->body_len, "action", act, sizeof(act))) {
				(void)json_extract_str(js, req->body_len, "permission", act, sizeof(act));
			}
		}
		if (sub_id <= 0 && !uname[0]) {
			return resp_send_roblox_error(resp, 400, 1, "subjectId or username required.", 0, 0, NULL, is_head);
		}
		if (!act[0]) memcpy(act, "Edit", sizeof("Edit"));
		pthread_rwlock_wrlock(&st->lock);
		if (sub_id <= 0) {
			for (size_t i = 0; i < st->user_count; i++) {
				if (strcasecmp(st->users[i].name, uname) == 0) {
					sub_id = st->users[i].id;
					break;
				}
			}
			if (sub_id <= 0) sub_id = st->next_user_id++;
		}
		if (!uname[0]) {
			compat_user tmpu;
			resolve_user_locked(st, sub_id, &tmpu);
			snprintf(uname, sizeof(uname), "%s", tmpu.name[0] ? tmpu.name : "Collaborator");
		}
		compat_collaborator *slot = NULL;
		for (size_t i = 0; i < st->collaborator_count; i++) {
			if (st->collaborators[i].universe_id == uid && st->collaborators[i].user_id == sub_id) {
				slot = &st->collaborators[i];
				break;
			}
		}
		if (!slot && st->collaborator_count < COMPAT_MAX_COLLABORATORS) {
			slot = &st->collaborators[st->collaborator_count++];
		}
		if (slot) {
			slot->universe_id = uid;
			slot->user_id = sub_id;
			snprintf(slot->username, sizeof(slot->username), "%s", uname);
			snprintf(slot->action, sizeof(slot->action), "%s", act);
		}
		pthread_rwlock_unlock(&st->lock);
	} else if (req->method && strcasecmp(req->method, "DELETE") == 0) {
		int64_t sub_id = 0;
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			if (!json_extract_i64((const char *)req->body, req->body_len, "subjectId", &sub_id)) {
				(void)json_extract_i64((const char *)req->body, req->body_len, "userId", &sub_id);
			}
		}
		if (sub_id <= 0 && req->query) {
			char qid[32] = "";
			if (query_get_param(req->query, "subjectId", qid, sizeof(qid)) ||
			    query_get_param(req->query, "userId", qid, sizeof(qid))) {
				(void)parse_i64_slice(qid, strlen(qid), &sub_id);
			}
		}
		if (sub_id > 0) {
			pthread_rwlock_wrlock(&st->lock);
			for (size_t i = 0; i < st->collaborator_count; i++) {
				if (st->collaborators[i].universe_id == uid && st->collaborators[i].user_id == sub_id) {
					st->collaborators[i] = st->collaborators[st->collaborator_count - 1];
					st->collaborator_count--;
					break;
				}
			}
			pthread_rwlock_unlock(&st->lock);
		}
		return resp_send_static_json(resp, 200, "{}", is_head);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	size_t emitted = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; rc == 0 && i < st->collaborator_count; i++) {
		if (st->collaborators[i].universe_id != uid) continue;
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc |= buf_printf(&b, "{\"subjectType\":\"User\",\"subjectId\":%" PRId64 ",\"username\":",
		                 st->collaborators[i].user_id);
		rc |= buf_json_str_empty(&b, st->collaborators[i].username);
		rc |= buf_puts(&b, ",\"action\":");
		rc |= buf_json_str_empty(&b, st->collaborators[i].action);
		rc |= hw_buf_append_u8(&b, '}');
		emitted++;
	}
	pthread_rwlock_unlock(&st->lock);
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_developer_products(compat_state *st, int64_t uid, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     int is_head) {
	if (req->method && strcasecmp(req->method, "POST") == 0) {
		char pname[96] = "Developer Product";
		char pdesc[256] = "";
		int64_t price = 0;
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			const char *js = (const char *)req->body;
			if (!json_extract_str(js, req->body_len, "name", pname, sizeof(pname))) {
				(void)json_extract_str(js, req->body_len, "Name", pname, sizeof(pname));
			}
			if (!json_extract_str(js, req->body_len, "description", pdesc, sizeof(pdesc))) {
				(void)json_extract_str(js, req->body_len, "Description", pdesc, sizeof(pdesc));
			}
			if (!json_extract_i64(js, req->body_len, "priceInRobux", &price)) {
				(void)json_extract_i64(js, req->body_len, "PriceInRobux", &price);
			}
		}
		if (!pname[0]) memcpy(pname, "Developer Product", sizeof("Developer Product"));
		if (price < 0) price = 0;
		compat_dev_product created;
		memset(&created, 0, sizeof(created));
		pthread_rwlock_wrlock(&st->lock);
		if (st->next_dev_product_id <= 0) st->next_dev_product_id = 100001;
		created.id = st->next_dev_product_id++;
		created.universe_id = uid;
		snprintf(created.name, sizeof(created.name), "%s", pname);
		snprintf(created.description, sizeof(created.description), "%s", pdesc);
		created.price = price;
		size_t idx = st->dev_product_count < COMPAT_MAX_DEV_PRODUCTS
		                 ? st->dev_product_count++
		                 : (size_t)(created.id % COMPAT_MAX_DEV_PRODUCTS);
		st->dev_products[idx] = created;
		pthread_rwlock_unlock(&st->lock);

		hw_buf cb;
		hw_buf_init(&cb);
		int rc = buf_printf(&cb, "{\"id\":%" PRId64 ",\"ProductId\":%" PRId64 ",\"DeveloperProductId\":%" PRId64
		                         ",\"Name\":",
		                    created.id, created.id, created.id);
		rc |= buf_json_str_empty(&cb, created.name);
		rc |= buf_puts(&cb, ",\"Description\":");
		rc |= buf_json_str_empty(&cb, created.description);
		rc |= buf_printf(&cb, ",\"PriceInRobux\":%" PRId64 "}", created.price);
		int out = (rc == 0) ? resp_send_json(resp, 200, &cb, is_head) : -1;
		hw_buf_free(&cb);
		return out;
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"DeveloperProducts\":[");
	size_t count = 0;
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; rc == 0 && i < st->dev_product_count; i++) {
		if (st->dev_products[i].universe_id != uid) continue;
		if (count > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc |= buf_printf(&b, "{\"ProductId\":%" PRId64 ",\"DeveloperProductId\":%" PRId64 ",\"Name\":",
		                 st->dev_products[i].id, st->dev_products[i].id);
		rc |= buf_json_str_empty(&b, st->dev_products[i].name);
		rc |= buf_puts(&b, ",\"Description\":");
		rc |= buf_json_str_empty(&b, st->dev_products[i].description);
		rc |= buf_printf(&b, ",\"PriceInRobux\":%" PRId64 ",\"IconImageAssetId\":0}", st->dev_products[i].price);
		count++;
	}
	pthread_rwlock_unlock(&st->lock);
	rc |= buf_printf(&b, "],\"FinalPage\":true,\"PageSize\":50,\"TotalCount\":%zu}", count);
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int handle_teamcreate_settings(compat_state *st, int64_t uid, const hw_app_http_req *req,
                                      hw_app_http_resp *resp, int is_head) {
	int enabled = 0;
	int is_mut = (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0));
	if (is_mut) {
		pthread_rwlock_wrlock(&st->lock);
		compat_universe_cfg *c = compat_universe_cfg_get_or_create_locked(st, uid);
		if (req->body && req->body_len > 0 && req->body_len <= HW_ROBLOX_API_COMPAT_MAX_BODY_BYTES) {
			int bval = 0;
			if (compat_json_extract_bool((const char *)req->body, req->body_len, "isEnabled", &bval)) {
				c->team_create_enabled = bval;
			}
		}
		enabled = c->team_create_enabled;
		pthread_rwlock_unlock(&st->lock);
	} else {
		pthread_rwlock_rdlock(&st->lock);
		for (size_t i = 0; i < st->universe_cfg_count; i++) {
			if (st->universe_cfgs[i].id == uid) {
				enabled = st->universe_cfgs[i].team_create_enabled;
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
	}
	char json[64];
	snprintf(json, sizeof(json), "{\"isEnabled\":%s}", enabled ? "true" : "false");
	return resp_send_static_json(resp, 200, json, is_head);
}

static int append_creator_store_asset_obj(hw_buf *b, int64_t asset_id) {
	const char *name = "Roblox Asset";
	const char *desc = "Creator Store asset served by holyWisp.";
	const char *creator = "Roblox";
	int64_t creator_id = 1;
	int asset_type = 10;
	int64_t price = 0;
	for (size_t i = 0; i < sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]); i++) {
		if (CATALOG_ITEMS[i].id == asset_id) {
			name = CATALOG_ITEMS[i].name;
			desc = CATALOG_ITEMS[i].description;
			creator = CATALOG_ITEMS[i].creator_name;
			creator_id = CATALOG_ITEMS[i].creator_id;
			asset_type = CATALOG_ITEMS[i].asset_type;
			price = CATALOG_ITEMS[i].price;
			break;
		}
	}
	for (size_t i = 0; i < sizeof(FALLBACK_GAMES) / sizeof(FALLBACK_GAMES[0]); i++) {
		if (FALLBACK_GAMES[i].place_id == asset_id) {
			name = FALLBACK_GAMES[i].title;
			desc = FALLBACK_GAMES[i].description;
			creator = FALLBACK_GAMES[i].creator;
			creator_id = FALLBACK_GAMES[i].creator_id;
			asset_type = 9;
			price = 0;
			break;
		}
	}
	if (buf_printf(b, "{\"asset\":{\"id\":%" PRId64 ",\"name\":", asset_id) != 0 ||
	    buf_json_str_empty(b, name) != 0 || buf_puts(b, ",\"description\":") != 0 ||
	    buf_json_str_empty(b, desc) != 0 ||
	    buf_printf(b,
	               ",\"assetTypeId\":%d,\"isEndorsed\":false,\"createdUtc\":\"2010-01-01T00:00:00Z\","
	               "\"updatedUtc\":\"2026-12-29T00:00:00Z\"},\"creator\":{\"id\":%" PRId64 ",\"name\":",
	               asset_type, creator_id) != 0 ||
	    buf_json_str_empty(b, creator) != 0 ||
	    buf_printf(b,
	               ",\"type\":1,\"isVerifiedCreator\":true},\"voting\":{\"showVotes\":true,"
	               "\"upVotes\":100,\"downVotes\":0,\"canVote\":true,\"userVote\":null,"
	               "\"hasVoted\":false,\"voteCount\":100,\"upVotePercent\":100},"
	               "\"fiatProduct\":{\"purchasable\":%s,\"price\":{\"quantity\":{\"significand\":%" PRId64
	               ",\"exponent\":0}}}}",
	               price > 0 ? "true" : "false", price) != 0) {
		return -1;
	}
	return 0;
}

static int handle_creator_store_asset(int64_t asset_id, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = append_creator_store_asset_obj(&b, asset_id);
	if (rc == 0) rc = resp_send_json(resp, 200, &b, is_head);
	hw_buf_free(&b);
	return rc;
}

static int handle_toolbox_items_details(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char csv[512] = "";
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t n = 0;
	if (query_get_param(req->query, "assetIds", csv, sizeof(csv)) && csv[0]) {
		n = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < n; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc = append_creator_store_asset_obj(&b, ids[i]);
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_universe_activate(compat_state *st, int64_t uid, int active, const hw_app_http_req *req,
                                    hw_app_http_resp *resp, int is_head) {
	if (!req->method || strcasecmp(req->method, "POST") != 0) {
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	pthread_rwlock_wrlock(&st->lock);
	compat_universe_cfg *c = compat_universe_cfg_get_or_create_locked(st, uid);
	c->is_active = active ? 1 : 0;
	snprintf(c->privacy_type, sizeof(c->privacy_type), "%s", active ? "Public" : "Private");
	pthread_rwlock_unlock(&st->lock);
	return resp_send_static_json(resp, 200, "{}", is_head);
}

static int handle_user_emotes(compat_state *st, int64_t uid, hw_app_http_resp *resp, int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; rc == 0 && i < st->user_emotes_count; i++) {
		if (st->user_emotes[i].user_id == uid) {
			for (size_t j = 0; rc == 0 && j < st->user_emotes[i].count; j++) {
				const compat_emote_slot *slot = &st->user_emotes[i].slots[j];
				if (j > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				rc |= buf_printf(&b, "{\"assetId\":%" PRId64 ",\"assetName\":", slot->asset_id);
				rc |= buf_json_str_empty(&b, slot->asset_name);
				rc |= buf_printf(&b, ",\"position\":%d}", slot->position);
			}
			break;
		}
	}
	pthread_rwlock_unlock(&st->lock);
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_auth_ticket_redeem(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     int is_head) {
	compat_user u;
	resolve_authenticated_user(st, req, &u);
	if (u.id <= 0) u.id = 1;
	char tok[COMPAT_STUDIO_TOKEN_BYTES * 2u + 1u];
	if (compat_issue_studio_session(st, u.id, tok, sizeof(tok)) == 0) {
		const char *host = compat_req_host(req);
		char cookie_hdr[256];
		if (strcmp(host, "roblox.int.eli.gift") == 0 || strstr(host, ".roblox.int.eli.gift") != NULL) {
			snprintf(cookie_hdr, sizeof(cookie_hdr),
			         "Set-Cookie: .ROBLOSECURITY=%s; Domain=.roblox.int.eli.gift; Path=/; Max-Age=%d; Secure; "
			         "HttpOnly; SameSite=Lax",
			         tok, COMPAT_STUDIO_COOKIE_TTL_S);
		} else {
			snprintf(cookie_hdr, sizeof(cookie_hdr),
			         "Set-Cookie: .ROBLOSECURITY=%s; Path=/; Max-Age=%d; Secure; HttpOnly; SameSite=Lax", tok,
			         COMPAT_STUDIO_COOKIE_TTL_S);
		}
		add_extra_header(resp, cookie_hdr);
	}
	return resp_send_static_json(resp, 200, "{}", is_head);
}

static int handle_universes_multiget(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     int is_head) {
	char csv[512] = "";
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t n = 0;
	if (query_get_param(req->query, "ids", csv, sizeof(csv)) && csv[0]) {
		n = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	if (n == 0) {
		ids[0] = 1818;
		ids[1] = 189707;
		n = 2;
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[");
	for (size_t i = 0; rc == 0 && i < n; i++) {
		compat_universe_cfg cfg;
		int found = 0;
		pthread_rwlock_rdlock(&st->lock);
		for (size_t j = 0; j < st->universe_cfg_count; j++) {
			if (st->universe_cfgs[j].id == ids[i]) {
				cfg = st->universe_cfgs[j];
				found = 1;
				break;
			}
		}
		pthread_rwlock_unlock(&st->lock);
		if (!found) compat_universe_cfg_default(ids[i], &cfg);
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc |= buf_printf(&b, "{\"id\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"name\":", cfg.id, cfg.id);
		rc |= buf_json_str_empty(&b, cfg.name);
		rc |= buf_puts(&b, ",\"description\":");
		rc |= buf_json_str_empty(&b, cfg.description);
		rc |= buf_puts(&b, ",\"creatorType\":\"User\",\"creatorTargetId\":1,\"creatorName\":\"Roblox\",\"isActive\":");
		rc |= buf_puts(&b, cfg.is_active ? "true" : "false");
		rc |= buf_puts(&b, ",\"privacyType\":");
		rc |= buf_json_str_empty(&b, cfg.privacy_type);
		rc |= hw_buf_append_u8(&b, '}');
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_universes_multiget_permissions(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char csv[512] = "";
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t n = 0;
	if (query_get_param(req->query, "ids", csv, sizeof(csv)) && csv[0]) {
		n = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	if (n == 0) {
		ids[0] = 1818;
		ids[1] = 189707;
		n = 2;
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	for (size_t i = 0; rc == 0 && i < n; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc = buf_printf(&b, "{\"universeId\":%" PRId64 ",\"canManage\":true,\"canCloudEdit\":true}", ids[i]);
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_universes_multiget_teamcreate(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                                int is_head) {
	char csv[512] = "";
	int64_t ids[COMPAT_MAX_BATCH_IDS];
	size_t n = 0;
	if (query_get_param(req->query, "ids", csv, sizeof(csv)) && csv[0]) {
		n = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
	}
	if (n == 0) {
		ids[0] = 1818;
		ids[1] = 189707;
		n = 2;
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	pthread_rwlock_rdlock(&st->lock);
	for (size_t i = 0; rc == 0 && i < n; i++) {
		int enabled = 0;
		for (size_t j = 0; j < st->universe_cfg_count; j++) {
			if (st->universe_cfgs[j].id == ids[i]) {
				enabled = st->universe_cfgs[j].team_create_enabled;
				break;
			}
		}
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc = buf_printf(&b, "{\"id\":%" PRId64 ",\"isEnabled\":%s}", ids[i], enabled ? "true" : "false");
	}
	pthread_rwlock_unlock(&st->lock);
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_toolbox_marketplace(const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	char kw[128] = "";
	if (!query_get_param(req->query, "keyword", kw, sizeof(kw)) || !kw[0]) {
		(void)query_get_param(req->query, "query", kw, sizeof(kw));
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"totalResults\":");
	size_t matched = 0;
	for (size_t i = 0; i < sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]); i++) {
		if (!kw[0] || str_icontains(CATALOG_ITEMS[i].name, kw) || str_icontains(CATALOG_ITEMS[i].description, kw)) {
			matched++;
		}
	}
	rc |= buf_printf(&b, "%zu,\"filteredKeyword\":", matched);
	rc |= buf_json_str_empty(&b, kw);
	rc |= buf_puts(&b, ",\"nextPageCursor\":null,\"data\":[");
	size_t emitted = 0;
	for (size_t i = 0; rc == 0 && i < sizeof(CATALOG_ITEMS) / sizeof(CATALOG_ITEMS[0]); i++) {
		if (kw[0] && !str_icontains(CATALOG_ITEMS[i].name, kw) && !str_icontains(CATALOG_ITEMS[i].description, kw)) {
			continue;
		}
		if (emitted > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc = buf_printf(&b, "{\"id\":%" PRId64 ",\"searchResultSource\":\"Catalog\"}", CATALOG_ITEMS[i].id);
		emitted++;
	}
	rc |= buf_puts(&b, "]}");
	int out = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return out;
}

static int compat_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!state || !req || !req->path || !resp) return 0;
	compat_state *st = (compat_state *)state;

	char path_buf[512];
	size_t plen = strlen(req->path);
	if (plen == 0 || plen >= sizeof(path_buf)) return 0;
	memcpy(path_buf, req->path, plen + 1);
	if (plen > 1 && path_buf[plen - 1] == '/') path_buf[--plen] = '\0';

	// Intercept /stomp/up/<rule>/<rest> and /rbx/<rule>/<rest> for local-DB service rules before falling through.
	const char *rstart = NULL;
	if (strncmp(path_buf, "/stomp/up/", 10) == 0) {
		rstart = path_buf + 10;
	} else if (strncmp(path_buf, "/rbx/", 5) == 0) {
		rstart = path_buf + 5;
	}
	if (rstart) {
		const char *rslash = strchr(rstart, '/');
		if (!rslash) return 0;
		size_t rlen = (size_t)(rslash - rstart);
		if (rlen == 0 || rlen >= 48) return 0;
		char rule[48];
		memcpy(rule, rstart, rlen);
		rule[rlen] = '\0';
		if (!compat_is_local_stomp_rule(rule)) return 0;
		size_t rest_len = strlen(rslash);
		memmove(path_buf, rslash, rest_len + 1);
		plen = rest_len;
	}

	// Strip /clientsettings prefix so /clientsettings/v2/* routes through the v2 handlers.
	if (strncmp(path_buf, "/clientsettings/v2/", 19) == 0) {
		size_t rest_len = strlen(path_buf + 15);
		memmove(path_buf, path_buf + 15, rest_len + 1);
		plen = rest_len;
	}

	int is_options = (req->method && strcasecmp(req->method, "OPTIONS") == 0);
	int is_head = (req->method && strcasecmp(req->method, "HEAD") == 0);
	int64_t id = 0;

	// ---- Cloudflare Realtime Voice Chat (SFU + TURN) ----
	if (hw_roblox_voice_handle_http(path_buf, req, resp, is_head)) {
		return 1;
	}
	// ---- Parties / Squads & Party Voice ----
	if ((strncmp(path_buf, "/roblox/party/", 14) == 0 || strncmp(path_buf, "/squads/v1/", 11) == 0) &&
	    hw_roblox_party_handle_http(path_buf, req, resp, is_head)) {
		return 1;
	}
	if (strcmp(path_buf, "/v1/settings/user-settings") == 0) {
		return is_options ? resp_send_options(resp) : handle_user_settings(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/settings/user") == 0 || strcmp(path_buf, "/voice/v1/settings/user") == 0) {
		return is_options ? resp_send_options(resp) : handle_voice_user_settings(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/settings/user-opt-in") == 0 || strcmp(path_buf, "/voice/v1/settings/user-opt-in") == 0) {
		return is_options ? resp_send_options(resp) : handle_voice_user_opt_in(st, req, resp, is_head);
	}
	if (strncmp(path_buf, "/v1/settings/universe/", 22) == 0 ||
	    strncmp(path_buf, "/voice/v1/settings/universe/", 28) == 0 ||
	    strncmp(path_buf, "/v1/settings/place/", 19) == 0 || strncmp(path_buf, "/voice/v1/settings/place/", 25) == 0) {
		static const char VOICE_SETTINGS_JSON[] =
		    "{\"isVoiceEnabled\":true,\"isUserOptIn\":true,\"isVerifiedForVoice\":true,"
		    "\"isUniverseEnabledForVoice\":true,\"isPlaceEnabledForVoice\":true,"
		    "\"isVoiceOn\":true,\"isBanned\":false,\"bannedUntil\":null,"
		    "\"canVerifyAgeForVoice\":false,\"isUserEligible\":true,\"isOptInDisabled\":false}";
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, VOICE_SETTINGS_JSON, is_head);
	}

	// ---- Users & Social ----
	if (strcmp(path_buf, "/v1/users") == 0 && req->method && strcasecmp(req->method, "POST") == 0) {
		return handle_users_batch(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/users") == 0 && is_options) {
		return resp_send_options(resp);
	}
	if (strcmp(path_buf, "/v1/usernames/users") == 0) {
		return is_options ? resp_send_options(resp) : handle_usernames_batch(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/user-profile-api/v1/user/profiles/get-profiles") == 0 ||
	    strcmp(path_buf, "/apis/user-profile-api/v1/user/profiles/get-profiles") == 0 ||
	    strcmp(path_buf, "/v1/user/profiles/get-profiles") == 0) {
		return is_options ? resp_send_options(resp) : handle_user_profiles_batch(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/ide/welcome") == 0 || strcmp(path_buf, "/ide/welcome/") == 0) {
		if (is_options) return resp_send_options(resp);
		static const char WELCOME_HTML[] =
		    "<!doctype html><html><head><meta charset='utf-8'><title>Roblox Studio Start Page</title>"
		    "<style>body{margin:0;padding:24px;font-family:system-ui,sans-serif;background:#1e1f22;color:#f2f3f5}"
		    "h1{margin:0 0 12px;font-size:20px}p{color:#b5bac1;margin:0 0 16px}"
		    ".grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(220px,1fr));gap:12px}"
		    ".card{background:#2b2d31;border:1px solid #3f4147;border-radius:8px;padding:14px}"
		    "a,button{color:#fff;background:#0074bd;border:0;border-radius:6px;padding:8px 12px;text-decoration:none;cursor:pointer;display:inline-block;margin-top:8px}"
		    "</style></head><body><h1>Roblox Studio</h1><p>Connected to https://roblox.int.eli.gift via STomp</p>"
		    "<div class='grid'>"
		    "<div class='card'><strong>Crossroads</strong><br><small>Place #1818</small><br>"
		    "<a href='roblox-studio:1+launchmode:edit+task:EditPlace+placeId:1818'>Edit Crossroads</a></div>"
		    "<div class='card'><strong>Natural Disaster Survival</strong><br><small>Place #189707</small><br>"
		    "<a href='roblox-studio:1+launchmode:edit+task:EditPlace+placeId:189707'>Edit NDS</a></div>"
		    "<div class='card'><strong>Publish Place</strong><br><small>Upload .rbxl to /rcc/places</small><br>"
		    "<a href='/ide/publish'>Open Publish</a></div>"
		    "<div class='card'><strong>Toolbox</strong><br><small>Catalog &amp; Assets</small><br>"
		    "<a href='/ide/ClientToolbox.aspx'>Open Toolbox</a></div>"
		    "</div></body></html>";
		return resp_send_static_html(resp, 200, WELCOME_HTML, is_head);
	}
	if (strcmp(path_buf, "/ide/publish") == 0 || strcmp(path_buf, "/ide/publish/") == 0) {
		if (is_options) return resp_send_options(resp);
		static const char PUBLISH_HTML[] =
		    "<!doctype html><html><head><meta charset='utf-8'><title>Publish to Roblox</title>"
		    "<style>body{margin:0;padding:24px;font-family:system-ui,sans-serif;background:#1e1f22;color:#f2f3f5}"
		    "h1{margin:0 0 12px;font-size:18px}p{color:#b5bac1}code{background:#2b2d31;padding:2px 6px;border-radius:4px}</style>"
		    "</head><body><h1>Publish Place</h1><p>Upload place binaries directly to <code>POST /rcc/places/&lt;name&gt;</code> on https://roblox.int.eli.gift.</p>"
		    "<p><a href='/ide/welcome' style='color:#60a5fa'>Back to Start Page</a></p></body></html>";
		return resp_send_static_html(resp, 200, PUBLISH_HTML, is_head);
	}
	if (strcasecmp(path_buf, "/ide/ClientToolbox.aspx") == 0) {
		if (is_options) return resp_send_options(resp);
		static const char TOOLBOX_HTML[] =
		    "<!doctype html><html><head><meta charset='utf-8'><title>Roblox Toolbox</title>"
		    "<style>body{margin:0;padding:16px;font-family:system-ui,sans-serif;background:#1e1f22;color:#f2f3f5}"
		    "h1{margin:0 0 10px;font-size:16px}p{color:#b5bac1;font-size:13px}code{background:#2b2d31;padding:2px 6px;border-radius:4px}</style>"
		    "</head><body><h1>Toolbox</h1><p>Assets served from <code>/v1/asset?id=&lt;assetId&gt;</code> via STomp.</p>"
		    "<p><a href='/ide/welcome' style='color:#60a5fa'>Start Page</a></p></body></html>";
		return resp_send_static_html(resp, 200, TOOLBOX_HTML, is_head);
	}
	if (strcmp(path_buf, "/ide/places/defaultsettings") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(
		    resp, 200,
		    "{\"maxPlayerCount\":50,\"socialSlotType\":\"Automatic\",\"customSocialSlotsCount\":4,"
		    "\"allowCopying\":true,\"currentSavedVersion\":1,\"isRootPlace\":true,"
		    "\"name\":\"Baseplate\",\"description\":\"\"}",
		    is_head);
	}
	if (strcasecmp(path_buf, "/ide/publish/UploadExistingAsset") == 0 ||
	    strcasecmp(path_buf, "/ide/publish/uploadnewasset") == 0 ||
	    strcasecmp(path_buf, "/ide/publish/UploadFromCloudEdit") == 0 ||
	    strcasecmp(path_buf, "/Data/Upload.ashx") == 0) {
		if (is_options) return resp_send_options(resp);
		char aid_s[32] = "";
		int64_t aid = 1818;
		if (req->query && (query_get_param(req->query, "assetid", aid_s, sizeof(aid_s)) ||
		                   query_get_param(req->query, "assetId", aid_s, sizeof(aid_s)))) {
			int64_t parsed = 0;
			if (parse_i64_slice(aid_s, strlen(aid_s), &parsed) == 0 && parsed > 0) aid = parsed;
		}
		char id_json[32];
		snprintf(id_json, sizeof(id_json), "%" PRId64, aid);
		return resp_send_static_json(resp, 200, id_json, is_head);
	}
	if (strcmp(path_buf, "/v1/authentication-ticket") == 0) {
		if (is_options) return resp_send_options(resp);
		add_extra_header(resp, "rbx-authentication-ticket: 00000000000000000000000000000000");
		return resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (strcmp(path_buf, "/v1/authentication-ticket/redeem") == 0) {
		return is_options ? resp_send_options(resp) : handle_auth_ticket_redeem(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/user/universes") == 0 || strcmp(path_buf, "/v1/develop/user/universes") == 0 ||
	    strcmp(path_buf, "/v1/search/universes") == 0 || strcmp(path_buf, "/universes/v1/search") == 0 ||
	    strcmp(path_buf, "/v1/universes/multiget") == 0 ||
	    strcmp(path_buf, "/creator-dashboard-api/v1/universes") == 0 ||
	    strcmp(path_buf, "/creator-home-api/v1/experiences") == 0 ||
	    strcmp(path_buf, "/studio-widgets-api/v1/recent-places") == 0 ||
	    strcmp(path_buf, "/studio-widgets-api/v1/places") == 0) {
		return is_options ? resp_send_options(resp) : handle_universes_multiget(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/universes/multiget/permissions") == 0) {
		return is_options ? resp_send_options(resp) : handle_universes_multiget_permissions(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/universes/multiget/teamcreate") == 0) {
		return is_options ? resp_send_options(resp) : handle_universes_multiget_teamcreate(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/gametemplates") == 0 || strcmp(path_buf, "/studio-widgets-api/v1/templates") == 0) {
		return is_options ? resp_send_options(resp) : handle_game_templates(resp, is_head);
	}
	if (strcmp(path_buf, "/creator-home-api/v1/groups") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"groups\":[],\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/studio-plugins-api/v1/plugins") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"plugins\":[],\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/asset-permissions-api/v1/rcc/assets/check-permissions") == 0 ||
	    strcmp(path_buf, "/asset-permissions-api/v1/assets/check-permissions") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"results\":[],\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/game-join-api/v1/join-game") == 0 || strcmp(path_buf, "/v1/join-game") == 0 ||
	    strcmp(path_buf, "/v2/join-game") == 0 || strcmp(path_buf, "/game-join-api/v1/join-game-instance") == 0 ||
	    strcmp(path_buf, "/v1/join-game-instance") == 0 || strcmp(path_buf, "/game-join-api/v1/teleport") == 0) {
		return is_options ? resp_send_options(resp) : handle_join_game(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/teleport/reserve-server") == 0 ||
	    strcmp(path_buf, "/game-join-api/v1/reserve-server") == 0) {
		return is_options ? resp_send_options(resp) : handle_reserve_server(st, 0, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/text/filter") == 0 || strcmp(path_buf, "/v1/text/filter") == 0) {
		return is_options ? resp_send_options(resp) : handle_text_filter_v2(req, resp, is_head);
	}
	if (strcmp(path_buf, "/pe") == 0 || strcmp(path_buf, "/user-heartbeats-api/pulse") == 0 ||
	    (strcmp(path_buf, "/studio/e.png") == 0 && req->method && strcasecmp(req->method, "POST") == 0)) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (strcmp(path_buf, "/studio-service/v1/studio/info") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200,
		                        "{\"version\":\"0.751.0.7511605\",\"studioLocale\":\"en_us\","
		                        "\"isInternalUser\":false}",
		                        is_head);
	}
	if (strcmp(path_buf, "/marketplace-items/v1/items/details") == 0) {
		return is_options ? resp_send_options(resp) : handle_catalog_items_details(req, resp, is_head);
	}
	if (strcmp(path_buf, "/publish/v1/game-passes") == 0 || strcmp(path_buf, "/publish/v1/badges") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/studio-feedback-api/v1/feedback") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"feedback\":[],\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/assets/v1/assets") == 0) {
		if (is_options) return resp_send_options(resp);
		if (!req->method || strcasecmp(req->method, "POST") != 0) {
			return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
		}
		return resp_send_static_json(
		    resp, 200,
		    "{\"path\":\"operations/hw-op-1\",\"done\":true,"
		    "\"response\":{\"@type\":\"type.googleapis.com/roblox.open_cloud.assets.v1.Asset\","
		    "\"path\":\"assets/1818\",\"revisionId\":\"1\",\"assetType\":\"Model\","
		    "\"assetId\":\"1818\",\"displayName\":\"Uploaded Asset\"}}",
		    is_head);
	}
	if (strncmp(path_buf, "/assets/v1/operations/", 22) == 0 && path_buf[22] != '\0') {
		if (is_options) return resp_send_options(resp);
		hw_buf ob;
		hw_buf_init(&ob);
		int rc = buf_puts(&ob, "{\"path\":");
		rc |= buf_json_str_empty(&ob, path_buf + 11);
		rc |= buf_puts(&ob,
		               ",\"done\":true,\"response\":{\"@type\":\"type.googleapis.com/"
		               "roblox.open_cloud.assets.v1.Asset\",\"path\":\"assets/1818\","
		               "\"revisionId\":\"1\",\"assetId\":\"1818\"}}");
		int out = (rc == 0) ? resp_send_json(resp, 200, &ob, is_head) : -1;
		hw_buf_free(&ob);
		return out;
	}
	if (strcmp(path_buf, "/studio-moderation/v1/text-filter") == 0) {
		return is_options ? resp_send_options(resp) : handle_studio_text_filter(req, resp, is_head);
	}
	if (strcmp(path_buf, "/party-api/v1/party/current") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"party\":null}", is_head);
	}
	if (strcmp(path_buf, "/matchmaking-api/v1/matchmaking/info") == 0) {
		return is_options
		           ? resp_send_options(resp)
		           : resp_send_static_json(
		                 resp, 200, "{\"isMatchmakingEnabled\":true,\"region\":\"us-east\",\"latencyMs\":18}", is_head);
	}
	if (strcmp(path_buf, "/studio-notifications/v1/notifications") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"notifications\":[],\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/studio-user-settings/v1/settings") == 0) {
		return is_options
		           ? resp_send_options(resp)
		           : resp_send_static_json(
		                 resp, 200,
		                 "{\"theme\":\"Dark\",\"autoSaveEnabled\":true,\"autoSaveIntervalMinutes\":5}", is_head);
	}
	if (strncmp(path_buf, "/toolbox-service/v1/creations/", 30) == 0 && path_buf[30] != '\0') {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200,
		                        "{\"totalResults\":0,\"filteredKeyword\":\"\",\"nextPageCursor\":null,\"data\":[]}",
		                        is_head);
	}
	if (strcmp(path_buf, "/toolbox-service/v1/marketplace") == 0 ||
	    (strncmp(path_buf, "/toolbox-service/v1/marketplace/", 32) == 0 && path_buf[32] != '\0') ||
	    strcmp(path_buf, "/toolbox-service/v2/assets:search") == 0 ||
	    strcmp(path_buf, "/creator-store-api/v1/search") == 0) {
		return is_options ? resp_send_options(resp) : handle_toolbox_marketplace(req, resp, is_head);
	}
	if (strcmp(path_buf, "/creator-inventory-api/v1/-/creator-inventory-items") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200,
		                                          "{\"creatorInventoryItems\":[],\"data\":[],\"nextPageToken\":\"\"}",
		                                          is_head);
	}
	if (strcmp(path_buf, "/toolbox-service/v1/items/details") == 0) {
		return is_options ? resp_send_options(resp) : handle_toolbox_items_details(req, resp, is_head);
	}
	if (match_id_path(path_buf, "/toolbox-service/v1/voting/assets/", "/votes", &id) ||
	    match_id_path(path_buf, "/toolbox-service/v1/voting/assets/", "/vote", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && (strcasecmp(req->method, "POST") == 0 || strcasecmp(req->method, "DELETE") == 0 ||
		                    strcasecmp(req->method, "PATCH") == 0)) {
			return resp_send_static_json(resp, 200, "{\"success\":true}", is_head);
		}
		char vj[256];
		snprintf(vj, sizeof(vj),
		         "{\"assetId\":%" PRId64 ",\"upVotes\":10,\"downVotes\":0,\"canVote\":true,\"userVote\":null}", id);
		return resp_send_static_json(resp, 200, vj, is_head);
	}
	if (strcmp(path_buf, "/realtime/v1/signalr/negotiate") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200,
		                                          "{\"Url\":\"/realtime/v1/signalr\","
		                                          "\"ConnectionToken\":\"vibeos-token\","
		                                          "\"ConnectionId\":\"00000000-0000-4000-8000-000000000001\","
		                                          "\"KeepAliveTimeout\":20.0,\"DisconnectTimeout\":30.0,"
		                                          "\"ConnectionTimeout\":110.0,\"TryWebSockets\":false,"
		                                          "\"ProtocolVersion\":\"1.4\",\"TransportConnectTimeout\":5.0,"
		                                          "\"LongPollDelay\":0.0}",
		                                          is_head);
	}
	if ((strncmp(path_buf, "/v1/user/", 9) == 0 && strstr(path_buf + 9, "/canmanage/") != NULL) ||
	    (strncmp(path_buf, "/v1/users/", 10) == 0 && strstr(path_buf + 10, "/canmanage/") != NULL)) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"Success\":true,\"CanManage\":true}", is_head);
	}
	if (strcmp(path_buf, "/studio-open-place/v1/openplace") == 0) {
		if (is_options) return resp_send_options(resp);
		char pid_s[32] = {0};
		int64_t place_id = 0;
		if (query_get_param(req->query, "placeId", pid_s, sizeof(pid_s)) && pid_s[0]) {
			place_id = strtoll(pid_s, NULL, 10);
		} else if (query_get_param(req->query, "placeid", pid_s, sizeof(pid_s)) && pid_s[0]) {
			place_id = strtoll(pid_s, NULL, 10);
		}
		if (place_id <= 0) place_id = 95206881LL;
		const char *tname = "Studio Place";
		switch (place_id) {
		case 95206881LL:
			tname = "Baseplate";
			break;
		case 6560363541LL:
			tname = "Classic Baseplate";
			break;
		case 95206192LL:
			tname = "Flat Terrain";
			break;
		case 520390648LL:
			tname = "Village";
			break;
		case 203810088LL:
			tname = "Castle";
			break;
		case 366130569LL:
			tname = "Suburban";
			break;
		case 264719325LL:
			tname = "Pirate Island";
			break;
		case 13165709401LL:
			tname = "Modern City";
			break;
		case 203812057LL:
			tname = "Classic Obby";
			break;
		case 16078915506LL:
			tname = "Racing";
			break;
		case 17823017290LL:
			tname = "FPS System";
			break;
		case 17823019220LL:
			tname = "Laser Tag";
			break;
		case 18636963376LL:
			tname = "Platformer";
			break;
		default:
			break;
		}
		char json[640];
		snprintf(json, sizeof(json),
		         "{\"teamCreateEnabled\":false,\"universe\":{\"Id\":%" PRId64 "},"
		         "\"place\":{\"Id\":%" PRId64 ",\"Name\":\"%s\","
		         "\"Creator\":{\"CreatorTargetId\":1,\"CreatorType\":\"User\"}}}",
		         place_id, place_id, tname);
		return resp_send_static_json(resp, 200, json, is_head);
	}
	if (strcmp(path_buf, "/universes/v1/universes/create") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"universeId\":1818,\"rootPlaceId\":1818}", is_head);
	}
	{
		int64_t place_id = 0;
		if (match_id_path(path_buf, "/universes/v1/places/", "/universe", &place_id) ||
		    match_id_path(path_buf, "/v1/places/", "/universe", &place_id)) {
			if (is_options) return resp_send_options(resp);
			char json[64];
			snprintf(json, sizeof(json), "{\"universeId\":%" PRId64 "}", place_id);
			return resp_send_static_json(resp, 200, json, is_head);
		}
		int64_t asset_ver = 0;
		if (match_id_version_path(path_buf, "/v1/assetId/", &place_id, &asset_ver) ||
		    match_id_version_path(path_buf, "/v2/assetId/", &place_id, &asset_ver) ||
		    match_id_version_path(path_buf, "/assetdelivery/v1/assetId/", &place_id, &asset_ver) ||
		    match_id_version_path(path_buf, "/assetdelivery/v2/assetId/", &place_id, &asset_ver)) {
			return is_options ? resp_send_options(resp)
			                  : handle_asset_delivery_single(req, place_id, asset_ver, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/assetId/", "", &place_id) ||
		    match_id_path(path_buf, "/v2/assetId/", "", &place_id) ||
		    match_id_path(path_buf, "/assetdelivery/v1/assetId/", "", &place_id) ||
		    match_id_path(path_buf, "/assetdelivery/v2/assetId/", "", &place_id) ||
		    match_id_path(path_buf, "/asset-delivery-api/v1/assetId/", "", &place_id) ||
		    match_id_path(path_buf, "/asset-delivery-api/v2/assetId/", "", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_asset_delivery_single(req, place_id, 0, resp, is_head);
		}
		if (strcmp(path_buf, "/v1/assets/batch") == 0 || strcmp(path_buf, "/v2/assets/batch") == 0 ||
		    strcmp(path_buf, "/assetdelivery/v1/assets/batch") == 0 ||
		    strcmp(path_buf, "/assetdelivery/v2/assets/batch") == 0 ||
		    strcmp(path_buf, "/asset-delivery-api/v1/assets/batch") == 0 ||
		    strcmp(path_buf, "/asset-delivery-api/v2/assets/batch") == 0) {
			return is_options ? resp_send_options(resp) : handle_asset_delivery_batch(req, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/places/", "/teamcreate/active_session/members", &place_id)) {
			if (is_options) return resp_send_options(resp);
			return resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
		}
		if (match_id_path(path_buf, "/packages-api/v1/places/", "/packages", &place_id)) {
			if (is_options) return resp_send_options(resp);
			return resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
		}
		if (match_id_path(path_buf, "/packages-api/v1/packages/", "", &place_id)) {
			if (is_options) return resp_send_options(resp);
			char pjson[160];
			snprintf(pjson, sizeof(pjson),
			         "{\"packageId\":%" PRId64 ",\"assetId\":%" PRId64
			         ",\"assetVersionNumber\":1,\"autoUpdate\":false,\"permission\":\"Own\"}",
			         place_id, place_id);
			return resp_send_static_json(resp, 200, pjson, is_head);
		}
		if (match_id_path(path_buf, "/asset-manager-api/v1/universes/", "/assets", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : resp_send_static_json(
			                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
			                        is_head);
		}
		if (match_id_path(path_buf, "/collaboration-api/v1/universes/", "/sessions", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : resp_send_static_json(resp, 200, "{\"sessions\":[],\"data\":[]}", is_head);
		}
		if (match_id_path(path_buf, "/v1/universes/", "/configuration", &place_id) ||
		    match_id_path(path_buf, "/v2/universes/", "/configuration", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/configuration", &place_id) ||
		    match_id_path(path_buf, "/develop/v2/universes/", "/configuration", &place_id) ||
		    match_id_path(path_buf, "/universes/v1/universes/", "/configuration", &place_id) ||
		    match_id_path(path_buf, "/universes/v1/", "/configuration", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : handle_universe_configuration(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/universes/", "/permissions", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/permissions", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : resp_send_static_json(resp, 200, "{\"canManage\":true,\"canCloudEdit\":true}",
			                                          is_head);
		}
		if (match_id_path(path_buf, "/v1/universes/", "/activate", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/activate", &place_id) ||
		    match_id_path(path_buf, "/universes/v1/universes/", "/activate", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_universe_activate(st, place_id, 1, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/universes/", "/deactivate", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/deactivate", &place_id) ||
		    match_id_path(path_buf, "/universes/v1/universes/", "/deactivate", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_universe_activate(st, place_id, 0, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/universes/v1/universes/", "/places", &place_id) ||
		    match_id_path(path_buf, "/universes/v2/universes/", "/places", &place_id) ||
		    match_id_path(path_buf, "/place-publishing-api/v1/universes/", "/places", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_universe_places(place_id, resp, is_head);
		}
		{
			long long c_uid = 0, c_pid = 0;
			int c_n = 0;
			if (sscanf(path_buf, "/cloud/v2/universes/%lld/places/%lld%n", &c_uid, &c_pid, &c_n) == 2 &&
			    path_buf[c_n] == '\0' && c_uid > 0 && c_pid > 0) {
				return is_options ? resp_send_options(resp)
				                  : handle_cloud_v2_place(st, (int64_t)c_uid, (int64_t)c_pid, req, resp, is_head);
			}
		}
		if (match_id_path(path_buf, "/game-internationalization/v1/supported-languages/games/", "", &place_id)) {
			return is_options
			           ? resp_send_options(resp)
			           : resp_send_static_json(
			                 resp, 200,
			                 "{\"data\":[{\"locale\":{\"id\":1,\"locale\":\"en_us\",\"name\":\"English(US)\","
			                 "\"nativeName\":\"English\"},\"isEnabledForFullExperience\":true}]}",
			                 is_head);
		}
		if (match_id_path(path_buf, "/economy-creator-stats/v1/universes/", "/stats", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : resp_send_static_json(
			                        resp, 200, "{\"data\":{\"Revenue\":0,\"Sales\":0,\"ActiveUsers\":0}}", is_head);
		}
		if (match_id_path(path_buf, "/localization-tables-api/v1/localization-table/tables/", "", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : resp_send_static_json(resp, 200, "{\"data\":[],\"failedEntryCount\":0}", is_head);
		}
		if (match_id_path(path_buf, "/asset-reviews-api/v1/assets/", "/comments", &place_id)) {
			return is_options
			           ? resp_send_options(resp)
			           : resp_send_static_json(
			                 resp, 200,
			                 "{\"comments\":[],\"data\":[],\"nextPageCursor\":null,\"previousPageCursor\":null}",
			                 is_head);
		}
		if (match_id_path(path_buf, "/team-create-api/v1/universes/", "/collaborators", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : handle_teamcreate_collaborators(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/team-create-api/v1/universes/", "/settings", &place_id) ||
		    match_id_path(path_buf, "/v1/universes/", "/teamcreate", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/teamcreate", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : handle_teamcreate_settings(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/datastores/v1/universes/", "/standard-datastores", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_datastores_list(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/datastores/v1/universes/", "/standard-datastores/datastore/entries",
		                  &place_id)) {
			return is_options ? resp_send_options(resp) : handle_datastores_entries(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/datastores/v1/universes/", "/standard-datastores/datastore/entries/entry",
		                  &place_id)) {
			return is_options ? resp_send_options(resp) : handle_datastores_entry(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/secrets-store/v1/universes/", "/secrets", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_secrets_store(st, place_id, req, resp, is_head);
		}
		if (strncmp(path_buf, "/messaging-service/v1/universes/", 32) == 0 &&
		    strstr(path_buf + 32, "/topics/") != NULL) {
			return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{}", is_head);
		}
		if (strncmp(path_buf, "/ordered-data-stores/v1/universes/", 34) == 0 &&
		    strstr(path_buf + 34, "/entries") != NULL) {
			if (is_options) return resp_send_options(resp);
			if (req->method && strcasecmp(req->method, "POST") == 0) {
				int64_t val = 0;
				if (req->body && req->body_len > 0) {
					(void)json_extract_i64((const char *)req->body, req->body_len, "value", &val);
				}
				char ej[sizeof(path_buf) + 64];
				snprintf(ej, sizeof(ej), "{\"path\":\"%s\",\"value\":%" PRId64 "}", path_buf + 24, val);
				return resp_send_static_json(resp, 200, ej, is_head);
			}
			return resp_send_static_json(resp, 200, "{\"entries\":[],\"nextPageToken\":\"\"}", is_head);
		}
		if (match_id_path(path_buf, "/team-create-api/v1/universes/", "/active-session-members", &place_id)) {
			return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
		}
		if (match_id_path(path_buf, "/creator-store-api/v1/assets/", "", &place_id) ||
		    match_id_path(path_buf, "/creator-marketplace-api/v1/assets/", "", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_creator_store_asset(place_id, resp, is_head);
		}
		{
			long long ap_uid = 0, ap_aid = 0;
			int ap_n = 0;
			if (sscanf(path_buf, "/asset-permissions-api/v1/universes/%lld/assets/%lld/permissions%n", &ap_uid, &ap_aid,
			           &ap_n) == 2 &&
			    path_buf[ap_n] == '\0' && ap_uid > 0 && ap_aid > 0) {
				return is_options
				           ? resp_send_options(resp)
				           : resp_send_static_json(
				                 resp, 200,
				                 "{\"results\":[{\"subjectId\":\"1\",\"subjectType\":\"User\","
				                 "\"action\":\"Edit\",\"granted\":true}],\"data\":[]}",
				                 is_head);
			}
		}
		if (match_id_path(path_buf, "/develop/v1/universes/", "", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_universe_by_id(place_id, resp, is_head);
		}
		if (match_id_path(path_buf, "/game-passes/v1/universes/", "/game-passes", &place_id)) {
			if (is_options) return resp_send_options(resp);
			if (req->method && strcasecmp(req->method, "POST") == 0) {
				char gname[96] = "Game Pass";
				if (req->body && req->body_len > 0) {
					(void)json_extract_str((const char *)req->body, req->body_len, "name", gname, sizeof(gname));
				}
				hw_buf gb;
				hw_buf_init(&gb);
				int rc = buf_printf(&gb, "{\"gamePassId\":%" PRId64 ",\"name\":", place_id * 100 + 1);
				rc |= buf_json_str_empty(&gb, gname);
				rc |= hw_buf_append_u8(&gb, '}');
				int out = (rc == 0) ? resp_send_json(resp, 200, &gb, is_head) : -1;
				hw_buf_free(&gb);
				return out;
			}
			return handle_game_passes(st, req, place_id, resp, is_head);
		}
		if (match_id_path(path_buf, "/developer-products/v1/universes/", "/developerproducts", &place_id) ||
		    match_id_path(path_buf, "/v1/universes/", "/developerproducts", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/developerproducts", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_developer_products(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/universes/", "/symbolic-links", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/symbolic-links", &place_id)) {
			return is_options ? resp_send_options(resp)
			                  : resp_send_static_json(
			                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
			                        is_head);
		}
		if (match_id_path(path_buf, "/private-servers/v1/universes/", "/private-servers", &place_id)) {
			if (is_options) return resp_send_options(resp);
			if (st->pg) return handle_game_servers_vip(st, place_id, req, resp, is_head);
			return resp_send_static_json(resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
			                             is_head);
		}
		if (match_id_path(path_buf, "/badges/v1/universes/", "/badges", &place_id)) {
			if (is_options) return resp_send_options(resp);
			if (req->method && strcasecmp(req->method, "POST") == 0) {
				char bname[96] = "Badge";
				if (req->body && req->body_len > 0) {
					(void)json_extract_str((const char *)req->body, req->body_len, "name", bname, sizeof(bname));
				}
				hw_buf bb;
				hw_buf_init(&bb);
				int rc = buf_printf(&bb, "{\"id\":%" PRId64 ",\"name\":", 2124000000LL + place_id);
				rc |= buf_json_str_empty(&bb, bname);
				rc |= buf_puts(&bb, ",\"enabled\":true}");
				int out = (rc == 0) ? resp_send_json(resp, 200, &bb, is_head) : -1;
				hw_buf_free(&bb);
				return out;
			}
			return handle_game_badges(place_id, resp, is_head);
		}
		if (match_id_path(path_buf, "/localization-tables-api/v1/auto-localization-table/games/",
		                  "/auto-localization-table", &place_id)) {
			return is_options
			           ? resp_send_options(resp)
			           : resp_send_static_json(
			                 resp, 200,
			                 "{\"isAutoLocalizationTableEnabled\":false,\"autoLocalizationTableId\":null,"
			                 "\"shouldUseCloudTable\":false}",
			                 is_head);
		}
		if (match_id_path(path_buf, "/cloud/v2/universes/", "", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_cloud_v2_universe(st, place_id, req, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/universes/", "/configuration/vip-servers", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/universes/", "/configuration/vip-servers", &place_id)) {
			if (is_options) return resp_send_options(resp);
			int allowed = 0;
			pthread_rwlock_rdlock(&st->lock);
			for (size_t i = 0; i < st->universe_cfg_count; i++) {
				if (st->universe_cfgs[i].id == place_id) {
					allowed = st->universe_cfgs[i].allow_private_servers;
					break;
				}
			}
			pthread_rwlock_unlock(&st->lock);
			char vj[160];
			snprintf(vj, sizeof(vj),
			         "{\"isEnabled\":%s,\"price\":0,\"activeServersCount\":0,\"activeSubscriptionsCount\":0}",
			         allowed ? "true" : "false");
			return resp_send_static_json(resp, 200, vj, is_head);
		}
		if (match_id_path(path_buf, "/v1/places/", "", &place_id) ||
		    match_id_path(path_buf, "/v2/places/", "", &place_id) ||
		    match_id_path(path_buf, "/v1/places/", "/settings", &place_id) ||
		    match_id_path(path_buf, "/develop/v1/places/", "", &place_id) ||
		    match_id_path(path_buf, "/develop/v2/places/", "", &place_id)) {
			return is_options ? resp_send_options(resp) : handle_place_v1_v2(st, place_id, req, resp, is_head);
		}
	}
	if (strcmp(path_buf, "/v1/assets/check-permissions") == 0 || strcmp(path_buf, "/v1/assets/check-actions") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"results\":[],\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/v1/assets/latest-versions") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/v1/asset-quotas") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"quotas\":[]}", is_head);
	}
	if (strcmp(path_buf, "/v1/GetPlaceSummary") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(
		    resp, 200,
		    "{\"placeId\":1818,\"name\":\"Crossroads\",\"builder\":\"Roblox\","
		    "\"builderId\":1,\"isPlayable\":true,\"universeId\":1818,\"universeRootPlaceId\":1818}",
		    is_head);
	}
	if (strcmp(path_buf, "/v1/MultiGetUniversesActiveSessionMembers") == 0 ||
	    strcmp(path_buf, "/teamcreate/v1/MultiGetUniversesActiveSessionMembers") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"universes\":[],\"data\":[]}", is_head);
	}
	if (strstr(path_buf, "/Counters/BatchIncrement") != NULL ||
	    strstr(path_buf, "/SequenceStatistics/BatchAddToSequencesV2") != NULL ||
	    strstr(path_buf, "/timespent/pbe") != NULL || strcmp(path_buf, "/studio/pbe") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (strcmp(path_buf, "/v1/users/authenticated") == 0) {
		return is_options ? resp_send_options(resp) : handle_users_authenticated(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/users/authenticated/age-bracket") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"ageBracket\":0}", is_head);
	}
	if (strcmp(path_buf, "/v1/users/authenticated/country-code") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"countryCode\":\"US\"}", is_head);
	}
	if (strcmp(path_buf, "/v1/users/authenticated/roles") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"roles\":[]}", is_head);
	}
	if (strcmp(path_buf, "/v1/users/authenticated/birthdate") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"birthMonth\":1,\"birthDay\":1,\"birthYear\":2000}",
		                                          is_head);
	}
	if (strcmp(path_buf, "/v1/users/authenticated/gender") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"gender\":1}", is_head);
	}
	if (strcmp(path_buf, "/v1/user/following-exists") == 0) {
		return is_options ? resp_send_options(resp) : handle_following_exists(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/user/currency") == 0) {
		if (is_options) return resp_send_options(resp);
		compat_user me;
		resolve_authenticated_user(st, req, &me);
		return handle_user_count_or_currency(st, me.id, 3, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/users/authenticated/app-launch-info") == 0) {
		if (is_options) return resp_send_options(resp);
		compat_user me;
		resolve_authenticated_user(st, req, &me);
		char aj[128];
		snprintf(aj, sizeof(aj), "{\"id\":%" PRId64 ",\"isStudioEnabled\":true,\"hasVerifiedBadge\":%s}", me.id,
		         me.has_verified_badge ? "true" : "false");
		return resp_send_static_json(resp, 200, aj, is_head);
	}
	if (strcmp(path_buf, "/users/account-info") == 0) {
		return is_options ? resp_send_options(resp) : handle_users_account_info(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/my/settings/json") == 0) {
		return is_options ? resp_send_options(resp) : handle_my_settings_json(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/user/groups/canmanage") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/user-settings/v1/user/studiodata") == 0 ||
	    strncmp(path_buf, "/user-settings/v1/user/studiodata/", 34) == 0 ||
	    strcmp(path_buf, "/studio-user-settings/v1/user/studiodata") == 0 ||
	    strncmp(path_buf, "/studio-user-settings/v1/user/studiodata/", 41) == 0 ||
	    strcmp(path_buf, "/v1/user/studiodata") == 0 || strncmp(path_buf, "/v1/user/studiodata/", 20) == 0 ||
	    strncmp(path_buf, "/user-data-store/", 17) == 0 || strncmp(path_buf, "/v1/user-data-store/", 20) == 0 ||
	    strncmp(path_buf, "/studio-data/", 13) == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (strcmp(path_buf, "/user-settings/plugin-permissions") == 0 ||
	    strncmp(path_buf, "/user-settings/plugin-permissions/", 34) == 0 ||
	    strcmp(path_buf, "/studio-user-settings/plugin-permissions") == 0 ||
	    strncmp(path_buf, "/studio-user-settings/plugin-permissions/", 41) == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "[]", is_head);
	}
	if (strcmp(path_buf, "/v1/users/search") == 0) {
		return is_options ? resp_send_options(resp) : handle_users_search(st, req, resp, is_head);
	}
	if (match_signed_id_path(path_buf, "/v1/users/", "", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_by_id(st, id, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/users/null/groups/roles") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_roblox_error(resp, 400, 3, "The user is invalid.", 0, 0, "Something went wrong",
		                                           is_head);
	}
	if (strcmp(path_buf, "/v1/users/null/currency") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 1,
		                                           0, NULL, is_head);
	}
	if (match_signed_id_path(path_buf, "/v1/users/", "/groups/roles", &id) ||
	    match_signed_id_path(path_buf, "/v2/users/", "/groups/roles", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_groups_roles(st, id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/places/", "/reserve-server", &id)) {
		return is_options ? resp_send_options(resp) : handle_reserve_server(st, id, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/friends", &id) ||
	    match_id_path(path_buf, "/v1/users/", "/friends/list", &id) ||
	    match_id_path(path_buf, "/v1/users/", "/friends/find", &id) ||
	    match_id_path(path_buf, "/v1/users/", "/friends/search", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_friends(st, id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/friends/online", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_friends(st, id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/status", &id)) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"status\":\"\"}", is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/username-history", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                        is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/friends/count", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_count_or_currency(st, id, 0, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/request-friendship", &id)) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"success\":true,\"isCaptchaRequired\":false}", is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/follow", &id)) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"success\":true,\"isCaptchaRequired\":false}", is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/unfollow", &id)) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/accept-friend-request", &id) ||
	    match_id_path(path_buf, "/v1/users/", "/decline-friend-request", &id) ||
	    match_id_path(path_buf, "/v1/users/", "/unfriend", &id)) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/friends/statuses", &id)) {
		if (is_options) return resp_send_options(resp);
		char csv[512] = {0};
		int64_t uids[COMPAT_MAX_BATCH_IDS];
		size_t n = 0;
		if (query_get_param(req->query, "userIds", csv, sizeof(csv)) && csv[0]) {
			n = parse_signed_id_csv(csv, uids, COMPAT_MAX_BATCH_IDS);
		}
		hw_buf fb;
		hw_buf_init(&fb);
		int rc = buf_puts(&fb, "{\"data\":[");
		for (size_t i = 0; rc == 0 && i < n; i++) {
			rc |= buf_printf(&fb, "%s{\"id\":%" PRId64 ",\"status\":\"NotFriends\"}", i > 0 ? "," : "", uids[i]);
		}
		rc |= buf_puts(&fb, "]}");
		if (rc == 0) rc = resp_send_json(resp, 200, &fb, is_head);
		hw_buf_free(&fb);
		return rc;
	}
	if (strcmp(path_buf, "/v1/my/friends/requests") == 0) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                             is_head);
	}
	if (strcmp(path_buf, "/v1/my/friends/requests/count") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"count\":0}", is_head);
	}
	if (strcmp(path_buf, "/v1/my/friends/count") == 0) {
		if (is_options) return resp_send_options(resp);
		compat_user me;
		resolve_authenticated_user(st, req, &me);
		return handle_user_count_or_currency(st, me.id, 0, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/followers/count", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_count_or_currency(st, id, 1, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/followers", &id) ||
	    match_id_path(path_buf, "/v1/users/", "/followings", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                        is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/followings/count", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_count_or_currency(st, id, 2, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/currency", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_count_or_currency(st, id, 3, resp, is_head);
	}

	// ---- Games & Omni ----
	if (strcmp(path_buf, "/v1/games") == 0) {
		return is_options ? resp_send_options(resp) : handle_games(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/games/votes") == 0) {
		return is_options ? resp_send_options(resp) : handle_games_votes(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/games/multiget-place-details") == 0) {
		return is_options ? resp_send_options(resp) : handle_multiget_place_details(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/games/multiget-playability-status") == 0) {
		return is_options ? resp_send_options(resp) : handle_games_playability_status(req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v2/games/", "/media", &id)) {
		return is_options ? resp_send_options(resp) : handle_games_media_v2(id, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/games/report-event") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/user-votes", &id)) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/votes/user", &id)) {
		return is_options
		           ? resp_send_options(resp)
		           : resp_send_static_json(resp, 200,
		                                   "{\"canVote\":true,\"userVote\":null,\"reasonForNotVoteable\":null}",
		                                   is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/favorites", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && strcasecmp(req->method, "POST") == 0) {
			return resp_send_static_json(resp, 200, "{}", is_head);
		}
		return resp_send_static_json(resp, 200, "{\"isFavorited\":false}", is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/favorites/count", &id)) {
		if (is_options) return resp_send_options(resp);
		compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
		if (!games) return -1;
		size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
		compat_game g;
		find_or_synth_game(games, gcount, id, &g);
		free(games);
		char fj[64];
		snprintf(fj, sizeof(fj), "{\"favoritesCount\":%" PRId64 "}", g.favorites);
		return resp_send_static_json(resp, 200, fj, is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/social-links/list", &id)) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/servers/Public", &id) ||
	    match_id_path(path_buf, "/v1/games/", "/servers/0", &id)) {
		return is_options ? resp_send_options(resp) : handle_game_servers_public(id, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/servers/VIP", &id) ||
	    match_id_path(path_buf, "/v1/games/", "/servers/PrivateServers", &id) ||
	    match_id_path(path_buf, "/v1/games/", "/servers/2", &id)) {
		return is_options ? resp_send_options(resp) : handle_game_servers_vip(st, id, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/servers/Friend", &id) ||
	    match_id_path(path_buf, "/v1/games/", "/servers/1", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                        is_head);
	}
	if (match_id_path(path_buf, "/v1/games/vip-servers/", "", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && strcasecmp(req->method, "POST") == 0) {
			return handle_vip_server_create(st, id, req, resp, is_head);
		}
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	if (match_id_path(path_buf, "/v1/vip-servers/", "/permissions", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0)) {
			return handle_vip_server_permissions(st, id, req, resp, is_head);
		}
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	if (match_id_path(path_buf, "/v1/vip-servers/", "/subscription", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0)) {
			return handle_vip_server_subscription(st, id, req, resp, is_head);
		}
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	if (match_id_path(path_buf, "/v1/vip-servers/", "", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && (strcasecmp(req->method, "PATCH") == 0 || strcasecmp(req->method, "POST") == 0)) {
			return handle_vip_server_patch(st, id, req, resp, is_head);
		}
		return handle_vip_server_get(st, id, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/vip-server/can-invite/", "", &id)) {
		return is_options ? resp_send_options(resp) : handle_vip_server_can_invite(id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/private-servers/enabled-in-universe/", "", &id)) {
		return is_options ? resp_send_options(resp) : handle_private_server_enabled(st, id, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/game-instances/shutdown") == 0) {
		if (is_options) return resp_send_options(resp);
		return handle_game_instance_shutdown(st, req, resp, is_head);
	}
	// ---- Giveaways & Rewards ----
	if (strcmp(path_buf, "/roblox/giveaways") == 0) {
		if (is_options) return resp_send_options(resp);
		if (req->method && strcasecmp(req->method, "POST") == 0) {
			return handle_giveaways_create(st, req, resp, is_head);
		}
		return handle_giveaways_list(st, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/roblox/giveaways/", "/enter", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && strcasecmp(req->method, "POST") == 0) {
			return handle_giveaways_enter(st, id, req, resp, is_head);
		}
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	if (match_id_path(path_buf, "/roblox/giveaways/", "/draw", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && strcasecmp(req->method, "POST") == 0) {
			return handle_giveaways_draw(st, id, req, resp, is_head);
		}
		return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
	}
	if (strcmp(path_buf, "/roblox/rewards/signup-bonus") == 0) {
		return is_options ? resp_send_options(resp) : handle_rewards_signup_bonus(resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/game-passes", &id) ||
	    match_id_path(path_buf, "/v1/universes/", "/game-passes", &id)) {
		return is_options ? resp_send_options(resp) : handle_game_passes(st, req, id, resp, is_head);
	}
	{
		long long gp_uid = 0, gp_pid = 0;
		char gp_type[16];
		int gp_n = 0;
		if (sscanf(path_buf, "/v1/users/%lld/items/%15[^/]/%lld/is-owned%n", &gp_uid, gp_type, &gp_pid, &gp_n) == 3 &&
		    path_buf[gp_n] == '\0') {
			if (strcasecmp(gp_type, "GamePass") == 0 || strcmp(gp_type, "1") == 0) {
				return is_options ? resp_send_options(resp)
				                  : handle_gamepass_is_owned(st, (int64_t)gp_uid, (int64_t)gp_pid, resp, is_head);
			}
			if (strcasecmp(gp_type, "Asset") == 0 || strcmp(gp_type, "0") == 0 || strcasecmp(gp_type, "Badge") == 0 ||
			    strcasecmp(gp_type, "Bundle") == 0) {
				hw_buf nb;
				hw_buf_init(&nb);
				int rc = (buf_puts(&nb, "false") == 0) ? resp_send_json(resp, 200, &nb, is_head) : -1;
				hw_buf_free(&nb);
				return is_options ? resp_send_options(resp) : rc;
			}
		}
		if (match_id_path(path_buf, "/v1/users/", "/badges/awarded-dates", &id)) {
			return is_options ? resp_send_options(resp)
			                  : handle_user_badge_awarded_dates(st, id, req, resp, is_head);
		}
		{
			long long b_uid = 0, b_bid = 0;
			int b_n = 0;
			if (sscanf(path_buf, "/v1/users/%lld/badges/%lld/awarded-date%n", &b_uid, &b_bid, &b_n) == 2 &&
			    path_buf[b_n] == '\0' && b_uid > 0 && b_bid > 0) {
				return is_options ? resp_send_options(resp)
				                  : handle_user_badge_awarded_date(st, (int64_t)b_uid, (int64_t)b_bid, resp, is_head);
			}
			if (sscanf(path_buf, "/v1/users/%lld/badges/%lld/award%n", &b_uid, &b_bid, &b_n) == 2 &&
			    path_buf[b_n] == '\0' && b_uid > 0 && b_bid > 0) {
				return is_options ? resp_send_options(resp)
				                  : handle_badge_award(st, (int64_t)b_uid, (int64_t)b_bid, req, resp, is_head);
			}
			long long g_gid = 0, g_rid = 0;
			int g_n = 0;
			if (sscanf(path_buf, "/v1/groups/%lld/roles/%lld/users%n", &g_gid, &g_rid, &g_n) == 2 &&
			    path_buf[g_n] == '\0' && g_gid > 0 && g_rid >= 0) {
				return is_options ? resp_send_options(resp)
				                  : resp_send_static_json(
				                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
				                        is_head);
			}
		}
		if (match_id_path(path_buf, "/v1/users/", "/badges", &id)) {
			return is_options ? resp_send_options(resp) : handle_user_badges_list(st, id, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/users/", "/can-view-inventory", &id)) {
			return is_options ? resp_send_options(resp)
			                  : resp_send_static_json(resp, 200, "{\"canView\":true}", is_head);
		}
		{
			long long inv_uid = 0, inv_type = 0;
			int inv_n = 0;
			if (sscanf(path_buf, "/v2/users/%lld/inventory/%lld%n", &inv_uid, &inv_type, &inv_n) == 2 &&
			    path_buf[inv_n] == '\0' && inv_uid > 0 && inv_type >= 0) {
				return is_options ? resp_send_options(resp)
				                  : resp_send_static_json(
				                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
				                        is_head);
			}
		}
		if (match_id_path(path_buf, "/v1/assets/", "/saved-versions", &id) ||
		    match_id_path(path_buf, "/develop/v1/assets/", "/saved-versions", &id) ||
		    match_id_path(path_buf, "/v2/assets/", "/versions", &id)) {
			if (is_options) return resp_send_options(resp);
			char vj[320];
			snprintf(vj, sizeof(vj),
			         "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[{\"assetId\":%" PRId64
			         ",\"assetVersionNumber\":1,\"creatorType\":\"User\",\"creatorTargetId\":1,"
			         "\"creatingUniverseId\":%" PRId64 ",\"isEqualToCurrentPublishedVersion\":true,"
			         "\"isPublished\":true,\"created\":\"2026-12-29T00:00:00Z\"}]}",
			         id, id);
			return resp_send_static_json(resp, 200, vj, is_head);
		}
		if (match_id_path(path_buf, "/v1/universes/", "/free-badges-quota", &id) ||
		    match_id_path(path_buf, "/badges/v1/universes/", "/free-badges-quota", &id)) {
			return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "5", is_head);
		}
		if (match_id_path(path_buf, "/v1/groups/", "/roles", &id) ||
		    match_id_path(path_buf, "/v1/groups/", "/rolesets", &id)) {
			return is_options ? resp_send_options(resp) : handle_group_roles_v1(st, id, resp, is_head);
		}
		if (match_id_path(path_buf, "/v1/groups/", "/membership", &id)) {
			if (is_options) return resp_send_options(resp);
			char mj[256];
			snprintf(mj, sizeof(mj),
			         "{\"groupId\":%" PRId64 ",\"isPrimary\":false,\"isPendingJoin\":false,"
			         "\"userRole\":{\"role\":{\"id\":0,\"name\":\"Guest\",\"rank\":0}},"
			         "\"permissions\":{\"groupPostsPermissions\":{\"viewWall\":true}}}",
			         id);
			return resp_send_static_json(resp, 200, mj, is_head);
		}
		long long gp_buy = 0;
		int gp_m = 0;
		if ((sscanf(path_buf, "/roblox/gamepasses/%lld/purchase%n", &gp_buy, &gp_m) == 1 && path_buf[gp_m] == '\0') ||
		    (sscanf(path_buf, "/v1/purchases/products/%lld%n", &gp_buy, &gp_m) == 1 && path_buf[gp_m] == '\0')) {
			if (is_options) return resp_send_options(resp);
			if (!req->method || strcasecmp(req->method, "POST") != 0) {
				return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
			}
			return handle_gamepass_purchase(st, req, (int64_t)gp_buy, resp, is_head);
		}
	}
	if (match_id_path(path_buf, "/v1/games/", "/badges", &id) ||
	    match_id_path(path_buf, "/v1/universes/", "/badges", &id)) {
		return is_options ? resp_send_options(resp) : handle_game_badges(id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/games/recommendations/game/", "", &id)) {
		return is_options ? resp_send_options(resp) : handle_game_recommendations(id, req, resp, is_head);
	}
	if (strncmp(path_buf, "/v1/games/recommendations/algorithm/", 36) == 0 && path_buf[36] != '\0') {
		return is_options ? resp_send_options(resp) : handle_game_recommendations(1818, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/games/", "/playability-status", &id)) {
		if (is_options) return resp_send_options(resp);
		char pj[128];
		snprintf(pj, sizeof(pj),
		         "{\"playabilityStatus\":\"Playable\",\"isPlayable\":true,\"universeId\":%" PRId64 "}", id);
		return resp_send_static_json(resp, 200, pj, is_head);
	}
	if (strcmp(path_buf, "/v1/omni-recommendations") == 0) {
		return is_options ? resp_send_options(resp) : handle_omni_recommendations(resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/universes/", "/places", &id) ||
	    match_id_path(path_buf, "/develop/v1/universes/", "/places", &id)) {
		if (is_options) return resp_send_options(resp);
		if (req->method && strcasecmp(req->method, "POST") == 0) {
			char pj[64];
			snprintf(pj, sizeof(pj), "{\"placeId\":%" PRId64 "}", id * 10 + 1);
			return resp_send_static_json(resp, 200, pj, is_head);
		}
		return handle_universe_places(id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/universes/", "", &id)) {
		return is_options ? resp_send_options(resp) : handle_universe_by_id(id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v2/users/", "/games", &id) || match_id_path(path_buf, "/v1/users/", "/games", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_games_v2(id, resp, is_head);
	}

	// ---- Avatar ----
	if (strcmp(path_buf, "/v1/avatar") == 0) {
		return is_options ? resp_send_options(resp) : handle_avatar_self(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/avatar-fetch") == 0 || strcmp(path_buf, "/v1/avatar-fetch/") == 0 ||
	    strcmp(path_buf, "/v1.1/avatar-fetch") == 0 || strcmp(path_buf, "/v1.1/avatar-fetch/") == 0) {
		return is_options ? resp_send_options(resp) : handle_avatar_fetch(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/avatar/avatar-rules") == 0) {
		return is_options ? resp_send_options(resp) : handle_avatar_rules(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/avatar/metadata") == 0) {
		return is_options
		           ? resp_send_options(resp)
		           : resp_send_static_json(
		                 resp, 200,
		                 "{\"enableDefaultClothingMessage\":false,\"isAvatarScaleEmbeddedInTab\":true,"
		                 "\"isBodyTypeScaleOutOfTab\":true,\"scaleHeightIncrement\":0.05,\"scaleWidthIncrement\":0.05,"
		                 "\"scaleHeadIncrement\":0.05,\"universeAvatarCollisionType\":\"OuterBox\","
		                 "\"universeAvatarBodyType\":\"Standard\",\"backgroundRefreshEnabled\":false,"
		                 "\"isItemTagsFeatureEnabled\":true,\"catalogShopLinkEnabled\":true}",
		                 is_head);
	}
	if (strcmp(path_buf, "/v1/avatar/set-player-avatar-type") == 0 ||
	    strcmp(path_buf, "/v1/avatar/set-wearing-assets") == 0 ||
	    strcmp(path_buf, "/v1/avatar/set-body-colors") == 0 || strcmp(path_buf, "/v1/avatar/set-scales") == 0) {
		if (is_options) return resp_send_options(resp);
		if (!req->method || strcasecmp(req->method, "POST") != 0) {
			return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
		}
		return resp_send_static_json(resp, 200, "{\"success\":true}", is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/outfits", &id) ||
	    match_id_path(path_buf, "/v2/users/", "/outfits", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"filteredCount\":0,\"data\":[],\"total\":0}",
		                                          is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/emotes", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_emotes(st, id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/bundles", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                        is_head);
	}
	if (strcmp(path_buf, "/v1/emotes/set-all-emotes") == 0) {
		if (is_options) return resp_send_options(resp);
		if (!req->method || strcasecmp(req->method, "POST") != 0) {
			return resp_send_roblox_error(resp, 405, 0, "Method not allowed.", 0, 0, NULL, is_head);
		}
		return handle_emotes_set_all(st, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/avatar", &id) ||
	    match_id_path(path_buf, "/v2/avatar/users/", "/avatar", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_avatar(st, id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/avatar/assets/", "/metadata", &id)) {
		if (is_options) return resp_send_options(resp);
		char am[160];
		snprintf(am, sizeof(am),
		         "{\"assetId\":%" PRId64 ",\"isInMarketplace\":true,\"isEligibleForAvatarShop\":true,"
		         "\"supportsLayeredClothing\":false}",
		         id);
		return resp_send_static_json(resp, 200, am, is_head);
	}
	if (strcmp(path_buf, "/v1/bundles/details") == 0) {
		if (is_options) return resp_send_options(resp);
		char csv[512] = "";
		int64_t ids[COMPAT_MAX_BATCH_IDS];
		size_t n = 0;
		if (req->query && query_get_param(req->query, "bundleIds", csv, sizeof(csv)) && csv[0]) {
			n = parse_id_csv(csv, ids, COMPAT_MAX_BATCH_IDS);
		}
		hw_buf b;
		hw_buf_init(&b);
		int rc = hw_buf_append_u8(&b, '[');
		for (size_t i = 0; rc == 0 && i < n; i++) {
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				rc = -1;
				break;
			}
			rc = buf_printf(&b,
			                "{\"id\":%" PRId64 ",\"name\":\"Classic Bundle\","
			                "\"description\":\"Bundle served by holyWisp.\","
			                "\"bundleType\":\"BodyParts\",\"items\":[],"
			                "\"creator\":{\"id\":1,\"name\":\"Roblox\",\"type\":\"User\",\"hasVerifiedBadge\":true},"
			                "\"product\":{\"id\":%" PRId64 ",\"isForSale\":false,\"priceInRobux\":null}}",
			                ids[i], ids[i]);
		}
		if (rc == 0 && hw_buf_append_u8(&b, ']') == 0)
			rc = resp_send_json(resp, 200, &b, is_head);
		else
			rc = -1;
		hw_buf_free(&b);
		return rc;
	}
	if (match_id_path(path_buf, "/v1/bundles/", "/recommendations", &id)) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
	}
	if (match_id_path(path_buf, "/v1/assets/", "/bundles", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                        is_head);
	}
	if (match_id_path(path_buf, "/v1/bundles/", "/details", &id)) {
		if (is_options) return resp_send_options(resp);
		char bd[256];
		snprintf(bd, sizeof(bd),
		         "{\"id\":%" PRId64 ",\"name\":\"Classic Bundle\",\"description\":\"Bundle served by holyWisp.\","
		         "\"bundleType\":\"BodyParts\",\"items\":[],\"creator\":{\"id\":1,\"name\":\"Roblox\","
		         "\"type\":\"User\",\"hasVerifiedBadge\":true},\"product\":{\"id\":%" PRId64
		         ",\"isForSale\":false,\"priceInRobux\":null}}",
		         id, id);
		return resp_send_static_json(resp, 200, bd, is_head);
	}
	if (match_id_path(path_buf, "/v1/users/", "/currently-wearing", &id)) {
		return is_options ? resp_send_options(resp) : handle_user_currently_wearing(st, id, resp, is_head);
	}

	// ---- Catalog, Economy & Groups ----
	if (strcmp(path_buf, "/v1/catalog/metadata") == 0) {
		return is_options ? resp_send_options(resp) : handle_catalog_metadata(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/categories") == 0 || strcmp(path_buf, "/v1/catalog/categories") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200,
		                        "{\"Featured\":0,\"All\":1,\"Collectibles\":2,\"Clothing\":3,\"BodyParts\":4,"
		                        "\"Gear\":5,\"Accessories\":11,\"AvatarAnimations\":12,\"CommunityCreations\":13}",
		                        is_head);
	}
	if (strcmp(path_buf, "/v1/subcategories") == 0 || strcmp(path_buf, "/v1/catalog/subcategories") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200,
		                        "{\"Featured\":0,\"All\":1,\"Collectibles\":2,\"Clothing\":3,\"BodyParts\":4,"
		                        "\"Gear\":5,\"Models\":6,\"Plugins\":7,\"Decals\":8,\"Hats\":9,\"Faces\":10,"
		                        "\"Packages\":11,\"Shirts\":12,\"TShirts\":13,\"Pants\":14,\"Heads\":15,"
		                        "\"Audio\":16,\"HairAccessories\":20,\"FaceAccessories\":21,\"NeckAccessories\":22,"
		                        "\"ShoulderAccessories\":23,\"FrontAccessories\":24,\"BackAccessories\":25,"
		                        "\"WaistAccessories\":26,\"EmoteAnimations\":39,\"Meshes\":40}",
		                        is_head);
	}
	if (strcmp(path_buf, "/v1/catalog/items/details") == 0) {
		return is_options ? resp_send_options(resp) : handle_catalog_items_details(req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/catalog/items/", "/details", &id)) {
		return is_options ? resp_send_options(resp) : handle_economy_asset_details_v2(st, id, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/search/items") == 0) {
		return is_options ? resp_send_options(resp) : handle_search_items(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/search/navigation-menu-items") == 0) {
		return is_options ? resp_send_options(resp) : handle_catalog_nav_menu(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/topic/get-topics") == 0) {
		return is_options ? resp_send_options(resp) : handle_catalog_topics(resp, is_head);
	}
	if (strcmp(path_buf, "/v2/search/items/details") == 0) {
		return is_options ? resp_send_options(resp) : handle_catalog_search_v2(req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v2/assets/", "/details", &id)) {
		return is_options ? resp_send_options(resp) : handle_economy_asset_details_v2(st, id, resp, is_head);
	}
	if (strcmp(path_buf, "/marketplace/productinfo") == 0 || strcmp(path_buf, "/marketplace/productinfo/") == 0) {
		if (is_options) return resp_send_options(resp);
		int64_t aid = 0;
		char qbuf[32] = "";
		if (query_get_param(req->query, "assetId", qbuf, sizeof(qbuf)) ||
		    query_get_param(req->query, "assetid", qbuf, sizeof(qbuf))) {
			aid = strtoll(qbuf, NULL, 10);
		}
		if (aid <= 0) {
			return resp_send_roblox_error(resp, 400, 1, "Invalid assetId.", 0, 0, NULL, is_head);
		}
		return handle_economy_asset_details_v2(st, aid, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/assets/", "/resellers", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 1,
		                                           0, NULL, is_head);
	}
	if (strcmp(path_buf, "/marketplace/productdetails") == 0 || strcmp(path_buf, "/marketplace/productdetails/") == 0) {
		if (is_options) return resp_send_options(resp);
		int64_t pid = 0;
		char qbuf[32] = "";
		if (query_get_param(req->query, "productId", qbuf, sizeof(qbuf)) ||
		    query_get_param(req->query, "productid", qbuf, sizeof(qbuf)) ||
		    query_get_param(req->query, "assetId", qbuf, sizeof(qbuf))) {
			pid = strtoll(qbuf, NULL, 10);
		}
		if (pid <= 0) {
			return resp_send_roblox_error(resp, 400, 1, "Invalid productId.", 0, 0, NULL, is_head);
		}
		return handle_economy_asset_details_v2(st, pid, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/groups") == 0 || strcmp(path_buf, "/v2/groups/") == 0) {
		return is_options ? resp_send_options(resp) : handle_groups_v2_batch(st, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v2/groups/", "/users", &id) ||
	    match_id_path(path_buf, "/v1/groups/", "/users", &id)) {
		return is_options ? resp_send_options(resp) : handle_group_users_v2(st, id, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/groups/", "/wall/posts", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                        is_head);
	}
	if (match_id_path(path_buf, "/v2/groups/", "/games", &id) ||
	    match_id_path(path_buf, "/v1/groups/", "/games", &id)) {
		if (is_options) return resp_send_options(resp);
		return resp_send_static_json(resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                             is_head);
	}
	if (strcmp(path_buf, "/v1/groups/metadata") == 0) {
		return is_options ? resp_send_options(resp) : handle_groups_metadata(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/groups/search/metadata") == 0) {
		return is_options ? resp_send_options(resp) : handle_groups_search_metadata(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/groups/search") == 0) {
		return is_options ? resp_send_options(resp) : handle_groups_search(st, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/groups/", "", &id)) {
		return is_options ? resp_send_options(resp) : handle_group_by_id(st, id, resp, is_head);
	}

	// ---- Presence, Thumbnails, Badges, Events, Trades, Chat, Notifications, Auth ----
	if (strcmp(path_buf, "/v1/presence/users") == 0) {
		return is_options ? resp_send_options(resp) : handle_presence_users(st, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/presence/user/", "", &id)) {
		if (is_options) return resp_send_options(resp);
		char pbody[64];
		snprintf(pbody, sizeof(pbody), "{\"userIds\":[%" PRId64 "]}", id);
		hw_app_http_req preq = *req;
		preq.body = (const uint8_t *)pbody;
		preq.body_len = strlen(pbody);
		return handle_presence_users(st, &preq, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/presence/last-online") == 0) {
		return is_options ? resp_send_options(resp) : handle_presence_last_online(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/presence/register-app-presence") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (strcmp(path_buf, "/v1/play-with-user") == 0 || strcmp(path_buf, "/v2/play-with-user") == 0) {
		return is_options ? resp_send_options(resp) : handle_play_with_user(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/join-private-game") == 0 || strcmp(path_buf, "/v2/join-private-game") == 0) {
		return is_options ? resp_send_options(resp)
		                  : handle_join_private_or_reserved_game(st, req, resp, is_head, 0);
	}
	if (strcmp(path_buf, "/v1/join-reserved-game") == 0 || strcmp(path_buf, "/v2/join-reserved-game") == 0) {
		return is_options ? resp_send_options(resp)
		                  : handle_join_private_or_reserved_game(st, req, resp, is_head, 1);
	}
	if (strcmp(path_buf, "/v1/users/avatar-headshot") == 0 || strcmp(path_buf, "/v1/users/avatar-bust") == 0 ||
	    strcmp(path_buf, "/v1/users/avatar") == 0) {
		return is_options ? resp_send_options(resp) : handle_thumbnails_user_avatars(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/users/avatar-3d") == 0) {
		return is_options ? resp_send_options(resp) : handle_thumbnail_3d(req, 1, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/assets-thumbnail-3d") == 0) {
		return is_options ? resp_send_options(resp) : handle_thumbnail_3d(req, 0, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/thumbnails/batch") == 0 || strcmp(path_buf, "/v1/batch") == 0) {
		return is_options ? resp_send_options(resp) : handle_thumbnails_batch(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/thumbnails/metadata") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"logRatio\":0.0}", is_head);
	}
	if (strcmp(path_buf, "/v1/games/multiget/thumbnails") == 0) {
		return is_options ? resp_send_options(resp) : handle_thumbnails_games_multiget(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/places/gameicons") == 0 || strcmp(path_buf, "/v1/games/icons") == 0 ||
	    strcmp(path_buf, "/v1/assets") == 0) {
		return is_options ? resp_send_options(resp) : handle_thumbnails_place_gameicons(req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/badges/icons") == 0) {
		return is_options ? resp_send_options(resp)
		                  : handle_thumbnails_icon_ids(req, "badgeIds", "BadgeIcon", resp, is_head);
	}
	if (strcmp(path_buf, "/v1/game-passes") == 0) {
		return is_options ? resp_send_options(resp)
		                  : handle_thumbnails_icon_ids(req, "gamePassIds", "GamePass", resp, is_head);
	}
	if (strcmp(path_buf, "/v1/bundles/thumbnails") == 0) {
		return is_options ? resp_send_options(resp)
		                  : handle_thumbnails_icon_ids(req, "bundleIds", "BundleThumbnail", resp, is_head);
	}
	if (strcmp(path_buf, "/v1/developer-products/icons") == 0) {
		return is_options ? resp_send_options(resp)
		                  : handle_thumbnails_icon_ids(req, "developerProductIds", "DeveloperProduct", resp, is_head);
	}
	if (strcmp(path_buf, "/asset-thumbnail/image") == 0) {
		if (is_options) return resp_send_options(resp);
		compat_game *games = calloc(COMPAT_MAX_GAMES, sizeof(*games));
		if (!games) return -1;
		size_t gcount = load_games_snapshot(games, COMPAT_MAX_GAMES);
		char aid_s[32] = {0};
		int64_t aid = 0;
		if (query_get_param(req->query, "assetId", aid_s, sizeof(aid_s)) && aid_s[0]) {
			aid = strtoll(aid_s, NULL, 10);
		}
		compat_game g;
		find_or_synth_game(games, gcount, aid, &g);
		char abs_icon[512];
		compat_abs_thumb_url(req, g.icon_url, abs_icon, sizeof(abs_icon));
		free(games);
		resp->status = 302;
		char loc[600];
		snprintf(loc, sizeof(loc), "Location: %s", abs_icon);
		add_extra_header(resp, loc);
		return 1;
	}
	if (strcmp(path_buf, "/v1/badges/metadata") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200,
		                        "{\"badgeCreationPrice\":0,\"maxBadgeNameLength\":50,"
		                        "\"maxBadgeDescriptionLength\":1000}",
		                        is_head);
	}
	if (match_id_path(path_buf, "/v1/badges/", "/award", &id)) {
		return is_options ? resp_send_options(resp) : handle_badge_award(st, 0, id, req, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/badges/", "", &id) || match_id_path(path_buf, "/v1/badges/", "/info", &id)) {
		return is_options ? resp_send_options(resp) : handle_badge_by_id(st, id, resp, is_head);
	}
	if (match_id_path(path_buf, "/v1/virtual-events/universes/", "", &id)) {
		return is_options ? resp_send_options(resp) : handle_virtual_events(id, resp, is_head);
	}
	if (match_id_path(path_buf, "/virtual-events/v1/universes/", "/virtual-events", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200,
		                                          "{\"data\":[],\"nextPageCursor\":\"\",\"previousPageCursor\":\"\"}",
		                                          is_head);
	}
	if (strcmp(path_buf, "/v1/trades") == 0 || strncmp(path_buf, "/v1/trades/", 11) == 0) {
		return is_options ? resp_send_options(resp) : handle_trades(resp, is_head);
	}
	if (strcmp(path_buf, "/preset-chat/v1/preset-chat-options") == 0 ||
	    strcmp(path_buf, "/v1/preset-chat-options") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"presetChatOptions\":[]}", is_head);
	}
	if (strcmp(path_buf, "/v1/chat/conversations") == 0) {
		return is_options ? resp_send_options(resp) : handle_chat_conversations(resp, is_head);
	}
	if (strcmp(path_buf, "/v2/chat-settings") == 0) {
		return is_options ? resp_send_options(resp) : handle_chat_v2_settings(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/get-user-conversations") == 0) {
		return is_options ? resp_send_options(resp) : handle_chat_v2_user_conversations(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/get-messages") == 0) {
		return is_options ? resp_send_options(resp) : handle_chat_v2_get_messages(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/send-message") == 0) {
		return is_options ? resp_send_options(resp) : handle_chat_v2_send_message(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/get-unread-conversation-count") == 0) {
		return is_options ? resp_send_options(resp) : handle_chat_v2_unread_count(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/mark-as-read") == 0) {
		return is_options ? resp_send_options(resp) : handle_chat_v2_mark_read(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/notifications/unread-count") == 0 ||
	    strcmp(path_buf, "/v2/stream-notifications/unread-count") == 0) {
		return is_options ? resp_send_options(resp) : handle_notifications_unread_count(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/notifications/negotiate") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200,
		                                          "{\"Url\":\"/notifications\","
		                                          "\"ConnectionToken\":\"vibeos-token\","
		                                          "\"ConnectionId\":\"00000000-0000-4000-8000-000000000001\","
		                                          "\"KeepAliveTimeout\":20.0,"
		                                          "\"DisconnectTimeout\":30.0,"
		                                          "\"ConnectionTimeout\":110.0,"
		                                          "\"TryWebSockets\":false,"
		                                          "\"ProtocolVersion\":\"1.4\","
		                                          "\"TransportConnectTimeout\":5.0,"
		                                          "\"LongPollDelay\":0.0}",
		                                          is_head);
	}
	if (strcmp(path_buf, "/v1/locales") == 0) {
		return is_options ? resp_send_options(resp) : handle_locales(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/locales/user-localization-locus-supported-locales") == 0) {
		return is_options ? resp_send_options(resp) : handle_locales_user_locus(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/traces") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"partialSuccess\":{}}", is_head);
	}
	if (strcmp(path_buf, "/v1/account/pin") == 0 || strcmp(path_buf, "/v2/passwords/current-status") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 1,
		                                           0, NULL, is_head);
	}
	if (strcmp(path_buf, "/v1/passkey/StartAuthentication") == 0) {
		return is_options
		           ? resp_send_options(resp)
		           : resp_send_static_json(
		                 resp, 200, "{\"authenticationOptions\":\"{}\",\"sessionId\":\"hw-passkey-session\"}", is_head);
	}
	if (strncmp(path_buf, "/v2/client-version/", 19) == 0 && path_buf[19] != '\0') {
		const char *cv = path_buf + 19;
		if (strcmp(cv, "WindowsPlayer") == 0 || strncmp(cv, "WindowsPlayer/channel/", 22) == 0 ||
		    strcmp(cv, "WindowsStudio64") == 0 || strncmp(cv, "WindowsStudio64/channel/", 24) == 0 ||
		    strcmp(cv, "WindowsStudio") == 0 || strncmp(cv, "WindowsStudio/channel/", 22) == 0 ||
		    strcmp(cv, "MacStudio") == 0 || strncmp(cv, "MacStudio/channel/", 18) == 0 ||
		    strcmp(cv, "MacPlayer") == 0 || strncmp(cv, "MacPlayer/channel/", 18) == 0) {
			return is_options ? resp_send_options(resp) : handle_client_version_windows(resp, is_head);
		}
	}
	if (strncmp(path_buf, "/v2/settings/application/", 25) == 0 && path_buf[25] != '\0') {
		return is_options ? resp_send_options(resp) : handle_client_settings_app(path_buf + 25, resp, is_head);
	}
	if (strncmp(path_buf, "/v2/settings-compressed/application/", 36) == 0 && path_buf[36] != '\0') {
		return is_options ? resp_send_options(resp) : handle_client_settings_app(path_buf + 36, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/client-settings.json") == 0 || strcmp(path_buf, "/v2/client-version.json") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_roblox_error(resp, 404, 0, "NotFound", 0, 0, NULL, is_head);
	}
	if (strcmp(path_buf, "/v2/login") == 0) {
		return is_options ? resp_send_options(resp) : handle_auth_login(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/signup") == 0) {
		return is_options ? resp_send_options(resp) : handle_auth_signup(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/v2/logout") == 0) {
		return is_options ? resp_send_options(resp) : handle_auth_logout(st, resp, is_head);
	}

	// ---- apis.roblox.com microservice parity routes ----
	if (strcmp(path_buf, "/explore-api/v1/get-sort-ids") == 0) {
		return is_options ? resp_send_options(resp) : handle_explore_sort_ids(resp, is_head);
	}
	if (strcmp(path_buf, "/explore-api/v1/get-sorts") == 0) {
		return is_options ? resp_send_options(resp) : handle_explore_sorts(resp, is_head);
	}
	if (strcmp(path_buf, "/search-api/omni-search") == 0) {
		return is_options ? resp_send_options(resp) : handle_omni_search(req, resp, is_head);
	}
	if (strcmp(path_buf, "/experience-guidelines-api/experience-guidelines/get-age-recommendation") == 0 ||
	    strcmp(path_buf, "/experience-guidelines-service/v1beta1/age-recommendation") == 0) {
		return is_options ? resp_send_options(resp) : handle_experience_guidelines(resp, is_head);
	}
	if (strncmp(path_buf, "/guac-v2/v1/bundles/", 20) == 0 && path_buf[20] != '\0') {
		return is_options ? resp_send_options(resp) : handle_guac_bundle(path_buf + 20, req, resp, is_head);
	}
	if (strncmp(path_buf, "/apis/guac-v2/v1/bundles/", 25) == 0 && path_buf[25] != '\0') {
		return is_options ? resp_send_options(resp) : handle_guac_bundle(path_buf + 25, req, resp, is_head);
	}
	if (strcmp(path_buf, "/auth-token-service/v1/login/metadata") == 0) {
		static const char JSON[] = "{\"IsCodeValidationDisplayed\":false,\"IsLoginCodeButtonDisplayed\":false,"
		                           "\"ShouldEnableCrossDeviceLoginConfirmerExperiments\":false,"
		                           "\"ShouldEnableCrossDeviceLoginInitiatorExperiments\":false}";
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, JSON, is_head);
	}
	if (strcmp(path_buf, "/otp-service/v1/metadata") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"IsOtpEnabled\":true,\"OtpCodeLength\":6}", is_head);
	}
	if (match_id_path(path_buf, "/asset-text-filter-settings/public/universe/", "", &id)) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"Profanity\":false}", is_head);
	}
	if (strcmp(path_buf, "/universal-app-configuration/v1/behaviors/player-policy/content") == 0 ||
	    strcmp(path_buf, "/apis/universal-app-configuration/v1/behaviors/player-policy/content") == 0 ||
	    strcmp(path_buf, "/universal-app-configuration/v1/behaviors/in-experience/content") == 0 ||
	    strcmp(path_buf, "/apis/universal-app-configuration/v1/behaviors/in-experience/content") == 0 ||
	    strcmp(path_buf, "/universal-app-configuration/v1/behaviors/core-scripts/content") == 0 ||
	    strcmp(path_buf, "/apis/universal-app-configuration/v1/behaviors/core-scripts/content") == 0 ||
	    strcmp(path_buf, "/universal-app-configuration/v1/behaviors/app-policy/content") == 0 ||
	    strcmp(path_buf, "/apis/universal-app-configuration/v1/behaviors/app-policy/content") == 0 ||
	    strncmp(path_buf, "/player-policy/", 15) == 0 || strcmp(path_buf, "/player-policy") == 0 ||
	    strncmp(path_buf, "/apis/player-policy/", 20) == 0 || strcmp(path_buf, "/apis/player-policy") == 0 ||
	    strncmp(path_buf, "/policy-api/", 12) == 0 || strcmp(path_buf, "/policy-api") == 0 ||
	    strncmp(path_buf, "/apis/policy-api/", 17) == 0 || strcmp(path_buf, "/apis/policy-api") == 0 ||
	    strcmp(path_buf, "/v1/get-policy-details") == 0 || strcmp(path_buf, "/apis/v1/get-policy-details") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, COMPAT_POLICY_SAFE_JSON, is_head);
	}
	if (strcmp(path_buf, "/universal-app-configuration/v1/behaviors/account-settings-ui/content") == 0 ||
	    strcmp(path_buf, "/apis/universal-app-configuration/v1/behaviors/account-settings-ui/content") == 0) {
		static const char JSON[] = "{\"accountCountryPickerEnabled\":true,\"accountInfoReactUIEnabled\":true,"
		                           "\"appPermissionsReactUIEnabled\":true,\"appThemesAccess\":\"All\","
		                           "\"billingSettingsReactUiEnabled\":true,\"canSeeChatTerminology\":true,"
		                           "\"deleteMyAccountEnabled\":false,\"disableAndroidAccountInfoReturnpage\":false,"
		                           "\"disableAndroidDeeplink\":false,\"disableAndroidReturnpage\":false}";
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, JSON, is_head);
	}
	if (strncmp(path_buf, "/universal-app-configuration/v1/behaviors/", 42) == 0 ||
	    strncmp(path_buf, "/apis/universal-app-configuration/v1/behaviors/", 47) == 0 ||
	    strncmp(path_buf, "/player-policy/", 15) == 0 || strcmp(path_buf, "/player-policy") == 0 ||
	    strncmp(path_buf, "/apis/player-policy/", 20) == 0 || strcmp(path_buf, "/apis/player-policy") == 0 ||
	    strncmp(path_buf, "/policy-api/", 12) == 0 || strcmp(path_buf, "/policy-api") == 0 ||
	    strncmp(path_buf, "/apis/policy-api/", 17) == 0 || strcmp(path_buf, "/apis/policy-api") == 0 ||
	    strcmp(path_buf, "/v1/get-policy-details") == 0 || strcmp(path_buf, "/apis/v1/get-policy-details") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, COMPAT_POLICY_SAFE_JSON, is_head);
	}
	if (strncmp(path_buf, "/product-experimentation-platform/v1/projects/", 46) == 0) {
		const char *rest = path_buf + 46;
		const char *slash = strchr(rest, '/');
		if (slash && parse_i64_slice(rest, (size_t)(slash - rest), &id) == 0 && id > 0) {
			if (strcmp(slash, "/values") == 0) {
				return is_options ? resp_send_options(resp) : handle_pep_values(id, req, resp, is_head);
			}
			if (strncmp(slash, "/layers/", 8) == 0) {
				const char *lname = slash + 8;
				const char *vtail = strstr(lname, "/values");
				if (vtail && strcmp(vtail, "/values") == 0 && vtail > lname && (size_t)(vtail - lname) < 128) {
					char layer_buf[128];
					size_t llen = (size_t)(vtail - lname);
					memcpy(layer_buf, lname, llen);
					layer_buf[llen] = '\0';
					return is_options ? resp_send_options(resp) : handle_pep_layer(layer_buf, resp, is_head);
				}
			}
		}
	}
	if (strcmp(path_buf, "/oauth/.well-known/openid-configuration") == 0 ||
	    strcmp(path_buf, "/apis/oauth/.well-known/openid-configuration") == 0) {
		return is_options ? resp_send_options(resp) : handle_oidc_config(req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/userinfo") == 0 || strcmp(path_buf, "/apis/oauth/v1/userinfo") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_userinfo(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/authorize") == 0 || strcmp(path_buf, "/apis/oauth/v1/authorize") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_authorize(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/authorizations") == 0 || strcmp(path_buf, "/apis/oauth/v1/authorizations") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_authorizations(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/token") == 0 || strcmp(path_buf, "/apis/oauth/v1/token") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_token(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/token/introspect") == 0 ||
	    strcmp(path_buf, "/apis/oauth/v1/token/introspect") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_introspect(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/token/resources") == 0 || strcmp(path_buf, "/apis/oauth/v1/token/resources") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_resources(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/token/revoke") == 0 || strcmp(path_buf, "/apis/oauth/v1/token/revoke") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_revoke(st, req, resp, is_head);
	}
	if (strcmp(path_buf, "/oauth/v1/certs") == 0 || strcmp(path_buf, "/apis/oauth/v1/certs") == 0) {
		return is_options ? resp_send_options(resp) : handle_oauth_certs(st, resp, is_head);
	}
	if (strcmp(path_buf, "/studio-login/v1/login") == 0) {
		return is_options ? resp_send_options(resp) : handle_studio_login(st, req, resp, is_head);
	}
	if (strncmp(path_buf, "/barista-feature-flags/v1/", 26) == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 1,
		                                           0, NULL, is_head);
	}
	if (strcmp(path_buf, "/account-security-service/v1/metrics/record") == 0 ||
	    strcmp(path_buf, "/experience-signals-ingest/public/v1/events/optimized") == 0 ||
	    strcmp(path_buf, "/experience-signals-ingest/public/v1/events/single") == 0 ||
	    strcmp(path_buf, "/rotating-client-service/v1/defer/raven") == 0 ||
	    strcmp(path_buf, "/rm3-evidence-filter/v1/upload-screenshot") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{}", is_head);
	}
	if (strcmp(path_buf, "/access-management/v1/feature-access") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"featureAccessList\":[]}", is_head);
	}
	if (strcmp(path_buf, "/modals-api/v1/prompts") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"prompts\":[]}", is_head);
	}
	if (strncmp(path_buf, "/v1/user-localization-settings/", 31) == 0) {
		return is_options
		           ? resp_send_options(resp)
		           : resp_send_static_json(resp, 200, "{\"isUserChoice\":false,\"localeCode\":\"en_us\"}", is_head);
	}
	if (strncmp(path_buf, "/v1/supported-languages/", 24) == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(
		                        resp, 200,
		                        "{\"data\":[{\"locale\":{\"id\":1,\"locale\":\"en_us\",\"name\":\"English(US)\","
		                        "\"nativeName\":\"English\"},\"isEnabledForFullExperience\":true}]}",
		                        is_head);
	}
	if (strcmp(path_buf, "/beacon-api/v1/measurements") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"message\":\"ok\"}", is_head);
	}
	if (strcmp(path_buf, "/music-discovery/v1/experience-songs") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/rotating-client-service/v1/register") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200, "{\"robloxApiKeyBase64\":\"\",\"robloxSignature\":\"\"}",
		                                          is_head);
	}
	if (strcmp(path_buf, "/recipe") == 0) {
		return is_options ? resp_send_options(resp) : handle_lms_recipe(resp, is_head);
	}

	// ---- Roblox Ad APIs (UGC ads with automatic Rev.IQ + STomp fallback) ----------------------
	if (strcmp(path_buf, "/_pb") == 0) {
		return resp_send_options(resp);
	}
	if (strcmp(path_buf, "/ads.txt") == 0) {
		return is_options ? resp_send_options(resp) : handle_ads_txt_redirect(resp, is_head);
	}
	if (strcmp(path_buf, "/v1/ads/configuration") == 0 || strcmp(path_buf, "/v1/ad-configuration") == 0 ||
	    strcmp(path_buf, "/adconfiguration/v2/sponsored-games") == 0) {
		return is_options ? resp_send_options(resp) : handle_ads_configuration(st, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/ads/metadata") == 0) {
		return is_options ? resp_send_options(resp)
		                  : resp_send_static_json(resp, 200,
		                                          "{\"isAdsEnabled\":true,\"fallbackProvider\":\"reviq-stomp\","
		                                          "\"fallbackHost\":\"" COMPAT_REVIQ_HOST "\","
		                                          "\"supportedTypes\":[1,2,3]}",
		                                          is_head);
	}
	if (strcmp(path_buf, "/v1/ads/eligible-sponsored-games") == 0 || strcmp(path_buf, "/v1/ad-inventory/v1/ads") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"data\":[]}", is_head);
	}
	if (strcmp(path_buf, "/v1/ads/serve") == 0) {
		if (is_options) return resp_send_options(resp);
		char slot_s[32];
		slot_s[0] = '\0';
		if (!query_get_param(req->query, "slot", slot_s, sizeof(slot_s))) {
			query_get_param(req->query, "type", slot_s, sizeof(slot_s));
		}
		int stype = parse_ad_slot_type_str(slot_s);
		if (stype == 0) stype = 1;
		return handle_ads_serve_json(st, stype, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/ads/user-ads") == 0 || strcmp(path_buf, "/roblox/ads/user-ads") == 0) {
		if (is_options) return resp_send_options(resp);
		if (strcmp(req->method, "POST") == 0) return handle_ads_create_user(st, req, resp, is_head);
		return handle_ads_list_user(st, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/ads/impression") == 0) {
		return is_options ? resp_send_options(resp) : handle_ads_event(st, req, 0, resp, is_head);
	}
	if (strcmp(path_buf, "/v1/ads/click") == 0) {
		return is_options ? resp_send_options(resp) : handle_ads_event(st, req, 1, resp, is_head);
	}
	if (strcmp(path_buf, "/user-sponsorship/1") == 0) {
		return is_options ? resp_send_options(resp) : handle_user_sponsorship(st, req, 1, resp, is_head);
	}
	if (strcmp(path_buf, "/user-sponsorship/2") == 0) {
		return is_options ? resp_send_options(resp) : handle_user_sponsorship(st, req, 2, resp, is_head);
	}
	if (strcmp(path_buf, "/user-sponsorship/3") == 0) {
		return is_options ? resp_send_options(resp) : handle_user_sponsorship(st, req, 3, resp, is_head);
	}
	if (strcmp(path_buf, "/player-hydration-service/v1/players/signed") == 0) {
		return is_options ? resp_send_options(resp) : resp_send_static_json(resp, 200, "{\"players\":[]}", is_head);
	}
	if (strcmp(path_buf, "/client/pbe") == 0) {
		if (is_options) return resp_send_options(resp);
		resp->status = 204;
		resp->content_type[0] = '\0';
		add_compat_headers(resp);
		return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	}

	return 0;
}

// ---- Roblox Ad APIs (UGC ads with automatic Rev.IQ + STomp DirectLoader fallback) -------------

static int ad_slot_spec(int slot_type, const char **out_name, const char **out_reviq_slot, int *out_w, int *out_h) {
	switch (slot_type) {
	case 1:
		if (out_name) *out_name = "leaderboard";
		if (out_reviq_slot) *out_reviq_slot = "leaderboard-1";
		if (out_w) *out_w = 728;
		if (out_h) *out_h = 90;
		return 1;
	case 2:
		if (out_name) *out_name = "skyscraper";
		if (out_reviq_slot) *out_reviq_slot = "left-rail-2";
		if (out_w) *out_w = 160;
		if (out_h) *out_h = 600;
		return 1;
	case 3:
		if (out_name) *out_name = "rectangle";
		if (out_reviq_slot) *out_reviq_slot = "left-rail-1";
		if (out_w) *out_w = 300;
		if (out_h) *out_h = 250;
		return 1;
	default:
		return 0;
	}
}

static int parse_ad_slot_type_str(const char *s) {
	if (!s || !s[0]) return 0;
	if (strcmp(s, "1") == 0 || strcasecmp(s, "leaderboard") == 0 || strcasecmp(s, "banner") == 0) return 1;
	if (strcmp(s, "2") == 0 || strcasecmp(s, "skyscraper") == 0 || strcasecmp(s, "rail") == 0) return 2;
	if (strcmp(s, "3") == 0 || strcasecmp(s, "rectangle") == 0 || strcasecmp(s, "box") == 0) return 3;
	return 0;
}

static int valid_ad_target_url(const char *s) {
	if (!s || s[0] != '/' || s[1] == '/') return 0;
	if (strstr(s, "..") || strchr(s, '"') || strchr(s, '<') || strchr(s, '>') || strchr(s, '\\')) return 0;
	return strncmp(s, "/games/", 7) == 0 || strncmp(s, "/catalog/", 9) == 0 || strncmp(s, "/groups/", 8) == 0 ||
	       strncmp(s, "/bundles/", 9) == 0 || strncmp(s, "/communities/", 13) == 0;
}

static int valid_ad_image_url(const char *s) {
	if (!s || s[0] != '/' || s[1] == '/') return 0;
	if (strstr(s, "..") || strchr(s, '"') || strchr(s, '<') || strchr(s, '>') || strchr(s, '\\')) return 0;
	return strncmp(s, "/thumbs/", 8) == 0 || strncmp(s, "/uploads/assets/", 16) == 0;
}

static int buf_html_esc(hw_buf *b, const char *s) {
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c == '&' || c == '<' || c == '>' || c == '"' || c == '\'') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		switch (*p++) {
		case '&':
			if (hw_buf_append(b, "&amp;", 5) != 0) return -1;
			break;
		case '<':
			if (hw_buf_append(b, "&lt;", 4) != 0) return -1;
			break;
		case '>':
			if (hw_buf_append(b, "&gt;", 4) != 0) return -1;
			break;
		case '"':
			if (hw_buf_append(b, "&quot;", 6) != 0) return -1;
			break;
		case '\'':
			if (hw_buf_append(b, "&#39;", 5) != 0) return -1;
			break;
		default:
			break;
		}
	}
	return 0;
}

static int req_accepts_json(const hw_app_http_req *req) {
	if (!req || !req->headers) return 0;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, "Accept") == 0) {
			return req->headers[i].value && str_icontains(req->headers[i].value, "application/json");
		}
	}
	return 0;
}

static int find_active_ugc_ad_locked(compat_state *st, int slot_type, compat_user_ad *out) {
	for (size_t i = 0; i < st->ad_count; i++) {
		if (st->ads[i].active && st->ads[i].ad_type == slot_type) {
			st->ads[i].impressions++;
			if (out) *out = st->ads[i];
			return 1;
		}
	}
	return 0;
}

static int handle_ads_configuration(compat_state *st, hw_app_http_resp *resp, int is_head) {
	pthread_rwlock_rdlock(&st->lock);
	size_t active_ugc = 0;
	for (size_t i = 0; i < st->ad_count; i++) {
		if (st->ads[i].active) active_ugc++;
	}
	uint64_t imps = st->ad_impressions;
	uint64_t clicks = st->ad_clicks;
	uint64_t fb = st->ad_fallback_serves;
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b,
	                    "{\"isAdsEnabled\":true,\"userGeneratedAdsAvailable\":%s,\"activeUserAdsCount\":%zu,"
	                    "\"fallbackProvider\":\"reviq-stomp\",\"fallbackHost\":\"%s\",\"wispUrl\":\"%s\","
	                    "\"impressions\":%" PRIu64 ",\"clicks\":%" PRIu64 ",\"fallbackServes\":%" PRIu64 ","
	                    "\"slots\":{"
	                    "\"leaderboard\":{\"type\":1,\"width\":728,\"height\":90,\"reviqSlot\":\"leaderboard-1\"},"
	                    "\"skyscraper\":{\"type\":2,\"width\":160,\"height\":600,\"reviqSlot\":\"left-rail-2\"},"
	                    "\"rectangle\":{\"type\":3,\"width\":300,\"height\":250,\"reviqSlot\":\"left-rail-1\"}"
	                    "}}",
	                    active_ugc > 0 ? "true" : "false", active_ugc, COMPAT_REVIQ_HOST, COMPAT_REVIQ_WISP_URL, imps,
	                    clicks, fb);
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_ads_serve_json(compat_state *st, int slot_type, hw_app_http_resp *resp, int is_head) {
	const char *slot_name = NULL, *reviq_slot = NULL;
	int w = 0, h = 0;
	if (!ad_slot_spec(slot_type, &slot_name, &reviq_slot, &w, &h)) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid ad slot type (expected 1, 2, or 3).", 0, 0, NULL, is_head);
	}

	compat_user_ad ad;
	memset(&ad, 0, sizeof(ad));
	pthread_rwlock_wrlock(&st->lock);
	int found = find_active_ugc_ad_locked(st, slot_type, &ad);
	if (found) {
		st->ad_impressions++;
	} else {
		st->ad_fallback_serves++;
	}
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (found) {
		add_extra_header(resp, "X-Roblox-Ad-Source: ugc");
		rc = buf_printf(&b,
		                "{\"source\":\"ugc\",\"slot\":%d,\"slotName\":\"%s\",\"width\":%d,\"height\":%d,"
		                "\"ad\":{\"id\":%" PRId64 ",\"adType\":%d,\"name\":",
		                slot_type, slot_name, w, h, ad.id, ad.ad_type);
		if (rc == 0) rc = buf_json_str_empty(&b, ad.name);
		if (rc == 0) rc = buf_puts(&b, ",\"targetUrl\":");
		if (rc == 0) rc = buf_json_str_empty(&b, ad.target_url);
		if (rc == 0) rc = buf_puts(&b, ",\"imageUrl\":");
		if (rc == 0) rc = buf_json_str_empty(&b, ad.image_url);
		if (rc == 0) rc = buf_puts(&b, "}}");
	} else {
		add_extra_header(resp, "X-Roblox-Ad-Source: reviq-fallback");
		rc = buf_printf(&b,
		                "{\"source\":\"reviq\",\"slot\":%d,\"slotName\":\"%s\","
		                "\"reviqHost\":\"%s\",\"reviqSlot\":\"%s\",\"width\":%d,\"height\":%d,"
		                "\"wispUrl\":\"%s\",\"provider\":\"stomp-direct-loader\"}",
		                slot_type, slot_name, COMPAT_REVIQ_HOST, reviq_slot, w, h, COMPAT_REVIQ_WISP_URL);
	}
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_user_sponsorship(compat_state *st, const hw_app_http_req *req, int slot_type, hw_app_http_resp *resp,
                                   int is_head) {
	if (req_accepts_json(req)) {
		return handle_ads_serve_json(st, slot_type, resp, is_head);
	}
	const char *slot_name = NULL, *reviq_slot = NULL;
	int w = 0, h = 0;
	if (!ad_slot_spec(slot_type, &slot_name, &reviq_slot, &w, &h)) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid sponsorship type.", 0, 0, NULL, is_head);
	}

	compat_user_ad ad;
	memset(&ad, 0, sizeof(ad));
	pthread_rwlock_wrlock(&st->lock);
	int found = find_active_ugc_ad_locked(st, slot_type, &ad);
	if (found) {
		st->ad_impressions++;
	} else {
		st->ad_fallback_serves++;
	}
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = 0;
	if (found) {
		add_extra_header(resp, "X-Roblox-Ad-Source: ugc");
		rc = buf_printf(&b,
		                "<div class=\"ad-frame\" data-rbx-ad-source=\"ugc\" data-rbx-ad-id=\"%" PRId64 "\" "
		                "data-rbx-ad-slot=\"%d\" style=\"width:%dpx;height:%dpx;\">"
		                "<a class=\"ad-link\" href=\"",
		                ad.id, slot_type, w, h);
		if (rc == 0) rc = buf_html_esc(&b, ad.target_url);
		if (rc == 0) rc = buf_puts(&b, "\" title=\"");
		if (rc == 0) rc = buf_html_esc(&b, ad.name);
		if (rc == 0) rc = buf_puts(&b, "\"><img src=\"");
		if (rc == 0) rc = buf_html_esc(&b, ad.image_url);
		if (rc == 0) rc = buf_puts(&b, "\" alt=\"");
		if (rc == 0) rc = buf_html_esc(&b, ad.name);
		if (rc == 0) {
			rc = buf_printf(&b,
			                "\" width=\"%d\" height=\"%d\" style=\"display:block;border:0;object-fit:cover;\" /></a>"
			                "<div class=\"ad-annotations\"><span class=\"ad-identification-text\">Sponsored</span>"
			                "</div></div>",
			                w, h);
		}
	} else {
		add_extra_header(resp, "X-Roblox-Ad-Source: reviq-fallback");
		rc = buf_printf(&b,
		                "<div class=\"rbx-ad-reviq-fallback\" data-rbx-ad-source=\"reviq\" "
		                "data-rbx-ad-slot=\"%d\" data-reviq-host=\"%s\" data-reviq-slot=\"%s\" "
		                "data-width=\"%d\" data-height=\"%d\"></div>",
		                slot_type, COMPAT_REVIQ_HOST, reviq_slot, w, h);
	}
	if (rc == 0) {
		resp->status = 200;
		memcpy(resp->content_type, "text/html; charset=utf-8", sizeof("text/html; charset=utf-8"));
		add_compat_headers(resp);
		if (is_head) {
			rc = hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
		} else {
			rc = hw_app_http_resp_set_body(resp, b.data, b.len) == 0 ? 1 : -1;
		}
	} else {
		rc = -1;
	}
	hw_buf_free(&b);
	return rc;
}

static int handle_ads_list_user(compat_state *st, hw_app_http_resp *resp, int is_head) {
	pthread_rwlock_rdlock(&st->lock);
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"data\":[");
	size_t emitted = 0;
	for (size_t i = 0; rc == 0 && i < st->ad_count; i++) {
		const compat_user_ad *ad = &st->ads[i];
		if (!ad->active) continue;
		if (emitted++ > 0) rc = buf_puts(&b, ",");
		if (rc == 0) {
			rc = buf_printf(&b, "{\"id\":%" PRId64 ",\"adType\":%d,\"ownerId\":%" PRId64 ",\"name\":", ad->id,
			                ad->ad_type, ad->owner_id);
		}
		if (rc == 0) rc = buf_json_str_empty(&b, ad->name);
		if (rc == 0) rc = buf_puts(&b, ",\"targetUrl\":");
		if (rc == 0) rc = buf_json_str_empty(&b, ad->target_url);
		if (rc == 0) rc = buf_puts(&b, ",\"imageUrl\":");
		if (rc == 0) rc = buf_json_str_empty(&b, ad->image_url);
		if (rc == 0) {
			rc = buf_printf(&b, ",\"impressions\":%" PRId64 ",\"clicks\":%" PRId64 ",\"active\":true}", ad->impressions,
			                ad->clicks);
		}
	}
	if (rc == 0) rc = buf_printf(&b, "],\"fallback\":\"reviq\",\"fallbackHost\":\"%s\"}", COMPAT_REVIQ_HOST);
	pthread_rwlock_unlock(&st->lock);
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_ads_create_user(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	pthread_rwlock_rdlock(&g_compat_provider_lock);
	hw_roblox_session_lookup_fn lookup = g_session_lookup;
	pthread_rwlock_unlock(&g_compat_provider_lock);
	if (!lookup && st->pg) lookup = hw_roblox_account_session_lookup();

	int64_t owner_id = 0;
	if (lookup) {
		hw_roblox_account_session sess;
		char serr[128];
		memset(&sess, 0, sizeof(sess));
		serr[0] = '\0';
		int sr = lookup(req, st->pg, &sess, serr, sizeof(serr));
		if (sr == 1 && sess.is_guest) {
			return resp_send_static_json(
			    resp, 403,
			    "{\"ok\":false,\"error\":\"claim_required\",\"code\":\"GUEST_ACCOUNT_UNCLAIMED\","
			    "\"message\":\"Claim your account to create user-generated ads.\"}",
			    is_head);
		}
		if (sr != 1 || sess.account_id <= 0) {
			return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 0, 0, NULL,
			                              is_head);
		}
		owner_id = sess.account_id;
	} else {
		return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 0, 0, NULL,
		                              is_head);
	}

	const char *body = req->body ? (const char *)req->body : "";
	size_t blen = req->body_len;
	int64_t ad_type = 0;
	char name[128], target_url[256], image_url[256];
	name[0] = target_url[0] = image_url[0] = '\0';
	if (!json_extract_i64(body, blen, "adType", &ad_type) || ad_type < 1 || ad_type > 3) {
		return resp_send_roblox_error(resp, 400, 1, "adType must be 1 (leaderboard), 2 (skyscraper), or 3 (rectangle).",
		                              0, 0, NULL, is_head);
	}
	json_extract_str(body, blen, "name", name, sizeof(name));
	json_extract_str(body, blen, "targetUrl", target_url, sizeof(target_url));
	json_extract_str(body, blen, "imageUrl", image_url, sizeof(image_url));
	if (!name[0]) {
		return resp_send_roblox_error(resp, 400, 1, "Ad name is required.", 0, 0, NULL, is_head);
	}
	if (!valid_ad_target_url(target_url)) {
		return resp_send_roblox_error(
		    resp, 400, 1, "targetUrl must be a same-origin /games/, /catalog/, or /groups/ path.", 0, 0, NULL, is_head);
	}
	if (!valid_ad_image_url(image_url)) {
		return resp_send_roblox_error(resp, 400, 1, "imageUrl must be a same-origin /thumbs/ or /uploads/assets/ path.",
		                              0, 0, NULL, is_head);
	}

	pthread_rwlock_wrlock(&st->lock);
	if (st->ad_count >= COMPAT_MAX_USER_ADS) {
		pthread_rwlock_unlock(&st->lock);
		return resp_send_roblox_error(resp, 429, 0, "Maximum user-generated ad capacity reached.", 0, 0, NULL, is_head);
	}
	compat_user_ad *ad = &st->ads[st->ad_count++];
	memset(ad, 0, sizeof(*ad));
	ad->id = ++st->next_ad_id;
	ad->ad_type = (int)ad_type;
	ad->owner_id = owner_id;
	snprintf(ad->name, sizeof(ad->name), "%s", name);
	snprintf(ad->target_url, sizeof(ad->target_url), "%s", target_url);
	snprintf(ad->image_url, sizeof(ad->image_url), "%s", image_url);
	ad->active = 1;
	int64_t created_id = ad->id;
	pthread_rwlock_unlock(&st->lock);

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b, "{\"ok\":true,\"id\":%" PRId64 ",\"adType\":%" PRId64 ",\"name\":", created_id, ad_type);
	if (rc == 0) rc = buf_json_str_empty(&b, name);
	if (rc == 0) rc = buf_puts(&b, ",\"targetUrl\":");
	if (rc == 0) rc = buf_json_str_empty(&b, target_url);
	if (rc == 0) rc = buf_puts(&b, ",\"imageUrl\":");
	if (rc == 0) rc = buf_json_str_empty(&b, image_url);
	if (rc == 0) rc = buf_puts(&b, ",\"active\":true}");
	rc = (rc == 0) ? resp_send_json(resp, 201, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_ads_event(compat_state *st, const hw_app_http_req *req, int is_click, hw_app_http_resp *resp,
                            int is_head) {
	int64_t ad_id = 0;
	if (req->body && req->body_len > 0) {
		json_extract_i64((const char *)req->body, req->body_len, "adId", &ad_id);
	}
	pthread_rwlock_wrlock(&st->lock);
	if (is_click) {
		st->ad_clicks++;
	} else {
		st->ad_impressions++;
	}
	if (ad_id > 0) {
		for (size_t i = 0; i < st->ad_count; i++) {
			if (st->ads[i].id == ad_id) {
				if (is_click)
					st->ads[i].clicks++;
				else
					st->ads[i].impressions++;
				break;
			}
		}
	}
	pthread_rwlock_unlock(&st->lock);
	return resp_send_static_json(resp, 200, "{\"ok\":true}", is_head);
}

static int handle_ads_txt_redirect(hw_app_http_resp *resp, int is_head) {
	resp->status = 302;
	resp->content_type[0] = '\0';
	add_extra_header(resp, "Location: https://rev.iq/fracit.al/ads.txt");
	add_extra_header(resp, "Cache-Control: public, max-age=3600");
	(void)is_head;
	return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
}

// ---- Private Server Manager (Track 3B) & Giveaways / Fracital Discord Gate --------------------

#define FRACITAL_DISCORD_GUILD_ID       "1568402496848666636"
#define FRACITAL_DISCORD_GUILD_NAME     "Fracital Services"
#define GIVEAWAY_CURLOPT_URL            10002
#define GIVEAWAY_CURLOPT_HTTPHEADER     10023
#define GIVEAWAY_CURLOPT_WRITEFUNCTION  20011
#define GIVEAWAY_CURLOPT_WRITEDATA      10001
#define GIVEAWAY_CURLOPT_FOLLOWLOCATION 52
#define GIVEAWAY_CURLOPT_TIMEOUT        13
#define GIVEAWAY_CURLOPT_SSL_VERIFYPEER 64
#define GIVEAWAY_CURLOPT_SSL_VERIFYHOST 81
#define GIVEAWAY_CURLINFO_RESPONSE_CODE 2097154

static void compat_pg_result_free(hw_app_pg_result *res) {
	if (!res || !res->rows) return;
	for (size_t r = 0; r < res->row_count; r++) {
		if (res->rows[r].cols) {
			for (size_t c = 0; c < res->rows[r].col_count; c++) free(res->rows[r].cols[c]);
			free(res->rows[r].cols);
		}
	}
	free(res->rows);
	res->rows = NULL;
	res->row_count = 0;
	res->col_count = 0;
}

static int compat_pg_exec(hw_app_pg_pool *pg, const char *sql, int nparams, const char *const *params,
                          hw_app_pg_result *out) {
	if (!pg || !pg->ops || !pg->ops->exec_params) {
		if (out) {
			memset(out, 0, sizeof(*out));
			snprintf(out->err, sizeof(out->err), "postgres pool unavailable");
		}
		return -1;
	}
	return pg->ops->exec_params(pg->impl, sql, nparams, params, out);
}

static int compat_pg_exec_conn(hw_app_pg_pool *pg, void *conn, const char *sql, int nparams, const char *const *params,
                               hw_app_pg_result *out) {
	if (!pg || !conn || !pg->ops || !pg->ops->exec_params_conn) {
		if (out) {
			memset(out, 0, sizeof(*out));
			snprintf(out->err, sizeof(out->err), "postgres transaction unavailable");
		}
		return -1;
	}
	return pg->ops->exec_params_conn(pg->impl, conn, sql, nparams, params, out);
}

static void compat_tx_rollback(hw_app_pg_pool *pg, void *conn) {
	hw_app_pg_result rb;
	memset(&rb, 0, sizeof(rb));
	(void)compat_pg_exec_conn(pg, conn, "ROLLBACK", 0, NULL, &rb);
	compat_pg_result_free(&rb);
	pg->ops->release_conn(pg->impl, conn);
}

static const char *compat_req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static int compat_ct_eq(const char *a, const char *b) {
	if (!a || !b) return 0;
	size_t la = strlen(a);
	size_t lb = strlen(b);
	if (la == 0 || la != lb) return 0;
	unsigned char diff = 0;
	for (size_t i = 0; i < la; i++) diff |= (unsigned char)(a[i] ^ b[i]);
	return diff == 0;
}

static int compat_json_extract_bool(const char *json, size_t len, const char *key, int *out) {
	const char *val = NULL;
	if (!json_find_key_val(json, len, key, &val)) return 0;
	const char *end = json + len;
	size_t rem = (size_t)(end - val);
	if (rem >= 4 && memcmp(val, "true", 4) == 0) {
		*out = 1;
		return 1;
	}
	if (rem >= 5 && memcmp(val, "false", 5) == 0) {
		*out = 0;
		return 1;
	}
	return 0;
}

static int compat_lookup_session(compat_state *st, const hw_app_http_req *req, hw_roblox_account_session *out) {
	if (!st || !req || !out) return 0;
	memset(out, 0, sizeof(*out));
	pthread_rwlock_rdlock(&g_compat_provider_lock);
	hw_roblox_session_lookup_fn lookup = g_session_lookup;
	pthread_rwlock_unlock(&g_compat_provider_lock);
	if (!lookup && st->pg) lookup = hw_roblox_account_session_lookup();
	if (!lookup) return 0;
	char serr[128];
	serr[0] = '\0';
	return (lookup(req, st->pg, out, serr, sizeof(serr)) == 1 && out->account_id > 0) ? 1 : 0;
}

static int compat_is_holt_authorized(const hw_app_http_req *req) {
	const char *secret = getenv("HOLT_ROBLOX_GIVEAWAY_SECRET");
	if (!secret || !secret[0]) secret = getenv("HOLT_BYOD_TOKEN");
	if (!secret || !secret[0]) return 0;

	const char *hdr = compat_req_hdr(req, "X-Holt-Giveaway-Secret");
	if (hdr && compat_ct_eq(hdr, secret)) return 1;

	const char *auth = compat_req_hdr(req, "Authorization");
	if (auth && strncasecmp(auth, "Bearer ", 7) == 0) {
		const char *tok = auth + 7;
		while (*tok == ' ' || *tok == '\t') tok++;
		if (compat_ct_eq(tok, secret)) return 1;
	}
	return 0;
}

static void compat_gen_hex_token(char *out, size_t nbytes) {
	static const char HEX[] = "0123456789abcdef";
	unsigned char raw[32];
	if (nbytes > sizeof(raw)) nbytes = sizeof(raw);
	if (hw_sys_random(raw, nbytes) != 0) {
		uint64_t t = (uint64_t)time(NULL) ^ ((uint64_t)(uintptr_t)out << 7);
		for (size_t i = 0; i < nbytes; i++) {
			t = t * 6364136223846793005ULL + 1442695040888963407ULL;
			raw[i] = (unsigned char)(t >> 32);
		}
	}
	for (size_t i = 0; i < nbytes; i++) {
		out[i * 2] = HEX[(raw[i] >> 4) & 0x0f];
		out[i * 2 + 1] = HEX[raw[i] & 0x0f];
	}
	out[nbytes * 2] = '\0';
}

static int compat_ensure_vip_schema(compat_state *st) {
	if (!st || !st->pg) return -1;
	pthread_mutex_lock(&st->pg_init_mu);
	if (st->vip_schema_ready) {
		pthread_mutex_unlock(&st->pg_init_mu);
		return 0;
	}
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_vip_servers ("
	    "id BIGSERIAL PRIMARY KEY,"
	    "universe_id BIGINT NOT NULL CHECK (universe_id > 0),"
	    "place_id BIGINT NOT NULL CHECK (place_id > 0),"
	    "owner_id BIGINT NOT NULL CHECK (owner_id > 0),"
	    "name TEXT NOT NULL,"
	    "join_code TEXT NOT NULL,"
	    "active BOOLEAN NOT NULL DEFAULT TRUE,"
	    "friends_allowed BOOLEAN NOT NULL DEFAULT FALSE,"
	    "subscription_active BOOLEAN NOT NULL DEFAULT TRUE,"
	    "subscription_price BIGINT NOT NULL DEFAULT 0,"
	    "expiration_at TIMESTAMPTZ NOT NULL DEFAULT (NOW() + INTERVAL '30 days'),"
	    "idempotency_key TEXT,"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",
	    "CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_vip_servers_join_code ON roblox_vip_servers (join_code);",
	    "CREATE UNIQUE INDEX IF NOT EXISTS idx_roblox_vip_servers_idem "
	    "ON roblox_vip_servers (owner_id, idempotency_key) "
	    "WHERE idempotency_key IS NOT NULL AND idempotency_key <> '';",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_vip_servers_place ON roblox_vip_servers (place_id, owner_id);",
	    "CREATE TABLE IF NOT EXISTS roblox_vip_server_members ("
	    "vip_server_id BIGINT NOT NULL REFERENCES roblox_vip_servers(id) ON DELETE CASCADE,"
	    "user_id BIGINT NOT NULL CHECK (user_id > 0),"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (vip_server_id, user_id)"
	    ");",
	};
	int ok = 1;
	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) ok = 0;
		compat_pg_result_free(&res);
		if (!ok) break;
	}
	if (ok) st->vip_schema_ready = 1;
	pthread_mutex_unlock(&st->pg_init_mu);
	return ok ? 0 : -1;
}

static int compat_ensure_giveaway_schema(compat_state *st) {
	if (!st || !st->pg) return -1;
	pthread_mutex_lock(&st->pg_init_mu);
	if (st->giveaway_schema_ready) {
		pthread_mutex_unlock(&st->pg_init_mu);
		return 0;
	}
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_giveaways ("
	    "id BIGSERIAL PRIMARY KEY,"
	    "title TEXT NOT NULL,"
	    "description TEXT NOT NULL DEFAULT '',"
	    "reward_type TEXT NOT NULL CHECK (reward_type IN ('robux', 'tix', 'item')),"
	    "reward_amount BIGINT NOT NULL DEFAULT 0 CHECK (reward_amount >= 0),"
	    "reward_item_id BIGINT,"
	    "reward_item_name TEXT NOT NULL DEFAULT '',"
	    "require_discord_guild BOOLEAN NOT NULL DEFAULT TRUE,"
	    "discord_guild_id TEXT NOT NULL DEFAULT '" FRACITAL_DISCORD_GUILD_ID "',"
	    "status TEXT NOT NULL DEFAULT 'active' CHECK (status IN ('active', 'drawn', 'cancelled')),"
	    "winner_account_id BIGINT,"
	    "winner_username TEXT,"
	    "ends_at TIMESTAMPTZ,"
	    "drawn_at TIMESTAMPTZ,"
	    "created_by TEXT NOT NULL DEFAULT 'admin',"
	    "created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
	    ");",
	    "CREATE TABLE IF NOT EXISTS roblox_giveaway_entries ("
	    "giveaway_id BIGINT NOT NULL REFERENCES roblox_giveaways(id) ON DELETE CASCADE,"
	    "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	    "username TEXT NOT NULL DEFAULT '',"
	    "discord_user_id TEXT NOT NULL DEFAULT '',"
	    "entered_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (giveaway_id, account_id)"
	    ");",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_giveaway_entries_gid ON roblox_giveaway_entries (giveaway_id);",
	};
	int ok = 1;
	for (size_t i = 0; i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) ok = 0;
		compat_pg_result_free(&res);
		if (!ok) break;
	}
	if (ok) st->giveaway_schema_ready = 1;
	pthread_mutex_unlock(&st->pg_init_mu);
	return ok ? 0 : -1;
}

// ---- Game Passes (real scraped Roblox passes, Postgres-backed ownership and purchases) ----------

typedef struct compat_gp_seed {
	int64_t id;
	int64_t product_id;
	int64_t place_id;
	int64_t universe_id;
	int64_t price;
	int64_t icon_asset;
	int for_sale;
	int has_icon;
	int64_t seller_id;
	const char *name;
	const char *display;
	const char *desc;
	const char *seller;
} compat_gp_seed;

static const compat_gp_seed
    GP_SEED[] =
        {
            {104539309LL, 3622980917LL, 1818LL, 13058LL, 0LL, 11587927296LL, 0, 1, 1LL, "a", "a", "", "Roblox"},
            {72385LL, 82653421LL, 189707LL, 65241LL, 95LL, 118764778LL, 1, 1, 80254LL, "Green Balloon", "Green Balloon",
             "Buying this game pass will get you a green balloon every time you spawn. This balloon can help you stay aloft, taking less fall damage, and allowing you to jump to new heights. Have fun out there!",
             "Stickmasterluke"},
            {818778LL, 83119388LL, 189707LL, 65241LL, 95LL, 184766944LL, 1, 1, 80254LL, "Red Apple", "Red Apple",
             "Buying this game pass will get you a Red Apple every time you spawn. This apple is as tasty as it is healthy. Gain health with every bite you take; it never expires! Have fun out there!",
             "Stickmasterluke"},
            {2345734LL, 84021533LL, 189707LL, 65241LL, 95LL, 635760137LL, 1, 1, 80254LL, "Yellow Compass",
             "Yellow Compass",
             "Buying this game pass will get you a yellow compass every time you spawn. This compass will let you pick the map, guiding you to the places that you want to explore. Have fun out there!",
             "Stickmasterluke"},
            {643697197LL, 1681561053LL, 155615604LL, 73885730LL, 300LL, 15256231510LL, 1, 1, 53537032LL,
             "Riot Police Access", "Riot Police Access",
             "Crack down on those prisoners! This pass gives you a riot shield, the M4A1 assault rifle, and full kevlar armor (+40 health) as well as two hats for aesthetic (heh) purposes. - You do not spawn with your items. You must go to the armory fir",
             "Aesthetical"},
            {699360089LL, 3521229587LL, 155615604LL, 73885730LL, 250LL, 105797860288119LL, 1, 1, 53537032LL,
             "Sniper Pass", "Sniper Pass",
             "Take aim! This pass includes the M700 Rifle, the Revolver, and the Light Vest (+25 HP).", "Aesthetical"},
            {1443271LL, 3451221376LL, 155615604LL, 73885730LL, 300LL, 103847970337332LL, 1, 1, 53537032LL, "Mafia Pass",
             "Mafia Pass",
             "Help liberate the prison! This gamepass grants you the FAL rifle, a bulletproof vest (+50 health) and the C4 explosive!",
             "Aesthetical"},
            {147886LL, 82719001LL, 155615604LL, 73885730LL, 0LL, 158816454LL, 0, 1, 53537032LL, "Tips", "Tips",
             "Like the game\? Support it by buying this pass! Buying this helps funds my game \"budget\" for things like animations, thumbnails, and advertisements. Disclaimer: This pass probably won't do anything.",
             "Aesthetical"},
            {140768LL, 82714857LL, 155615604LL, 73885730LL, 0LL, 158563832LL, 0, 1, 53537032LL, "Tips", "Tips", "",
             "Aesthetical"},
            {136167LL, 3613285863LL, 155615604LL, 73885730LL, 0LL, 158440861LL, 0, 1, 53537032LL, "Riot Police",
             "Riot Police", "WIP", "Aesthetical"},
            {96651LL, 82684225LL, 155615604LL, 73885730LL, 0LL, 15258449437LL, 0, 1, 53537032LL,
             "(Legacy) Riot Police access", "(Legacy) Riot Police access",
             "(This gamepass works the same as the new riot gamepass. There is no reason to buy the new riot gamepass if you own this one.) Crack down on those prisoners! This pass gives you a riot shield, the M4A1 assault rifle, and full kevlar armor (+",
             "Aesthetical"},
            {1627852399LL, 3478892424LL, 192800LL, 47545LL, 1400LL, 126348148484127LL, 1, 1, 82471LL, "Christmas Cabin",
             "Christmas Cabin", "Large one-story cabin with lots of building space outside and a large basement",
             "Dued1"},
            {58000LL, 82641148LL, 192800LL, 47545LL, 800LL, 4416076616LL, 1, 1, 82471LL, "VIP", "VIP",
             "* 50% more Moneyz per paycheck * X2 more Moneyz in Daily checks * You can use your paint bucket to change the material of you boat, car, or house. * The manager cannot put you back to work or nominate you for a ban. * Able to invite players",
             "Dued1"},
            {7698167LL, 941783306LL, 192800LL, 47545LL, 3200LL, 4509892115LL, 1, 1, 82471LL, "Estate", "Estate",
             "* Free Jeep vehicle included * Nearly 2X the floor space! * New attic! * Giant garage! * Able to place furniture in the garage! * Able to place furniture on the side of your house",
             "Dued1"},
            {809502LL, 83113901LL, 192800LL, 47545LL, 200LL, 4416083984LL, 1, 1, 82471LL, "Pizza Delivery Vehicle",
             "Pizza Delivery Vehicle",
             "Cruise around in your sweet pizza delivery vehicle. Click 'X' to turn on your headlights and 'H' to honk.",
             "Dued1"},
            {4428831LL, 253653868LL, 192800LL, 47545LL, 1700LL, 4416090923LL, 1, 1, 82471LL, "Mansion", "Mansion",
             "Can hold 800 furniture pieces! You can put stuff in your front yard! Second balcony! Custom ceiling colors, stair colors, and much more! Wooden backyard fence!",
             "Dued1"},
            {52086936LL, 1273907760LL, 192800LL, 47545LL, 200LL, 133075230649020LL, 1, 1, 82471LL, "Animal Morph",
             "Animal Morph", "Includes - Rat - Gubby - Dog", "Dued1"},
            {7744290LL, 941463436LL, 192800LL, 47545LL, 300LL, 4509885539LL, 1, 1, 82471LL, "Victorian Bundle",
             "Victorian Bundle", "Includes 24 unique pieces of furniture", "Dued1"},
            {649461LL, 83021173LL, 192800LL, 47545LL, 730LL, 176687360LL, 1, 1, 82471LL, "Large House", "Large House",
             "Three Story House that has a backyard and basement.", "Dued1"},
            {953263LL, 83197466LL, 192800LL, 47545LL, 149LL, 190452295LL, 1, 1, 82471LL, "Garage", "Garage",
             "Adds a garage to your house and your own personal car that no other players can steal. The colors you paint your car save.",
             "Dued1"},
            {5260189LL, 412056145LL, 192800LL, 47545LL, 120LL, 2481153947LL, 1, 1, 82471LL, "Radio", "Radio",
             "Show off your taste in music from your car radio to other nearby players", "Dued1"},
            {86893LL, 82675160LL, 192800LL, 47545LL, 80LL, 4416080958LL, 1, 1, 82471LL, "Manager Teleporter",
             "Manager Teleporter", "Teleports you to the manager's chair as soon as the manager quits their job.",
             "Dued1"},
            {681022199LL, 1722322211LL, 192800LL, 47545LL, 60LL, 16105626857LL, 1, 1, 82471LL, "Golden Pizza Slicer",
             "Golden Pizza Slicer",
             "Boosts the value of the sliced pizza more than a normal slicer. Also allows you to cut various things in half.",
             "Dued1"},
            {87344LL, 82675510LL, 192800LL, 47545LL, 50LL, 148251041LL, 1, 1, 82471LL, "Hang Glider", "Hang Glider",
             "See the pizza place from a new perspective. WARNING: Do not attempt to use hang glider while in free fall.",
             "Dued1"},
            {850355LL, 83137708LL, 192800LL, 47545LL, 650LL, 282349544LL, 1, 1, 82471LL, "Pontoon Boat", "Pontoon Boat",
             "Take your friends on trips to different islands. Features a music player and seats up to 11 people.",
             "Dued1"},
            {4347329LL, 185515827LL, 192800LL, 47545LL, 55LL, 4416086748LL, 1, 1, 82471LL, "Emoji Pack", "Emoji Pack",
             "Express yourself with this emote expansion pack! * Disgust * Pass out * Shocked * Evil Laugh", "Dued1"},
            {951823232LL, 2381505267LL, 192800LL, 47545LL, 0LL, 102686925529943LL, 0, 1, 82471LL, "Halloween Bundle",
             "Halloween Bundle",
             "Manor House Upgrade Tempest Speed boat Phantom Car Immortal Dog Pet Legendary Sticker Capsule 15k Coins 5 Halloween Presents 12 Unique pieces of Gothic furniture Gothic Mailbox",
             "Dued1"},
            {951615372LL, 2323710712LL, 192800LL, 47545LL, 0LL, 133448903949274LL, 0, 1, 82471LL, "donate 2 me",
             "donate 2 me", "", "Dued1"},
            {934600373LL, 1944291409LL, 192800LL, 47545LL, 0LL, 74604451323730LL, 0, 1, 82471LL, "Autumn Bundle",
             "Autumn Bundle",
             "1 Autumn Jeep 1 Autumn Mailbox 8 Pieces of Autumn themed furniture 10,000 coin paycheck 1 Brown cat with autumn particle orange eyes 1 Autumn hat for your pet 1 Legendary sticker capsule 1 Autumn Present Note: you will not receive the last ",
             "Dued1"},
            {5086663LL, 396836928LL, 192800LL, 47545LL, 0LL, 4416095283LL, 0, 1, 82471LL, "X3 Stickers", "X3 Stickers",
             "Put up to 3 different stickers on a wall!", "Dued1"},
            {1035588LL, 3613653115LL, 192800LL, 47545LL, 0LL, 300479826LL, 0, 1, 82471LL, "Pizza Hat", "Pizza Hat",
             "Earn this hat!", "Dued1"},
            {648672LL, 83020716LL, 192800LL, 47545LL, 0LL, 176686595LL, 0, 1, 82471LL, "[Offsale] Three Story House",
             "[Offsale] Three Story House",
             "You can upgrade from a Two story house to a Three story house for 20,000 Moneyz in-game. This #### ## for players who want to upgrade strait to a three story house and do not own a two story house. Price is : Two story house price + 160 R$(",
             "Dued1"},
            {381336LL, 82860173LL, 192800LL, 47545LL, 0LL, 165915270LL, 0, 1, 82471LL, "[Offsale] Paint Bucket",
             "[Offsale] Paint Bucket",
             "Paint cars and your furniture any color! Might take around 5 min before the game pass starts working. Car colors reset if you sit in them while wearing your uniform.",
             "Dued1"},
            {92268LL, 82680168LL, 192800LL, 47545LL, 0LL, 152873297LL, 0, 1, 82471LL, "Unlimited Moneyz",
             "Unlimited Moneyz",
             "Buy all the furniture in the game as many times as you want. Your Moneyz is set to 99,999 every time your enter the game.",
             "Dued1"},
            {83469LL, 82671893LL, 192800LL, 47545LL, 0LL, 145977072LL, 0, 1, 82471LL, "[Offsale] Two Story House",
             "[Offsale] Two Story House",
             "You can earn the two story house just by playing but it will take you a very long time.", "Dued1"},
            {83412LL, 82671843LL, 192800LL, 47545LL, 0LL, 145974980LL, 0, 1, 82471LL, "Two Story House",
             "Two Story House", "Fully upgrades your house. You must re-enter the game for the pass to work.", "Dued1"},
            {1343332254LL, 3349562010LL, 1215581239LL, 495693931LL, 75LL, 137283695239045LL, 1, 1, 3397136LL,
             "Stardust Theme", "Stardust Theme",
             "Purchase this gamepass to unlock the Stardust theme in Doomspire Brickbattle!", "Temple of Brickbattle"},
            {1343140447LL, 3349561959LL, 1215581239LL, 495693931LL, 50LL, 74734605280695LL, 1, 1, 3397136LL,
             "Magma Theme", "Magma Theme", "Purchase this gamepass to obtain a magma theme in Doomspire Brickbattle.",
             "Temple of Brickbattle"},
            {1231020420LL, 3312987505LL, 1215581239LL, 495693931LL, 50LL, 102633650202050LL, 1, 1, 3397136LL,
             "Azurium Theme", "Azurium Theme",
             "Purchase this gamepass to obtain an azurium theme in Doomspire Brickbattle. Thumbnail Credit: BroadenHorizons",
             "Temple of Brickbattle"},
            {1230688893LL, 3312987422LL, 1215581239LL, 495693931LL, 50LL, 87198691158978LL, 1, 1, 3397136LL,
             "Infernium Theme", "Infernium Theme",
             "Purchase this gamepass to obtain an infernium theme in Doomspire Brickbattle. Thumbnail Credit: BroadenHorizons",
             "Temple of Brickbattle"},
            {1013300339LL, 2681376469LL, 1215581239LL, 495693931LL, 50LL, 75915776773571LL, 1, 1, 3397136LL,
             "Galaxium Theme", "Galaxium Theme",
             "Purchase this gamepass to obtain a galaxium theme in Doomspire Brickbattle. Thumbnail Credit: BroadenHorizons",
             "Temple of Brickbattle"},
            {1012715126LL, 2681376446LL, 1215581239LL, 495693931LL, 50LL, 117775192042968LL, 1, 1, 3397136LL,
             "Bluenova Theme", "Bluenova Theme",
             "Purchase this gamepass to obtain a bluenova theme in Doomspire Brickbattle. Thumbnail Credit: BroadenHorizons",
             "Temple of Brickbattle"},
            {1011737590LL, 2681376416LL, 1215581239LL, 495693931LL, 50LL, 113952436190958LL, 1, 1, 3397136LL,
             "Pinknova Theme", "Pinknova Theme",
             "Purchase this gamepass to obtain a pinknova theme in Doomspire Brickbattle. Thumbnail Credit: BroadenHorizons",
             "Temple of Brickbattle"},
            {13367233LL, 1130540016LL, 1215581239LL, 495693931LL, 100LL, 131676689387927LL, 1, 1, 3397136LL,
             "White Cape", "White Cape",
             "Purchase this gamepass to obtain a white cape that you can wear in Doomspire Brickbattle.",
             "Temple of Brickbattle"},
            {13367230LL, 1130540000LL, 1215581239LL, 495693931LL, 100LL, 104349514724034LL, 1, 1, 3397136LL, "Red Cape",
             "Red Cape", "Purchase this gamepass to obtain a red cape that you can wear in Doomspire Brickbattle.",
             "Temple of Brickbattle"},
            {4440015LL, 208908162LL, 1215581239LL, 495693931LL, 30LL, 6090571691LL, 1, 1, 3397136LL, "Fire Theme",
             "Fire Theme", "Purchase this gamepass to obtain a fire theme in Doomspire Brickbattle.",
             "Temple of Brickbattle"},
            {4438755LL, 208542839LL, 1215581239LL, 495693931LL, 30LL, 1693526160LL, 1, 1, 3397136LL,
             "Arctic Haze Theme", "Arctic Haze Theme",
             "Purchase this gamepass to obtain a cool arctic theme in Doomspire Brickbattle.", "Temple of Brickbattle"},
            {4432678LL, 206890362LL, 1215581239LL, 495693931LL, 30LL, 1687922203LL, 1, 1, 3397136LL, "Rising Sun Theme",
             "Rising Sun Theme", "Purchase this gamepass to obtain a bright bombastic theme in Doomspire Brickbattle.",
             "Temple of Brickbattle"},
            {4422298LL, 205874735LL, 1215581239LL, 495693931LL, 30LL, 1679047627LL, 1, 1, 3397136LL, "Rainbow Theme",
             "Rainbow Theme", "Purchase this gamepass to obtain a rainbow theme in Doomspire Brickbattle.",
             "Temple of Brickbattle"},
            {1562108554LL, 3683001847LL, 1215581239LL, 495693931LL, 0LL, 127951472160899LL, 0, 1, 3397136LL, "Test3",
             "Test3", "", "Temple of Brickbattle"},
            {1562360478LL, 3683013312LL, 1215581239LL, 495693931LL, 0LL, 122169575929114LL, 0, 1, 3397136LL, "Test2",
             "Test2", "", "Temple of Brickbattle"},
            {1558346258LL, 3682819116LL, 1215581239LL, 495693931LL, 0LL, 129925775360834LL, 0, 1, 3397136LL, "Test1",
             "Test1", "", "Temple of Brickbattle"},
            {1342955005LL, 3667152545LL, 1215581239LL, 495693931LL, 0LL, 87947515455359LL, 0, 1, 3397136LL,
             "Map Voting", "Map Voting", "Purchase this gamepass to earn the ability to vote for the next round's map.",
             "Temple of Brickbattle"},
            {976806268LL, 2663508173LL, 1215581239LL, 495693931LL, 0LL, 82591487758438LL, 0, 1, 3397136LL,
             "Autumn Cape", "Autumn Cape", "This cape was available during the Thanksgiving 2024 Update for 250 Robux.",
             "Temple of Brickbattle"},
            {976176207LL, 2663508152LL, 1215581239LL, 495693931LL, 0LL, 113813333493450LL, 0, 1, 3397136LL,
             "Autumn Theme", "Autumn Theme",
             "This theme was available during the Thanksgiving 2024 Update for 50 Robux.", "Temple of Brickbattle"},
            {953569239LL, 2603179850LL, 1215581239LL, 495693931LL, 0LL, 108241082048504LL, 0, 1, 3397136LL,
             "Witch Cape", "Witch Cape", "This cape was available during the Halloween 2024 Update for 250 Robux.",
             "Temple of Brickbattle"},
            {4438853LL, 208566214LL, 1215581239LL, 495693931LL, 0LL, 1693549896LL, 0, 1, 3397136LL, "N/A", "N/A", "N/A",
             "Temple of Brickbattle"},
            {48240LL, 82633200LL, 47324LL, 156639LL, 261LL, 108788787LL, 1, 1, 261LL, "Tip Tanker", "Tip Tanker",
             "More money than sense\?", "Shedletsky"},
            {30018LL, 82617532LL, 47324LL, 156639LL, 25LL, 103728207LL, 1, 1, 261LL, "Tip Tank", "Tip Tank",
             "Because you're so rich it doesn't even matter.", "Shedletsky"},
            {5918LL, 82593889LL, 47324LL, 156639LL, 5LL, 93066326LL, 1, 1, 261LL, "Original Tip Jar",
             "Original Tip Jar",
             "You tipped back before it was cool. You crazy hipster. Do you like SFOTH\? Leave a tip! This pass does nothing in-game.",
             "Shedletsky"},
            {1034190LL, 83254012LL, 47324LL, 156639LL, 0LL, 300304488LL, 0, 1, 261LL, "PROTEST", "PROTEST",
             "PROTEST MY OTHER GAME-BREAKING GAME PASSES BY BUYING THIS GAME PASS. #BLAMEJOHN on twitter @Shedletsky.",
             "Shedletsky"},
            {1008243LL, 83239229LL, 47324LL, 156639LL, 0LL, 297351095LL, 0, 1, 261LL, "HACK Sword Fight on the Heights",
             "HACK Sword Fight on the Heights",
             "Buy this game pass to hack Sword Fight on the Heights. Why should the exploiters have all the fun\? For all the commands you can use, see http://www.roblox.com/Forum/ShowPost.aspx\?PostID=90112184",
             "Shedletsky"},
            {1007931LL, 83239053LL, 47324LL, 156639LL, 0LL, 297362472LL, 0, 1, 261LL, "Thy Lord D4RKN3SS",
             "Thy Lord D4RKN3SS", "This game pass does absolutely n0thing. BUT IT IS SCARY", "Shedletsky"},
            {69476LL, 82650988LL, 47324LL, 156639LL, 0LL, 117443308LL, 0, 1, 261LL, "#yoloswagboat2013 Tip Jar",
             "#yoloswagboat2013 Tip Jar",
             "Kensai and Kohl didn't know they were posing for a tip jar photo. This pass does nothing. If you're reading this go play Kensai's game - http://www.roblox.com/Kohltastrophes-Realm-READ-DESC-place\?id=106820065. Do you want to sponsor the nex",
             "Shedletsky"},
            {980499LL, 83213420LL, 183364845LL, 83858907LL, 800LL, 192230439LL, 1, 1, 41163986LL, "Fly on a Cloud",
             "Fly on a Cloud",
             "FLY ON A CLOUD!! You don't even need to run you can just fly til' you reach the sun and burn up!",
             "Vurse"},
            {1891588547LL, 3611503638LL, 183364845LL, 83858907LL, 499LL, 97266634820630LL, 1, 1, 41163986LL,
             "Anime World", "Anime World", "Unlocks the \"Anime\" World.", "Vurse"},
            {849252667LL, 1914587550LL, 183364845LL, 83858907LL, 599LL, 18939232894LL, 1, 1, 41163986LL,
             "8x Egg Hatches", "8x Egg Hatches", "Hatch eight eggs at a time.", "Vurse"},
            {979843LL, 83213033LL, 183364845LL, 83858907LL, 530LL, 192235796LL, 1, 1, 41163986LL, "Gravity Coil",
             "Gravity Coil", "Immense jumping!", "Vurse"},
            {980700LL, 83213546LL, 183364845LL, 83858907LL, 170LL, 192236200LL, 1, 1, 41163986LL, "Speed Coil",
             "Speed Coil", "Immense speed!", "Vurse"},
            {4599289LL, 263803594LL, 183364845LL, 83858907LL, 999LL, 1880101243LL, 1, 1, 41163986LL, "FINAL DESTINY",
             "FINAL DESTINY", "Unlocks the Final Destiny world from the top of the winners room", "Vurse"},
            {849446279LL, 1910122479LL, 183364845LL, 83858907LL, 279LL, 18939131340LL, 1, 1, 41163986LL,
             "3x Egg Hatches", "3x Egg Hatches", "Hatch three eggs at a time.", "Vurse"},
            {892953032LL, 1910127472LL, 183364845LL, 83858907LL, 99LL, 18953071276LL, 1, 1, 41163986LL, "2x Luck",
             "2x Luck", "Grants 2x pet hatching luck.", "Vurse"},
            {798164730LL, 1818478859LL, 183364845LL, 83858907LL, 599LL, 17323218126LL, 1, 1, 41163986LL, "VIP", "VIP",
             "Gain access to exclusive event rewards and VIP chat tag.", "Vurse"},
            {989943LL, 83219155LL, 183364845LL, 83858907LL, 170LL, 1507823513LL, 1, 1, 41163986LL, "Retro Levelpack",
             "Retro Levelpack",
             "Unlock a bunch of epic Mario levels! Buy this so that you can venture through the mario Speed Run levels!",
             "Vurse"},
            {980684LL, 83213540LL, 183364845LL, 83858907LL, 55LL, 192231483LL, 1, 1, 41163986LL, "Fire Effect!",
             "Fire Effect!",
             "Be set aflame with an eternal blaze of intense fire! (It really has a nice effect when you run ye\?)",
             "Vurse"},
            {980005LL, 83213124LL, 183364845LL, 83858907LL, 50LL, 192233252LL, 1, 1, 41163986LL, "Sparkles Effect",
             "Sparkles Effect", "Become consumed by sparkles as you run!", "Vurse"},
            {892580607LL, 1910128132LL, 183364845LL, 83858907LL, 0LL, 18953161270LL, 0, 1, 41163986LL, "4x Ultra Luck",
             "4x Ultra Luck", "Grants 4x pet hatching luck.", "Vurse"},
            {892864067LL, 1910127836LL, 183364845LL, 83858907LL, 0LL, 18953139366LL, 0, 1, 41163986LL, "3x Super Luck",
             "3x Super Luck", "Grants 3x pet hatching luck.", "Vurse"},
            {998831LL, 83224579LL, 183364845LL, 83858907LL, 0LL, 196100088LL, 0, 1, 41163986LL, "Christmas Grenade",
             "Christmas Grenade", "BOOM!! Christmas CARNAGE!!", "Vurse"},
            {998426LL, 83224321LL, 183364845LL, 83858907LL, 0LL, 196099659LL, 0, 1, 41163986LL, "Flying Sleigh",
             "Flying Sleigh", "Just like Santa! Try not to drop presents by accident~", "Vurse"},
            {980408LL, 83213359LL, 183364845LL, 83858907LL, 0LL, 822888045LL, 0, 1, 41163986LL, "8 Bit LevelPack",
             "8 Bit LevelPack", "Buying this unlocks the 8 Bit levelpack for Speed Run 4", "Vurse"},
            {979899LL, 83213067LL, 183364845LL, 83858907LL, 0LL, 192229074LL, 0, 0, 41163986LL, "-", "-", "-", "Vurse"},
            {545458LL, 82959119LL, 183364845LL, 83858907LL, 0LL, 250165519LL, 0, 1, 41163986LL,
             "Speed Coil (this went on sale by itself\?)", "Speed Coil (this went on sale by itself\?)",
             "Zoom by fast It's a blast Don't be last", "Vurse"},
            {545451LL, 82959114LL, 183364845LL, 83858907LL, 0LL, 250165331LL, 0, 1, 41163986LL,
             "Fire Effect (this went on sale by itself\?)", "Fire Effect (this went on sale by itself\?)",
             "Be set afire No pants for hire Liar liar", "Vurse"},
            {545450LL, 82959113LL, 183364845LL, 83858907LL, 0LL, 250165186LL, 0, 1, 41163986LL,
             "Gravity Coil (this went on sale by itself\?)", "Gravity Coil (this went on sale by itself\?)",
             "Low gravity Hardly reality This is insanity", "Vurse"},
            {545447LL, 82959109LL, 183364845LL, 83858907LL, 0LL, 250164749LL, 0, 1, 41163986LL,
             "Sparkles Effect (this went on sale by itself\?)", "Sparkles Effect (this went on sale by itself\?)",
             "Sparkle and shine Don't cry or whine Everything's all fine", "Vurse"},
            {543873LL, 82958166LL, 183364845LL, 83858907LL, 0LL, 250164631LL, 0, 1, 41163986LL,
             "Fly on a Cloud (this went on sale by itself\?)", "Fly on a Cloud (this went on sale by itself\?)",
             "Fly up high Like a pie In the sky", "Vurse"},
            {2345754LL, 84021545LL, 32990482LL, 16600266LL, 150LL, 635489644LL, 1, 1, 247535LL, "Unlimited Map Choice",
             "Unlimited Map Choice", "Choose as many maps as you want!", "Crazyblox"},
            {2345646LL, 84021475LL, 32990482LL, 16600266LL, 350LL, 634545321LL, 1, 1, 247535LL, "Permanent Extra Life",
             "Permanent Extra Life", "Always have an Extra Life when playing in Multiplayer!", "Crazyblox"},
            {1701578LL, 83665013LL, 32990482LL, 16600266LL, 300LL, 563974830LL, 1, 1, 247535LL,
             "Priority [Bypass Full]", "Priority [Bypass Full]", "Get access to every lift even if they're full!",
             "Crazyblox"},
            {721239LL, 83062169LL, 32990482LL, 16600266LL, 45LL, 179997713LL, 1, 1, 247535LL, "Theme Colors",
             "Theme Colors",
             "(Use this pass by going into the Options.) This Gamepass allows you to change the Flooding Waters around you into Lava, Acid and more! It also changes the look for your Menus to the same color!",
             "Crazyblox"},
            {159503LL, 82725867LL, 32990482LL, 16600266LL, 30LL, 202994090LL, 1, 1, 247535LL, "Custom Taunt",
             "Custom Taunt",
             "Enable Custom Taunts for your character! This enables any sound you choose to play for up to 6 seconds.",
             "Crazyblox"},
            {58176LL, 82641327LL, 32990482LL, 16600266LL, 40LL, 113061409LL, 1, 1, 247535LL, "Point Booster",
             "Point Booster",
             "Multiply your points at the end of each round by 1.5! Great for trying to get the Rainbow Fire.",
             "Crazyblox"},
            {56537LL, 82639900LL, 32990482LL, 16600266LL, 50LL, 113059710LL, 1, 1, 247535LL, "Flood Sword",
             "Flood Sword",
             "With this Flood Sword, you'll be able to slice and dice other players harmlessly, or Fight against others in the Flood Gauntlet and perform DYNAMIC ENTRIES!",
             "Crazyblox"},
            {26831LL, 82614879LL, 32990482LL, 16600266LL, 100LL, 122759920LL, 1, 1, 247535LL,
             "*Optional* Unlock Extreme", "*Optional* Unlock Extreme",
             "For those who don't have 10 wins yet would like to experience Extreme Mode. Its expensive to encourage players to obtain 10 wins, but there as an option anyway.",
             "Crazyblox"},
            {2060250LL, 83860051LL, 4723932LL, 568284LL, 20LL, 707228691LL, 1, 1, 450120LL, "Overflame", "Overflame",
             "A trusty companion that comes swooping in when you need it!By purchasing this pass, you will receive a dragon tool when you spawn into the game. Using the tool will spawn a dragon that will watch over you. If your health drops below 40%, he",
             "Exeplex"},
            {319546LL, 82822707LL, 4723932LL,
             568284LL, 10LL, 163845542LL, 1, 1, 450120LL, "Telamon Pet", "Telamon Pet", "*Requires level 3 to use* *May need to re-join the game if bought in-game or while in game* Telamon is the first pet to be featured in Undead Nation! He's a tiny guy, but can be deadly with his fried chicken. Telamon fights any type of zomb",
             "Exeplex"},
            {103622LL, 82690337LL, 4723932LL, 568284LL, 15LL, 121214615LL, 1, 1, 450120LL, "Chainsaw Access",
             "Chainsaw Access",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass --------------------------------------------- This is most likely the FINAL",
             "Exeplex"},
            {102077LL, 82688969LL, 4723932LL, 568284LL, 4LL, 120556007LL, 1, 1, 450120LL, "Spider Drones Access",
             "Spider Drones Access",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass ----------------------------------------------------- These guys are small ",
             "Exeplex"},
            {101911LL, 82688874LL, 4723932LL, 568284LL, 1LL, 120610414LL, 1, 1, 450120LL, "Shark Launcher Access",
             "Shark Launcher Access",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass ----------------------------------------- Always wanted to shoot something ",
             "Exeplex"},
            {101685LL, 82688510LL, 4723932LL, 568284LL, 10LL, 119972340LL, 1, 1, 450120LL, "Flamethrower Access",
             "Flamethrower Access",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass ___________________________ It does not Hurt The Lava Boss/ Fire Zombies. I",
             "Exeplex"},
            {100926LL, 82687856LL, 4723932LL, 568284LL, 2LL, 120110056LL, 1, 1, 450120LL, "Frying Pan Access",
             "Frying Pan Access",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass ______________________________ Once you bash a zombie with this... They wil",
             "Exeplex"},
            {73067LL, 82653979LL, 4723932LL, 568284LL, 1LL, 118136011LL, 1, 1, 450120LL, "Katana Pass", "Katana Pass",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass _____________________ The Katana Is Way Stronger then the Sword! It has a F",
             "Exeplex"},
            {71931LL, 82653046LL, 4723932LL, 568284LL, 3LL, 118172393LL, 1, 1, 450120LL, "Health Boost", "Health Boost",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass _____________________ Need More Health\? Drink This and You will Re-gain Hea",
             "Exeplex"},
            {71470LL, 82652685LL, 4723932LL, 568284LL, 35LL, 118121447LL, 1, 1, 450120LL, "Chaingun Access",
             "Chaingun Access",
             "* Requires Level 8 To Use * How to enable/use Game Passes: 1: Buy Below 2: Join the game 3: Click \"Create Class\" 4: Click Game Passes. 5: Select purchased game Pass _____________________ (Singing) Giggity Giggity Giggity On tho's Zombies Ni",
             "Exeplex"},
            {1477699689LL, 3408952673LL, 18164449LL, 29676957LL, 720LL, 98761437288258LL, 1, 1, 581376LL,
             "[20% OFF] 16YO VIP (Charge-Up Weapons)", "[20% OFF] 16YO VIP (Charge-Up Weapons)",
             "Original Price: 900 Thanks for supporting. Base wars 16 Years Anniversary VIP Package including: Weapons: - FX-Abyss - Charge-Up Revolver ( Found at 'Revolver' Category ) Has extremely high damage and range, surpassing even the em500c, but ",
             "d4rk886's Studio"},
            {919930613LL, 1931993080LL, 18164449LL, 29676957LL, 400LL, 139745575918850LL, 1, 1, 581376LL,
             "[20% OFF] 15YO VIP (Special Rifle)", "[20% OFF] 15YO VIP (Special Rifle)",
             "Original Price: 500 Base wars 15 Years Anniversary VIP Package including: Weapons: - Graviton Mode 1: Charge Firing mode, explode on impact Mode 2: 2 Burst firing mode, Hitting both 2 bursts will increase target damage taken for 3 seconds. ",
             "d4rk886's Studio"},
            {257879747LL, 1647417727LL, 18164449LL, 29676957LL, 800LL, 14821271046LL, 1, 1, 581376LL,
             "[20% Off] 14YO VIP (Special Weapon Package)", "[20% Off] 14YO VIP (Special Weapon Package)",
             "Original Price: 1000 Thanks for supporting. Base wars 14 Years Anniversary VIP Package including: Weapons: - The 14th LMG Effect: On Hit, gain a stack. At 14 stacks, deal increased damage and heal yourself per hit Can deal damage to Vehicle",
             "d4rk886's Studio"},
            {85780419LL, 1314871527LL, 18164449LL, 29676957LL, 320LL, 129135113516604LL, 1, 1, 581376LL,
             "[20% Off] 13YO (Unique Weapon)", "[20% Off] 13YO (Unique Weapon)",
             "Original Price: 400 Thanks for supporting. Base wars 13 Years Anniversary VIP Package including: Weapons: - 13YO Fireworks (Weapon Type: Grenade Launcher) Create multi bomblets that explode shortly after the firework rocket explode. *There ",
             "d4rk886's Studio"},
            {22893876LL, 1207366045LL, 18164449LL, 29676957LL, 480LL, 121674978185303LL, 1, 1, 581376LL,
             "[20% Off] 12YO (Unique Weapons Package)", "[20% Off] 12YO (Unique Weapons Package)",
             "Original Price: 600 Thanks for supporting. Base wars 12 Years Anniversary VIP Package including: Weapons: - Merc (Revolvers), a Fan Fire Revolver - Blacklight (Sniper Rifle), 3 Burst Sniper Rifle *There are no refund. All sales are final.",
             "d4rk886's Studio"},
            {11941690LL, 1092959405LL, 18164449LL, 29676957LL, 880LL, 127083771881309LL, 1, 1, 581376LL,
             "[20% Off] 11YO (Unique Equipment Package)", "[20% Off] 11YO (Unique Equipment Package)",
             "Original Price: 1100 Thanks for supporting. Base wars 11 Years Anniversary VIP Package including: Weapons: Resentment Vigilance - Spin Up LMG Resentment - LMG Armor - Tactical Shield Suit Shielded Armor Suit with higher mobility *There are ",
             "d4rk886's Studio"},
            {8916112LL,
             972618068LL, 18164449LL, 29676957LL, 429LL, 4880766323LL, 1, 1, 581376LL, "Easter VIP", "Easter VIP", "You can buy this game pass during Easter. You will still have access to the items after the event end. You can test this Game Pass on Test Server, Test before purchase. Weapon: 'Eggplosive Easter' (Grenade Launcher, Deal DoT damage, Can be ",
             "d4rk886's Studio"},
            {7185040LL, 770825729LL, 18164449LL, 29676957LL, 640LL, 138453372372123LL, 1, 1, 581376LL,
             "[20% Off] 10YO VIP (Unique Weapon Package)", "[20% Off] 10YO VIP (Unique Weapon Package)",
             "Original Price: 800 Thanks for supporting. Base wars 10 Years Anniversary VIP Package including: Weapons: VTJX-12 - (Auto) Shotgun - Underbarrel Rocket, - Ammo Type Switch (Scatter pellets or HEAP) Ultisaw - Melee, Decent DPS *There are no ",
             "d4rk886's Studio"},
            {5164253LL, 386851003LL, 18164449LL, 29676957LL, 400LL, 72468831413085LL, 1, 1, 581376LL,
             "[20% Off] 9YO VIP (Special Weapon Package)", "[20% Off] 9YO VIP (Special Weapon Package)",
             "Original Price: 500 Thanks for supporting. Base wars 9 Years Anniversary VIP Package including: 1. Crossbow EX (Fire faster and switch bolts faster than standard one.) Normal Bolt: Able to one shot kill Personnel when headshot. If your targ",
             "d4rk886's Studio"},
            {3358203LL, 110712803LL, 18164449LL, 29676957LL, 571LL, 2522503762LL, 1, 1, 581376LL,
             "[20% Off!] Halloween Game Pass", "[20% Off!] Halloween Game Pass",
             "Original Price: 714 Package including: - UPG30-Halloween (Found in Utility Slot, Grenade Launcher) - Arbalest Crossbow - Halloween Armor ( It acts like Anti-Explode Suit but it is in Halloween theme. ) - Assassin Armor Wraith ( Assassin Arm",
             "d4rk886's Studio"},
            {3190463LL, 101345233LL, 18164449LL, 29676957LL, 400LL, 129480058729322LL, 1, 1, 581376LL,
             "[20% Off] 8YO-IV", "[20% Off] 8YO-IV",
             "Original Price: 500 Happy 8 Year-Old for Base wars. Thanks for supporting. This will allow me to spend more time on developing this game. 8YO VIP-IV is a package including: DKSG-13 (Category: Pump Shotguns) DKSMG-24 (Category: SMGs) DKP-13 ",
             "d4rk886's Studio"},
            {3190462LL, 101345214LL, 18164449LL, 29676957LL, 400LL, 72182399262862LL, 1, 1, 581376LL,
             "[20% Off] 8YO-III", "[20% Off] 8YO-III",
             "Original Price: 500 Happy 8 Year-Old for Base wars. Thanks for supporting. This will allow me to spend more time on developing this game. 8YO VIP-III is a package including: DKSR-51 (Category: AR and Carbines), Has underbarrel grenade launc",
             "d4rk886's Studio"},
            {3190460LL, 101345078LL, 18164449LL, 29676957LL, 240LL, 88963331856924LL, 1, 1, 581376LL,
             "[20% Off] 8YO-II", "[20% Off] 8YO-II",
             "Original Price: 300 Happy 8 Year-Old for Base wars. Thanks for supporting. This will allow me to spend more time on developing this game. 8YO VIP-II is a package including: M16 MKII (Category: AR and Carbines) Sniper MKII (Category: Sniper ",
             "d4rk886's Studio"},
            {3190456LL, 101344986LL, 18164449LL, 29676957LL, 160LL, 117666102136659LL, 1, 1, 581376LL,
             "[20% Off] 8YO-I", "[20% Off] 8YO-I",
             "Original Price: 200 Happy 8 Year-Old for Base wars. Thanks for supporting. This will allow me to spend more time on developing this game. 8YO VIP-I is a package including: Shotgun MKII (Category: Shotguns) Pistol MKII (Category: Pistols) MP",
             "d4rk886's Studio"},
            {1838547LL, 83728257LL, 18164449LL, 29676957LL, 429LL, 583748979LL, 1, 1, 581376LL, "Christmas Game Pass",
             "Christmas Game Pass",
             "You can buy this game pass during 12/12 - 01/23. You will still have access to the Snow Cannon after the event end. You can test this Game Pass on Test Server, Test before purchase. Weapon: Snow Cannon (Toy Weapon, Can be found on Pistols C",
             "d4rk886's Studio"},
            {1407195LL, 83482989LL, 18164449LL, 29676957LL, 960LL, 129770424251029LL, 1, 1, 581376LL,
             "[20% Off] 7YOVIP (BW 7YO Weapon Package)", "[20% Off] 7YOVIP (BW 7YO Weapon Package)",
             "Original Price: 1200 You can test this VIP on Test Server, Test before purchase. 7YO VIP is a weapon package including: 1. Reaper-X - a Plasma SMG - High Mag. Size - Low spreading when firing full auto. - Decent CQC weapon. *Doesn't drop on",
             "d4rk886's Studio"},
            {1215289LL, 83363840LL, 18164449LL, 29676957LL, 1680LL, 96617853389192LL, 1, 1, 581376LL,
             "[20% Off] Extreme VIP - (BW 6YO Weapons Package)", "[20% Off] Extreme VIP - (BW 6YO Weapons Package)",
             "Original Price: 2100 This is Base wars 6th Year VIP. You can test this VIP on Test Server, Test before purchase. Thanks for supporting. This will allow me to spend more time on developing this game. Extreme VIP is a package including: Armor",
             "d4rk886's Studio"},
            {665260LL, 83030122LL, 18164449LL, 29676957LL, 960LL, 74385696798425LL, 1, 1, 581376LL,
             "[20% Off] Epic VIP (BW 5YO Weapons Package)", "[20% Off] Epic VIP (BW 5YO Weapons Package)",
             "Original Price: 1200 You can test this VIP on Test Server, Test before purchase. Thanks for supporting. This will allow me to spend more time on developing this game. Main Benefits: Unlock special Equipment. Stack with your loadouts. (Doesn",
             "d4rk886's Studio"},
            {99878LL, 82687040LL, 18164449LL, 29676957LL, 120LL, 139344177828963LL, 1, 1, 581376LL,
             "[20% Off] Common VIP (-250 Score Req)", "[20% Off] Common VIP (-250 Score Req)",
             "Original Price: 150 Thanks for supporting. This will allow me to spend more time on developing this game. Main Benefits: 1. 250 Battle Scores discounts for unlocking weapons, Effect Stack with Special VIP. *If you have the old VIP t-shirts,",
             "d4rk886's Studio"},
            {91408LL, 82679341LL, 18164449LL, 29676957LL, 800LL, 82715624947685LL, 1, 1, 581376LL,
             "[20% Off] Special VIP (Cheaper weapons)", "[20% Off] Special VIP (Cheaper weapons)",
             "Original Price: 1000 Thanks for supporting. This will allow me to spend more time on developing this game. Main Benefits: 1. 25% Battle Score discounts for unlocking weapons. (Example: BWSR1-Flame will cost 93750 Battle Score instead of 125",
             "d4rk886's Studio"},
            {90832LL, 82678883LL, 18164449LL, 29676957LL, 240LL, 109009948754471LL, 1, 1, 581376LL,
             "[20% Off] Mega VIP (Extra C.Points Gain)", "[20% Off] Mega VIP (Extra C.Points Gain)",
             "Original Price: 300 Thanks for supporting. This will allow me to spend more time on developing this game. Main Benefits: +10% Extra Contribution Points gain. (except when It is a Spawn Kill.) *If you have the old VIP t-shirts, you don't hav",
             "d4rk886's Studio"},
            {1838952LL, 3613985904LL, 18164449LL, 29676957LL, 0LL, 583749647LL, 0, 1, 581376LL,
             "Christmas Limited Game Pass", "Christmas Limited Game Pass", "", "d4rk886's Studio"},
            {1838951LL, 3613985901LL, 18164449LL, 29676957LL, 0LL, 583749514LL, 0, 1, 581376LL,
             "Christmas Limited Game Pass", "Christmas Limited Game Pass", "", "d4rk886's Studio"},
            {1838949LL, 3613985899LL, 18164449LL, 29676957LL, 0LL, 583749415LL, 0, 1, 581376LL,
             "Christmas Limited Game Pass", "Christmas Limited Game Pass", "", "d4rk886's Studio"},
            {1838948LL, 3613985897LL, 18164449LL, 29676957LL, 0LL, 583749172LL, 0, 1, 581376LL,
             "Christmas Limited Game Pass", "Christmas Limited Game Pass", "", "d4rk886's Studio"},
            {1838926LL, 3613985885LL, 18164449LL, 29676957LL, 0LL, 583750880LL, 0, 1, 581376LL,
             "Christmas Limited Game Pass", "Christmas Limited Game Pass", "", "d4rk886's Studio"},
            {1837963LL, 3613985192LL, 18164449LL, 29676957LL, 0LL, 583751407LL, 0, 1, 581376LL,
             "Christmas Limited Game Pass", "Christmas Limited Game Pass", "", "d4rk886's Studio"},
            {91709LL, 82679609LL, 18164449LL, 29676957LL, 0LL, 14057939319LL, 0, 1, 581376LL,
             "Uber VIP (Weapons Package)", "Uber VIP (Weapons Package)",
             "Original Price: 642 (549) Thanks for supporting. This will allow me to spend more time on developing this game. Main Benefits: Unlock Uber-named equipment in Customize loadouts. 1. ^Uber Armour - 1300 Health, 16 WalkSpeed (Normal WalkSpeed)",
             "d4rk886's Studio"},
            {47913LL, 82632953LL,
             18164449LL, 29676957LL, 0LL, 132030723LL, 0, 1, 581376LL, "Stats Reset Access", "Stats Reset Access", "For the player who really really want to reset stats, You have to buy this game pass to make sure that you are going to reset your stats. This game pass will give unlimited times of access to reset your stats at any time.",
             "d4rk886's Studio"},
            {1961432LL, 83804887LL, 70501379LL, 26216381LL, 0LL, 434415411LL, 0, 1, 3483236LL, "Zombie Minimap",
             "Zombie Minimap",
             "Gives a minimap that shows approximately where zombies and survivors are. Useful for finding that one last survivor hiding behind a dumpster. Was 200 R$",
             "Merely Studios"},
            {1960614LL, 83804382LL, 70501379LL, 26216381LL, 0LL, 434415072LL, 0, 1, 3483236LL, "Beta Tester Gun",
             "Beta Tester Gun",
             "Don't buy if you were a beta tester for Trade Hangout, you get this gun for free! Useful for pulverizing zombies. Was 150 R$",
             "Merely Studios"},
            {112208LL, 82697869LL, 70501379LL, 26216381LL, 0LL, 198255843LL, 0, 1, 3483236LL, "Purple Balloon",
             "Purple Balloon",
             "After many months of development, our helium scientists have released this balloon. It floats 20% higher than Blue balloon.",
             "Merely Studios"},
            {40619LL, 82626585LL, 70501379LL, 26216381LL, 0LL, 106029395LL, 0, 1, 3483236LL, "Apartment", "Apartment",
             "Allows you to rent a private apartment in Trade Hangout. Buying this is like burning a $100 bill just to show that you can. You got class, bro.",
             "Merely Studios"},
            {3277LL, 82585420LL, 70501379LL, 26216381LL, 0LL, 92992640LL, 0, 1, 3483236LL, "Blue Balloon",
             "Blue Balloon", "Gives you a nifty blue balloon.", "Merely Studios"},
            {7944640LL, 945698555LL, 13822889LL, 2471084LL, 720LL, 4578666910LL, 1, 1, 1320922LL, "Super Blueprints",
             "Super Blueprints",
             "Tired of all the effort of building\? Super blueprints will let you fill any blueprint instantly with only one tiny unit of wood.",
             "Defaultio"},
            {7944692LL, 945698549LL, 13822889LL, 2471084LL, 220LL, 4578688433LL, 1, 1, 1320922LL, "Super Bridge",
             "Super Bridge", "Bring the bridge down for free every time\?\? For double the amount of time\?\?\?\? Yup.",
             "Defaultio"},
            {7944713LL, 945698553LL, 13822889LL, 2471084LL, 390LL, 4578697376LL, 1, 1, 1320922LL, "Super Hoove",
             "Super Hoove", "Don't tell anybody but maybe Hoove won't notice you haven't bought a ferry ticket\?\?\?",
             "Defaultio"},
            {1952835LL, 83799443LL, 4214419LL, 1080539LL, 50LL, 432088287LL, 1, 1, 655039LL, "Radio", "Radio",
             "This allows you to play your own music in game with the song id. Only You Can Hear It!", "ROBLOX619"},
            {1952535LL, 83799269LL, 4214419LL, 1080539LL, 100LL, 431807373LL, 1, 1, 655039LL, "Vip Pass", "Vip Pass",
             "This is VIP for Building With Friends!", "ROBLOX619"},
            {1952430LL, 3614033236LL, 4214419LL, 1080539LL, 0LL, 431917660LL, 0, 1, 655039LL, "TEST", "TEST", "",
             "ROBLOX619"},
            {29340LL, 82616979LL, 19762318LL, 23227722LL, 100LL, 124463635LL, 1, 1, 4026907LL, "Regular VIP",
             "Regular VIP",
             "Gives 25 walkspeed, Gives access to Advanced shop and a shop that does not remove your points when bought item.",
             "Randy_Moss"},
            {29322LL, 82616965LL, 19762318LL, 23227722LL, 100LL, 124579684LL, 1, 1, 4026907LL, "Ro-torcycle (ON SALE)",
             "Ro-torcycle (ON SALE)", "If you buy this gamepass it gives you a ro-torcycle.", "Randy_Moss"},
            {29314LL, 82616960LL, 19762318LL, 23227722LL, 75LL, 124480810LL, 1, 1, 4026907LL, "Staff Of The Woodlands",
             "Staff Of The Woodlands",
             "It gives you the staff of the woodlands in game to sneak past the person who is IT.", "Randy_Moss"},
            {14892LL, 82604786LL, 19762318LL, 23227722LL, 0LL, 98337741LL, 0, 1, 4026907LL, "Tips", "Tips", "Thanks!",
             "Randy_Moss"},
            {175965LL, 82735498LL, 203159941LL, 93250182LL, 10LL, 204166840LL, 1, 1, 56892348LL, "Chat Voice",
             "Chat Voice", "Get access to chat voice! NOTE: WAIT FOR A NEW SERVER FOR THIS TO WORK!", "Vasok"},
            {175864LL, 82735436LL, 203159941LL, 93250182LL, 5LL, 204172588LL, 1, 1, 56892348LL, "Tips", "Tips",
             "Thanks :D", "Vasok"},
            {166109LL, 82729675LL, 203159941LL, 93250182LL, 0LL, 203614709LL, 0, 1, 56892348LL, "Mini VIP", "Mini VIP",
             "For those who can't afford the other vips", "Vasok"},
            {163967LL, 82728410LL, 203159941LL, 93250182LL, 0LL, 203367764LL, 0, 1, 56892348LL, "Epic VIP", "Epic VIP",
             ".", "Vasok"},
            {163940LL, 82728394LL, 203159941LL, 93250182LL, 0LL, 203367575LL, 0, 1, 56892348LL, "Mega VIP", "Mega VIP",
             ".", "Vasok"},
            {163130LL, 82727906LL, 203159941LL, 93250182LL, 0LL, 203367118LL, 0, 1, 56892348LL, "VIP", "VIP", ".",
             "Vasok"},
            {60455LL, 82643226LL, 135455510LL, 62562583LL, 10LL, 0LL, 1, 1, 0LL, "Tip$", "Tip$", "", "asimo3089"},
            {77071LL, 3613265905LL, 140758744LL, 65538071LL, 0LL, 0LL, 0, 1, 0LL, "Tips", "Tips", "", "Urbanize"},
            {349445LL, 82841014LL, 226682729LL, 98485253LL, 25LL, 0LL, 1, 1, 0LL, "Egg Launcher", "Egg Launcher", "",
             "Maximum_ADHD"},
            {349360LL, 82840959LL, 226682729LL, 98485253LL, 25LL, 0LL, 1, 1, 0LL, "Egg Tracker", "Egg Tracker", "",
             "Maximum_ADHD"},
            {349167LL, 82840849LL, 226682729LL, 98485253LL, 30LL, 0LL, 1, 1, 0LL, "Rare Egg Compass",
             "Rare Egg Compass", "", "Maximum_ADHD"},
            {349035LL, 82840760LL, 226682729LL, 98485253LL, 15LL, 0LL, 1, 1, 0LL, "Fabergé Cloner", "Fabergé Cloner",
             "", "Maximum_ADHD"},
            {348293LL, 82840340LL, 226682729LL, 98485253LL, 10LL, 0LL, 1, 1, 0LL, "Basic Egg Compass",
             "Basic Egg Compass", "", "Maximum_ADHD"},
            {54439LL, 82638092LL, 19138343LL, 25581624LL, 7LL, 0LL, 1, 1, 0LL, "Humble Tip", "Humble Tip", "",
             "asimo3089"},
};

static int compat_ensure_gamepass_schema(compat_state *st) {
	if (!st || !st->pg) return -1;
	pthread_mutex_lock(&st->pg_init_mu);
	if (st->gamepass_schema_ready) {
		pthread_mutex_unlock(&st->pg_init_mu);
		return 0;
	}
	static const char *const STMTS[] = {
	    "CREATE TABLE IF NOT EXISTS roblox_market_balances (account_id BIGINT PRIMARY KEY CHECK (account_id > 0),"
	    "balance_units BIGINT NOT NULL DEFAULT 0 CHECK (balance_units >= 0),"
	    "updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW());",
	    "CREATE TABLE IF NOT EXISTS roblox_gamepasses ("
	    "pass_id BIGINT PRIMARY KEY,"
	    "product_id BIGINT NOT NULL DEFAULT 0,"
	    "place_id BIGINT NOT NULL,"
	    "universe_id BIGINT NOT NULL,"
	    "name TEXT NOT NULL,"
	    "display_name TEXT NOT NULL,"
	    "description TEXT NOT NULL DEFAULT '',"
	    "price_robux BIGINT NOT NULL DEFAULT 0 CHECK (price_robux >= 0),"
	    "icon_url TEXT NOT NULL DEFAULT '',"
	    "icon_asset_id BIGINT NOT NULL DEFAULT 0,"
	    "is_for_sale BOOLEAN NOT NULL DEFAULT TRUE,"
	    "seller_name TEXT NOT NULL DEFAULT '',"
	    "seller_id BIGINT NOT NULL DEFAULT 0);",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_gamepasses_place ON roblox_gamepasses (place_id);",
	    "CREATE INDEX IF NOT EXISTS idx_roblox_gamepasses_universe ON roblox_gamepasses (universe_id);",
	    "CREATE TABLE IF NOT EXISTS roblox_gamepass_ownership ("
	    "account_id BIGINT NOT NULL CHECK (account_id > 0),"
	    "pass_id BIGINT NOT NULL,"
	    "purchased_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),"
	    "PRIMARY KEY (account_id, pass_id));",
	};
	int ok = 1;
	for (size_t i = 0; ok && i < sizeof(STMTS) / sizeof(STMTS[0]); i++) {
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(st->pg, STMTS[i], 0, NULL, &res) != 0) ok = 0;
		compat_pg_result_free(&res);
	}
	for (size_t i = 0; ok && i < sizeof(GP_SEED) / sizeof(GP_SEED[0]); i++) {
		const compat_gp_seed *g = &GP_SEED[i];
		char id_s[24], prod_s[24], place_s[24], uni_s[24], price_s[24], asset_s[24], sale_s[8], seller_s[24], icon[64];
		snprintf(id_s, sizeof(id_s), "%" PRId64, g->id);
		snprintf(prod_s, sizeof(prod_s), "%" PRId64, g->product_id);
		snprintf(place_s, sizeof(place_s), "%" PRId64, g->place_id);
		snprintf(uni_s, sizeof(uni_s), "%" PRId64, g->universe_id);
		snprintf(price_s, sizeof(price_s), "%" PRId64, g->price);
		snprintf(asset_s, sizeof(asset_s), "%" PRId64, g->icon_asset);
		snprintf(sale_s, sizeof(sale_s), "%s", g->for_sale ? "true" : "false");
		snprintf(seller_s, sizeof(seller_s), "%" PRId64, g->seller_id);
		if (g->has_icon)
			snprintf(icon, sizeof(icon), "/thumbs/passes/%" PRId64 ".png", g->id);
		else
			icon[0] = '\0';
		const char *p[13] = {id_s,    prod_s, place_s, uni_s,  g->name,   g->display, g->desc,
		                     price_s, icon,   asset_s, sale_s, g->seller, seller_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(
		        st->pg,
		        "INSERT INTO roblox_gamepasses (pass_id, product_id, place_id, universe_id, name, display_name, "
		        "description, price_robux, icon_url, icon_asset_id, is_for_sale, seller_name, seller_id) "
		        "VALUES ($1::bigint, $2::bigint, $3::bigint, $4::bigint, $5, $6, $7, $8::bigint, $9, "
		        "$10::bigint, $11::boolean, $12, $13::bigint) ON CONFLICT (pass_id) DO NOTHING",
		        13, p, &res) != 0)
			ok = 0;
		compat_pg_result_free(&res);
	}
	if (ok) st->gamepass_schema_ready = 1;
	pthread_mutex_unlock(&st->pg_init_mu);
	return ok ? 0 : -1;
}

static int handle_game_passes(compat_state *st, const hw_app_http_req *req, int64_t game_id, hw_app_http_resp *resp,
                              int is_head) {
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[");
	if (rc == 0 && st->pg && compat_ensure_gamepass_schema(st) == 0) {
		hw_roblox_account_session sess;
		memset(&sess, 0, sizeof(sess));
		int64_t acct = (compat_lookup_session(st, req, &sess) && sess.account_id > 0) ? sess.account_id : 0;
		char gid_s[24], acct_s[24];
		snprintf(gid_s, sizeof(gid_s), "%" PRId64, game_id);
		snprintf(acct_s, sizeof(acct_s), "%" PRId64, acct);
		const char *params[2] = {gid_s, acct_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(st->pg,
		                   "SELECT p.pass_id::text, p.product_id::text, p.name, p.display_name, p.description, "
		                   "p.price_robux::text, p.icon_url, p.is_for_sale::text, p.seller_name, p.seller_id::text, "
		                   "(o.account_id IS NOT NULL)::text, p.icon_asset_id::text "
		                   "FROM roblox_gamepasses p LEFT JOIN roblox_gamepass_ownership o "
		                   "ON o.pass_id = p.pass_id AND o.account_id = $2::bigint "
		                   "WHERE p.place_id = $1::bigint OR p.universe_id = $1::bigint ORDER BY p.pass_id",
		                   2, params, &res) == 0) {
			for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
				const hw_app_pg_row *r = &res.rows[i];
				if (r->col_count < 12) continue;
				int for_sale = (r->cols[7] && r->cols[7][0] == 't');
				int owned = (r->cols[10] && r->cols[10][0] == 't');
				char abs_icon[512];
				compat_abs_thumb_url(req, r->cols[6], abs_icon, sizeof(abs_icon));
				if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
					rc = -1;
					break;
				}
				if (buf_printf(&b, "{\"id\":%s,\"name\":", r->cols[0] ? r->cols[0] : "0") != 0 ||
				    buf_json_str_empty(&b, r->cols[2]) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
				    buf_json_str_empty(&b, r->cols[3]) != 0 || buf_puts(&b, ",\"description\":") != 0 ||
				    buf_json_str_empty(&b, r->cols[4]) != 0 ||
				    buf_printf(
				        &b, ",\"productId\":%s,\"price\":%s,\"isForSale\":%s,\"isOwned\":%s,\"iconImageAssetId\":%s,",
				        r->cols[1] ? r->cols[1] : "0", for_sale && r->cols[5] ? r->cols[5] : "null",
				        for_sale ? "true" : "false", owned ? "true" : "false", r->cols[11] ? r->cols[11] : "0") != 0 ||
				    buf_puts(&b, "\"iconUrl\":") != 0 || buf_json_str_empty(&b, abs_icon) != 0 ||
				    buf_puts(&b, ",\"sellerName\":") != 0 || buf_json_str_empty(&b, r->cols[8]) != 0 ||
				    buf_printf(&b, ",\"sellerId\":%s}", r->cols[9] ? r->cols[9] : "0") != 0) {
					rc = -1;
					break;
				}
			}
		}
		compat_pg_result_free(&res);
	}
	if (rc == 0 && buf_puts(&b, "]}") == 0)
		rc = resp_send_json(resp, 200, &b, is_head);
	else
		rc = -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_gamepass_is_owned(compat_state *st, int64_t uid, int64_t pass_id, hw_app_http_resp *resp,
                                    int is_head) {
	int owned = 0;
	if (st->pg && uid > 0 && compat_ensure_gamepass_schema(st) == 0) {
		char u_s[24], p_s[24];
		snprintf(u_s, sizeof(u_s), "%" PRId64, uid);
		snprintf(p_s, sizeof(p_s), "%" PRId64, pass_id);
		const char *params[2] = {u_s, p_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		if (compat_pg_exec(
		        st->pg,
		        "SELECT 1 FROM roblox_gamepass_ownership WHERE account_id = $1::bigint AND pass_id = $2::bigint", 2,
		        params, &res) == 0 &&
		    res.row_count > 0)
			owned = 1;
		compat_pg_result_free(&res);
	}
	return resp_send_static_json(resp, 200, owned ? "true" : "false", is_head);
}

static int handle_gamepass_purchase(compat_state *st, const hw_app_http_req *req, int64_t pass_id,
                                    hw_app_http_resp *resp, int is_head) {
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	if (!compat_lookup_session(st, req, &sess) || sess.account_id <= 0) {
		return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 1, 0, NULL,
		                              is_head);
	}
	if (sess.is_guest) {
		return resp_send_roblox_error(resp, 403, 0, "Claim your account to purchase game passes.", 0, 0, NULL, is_head);
	}
	if (!st->pg || compat_ensure_gamepass_schema(st) != 0 || !st->pg->ops || !st->pg->ops->acquire_conn ||
	    !st->pg->ops->release_conn) {
		return resp_send_roblox_error(resp, 503, 0, "Database unavailable.", 0, 0, NULL, is_head);
	}
	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) return resp_send_roblox_error(resp, 503, 0, "Database connection busy.", 0, 0, NULL, is_head);
	hw_app_pg_result tx;
	memset(&tx, 0, sizeof(tx));
	if (compat_pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &tx) != 0) {
		compat_pg_result_free(&tx);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_send_roblox_error(resp, 500, 0, "Failed to start purchase.", 0, 0, NULL, is_head);
	}
	compat_pg_result_free(&tx);

	char pid_s[24], aid_s[24];
	snprintf(pid_s, sizeof(pid_s), "%" PRId64, pass_id);
	snprintf(aid_s, sizeof(aid_s), "%" PRId64, sess.account_id);
	const char *lp[1] = {pid_s};
	hw_app_pg_result pr;
	memset(&pr, 0, sizeof(pr));
	if (compat_pg_exec_conn(
	        st->pg, conn,
	        "SELECT pass_id::text, price_robux::text, is_for_sale::text FROM roblox_gamepasses "
	        "WHERE pass_id = $1::bigint OR product_id = $1::bigint ORDER BY (pass_id = $1::bigint) DESC LIMIT 1",
	        1, lp, &pr) != 0 ||
	    pr.row_count == 0) {
		compat_pg_result_free(&pr);
		compat_tx_rollback(st->pg, conn);
		return resp_send_roblox_error(resp, 404, 0, "Game pass not found.", 0, 0, NULL, is_head);
	}
	char real_id_s[24];
	snprintf(real_id_s, sizeof(real_id_s), "%s", pr.rows[0].cols[0] ? pr.rows[0].cols[0] : "0");
	int64_t price = pr.rows[0].cols[1] ? strtoll(pr.rows[0].cols[1], NULL, 10) : 0;
	int for_sale = (pr.rows[0].cols[2] && pr.rows[0].cols[2][0] == 't');
	compat_pg_result_free(&pr);
	if (!for_sale) {
		compat_tx_rollback(st->pg, conn);
		return resp_send_roblox_error(resp, 400, 0, "This game pass is not for sale.", 0, 0, NULL, is_head);
	}

	const char *op[2] = {aid_s, real_id_s};
	hw_app_pg_result ir;
	memset(&ir, 0, sizeof(ir));
	if (compat_pg_exec_conn(
	        st->pg, conn,
	        "INSERT INTO roblox_gamepass_ownership (account_id, pass_id) VALUES ($1::bigint, $2::bigint) "
	        "ON CONFLICT DO NOTHING RETURNING pass_id::text",
	        2, op, &ir) != 0) {
		compat_pg_result_free(&ir);
		compat_tx_rollback(st->pg, conn);
		return resp_send_roblox_error(resp, 500, 0, "Failed to record purchase.", 0, 0, NULL, is_head);
	}
	int inserted = ir.row_count > 0;
	compat_pg_result_free(&ir);
	if (!inserted) {
		compat_tx_rollback(st->pg, conn);
		char out[128];
		snprintf(out, sizeof(out), "{\"purchased\":false,\"alreadyOwned\":true,\"passId\":%s}", real_id_s);
		return resp_send_static_json(resp, 200, out, is_head);
	}

	char price_s[24], bal_s[32] = "0";
	snprintf(price_s, sizeof(price_s), "%" PRId64, price);
	const char *dp[2] = {price_s, aid_s};
	hw_app_pg_result dr;
	memset(&dr, 0, sizeof(dr));
	if (price > 0) {
		if (compat_pg_exec_conn(st->pg, conn,
		                        "UPDATE roblox_market_balances SET balance_units = balance_units - $1::bigint, "
		                        "updated_at = NOW() WHERE account_id = $2::bigint AND balance_units >= $1::bigint "
		                        "RETURNING balance_units::text",
		                        2, dp, &dr) != 0 ||
		    dr.row_count == 0) {
			int failed = (dr.row_count == 0);
			compat_pg_result_free(&dr);
			compat_tx_rollback(st->pg, conn);
			if (failed)
				return resp_send_roblox_error(resp, 402, 0, "You do not have enough Robux to purchase this.", 0, 0,
				                              NULL, is_head);
			return resp_send_roblox_error(resp, 500, 0, "Failed to debit Robux.", 0, 0, NULL, is_head);
		}
		if (dr.rows[0].cols[0]) snprintf(bal_s, sizeof(bal_s), "%s", dr.rows[0].cols[0]);
		compat_pg_result_free(&dr);
	} else {
		const char *bp[1] = {aid_s};
		if (compat_pg_exec_conn(st->pg, conn,
		                        "SELECT balance_units::text FROM roblox_market_balances WHERE account_id = $1::bigint",
		                        1, bp, &dr) == 0 &&
		    dr.row_count > 0 && dr.rows[0].cols[0])
			snprintf(bal_s, sizeof(bal_s), "%s", dr.rows[0].cols[0]);
		compat_pg_result_free(&dr);
	}
	hw_app_pg_result cm;
	memset(&cm, 0, sizeof(cm));
	int crc = compat_pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &cm);
	compat_pg_result_free(&cm);
	st->pg->ops->release_conn(st->pg->impl, conn);
	if (crc != 0) return resp_send_roblox_error(resp, 500, 0, "Failed to commit purchase.", 0, 0, NULL, is_head);
	char out[160];
	snprintf(out, sizeof(out), "{\"purchased\":true,\"passId\":%s,\"newBalance\":%s}", real_id_s, bal_s);
	return resp_send_static_json(resp, 200, out, is_head);
}

static size_t compat_discord_curl_write_cb(const char *ptr, size_t size, size_t nmemb, void *ud) {
	hw_buf *b = (hw_buf *)ud;
	if (nmemb > 0 && size > SIZE_MAX / nmemb) return 0;
	size_t add = size * nmemb;
	if (add > 65536 || b->len > 65536 - add) return 0;
	if (hw_buf_append(b, ptr, add) != 0) return 0;
	return add;
}

static int compat_load_sym(void *dl, const char *name, void *out) {
	void *sym = hw_sys_dlsym(dl, name);
	if (!sym) return -1;
	memcpy(out, &sym, sizeof(sym));
	return 0;
}

// Returns: 1 = member (HTTP 200), 0 = not in guild (HTTP 404), -1 = check unavailable/error, 2 = no bot token
// configured.
static int compat_check_discord_guild_member(const char *discord_user_id) {
	const char *token = getenv("COMMUNITY_DISCORD_BOT_TOKEN");
	if (!token || !token[0]) token = getenv("DISCORD_BOT_TOKEN");
	if (!token || !token[0]) return 2;
	if (!discord_user_id || !discord_user_id[0]) return 0;
	for (const char *p = discord_user_id; *p; p++) {
		if (!(*p >= '0' && *p <= '9')) return 0;
	}

	struct curl_slist;
	typedef void *(*fn_init)(void);
	typedef void (*fn_cleanup)(void *);
	typedef int (*fn_setopt)(void *, int, ...);
	typedef int (*fn_perform)(void *);
	typedef int (*fn_getinfo)(void *, int, ...);
	typedef struct curl_slist *(*fn_slist_append)(struct curl_slist *, const char *);
	typedef void (*fn_slist_free)(struct curl_slist *);

	void *dl = hw_sys_dlopen("libcurl.so.4");
	if (!dl) dl = hw_sys_dlopen("libcurl.so");
	if (!dl) return -1;

	fn_init easy_init = NULL;
	fn_cleanup easy_cleanup = NULL;
	fn_setopt easy_setopt = NULL;
	fn_perform easy_perform = NULL;
	fn_getinfo easy_getinfo = NULL;
	fn_slist_append slist_append = NULL;
	fn_slist_free slist_free = NULL;

	if (compat_load_sym(dl, "curl_easy_init", &easy_init) != 0 ||
	    compat_load_sym(dl, "curl_easy_cleanup", &easy_cleanup) != 0 ||
	    compat_load_sym(dl, "curl_easy_setopt", &easy_setopt) != 0 ||
	    compat_load_sym(dl, "curl_easy_perform", &easy_perform) != 0 ||
	    compat_load_sym(dl, "curl_easy_getinfo", &easy_getinfo) != 0 ||
	    compat_load_sym(dl, "curl_slist_append", &slist_append) != 0 ||
	    compat_load_sym(dl, "curl_slist_free_all", &slist_free) != 0) {
		hw_sys_dlclose(dl);
		return -1;
	}

	void *eh = easy_init();
	if (!eh) {
		hw_sys_dlclose(dl);
		return -1;
	}

	char url[256];
	snprintf(url, sizeof(url), "https://discord.com/api/v10/guilds/" FRACITAL_DISCORD_GUILD_ID "/members/%s",
	         discord_user_id);
	char auth_hdr[512];
	snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bot %s", token);

	struct curl_slist *hdrs = NULL;
	hdrs = slist_append(hdrs, "Accept: application/json");
	hdrs = slist_append(hdrs, auth_hdr);
	hdrs = slist_append(hdrs, "User-Agent: holyWisp-Roblox/1.0");

	hw_buf body;
	hw_buf_init(&body);
	easy_setopt(eh, GIVEAWAY_CURLOPT_URL, url);
	easy_setopt(eh, GIVEAWAY_CURLOPT_HTTPHEADER, hdrs);
	easy_setopt(eh, GIVEAWAY_CURLOPT_WRITEFUNCTION, compat_discord_curl_write_cb);
	easy_setopt(eh, GIVEAWAY_CURLOPT_WRITEDATA, &body);
	easy_setopt(eh, GIVEAWAY_CURLOPT_FOLLOWLOCATION, 0L);
	easy_setopt(eh, GIVEAWAY_CURLOPT_TIMEOUT, 8L);
	easy_setopt(eh, GIVEAWAY_CURLOPT_SSL_VERIFYPEER, 1L);
	easy_setopt(eh, GIVEAWAY_CURLOPT_SSL_VERIFYHOST, 2L);

	int rc = easy_perform(eh);
	long status = 0;
	if (rc == 0) easy_getinfo(eh, GIVEAWAY_CURLINFO_RESPONSE_CODE, &status);

	hw_buf_free(&body);
	slist_free(hdrs);
	easy_cleanup(eh);
	hw_sys_dlclose(dl);
	// Clear auth header buffer immediately.
	memset(auth_hdr, 0, sizeof(auth_hdr));

	if (rc != 0) return -1;
	if (status == 200) return 1;
	if (status == 404) return 0;
	return -1;
}

static int vip_append_permissions_json(compat_state *st, int64_t vip_id, int friends_allowed, hw_buf *b) {
	int rc = buf_printf(b, "{\"clanAllowed\":false,\"enemyClanId\":null,\"friendsAllowed\":%s,\"users\":[",
	                    friends_allowed ? "true" : "false");
	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, vip_id);
	const char *params[1] = {id_s};
	hw_app_pg_result mres;
	memset(&mres, 0, sizeof(mres));
	if (rc == 0 && compat_pg_exec(st->pg,
	                              "SELECT m.user_id::text, COALESCE(a.username, 'Player' || m.user_id::text), "
	                              "COALESCE(a.display_name, a.username, 'Player' || m.user_id::text) "
	                              "FROM roblox_vip_server_members m "
	                              "LEFT JOIN roblox_accounts a ON a.id = m.user_id "
	                              "WHERE m.vip_server_id = $1::bigint "
	                              "ORDER BY m.created_at ASC, m.user_id ASC",
	                              1, params, &mres) == 0) {
		for (size_t i = 0; rc == 0 && i < mres.row_count; i++) {
			const hw_app_pg_row *r = &mres.rows[i];
			if (r->col_count < 3) continue;
			if (i > 0) rc = buf_puts(b, ",");
			int64_t uid = r->cols[0] ? strtoll(r->cols[0], NULL, 10) : 0;
			if (rc == 0) rc = buf_printf(b, "{\"id\":%" PRId64 ",\"name\":", uid);
			if (rc == 0) rc = buf_json_str_empty(b, r->cols[1] ? r->cols[1] : "");
			if (rc == 0) rc = buf_puts(b, ",\"displayName\":");
			if (rc == 0) rc = buf_json_str_empty(b, r->cols[2] ? r->cols[2] : "");
			if (rc == 0) rc = buf_puts(b, "}");
		}
	}
	compat_pg_result_free(&mres);
	if (rc == 0) rc = buf_puts(b, "]}");
	return rc;
}

static int vip_build_server_json(compat_state *st, const hw_app_pg_row *r, hw_buf *b) {
	if (!r || r->col_count < 11) return -1;
	int64_t vip_id = r->cols[0] ? strtoll(r->cols[0], NULL, 10) : 0;
	int64_t univ_id = r->cols[1] ? strtoll(r->cols[1], NULL, 10) : 0;
	int64_t place_id = r->cols[2] ? strtoll(r->cols[2], NULL, 10) : 0;
	int64_t owner_id = r->cols[3] ? strtoll(r->cols[3], NULL, 10) : 0;
	const char *name = r->cols[4] ? r->cols[4] : "Private Server";
	const char *join_code = r->cols[5] ? r->cols[5] : "";
	int active = (r->cols[6] && (r->cols[6][0] == 't' || r->cols[6][0] == '1'));
	int friends_allowed = (r->cols[7] && (r->cols[7][0] == 't' || r->cols[7][0] == '1'));
	int sub_active = (r->cols[8] && (r->cols[8][0] == 't' || r->cols[8][0] == '1'));
	int64_t sub_price = r->cols[9] ? strtoll(r->cols[9], NULL, 10) : 0;
	const char *exp_iso = r->cols[10] ? r->cols[10] : "";

	char owner_name[64];
	char owner_disp[64];
	compat_user ou;
	pthread_rwlock_rdlock(&st->lock);
	resolve_user_locked(st, owner_id, &ou);
	pthread_rwlock_unlock(&st->lock);
	snprintf(owner_name, sizeof(owner_name), "%s", ou.name);
	snprintf(owner_disp, sizeof(owner_disp), "%s", ou.display_name);

	char game_title[128];
	compat_game g;
	find_or_synth_game(FALLBACK_GAMES, sizeof(FALLBACK_GAMES) / sizeof(FALLBACK_GAMES[0]), place_id, &g);
	if (g.title[0]) {
		snprintf(game_title, sizeof(game_title), "%s", g.title);
	} else {
		snprintf(game_title, sizeof(game_title), "Experience #%" PRId64, place_id);
	}

	char link[256];
	snprintf(link, sizeof(link), "/games/%" PRId64 "?privateServerLinkCode=%s", place_id, join_code);

	int rc = buf_printf(b, "{\"id\":%" PRId64 ",\"name\":", vip_id);
	if (rc == 0) rc = buf_json_str_empty(b, name);
	if (rc == 0) rc = buf_printf(b, ",\"game\":{\"id\":%" PRId64 ",\"name\":", univ_id);
	if (rc == 0) rc = buf_json_str_empty(b, game_title);
	if (rc == 0) rc = buf_printf(b, ",\"rootPlace\":{\"id\":%" PRId64 "}}", place_id);
	if (rc == 0) rc = buf_printf(b, ",\"owner\":{\"id\":%" PRId64 ",\"name\":", owner_id);
	if (rc == 0) rc = buf_json_str_empty(b, owner_name);
	if (rc == 0) rc = buf_puts(b, ",\"displayName\":");
	if (rc == 0) rc = buf_json_str_empty(b, owner_disp);
	if (rc == 0) rc = buf_puts(b, "},\"joinCode\":");
	if (rc == 0) rc = buf_json_str_empty(b, join_code);
	if (rc == 0) rc = buf_puts(b, ",\"link\":");
	if (rc == 0) rc = buf_json_str_empty(b, link);
	if (rc == 0) rc = buf_printf(b, ",\"active\":%s,\"permissions\":", active ? "true" : "false");
	if (rc == 0) rc = vip_append_permissions_json(st, vip_id, friends_allowed, b);
	if (rc == 0) {
		rc = buf_printf(
		    b, ",\"subscription\":{\"active\":%s,\"expired\":false,\"expirationDate\":", sub_active ? "true" : "false");
	}
	if (rc == 0) rc = buf_json_str_empty(b, exp_iso);
	if (rc == 0) {
		rc = buf_printf(b,
		                ",\"price\":%" PRId64 ",\"canRenew\":true,\"hasInsufficientFunds\":false,"
		                "\"hasRecurringProfile\":true,\"hasPriceChanged\":false}}",
		                sub_price);
	}
	return rc;
}

static int vip_fetch_and_send(compat_state *st, int64_t vip_id, int status, hw_app_http_resp *resp, int is_head) {
	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, vip_id);
	const char *params[1] = {id_s};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int qrc = compat_pg_exec(
	    st->pg,
	    "SELECT id::text, universe_id::text, place_id::text, owner_id::text, name, join_code, "
	    "active::text, friends_allowed::text, subscription_active::text, subscription_price::text, "
	    "to_char(expiration_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	    "FROM roblox_vip_servers WHERE id = $1::bigint",
	    1, params, &res);
	if (qrc != 0 || res.row_count == 0) {
		compat_pg_result_free(&res);
		return resp_send_roblox_error(resp, 404, 1, "Private server not found.", 0, 0, NULL, is_head);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = vip_build_server_json(st, &res.rows[0], &b);
	compat_pg_result_free(&res);
	rc = (rc == 0) ? resp_send_json(resp, status, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_vip_server_create(compat_state *st, int64_t universe_id, const hw_app_http_req *req,
                                    hw_app_http_resp *resp, int is_head) {
	if (universe_id <= 0) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid universe ID.", 0, 0, NULL, is_head);
	}
	if (compat_ensure_vip_schema(st) != 0) {
		return resp_send_roblox_error(resp, 503, 0, "Database unavailable.", 0, 0, NULL, is_head);
	}
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess)) {
		return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 0, 0, NULL,
		                              is_head);
	}
	if (sess.is_guest) {
		return resp_send_static_json(
		    resp, 403,
		    "{\"ok\":false,\"error\":\"claim_required\",\"message\":\"Claim your account to create a private server.\"}",
		    is_head);
	}

	const char *body = req->body ? (const char *)req->body : "";
	size_t blen = req->body_len;
	char name[96];
	char idem[96];
	int64_t expected_price = 0;
	name[0] = idem[0] = '\0';
	json_extract_str(body, blen, "name", name, sizeof(name));
	json_extract_str(body, blen, "idempotencyKey", idem, sizeof(idem));
	json_extract_i64(body, blen, "expectedPrice", &expected_price);
	if (expected_price < 0) expected_price = 0;
	if (!name[0]) {
		snprintf(name, sizeof(name), "%s's Private Server", sess.username[0] ? sess.username : "Player");
	}
	if (strlen(name) > 50) name[50] = '\0';

	if (idem[0]) {
		char oid_s[32];
		snprintf(oid_s, sizeof(oid_s), "%" PRId64, sess.account_id);
		const char *cp[2] = {oid_s, idem};
		hw_app_pg_result chk;
		memset(&chk, 0, sizeof(chk));
		if (compat_pg_exec(
		        st->pg, "SELECT id::text FROM roblox_vip_servers WHERE owner_id = $1::bigint AND idempotency_key = $2",
		        2, cp, &chk) == 0 &&
		    chk.row_count > 0 && chk.rows[0].cols[0]) {
			int64_t existing_id = strtoll(chk.rows[0].cols[0], NULL, 10);
			compat_pg_result_free(&chk);
			return vip_fetch_and_send(st, existing_id, 200, resp, is_head);
		}
		compat_pg_result_free(&chk);
	}

	int64_t place_id = universe_id;
	compat_game g;
	find_or_synth_game(FALLBACK_GAMES, sizeof(FALLBACK_GAMES) / sizeof(FALLBACK_GAMES[0]), universe_id, &g);
	if (g.place_id > 0) place_id = g.place_id;

	char join_code[40];
	compat_gen_hex_token(join_code, 16);

	char univ_s[32], place_s[32], owner_s[32], price_s[32];
	snprintf(univ_s, sizeof(univ_s), "%" PRId64, universe_id);
	snprintf(place_s, sizeof(place_s), "%" PRId64, place_id);
	snprintf(owner_s, sizeof(owner_s), "%" PRId64, sess.account_id);
	snprintf(price_s, sizeof(price_s), "%" PRId64, expected_price);
	const char *ins_p[7] = {univ_s, place_s, owner_s, name, join_code, price_s, idem[0] ? idem : NULL};
	hw_app_pg_result ins;
	memset(&ins, 0, sizeof(ins));
	int irc = compat_pg_exec(st->pg,
	                         "INSERT INTO roblox_vip_servers "
	                         "(universe_id, place_id, owner_id, name, join_code, subscription_price, idempotency_key) "
	                         "VALUES ($1::bigint, $2::bigint, $3::bigint, $4, $5, $6::bigint, NULLIF($7, '')) "
	                         "RETURNING id::text",
	                         7, ins_p, &ins);
	if (irc != 0 || ins.row_count == 0 || !ins.rows[0].cols[0]) {
		compat_pg_result_free(&ins);
		return resp_send_roblox_error(resp, 500, 0, "Failed to create private server.", 0, 0, NULL, is_head);
	}
	int64_t vip_id = strtoll(ins.rows[0].cols[0], NULL, 10);
	compat_pg_result_free(&ins);
	return vip_fetch_and_send(st, vip_id, 200, resp, is_head);
}

static int vip_check_owner(compat_state *st, int64_t vip_id, const hw_app_http_req *req,
                           hw_roblox_account_session *sess_out, hw_app_http_resp *resp, int is_head) {
	if (vip_id <= 0) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid private server ID.", 0, 0, NULL, is_head);
	}
	if (compat_ensure_vip_schema(st) != 0) {
		return resp_send_roblox_error(resp, 503, 0, "Database unavailable.", 0, 0, NULL, is_head);
	}
	if (!compat_lookup_session(st, req, sess_out)) {
		return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 0, 0, NULL,
		                              is_head);
	}
	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, vip_id);
	const char *params[1] = {id_s};
	hw_app_pg_result chk;
	memset(&chk, 0, sizeof(chk));
	int qrc = compat_pg_exec(st->pg, "SELECT owner_id::text FROM roblox_vip_servers WHERE id = $1::bigint", 1, params,
	                         &chk);
	if (qrc != 0 || chk.row_count == 0 || !chk.rows[0].cols[0]) {
		compat_pg_result_free(&chk);
		return resp_send_roblox_error(resp, 404, 1, "Private server not found.", 0, 0, NULL, is_head);
	}
	int64_t owner_id = strtoll(chk.rows[0].cols[0], NULL, 10);
	compat_pg_result_free(&chk);
	if (owner_id != sess_out->account_id && !sess_out->is_admin) {
		return resp_send_roblox_error(resp, 403, 0, "You do not have permission to manage this private server.", 0, 0,
		                              NULL, is_head);
	}
	return 0;
}

static int handle_vip_server_get(compat_state *st, int64_t vip_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                 int is_head) {
	hw_roblox_account_session sess;
	int err = vip_check_owner(st, vip_id, req, &sess, resp, is_head);
	if (err != 0) return err;
	return vip_fetch_and_send(st, vip_id, 200, resp, is_head);
}

static int handle_vip_server_patch(compat_state *st, int64_t vip_id, const hw_app_http_req *req, hw_app_http_resp *resp,
                                   int is_head) {
	hw_roblox_account_session sess;
	int err = vip_check_owner(st, vip_id, req, &sess, resp, is_head);
	if (err != 0) return err;

	const char *body = req->body ? (const char *)req->body : "";
	size_t blen = req->body_len;
	char name[80];
	name[0] = '\0';
	int has_name = json_extract_str(body, blen, "name", name, sizeof(name));
	int active = 0;
	int has_active = compat_json_extract_bool(body, blen, "active", &active);
	int new_code = 0;
	int has_new_code = compat_json_extract_bool(body, blen, "newJoinCode", &new_code);

	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, vip_id);

	if (has_name) {
		if (!name[0]) {
			return resp_send_roblox_error(resp, 400, 1, "Private server name cannot be empty.", 0, 0, NULL, is_head);
		}
		if (strlen(name) > 50) name[50] = '\0';
		const char *p[2] = {name, id_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(
		    st->pg, "UPDATE roblox_vip_servers SET name = $1, updated_at = NOW() WHERE id = $2::bigint", 2, p, &res);
		compat_pg_result_free(&res);
	}
	if (has_active) {
		const char *p[2] = {active ? "true" : "false", id_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(
		    st->pg, "UPDATE roblox_vip_servers SET active = $1::boolean, updated_at = NOW() WHERE id = $2::bigint", 2,
		    p, &res);
		compat_pg_result_free(&res);
	}
	if (has_new_code && new_code) {
		char code[40];
		compat_gen_hex_token(code, 16);
		const char *p[2] = {code, id_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(st->pg,
		                     "UPDATE roblox_vip_servers SET join_code = $1, updated_at = NOW() WHERE id = $2::bigint",
		                     2, p, &res);
		compat_pg_result_free(&res);
	}
	return vip_fetch_and_send(st, vip_id, 200, resp, is_head);
}

static int handle_vip_server_permissions(compat_state *st, int64_t vip_id, const hw_app_http_req *req,
                                         hw_app_http_resp *resp, int is_head) {
	hw_roblox_account_session sess;
	int err = vip_check_owner(st, vip_id, req, &sess, resp, is_head);
	if (err != 0) return err;

	const char *body = req->body ? (const char *)req->body : "";
	size_t blen = req->body_len;
	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, vip_id);

	int friends_allowed = 0;
	if (compat_json_extract_bool(body, blen, "friendsAllowed", &friends_allowed)) {
		const char *p[2] = {friends_allowed ? "true" : "false", id_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(
		    st->pg,
		    "UPDATE roblox_vip_servers SET friends_allowed = $1::boolean, updated_at = NOW() WHERE id = $2::bigint", 2,
		    p, &res);
		compat_pg_result_free(&res);
	}

	int64_t add_ids[64];
	size_t add_n = json_extract_i64_array(body, blen, "usersToAdd", add_ids, 64);
	for (size_t i = 0; i < add_n; i++) {
		char uid_s[32];
		snprintf(uid_s, sizeof(uid_s), "%" PRId64, add_ids[i]);
		const char *p[2] = {id_s, uid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(
		    st->pg,
		    "INSERT INTO roblox_vip_server_members (vip_server_id, user_id) VALUES ($1::bigint, $2::bigint) "
		    "ON CONFLICT DO NOTHING",
		    2, p, &res);
		compat_pg_result_free(&res);
	}

	int64_t rem_ids[64];
	size_t rem_n = json_extract_i64_array(body, blen, "usersToRemove", rem_ids, 64);
	for (size_t i = 0; i < rem_n; i++) {
		char uid_s[32];
		snprintf(uid_s, sizeof(uid_s), "%" PRId64, rem_ids[i]);
		const char *p[2] = {id_s, uid_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(
		    st->pg, "DELETE FROM roblox_vip_server_members WHERE vip_server_id = $1::bigint AND user_id = $2::bigint",
		    2, p, &res);
		compat_pg_result_free(&res);
	}

	const char *qp[1] = {id_s};
	hw_app_pg_result fres;
	memset(&fres, 0, sizeof(fres));
	int cur_friends = 0;
	if (compat_pg_exec(st->pg, "SELECT friends_allowed::text FROM roblox_vip_servers WHERE id = $1::bigint", 1, qp,
	                   &fres) == 0 &&
	    fres.row_count > 0 && fres.rows[0].cols[0]) {
		cur_friends = (fres.rows[0].cols[0][0] == 't' || fres.rows[0].cols[0][0] == '1');
	}
	compat_pg_result_free(&fres);

	hw_buf b;
	hw_buf_init(&b);
	int rc = vip_append_permissions_json(st, vip_id, cur_friends, &b);
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_vip_server_subscription(compat_state *st, int64_t vip_id, const hw_app_http_req *req,
                                          hw_app_http_resp *resp, int is_head) {
	hw_roblox_account_session sess;
	int err = vip_check_owner(st, vip_id, req, &sess, resp, is_head);
	if (err != 0) return err;

	const char *body = req->body ? (const char *)req->body : "";
	size_t blen = req->body_len;
	int sub_active = 1;
	int has_active = compat_json_extract_bool(body, blen, "active", &sub_active);
	int64_t price = -1;
	json_extract_i64(body, blen, "price", &price);

	char id_s[32];
	snprintf(id_s, sizeof(id_s), "%" PRId64, vip_id);
	if (has_active) {
		const char *p[2] = {sub_active ? "true" : "false", id_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(
		    st->pg,
		    "UPDATE roblox_vip_servers SET subscription_active = $1::boolean, updated_at = NOW() WHERE id = $2::bigint",
		    2, p, &res);
		compat_pg_result_free(&res);
	}
	if (price >= 0) {
		char price_s[32];
		snprintf(price_s, sizeof(price_s), "%" PRId64, price);
		const char *p[2] = {price_s, id_s};
		hw_app_pg_result res;
		memset(&res, 0, sizeof(res));
		(void)compat_pg_exec(
		    st->pg,
		    "UPDATE roblox_vip_servers SET subscription_price = $1::bigint, updated_at = NOW() WHERE id = $2::bigint",
		    2, p, &res);
		compat_pg_result_free(&res);
	}

	const char *qp[1] = {id_s};
	hw_app_pg_result sres;
	memset(&sres, 0, sizeof(sres));
	int qrc = compat_pg_exec(st->pg,
	                         "SELECT subscription_active::text, subscription_price::text, "
	                         "to_char(expiration_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	                         "FROM roblox_vip_servers WHERE id = $1::bigint",
	                         1, qp, &sres);
	if (qrc != 0 || sres.row_count == 0) {
		compat_pg_result_free(&sres);
		return resp_send_roblox_error(resp, 404, 1, "Private server not found.", 0, 0, NULL, is_head);
	}
	int active_now = (sres.rows[0].cols[0] && (sres.rows[0].cols[0][0] == 't' || sres.rows[0].cols[0][0] == '1'));
	int64_t price_now = sres.rows[0].cols[1] ? strtoll(sres.rows[0].cols[1], NULL, 10) : 0;
	const char *exp_iso = sres.rows[0].cols[2] ? sres.rows[0].cols[2] : "";
	compat_pg_result_free(&sres);

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b, "{\"active\":%s,\"expired\":false,\"expirationDate\":", active_now ? "true" : "false");
	if (rc == 0) rc = buf_json_str_empty(&b, exp_iso);
	if (rc == 0) {
		rc = buf_printf(&b,
		                ",\"price\":%" PRId64 ",\"canRenew\":true,\"hasInsufficientFunds\":false,"
		                "\"hasRecurringProfile\":true,\"hasPriceChanged\":false}",
		                price_now);
	}
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_vip_server_can_invite(int64_t user_id, hw_app_http_resp *resp, int is_head) {
	if (user_id <= 0) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid user ID.", 0, 0, NULL, is_head);
	}
	return resp_send_static_json(resp, 200, "{\"canInvite\":true}", is_head);
}

static int handle_game_instance_shutdown(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                         int is_head) {
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess)) {
		return resp_send_roblox_error(resp, 401, 0, "Authorization has been denied for this request.", 0, 0, NULL,
		                              is_head);
	}
	int64_t vip_id = 0;
	if (req->body && req->body_len > 0) {
		json_extract_i64((const char *)req->body, req->body_len, "privateServerId", &vip_id);
	}
	if (vip_id > 0) {
		int err = vip_check_owner(st, vip_id, req, &sess, resp, is_head);
		if (err != 0) return err;
	}
	return resp_send_static_json(resp, 200, "{\"ok\":true}", is_head);
}

static int handle_game_servers_vip(compat_state *st, int64_t place_id, const hw_app_http_req *req,
                                   hw_app_http_resp *resp, int is_head) {
	hw_roblox_account_session sess;
	int authed = compat_lookup_session(st, req, &sess);
	if (!authed || !st->pg || compat_ensure_vip_schema(st) != 0) {
		return resp_send_static_json(resp, 200, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[]}",
		                             is_head);
	}
	char place_s[32], owner_s[32];
	snprintf(place_s, sizeof(place_s), "%" PRId64, place_id);
	snprintf(owner_s, sizeof(owner_s), "%" PRId64, sess.account_id);
	const char *params[3] = {place_s, owner_s, sess.is_admin ? "true" : "false"};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int qrc = compat_pg_exec(
	    st->pg,
	    "SELECT id::text, universe_id::text, place_id::text, owner_id::text, name, join_code, "
	    "active::text, friends_allowed::text, subscription_active::text, subscription_price::text, "
	    "to_char(expiration_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') "
	    "FROM roblox_vip_servers "
	    "WHERE place_id = $1::bigint AND (owner_id = $2::bigint OR $3::boolean) "
	    "ORDER BY created_at DESC, id DESC LIMIT 25",
	    3, params, &res);
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"previousPageCursor\":null,\"nextPageCursor\":null,\"data\":[");
	if (qrc == 0) {
		for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
			if (i > 0) rc = buf_puts(&b, ",");
			if (rc == 0) rc = vip_build_server_json(st, &res.rows[i], &b);
		}
	}
	compat_pg_result_free(&res);
	if (rc == 0) rc = buf_puts(&b, "]}");
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

// ---- Giveaways & Rewards ----------------------------------------------------------------------

static int giveaway_append_row_json(hw_buf *b, const hw_app_pg_row *r) {
	if (!r || r->col_count < 14) return -1;
	int64_t id = r->cols[0] ? strtoll(r->cols[0], NULL, 10) : 0;
	const char *title = r->cols[1] ? r->cols[1] : "";
	const char *desc = r->cols[2] ? r->cols[2] : "";
	const char *rtype = r->cols[3] ? r->cols[3] : "robux";
	int64_t ramount = r->cols[4] ? strtoll(r->cols[4], NULL, 10) : 0;
	int64_t ritem_id = (r->cols[5] && r->cols[5][0]) ? strtoll(r->cols[5], NULL, 10) : 0;
	const char *ritem_name = r->cols[6] ? r->cols[6] : "";
	int req_discord = (r->cols[7] && (r->cols[7][0] == 't' || r->cols[7][0] == '1'));
	const char *guild_id = (r->cols[8] && r->cols[8][0]) ? r->cols[8] : FRACITAL_DISCORD_GUILD_ID;
	const char *status = r->cols[9] ? r->cols[9] : "active";
	int64_t winner_id = (r->cols[10] && r->cols[10][0]) ? strtoll(r->cols[10], NULL, 10) : 0;
	const char *winner_name = r->cols[11] ? r->cols[11] : "";
	const char *ends_iso = r->cols[12] ? r->cols[12] : "";
	int64_t entry_count = r->cols[13] ? strtoll(r->cols[13], NULL, 10) : 0;
	int entered = (r->col_count >= 15 && r->cols[14] && (r->cols[14][0] == 't' || r->cols[14][0] == '1'));

	int rc = buf_printf(b, "{\"id\":%" PRId64 ",\"title\":", id);
	if (rc == 0) rc = buf_json_str_empty(b, title);
	if (rc == 0) rc = buf_puts(b, ",\"description\":");
	if (rc == 0) rc = buf_json_str_empty(b, desc);
	if (rc == 0) rc = buf_puts(b, ",\"rewardType\":");
	if (rc == 0) rc = buf_json_str_empty(b, rtype);
	if (rc == 0) rc = buf_printf(b, ",\"rewardAmount\":%" PRId64 ",\"rewardItemId\":", ramount);
	if (rc == 0) {
		rc = (ritem_id > 0) ? buf_printf(b, "%" PRId64, ritem_id) : buf_puts(b, "null");
	}
	if (rc == 0) rc = buf_puts(b, ",\"rewardItemName\":");
	if (rc == 0) rc = buf_json_str_empty(b, ritem_name);
	if (rc == 0) rc = buf_printf(b, ",\"requireDiscordGuild\":%s,\"discordGuildId\":", req_discord ? "true" : "false");
	if (rc == 0) rc = buf_json_str_empty(b, guild_id);
	if (rc == 0) rc = buf_puts(b, ",\"discordGuildName\":\"" FRACITAL_DISCORD_GUILD_NAME "\",\"status\":");
	if (rc == 0) rc = buf_json_str_empty(b, status);
	if (rc == 0) {
		if (winner_id > 0) {
			rc = buf_printf(b, ",\"winner\":{\"accountId\":%" PRId64 ",\"username\":", winner_id);
			if (rc == 0) rc = buf_json_str_empty(b, winner_name);
			if (rc == 0) rc = buf_puts(b, "}");
		} else {
			rc = buf_puts(b, ",\"winner\":null");
		}
	}
	if (rc == 0) rc = buf_puts(b, ",\"endsAt\":");
	if (rc == 0) rc = ends_iso[0] ? buf_json_str_empty(b, ends_iso) : buf_puts(b, "null");
	if (rc == 0)
		rc = buf_printf(b, ",\"entryCount\":%" PRId64 ",\"entered\":%s}", entry_count, entered ? "true" : "false");
	return rc;
}

static int handle_giveaways_list(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (compat_ensure_giveaway_schema(st) != 0) {
		return resp_send_static_json(resp, 200,
		                             "{\"ok\":true,\"discordGuildId\":\"" FRACITAL_DISCORD_GUILD_ID
		                             "\",\"discordGuildName\":\"" FRACITAL_DISCORD_GUILD_NAME "\",\"giveaways\":[]}",
		                             is_head);
	}
	hw_roblox_account_session sess;
	int authed = compat_lookup_session(st, req, &sess);
	char uid_s[32];
	snprintf(uid_s, sizeof(uid_s), "%" PRId64, authed ? sess.account_id : 0);

	char filter_id[32];
	filter_id[0] = '\0';
	query_get_param(req->query, "id", filter_id, sizeof(filter_id));
	int64_t fid = filter_id[0] ? strtoll(filter_id, NULL, 10) : 0;

	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int qrc = -1;
	if (fid > 0) {
		char fid_s[32];
		snprintf(fid_s, sizeof(fid_s), "%" PRId64, fid);
		const char *p[2] = {uid_s, fid_s};
		qrc = compat_pg_exec(
		    st->pg,
		    "SELECT g.id::text, g.title, g.description, g.reward_type, g.reward_amount::text, "
		    "COALESCE(g.reward_item_id::text, ''), g.reward_item_name, g.require_discord_guild::text, "
		    "g.discord_guild_id, g.status, COALESCE(g.winner_account_id::text, ''), COALESCE(g.winner_username, ''), "
		    "COALESCE(to_char(g.ends_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), ''), "
		    "(SELECT COUNT(*)::text FROM roblox_giveaway_entries e WHERE e.giveaway_id = g.id), "
		    "EXISTS(SELECT 1 FROM roblox_giveaway_entries e WHERE e.giveaway_id = g.id AND e.account_id = $1::bigint)::text "
		    "FROM roblox_giveaways g WHERE g.id = $2::bigint",
		    2, p, &res);
	} else {
		const char *p[1] = {uid_s};
		qrc = compat_pg_exec(
		    st->pg,
		    "SELECT g.id::text, g.title, g.description, g.reward_type, g.reward_amount::text, "
		    "COALESCE(g.reward_item_id::text, ''), g.reward_item_name, g.require_discord_guild::text, "
		    "g.discord_guild_id, g.status, COALESCE(g.winner_account_id::text, ''), COALESCE(g.winner_username, ''), "
		    "COALESCE(to_char(g.ends_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), ''), "
		    "(SELECT COUNT(*)::text FROM roblox_giveaway_entries e WHERE e.giveaway_id = g.id), "
		    "EXISTS(SELECT 1 FROM roblox_giveaway_entries e WHERE e.giveaway_id = g.id AND e.account_id = $1::bigint)::text "
		    "FROM roblox_giveaways g "
		    "ORDER BY (g.status = 'active') DESC, g.created_at DESC, g.id DESC LIMIT 50",
		    1, p, &res);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"ok\":true,\"discordGuildId\":\"" FRACITAL_DISCORD_GUILD_ID
	                      "\",\"discordGuildName\":\"" FRACITAL_DISCORD_GUILD_NAME "\",\"giveaways\":[");
	if (qrc == 0) {
		for (size_t i = 0; rc == 0 && i < res.row_count; i++) {
			if (i > 0) rc = buf_puts(&b, ",");
			if (rc == 0) rc = giveaway_append_row_json(&b, &res.rows[i]);
		}
	}
	compat_pg_result_free(&res);
	if (rc == 0) rc = buf_puts(&b, "]}");
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_giveaways_create(compat_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	int holt_ok = compat_is_holt_authorized(req);
	hw_roblox_account_session sess;
	int authed = compat_lookup_session(st, req, &sess);
	if (!holt_ok && (!authed || !sess.is_admin)) {
		return resp_send_roblox_error(resp, authed ? 403 : 401, 0, "Admin or Holt authorization required.", 0, 0, NULL,
		                              is_head);
	}
	if (compat_ensure_giveaway_schema(st) != 0) {
		return resp_send_roblox_error(resp, 503, 0, "Database unavailable.", 0, 0, NULL, is_head);
	}

	const char *body = req->body ? (const char *)req->body : "";
	size_t blen = req->body_len;
	char title[160], desc[512], rtype[24], ritem_name[128], ends_at[64];
	int64_t ramount = 0, ritem_id = 0;
	int req_discord = 1;
	title[0] = desc[0] = rtype[0] = ritem_name[0] = ends_at[0] = '\0';
	json_extract_str(body, blen, "title", title, sizeof(title));
	json_extract_str(body, blen, "description", desc, sizeof(desc));
	json_extract_str(body, blen, "rewardType", rtype, sizeof(rtype));
	json_extract_i64(body, blen, "rewardAmount", &ramount);
	json_extract_i64(body, blen, "rewardItemId", &ritem_id);
	json_extract_str(body, blen, "rewardItemName", ritem_name, sizeof(ritem_name));
	json_extract_str(body, blen, "endsAt", ends_at, sizeof(ends_at));
	compat_json_extract_bool(body, blen, "requireDiscordGuild", &req_discord);

	if (!title[0]) {
		return resp_send_roblox_error(resp, 400, 1, "Giveaway title is required.", 0, 0, NULL, is_head);
	}
	if (!rtype[0]) snprintf(rtype, sizeof(rtype), "robux");
	if (strcmp(rtype, "robux") != 0 && strcmp(rtype, "tix") != 0 && strcmp(rtype, "item") != 0) {
		return resp_send_roblox_error(resp, 400, 1, "rewardType must be robux, tix, or item.", 0, 0, NULL, is_head);
	}
	if (ramount < 0) ramount = 0;

	char amount_s[32], item_id_s[32];
	snprintf(amount_s, sizeof(amount_s), "%" PRId64, ramount);
	snprintf(item_id_s, sizeof(item_id_s), "%" PRId64, ritem_id);
	const char *created_by = holt_ok ? "holt" : (sess.username[0] ? sess.username : "admin");
	const char *params[9] = {
	    title,
	    desc,
	    rtype,
	    amount_s,
	    ritem_id > 0 ? item_id_s : NULL,
	    ritem_name,
	    req_discord ? "true" : "false",
	    ends_at[0] ? ends_at : NULL,
	    created_by,
	};
	hw_app_pg_result res;
	memset(&res, 0, sizeof(res));
	int irc = compat_pg_exec(
	    st->pg,
	    "INSERT INTO roblox_giveaways "
	    "(title, description, reward_type, reward_amount, reward_item_id, reward_item_name, "
	    "require_discord_guild, ends_at, created_by) "
	    "VALUES ($1, $2, $3, $4::bigint, NULLIF($5, '')::bigint, $6, $7::boolean, NULLIF($8, '')::timestamptz, $9) "
	    "RETURNING id::text, title, description, reward_type, reward_amount::text, "
	    "COALESCE(reward_item_id::text, ''), reward_item_name, require_discord_guild::text, "
	    "discord_guild_id, status, ''::text, ''::text, "
	    "COALESCE(to_char(ends_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), ''), '0'::text, 'false'::text",
	    9, params, &res);
	if (irc != 0 || res.row_count == 0) {
		compat_pg_result_free(&res);
		return resp_send_roblox_error(resp, 500, 0, "Failed to create giveaway.", 0, 0, NULL, is_head);
	}
	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_puts(&b, "{\"ok\":true,\"giveaway\":");
	if (rc == 0) rc = giveaway_append_row_json(&b, &res.rows[0]);
	compat_pg_result_free(&res);
	if (rc == 0) rc = buf_puts(&b, "}");
	rc = (rc == 0) ? resp_send_json(resp, 201, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_giveaways_enter(compat_state *st, int64_t giveaway_id, const hw_app_http_req *req,
                                  hw_app_http_resp *resp, int is_head) {
	if (giveaway_id <= 0) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid giveaway ID.", 0, 0, NULL, is_head);
	}
	if (compat_ensure_giveaway_schema(st) != 0) {
		return resp_send_roblox_error(resp, 503, 0, "Database unavailable.", 0, 0, NULL, is_head);
	}
	hw_roblox_account_session sess;
	if (!compat_lookup_session(st, req, &sess)) {
		return resp_send_static_json(
		    resp, 401, "{\"ok\":false,\"code\":\"AUTH_REQUIRED\",\"message\":\"Sign in to enter this giveaway.\"}",
		    is_head);
	}
	if (sess.is_guest) {
		return resp_send_static_json(
		    resp, 403,
		    "{\"ok\":false,\"code\":\"GUEST_ACCOUNT_UNCLAIMED\",\"message\":\"Claim your account to enter giveaways.\"}",
		    is_head);
	}

	char gid_s[32], uid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, giveaway_id);
	snprintf(uid_s, sizeof(uid_s), "%" PRId64, sess.account_id);
	const char *gp[1] = {gid_s};
	hw_app_pg_result gres;
	memset(&gres, 0, sizeof(gres));
	if (compat_pg_exec(st->pg,
	                   "SELECT status, require_discord_guild::text, "
	                   "(ends_at IS NOT NULL AND ends_at <= NOW())::text "
	                   "FROM roblox_giveaways WHERE id = $1::bigint",
	                   1, gp, &gres) != 0 ||
	    gres.row_count == 0) {
		compat_pg_result_free(&gres);
		return resp_send_roblox_error(resp, 404, 1, "Giveaway not found.", 0, 0, NULL, is_head);
	}
	const char *gstatus = gres.rows[0].cols[0] ? gres.rows[0].cols[0] : "";
	int req_discord = (gres.rows[0].cols[1] && (gres.rows[0].cols[1][0] == 't' || gres.rows[0].cols[1][0] == '1'));
	int expired = (gres.rows[0].cols[2] && (gres.rows[0].cols[2][0] == 't' || gres.rows[0].cols[2][0] == '1'));
	int is_active = (strcmp(gstatus, "active") == 0);
	compat_pg_result_free(&gres);

	if (!is_active || expired) {
		return resp_send_static_json(
		    resp, 400,
		    "{\"ok\":false,\"code\":\"GIVEAWAY_CLOSED\",\"message\":\"This giveaway is no longer accepting entries.\"}",
		    is_head);
	}

	char discord_uid[64];
	discord_uid[0] = '\0';
	if (req_discord) {
		hw_app_pg_result cres;
		memset(&cres, 0, sizeof(cres));
		int has_col =
		    (compat_pg_exec(st->pg,
		                    "SELECT 1 FROM information_schema.columns "
		                    "WHERE table_name = 'roblox_accounts' AND column_name = 'discord_user_id' LIMIT 1",
		                    0, NULL, &cres) == 0 &&
		     cres.row_count > 0);
		compat_pg_result_free(&cres);
		if (!has_col) {
			return resp_send_static_json(resp, 403,
			                             "{\"ok\":false,\"code\":\"DISCORD_NOT_LINKED\","
			                             "\"message\":\"Link your Discord account to enter this giveaway.\","
			                             "\"discordGuildId\":\"" FRACITAL_DISCORD_GUILD_ID "\","
			                             "\"discordGuildName\":\"" FRACITAL_DISCORD_GUILD_NAME "\"}",
			                             is_head);
		}
		const char *up[1] = {uid_s};
		hw_app_pg_result dres;
		memset(&dres, 0, sizeof(dres));
		if (compat_pg_exec(st->pg, "SELECT COALESCE(discord_user_id, '') FROM roblox_accounts WHERE id = $1::bigint", 1,
		                   up, &dres) == 0 &&
		    dres.row_count > 0 && dres.rows[0].cols[0]) {
			snprintf(discord_uid, sizeof(discord_uid), "%s", dres.rows[0].cols[0]);
		}
		compat_pg_result_free(&dres);
		if (!discord_uid[0]) {
			return resp_send_static_json(
			    resp, 403,
			    "{\"ok\":false,\"code\":\"DISCORD_NOT_LINKED\","
			    "\"message\":\"Link your Discord account in Account Settings to enter this giveaway.\","
			    "\"discordGuildId\":\"" FRACITAL_DISCORD_GUILD_ID "\","
			    "\"discordGuildName\":\"" FRACITAL_DISCORD_GUILD_NAME "\"}",
			    is_head);
		}
		int member_rc = compat_check_discord_guild_member(discord_uid);
		if (member_rc == 0) {
			return resp_send_static_json(
			    resp, 403,
			    "{\"ok\":false,\"code\":\"DISCORD_NOT_IN_GUILD\","
			    "\"message\":\"Join the Fracital Services Discord server to enter this giveaway.\","
			    "\"discordGuildId\":\"" FRACITAL_DISCORD_GUILD_ID "\","
			    "\"discordGuildName\":\"" FRACITAL_DISCORD_GUILD_NAME "\"}",
			    is_head);
		}
		if (member_rc == -1) {
			return resp_send_static_json(
			    resp, 502,
			    "{\"ok\":false,\"code\":\"DISCORD_CHECK_FAILED\","
			    "\"message\":\"Could not verify Discord server membership right now. Please try again.\"}",
			    is_head);
		}
	}

	const char *ip[4] = {gid_s, uid_s, sess.username, discord_uid};
	hw_app_pg_result ires;
	memset(&ires, 0, sizeof(ires));
	int inserted = 0;
	if (compat_pg_exec(st->pg,
	                   "INSERT INTO roblox_giveaway_entries (giveaway_id, account_id, username, discord_user_id) "
	                   "VALUES ($1::bigint, $2::bigint, $3, $4) "
	                   "ON CONFLICT (giveaway_id, account_id) DO NOTHING RETURNING account_id::text",
	                   4, ip, &ires) == 0) {
		inserted = (ires.row_count > 0);
	}
	compat_pg_result_free(&ires);

	int64_t count = 0;
	hw_app_pg_result cntres;
	memset(&cntres, 0, sizeof(cntres));
	if (compat_pg_exec(st->pg, "SELECT COUNT(*)::text FROM roblox_giveaway_entries WHERE giveaway_id = $1::bigint", 1,
	                   gp, &cntres) == 0 &&
	    cntres.row_count > 0 && cntres.rows[0].cols[0]) {
		count = strtoll(cntres.rows[0].cols[0], NULL, 10);
	}
	compat_pg_result_free(&cntres);

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b, "{\"ok\":true,\"entered\":true,\"alreadyEntered\":%s,\"entryCount\":%" PRId64 "}",
	                    inserted ? "false" : "true", count);
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_giveaways_draw(compat_state *st, int64_t giveaway_id, const hw_app_http_req *req,
                                 hw_app_http_resp *resp, int is_head) {
	int holt_ok = compat_is_holt_authorized(req);
	hw_roblox_account_session sess;
	int authed = compat_lookup_session(st, req, &sess);
	if (!holt_ok && (!authed || !sess.is_admin)) {
		return resp_send_roblox_error(resp, authed ? 403 : 401, 0, "Admin or Holt authorization required.", 0, 0, NULL,
		                              is_head);
	}
	if (giveaway_id <= 0) {
		return resp_send_roblox_error(resp, 400, 1, "Invalid giveaway ID.", 0, 0, NULL, is_head);
	}
	if (compat_ensure_giveaway_schema(st) != 0) {
		return resp_send_roblox_error(resp, 503, 0, "Database unavailable.", 0, 0, NULL, is_head);
	}

	if (!st->pg->ops || !st->pg->ops->acquire_conn || !st->pg->ops->release_conn) {
		return resp_send_roblox_error(resp, 503, 0, "Postgres transactions unavailable.", 0, 0, NULL, is_head);
	}
	void *conn = st->pg->ops->acquire_conn(st->pg->impl);
	if (!conn) {
		return resp_send_roblox_error(resp, 503, 0, "Database connection busy.", 0, 0, NULL, is_head);
	}

	hw_app_pg_result tx;
	memset(&tx, 0, sizeof(tx));
	if (compat_pg_exec_conn(st->pg, conn, "BEGIN", 0, NULL, &tx) != 0) {
		compat_pg_result_free(&tx);
		st->pg->ops->release_conn(st->pg->impl, conn);
		return resp_send_roblox_error(resp, 500, 0, "Failed to start draw transaction.", 0, 0, NULL, is_head);
	}
	compat_pg_result_free(&tx);

	char gid_s[32];
	snprintf(gid_s, sizeof(gid_s), "%" PRId64, giveaway_id);
	const char *gp[1] = {gid_s};
	hw_app_pg_result gres;
	memset(&gres, 0, sizeof(gres));
	if (compat_pg_exec_conn(
	        st->pg, conn,
	        "SELECT status, reward_type, reward_amount::text FROM roblox_giveaways WHERE id = $1::bigint FOR UPDATE", 1,
	        gp, &gres) != 0 ||
	    gres.row_count == 0) {
		compat_pg_result_free(&gres);
		compat_tx_rollback(st->pg, conn);
		return resp_send_roblox_error(resp, 404, 1, "Giveaway not found.", 0, 0, NULL, is_head);
	}
	char rtype[24];
	snprintf(rtype, sizeof(rtype), "%s", gres.rows[0].cols[1] ? gres.rows[0].cols[1] : "robux");
	int64_t ramount = gres.rows[0].cols[2] ? strtoll(gres.rows[0].cols[2], NULL, 10) : 0;
	int already_drawn = (gres.rows[0].cols[0] && strcmp(gres.rows[0].cols[0], "active") != 0);
	compat_pg_result_free(&gres);

	if (already_drawn) {
		compat_tx_rollback(st->pg, conn);
		return resp_send_static_json(
		    resp, 409,
		    "{\"ok\":false,\"code\":\"ALREADY_DRAWN\",\"message\":\"This giveaway has already been drawn.\"}", is_head);
	}

	hw_app_pg_result wres;
	memset(&wres, 0, sizeof(wres));
	if (compat_pg_exec_conn(st->pg, conn,
	                        "SELECT account_id::text, username, discord_user_id FROM roblox_giveaway_entries "
	                        "WHERE giveaway_id = $1::bigint ORDER BY random() LIMIT 1",
	                        1, gp, &wres) != 0 ||
	    wres.row_count == 0) {
		compat_pg_result_free(&wres);
		compat_tx_rollback(st->pg, conn);
		return resp_send_static_json(
		    resp, 400, "{\"ok\":false,\"code\":\"NO_ENTRIES\",\"message\":\"No entries to draw from.\"}", is_head);
	}
	int64_t win_id = wres.rows[0].cols[0] ? strtoll(wres.rows[0].cols[0], NULL, 10) : 0;
	char win_user[64], win_discord[64];
	snprintf(win_user, sizeof(win_user), "%s", wres.rows[0].cols[1] ? wres.rows[0].cols[1] : "");
	snprintf(win_discord, sizeof(win_discord), "%s", wres.rows[0].cols[2] ? wres.rows[0].cols[2] : "");
	compat_pg_result_free(&wres);

	char wid_s[32], amt_s[32];
	snprintf(wid_s, sizeof(wid_s), "%" PRId64, win_id);
	snprintf(amt_s, sizeof(amt_s), "%" PRId64, ramount);
	const char *up[3] = {wid_s, win_user, gid_s};
	hw_app_pg_result ures;
	memset(&ures, 0, sizeof(ures));
	if (compat_pg_exec_conn(st->pg, conn,
	                        "UPDATE roblox_giveaways SET status = 'drawn', winner_account_id = $1::bigint, "
	                        "winner_username = $2, drawn_at = NOW() WHERE id = $3::bigint",
	                        3, up, &ures) != 0) {
		compat_pg_result_free(&ures);
		compat_tx_rollback(st->pg, conn);
		return resp_send_roblox_error(resp, 500, 0, "Failed to save winner.", 0, 0, NULL, is_head);
	}
	compat_pg_result_free(&ures);

	int credited = 0;
	if (ramount > 0 && strcmp(rtype, "robux") == 0) {
		const char *bp[2] = {wid_s, amt_s};
		hw_app_pg_result bres;
		memset(&bres, 0, sizeof(bres));
		if (compat_pg_exec_conn(
		        st->pg, conn,
		        "INSERT INTO roblox_market_balances (account_id, balance_units) VALUES ($1::bigint, $2::bigint) "
		        "ON CONFLICT (account_id) DO UPDATE SET balance_units = roblox_market_balances.balance_units + $2::bigint, "
		        "updated_at = NOW()",
		        2, bp, &bres) == 0) {
			credited = 1;
		}
		compat_pg_result_free(&bres);
	} else if (ramount > 0 && strcmp(rtype, "tix") == 0) {
		const char *bp[2] = {wid_s, amt_s};
		hw_app_pg_result tres;
		memset(&tres, 0, sizeof(tres));
		if (compat_pg_exec_conn(
		        st->pg, conn,
		        "INSERT INTO roblox_tix_wallets (account_id, tix_units) VALUES ($1::bigint, $2::bigint) "
		        "ON CONFLICT (account_id) DO UPDATE SET tix_units = roblox_tix_wallets.tix_units + $2::bigint, "
		        "updated_at = NOW() RETURNING tix_units::text",
		        2, bp, &tres) == 0 &&
		    tres.row_count > 0 && tres.rows[0].cols[0]) {
			credited = 1;
			char idem[96];
			snprintf(idem, sizeof(idem), "giveaway:%" PRId64 ":%" PRId64, giveaway_id, win_id);
			const char *lp[4] = {wid_s, amt_s, tres.rows[0].cols[0], idem};
			hw_app_pg_result lres;
			memset(&lres, 0, sizeof(lres));
			(void)compat_pg_exec_conn(
			    st->pg, conn,
			    "INSERT INTO roblox_tix_ledger (account_id, entry_type, delta_units, balance_after_units, idempotency_key) "
			    "VALUES ($1::bigint, 'admin_grant', $2::bigint, $3::bigint, $4) ON CONFLICT DO NOTHING",
			    4, lp, &lres);
			compat_pg_result_free(&lres);
		}
		compat_pg_result_free(&tres);
	}

	hw_app_pg_result cm;
	memset(&cm, 0, sizeof(cm));
	int crc = compat_pg_exec_conn(st->pg, conn, "COMMIT", 0, NULL, &cm);
	compat_pg_result_free(&cm);
	st->pg->ops->release_conn(st->pg->impl, conn);
	if (crc != 0) {
		return resp_send_roblox_error(resp, 500, 0, "Failed to commit draw.", 0, 0, NULL, is_head);
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(&b,
	                    "{\"ok\":true,\"giveawayId\":%" PRId64
	                    ",\"status\":\"drawn\",\"winner\":{\"accountId\":%" PRId64 ",\"username\":",
	                    giveaway_id, win_id);
	if (rc == 0) rc = buf_json_str_empty(&b, win_user);
	if (rc == 0) rc = buf_puts(&b, ",\"discordUserId\":");
	if (rc == 0) rc = buf_json_str_empty(&b, win_discord);
	if (rc == 0) rc = buf_puts(&b, "},\"rewardType\":");
	if (rc == 0) rc = buf_json_str_empty(&b, rtype);
	if (rc == 0) {
		rc = buf_printf(&b, ",\"rewardAmount\":%" PRId64 ",\"credited\":%s}", ramount, credited ? "true" : "false");
	}
	rc = (rc == 0) ? resp_send_json(resp, 200, &b, is_head) : -1;
	hw_buf_free(&b);
	return rc;
}

static int handle_rewards_signup_bonus(hw_app_http_resp *resp, int is_head) {
	static const char JSON[] = "{\"ok\":true,\"signupBonusTix\":100,\"dailyGrantTix\":10,"
	                           "\"discordGuildId\":\"" FRACITAL_DISCORD_GUILD_ID "\","
	                           "\"discordGuildName\":\"" FRACITAL_DISCORD_GUILD_NAME "\","
	                           "\"tiers\":["
	                           "{\"day\":1,\"minTix\":10,\"maxTix\":25,\"label\":\"Day 1 Starter\"},"
	                           "{\"day\":3,\"minTix\":25,\"maxTix\":75,\"label\":\"Day 3 Streak\"},"
	                           "{\"day\":7,\"minTix\":75,\"maxTix\":200,\"label\":\"Day 7 Bonus\"},"
	                           "{\"day\":14,\"minTix\":150,\"maxTix\":400,\"label\":\"Day 14 Veteran\"},"
	                           "{\"day\":30,\"minTix\":350,\"maxTix\":1000,\"label\":\"Day 30 Jackpot\"}"
	                           "]}";
	return resp_send_static_json(resp, 200, JSON, is_head);
}

// ---- hw_app_module lifecycle ------------------------------------------------------------------

static void *compat_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	compat_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	if (pthread_rwlock_init(&st->lock, NULL) != 0) {
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "rwlock init failed");
		return NULL;
	}
	if (pthread_mutex_init(&st->pg_init_mu, NULL) != 0) {
		pthread_rwlock_destroy(&st->lock);
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "mutex init failed");
		return NULL;
	}
	if (host) {
		st->pg = host->pg;
		st->wall_sec = host->wall_sec;
		st->clock_ud = host->clock_ud;
	}
	atomic_init(&st->oauth_code_seq, 0);
	if (hw_p256_keygen(st->oauth_ec_priv, st->oauth_ec_pub) == 0) {
		st->oauth_ec_ready = 1;
	}
	seed_default_users(st);
	return st;
}

static void compat_destroy(void *state) {
	if (!state) return;
	compat_state *st = (compat_state *)state;
	pthread_mutex_destroy(&st->pg_init_mu);
	pthread_rwlock_destroy(&st->lock);
	free(st);
}

static const hw_app_module ROBLOX_API_COMPAT_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_api_compat",
    // Empty mount list matches all paths (see app_registry.c:96); compat_on_http returns 0
    // for unmatched routes and non-local /stomp/up/<rule> or /rbx/<rule> passthroughs.
    .default_mounts = {NULL},
    .default_mount_count = 0,
    .init = compat_init,
    .on_http = compat_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = compat_destroy,
};

const hw_app_module *hw_app_roblox_api_compat_v1(void) {
	return &ROBLOX_API_COMPAT_MOD;
}

// ---- Public provider registration API ---------------------------------------------------------

void hw_roblox_api_compat_set_rooms_provider(hw_roblox_compat_rooms_fn fn, void *ud) {
	pthread_rwlock_wrlock(&g_compat_provider_lock);
	g_rooms_provider = fn;
	g_rooms_provider_ud = fn ? ud : NULL;
	pthread_rwlock_unlock(&g_compat_provider_lock);
}

void hw_roblox_api_compat_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	pthread_rwlock_wrlock(&g_compat_provider_lock);
	g_session_lookup = fn;
	pthread_rwlock_unlock(&g_compat_provider_lock);
}
