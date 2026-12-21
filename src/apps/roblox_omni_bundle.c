/*
 * apps/roblox_omni_bundle.c - Single-round-trip Omni-Bundle & telemetry blackhole app.
 *
 * Serves `GET /roblox/omni-bundle` as a pre-cached Roblox `omni-recommendations`-shaped
 * mega-bundle (`sorts`, `contentMetadata.Game`, `activeRooms`, `user`) in 1 round-trip,
 * backed by `roblox_trending` with a thread-safe rwlock cache, ETag / 304, and Cache-Control.
 * Also blackholes `POST /perf-collect/device` with `204 No Content`.
 */
#include "roblox_omni_bundle.h"

#include "holywisp/buf.h"

#include "roblox_trending.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define OMNI_CACHE_TTL_SEC  30
#define OMNI_MAX_GAMES      256u
#define OMNI_MAX_SORT_ITEMS 48u
#define OMNI_MAX_ROOMS      64u
#define OMNI_SORT_COUNT     7u
#define OMNI_ETAG_CAP       40u
#define OMNI_JSON_MAX_DEPTH 16

// ---- Internal data structures -----------------------------------------------------------------

typedef struct omni_game {
	int64_t place_id;
	int64_t universe_id;
	char title[160];
	char creator[96];
	int64_t creator_user_id;
	char era[32];
	int year;
	char genre[48];
	char description[384];
	int64_t visits;
	int64_t playing;
	int64_t upvotes;
	int64_t downvotes;
	double like_ratio;
	bool has_like_ratio;
	int64_t favorites_count;
	int max_players;
	char icon_url[256];
	char thumbnail_url[256];
	bool has_uncopylocked;
} omni_game;

typedef struct omni_sort_def {
	const char *topic;
	const char *topic_id;
	const char *sort_key;
	const char *era;
	const char *trending_sort;
	int fetch_limit;
	size_t keep_limit;
} omni_sort_def;

typedef struct omni_sort_list {
	int64_t place_ids[OMNI_MAX_SORT_ITEMS];
	size_t count;
} omni_sort_list;

typedef struct omni_state {
	pthread_rwlock_t lock;
	hw_app_pg_pool *pg;
	int64_t (*wall_sec)(void *clock_ud);
	void *clock_ud;
	// Cached prefix: everything up to (and including) `},"activeRooms":`
	char *base_prefix;
	size_t base_prefix_len;
	// Cached default anonymous full JSON (empty activeRooms, null user)
	char *anon_json;
	size_t anon_json_len;
	char anon_etag[OMNI_ETAG_CAP];
	int64_t cached_at;
	uint64_t cache_gen;
} omni_state;

// ---- Process-wide provider hooks & invalidation epoch -----------------------------------------

static pthread_rwlock_t g_omni_hook_lock = PTHREAD_RWLOCK_INITIALIZER;
static hw_roblox_omni_rooms_fn g_rooms_provider = NULL;
static void *g_rooms_provider_ud = NULL;
static hw_roblox_session_lookup_fn g_session_lookup = NULL;
static uint64_t g_cache_epoch = 1u;

static const omni_sort_def OMNI_SORTS[OMNI_SORT_COUNT] = {
    {"Continue", "continue", "trending", "all", "trending", 48, 14},
    {"Recommended For You", "recommended", "trending", "all", "trending", 48, 12},
    {"Top Playing Now", "top_playing", "most_playing", "all", "most_playing", 24, 14},
    {"Top Rated", "top_rated", "top_rated", "all", "top_rated", 24, 14},
    {"Classic 2006\xe2\x80\x93"
     "2010",
     "classic_2006_2010", "trending", "2006-2010", "trending", 18, 14},
    {"Classic 2011\xe2\x80\x93"
     "2014",
     "classic_2011_2014", "trending", "2011-2014", "trending", 18, 14},
    {"Up-and-Coming", "up_and_coming", "up_and_coming", "all", "up_and_coming", 24, 14},
};

static const omni_game FALLBACK_GAMES[] = {
    {
        .place_id = 1818,
        .universe_id = 1818,
        .title = "Classic: Crossroads",
        .creator = "Roblox",
        .creator_user_id = 1,
        .era = "2006-2010",
        .year = 2006,
        .genre = "Fighting",
        .description = "The classic Roblox arena.",
        .visits = 12500000,
        .playing = 120,
        .upvotes = 45000,
        .downvotes = 1800,
        .like_ratio = 0.9615,
        .has_like_ratio = true,
        .favorites_count = 98000,
        .max_players = 12,
        .icon_url = "/thumbs/1818-icon.png",
        .thumbnail_url = "/thumbs/1818-thumb.png",
        .has_uncopylocked = true,
    },
    {
        .place_id = 189707,
        .universe_id = 189707,
        .title = "Natural Disaster Survival",
        .creator = "Stickmasterluke",
        .creator_user_id = 80254,
        .era = "2011-2014",
        .year = 2011,
        .genre = "Survival",
        .description = "Survive random natural disasters on an island.",
        .visits = 2900000000LL,
        .playing = 8500,
        .upvotes = 2100000,
        .downvotes = 140000,
        .like_ratio = 0.9375,
        .has_like_ratio = true,
        .favorites_count = 4200000,
        .max_players = 30,
        .icon_url = "/thumbs/189707-icon.png",
        .thumbnail_url = "/thumbs/189707-thumb.png",
        .has_uncopylocked = false,
    },
    {
        .place_id = 74232401,
        .universe_id = 74232401,
        .title = "Murder",
        .creator = "Maximum_ADHD",
        .creator_user_id = 1280240,
        .era = "2011-2014",
        .year = 2012,
        .genre = "Horror",
        .description = "Uncover the mystery and survive the round.",
        .visits = 2900000,
        .playing = 64,
        .upvotes = 11600,
        .downvotes = 900,
        .like_ratio = 0.9280,
        .has_like_ratio = true,
        .favorites_count = 40400,
        .max_players = 16,
        .icon_url = "/thumbs/74232401-icon.png",
        .thumbnail_url = "/thumbs/74232401-thumb.png",
        .has_uncopylocked = true,
    },
    {
        .place_id = 192800,
        .universe_id = 192800,
        .title = "Work at a Pizza Place",
        .creator = "Dued1",
        .creator_user_id = 823472,
        .era = "2006-2010",
        .year = 2008,
        .genre = "Town and City",
        .description = "Work together to make and deliver pizzas.",
        .visits = 5200000000LL,
        .playing = 11200,
        .upvotes = 3400000,
        .downvotes = 290000,
        .like_ratio = 0.9214,
        .has_like_ratio = true,
        .favorites_count = 7100000,
        .max_players = 20,
        .icon_url = "/thumbs/192800-icon.png",
        .thumbnail_url = "/thumbs/192800-thumb.png",
        .has_uncopylocked = false,
    },
    {
        .place_id = 4924922222LL,
        .universe_id = 4924922222LL,
        .title = "Brookhaven RP",
        .creator = "Wolfpaq",
        .creator_user_id = 1094575365,
        .era = "2019-2022",
        .year = 2020,
        .genre = "Town and City",
        .description = "A place to hang out with like-minded people and roleplay.",
        .visits = 52000000000LL,
        .playing = 420000,
        .upvotes = 6500000,
        .downvotes = 890000,
        .like_ratio = 0.8795,
        .has_like_ratio = true,
        .favorites_count = 24000000,
        .max_players = 18,
        .icon_url = "/thumbs/4924922222-icon.png",
        .thumbnail_url = "/thumbs/4924922222-thumb.png",
        .has_uncopylocked = false,
    },
};

// ---- Helpers ----------------------------------------------------------------------------------

static int64_t state_wall_sec(const omni_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static uint64_t get_cache_epoch(void) {
	pthread_rwlock_rdlock(&g_omni_hook_lock);
	uint64_t ep = g_cache_epoch;
	pthread_rwlock_unlock(&g_omni_hook_lock);
	return ep;
}

static void compute_etag(const char *data, size_t len, char out[OMNI_ETAG_CAP]) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint8_t)data[i];
		h *= 1099511628211ULL;
	}
	snprintf(out, OMNI_ETAG_CAP, "\"%016" PRIx64 "-%zu\"", h, len);
}

static void add_extra_header(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
}

static int eq_ci(const char *a, const char *b) {
	if (!a || !b) return 0;
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static const char *find_req_header(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && eq_ci(req->headers[i].name, name)) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static int etag_matches(const char *if_none_match, const char *etag) {
	if (!if_none_match || !if_none_match[0] || !etag || !etag[0]) return 0;
	if (strcmp(if_none_match, "*") == 0) return 1;
	if (strcmp(if_none_match, etag) == 0) return 1;
	if (strstr(if_none_match, etag) != NULL) return 1;
	return 0;
}

static int buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static int buf_printf(hw_buf *b, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0) return -1;
	if ((size_t)n < sizeof(tmp)) return hw_buf_append(b, tmp, (size_t)n);

	size_t need = (size_t)n + 1u;
	char *dyn = malloc(need);
	if (!dyn) return -1;
	va_start(ap, fmt);
	vsnprintf(dyn, need, fmt, ap);
	va_end(ap);
	int rc = hw_buf_append(b, dyn, (size_t)n);
	free(dyn);
	return rc;
}

static int buf_json_str(hw_buf *b, const char *s) {
	if (!s) return buf_puts(b, "\"\"");
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
		} else if (c < 0x20) {
			char ubuf[7];
			snprintf(ubuf, sizeof(ubuf), "\\u%04x", (unsigned)c);
			if (hw_buf_append(b, ubuf, 6) != 0) return -1;
		} else {
			if (hw_buf_append_u8(b, c) != 0) return -1;
		}
	}
	return hw_buf_append_u8(b, '"');
}

// ---- Lightweight JSON scanner for roblox_trending_query_json() output -------------------------

typedef struct json_scan {
	const char *p;
	const char *end;
	int depth;
} json_scan;

static void js_skip_ws(json_scan *sc) {
	while (sc->p < sc->end && (*sc->p == ' ' || *sc->p == '\t' || *sc->p == '\n' || *sc->p == '\r')) {
		sc->p++;
	}
}

static int js_parse_string(json_scan *sc, char *out, size_t out_cap) {
	js_skip_ws(sc);
	if (sc->p >= sc->end || *sc->p != '"') return -1;
	sc->p++;
	size_t w = 0;
	while (sc->p < sc->end && *sc->p != '"') {
		unsigned char c = (unsigned char)*sc->p++;
		if (c == '\\') {
			if (sc->p >= sc->end) return -1;
			unsigned char esc = (unsigned char)*sc->p++;
			if (esc == 'n') {
				c = '\n';
			} else if (esc == 'r') {
				c = '\r';
			} else if (esc == 't') {
				c = '\t';
			} else if (esc == '"' || esc == '\\' || esc == '/') {
				c = esc;
			} else if (esc == 'u') {
				// Skip 4 hex digits; preserve ASCII if <= 0x7f, else '?'
				if (sc->end - sc->p < 4) return -1;
				unsigned val = 0;
				for (int i = 0; i < 4; i++) {
					char h = sc->p[i];
					val <<= 4;
					if (h >= '0' && h <= '9') {
						val |= (unsigned)(h - '0');
					} else if (h >= 'a' && h <= 'f') {
						val |= (unsigned)(h - 'a' + 10);
					} else if (h >= 'A' && h <= 'F') {
						val |= (unsigned)(h - 'A' + 10);
					} else {
						return -1;
					}
				}
				sc->p += 4;
				c = (val >= 0x20 && val < 0x7f) ? (unsigned char)val : '?';
			} else {
				c = esc;
			}
		}
		if (out && out_cap > 1 && w + 1 < out_cap) {
			out[w++] = (char)c;
		}
	}
	if (sc->p >= sc->end || *sc->p != '"') return -1;
	sc->p++;
	if (out && out_cap > 0) out[w] = '\0';
	return 0;
}

static int js_skip_value(json_scan *sc) {
	js_skip_ws(sc);
	if (sc->p >= sc->end || sc->depth >= OMNI_JSON_MAX_DEPTH) return -1;
	char c = *sc->p;
	if (c == '"') return js_parse_string(sc, NULL, 0);
	if (c == '{') {
		sc->p++;
		sc->depth++;
		js_skip_ws(sc);
		if (sc->p < sc->end && *sc->p == '}') {
			sc->p++;
			sc->depth--;
			return 0;
		}
		while (sc->p < sc->end) {
			if (js_parse_string(sc, NULL, 0) != 0) return -1;
			js_skip_ws(sc);
			if (sc->p >= sc->end || *sc->p != ':') return -1;
			sc->p++;
			if (js_skip_value(sc) != 0) return -1;
			js_skip_ws(sc);
			if (sc->p < sc->end && *sc->p == ',') {
				sc->p++;
				continue;
			}
			if (sc->p < sc->end && *sc->p == '}') {
				sc->p++;
				sc->depth--;
				return 0;
			}
			return -1;
		}
		return -1;
	}
	if (c == '[') {
		sc->p++;
		sc->depth++;
		js_skip_ws(sc);
		if (sc->p < sc->end && *sc->p == ']') {
			sc->p++;
			sc->depth--;
			return 0;
		}
		while (sc->p < sc->end) {
			if (js_skip_value(sc) != 0) return -1;
			js_skip_ws(sc);
			if (sc->p < sc->end && *sc->p == ',') {
				sc->p++;
				continue;
			}
			if (sc->p < sc->end && *sc->p == ']') {
				sc->p++;
				sc->depth--;
				return 0;
			}
			return -1;
		}
		return -1;
	}
	if (c == 't' && sc->end - sc->p >= 4 && memcmp(sc->p, "true", 4) == 0) {
		sc->p += 4;
		return 0;
	}
	if (c == 'f' && sc->end - sc->p >= 5 && memcmp(sc->p, "false", 5) == 0) {
		sc->p += 5;
		return 0;
	}
	if (c == 'n' && sc->end - sc->p >= 4 && memcmp(sc->p, "null", 4) == 0) {
		sc->p += 4;
		return 0;
	}
	if (c == '-' || (c >= '0' && c <= '9')) {
		while (sc->p < sc->end && (*sc->p == '-' || *sc->p == '+' || *sc->p == '.' || *sc->p == 'e' || *sc->p == 'E' ||
		                           (*sc->p >= '0' && *sc->p <= '9'))) {
			sc->p++;
		}
		return 0;
	}
	return -1;
}

static int js_parse_i64_or_null(json_scan *sc, int64_t *out, bool *is_null) {
	js_skip_ws(sc);
	if (sc->p >= sc->end) return -1;
	if (sc->end - sc->p >= 4 && memcmp(sc->p, "null", 4) == 0) {
		sc->p += 4;
		if (is_null) *is_null = true;
		*out = 0;
		return 0;
	}
	char *endp = NULL;
	long long v = strtoll(sc->p, &endp, 10);
	if (!endp || endp == sc->p) return -1;
	sc->p = endp;
	if (is_null) *is_null = false;
	*out = (int64_t)v;
	return 0;
}

static int js_parse_double_or_null(json_scan *sc, double *out, bool *has_val) {
	js_skip_ws(sc);
	if (sc->p >= sc->end) return -1;
	if (sc->end - sc->p >= 4 && memcmp(sc->p, "null", 4) == 0) {
		sc->p += 4;
		*out = 0.0;
		*has_val = false;
		return 0;
	}
	char *endp = NULL;
	double v = strtod(sc->p, &endp);
	if (!endp || endp == sc->p) return -1;
	sc->p = endp;
	*out = v;
	*has_val = true;
	return 0;
}

static int js_parse_str_or_null(json_scan *sc, char *out, size_t out_cap) {
	js_skip_ws(sc);
	if (sc->p >= sc->end) return -1;
	if (sc->end - sc->p >= 4 && memcmp(sc->p, "null", 4) == 0) {
		sc->p += 4;
		if (out && out_cap > 0) out[0] = '\0';
		return 0;
	}
	return js_parse_string(sc, out, out_cap);
}

static int js_parse_bool(json_scan *sc, bool *out) {
	js_skip_ws(sc);
	if (sc->end - sc->p >= 4 && memcmp(sc->p, "true", 4) == 0) {
		sc->p += 4;
		*out = true;
		return 0;
	}
	if (sc->end - sc->p >= 5 && memcmp(sc->p, "false", 5) == 0) {
		sc->p += 5;
		*out = false;
		return 0;
	}
	return -1;
}

static int parse_trending_entry(json_scan *sc, omni_game *g) {
	memset(g, 0, sizeof(*g));
	js_skip_ws(sc);
	if (sc->p >= sc->end || *sc->p != '{') return -1;
	sc->p++;
	js_skip_ws(sc);
	if (sc->p < sc->end && *sc->p == '}') {
		sc->p++;
		return 0;
	}
	while (sc->p < sc->end) {
		char key[48];
		if (js_parse_string(sc, key, sizeof(key)) != 0) return -1;
		js_skip_ws(sc);
		if (sc->p >= sc->end || *sc->p != ':') return -1;
		sc->p++;

		int rc = 0;
		bool is_null = false;
		int64_t iv = 0;
		if (strcmp(key, "placeId") == 0) {
			rc = js_parse_i64_or_null(sc, &g->place_id, &is_null);
		} else if (strcmp(key, "universeId") == 0) {
			rc = js_parse_i64_or_null(sc, &g->universe_id, &is_null);
		} else if (strcmp(key, "title") == 0) {
			rc = js_parse_str_or_null(sc, g->title, sizeof(g->title));
		} else if (strcmp(key, "creator") == 0) {
			rc = js_parse_str_or_null(sc, g->creator, sizeof(g->creator));
		} else if (strcmp(key, "creatorUserId") == 0) {
			rc = js_parse_i64_or_null(sc, &g->creator_user_id, &is_null);
		} else if (strcmp(key, "era") == 0) {
			rc = js_parse_str_or_null(sc, g->era, sizeof(g->era));
		} else if (strcmp(key, "year") == 0) {
			rc = js_parse_i64_or_null(sc, &iv, &is_null);
			g->year = is_null ? 0 : (int)iv;
		} else if (strcmp(key, "genre") == 0) {
			rc = js_parse_str_or_null(sc, g->genre, sizeof(g->genre));
		} else if (strcmp(key, "description") == 0) {
			rc = js_parse_str_or_null(sc, g->description, sizeof(g->description));
		} else if (strcmp(key, "visits") == 0) {
			rc = js_parse_i64_or_null(sc, &g->visits, &is_null);
		} else if (strcmp(key, "playing") == 0) {
			rc = js_parse_i64_or_null(sc, &g->playing, &is_null);
		} else if (strcmp(key, "upvotes") == 0) {
			rc = js_parse_i64_or_null(sc, &g->upvotes, &is_null);
		} else if (strcmp(key, "downvotes") == 0) {
			rc = js_parse_i64_or_null(sc, &g->downvotes, &is_null);
		} else if (strcmp(key, "likeRatio") == 0) {
			rc = js_parse_double_or_null(sc, &g->like_ratio, &g->has_like_ratio);
		} else if (strcmp(key, "favoritesCount") == 0) {
			rc = js_parse_i64_or_null(sc, &g->favorites_count, &is_null);
		} else if (strcmp(key, "maxPlayers") == 0) {
			rc = js_parse_i64_or_null(sc, &iv, &is_null);
			g->max_players = is_null ? 12 : (int)iv;
		} else if (strcmp(key, "iconUrl") == 0) {
			rc = js_parse_str_or_null(sc, g->icon_url, sizeof(g->icon_url));
		} else if (strcmp(key, "thumbnailUrl") == 0) {
			rc = js_parse_str_or_null(sc, g->thumbnail_url, sizeof(g->thumbnail_url));
		} else if (strcmp(key, "hasUncopylocked") == 0) {
			rc = js_parse_bool(sc, &g->has_uncopylocked);
		} else {
			rc = js_skip_value(sc);
		}
		if (rc != 0) return -1;

		js_skip_ws(sc);
		if (sc->p < sc->end && *sc->p == ',') {
			sc->p++;
			continue;
		}
		if (sc->p < sc->end && *sc->p == '}') {
			sc->p++;
			if (g->universe_id <= 0) g->universe_id = g->place_id;
			if (g->max_players <= 0) g->max_players = 12;
			return 0;
		}
		return -1;
	}
	return -1;
}

static int upsert_game(omni_game *games, size_t *game_count, const omni_game *cand) {
	if (cand->place_id <= 0) return 0;
	for (size_t i = 0; i < *game_count; i++) {
		if (games[i].place_id == cand->place_id) return 1;
	}
	if (*game_count >= OMNI_MAX_GAMES) return 0;
	games[(*game_count)++] = *cand;
	return 1;
}

static void parse_trending_response(const char *json, size_t len, omni_game *games, size_t *game_count,
                                    omni_sort_list *sort_list, size_t keep_limit) {
	if (!json || len == 0) return;
	json_scan sc = {.p = json, .end = json + len, .depth = 0};
	js_skip_ws(&sc);
	if (sc.p >= sc.end || *sc.p != '{') return;
	sc.p++;
	while (sc.p < sc.end) {
		js_skip_ws(&sc);
		if (sc.p < sc.end && *sc.p == '}') break;
		char key[48];
		if (js_parse_string(&sc, key, sizeof(key)) != 0) return;
		js_skip_ws(&sc);
		if (sc.p >= sc.end || *sc.p != ':') return;
		sc.p++;
		if (strcmp(key, "entries") == 0) {
			js_skip_ws(&sc);
			if (sc.p >= sc.end || *sc.p != '[') return;
			sc.p++;
			js_skip_ws(&sc);
			while (sc.p < sc.end && *sc.p != ']') {
				omni_game g;
				if (parse_trending_entry(&sc, &g) != 0) return;
				if (g.place_id > 0 && upsert_game(games, game_count, &g)) {
					if (sort_list->count < keep_limit && sort_list->count < OMNI_MAX_SORT_ITEMS) {
						sort_list->place_ids[sort_list->count++] = g.place_id;
					}
				}
				js_skip_ws(&sc);
				if (sc.p < sc.end && *sc.p == ',') {
					sc.p++;
					continue;
				}
				break;
			}
			if (sc.p < sc.end && *sc.p == ']') sc.p++;
		} else {
			if (js_skip_value(&sc) != 0) return;
		}
		js_skip_ws(&sc);
		if (sc.p < sc.end && *sc.p == ',') {
			sc.p++;
			continue;
		}
		break;
	}
}

// ---- Bundle JSON serialization ----------------------------------------------------------------

static int append_game_meta_json(hw_buf *b, const omni_game *g) {
	if (buf_printf(b,
	               "\"%" PRId64 "\":{\"universeId\":%" PRId64 ",\"rootPlaceId\":%" PRId64 ",\"placeId\":%" PRId64
	               ",\"name\":",
	               g->place_id, g->universe_id, g->place_id, g->place_id) != 0 ||
	    buf_json_str(b, g->title[0] ? g->title : "Roblox Experience") != 0 || buf_puts(b, ",\"creator\":") != 0 ||
	    buf_json_str(b, g->creator[0] ? g->creator : "ROBLOX") != 0 ||
	    buf_printf(b, ",\"creatorUserId\":%" PRId64 ",\"era\":", g->creator_user_id) != 0 ||
	    buf_json_str(b, g->era) != 0 || buf_printf(b, ",\"year\":%d,\"genre\":", g->year) != 0 ||
	    buf_json_str(b, g->genre[0] ? g->genre : "All") != 0 || buf_puts(b, ",\"description\":") != 0 ||
	    buf_json_str(b, g->description) != 0 ||
	    buf_printf(b,
	               ",\"playerCount\":%" PRId64 ",\"visits\":%" PRId64 ",\"totalUpVotes\":%" PRId64
	               ",\"totalDownVotes\":%" PRId64 ",\"favoritesCount\":%" PRId64 ",\"maxPlayers\":%d",
	               g->playing, g->visits, g->upvotes, g->downvotes, g->favorites_count, g->max_players) != 0) {
		return -1;
	}
	if (g->has_like_ratio && !isnan(g->like_ratio) && !isinf(g->like_ratio)) {
		if (buf_printf(b, ",\"likeRatio\":%.4f", g->like_ratio) != 0) return -1;
	} else {
		if (buf_puts(b, ",\"likeRatio\":null") != 0) return -1;
	}
	if (buf_puts(b, ",\"iconUrl\":") != 0 || buf_json_str(b, g->icon_url) != 0 ||
	    buf_puts(b, ",\"thumbnailUrl\":") != 0 || buf_json_str(b, g->thumbnail_url) != 0 ||
	    buf_printf(b, ",\"hasUncopylocked\":%s,\"isSponsored\":false}", g->has_uncopylocked ? "true" : "false") != 0) {
		return -1;
	}
	return 0;
}

static bool is_safe_local_thumb_url(const char *s) {
	if (!s || !*s) return false;
	if (strncmp(s, "/thumbs/", 8) != 0 && strncmp(s, "/uploads/assets/", 16) != 0 &&
	    strncmp(s, "/rbx/thumb/", 11) != 0 &&
	    strncmp(s, "/stomp/thumb/", 13) != 0) {
		return false;
	}
	if (strstr(s, "..") != NULL || strstr(s, "//") != NULL || strchr(s, '\\') != NULL) return false;
	return true;
}

static int build_base_prefix(int64_t now_sec, char **prefix_out, size_t *prefix_len_out, bool *used_fallback_out) {
	if (used_fallback_out) *used_fallback_out = false;
	// Best-effort lazy load if roblox_trending has not been initialized yet.
	if (hw_roblox_trending_era_count("all") < 0) {
		(void)hw_roblox_trending_load(NULL);
	}

	omni_game *games = calloc(OMNI_MAX_GAMES, sizeof(*games));
	omni_sort_list *sorts = calloc(OMNI_SORT_COUNT, sizeof(*sorts));
	if (!games || !sorts) {
		free(games);
		free(sorts);
		return -1;
	}

	size_t game_count = 0;
	for (size_t i = 0; i < OMNI_SORT_COUNT; i++) {
		hw_buf qbuf;
		hw_buf_init(&qbuf);
		if (hw_roblox_trending_query_json(OMNI_SORTS[i].era, OMNI_SORTS[i].trending_sort, 1, OMNI_SORTS[i].fetch_limit,
		                                  &qbuf) == 0 &&
		    qbuf.data && qbuf.len > 0) {
			parse_trending_response((const char *)qbuf.data, qbuf.len, games, &game_count, &sorts[i],
			                        OMNI_SORTS[i].keep_limit);
		}
		hw_buf_free(&qbuf);
	}

	// Fallback seed if trending dataset is absent in minimal environments.
	if (game_count == 0) {
		if (used_fallback_out) *used_fallback_out = true;
		size_t fb_n = sizeof(FALLBACK_GAMES) / sizeof(FALLBACK_GAMES[0]);
		for (size_t i = 0; i < fb_n; i++) {
			upsert_game(games, &game_count, &FALLBACK_GAMES[i]);
		}
		for (size_t s = 0; s < OMNI_SORT_COUNT; s++) {
			for (size_t i = 0; i < game_count && sorts[s].count < OMNI_SORTS[s].keep_limit; i++) {
				sorts[s].place_ids[sorts[s].count++] = games[i].place_id;
			}
		}
	}

	// Guarantee every game emits same-origin local thumbnail URLs (zero outbound leaks, zero empty thumbs).
	for (size_t i = 0; i < game_count; i++) {
		if (!is_safe_local_thumb_url(games[i].icon_url) && games[i].place_id > 0) {
			snprintf(games[i].icon_url, sizeof(games[i].icon_url), "/thumbs/%" PRId64 "-icon.png", games[i].place_id);
		}
		if (!is_safe_local_thumb_url(games[i].thumbnail_url) && games[i].place_id > 0) {
			snprintf(games[i].thumbnail_url, sizeof(games[i].thumbnail_url), "/thumbs/%" PRId64 "-thumb.png",
			         games[i].place_id);
		}
	}

	hw_buf b;
	hw_buf_init(&b);
	int rc = buf_printf(
	    &b, "{\"pageType\":\"Home\",\"requestId\":\"hw-omni-bundle-v1\",\"generatedAt\":%" PRId64 ",\"sorts\":[",
	    now_sec);

	for (size_t s = 0; rc == 0 && s < OMNI_SORT_COUNT; s++) {
		if (s > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		if (buf_puts(&b, "{\"topic\":") != 0 || buf_json_str(&b, OMNI_SORTS[s].topic) != 0 ||
		    buf_puts(&b, ",\"topicId\":") != 0 || buf_json_str(&b, OMNI_SORTS[s].topic_id) != 0 ||
		    buf_puts(&b, ",\"sort\":") != 0 || buf_json_str(&b, OMNI_SORTS[s].sort_key) != 0 ||
		    buf_puts(&b, ",\"treatmentType\":\"Carousel\",\"recommendationList\":[") != 0) {
			rc = -1;
			break;
		}
		for (size_t i = 0; rc == 0 && i < sorts[s].count; i++) {
			if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
				rc = -1;
				break;
			}
			int64_t pid = sorts[s].place_ids[i];
			if (buf_printf(&b,
			               "{\"contentType\":\"Game\",\"contentId\":%" PRId64 ",\"contentStringId\":\"%" PRId64 "\"}",
			               pid, pid) != 0) {
				rc = -1;
				break;
			}
		}
		if (rc == 0) {
			rc = buf_puts(&b, "],\"nextPageTreatmentType\":null,\"numberOfRows\":1}");
		}
	}

	if (rc == 0) {
		rc = buf_puts(&b, "],\"contentMetadata\":{\"Game\":{");
	}
	for (size_t i = 0; rc == 0 && i < game_count; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		rc = append_game_meta_json(&b, &games[i]);
	}
	if (rc == 0) {
		rc = buf_puts(&b, "}},\"activeRooms\":");
	}

	free(games);
	free(sorts);

	if (rc != 0) {
		hw_buf_free(&b);
		return -1;
	}

	char *copy = malloc(b.len + 1u);
	if (!copy) {
		hw_buf_free(&b);
		return -1;
	}
	memcpy(copy, b.data, b.len);
	copy[b.len] = '\0';
	*prefix_out = copy;
	*prefix_len_out = b.len;
	hw_buf_free(&b);
	return 0;
}

static int ensure_cache_fresh(omni_state *st) {
	int64_t now = state_wall_sec(st);
	uint64_t epoch = get_cache_epoch();

	pthread_rwlock_rdlock(&st->lock);
	bool fresh = (st->base_prefix != NULL && st->anon_json != NULL && st->cache_gen == epoch &&
	              (now - st->cached_at) < OMNI_CACHE_TTL_SEC && now >= st->cached_at);
	pthread_rwlock_unlock(&st->lock);
	if (fresh) return 0;

	char *prefix = NULL;
	size_t prefix_len = 0;
	bool used_fallback = false;
	if (build_base_prefix(now, &prefix, &prefix_len, &used_fallback) != 0) return -1;

	static const char ANON_SUFFIX[] = "[],\"user\":null,\"nextPageToken\":null,\"isSessionExpired\":false}";
	size_t suffix_len = sizeof(ANON_SUFFIX) - 1u;
	char *anon = malloc(prefix_len + suffix_len + 1u);
	if (!anon) {
		free(prefix);
		return -1;
	}
	memcpy(anon, prefix, prefix_len);
	memcpy(anon + prefix_len, ANON_SUFFIX, suffix_len);
	anon[prefix_len + suffix_len] = '\0';

	char etag[OMNI_ETAG_CAP];
	compute_etag(anon, prefix_len + suffix_len, etag);

	pthread_rwlock_wrlock(&st->lock);
	free(st->base_prefix);
	free(st->anon_json);
	st->base_prefix = prefix;
	st->base_prefix_len = prefix_len;
	st->anon_json = anon;
	st->anon_json_len = prefix_len + suffix_len;
	memcpy(st->anon_etag, etag, sizeof(st->anon_etag));
	// Do not pin fallback seed for 30s so real trending data replaces it immediately once loaded.
	st->cached_at = used_fallback ? 0 : now;
	st->cache_gen = epoch;
	pthread_rwlock_unlock(&st->lock);
	return 0;
}

// ---- HTTP Handlers ----------------------------------------------------------------------------

static int handle_omni_bundle(omni_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (ensure_cache_fresh(st) != 0) return -1;

	// Collect optional live rooms and authenticated user summary.
	hw_roblox_omni_rooms_fn rooms_fn = NULL;
	void *rooms_ud = NULL;
	hw_roblox_session_lookup_fn sess_fn = NULL;
	pthread_rwlock_rdlock(&g_omni_hook_lock);
	rooms_fn = g_rooms_provider;
	rooms_ud = g_rooms_provider_ud;
	sess_fn = g_session_lookup;
	pthread_rwlock_unlock(&g_omni_hook_lock);

	hw_roblox_omni_room rooms[OMNI_MAX_ROOMS];
	size_t room_count = 0;
	if (rooms_fn) {
		room_count = rooms_fn(rooms_ud, rooms, OMNI_MAX_ROOMS);
		if (room_count > OMNI_MAX_ROOMS) room_count = OMNI_MAX_ROOMS;
	}

	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	int has_user = 0;
	if (sess_fn) {
		char serr[128] = {0};
		if (sess_fn(req, st->pg, &sess, serr, sizeof(serr)) > 0 && sess.account_id > 0) {
			has_user = 1;
		}
	}

	const char *inm = find_req_header(req, "If-None-Match");

	// Fast path: anonymous + no active rooms -> serve pre-cached payload with zero serialization.
	if (room_count == 0 && !has_user) {
		pthread_rwlock_rdlock(&st->lock);
		char etag_hdr[96];
		snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s", st->anon_etag);
		int matched = etag_matches(inm, st->anon_etag);
		if (matched) {
			resp->status = 304;
			resp->content_type[0] = '\0';
			add_extra_header(resp, etag_hdr);
			add_extra_header(resp, "Cache-Control: public, max-age=30, stale-while-revalidate=60");
			add_extra_header(resp, "X-Content-Type-Options: nosniff");
			add_extra_header(resp, "Vary: Cookie");
			pthread_rwlock_unlock(&st->lock);
			return 1;
		}
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
		add_extra_header(resp, etag_hdr);
		add_extra_header(resp, "Cache-Control: public, max-age=30, stale-while-revalidate=60");
		add_extra_header(resp, "X-Content-Type-Options: nosniff");
		add_extra_header(resp, "Vary: Cookie");
		int rc = 0;
		if (!is_head) {
			rc = hw_app_http_resp_set_body(resp, st->anon_json, st->anon_json_len);
		}
		pthread_rwlock_unlock(&st->lock);
		return rc == 0 ? 1 : -1;
	}

	// Dynamic suffix path: reuse cached base_prefix + splice activeRooms and user summary.
	hw_buf b;
	hw_buf_init(&b);
	pthread_rwlock_rdlock(&st->lock);
	int rc = hw_buf_append(&b, st->base_prefix, st->base_prefix_len);
	pthread_rwlock_unlock(&st->lock);

	if (rc == 0) rc = hw_buf_append_u8(&b, '[');
	for (size_t i = 0; rc == 0 && i < room_count; i++) {
		if (i > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		const hw_roblox_omni_room *r = &rooms[i];
		if (buf_puts(&b, "{\"id\":") != 0 || buf_json_str(&b, r->id) != 0 ||
		    buf_printf(&b, ",\"placeId\":%" PRId64 ",\"place\":", r->place_id) != 0 ||
		    buf_json_str(&b, r->place) != 0 || buf_puts(&b, ",\"title\":") != 0 || buf_json_str(&b, r->title) != 0 ||
		    buf_printf(&b, ",\"players\":%d,\"maxPlayers\":%d,\"isPrivate\":%s}", r->players, r->max_players,
		               r->is_private ? "true" : "false") != 0) {
			rc = -1;
			break;
		}
	}
	if (rc == 0) rc = buf_puts(&b, "],\"user\":");
	if (rc == 0) {
		if (has_user) {
			if (buf_printf(&b, "{\"accountId\":%" PRId64 ",\"username\":", sess.account_id) != 0 ||
			    buf_json_str(&b, sess.username) != 0 || buf_puts(&b, ",\"displayName\":") != 0 ||
			    buf_json_str(&b, sess.display_name[0] ? sess.display_name : sess.username) != 0 ||
			    buf_printf(&b, ",\"isAuthenticated\":true,\"isAdmin\":%s}", sess.is_admin ? "true" : "false") != 0) {
				rc = -1;
			}
		} else {
			rc = buf_puts(&b, "null");
		}
	}
	if (rc == 0) {
		rc = buf_puts(&b, ",\"nextPageToken\":null,\"isSessionExpired\":false}");
	}
	if (rc != 0) {
		hw_buf_free(&b);
		return -1;
	}

	char etag[OMNI_ETAG_CAP];
	compute_etag((const char *)b.data, b.len, etag);
	char etag_hdr[96];
	snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s", etag);
	const char *cc = has_user ? "Cache-Control: private, max-age=15, stale-while-revalidate=60"
	                          : "Cache-Control: public, max-age=15, stale-while-revalidate=60";

	if (etag_matches(inm, etag)) {
		hw_buf_free(&b);
		resp->status = 304;
		resp->content_type[0] = '\0';
		add_extra_header(resp, etag_hdr);
		add_extra_header(resp, cc);
		add_extra_header(resp, "X-Content-Type-Options: nosniff");
		add_extra_header(resp, "Vary: Cookie");
		return 1;
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	add_extra_header(resp, etag_hdr);
	add_extra_header(resp, cc);
	add_extra_header(resp, "X-Content-Type-Options: nosniff");
	add_extra_header(resp, "Vary: Cookie");
	if (!is_head) {
		rc = hw_app_http_resp_set_body(resp, b.data, b.len);
	}
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int handle_perf_collect_device(const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (strcmp(req->method, "OPTIONS") == 0) {
		resp->status = 204;
		resp->content_type[0] = '\0';
		add_extra_header(resp, "Allow: POST, OPTIONS");
		add_extra_header(resp, "Cache-Control: no-store");
		add_extra_header(resp, "X-Content-Type-Options: nosniff");
		return 1;
	}
	if (strcmp(req->method, "POST") != 0) {
		add_extra_header(resp, "Allow: POST, OPTIONS");
		add_extra_header(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}");
		return 1;
	}
	resp->status = 204;
	resp->content_type[0] = '\0';
	add_extra_header(resp, "Cache-Control: no-store");
	add_extra_header(resp, "X-Content-Type-Options: nosniff");
	return 1;
}

static int omni_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!state || !req || !req->path || !req->method || !resp) return 0;
	omni_state *st = (omni_state *)state;

	if (strcmp(req->path, "/perf-collect/device") == 0 || strcmp(req->path, "/perf-collect/device/") == 0) {
		return handle_perf_collect_device(req, resp);
	}

	if (strcmp(req->path, "/roblox/omni-bundle") == 0 || strcmp(req->path, "/roblox/omni-bundle/") == 0) {
		if (strcmp(req->method, "OPTIONS") == 0) {
			resp->status = 204;
			resp->content_type[0] = '\0';
			add_extra_header(resp, "Allow: GET, HEAD, OPTIONS");
			add_extra_header(resp, "Cache-Control: no-store");
			return 1;
		}
		int is_head = (strcmp(req->method, "HEAD") == 0);
		if (!is_head && strcmp(req->method, "GET") != 0) {
			add_extra_header(resp, "Allow: GET, HEAD, OPTIONS");
			hw_app_http_resp_set_json(resp, 405, "{\"error\":\"method not allowed\"}");
			return 1;
		}
		return handle_omni_bundle(st, req, resp, is_head);
	}

	return 0;
}

// ---- hw_app_module lifecycle ------------------------------------------------------------------

static void *omni_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	omni_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	if (pthread_rwlock_init(&st->lock, NULL) != 0) {
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "rwlock init failed");
		return NULL;
	}
	if (host) {
		st->pg = host->pg;
		st->wall_sec = host->wall_sec;
		st->clock_ud = host->clock_ud;
	}
	// Eagerly load trending.json at boot so the first /roblox/omni-bundle never falls back to stubs.
	if (hw_roblox_trending_era_count("all") < 0) {
		(void)hw_roblox_trending_load(NULL);
	}
	return st;
}

static int omni_on_reload(void *state, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	hw_roblox_omni_bundle_invalidate_cache();
	if (state) {
		omni_state *st = (omni_state *)state;
		pthread_rwlock_wrlock(&st->lock);
		free(st->base_prefix);
		free(st->anon_json);
		st->base_prefix = NULL;
		st->base_prefix_len = 0;
		st->anon_json = NULL;
		st->anon_json_len = 0;
		st->cached_at = 0;
		st->cache_gen = 0;
		pthread_rwlock_unlock(&st->lock);
	}
	return 0;
}

static void omni_destroy(void *state) {
	if (!state) return;
	omni_state *st = (omni_state *)state;
	free(st->base_prefix);
	free(st->anon_json);
	pthread_rwlock_destroy(&st->lock);
	free(st);
}

static const hw_app_module ROBLOX_OMNI_BUNDLE_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_omni_bundle",
    .default_mounts = {"/roblox/omni-bundle", "/perf-collect"},
    .default_mount_count = 2,
    .init = omni_init,
    .on_http = omni_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = omni_on_reload,
    .destroy = omni_destroy,
};

const hw_app_module *hw_app_roblox_omni_bundle_v1(void) {
	return &ROBLOX_OMNI_BUNDLE_MOD;
}

// ---- Public provider & cache control API ------------------------------------------------------

void hw_roblox_omni_bundle_set_rooms_provider(hw_roblox_omni_rooms_fn fn, void *ud) {
	pthread_rwlock_wrlock(&g_omni_hook_lock);
	g_rooms_provider = fn;
	g_rooms_provider_ud = fn ? ud : NULL;
	pthread_rwlock_unlock(&g_omni_hook_lock);
}

void hw_roblox_omni_bundle_set_session_lookup(hw_roblox_session_lookup_fn fn) {
	pthread_rwlock_wrlock(&g_omni_hook_lock);
	g_session_lookup = fn;
	pthread_rwlock_unlock(&g_omni_hook_lock);
}

void hw_roblox_omni_bundle_invalidate_cache(void) {
	pthread_rwlock_wrlock(&g_omni_hook_lock);
	g_cache_epoch++;
	pthread_rwlock_unlock(&g_omni_hook_lock);
}
