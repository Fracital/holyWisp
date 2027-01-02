/*
 * apps/roblox_trending.c - Pure-C11 loader and query engine for historical Roblox trending charts.
 */
#include "roblox_trending.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define TRENDING_MAX_FILE_BYTES (16u * 1024u * 1024u)
#define TRENDING_MAX_DEPTH      32

enum {
	ERA_2006_2010 = 0,
	ERA_2011_2014 = 1,
	ERA_2015_2018 = 2,
	ERA_2019_2022 = 3,
	ERA_2023_2026 = 4,
	ERA_ALL = 5,
	ERA_COUNT = 6,
};

enum {
	SORT_TRENDING = 0,
	SORT_TOP_VISITS = 1,
	SORT_MOST_PLAYING = 2,
	SORT_TOP_RATED = 3,
	SORT_UP_AND_COMING = 4,
	SORT_COUNT = 5,
};

static const char *const ERA_NAMES[ERA_COUNT] = {
    "2006-2010", "2011-2014", "2015-2018", "2019-2022", "2023-2026", "all",
};

static const char *const SORT_NAMES[SORT_COUNT] = {
    "trending", "top_visits", "most_playing", "top_rated", "up_and_coming",
};

typedef struct trending_item {
	int64_t place_id;
	int64_t universe_id;
	bool has_universe_id;
	char *canonical_id;
	char *title;
	char *creator;
	int64_t creator_user_id;
	bool has_creator_user_id;
	char *era;
	int year;
	bool has_year;
	char *genre;
	char *description;
	int64_t visits;
	bool has_visits;
	int64_t playing;
	bool has_playing;
	int64_t upvotes;
	bool has_upvotes;
	int64_t downvotes;
	bool has_downvotes;
	double like_ratio;
	bool has_like_ratio;
	int64_t favorites_count;
	bool has_favorites_count;
	int max_players;
	bool has_max_players;
	char *icon_url;
	char *thumbnail_url;
	int variant_count;
	bool has_uncopylocked;
	char *source;
	char *capture_timestamp;
} trending_item;

typedef struct trending_ranking {
	size_t *indices;
	size_t count;
} trending_ranking;

typedef struct trending_era_chart {
	trending_item *items;
	size_t item_count;
	trending_ranking rankings[SORT_COUNT];
} trending_era_chart;

typedef struct trending_dataset {
	char *generated_at;
	trending_era_chart eras[ERA_COUNT];
} trending_dataset;

// Guarded by g_trending_lock: readers hold rdlock, load/free hold wrlock.
static pthread_rwlock_t g_trending_lock = PTHREAD_RWLOCK_INITIALIZER;
static trending_dataset *g_trending_data = NULL;

// ---- Lookup helpers ---------------------------------------------------------------------------

static int era_from_name(const char *name) {
	if (!name || !name[0]) return ERA_ALL;
	for (int i = 0; i < ERA_COUNT; i++) {
		if (strcmp(name, ERA_NAMES[i]) == 0) return i;
	}
	return -1;
}

static int sort_from_name(const char *name) {
	if (!name || !name[0]) return SORT_TRENDING;
	for (int i = 0; i < SORT_COUNT; i++) {
		if (strcmp(name, SORT_NAMES[i]) == 0) return i;
	}
	if (strcmp(name, "top-visits") == 0) return SORT_TOP_VISITS;
	if (strcmp(name, "most-playing") == 0) return SORT_MOST_PLAYING;
	if (strcmp(name, "top-rated") == 0) return SORT_TOP_RATED;
	if (strcmp(name, "up-and-coming") == 0) return SORT_UP_AND_COMING;
	return -1;
}

// ---- Cleanup helpers --------------------------------------------------------------------------

static void item_clear(trending_item *it) {
	if (!it) return;
	free(it->canonical_id);
	free(it->title);
	free(it->creator);
	free(it->era);
	free(it->genre);
	free(it->description);
	free(it->icon_url);
	free(it->thumbnail_url);
	free(it->source);
	free(it->capture_timestamp);
	memset(it, 0, sizeof(*it));
}

static void era_chart_clear(trending_era_chart *c) {
	if (!c) return;
	for (size_t i = 0; i < c->item_count; i++) item_clear(&c->items[i]);
	free(c->items);
	for (int s = 0; s < SORT_COUNT; s++) free(c->rankings[s].indices);
	memset(c, 0, sizeof(*c));
}

static void dataset_free(trending_dataset *ds) {
	if (!ds) return;
	free(ds->generated_at);
	for (int e = 0; e < ERA_COUNT; e++) era_chart_clear(&ds->eras[e]);
	free(ds);
}

// ---- Minimal recursive-descent JSON parser ----------------------------------------------------

typedef struct json_cursor {
	const char *p;
	const char *end;
	int depth;
} json_cursor;

static void json_skip_ws(json_cursor *c) {
	while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) c->p++;
}

static int hex_nibble(char ch) {
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

static int parse_hex4(const char *p, uint32_t *out) {
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		int n = hex_nibble(p[i]);
		if (n < 0) return -1;
		v = (v << 4) | (uint32_t)n;
	}
	*out = v;
	return 0;
}

static int append_utf8(hw_buf *b, uint32_t cp) {
	uint8_t tmp[4];
	size_t n = 0;
	if (cp <= 0x7fu) {
		tmp[0] = (uint8_t)cp;
		n = 1;
	} else if (cp <= 0x7ffu) {
		tmp[0] = (uint8_t)(0xc0u | (cp >> 6));
		tmp[1] = (uint8_t)(0x80u | (cp & 0x3fu));
		n = 2;
	} else if (cp <= 0xffffu) {
		tmp[0] = (uint8_t)(0xe0u | (cp >> 12));
		tmp[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
		tmp[2] = (uint8_t)(0x80u | (cp & 0x3fu));
		n = 3;
	} else if (cp <= 0x10ffffu) {
		tmp[0] = (uint8_t)(0xf0u | (cp >> 18));
		tmp[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3fu));
		tmp[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
		tmp[3] = (uint8_t)(0x80u | (cp & 0x3fu));
		n = 4;
	} else {
		return -1;
	}
	return hw_buf_append(b, tmp, n);
}

// Parse a JSON string into a freshly malloc'd NUL-terminated UTF-8 string.
static int json_parse_string(json_cursor *c, char **out) {
	json_skip_ws(c);
	if (c->p >= c->end || *c->p != '"') {
		errno = EINVAL;
		return -1;
	}
	c->p++;
	hw_buf b;
	hw_buf_init(&b);
	while (c->p < c->end) {
		unsigned char ch = (unsigned char)*c->p;
		if (ch == '"') {
			c->p++;
			if (hw_buf_append_u8(&b, 0) != 0) goto fail;
			*out = (char *)b.data;
			return 0;
		}
		if (ch < 0x20u) {
			errno = EINVAL;
			goto fail;
		}
		if (ch != '\\') {
			const char *run = c->p;
			while (c->p < c->end) {
				unsigned char rc = (unsigned char)*c->p;
				if (rc == '"' || rc == '\\' || rc < 0x20u) break;
				c->p++;
			}
			if (hw_buf_append(&b, run, (size_t)(c->p - run)) != 0) goto fail;
			continue;
		}
		c->p++;
		if (c->p >= c->end) {
			errno = EINVAL;
			goto fail;
		}
		char esc = *c->p++;
		switch (esc) {
		case '"':
		case '\\':
		case '/':
			if (hw_buf_append_u8(&b, (uint8_t)esc) != 0) goto fail;
			break;
		case 'b':
			if (hw_buf_append_u8(&b, '\b') != 0) goto fail;
			break;
		case 'f':
			if (hw_buf_append_u8(&b, '\f') != 0) goto fail;
			break;
		case 'n':
			if (hw_buf_append_u8(&b, '\n') != 0) goto fail;
			break;
		case 'r':
			if (hw_buf_append_u8(&b, '\r') != 0) goto fail;
			break;
		case 't':
			if (hw_buf_append_u8(&b, '\t') != 0) goto fail;
			break;
		case 'u': {
			if (c->end - c->p < 4) {
				errno = EINVAL;
				goto fail;
			}
			uint32_t cp = 0;
			if (parse_hex4(c->p, &cp) != 0) {
				errno = EINVAL;
				goto fail;
			}
			c->p += 4;
			if (cp >= 0xd800u && cp <= 0xdbffu && c->end - c->p >= 6 && c->p[0] == '\\' && c->p[1] == 'u') {
				uint32_t low = 0;
				if (parse_hex4(c->p + 2, &low) == 0 && low >= 0xdc00u && low <= 0xdfffu) {
					c->p += 6;
					cp = 0x10000u + (((cp - 0xd800u) << 10) | (low - 0xdc00u));
				}
			}
			// Avoid embedded NUL (would truncate C strings) and lone UTF-16 surrogates (invalid UTF-8).
			if (cp == 0u || (cp >= 0xd800u && cp <= 0xdfffu)) cp = 0xfffdu;
			if (append_utf8(&b, cp) != 0) goto fail;
			break;
		}
		default:
			errno = EINVAL;
			goto fail;
		}
	}
	errno = EINVAL;
fail:
	hw_buf_free(&b);
	return -1;
}

static bool json_consume_null(json_cursor *c) {
	json_skip_ws(c);
	if (c->end - c->p >= 4 && memcmp(c->p, "null", 4) == 0) {
		c->p += 4;
		return true;
	}
	return false;
}

static int json_parse_nullable_string(json_cursor *c, char **out) {
	free(*out);
	*out = NULL;
	if (json_consume_null(c)) return 0;
	return json_parse_string(c, out);
}

static int json_parse_bool(json_cursor *c, bool *out) {
	json_skip_ws(c);
	if (c->end - c->p >= 4 && memcmp(c->p, "true", 4) == 0) {
		c->p += 4;
		*out = true;
		return 0;
	}
	if (c->end - c->p >= 5 && memcmp(c->p, "false", 5) == 0) {
		c->p += 5;
		*out = false;
		return 0;
	}
	errno = EINVAL;
	return -1;
}

static int json_parse_i64(json_cursor *c, int64_t *out) {
	json_skip_ws(c);
	if (c->p >= c->end) {
		errno = EINVAL;
		return -1;
	}
	char tmp[64];
	size_t n = 0;
	const char *start = c->p;
	if (*c->p == '-') c->p++;
	if (c->p >= c->end || *c->p < '0' || *c->p > '9') {
		errno = EINVAL;
		return -1;
	}
	if (*c->p == '0') {
		c->p++;
		if (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
			errno = EINVAL;
			return -1;
		}
	} else {
		while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++;
	}
	n = (size_t)(c->p - start);
	if (n == 0 || n >= sizeof(tmp)) {
		errno = EINVAL;
		return -1;
	}
	memcpy(tmp, start, n);
	tmp[n] = '\0';
	char *endp = NULL;
	errno = 0;
	long long v = strtoll(tmp, &endp, 10);
	if (errno != 0 || endp != tmp + n) {
		errno = EINVAL;
		return -1;
	}
	*out = (int64_t)v;
	return 0;
}

static int json_parse_nullable_i64(json_cursor *c, int64_t *out, bool *has_out) {
	if (json_consume_null(c)) {
		*out = 0;
		*has_out = false;
		return 0;
	}
	if (json_parse_i64(c, out) != 0) return -1;
	*has_out = true;
	return 0;
}

static int json_parse_nullable_int(json_cursor *c, int *out, bool *has_out) {
	int64_t v = 0;
	if (json_parse_nullable_i64(c, &v, has_out) != 0) return -1;
	if (*has_out && (v < INT32_MIN || v > INT32_MAX)) {
		errno = EINVAL;
		return -1;
	}
	*out = (int)v;
	return 0;
}

static int json_parse_nullable_double(json_cursor *c, double *out, bool *has_out) {
	if (json_consume_null(c)) {
		*out = 0.0;
		*has_out = false;
		return 0;
	}
	json_skip_ws(c);
	const char *start = c->p;
	if (c->p < c->end && *c->p == '-') c->p++;
	if (c->p >= c->end || *c->p < '0' || *c->p > '9') {
		errno = EINVAL;
		return -1;
	}
	if (*c->p == '0') {
		c->p++;
		if (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
			errno = EINVAL;
			return -1;
		}
	} else {
		while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++;
	}
	if (c->p < c->end && *c->p == '.') {
		c->p++;
		const char *frac_start = c->p;
		while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++;
		if (c->p == frac_start) {
			errno = EINVAL;
			return -1;
		}
	}
	if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
		c->p++;
		if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++;
		const char *exp_start = c->p;
		while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++;
		if (c->p == exp_start) {
			errno = EINVAL;
			return -1;
		}
	}
	size_t n = (size_t)(c->p - start);
	char tmp[64];
	if (n == 0 || n >= sizeof(tmp)) {
		errno = EINVAL;
		return -1;
	}
	memcpy(tmp, start, n);
	tmp[n] = '\0';
	char *endp = NULL;
	errno = 0;
	double v = strtod(tmp, &endp);
	if (errno != 0 || endp != tmp + n || isnan(v) || isinf(v)) {
		errno = EINVAL;
		return -1;
	}
	*out = v;
	*has_out = true;
	return 0;
}

static int json_skip_value(json_cursor *c);

static int json_skip_string(json_cursor *c) {
	json_skip_ws(c);
	if (c->p >= c->end || *c->p != '"') {
		errno = EINVAL;
		return -1;
	}
	c->p++;
	while (c->p < c->end) {
		unsigned char ch = (unsigned char)*c->p++;
		if (ch == '"') return 0;
		if (ch < 0x20u) {
			errno = EINVAL;
			return -1;
		}
		if (ch == '\\') {
			if (c->p >= c->end) {
				errno = EINVAL;
				return -1;
			}
			c->p++;
		}
	}
	errno = EINVAL;
	return -1;
}

static int json_skip_value(json_cursor *c) {
	json_skip_ws(c);
	if (c->p >= c->end) {
		errno = EINVAL;
		return -1;
	}
	if (*c->p == '"') return json_skip_string(c);
	if (*c->p == '{') {
		if (++c->depth > TRENDING_MAX_DEPTH) {
			errno = EINVAL;
			return -1;
		}
		c->p++;
		json_skip_ws(c);
		if (c->p < c->end && *c->p == '}') {
			c->p++;
			c->depth--;
			return 0;
		}
		for (;;) {
			if (json_skip_string(c) != 0) return -1;
			json_skip_ws(c);
			if (c->p >= c->end || *c->p != ':') {
				errno = EINVAL;
				return -1;
			}
			c->p++;
			if (json_skip_value(c) != 0) return -1;
			json_skip_ws(c);
			if (c->p >= c->end) {
				errno = EINVAL;
				return -1;
			}
			if (*c->p == ',') {
				c->p++;
				continue;
			}
			if (*c->p == '}') {
				c->p++;
				c->depth--;
				return 0;
			}
			errno = EINVAL;
			return -1;
		}
	}
	if (*c->p == '[') {
		if (++c->depth > TRENDING_MAX_DEPTH) {
			errno = EINVAL;
			return -1;
		}
		c->p++;
		json_skip_ws(c);
		if (c->p < c->end && *c->p == ']') {
			c->p++;
			c->depth--;
			return 0;
		}
		for (;;) {
			if (json_skip_value(c) != 0) return -1;
			json_skip_ws(c);
			if (c->p >= c->end) {
				errno = EINVAL;
				return -1;
			}
			if (*c->p == ',') {
				c->p++;
				continue;
			}
			if (*c->p == ']') {
				c->p++;
				c->depth--;
				return 0;
			}
			errno = EINVAL;
			return -1;
		}
	}
	// Primitive (true, false, null, or RFC 8259 number)
	size_t rem = (size_t)(c->end - c->p);
	if (rem >= 4 && memcmp(c->p, "true", 4) == 0) {
		c->p += 4;
		return 0;
	}
	if (rem >= 5 && memcmp(c->p, "false", 5) == 0) {
		c->p += 5;
		return 0;
	}
	if (rem >= 4 && memcmp(c->p, "null", 4) == 0) {
		c->p += 4;
		return 0;
	}
	if (*c->p == '-') c->p++;
	if (c->p >= c->end || *c->p < '0' || *c->p > '9') {
		errno = EINVAL;
		return -1;
	}
	if (*c->p == '0') {
		c->p++;
		if (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
			errno = EINVAL;
			return -1;
		}
	} else {
		while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++;
	}
	if (c->p < c->end && *c->p == '.') {
		c->p++;
		const char *frac_start = c->p;
		while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++;
		if (c->p == frac_start) {
			errno = EINVAL;
			return -1;
		}
	}
	if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
		c->p++;
		if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++;
		const char *exp_start = c->p;
		while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++;
		if (c->p == exp_start) {
			errno = EINVAL;
			return -1;
		}
	}
	return 0;
}

static int json_expect_char(json_cursor *c, char expected) {
	json_skip_ws(c);
	if (c->p >= c->end || *c->p != expected) {
		errno = EINVAL;
		return -1;
	}
	c->p++;
	return 0;
}

// ---- Schema-specific parsers ------------------------------------------------------------------

static int parse_item_obj(json_cursor *c, trending_item *it) {
	memset(it, 0, sizeof(*it));
	if (json_expect_char(c, '{') != 0) return -1;
	json_skip_ws(c);
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		return 0;
	}
	for (;;) {
		char *key = NULL;
		if (json_parse_string(c, &key) != 0) goto fail;
		if (json_expect_char(c, ':') != 0) {
			free(key);
			goto fail;
		}
		int rc = 0;
		if (strcmp(key, "placeId") == 0) {
			rc = json_parse_i64(c, &it->place_id);
		} else if (strcmp(key, "universeId") == 0) {
			rc = json_parse_nullable_i64(c, &it->universe_id, &it->has_universe_id);
		} else if (strcmp(key, "canonicalId") == 0) {
			rc = json_parse_nullable_string(c, &it->canonical_id);
		} else if (strcmp(key, "title") == 0) {
			rc = json_parse_nullable_string(c, &it->title);
		} else if (strcmp(key, "creator") == 0) {
			rc = json_parse_nullable_string(c, &it->creator);
		} else if (strcmp(key, "creatorUserId") == 0) {
			rc = json_parse_nullable_i64(c, &it->creator_user_id, &it->has_creator_user_id);
		} else if (strcmp(key, "era") == 0) {
			rc = json_parse_nullable_string(c, &it->era);
		} else if (strcmp(key, "year") == 0) {
			rc = json_parse_nullable_int(c, &it->year, &it->has_year);
		} else if (strcmp(key, "genre") == 0) {
			rc = json_parse_nullable_string(c, &it->genre);
		} else if (strcmp(key, "description") == 0) {
			rc = json_parse_nullable_string(c, &it->description);
		} else if (strcmp(key, "visits") == 0) {
			rc = json_parse_nullable_i64(c, &it->visits, &it->has_visits);
		} else if (strcmp(key, "playing") == 0) {
			rc = json_parse_nullable_i64(c, &it->playing, &it->has_playing);
		} else if (strcmp(key, "upvotes") == 0) {
			rc = json_parse_nullable_i64(c, &it->upvotes, &it->has_upvotes);
		} else if (strcmp(key, "downvotes") == 0) {
			rc = json_parse_nullable_i64(c, &it->downvotes, &it->has_downvotes);
		} else if (strcmp(key, "likeRatio") == 0) {
			rc = json_parse_nullable_double(c, &it->like_ratio, &it->has_like_ratio);
		} else if (strcmp(key, "favoritesCount") == 0) {
			rc = json_parse_nullable_i64(c, &it->favorites_count, &it->has_favorites_count);
		} else if (strcmp(key, "maxPlayers") == 0) {
			rc = json_parse_nullable_int(c, &it->max_players, &it->has_max_players);
		} else if (strcmp(key, "iconUrl") == 0) {
			rc = json_parse_nullable_string(c, &it->icon_url);
		} else if (strcmp(key, "thumbnailUrl") == 0) {
			rc = json_parse_nullable_string(c, &it->thumbnail_url);
		} else if (strcmp(key, "variantCount") == 0) {
			int64_t v = 0;
			rc = json_parse_i64(c, &v);
			if (rc == 0) {
				if (v < INT32_MIN || v > INT32_MAX) {
					errno = EINVAL;
					rc = -1;
				} else {
					it->variant_count = (int)v;
				}
			}
		} else if (strcmp(key, "hasUncopylocked") == 0) {
			rc = json_parse_bool(c, &it->has_uncopylocked);
		} else if (strcmp(key, "source") == 0) {
			rc = json_parse_nullable_string(c, &it->source);
		} else if (strcmp(key, "captureTimestamp") == 0) {
			rc = json_parse_nullable_string(c, &it->capture_timestamp);
		} else {
			rc = json_skip_value(c);
		}
		free(key);
		if (rc != 0) goto fail;

		json_skip_ws(c);
		if (c->p >= c->end) {
			errno = EINVAL;
			goto fail;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == '}') {
			c->p++;
			return 0;
		}
		errno = EINVAL;
		goto fail;
	}
fail:
	item_clear(it);
	return -1;
}

static int parse_items_array(json_cursor *c, trending_era_chart *chart) {
	if (json_expect_char(c, '[') != 0) return -1;
	json_skip_ws(c);
	if (c->p < c->end && *c->p == ']') {
		c->p++;
		return 0;
	}
	size_t cap = 32;
	chart->items = calloc(cap, sizeof(*chart->items));
	if (!chart->items) return -1;
	for (;;) {
		if (chart->item_count == cap) {
			if (cap > SIZE_MAX / 2 / sizeof(*chart->items)) {
				errno = ENOMEM;
				return -1;
			}
			size_t ncap = cap * 2;
			trending_item *ni = realloc(chart->items, ncap * sizeof(*ni));
			if (!ni) return -1;
			chart->items = ni;
			cap = ncap;
		}
		if (parse_item_obj(c, &chart->items[chart->item_count]) != 0) return -1;
		chart->item_count++;
		json_skip_ws(c);
		if (c->p >= c->end) {
			errno = EINVAL;
			return -1;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == ']') {
			c->p++;
			return 0;
		}
		errno = EINVAL;
		return -1;
	}
}

static int parse_ranking_array(json_cursor *c, trending_ranking *rk) {
	if (json_expect_char(c, '[') != 0) return -1;
	json_skip_ws(c);
	if (c->p < c->end && *c->p == ']') {
		c->p++;
		return 0;
	}
	size_t cap = 32;
	rk->indices = malloc(cap * sizeof(*rk->indices));
	if (!rk->indices) return -1;
	for (;;) {
		int64_t idx = 0;
		if (json_parse_i64(c, &idx) != 0 || idx < 0) {
			errno = EINVAL;
			return -1;
		}
		if (rk->count == cap) {
			if (cap > SIZE_MAX / 2 / sizeof(*rk->indices)) {
				errno = ENOMEM;
				return -1;
			}
			size_t ncap = cap * 2;
			size_t *ni = realloc(rk->indices, ncap * sizeof(*ni));
			if (!ni) return -1;
			rk->indices = ni;
			cap = ncap;
		}
		rk->indices[rk->count++] = (size_t)idx;
		json_skip_ws(c);
		if (c->p >= c->end) {
			errno = EINVAL;
			return -1;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == ']') {
			c->p++;
			return 0;
		}
		errno = EINVAL;
		return -1;
	}
}

static int parse_rankings_obj(json_cursor *c, trending_era_chart *chart) {
	if (json_expect_char(c, '{') != 0) return -1;
	json_skip_ws(c);
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		return 0;
	}
	for (;;) {
		char *key = NULL;
		if (json_parse_string(c, &key) != 0) return -1;
		if (json_expect_char(c, ':') != 0) {
			free(key);
			return -1;
		}
		int sidx = sort_from_name(key);
		free(key);
		int rc = 0;
		if (sidx >= 0) {
			free(chart->rankings[sidx].indices);
			chart->rankings[sidx].indices = NULL;
			chart->rankings[sidx].count = 0;
			rc = parse_ranking_array(c, &chart->rankings[sidx]);
		} else {
			rc = json_skip_value(c);
		}
		if (rc != 0) return -1;
		json_skip_ws(c);
		if (c->p >= c->end) {
			errno = EINVAL;
			return -1;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == '}') {
			c->p++;
			return 0;
		}
		errno = EINVAL;
		return -1;
	}
}

static int parse_era_chart_obj(json_cursor *c, trending_era_chart *chart) {
	if (json_expect_char(c, '{') != 0) return -1;
	json_skip_ws(c);
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		return 0;
	}
	for (;;) {
		char *key = NULL;
		if (json_parse_string(c, &key) != 0) return -1;
		if (json_expect_char(c, ':') != 0) {
			free(key);
			return -1;
		}
		int rc = 0;
		if (strcmp(key, "items") == 0) {
			for (size_t i = 0; i < chart->item_count; i++) item_clear(&chart->items[i]);
			free(chart->items);
			chart->items = NULL;
			chart->item_count = 0;
			rc = parse_items_array(c, chart);
		} else if (strcmp(key, "rankings") == 0) {
			rc = parse_rankings_obj(c, chart);
		} else {
			rc = json_skip_value(c);
		}
		free(key);
		if (rc != 0) return -1;
		json_skip_ws(c);
		if (c->p >= c->end) {
			errno = EINVAL;
			return -1;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == '}') {
			c->p++;
			break;
		}
		errno = EINVAL;
		return -1;
	}
	// Validate every ranking index is within bounds of chart->items.
	for (int s = 0; s < SORT_COUNT; s++) {
		for (size_t i = 0; i < chart->rankings[s].count; i++) {
			if (chart->rankings[s].indices[i] >= chart->item_count) {
				errno = EINVAL;
				return -1;
			}
		}
	}
	return 0;
}

static int parse_charts_obj(json_cursor *c, trending_dataset *ds) {
	if (json_expect_char(c, '{') != 0) return -1;
	json_skip_ws(c);
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		return 0;
	}
	for (;;) {
		char *key = NULL;
		if (json_parse_string(c, &key) != 0) return -1;
		if (json_expect_char(c, ':') != 0) {
			free(key);
			return -1;
		}
		int eidx = era_from_name(key);
		free(key);
		int rc = 0;
		if (eidx >= 0) {
			era_chart_clear(&ds->eras[eidx]);
			rc = parse_era_chart_obj(c, &ds->eras[eidx]);
		} else {
			rc = json_skip_value(c);
		}
		if (rc != 0) return -1;
		json_skip_ws(c);
		if (c->p >= c->end) {
			errno = EINVAL;
			return -1;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == '}') {
			c->p++;
			return 0;
		}
		errno = EINVAL;
		return -1;
	}
}

static int parse_root_obj(json_cursor *c, trending_dataset *ds) {
	bool saw_charts = false;
	if (json_expect_char(c, '{') != 0) return -1;
	json_skip_ws(c);
	if (c->p < c->end && *c->p == '}') {
		errno = EINVAL;
		return -1;
	}
	for (;;) {
		char *key = NULL;
		if (json_parse_string(c, &key) != 0) return -1;
		if (json_expect_char(c, ':') != 0) {
			free(key);
			return -1;
		}
		int rc = 0;
		if (strcmp(key, "generatedAt") == 0) {
			rc = json_parse_nullable_string(c, &ds->generated_at);
		} else if (strcmp(key, "charts") == 0) {
			saw_charts = true;
			rc = parse_charts_obj(c, ds);
		} else {
			rc = json_skip_value(c);
		}
		free(key);
		if (rc != 0) return -1;
		json_skip_ws(c);
		if (c->p >= c->end) {
			errno = EINVAL;
			return -1;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == '}') {
			c->p++;
			break;
		}
		errno = EINVAL;
		return -1;
	}
	if (!saw_charts) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}

// ---- JSON serialization helpers ---------------------------------------------------------------

static int buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static int buf_json_str(hw_buf *b, const char *s) {
	if (!s) return buf_puts(b, "null");
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	const unsigned char *p = (const unsigned char *)s;
	const unsigned char *run = p;
	for (; *p; p++) {
		unsigned char ch = *p;
		const char *esc = NULL;
		size_t elen = 0;
		char uesc[6];
		switch (ch) {
		case '"':
			esc = "\\\"";
			elen = 2;
			break;
		case '\\':
			esc = "\\\\";
			elen = 2;
			break;
		case '\b':
			esc = "\\b";
			elen = 2;
			break;
		case '\f':
			esc = "\\f";
			elen = 2;
			break;
		case '\n':
			esc = "\\n";
			elen = 2;
			break;
		case '\r':
			esc = "\\r";
			elen = 2;
			break;
		case '\t':
			esc = "\\t";
			elen = 2;
			break;
		default:
			if (ch < 0x20u) {
				static const char HEX[] = "0123456789abcdef";
				uesc[0] = '\\';
				uesc[1] = 'u';
				uesc[2] = '0';
				uesc[3] = '0';
				uesc[4] = HEX[(ch >> 4) & 0x0fu];
				uesc[5] = HEX[ch & 0x0fu];
				esc = uesc;
				elen = 6;
			}
			break;
		}
		if (esc) {
			if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
			if (hw_buf_append(b, esc, elen) != 0) return -1;
			run = p + 1;
		}
	}
	if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
	return hw_buf_append_u8(b, '"');
}

static int buf_json_i64(hw_buf *b, int64_t v) {
	char tmp[24];
	char *p = tmp + sizeof(tmp);
	int neg = v < 0;
	uint64_t u = neg ? ((uint64_t)(-(v + 1)) + 1u) : (uint64_t)v;
	do {
		*--p = (char)('0' + (u % 10u));
		u /= 10u;
	} while (u != 0);
	if (neg) *--p = '-';
	return hw_buf_append(b, p, (size_t)(tmp + sizeof(tmp) - p));
}

static int buf_json_opt_i64(hw_buf *b, int64_t v, bool has_v) {
	if (!has_v) return buf_puts(b, "null");
	return buf_json_i64(b, v);
}

static int buf_json_opt_int(hw_buf *b, int v, bool has_v) {
	if (!has_v) return buf_puts(b, "null");
	char tmp[32];
	snprintf(tmp, sizeof(tmp), "%d", v);
	return buf_puts(b, tmp);
}

static int buf_json_opt_ratio(hw_buf *b, double v, bool has_v) {
	if (!has_v || isnan(v) || isinf(v)) return buf_puts(b, "null");
	char tmp[64];
	int n = snprintf(tmp, sizeof(tmp), "%.4f", v);
	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		n = snprintf(tmp, sizeof(tmp), "%.6g", v);
		if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
	}
	return buf_puts(b, tmp);
}

static int append_item_json(hw_buf *b, const trending_item *it, size_t rank) {
	char rank_s[32];
	char var_s[32];
	snprintf(rank_s, sizeof(rank_s), "%zu", rank);
	snprintf(var_s, sizeof(var_s), "%d", it->variant_count);

	if (buf_puts(b, "{\"rank\":") != 0 || buf_puts(b, rank_s) != 0 || buf_puts(b, ",\"placeId\":") != 0 ||
	    buf_json_i64(b, it->place_id) != 0 || buf_puts(b, ",\"universeId\":") != 0 ||
	    buf_json_opt_i64(b, it->universe_id, it->has_universe_id) != 0 || buf_puts(b, ",\"canonicalId\":") != 0 ||
	    buf_json_str(b, it->canonical_id ? it->canonical_id : "") != 0 || buf_puts(b, ",\"title\":") != 0 ||
	    buf_json_str(b, it->title ? it->title : "") != 0 || buf_puts(b, ",\"creator\":") != 0 ||
	    buf_json_str(b, it->creator) != 0 || buf_puts(b, ",\"creatorUserId\":") != 0 ||
	    buf_json_opt_i64(b, it->creator_user_id, it->has_creator_user_id) != 0 || buf_puts(b, ",\"era\":") != 0 ||
	    buf_json_str(b, it->era ? it->era : "") != 0 || buf_puts(b, ",\"year\":") != 0 ||
	    buf_json_opt_int(b, it->year, it->has_year) != 0 || buf_puts(b, ",\"genre\":") != 0 ||
	    buf_json_str(b, it->genre) != 0 || buf_puts(b, ",\"description\":") != 0 ||
	    buf_json_str(b, it->description) != 0 || buf_puts(b, ",\"visits\":") != 0 ||
	    buf_json_opt_i64(b, it->visits, it->has_visits) != 0 || buf_puts(b, ",\"playing\":") != 0 ||
	    buf_json_opt_i64(b, it->playing, it->has_playing) != 0 || buf_puts(b, ",\"upvotes\":") != 0 ||
	    buf_json_opt_i64(b, it->upvotes, it->has_upvotes) != 0 || buf_puts(b, ",\"downvotes\":") != 0 ||
	    buf_json_opt_i64(b, it->downvotes, it->has_downvotes) != 0 || buf_puts(b, ",\"likeRatio\":") != 0 ||
	    buf_json_opt_ratio(b, it->like_ratio, it->has_like_ratio) != 0 || buf_puts(b, ",\"favoritesCount\":") != 0 ||
	    buf_json_opt_i64(b, it->favorites_count, it->has_favorites_count) != 0 ||
	    buf_puts(b, ",\"maxPlayers\":") != 0 || buf_json_opt_int(b, it->max_players, it->has_max_players) != 0 ||
	    buf_puts(b, ",\"iconUrl\":") != 0 || buf_json_str(b, it->icon_url) != 0 ||
	    buf_puts(b, ",\"thumbnailUrl\":") != 0 || buf_json_str(b, it->thumbnail_url) != 0 ||
	    buf_puts(b, ",\"variantCount\":") != 0 || buf_puts(b, var_s) != 0 ||
	    buf_puts(b, ",\"hasUncopylocked\":") != 0 || buf_puts(b, it->has_uncopylocked ? "true" : "false") != 0 ||
	    buf_puts(b, ",\"source\":") != 0 ||
	    buf_json_str(b, it->source ? it->source : "") != 0 || buf_puts(b, ",\"captureTimestamp\":") != 0 ||
	    buf_json_str(b, it->capture_timestamp) != 0 || hw_buf_append_u8(b, '}') != 0) {
		return -1;
	}
	return 0;
}

// ---- Public API -------------------------------------------------------------------------------

static FILE *open_trending_file(const char *path) {
	if (path && path[0]) {
		return fopen(path, "rb");
	}
	static const char *const candidates[] = {
	    HW_ROBLOX_TRENDING_SYSTEM_PATH,
	    HW_ROBLOX_TRENDING_DEFAULT_PATH,
	};
	for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
		FILE *fp = fopen(candidates[i], "rb");
		if (fp) return fp;
	}
	return NULL;
}

int hw_roblox_trending_load(const char *path) {
	FILE *fp = open_trending_file(path);
	if (!fp) return -1;

	char *raw = NULL;
	trending_dataset *ds = NULL;
	int rc = -1;

	struct stat st;
	if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode)) {
		errno = EINVAL;
		goto fail;
	}
	if (st.st_size <= 0 || (uint64_t)st.st_size > TRENDING_MAX_FILE_BYTES) {
		errno = EINVAL;
		goto fail;
	}
	if (fseek(fp, 0, SEEK_SET) != 0) goto fail;

	if ((uint64_t)st.st_size > SIZE_MAX - 1) {
		errno = EINVAL;
		goto fail;
	}
	size_t len = (size_t)st.st_size;
	raw = malloc(len + 1);
	if (!raw) goto fail;
	if (fread(raw, 1, len, fp) != len) {
		errno = EIO;
		goto fail;
	}
	raw[len] = '\0';

	ds = calloc(1, sizeof(*ds));
	if (!ds) goto fail;

	json_cursor cur = {.p = raw, .end = raw + len, .depth = 0};
	if (parse_root_obj(&cur, ds) != 0) goto fail;
	json_skip_ws(&cur);
	if (cur.p != cur.end) {
		errno = EINVAL;
		goto fail;
	}

	pthread_rwlock_wrlock(&g_trending_lock);
	trending_dataset *old = g_trending_data;
	g_trending_data = ds;
	ds = NULL;
	pthread_rwlock_unlock(&g_trending_lock);
	dataset_free(old);
	rc = 0;

fail:
	fclose(fp);
	free(raw);
	dataset_free(ds);
	return rc;
}

void hw_roblox_trending_free(void) {
	pthread_rwlock_wrlock(&g_trending_lock);
	trending_dataset *old = g_trending_data;
	g_trending_data = NULL;
	pthread_rwlock_unlock(&g_trending_lock);
	dataset_free(old);
}

int hw_roblox_trending_era_count(const char *era) {
	int eidx = era_from_name(era);
	if (eidx < 0) {
		errno = EINVAL;
		return -1;
	}
	pthread_rwlock_rdlock(&g_trending_lock);
	int count = -1;
	if (g_trending_data) {
		size_t n = g_trending_data->eras[eidx].item_count;
		if (n > (size_t)INT32_MAX) {
			errno = EOVERFLOW;
		} else {
			count = (int)n;
		}
	} else {
		errno = ENOENT;
	}
	pthread_rwlock_unlock(&g_trending_lock);
	return count;
}

int hw_roblox_trending_query_json(const char *era, const char *sort, int page, int limit, hw_buf *out_buf) {
	if (!out_buf || page < 1 || limit < 0) {
		errno = EINVAL;
		return -1;
	}
	int eidx = era_from_name(era);
	int sidx = sort_from_name(sort);
	if (eidx < 0 || sidx < 0) {
		errno = EINVAL;
		return -1;
	}
	if (limit == 0) limit = HW_ROBLOX_TRENDING_DEFAULT_LIMIT;
	if (limit > HW_ROBLOX_TRENDING_MAX_LIMIT) limit = HW_ROBLOX_TRENDING_MAX_LIMIT;

	hw_buf_clear(out_buf);

	pthread_rwlock_rdlock(&g_trending_lock);
	if (!g_trending_data) {
		pthread_rwlock_unlock(&g_trending_lock);
		errno = ENOENT;
		return -1;
	}

	const trending_era_chart *chart = &g_trending_data->eras[eidx];
	const trending_ranking *rk = &chart->rankings[sidx];
	size_t total = rk->count;
	size_t offset = total;
	if ((size_t)(page - 1) <= total / (size_t)limit) {
		size_t calc = (size_t)(page - 1) * (size_t)limit;
		if (calc < total) offset = calc;
	}
	size_t rem = total - offset;
	size_t take = (size_t)limit < rem ? (size_t)limit : rem;
	size_t end = offset + take;
	bool has_more = (end < total);

	char head[256];
	int hn = snprintf(head, sizeof(head),
	                  "{\"era\":\"%s\",\"sort\":\"%s\",\"page\":%d,\"limit\":%d,\"total\":%zu,\"hasMore\":%s",
	                  ERA_NAMES[eidx], SORT_NAMES[sidx], page, limit, total, has_more ? "true" : "false");
	if (hn < 0 || (size_t)hn >= sizeof(head)) {
		pthread_rwlock_unlock(&g_trending_lock);
		errno = EOVERFLOW;
		return -1;
	}

	int rc = 0;
	if (buf_puts(out_buf, head) != 0 || buf_puts(out_buf, ",\"generatedAt\":") != 0 ||
	    buf_json_str(out_buf, g_trending_data->generated_at) != 0 || buf_puts(out_buf, ",\"entries\":[") != 0) {
		rc = -1;
		goto done;
	}

	for (size_t i = offset; i < end; i++) {
		if (i > offset && hw_buf_append_u8(out_buf, ',') != 0) {
			rc = -1;
			goto done;
		}
		size_t item_idx = rk->indices[i];
		if (append_item_json(out_buf, &chart->items[item_idx], i + 1) != 0) {
			rc = -1;
			goto done;
		}
	}

	if (buf_puts(out_buf, "]}") != 0) {
		rc = -1;
		goto done;
	}

	// Keep a NUL byte just past len without advancing len so callers can inspect either
	// hw_buf_avail(out_buf) or treat hw_buf_head(out_buf) as a C string.
	if (hw_buf_reserve(out_buf, 1) != 0) {
		rc = -1;
		goto done;
	}
	out_buf->data[out_buf->len] = '\0';

done:
	pthread_rwlock_unlock(&g_trending_lock);
	if (rc != 0) hw_buf_clear(out_buf);
	return rc;
}
