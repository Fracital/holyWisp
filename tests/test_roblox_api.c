/*
 * tests/test_roblox_api.c - Golden JSON contract parity tests for Roblox API endpoints
 * captured in docs/roblox-parity/api-contracts.json.
 */
#include "holywisp/app.h"

#include "apps/roblox_api_compat.h"
#include "apps/roblox_trending.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t mock_wall_sec(void *ud) {
	return *(int64_t *)ud;
}

static int dispatch_req(const hw_app_registry *reg, const char *method, const char *path, const char *query,
                        const char *body, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query;
	if (body) {
		req.body = (const uint8_t *)body;
		req.body_len = strlen(body);
	}
	hw_app_http_resp_init(resp);
	return hw_app_registry_dispatch_http(reg, &req, resp);
}

static int resp_has_header_prefix(const hw_app_http_resp *resp, const char *prefix) {
	size_t plen = strlen(prefix);
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strncasecmp(resp->extra_headers[i], prefix, plen) == 0) return 1;
	}
	return 0;
}

static void assert_contract(const hw_app_registry *reg, const char *method, const char *path, const char *query,
                            const char *body, int expected_status, const char *const *required_keys, size_t key_count) {
	hw_app_http_resp resp;
	int rc = dispatch_req(reg, method, path, query, body, &resp);
	CHECK(rc == 1, "%s %s was not handled (rc=%d)", method, path, rc);
	CHECK(resp.status == expected_status, "%s %s expected %d, got %d", method, path, expected_status, resp.status);
	CHECK(strstr(resp.content_type, "application/json") != NULL, "%s %s content_type=%s", method, path,
	      resp.content_type);
	CHECK(resp_has_header_prefix(&resp, "X-Roblox-Edge:"), "%s %s missing X-Roblox-Edge header", method, path);
	CHECK(resp_has_header_prefix(&resp, "Roblox-Machine-Id:"), "%s %s missing Roblox-Machine-Id header", method, path);
	CHECK(resp_has_header_prefix(&resp, "X-Frame-Options:"), "%s %s missing X-Frame-Options header", method, path);
	CHECK(resp.body != NULL && resp.body_len > 0, "%s %s empty body", method, path);

	char *text = malloc(resp.body_len + 1);
	CHECK(text != NULL, "malloc");
	memcpy(text, resp.body, resp.body_len);
	text[resp.body_len] = '\0';
	CHECK(hw_test_json_valid(text), "%s %s invalid JSON: %s", method, path, text);

	for (size_t i = 0; i < key_count; i++) {
		CHECK(strstr(text, required_keys[i]) != NULL, "%s %s missing '%s' in: %s", method, path, required_keys[i],
		      text);
	}
	free(text);
	hw_app_http_resp_free(&resp);
}

static hw_app_registry *make_registry(int64_t *wall_clock) {
	hw_app_registry *reg = hw_app_registry_new();
	CHECK(reg != NULL, "registry_new");
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.wall_sec = mock_wall_sec;
	host.clock_ud = wall_clock;
	char err[128] = {0};
	CHECK_EQ(hw_app_registry_register(reg, hw_app_roblox_api_compat_v1(), &host, err, sizeof(err)), 0);
	return reg;
}

static void test_games_and_thumbnails_contracts(const hw_app_registry *reg) {
	static const char *const GAMES_KEYS[] = {
	    "\"canonicalUrlPath\":",      "\"isCommunityLicensed\":",
	    "\"isContentRestricted\":",   "\"isOfficiallyLicensed\":",
	    "\"untranslated_genre_l1\":", "\"sourceName\":null",
	    "\"sourceDescription\":null", "\"creator\":",
	    "\"isRNVAccount\":",          "\"allowedGearCategories\":[]",
	};
	assert_contract(reg, "GET", "/v1/games", "universeIds=1818", NULL, 200, GAMES_KEYS,
	                sizeof(GAMES_KEYS) / sizeof(GAMES_KEYS[0]));

	static const char *const PLAYABILITY_KEYS[] = {
	    "\"isPlayable\":true",          "\"playabilityStatus\":\"Playable\"",
	    "\"playableUxTreatment\":null", "\"privatePlaytestInfo\":null",
	    "\"universeId\":1818",          "\"unplayableDisplayText\":null",
	    "\"upsellUxTreatment\":null",
	};
	assert_contract(reg, "GET", "/v1/games/multiget-playability-status", "universeIds=1818", NULL, 200,
	                PLAYABILITY_KEYS, sizeof(PLAYABILITY_KEYS) / sizeof(PLAYABILITY_KEYS[0]));

	static const char *const MEDIA_KEYS[] = {
	    "\"altText\":", "\"approved\":true",  "\"assetType\":\"Image\"", "\"assetTypeId\":1",
	    "\"imageId\":", "\"videoHash\":null", "\"videoTitle\":null",
	};
	assert_contract(reg, "GET", "/v2/games/1818/media", NULL, NULL, 200, MEDIA_KEYS,
	                sizeof(MEDIA_KEYS) / sizeof(MEDIA_KEYS[0]));

	static const char *const THUMB_MULTIGET_KEYS[] = {
	    "\"universeId\":1818", "\"error\":null",          "\"thumbnails\":[",
	    "\"imageUrl\":",       "\"state\":\"Completed\"", "\"version\":\"TN3\"",
	};
	assert_contract(reg, "GET", "/v1/thumbnails/metadata", NULL, NULL, 200, (const char *const[]){"\"logRatio\":"}, 1);
	assert_contract(reg, "POST", "/v1/batch", NULL,
	                "[{\"requestId\":\"req1\",\"type\":\"GameIcon\",\"targetId\":1818,\"size\":\"150x150\"}]", 200,
	                (const char *const[]){"\"requestId\":\"req1\"", "\"errorCode\":0", "\"state\":\"Completed\""}, 3);
	assert_contract(reg, "GET", "/v1/games/multiget/thumbnails", "universeIds=1818", NULL, 200, THUMB_MULTIGET_KEYS,
	                sizeof(THUMB_MULTIGET_KEYS) / sizeof(THUMB_MULTIGET_KEYS[0]));
	assert_contract(
	    reg, "GET", "/v1/places/gameicons", "placeIds=1818", NULL, 200,
	    (const char *const[]){"\"targetId\":1818", "\"state\":\"Completed\"", "\"imageUrl\":", "\"version\":\"TN3\""},
	    4);
	assert_contract(reg, "GET", "/v1/universes/1818/badges", NULL, NULL, 200,
	                (const char *const[]){"\"awardingUniverse\":", "\"winRatePercentage\":92",
	                                      "\"nextPageCursor\":null", "\"previousPageCursor\":null"},
	                4);
	printf("ok games_and_thumbnails_contracts\n");
}

static void test_catalog_economy_groups_locale_contracts(const hw_app_registry *reg) {
	static const char *const CAT_META_KEYS[] = {
	    "\"LCEnabledInEditorAndCatalog\":",
	    "\"isCollectiblesEnabled\":",
	    "\"isDynamicHeadsEnabled\":",
	    "\"timeoutOn3dThumbnailRequestInMs\":",
	};
	assert_contract(reg, "GET", "/v1/catalog/metadata", NULL, NULL, 200, CAT_META_KEYS,
	                sizeof(CAT_META_KEYS) / sizeof(CAT_META_KEYS[0]));

	static const char *const NAV_KEYS[] = {
	    "\"allCategories\":",   "\"categories\":[",       "\"subcategories\":[",
	    "\"creatorFilters\":[", "\"priceFilters\":[",     "\"salesTypeFilters\":[",
	    "\"sortMenu\":",        "\"sortAggregations\":[", "\"sortOptions\":[",
	};
	assert_contract(reg, "GET", "/v1/search/navigation-menu-items", NULL, NULL, 200, NAV_KEYS,
	                sizeof(NAV_KEYS) / sizeof(NAV_KEYS[0]));

	assert_contract(reg, "POST", "/v1/topic/get-topics", NULL, "{}", 200,
	                (const char *const[]){"\"error\":null", "\"queries\":null", "\"topics\":[",
	                                      "\"displayName\":", "\"originalTopicName\":"},
	                5);

	static const char *const CAT_V2_KEYS[] = {
	    "\"bundledItems\":[",       "\"collectibleItemId\":",  "\"creatorHasVerifiedBadge\":",
	    "\"itemCreatedUtc\":",      "\"itemRestrictions\":[",  "\"lowestResalePrice\":",
	    "\"offSaleDeadline\":null", "\"taxonomy\":[",          "\"unitsAvailableForConsumption\":",
	    "\"keyword\":null",         "\"nextPageCursor\":null",
	};
	assert_contract(reg, "GET", "/v2/search/items/details", "limit=5", NULL, 200, CAT_V2_KEYS,
	                sizeof(CAT_V2_KEYS) / sizeof(CAT_V2_KEYS[0]));

	static const char *const ECON_ASSET_KEYS[] = {
	    "\"AssetId\":1028606",   "\"AssetTypeId\":",     "\"CollectibleItemId\":null",
	    "\"Creator\":{",         "\"CreatorTargetId\":", "\"HasVerifiedBadge\":true",
	    "\"PriceInRobux\":null", "\"TargetId\":1028606", "\"Updated\":",
	};
	assert_contract(reg, "GET", "/v2/assets/1028606/details", NULL, NULL, 200, ECON_ASSET_KEYS,
	                sizeof(ECON_ASSET_KEYS) / sizeof(ECON_ASSET_KEYS[0]));

	assert_contract(reg, "GET", "/v1/groups/metadata", NULL, NULL, 200,
	                (const char *const[]){"\"areGroupBansEnabled\":", "\"groupLimit\":", "\"showPreviousGroupNames\":"},
	                3);
	assert_contract(reg, "GET", "/v1/groups/search/metadata", NULL, NULL, 200,
	                (const char *const[]){"\"ShowFriendsGroupsSort\":", "\"SuggestedGroupKeywords\":["}, 2);
	assert_contract(reg, "GET", "/v1/groups/search", "keyword=Roblox", NULL, 200,
	                (const char *const[]){"\"totalResults\":0", "\"data\":[]", "\"previousPageCursor\":null"}, 3);
	assert_contract(reg, "GET", "/v1/users/156/groups/roles", NULL, NULL, 200, (const char *const[]){"\"data\":[]"}, 1);

	assert_contract(reg, "GET", "/v1/locales", NULL, NULL, 200,
	                (const char *const[]){"\"isEnabledForFullExperience\":true", "\"languageCode\":\"en\""}, 2);
	assert_contract(reg, "GET", "/v1/locales/user-localization-locus-supported-locales", NULL, NULL, 200,
	                (const char *const[]){"\"generalExperience\":", "\"showRobloxTranslations\":true",
	                                      "\"signupAndLogin\":", "\"ugc\":"},
	                4);
	printf("ok catalog_economy_groups_locale_contracts\n");
}

static void test_apis_microservices_and_errors(const hw_app_registry *reg) {
	assert_contract(reg, "GET", "/explore-api/v1/get-sort-ids", NULL, NULL, 200,
	                (const char *const[]){"\"genreToSortId\":", "\"obby_and_platformer\":", "\"survival\":"}, 3);
	assert_contract(reg, "GET", "/explore-api/v1/get-sorts", NULL, NULL, 200,
	                (const char *const[]){"\"header\":", "\"nextSortsPageToken\":", "\"sorts\":[",
	                                      "\"sortDisplayName\":", "\"topicLayoutData\":", "\"universeId\":"},
	                6);
	assert_contract(reg, "GET", "/search-api/omni-search", "searchQuery=Crossroads", NULL, 200,
	                (const char *const[]){"\"filteredSearchQuery\":null",
	                                      "\"paginationMethod\":", "\"searchResults\":[",
	                                      "\"canonicalUrlPath\":", "\"sorts\":[", "\"vertical\":"},
	                6);
	assert_contract(reg, "POST", "/experience-guidelines-api/experience-guidelines/get-age-recommendation", NULL,
	                "{\"universeId\":1818}", 200,
	                (const char *const[]){"\"ageRecommendationDetails\":", "\"descriptorUsages\":[",
	                                      "\"contentMaturity\":", "\"headerDisplayNameShort\":"},
	                4);
	assert_contract(reg, "GET", "/virtual-events/v1/universes/1818/virtual-events", NULL, NULL, 200,
	                (const char *const[]){"\"data\":[]", "\"nextPageCursor\":\"\"", "\"previousPageCursor\":\"\""}, 3);

	// All 10 captured guac-v2 bundles
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/app-policy", NULL, NULL, 200,
	                (const char *const[]){"\"AboutPageType\":", "\"AccountProviderName\":"}, 2);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/content-rating-logo", NULL, NULL, 200,
	                (const char *const[]){"\"displayBrazilRatingLogo\":", "\"displayItalyRatingLogo\":"}, 2);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/cookie-policy", NULL, NULL, 200,
	                (const char *const[]){"\"EssentialCookieList\":[]", "\"ShouldDisplayCookieBannerV3\":"}, 2);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/creator-hub-footer-link", NULL, NULL, 200,
	                (const char *const[]){"\"showGermanyOnlyLink\":"}, 1);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/creator-hub-store", NULL, NULL, 200,
	                (const char *const[]){"\"showCreatorStoreLink\":"}, 1);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/footer-ui", NULL, NULL, 200,
	                (const char *const[]){"\"IsPrivacyChoiceModalEnabled\":"}, 1);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/intl-auth-compliance", NULL, NULL, 200,
	                (const char *const[]){"\"disableSignupCheckbox\":"}, 1);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/vng-buy-robux", NULL, NULL, 200,
	                (const char *const[]){"\"shouldShowVng\":"}, 1);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/web-plus-identity-badge", NULL, NULL, 200,
	                (const char *const[]){"\"plusIdentityBadgeEnabled\":"}, 1);
	assert_contract(reg, "GET", "/guac-v2/v1/bundles/web-rename-friends", NULL, NULL, 200,
	                (const char *const[]){"\"renameFriendsToConnections\":"}, 1);

	// Auth/OIDC/PEP/ClientSettings/Telemetry/LMS
	assert_contract(reg, "GET", "/auth-token-service/v1/login/metadata", NULL, NULL, 200,
	                (const char *const[]){"\"IsCodeValidationDisplayed\":", "\"IsLoginCodeButtonDisplayed\":"}, 2);
	assert_contract(reg, "GET", "/otp-service/v1/metadata", NULL, NULL, 200,
	                (const char *const[]){"\"IsOtpEnabled\":", "\"OtpCodeLength\":6"}, 2);
	assert_contract(reg, "GET", "/asset-text-filter-settings/public/universe/1818", NULL, NULL, 200,
	                (const char *const[]){"\"Profanity\":false"}, 1);
	assert_contract(reg, "GET", "/universal-app-configuration/v1/behaviors/account-settings-ui/content", NULL, NULL,
	                200, (const char *const[]){"\"accountCountryPickerEnabled\":", "\"appThemesAccess\":"}, 2);
	assert_contract(reg, "GET", "/product-experimentation-platform/v1/projects/1/layers/CreatorHub.Navigation/values",
	                NULL, NULL, 200, (const char *const[]){"\"UpdatedIA\":null", "\"disableProducts\":["}, 2);
	assert_contract(reg, "POST", "/product-experimentation-platform/v1/projects/1/values", NULL, "{}", 200,
	                (const char *const[]){"\"Website.Login\":", "\"platformType\":", "\"projectId\":1"}, 3);
	assert_contract(reg, "GET", "/oauth/.well-known/openid-configuration", NULL, NULL, 200,
	                (const char *const[]){"\"authorization_endpoint\":", "\"jwks_uri\":", "\"token_endpoint\":"}, 3);
	assert_contract(reg, "GET", "/v2/client-version/WindowsPlayer", NULL, NULL, 200,
	                (const char *const[]){"\"bootstrapperVersion\":", "\"clientVersionUpload\":", "\"version\":"}, 3);
	assert_contract(reg, "GET", "/v2/settings/application/PCDesktopClient", NULL, NULL, 200,
	                (const char *const[]){"\"applicationSettings\":{"}, 1);
	assert_contract(reg, "POST", "/v1/passkey/StartAuthentication", NULL, "{}", 200,
	                (const char *const[]){"\"authenticationOptions\":", "\"sessionId\":"}, 2);
	assert_contract(reg, "POST", "/v1/traces", NULL, "{}", 200, (const char *const[]){"\"partialSuccess\":{}"}, 1);
	assert_contract(reg, "POST", "/beacon-api/v1/measurements", NULL, "[]", 200, (const char *const[]){"\"message\":"},
	                1);
	assert_contract(reg, "POST", "/rotating-client-service/v1/register", NULL, "{}", 200,
	                (const char *const[]){"\"robloxApiKeyBase64\":", "\"robloxSignature\":"}, 2);
	assert_contract(reg, "GET", "/recipe", NULL, NULL, 200,
	                (const char *const[]){"\"ctx\":{}", "\"pulse_delay\":", "\"targets\":["}, 3);

	// Captured 400 / 401 / 404 Roblox error envelopes
	assert_contract(reg, "GET", "/v1/users/null/groups/roles", NULL, NULL, 400,
	                (const char *const[]){"\"errors\":[", "\"code\":3", "\"userFacingMessage\":"}, 3);
	assert_contract(reg, "GET", "/v1/users/null/currency", NULL, NULL, 401,
	                (const char *const[]){"\"errors\":[", "\"code\":0", "\"subcode\":0"}, 3);
	assert_contract(reg, "GET", "/v1/assets/1028606/resellers", NULL, NULL, 401,
	                (const char *const[]){"\"errors\":[", "\"subcode\":0"}, 2);
	assert_contract(reg, "GET", "/v1/settings/universe/1818", NULL, NULL, 200,
	                (const char *const[]){"\"isVoiceEnabled\":true", "\"isUniverseEnabledForVoice\":true"}, 2);
	assert_contract(reg, "GET", "/v1/account/pin", NULL, NULL, 401,
	                (const char *const[]){"\"errors\":[", "\"subcode\":0"}, 2);
	assert_contract(reg, "GET", "/v2/passwords/current-status", NULL, NULL, 401,
	                (const char *const[]){"\"errors\":[", "\"subcode\":0"}, 2);
	assert_contract(reg, "GET", "/barista-feature-flags/v1/override-status", NULL, NULL, 401,
	                (const char *const[]){"\"errors\":[", "\"subcode\":0"}, 2);
	assert_contract(reg, "GET", "/v2/client-settings.json", NULL, NULL, 404,
	                (const char *const[]){"\"errors\":[", "\"message\":\"NotFound\""}, 2);
	assert_contract(reg, "GET", "/v2/client-version.json", NULL, NULL, 404,
	                (const char *const[]){"\"errors\":[", "\"message\":\"NotFound\""}, 2);
	printf("ok apis_microservices_and_errors\n");
}

int main(void) {
	hw_roblox_trending_free();
	int64_t now = 1770000000;
	hw_app_registry *reg = make_registry(&now);
	test_games_and_thumbnails_contracts(reg);
	test_catalog_economy_groups_locale_contracts(reg);
	test_apis_microservices_and_errors(reg);
	hw_app_registry_free(reg);
	return 0;
}
