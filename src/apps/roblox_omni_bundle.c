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
#include <errno.h>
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
#define OMNI_ETAG_CAP       48u
#define OMNI_JSON_MAX_DEPTH 16

// ---- Internal data structures -----------------------------------------------------------------

typedef struct omni_game {
	int64_t place_id;
	int64_t universe_id;
	char canonical_id[96];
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
	int variant_count;
	char icon_url[256];
	char thumbnail_url[256];
	char source[48];
	char capture_timestamp[48];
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
	bool is_fallback;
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
        .canonical_id = "crossroads",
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
        .variant_count = 1,
        .icon_url = "/thumbs/1818-icon.png",
        .thumbnail_url = "/thumbs/1818-thumb.png",
        .source = "fallback",
        .has_uncopylocked = true,
    },
    {
        .place_id = 189707,
        .universe_id = 189707,
        .canonical_id = "natural-disaster-survival",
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
        .variant_count = 1,
        .icon_url = "/thumbs/189707-icon.png",
        .thumbnail_url = "/thumbs/189707-thumb.png",
        .source = "fallback",
        .has_uncopylocked = false,
    },
    {
        .place_id = 74232401,
        .universe_id = 74232401,
        .canonical_id = "murder",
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
        .variant_count = 1,
        .icon_url = "/thumbs/74232401-icon.png",
        .thumbnail_url = "/thumbs/74232401-thumb.png",
        .source = "fallback",
        .has_uncopylocked = true,
    },
    {
        .place_id = 192800,
        .universe_id = 192800,
        .canonical_id = "work-at-a-pizza-place",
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
        .variant_count = 1,
        .icon_url = "/thumbs/192800-icon.png",
        .thumbnail_url = "/thumbs/192800-thumb.png",
        .source = "fallback",
        .has_uncopylocked = false,
    },
    {
        .place_id = 4924922222LL,
        .universe_id = 4924922222LL,
        .canonical_id = "brookhaven-rp",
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
        .variant_count = 1,
        .icon_url = "/thumbs/4924922222-icon.png",
        .thumbnail_url = "/thumbs/4924922222-thumb.png",
        .source = "fallback",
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

static const char *strip_weak_prefix(const char *s, size_t *len) {
	if (*len >= 2 && s[0] == 'W' && s[1] == '/') {
		s += 2;
		*len -= 2;
	}
	return s;
}

static int etag_matches(const char *if_none_match, const char *etag) {
	if (!if_none_match || !if_none_match[0] || !etag || !etag[0]) return 0;
	size_t target_len = strlen(etag);
	const char *target = strip_weak_prefix(etag, &target_len);

	const char *p = if_none_match;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (*p == '\0') break;
		if (*p == '*') {
			const char *q = p + 1;
			while (*q == ' ' || *q == '\t') q++;
			if (*q == '\0' || *q == ',') return 1;
			while (*p && *p != ',') p++;
			continue;
		}
		const char *start = p;
		if (p[0] == 'W' && p[1] == '/') p += 2;
		if (*p != '"') {
			while (*p && *p != ',') p++;
			continue;
		}
		p++;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1] != '\0') {
				p += 2;
				continue;
			}
			p++;
		}
		if (*p != '"') return 0;
		p++;
		size_t tok_len = (size_t)(p - start);
		const char *tok = strip_weak_prefix(start, &tok_len);
		if (tok_len == target_len && memcmp(tok, target, target_len) == 0) return 1;
		while (*p == ' ' || *p == '\t') p++;
		if (*p == ',') p++;
	}
	return 0;
}

// RFC 9110 §13.1.5: If-Range requires strong entity-tag comparison (weak tags never match).
static int etag_strong_match(const char *if_range, const char *etag) {
	if (!if_range || !if_range[0] || !etag || !etag[0]) return 0;
	if (etag[0] == 'W' && etag[1] == '/') return 0;
	while (*if_range == ' ' || *if_range == '\t') if_range++;
	if (if_range[0] != '"') return 0;
	size_t etag_len = strlen(etag);
	if (strncmp(if_range, etag, etag_len) != 0) return 0;
	const char *tail = if_range + etag_len;
	while (*tail == ' ' || *tail == '\t') tail++;
	return *tail == '\0';
}
// Returns:
//   0 = ignore Range (absent, unsupported unit, malformed, or multi-range) -> send 200
//   1 = satisfiable single range -> *start_out..*end_out inclusive
//  -1 = unsatisfiable range -> send 416
static int parse_byte_range(const char *range_hdr, size_t total, size_t *start_out, size_t *end_out) {
	if (!range_hdr || !range_hdr[0]) return 0;
	while (*range_hdr == ' ' || *range_hdr == '\t') range_hdr++;
	if (strncmp(range_hdr, "bytes=", 6) != 0) return 0;
	const char *p = range_hdr + 6;
	while (*p == ' ' || *p == '\t') p++;
	if (strchr(p, ',') != NULL) return 0; // Multi-range not supported; fall back to full 200.

	if (*p == '-') {
		p++;
		if (*p < '0' || *p > '9') return 0;
		uint64_t suffix = 0;
		while (*p >= '0' && *p <= '9') {
			uint64_t d = (uint64_t)(*p++ - '0');
			if (suffix > (UINT64_MAX - d) / 10u) return -1;
			suffix = suffix * 10u + d;
		}
		while (*p == ' ' || *p == '\t') p++;
		if (*p != '\0') return 0;
		if (suffix == 0 || total == 0) return -1;
		size_t take = (suffix >= (uint64_t)total) ? total : (size_t)suffix;
		*start_out = total - take;
		*end_out = total - 1u;
		return 1;
	}

	if (*p < '0' || *p > '9') return 0;
	uint64_t start = 0;
	while (*p >= '0' && *p <= '9') {
		uint64_t d = (uint64_t)(*p++ - '0');
		if (start > (UINT64_MAX - d) / 10u) return -1;
		start = start * 10u + d;
	}
	if (*p != '-') return 0;
	p++;
	bool has_end = false;
	uint64_t end = 0;
	if (*p >= '0' && *p <= '9') {
		has_end = true;
		while (*p >= '0' && *p <= '9') {
			uint64_t d = (uint64_t)(*p++ - '0');
			if (end > (UINT64_MAX - d) / 10u) end = UINT64_MAX;
			else end = end * 10u + d;
		}
	}
	while (*p == ' ' || *p == '\t') p++;
	if (*p != '\0') return 0;
	if (total == 0 || start >= (uint64_t)total) return -1;
	if (has_end && end < start) return -1;
	*start_out = (size_t)start;
	*end_out = (!has_end || end >= (uint64_t)total) ? (total - 1u) : (size_t)end;
	return 1;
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

static int buf_json_str_n(hw_buf *b, const char *s, size_t max_len) {
	if (!s) return buf_puts(b, "\"\"");
	size_t slen = 0;
	while (slen < max_len && s[slen] != '\0') slen++;
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	size_t i = 0;
	while (i < slen) {
		unsigned char c = (unsigned char)s[i];
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
			i++;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
			i++;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
			i++;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
			i++;
		} else if (c == '\b') {
			if (hw_buf_append(b, "\\b", 2) != 0) return -1;
			i++;
		} else if (c == '\f') {
			if (hw_buf_append(b, "\\f", 2) != 0) return -1;
			i++;
		} else if (c < 0x20) {
			static const char HEX[] = "0123456789abcdef";
			char ubuf[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			if (hw_buf_append(b, ubuf, 6) != 0) return -1;
			i++;
		} else if (c < 0x80) {
			size_t run = i;
			while (i < slen) {
				unsigned char rc = (unsigned char)s[i];
				if (rc < 0x20u || rc >= 0x80u || rc == '"' || rc == '\\') break;
				i++;
			}
			if (hw_buf_append(b, s + run, i - run) != 0) return -1;
		} else {
			// Pass valid UTF-8 sequences through intact; replace truncated/invalid bytes with '?'.
			size_t seq_len = 0;
			if ((c & 0xE0u) == 0xC0u && c >= 0xC2u) {
				seq_len = 2;
			} else if ((c & 0xF0u) == 0xE0u) {
				seq_len = 3;
			} else if ((c & 0xF8u) == 0xF0u && c <= 0xF4u) {
				seq_len = 4;
			}
			bool valid = (seq_len > 0 && i + seq_len <= slen);
			if (valid) {
				for (size_t k = 1; k < seq_len; k++) {
					if (((unsigned char)s[i + k] & 0xC0u) != 0x80u) {
						valid = false;
						break;
					}
				}
			}
			if (valid && seq_len == 3) {
				unsigned char c1 = (unsigned char)s[i + 1];
				if ((c == 0xE0u && c1 < 0xA0u) || (c == 0xEDu && c1 >= 0xA0u)) valid = false;
			} else if (valid && seq_len == 4) {
				unsigned char c1 = (unsigned char)s[i + 1];
				if ((c == 0xF0u && c1 < 0x90u) || (c == 0xF4u && c1 >= 0x90u)) valid = false;
			}
			if (valid) {
				if (hw_buf_append(b, s + i, seq_len) != 0) return -1;
				i += seq_len;
			} else {
				if (hw_buf_append_u8(b, '?') != 0) return -1;
				i++;
			}
		}
	}
	return hw_buf_append_u8(b, '"');
}

static int buf_json_str(hw_buf *b, const char *s) {
	return s ? buf_json_str_n(b, s, strlen(s)) : buf_puts(b, "\"\"");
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

static int js_append_utf8(char *out, size_t out_cap, size_t *w, unsigned cp) {
	if (!out || out_cap <= 1) return 0;
	char tmp[4];
	size_t n = 0;
	if (cp < 0x80u) {
		tmp[n++] = (char)cp;
	} else if (cp < 0x800u) {
		tmp[n++] = (char)(0xC0u | (cp >> 6));
		tmp[n++] = (char)(0x80u | (cp & 0x3Fu));
	} else if (cp < 0x10000u) {
		tmp[n++] = (char)(0xE0u | (cp >> 12));
		tmp[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
		tmp[n++] = (char)(0x80u | (cp & 0x3Fu));
	} else if (cp <= 0x10FFFFu) {
		tmp[n++] = (char)(0xF0u | (cp >> 18));
		tmp[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
		tmp[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
		tmp[n++] = (char)(0x80u | (cp & 0x3Fu));
	} else {
		tmp[n++] = '?';
	}
	if (*w + n < out_cap) {
		memcpy(out + *w, tmp, n);
		*w += n;
	}
	return 0;
}

static int js_parse_hex4(const char *p, unsigned *out) {
	unsigned val = 0;
	for (int i = 0; i < 4; i++) {
		char h = p[i];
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
	*out = val;
	return 0;
}

static int js_parse_string(json_scan *sc, char *out, size_t out_cap) {
	js_skip_ws(sc);
	if (sc->p >= sc->end || *sc->p != '"') return -1;
	sc->p++;
	size_t w = 0;
	while (sc->p < sc->end && *sc->p != '"') {
		unsigned char c = (unsigned char)*sc->p++;
		if (c < 0x20) return -1;
		if (c == '\\') {
			if (sc->p >= sc->end) return -1;
			unsigned char esc = (unsigned char)*sc->p++;
			if (esc == 'n') {
				c = '\n';
			} else if (esc == 'r') {
				c = '\r';
			} else if (esc == 't') {
				c = '\t';
			} else if (esc == 'b') {
				c = '\b';
			} else if (esc == 'f') {
				c = '\f';
			} else if (esc == '"' || esc == '\\' || esc == '/') {
				c = esc;
			} else if (esc == 'u') {
				if (sc->end - sc->p < 4) return -1;
				unsigned val = 0;
				if (js_parse_hex4(sc->p, &val) != 0) return -1;
				sc->p += 4;
				if (val >= 0xD800u && val <= 0xDBFFu) {
					if (sc->end - sc->p >= 6 && sc->p[0] == '\\' && sc->p[1] == 'u') {
						unsigned low = 0;
						if (js_parse_hex4(sc->p + 2, &low) == 0 && low >= 0xDC00u && low <= 0xDFFFu) {
							sc->p += 6;
							val = 0x10000u + (((val - 0xD800u) << 10) | (low - 0xDC00u));
						} else {
							val = '?';
						}
					} else {
						val = '?';
					}
				} else if (val >= 0xDC00u && val <= 0xDFFFu) {
					val = '?';
				}
				js_append_utf8(out, out_cap, &w, val);
				continue;
			} else {
				return -1;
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

static int js_copy_num_token(json_scan *sc, char tok[64]) {
	const char *start = sc->p;
	size_t n = 0;
	while (sc->p < sc->end) {
		char c = *sc->p;
		if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
			if (n + 1 >= 64) return -1;
			tok[n++] = c;
			sc->p++;
		} else {
			break;
		}
	}
	if (n == 0) {
		sc->p = start;
		return -1;
	}
	tok[n] = '\0';
	return 0;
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
	char tok[64];
	if (js_copy_num_token(sc, tok) != 0) return -1;
	char *endp = NULL;
	errno = 0;
	long long v = strtoll(tok, &endp, 10);
	if (errno == ERANGE || !endp || *endp != '\0') return -1;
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
	char tok[64];
	if (js_copy_num_token(sc, tok) != 0) return -1;
	char *endp = NULL;
	errno = 0;
	double v = strtod(tok, &endp);
	if (errno == ERANGE || !endp || *endp != '\0' || isnan(v) || isinf(v)) return -1;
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
		} else if (strcmp(key, "canonicalId") == 0) {
			rc = js_parse_str_or_null(sc, g->canonical_id, sizeof(g->canonical_id));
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
			g->year = (is_null || iv < 0 || iv > 9999) ? 0 : (int)iv;
		} else if (strcmp(key, "genre") == 0) {
			rc = js_parse_str_or_null(sc, g->genre, sizeof(g->genre));
		} else if (strcmp(key, "description") == 0) {
			rc = js_parse_str_or_null(sc, g->description, sizeof(g->description));
		} else if (strcmp(key, "visits") == 0) {
			rc = js_parse_i64_or_null(sc, &g->visits, &is_null);
			if (g->visits < 0) g->visits = 0;
		} else if (strcmp(key, "playing") == 0) {
			rc = js_parse_i64_or_null(sc, &g->playing, &is_null);
			if (g->playing < 0) g->playing = 0;
		} else if (strcmp(key, "upvotes") == 0) {
			rc = js_parse_i64_or_null(sc, &g->upvotes, &is_null);
			if (g->upvotes < 0) g->upvotes = 0;
		} else if (strcmp(key, "downvotes") == 0) {
			rc = js_parse_i64_or_null(sc, &g->downvotes, &is_null);
			if (g->downvotes < 0) g->downvotes = 0;
		} else if (strcmp(key, "likeRatio") == 0) {
			rc = js_parse_double_or_null(sc, &g->like_ratio, &g->has_like_ratio);
			if (g->has_like_ratio) {
				if (g->like_ratio < 0.0) g->like_ratio = 0.0;
				if (g->like_ratio > 1.0) g->like_ratio = 1.0;
			}
		} else if (strcmp(key, "favoritesCount") == 0) {
			rc = js_parse_i64_or_null(sc, &g->favorites_count, &is_null);
			if (g->favorites_count < 0) g->favorites_count = 0;
		} else if (strcmp(key, "maxPlayers") == 0) {
			rc = js_parse_i64_or_null(sc, &iv, &is_null);
			if (is_null || iv <= 0) {
				g->max_players = 12;
			} else if (iv > 1000) {
				g->max_players = 1000;
			} else {
				g->max_players = (int)iv;
			}
		} else if (strcmp(key, "variantCount") == 0) {
			rc = js_parse_i64_or_null(sc, &iv, &is_null);
			g->variant_count = (is_null || iv < 0 || iv > 100000) ? 0 : (int)iv;
		} else if (strcmp(key, "iconUrl") == 0) {
			rc = js_parse_str_or_null(sc, g->icon_url, sizeof(g->icon_url));
		} else if (strcmp(key, "thumbnailUrl") == 0) {
			rc = js_parse_str_or_null(sc, g->thumbnail_url, sizeof(g->thumbnail_url));
		} else if (strcmp(key, "source") == 0) {
			rc = js_parse_str_or_null(sc, g->source, sizeof(g->source));
		} else if (strcmp(key, "captureTimestamp") == 0) {
			rc = js_parse_str_or_null(sc, g->capture_timestamp, sizeof(g->capture_timestamp));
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
		if (games[i].place_id == cand->place_id) {
			omni_game *dst = &games[i];
			if (!dst->canonical_id[0] && cand->canonical_id[0]) {
				snprintf(dst->canonical_id, sizeof(dst->canonical_id), "%s", cand->canonical_id);
			}
			if (!dst->title[0] && cand->title[0]) snprintf(dst->title, sizeof(dst->title), "%s", cand->title);
			if (!dst->creator[0] && cand->creator[0]) {
				snprintf(dst->creator, sizeof(dst->creator), "%s", cand->creator);
			}
			if (!dst->era[0] && cand->era[0]) snprintf(dst->era, sizeof(dst->era), "%s", cand->era);
			if (!dst->genre[0] && cand->genre[0]) snprintf(dst->genre, sizeof(dst->genre), "%s", cand->genre);
			if (!dst->description[0] && cand->description[0]) {
				snprintf(dst->description, sizeof(dst->description), "%s", cand->description);
			}
			if (!dst->icon_url[0] && cand->icon_url[0]) {
				snprintf(dst->icon_url, sizeof(dst->icon_url), "%s", cand->icon_url);
			}
			if (!dst->thumbnail_url[0] && cand->thumbnail_url[0]) {
				snprintf(dst->thumbnail_url, sizeof(dst->thumbnail_url), "%s", cand->thumbnail_url);
			}
			if (!dst->source[0] && cand->source[0]) snprintf(dst->source, sizeof(dst->source), "%s", cand->source);
			if (!dst->capture_timestamp[0] && cand->capture_timestamp[0]) {
				snprintf(dst->capture_timestamp, sizeof(dst->capture_timestamp), "%s", cand->capture_timestamp);
			}
			if (dst->creator_user_id <= 0 && cand->creator_user_id > 0) dst->creator_user_id = cand->creator_user_id;
			if (dst->year <= 0 && cand->year > 0) dst->year = cand->year;
			if (cand->variant_count > dst->variant_count) dst->variant_count = cand->variant_count;
			if (cand->playing > dst->playing) dst->playing = cand->playing;
			if (cand->visits > dst->visits) dst->visits = cand->visits;
			if (cand->upvotes > dst->upvotes) dst->upvotes = cand->upvotes;
			if (cand->downvotes > dst->downvotes) dst->downvotes = cand->downvotes;
			if (cand->favorites_count > dst->favorites_count) dst->favorites_count = cand->favorites_count;
			if (!dst->has_like_ratio && cand->has_like_ratio) {
				dst->like_ratio = cand->like_ratio;
				dst->has_like_ratio = true;
			}
			if (cand->has_uncopylocked) dst->has_uncopylocked = true;
			return 1;
		}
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
					bool dup = false;
					for (size_t j = 0; j < sort_list->count; j++) {
						if (sort_list->place_ids[j] == g.place_id) {
							dup = true;
							break;
						}
					}
					if (!dup && sort_list->count < keep_limit && sort_list->count < OMNI_MAX_SORT_ITEMS) {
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
	    buf_puts(b, ",\"canonicalId\":") != 0 || buf_json_str(b, g->canonical_id) != 0 ||
	    buf_puts(b, ",\"source\":") != 0 || buf_json_str(b, g->source) != 0 ||
	    buf_puts(b, ",\"captureTimestamp\":") != 0 || buf_json_str(b, g->capture_timestamp) != 0 ||
	    buf_printf(b, ",\"variantCount\":%d,\"hasUncopylocked\":%s,\"isSponsored\":false}", g->variant_count,
	               g->has_uncopylocked ? "true" : "false") != 0) {
		return -1;
	}
	return 0;
}

static bool is_safe_local_thumb_url(const char *s) {
	if (!s || !*s) return false;
	if (strncmp(s, "/thumbs/", 8) != 0 && strncmp(s, "/uploads/assets/", 16) != 0 &&
	    strncmp(s, "/rbx/thumb/", 11) != 0 && strncmp(s, "/stomp/thumb/", 13) != 0) {
		return false;
	}
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p <= 0x20 || *p == 0x7f || *p == '\\') return false;
		if (*p == '%' && p[1] && p[2]) {
			int h1 = tolower((unsigned char)p[1]);
			int h2 = tolower((unsigned char)p[2]);
			if ((h1 == '2' && h2 == 'f') || (h1 == '5' && h2 == 'c')) return false;
			if (h1 == '2' && h2 == 'e' && p[3] == '%' && tolower((unsigned char)p[4]) == '2' &&
			    tolower((unsigned char)p[5]) == 'e') {
				return false;
			}
		}
	}
	if (strstr(s, "..") != NULL || strstr(s, "//") != NULL) return false;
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

	if (b.len == SIZE_MAX) {
		hw_buf_free(&b);
		return -1;
	}
	char *copy = malloc(b.len + 1u);
	if (!copy) {
		hw_buf_free(&b);
		return -1;
	}
	if (b.len > 0) memcpy(copy, b.data, b.len);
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
	bool fresh = (st->base_prefix != NULL && st->anon_json != NULL && !st->is_fallback && st->cache_gen == epoch &&
	              now >= st->cached_at && ((uint64_t)now - (uint64_t)st->cached_at) < OMNI_CACHE_TTL_SEC);
	pthread_rwlock_unlock(&st->lock);
	if (fresh) return 0;

	char *prefix = NULL;
	size_t prefix_len = 0;
	bool used_fallback = false;
	if (build_base_prefix(now, &prefix, &prefix_len, &used_fallback) != 0) return -1;

	static const char ANON_SUFFIX[] = "[],\"user\":null,\"nextPageToken\":null,\"isSessionExpired\":false}";
	size_t suffix_len = sizeof(ANON_SUFFIX) - 1u;
	if (prefix_len > SIZE_MAX - suffix_len - 1u) {
		free(prefix);
		return -1;
	}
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
	// Never overwrite a newer cache epoch or a real trending snapshot with a concurrent fallback build.
	if (st->base_prefix != NULL && st->anon_json != NULL &&
	    (st->cache_gen > epoch || (st->cache_gen == epoch && !st->is_fallback && used_fallback))) {
		pthread_rwlock_unlock(&st->lock);
		free(prefix);
		free(anon);
		return 0;
	}
	free(st->base_prefix);
	free(st->anon_json);
	st->base_prefix = prefix;
	st->base_prefix_len = prefix_len;
	st->anon_json = anon;
	st->anon_json_len = prefix_len + suffix_len;
	memcpy(st->anon_etag, etag, sizeof(st->anon_etag));
	// Do not pin fallback seed for 30s so real trending data replaces it immediately once loaded.
	st->cached_at = now;
	st->is_fallback = used_fallback;
	st->cache_gen = epoch;
	pthread_rwlock_unlock(&st->lock);
	return 0;
}

// ---- HTTP Handlers ----------------------------------------------------------------------------

static int handle_omni_bundle(omni_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_head) {
	if (ensure_cache_fresh(st) != 0) {
		add_extra_header(resp, "Cache-Control: no-store");
		add_extra_header(resp, "X-Content-Type-Options: nosniff");
		hw_app_http_resp_set_json(resp, 503, "{\"error\":\"bundle cache unavailable\"}");
		return 1;
	}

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
	int sess_db_err = 0;
	if (sess_fn) {
		char serr[128] = {0};
		int s_rc = sess_fn(req, st->pg, &sess, serr, sizeof(serr));
		if (s_rc > 0 && sess.account_id > 0) {
			has_user = 1;
		} else if (s_rc < 0) {
			// Session store error: never mark response publicly cacheable as anonymous.
			sess_db_err = 1;
		}
	}

	const char *inm = find_req_header(req, "If-None-Match");

	// Fast path: anonymous + no active rooms -> serve pre-cached payload with zero serialization.
	if (room_count == 0 && !has_user && !sess_db_err) {
		for (int attempt = 0; attempt < 2; attempt++) {
			pthread_rwlock_rdlock(&st->lock);
			if (!st->anon_json) {
				pthread_rwlock_unlock(&st->lock);
				if (attempt == 0 && ensure_cache_fresh(st) == 0) continue;
				add_extra_header(resp, "Cache-Control: no-store");
				add_extra_header(resp, "X-Content-Type-Options: nosniff");
				hw_app_http_resp_set_json(resp, 503, "{\"error\":\"bundle cache unavailable\"}");
				return 1;
			}
			char etag_hdr[96];
			snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s", st->anon_etag);
			const char *cc = "Cache-Control: public, max-age=30, stale-while-revalidate=60";
			if (etag_matches(inm, st->anon_etag)) {
				resp->status = 304;
				resp->content_type[0] = '\0';
				add_extra_header(resp, etag_hdr);
				add_extra_header(resp, cc);
				add_extra_header(resp, "X-Content-Type-Options: nosniff");
				add_extra_header(resp, "Vary: Cookie");
				pthread_rwlock_unlock(&st->lock);
				return 1;
			}
			const char *range_hdr = find_req_header(req, "Range");
			const char *if_range = find_req_header(req, "If-Range");
			size_t r_start = 0, r_end = 0;
			int r_rc = 0;
			if (range_hdr && (!if_range || etag_strong_match(if_range, st->anon_etag))) {
				r_rc = parse_byte_range(range_hdr, st->anon_json_len, &r_start, &r_end);
			}
			if (r_rc < 0) {
				char cr_hdr[96];
				snprintf(cr_hdr, sizeof(cr_hdr), "Content-Range: bytes */%zu", st->anon_json_len);
				resp->status = 416;
				resp->content_type[0] = '\0';
				add_extra_header(resp, etag_hdr);
				add_extra_header(resp, cc);
				add_extra_header(resp, cr_hdr);
				add_extra_header(resp, "Accept-Ranges: bytes");
				add_extra_header(resp, "X-Content-Type-Options: nosniff");
				add_extra_header(resp, "Vary: Cookie");
				pthread_rwlock_unlock(&st->lock);
				return 1;
			}
			const char *slice = st->anon_json;
			size_t slice_len = st->anon_json_len;
			if (r_rc > 0) {
				char cr_hdr[96];
				snprintf(cr_hdr, sizeof(cr_hdr), "Content-Range: bytes %zu-%zu/%zu", r_start, r_end, st->anon_json_len);
				resp->status = 206;
				add_extra_header(resp, cr_hdr);
				slice = st->anon_json + r_start;
				slice_len = (r_end - r_start) + 1u;
			} else {
				resp->status = 200;
			}
			memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
			add_extra_header(resp, etag_hdr);
			add_extra_header(resp, cc);
			add_extra_header(resp, "Accept-Ranges: bytes");
			add_extra_header(resp, "X-Content-Type-Options: nosniff");
			add_extra_header(resp, "Vary: Cookie");
			int rc = 0;
			if (is_head) {
				resp->head_content_length = (uint64_t)slice_len;
				resp->has_head_len = 1;
			} else {
				rc = hw_app_http_resp_set_body(resp, slice, slice_len);
			}
			pthread_rwlock_unlock(&st->lock);
			return rc == 0 ? 1 : -1;
		}
	}

	// Dynamic suffix path: reuse cached base_prefix + splice activeRooms and user summary.
	hw_buf b;
	hw_buf_init(&b);
	int rc = -1;
	for (int attempt = 0; attempt < 2; attempt++) {
		pthread_rwlock_rdlock(&st->lock);
		if (!st->base_prefix) {
			pthread_rwlock_unlock(&st->lock);
			if (attempt == 0 && ensure_cache_fresh(st) == 0) continue;
			hw_buf_free(&b);
			add_extra_header(resp, "Cache-Control: no-store");
			hw_app_http_resp_set_json(resp, 503, "{\"error\":\"bundle cache unavailable\"}");
			return 1;
		}
		rc = hw_buf_append(&b, st->base_prefix, st->base_prefix_len);
		pthread_rwlock_unlock(&st->lock);
		break;
	}

	if (rc == 0) rc = hw_buf_append_u8(&b, '[');
	size_t emitted_rooms = 0;
	for (size_t i = 0; rc == 0 && i < room_count; i++) {
		const hw_roblox_omni_room *r = &rooms[i];
		if (!r->id[0]) continue;
		if (emitted_rooms > 0 && hw_buf_append_u8(&b, ',') != 0) {
			rc = -1;
			break;
		}
		int64_t r_pid = r->place_id > 0 ? r->place_id : 0;
		int r_players = r->players > 0 ? r->players : 0;
		int r_max = r->max_players > 0 ? r->max_players : 12;
		if (buf_puts(&b, "{\"id\":") != 0 || buf_json_str_n(&b, r->id, sizeof(r->id)) != 0 ||
		    buf_printf(&b, ",\"placeId\":%" PRId64 ",\"place\":", r_pid) != 0 ||
		    buf_json_str_n(&b, r->place, sizeof(r->place)) != 0 || buf_puts(&b, ",\"title\":") != 0 ||
		    buf_json_str_n(&b, r->title, sizeof(r->title)) != 0 ||
		    buf_printf(&b, ",\"players\":%d,\"maxPlayers\":%d,\"isPrivate\":%s}", r_players, r_max,
		               r->is_private ? "true" : "false") != 0) {
			rc = -1;
			break;
		}
		emitted_rooms++;
	}
	if (rc == 0) rc = buf_puts(&b, "],\"user\":");
	if (rc == 0) {
		if (has_user) {
			const char *dn = sess.display_name[0] ? sess.display_name : sess.username;
			size_t dn_cap = sess.display_name[0] ? sizeof(sess.display_name) : sizeof(sess.username);
			if (buf_printf(&b, "{\"accountId\":%" PRId64 ",\"username\":", sess.account_id) != 0 ||
			    buf_json_str_n(&b, sess.username, sizeof(sess.username)) != 0 ||
			    buf_puts(&b, ",\"displayName\":") != 0 || buf_json_str_n(&b, dn, dn_cap) != 0 ||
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
	const char *cc = sess_db_err ? "Cache-Control: no-store"
	                             : (has_user ? "Cache-Control: private, max-age=15, stale-while-revalidate=60"
	                                         : "Cache-Control: public, max-age=15, stale-while-revalidate=60");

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

	const char *range_hdr = find_req_header(req, "Range");
	const char *if_range = find_req_header(req, "If-Range");
	size_t r_start = 0, r_end = 0;
	int r_rc = 0;
	if (range_hdr && (!if_range || etag_strong_match(if_range, etag))) {
		r_rc = parse_byte_range(range_hdr, b.len, &r_start, &r_end);
	}
	if (r_rc < 0) {
		char cr_hdr[96];
		snprintf(cr_hdr, sizeof(cr_hdr), "Content-Range: bytes */%zu", b.len);
		hw_buf_free(&b);
		resp->status = 416;
		resp->content_type[0] = '\0';
		add_extra_header(resp, etag_hdr);
		add_extra_header(resp, cc);
		add_extra_header(resp, cr_hdr);
		add_extra_header(resp, "Accept-Ranges: bytes");
		add_extra_header(resp, "X-Content-Type-Options: nosniff");
		add_extra_header(resp, "Vary: Cookie");
		return 1;
	}

	const uint8_t *slice = b.data;
	size_t slice_len = b.len;
	if (r_rc > 0) {
		char cr_hdr[96];
		snprintf(cr_hdr, sizeof(cr_hdr), "Content-Range: bytes %zu-%zu/%zu", r_start, r_end, b.len);
		resp->status = 206;
		add_extra_header(resp, cr_hdr);
		slice = b.data + r_start;
		slice_len = (r_end - r_start) + 1u;
	} else {
		resp->status = 200;
	}
	memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
	add_extra_header(resp, etag_hdr);
	add_extra_header(resp, cc);
	add_extra_header(resp, "Accept-Ranges: bytes");
	add_extra_header(resp, "X-Content-Type-Options: nosniff");
	add_extra_header(resp, "Vary: Cookie");
	if (is_head) {
		resp->head_content_length = (uint64_t)slice_len;
		resp->has_head_len = 1;
	} else {
		rc = hw_app_http_resp_set_body(resp, slice, slice_len);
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
		add_extra_header(resp, "X-Content-Type-Options: nosniff");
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
			add_extra_header(resp, "X-Content-Type-Options: nosniff");
			return 1;
		}
		int is_head = (strcmp(req->method, "HEAD") == 0);
		if (!is_head && strcmp(req->method, "GET") != 0) {
			add_extra_header(resp, "Allow: GET, HEAD, OPTIONS");
			add_extra_header(resp, "Cache-Control: no-store");
			add_extra_header(resp, "X-Content-Type-Options: nosniff");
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
		st->is_fallback = false;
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
