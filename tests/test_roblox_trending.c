/*
 * tests/test_roblox_trending.c - Unit tests for historical Roblox trending dataset query module.
 */
#include "holywisp/buf.h"

#include "apps/roblox_trending.h"
#include "test.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void write_file_str(const char *path, const char *content) {
	FILE *fp = fopen(path, "wb");
	CHECK(fp != NULL, "fopen %s failed", path);
	size_t n = strlen(content);
	CHECK(fwrite(content, 1, n, fp) == n, "fwrite %s failed", path);
	fclose(fp);
}

static const char *find_real_trending_path(void) {
	const char *env = getenv("HW_TRENDING_PATH");
	if (env && env[0] && access(env, R_OK) == 0) return env;
	static const char *const candidates[] = {
#ifdef HW_CMAKE_SOURCE_DIR
	    HW_CMAKE_SOURCE_DIR "/tools/rbx-archive/trending.json",
#endif
	    "tools/rbx-archive/trending.json",
	    "../tools/rbx-archive/trending.json",
	    "../../tools/rbx-archive/trending.json",
	    "../../../tools/rbx-archive/trending.json",
	};
	for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
		if (access(candidates[i], R_OK) == 0) return candidates[i];
	}
	return NULL;
}

static void test_unloaded_and_invalid_args(void) {
	hw_roblox_trending_free();
	hw_roblox_trending_free(); // idempotent

	hw_buf b;
	hw_buf_init(&b);

	errno = 0;
	CHECK_EQ(hw_roblox_trending_era_count("all"), -1);
	CHECK_EQ(errno, ENOENT);

	errno = 0;
	CHECK_EQ(hw_roblox_trending_query_json("all", "trending", 1, 10, &b), -1);
	CHECK_EQ(errno, ENOENT);

	errno = 0;
	CHECK_EQ(hw_roblox_trending_query_json("all", "trending", 1, 10, NULL), -1);
	CHECK_EQ(errno, EINVAL);

	errno = 0;
	CHECK_EQ(hw_roblox_trending_query_json("all", "trending", 0, 10, &b), -1);
	CHECK_EQ(errno, EINVAL);

	errno = 0;
	CHECK_EQ(hw_roblox_trending_query_json("all", "trending", 1, -1, &b), -1);
	CHECK_EQ(errno, EINVAL);

	errno = 0;
	CHECK_EQ(hw_roblox_trending_query_json("1999-2005", "trending", 1, 10, &b), -1);
	CHECK_EQ(errno, EINVAL);

	errno = 0;
	CHECK_EQ(hw_roblox_trending_query_json("all", "unknown_sort", 1, 10, &b), -1);
	CHECK_EQ(errno, EINVAL);

	CHECK_EQ(hw_roblox_trending_load("/tmp/hw-roblox-trending-does-not-exist-999999.json"), -1);

	hw_buf_free(&b);
}

static void test_synthetic_fixture_nulls_and_reload(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-rbx-trending");
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp failed");

	char valid_path[256];
	char bad_path[256];
	char oob_path[256];
	snprintf(valid_path, sizeof(valid_path), "%s/valid.json", dir);
	snprintf(bad_path, sizeof(bad_path), "%s/bad.json", dir);
	snprintf(oob_path, sizeof(oob_path), "%s/oob.json", dir);

	write_file_str(
	    valid_path,
	    "{\"version\":1,\"generatedAt\":\"2026-12-20T08:00:00Z\",\"charts\":{"
	    "\"2006-2010\":{\"items\":["
	    "{\"placeId\":1818,\"universeId\":13058,\"canonicalId\":\"classic-crossroads\","
	    "\"title\":\"Classic \\\"Crossroads\\\"\",\"creator\":\"ROBLOX\",\"creatorUserId\":1,"
	    "\"era\":\"2006-2010\",\"year\":2007,\"genre\":\"Fighting\",\"description\":\"Line1\\nLine2\","
	    "\"visits\":40259486,\"playing\":21,\"upvotes\":95770,\"downvotes\":10959,\"likeRatio\":0.8973,"
	    "\"favoritesCount\":322082,\"maxPlayers\":8,\"iconUrl\":null,\"thumbnailUrl\":null,"
	    "\"variantCount\":12,\"hasUncopylocked\":true,\"source\":\"wayback+modern\",\"captureTimestamp\":null},"
	    "{\"placeId\":192800,\"universeId\":null,\"canonicalId\":\"work-at-a-pizza-place\","
	    "\"title\":\"Work at a Pizza Place\",\"creator\":null,\"creatorUserId\":null,"
	    "\"era\":\"2006-2010\",\"year\":null,\"genre\":null,\"description\":null,"
	    "\"visits\":null,\"playing\":null,\"upvotes\":null,\"downvotes\":null,\"likeRatio\":null,"
	    "\"favoritesCount\":null,\"maxPlayers\":null,\"iconUrl\":null,\"thumbnailUrl\":null,"
	    "\"variantCount\":3,\"hasUncopylocked\":false,\"source\":\"wayback\",\"captureTimestamp\":\"20090601120000\"}"
	    "],\"rankings\":{\"trending\":[0,1],\"top_visits\":[0,1],\"most_playing\":[0,1],"
	    "\"top_rated\":[0,1],\"up_and_coming\":[1,0]}},"
	    "\"all\":{\"items\":["
	    "{\"placeId\":1818,\"universeId\":13058,\"canonicalId\":\"classic-crossroads\","
	    "\"title\":\"Classic \\\"Crossroads\\\"\",\"creator\":\"ROBLOX\",\"creatorUserId\":1,"
	    "\"era\":\"2006-2010\",\"year\":2007,\"genre\":\"Fighting\",\"description\":\"Line1\\nLine2\","
	    "\"visits\":40259486,\"playing\":21,\"upvotes\":95770,\"downvotes\":10959,\"likeRatio\":0.8973,"
	    "\"favoritesCount\":322082,\"maxPlayers\":8,\"iconUrl\":null,\"thumbnailUrl\":null,"
	    "\"variantCount\":12,\"hasUncopylocked\":true,\"source\":\"wayback+modern\",\"captureTimestamp\":null}"
	    "],\"rankings\":{\"trending\":[0],\"top_visits\":[0],\"most_playing\":[0],"
	    "\"top_rated\":[0],\"up_and_coming\":[0]}}}}");

	write_file_str(bad_path, "{not valid json");
	write_file_str(oob_path, "{\"charts\":{\"all\":{\"items\":[],\"rankings\":{\"trending\":[0]}}}}");

	CHECK_EQ(hw_roblox_trending_load(valid_path), 0);
	CHECK_EQ(hw_roblox_trending_era_count("2006-2010"), 2);
	CHECK_EQ(hw_roblox_trending_era_count("all"), 1);
	CHECK_EQ(hw_roblox_trending_era_count("2023-2026"), 0);

	// Failed reloads must preserve the active snapshot.
	CHECK_EQ(hw_roblox_trending_load(bad_path), -1);
	CHECK_EQ(hw_roblox_trending_load(oob_path), -1);
	CHECK_EQ(hw_roblox_trending_era_count("2006-2010"), 2);

	hw_buf b;
	hw_buf_init(&b);

	// Page 1, limit 1 -> item 0, hasMore: true.
	CHECK_EQ(hw_roblox_trending_query_json("2006-2010", "trending", 1, 1, &b), 0);
	const char *json = (const char *)hw_buf_head(&b);
	CHECK(hw_test_json_valid(json), "invalid JSON: %s", json);
	CHECK(strstr(json, "\"total\":2") != NULL, "total 2");
	CHECK(strstr(json, "\"hasMore\":true") != NULL, "hasMore true");
	CHECK(strstr(json, "\"rank\":1") != NULL, "rank 1");
	CHECK(strstr(json, "\"placeId\":1818") != NULL, "placeId 1818");
	CHECK(strstr(json, "\"likeRatio\":0.8973") != NULL, "likeRatio 0.8973");
	CHECK(strstr(json, "\"hasUncopylocked\":true") != NULL, "hasUncopylocked true");

	// Page 2, limit 1 -> item 1 with strict null preservation, hasMore: false.
	CHECK_EQ(hw_roblox_trending_query_json("2006-2010", "trending", 2, 1, &b), 0);
	json = (const char *)hw_buf_head(&b);
	CHECK(hw_test_json_valid(json), "invalid JSON: %s", json);
	CHECK(strstr(json, "\"hasMore\":false") != NULL, "hasMore false");
	CHECK(strstr(json, "\"rank\":2") != NULL, "rank 2");
	CHECK(strstr(json, "\"placeId\":192800") != NULL, "placeId 192800");
	CHECK(strstr(json, "\"visits\":null") != NULL, "visits must stay null");
	CHECK(strstr(json, "\"playing\":null") != NULL, "playing must stay null");
	CHECK(strstr(json, "\"upvotes\":null") != NULL, "upvotes must stay null");
	CHECK(strstr(json, "\"likeRatio\":null") != NULL, "likeRatio must stay null");
	CHECK(strstr(json, "\"captureTimestamp\":\"20090601120000\"") != NULL, "captureTimestamp preserved");

	// Hyphenated sort alias -> normalized sort name & ranking order [1, 0].
	CHECK_EQ(hw_roblox_trending_query_json("2006-2010", "up-and-coming", 1, 1, &b), 0);
	json = (const char *)hw_buf_head(&b);
	CHECK(hw_test_json_valid(json), "invalid JSON: %s", json);
	CHECK(strstr(json, "\"sort\":\"up_and_coming\"") != NULL, "normalized sort");
	CHECK(strstr(json, "\"placeId\":192800") != NULL, "up_and_coming #1 is 192800");

	// Out-of-range page returns empty entries array, not error.
	CHECK_EQ(hw_roblox_trending_query_json("2006-2010", "trending", 9, 10, &b), 0);
	json = (const char *)hw_buf_head(&b);
	CHECK(hw_test_json_valid(json), "invalid JSON: %s", json);
	CHECK(strstr(json, "\"entries\":[]") != NULL, "empty entries on past-end page");
	CHECK(strstr(json, "\"hasMore\":false") != NULL, "hasMore false on past-end page");

	hw_buf_free(&b);
	hw_roblox_trending_free();

	unlink(valid_path);
	unlink(bad_path);
	unlink(oob_path);
	rmdir(dir);
}

static void test_real_dataset_all_eras_and_sorts(void) {
	const char *path = find_real_trending_path();
	CHECK(path != NULL, "tools/rbx-archive/trending.json not found");
	CHECK_EQ(hw_roblox_trending_load(path), 0);

	static const char *const eras[] = {
	    "2006-2010", "2011-2014", "2015-2018", "2019-2022", "2023-2026", "all",
	};
	static const char *const sorts[] = {
	    "trending", "top_visits", "most_playing", "top_rated", "up_and_coming",
	};

	hw_buf b;
	hw_buf_init(&b);

	for (size_t ei = 0; ei < sizeof(eras) / sizeof(eras[0]); ei++) {
		int cnt = hw_roblox_trending_era_count(eras[ei]);
		CHECK(cnt > 0, "era %s has %d games (expected > 0)", eras[ei], cnt);
		for (size_t si = 0; si < sizeof(sorts) / sizeof(sorts[0]); si++) {
			CHECK_EQ(hw_roblox_trending_query_json(eras[ei], sorts[si], 1, 5, &b), 0);
			const char *json = (const char *)hw_buf_head(&b);
			CHECK(hw_buf_avail(&b) > 0, "non-empty output for %s/%s", eras[ei], sorts[si]);
			CHECK(hw_test_json_valid(json), "invalid JSON for %s/%s", eras[ei], sorts[si]);
			char expected_era[64];
			char expected_sort[64];
			snprintf(expected_era, sizeof(expected_era), "\"era\":\"%s\"", eras[ei]);
			snprintf(expected_sort, sizeof(expected_sort), "\"sort\":\"%s\"", sorts[si]);
			CHECK(strstr(json, expected_era) != NULL, "missing %s", expected_era);
			CHECK(strstr(json, expected_sort) != NULL, "missing %s", expected_sort);
			CHECK(strstr(json, "\"rank\":1") != NULL, "missing rank 1 for %s/%s", eras[ei], sorts[si]);
		}
	}

	// Defaults (NULL era, NULL sort, limit 0) -> all / trending / 20.
	CHECK_EQ(hw_roblox_trending_query_json(NULL, NULL, 1, 0, &b), 0);
	const char *top = (const char *)hw_buf_head(&b);
	CHECK(hw_test_json_valid(top), "invalid default JSON");
	CHECK(strstr(top, "\"era\":\"all\"") != NULL, "default era all");
	CHECK(strstr(top, "\"sort\":\"trending\"") != NULL, "default sort trending");
	CHECK(strstr(top, "\"limit\":20") != NULL, "default limit 20");
	CHECK(strstr(top, "Brookhaven RP") != NULL, "Brookhaven RP in top 20");
	CHECK(strstr(top, "Murder Mystery 2") != NULL, "Murder Mystery 2 in top 20");
	CHECK(strstr(top, "Blox Fruits") != NULL, "Blox Fruits in top 20");
	CHECK(strstr(top, "Natural Disaster Survival") != NULL, "Natural Disaster Survival in top 20");
	CHECK(strstr(top, "Work at a Pizza Place") != NULL, "Work at a Pizza Place in top 20");

	// Limit clamping: limit > HW_ROBLOX_TRENDING_MAX_LIMIT clamps to 100.
	CHECK_EQ(hw_roblox_trending_query_json("all", "top_visits", 1, 500, &b), 0);
	top = (const char *)hw_buf_head(&b);
	CHECK(hw_test_json_valid(top), "invalid clamped JSON");
	CHECK(strstr(top, "\"limit\":100") != NULL, "limit clamped to 100");

	hw_buf_free(&b);
	hw_roblox_trending_free();
}

int main(void) {
	RUN(test_unloaded_and_invalid_args);
	RUN(test_synthetic_fixture_nulls_and_reload);
	RUN(test_real_dataset_all_eras_and_sorts);
	return 0;
}
