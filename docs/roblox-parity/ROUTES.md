# Roblox Live Route & API Contract Map

Captured: `2026-12-20T21:23:23.117Z`  
Routes scraped: **24** | Unique endpoints: **140** | API hosts probed: **5**  
Mode: Unauthenticated read-only headless Chrome CDP (rate-limited <= 2 req/s, zero cookies/tokens logged, key names only).

## 1. Route Map Overview

| Route | HTTP | Final URL | Auth Gate / Notes | XHR/Fetch Endpoints |
| --- | --- | --- | --- | ---: |
| `/` | 200 | `https://www.roblox.com/` | title: `Roblox: Play Free Online Games - Sign Up to Play` | 12 |
| `/home` | 200 | `https://www.roblox.com/Login` | redirects to login; title: `Log in to Roblox` | 17 |
| `/catalog` | 200 | `https://www.roblox.com/catalog?taxonomy=tZsUsd2BqGViQrJ9Vs3Wah&salesTypeFilter=1` | redirected; title: `Shop Roblox Catalog, Marketplace & Avatar Store ` | 30 |
| `/games/1818` | 200 | `https://www.roblox.com/games/1818/Crossroads` | redirected; title: `Crossroads \| Play on Roblox` | 37 |
| `/discover` | 200 | `https://www.roblox.com/charts?device=computer&country=us` | redirected; title: `Top Roblox Games` | 12 |
| `/library` | 404 | `https://www.roblox.com/library` | title: `Roblox` | 12 |
| `/avatar` | 404 | `https://www.roblox.com/avatar` | title: `Roblox` | 11 |
| `/avatar/editor` | 404 | `https://www.roblox.com/avatar/editor` | title: `Roblox` | 11 |
| `/groups` | 200 | `https://www.roblox.com/search/communities` | redirected; title: `Communities - Roblox` | 17 |
| `/marketplace` | 404 | `https://www.roblox.com/marketplace` | title: `Roblox` | 10 |
| `/search/users` | 200 | `https://www.roblox.com/search/users` | title: `People - Roblox` | 14 |
| `/search` | 404 | `https://www.roblox.com/search` | title: `Roblox` | 11 |
| `/develop` | 200 | `https://www.roblox.com/login?returnUrl=https%3a%2f%2fapis.roblox.com%2foauth%2fv1%2fauthorize%3fclient_id%3d4273917941353191905%26response_type%3dnone%26redirect_uri%3dhttps%253a%252f%252fcreate.roblox.com%252fdashboard%252fcreations%26scope%3dopenid%26prompt%3dnone%26rlt%3d[REDACTED]` | redirects to login; title: `Log in to Roblox` | 75 |
| `/create` | 200 | `https://create.roblox.com/landing` | redirected; title: `Roblox Creator Hub` | 45 |
| `/plugins` | 404 | `https://www.roblox.com/plugins` | title: `Roblox` | 10 |
| `/docs` | 404 | `https://www.roblox.com/docs` | title: `Roblox` | 11 |
| `/friends` | 200 | `https://www.roblox.com/NewLogin?ReturnUrl=%2Fusers%2Ffriends` | redirected; title: `Log in to Roblox` | 18 |
| `/messages` | 404 | `https://www.roblox.com/messages` | title: `Roblox` | 11 |
| `/notifications` | 404 | `https://www.roblox.com/notifications` | title: `Roblox` | 11 |
| `/settings` | 404 | `https://www.roblox.com/settings` | title: `Roblox` | 12 |
| `/membership` | 404 | `https://www.roblox.com/membership` | title: `Roblox` | 11 |
| `/giftcards` | 200 | `https://www.roblox.com/giftcards` | title: `Buy Roblox & Robux Gift Cards Online` | 5 |
| `/codes` | 404 | `https://www.roblox.com/codes` | title: `Roblox` | 10 |
| `/referrals` | 404 | `https://www.roblox.com/referrals` | title: `Roblox` | 11 |

## 2. Deduplicated Endpoint Table (Browser XHR/Fetch + Direct API Probes)

| Method | URL Pattern | Status | Query Keys | Body Keys | Top-Level Response Schema | Observed On |
| --- | --- | --- | --- | --- | --- | --- |
| `GET` | `https://ams2-128-116-21-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog |
| `GET` | `https://api.roblox.com/marketplace/productinfo` | — | `assetId` | `—` | `—` | probe:api.roblox.com |
| `GET` | `https://api.roblox.com/users/get-by-username` | — | `username` | `—` | `—` | probe:api.roblox.com |
| `POST` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | 200 | `—` | `identifier, labelValues, name, value` | `{}` | /, /home, /catalog, /games/1818 (+17) |
| `GET` | `https://apis.roblox.com/asset-text-filter-settings/public/universe/:id` | 200 | `urlLocale` | `—` | `{Profanity}` | /games/1818 |
| `GET` | `https://apis.roblox.com/auth-token-service/v1/login/metadata` | 200 | `urlLocale` | `—` | `{IsCodeValidationDisplayed, IsLoginCodeButtonDisplayed, ShouldEnableCrossDeviceLoginConfirmerExperiments, ShouldEnableCrossDeviceLoginInitiatorExperiments}` | /home, /develop, /friends |
| `GET` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/content-access-and-inventory/flags` | 401 | `—` | `—` | `{errors}` | /develop |
| `GET` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-business/flags` | 401 | `—` | `—` | `{errors}` | /develop, /create |
| `GET` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-creations/flags` | 401 | `—` | `—` | `{errors}` | /develop |
| `GET` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/groups/flags` | 401 | `—` | `—` | `{errors}` | /develop, /create |
| `GET` | `https://apis.roblox.com/barista-feature-flags/v1/override-status` | 401 | `—` | `—` | `{errors}` | /develop, /create |
| `POST` | `https://apis.roblox.com/beacon-api/v1/measurements` | 200 | `urlLocale` | `[].jsonData,metricName` | `{message}` | /, /catalog, /library, /groups |
| `POST` | `https://apis.roblox.com/experience-guidelines-api/experience-guidelines/get-age-recommendation` | 200 | `urlLocale` | `universeId` | `{ageRecommendationDetails, contentLanguage, headerDisplayName, headerDisplayNameShort}` | /games/1818 |
| `POST` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | 200 | `—` | `<body:application/x-protobuf>` | `—` | /games/1818, /library, /avatar, /avatar/editor (+14) |
| `POST` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | 200 | `—` | `<body:application/x-protobuf>` | `—` | /, /home, /catalog, /games/1818 (+19) |
| `GET` | `https://apis.roblox.com/explore-api/v1/get-sort-ids` | 200 | `urlLocale` | `—` | `{genreToSortId}` | /games/1818 |
| `GET` | `https://apis.roblox.com/explore-api/v1/get-sorts` | 200 | `cpuCores, maxMemory, maxResolution, sessionId, urlLocale` | `—` | `{header, nextSortsPageToken, sorts}` | /discover, probe:apis.roblox.com |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` | 200 | `urlLocale` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /home, /catalog, /games/1818, /search/users (+2) |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/content-rating-logo` | 200 | `urlLocale` | `—` | `{displayBrazilRatingLogo, displayItalyRatingLogo}` | /home, /develop, /friends |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | 200 | `urlLocale` | `—` | `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}` | /, /home, /catalog, /games/1818 (+20) |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` | 200 | `—` | `—` | `{showGermanyOnlyLink}` | /develop, /create |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` | 200 | `—` | `—` | `{showCreatorStoreLink}` | /develop, /create |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | 200 | `urlLocale` | `—` | `{IsPrivacyChoiceModalEnabled}` | /, /home, /catalog, /games/1818 (+19) |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` | 200 | `urlLocale` | `—` | `{disableSignupCheckbox}` | /home, /catalog, /games/1818, /discover (+17) |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/vng-buy-robux` | 200 | `urlLocale` | `—` | `{shouldShowVng}` | /catalog |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | 200 | `urlLocale` | `—` | `{plusIdentityBadgeEnabled}` | /search/users |
| `GET` | `https://apis.roblox.com/guac-v2/v1/bundles/web-rename-friends` | 200 | `urlLocale` | `—` | `{connectionsToFriendsRenameEnabled, renameFriendsToConnections}` | /search/users |
| `GET` | `https://apis.roblox.com/music-discovery/v1/experience-songs` | 200 | `limit, universeId` | `—` | `—` | /games/1818 |
| `GET` | `https://apis.roblox.com/oauth/.well-known/openid-configuration` | 200 | `—` | `—` | `{authorization_endpoint, claims_supported, code_challenge_methods_supported, id_token_signing_alg_values_supported, introspection_endpoint, issuer, jwks_uri, registration_endpoint, …}` | /develop |
| `GET` | `https://apis.roblox.com/otp-service/v1/metadata` | 200 | `Origin, urlLocale` | `—` | `{IsOtpEnabled, OtpCodeLength}` | /home, /develop, /friends |
| `GET` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values` | 200 | `parameters` | `—` | `{searchVersion}` | /develop, /create |
| `GET` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values` | 200 | `parameters` | `—` | `{UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2}` | /develop, /create |
| `GET` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values` | 200 | `parameters` | `—` | `{UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2}` | /develop, /create |
| `GET` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values` | 200 | `parameters` | `—` | `{enableTalentHubV2M2}` | /develop, /create |
| `GET` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/Website.Login.CrossDeviceLogin.DisplayCode/values` | 200 | `parameters, urlLocale` | `—` | `{alt_device_specific_instruction, alt_instruction, alt_title}` | /home, /develop, /friends |
| `POST` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | 200 | `urlLocale` | `layers` | `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}` | /home, /catalog, /games/1818, /discover (+17) |
| `GET` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven` | 200 | `pathname` | `—` | `<non-json:text/javascript>` | /home, /catalog, /games/1818, /discover (+17) |
| `POST` | `https://apis.roblox.com/rotating-client-service/v1/register` | 200, 429 | `—` | `identifier, key` | `{errors, robloxApiKeyBase64, robloxSignature}` | /, /home, /catalog, /games/1818 (+18) |
| `GET` | `https://apis.roblox.com/search-api/omni-search` | 200 | `searchQuery, sessionId` | `—` | `{filteredSearchQuery, nextPageToken, paginationMethod, sdui, searchResults, sorts, vertical}` | probe:apis.roblox.com |
| `GET` | `https://apis.roblox.com/universal-app-configuration/v1/behaviors/account-settings-ui/content` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | probe:apis.roblox.com |
| `GET` | `https://apis.roblox.com/virtual-events/v1/universes/:id/virtual-events` | 200 | `fromUtc, urlLocale` | `—` | `{data, nextPageCursor, previousPageCursor}` | /games/1818 |
| `GET` | `https://assetdelivery.roblox.com/v2/asset` | 429 | `ContentRepresentationPriorityList, Id` | `—` | `{errors}` | / |
| `GET` | `https://auth.roblox.com/v1/account/pin` | 401 | `—` | `—` | `{errors}` | probe:auth.roblox.com |
| `POST` | `https://auth.roblox.com/v1/passkey/StartAuthentication` | 200 | `urlLocale` | `—` | `{authenticationOptions, sessionId}` | /home, /develop, /friends |
| `GET` | `https://auth.roblox.com/v2/passwords/current-status` | 401 | `—` | `—` | `{errors}` | probe:auth.roblox.com |
| `GET` | `https://badges.roblox.com/v1/universes/:id/badges` | 200 | `languageCode, limit, sortOrder, urlLocale` | `—` | `{data, nextPageCursor, previousPageCursor}` | /games/1818 |
| `GET` | `https://bom2-128-116-47-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog |
| `GET` | `https://catalog.roblox.com/v1/catalog/metadata` | 200 | `urlLocale` | `—` | `{LCEnabledInEditorAndCatalog, autocompleteAvatarSearchNumToDisplay, autocompleteOmniSearchNumToDisplay, categoryOptimizationEnabled, is3dInEachItemCardAbTestingEnabled, is3dInEachItemCardEnabled, isAutocompleteEnabled, isCatalogAdsRowOnRecommendedPageEnabled, …}` | /catalog |
| `GET` | `https://catalog.roblox.com/v1/search/navigation-menu-items` | 200 | `urlLocale` | `—` | `{allCategories, categories, categoriesWithCreator, creatorFilters, customRobuxFilter, defaultCategory, defaultCategoryIdForRecommendedSearch, defaultCreator, …}` | /catalog |
| `POST` | `https://catalog.roblox.com/v1/topic/get-topics` | 200 | `urlLocale` | `items, maxResult, selectTopics` | `{error, queries, topics}` | /catalog |
| `GET` | `https://catalog.roblox.com/v2/search/items/details` | 200 | `categoryFilter, limit, salesTypeFilter, taxonomy, urlLocale` | `—` | `{data, keyword, nextPageCursor, previousPageCursor}` | /catalog |
| `GET` | `https://cdg2-128-116-13-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog, /games/1818 |
| `GET` | `https://clientsettingscdn.roblox.com/v2/client-settings.json` | 404 | `—` | `—` | `{errors}` | probe:clientsettingscdn.roblox.com |
| `GET` | `https://clientsettingscdn.roblox.com/v2/client-version.json` | 404 | `—` | `—` | `{errors}` | probe:clientsettingscdn.roblox.com |
| `GET` | `https://clientsettingscdn.roblox.com/v2/client-version/WindowsPlayer` | 200 | `—` | `—` | `{bootstrapperVersion, clientVersionUpload, version}` | probe:clientsettingscdn.roblox.com |
| `GET` | `https://clientsettingscdn.roblox.com/v2/settings/application/PCDesktopClient` | 200 | `—` | `—` | `{applicationSettings}` | probe:clientsettingscdn.roblox.com |
| `GET` | `https://contentdelivery.roblox.com/test-50kb` | 200 | `—` | `—` | `<non-json:image/png>` | /games/1818 |
| `GET` | `https://dfw2-128-116-95-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog |
| `GET` | `https://economy.roblox.com/v1/assets/:id/resellers` | 401 | `limit` | `—` | `{errors}` | probe:economy.roblox.com |
| `GET` | `https://economy.roblox.com/v1/users/null/currency` | 401 | `urlLocale` | `—` | `{errors}` | /catalog |
| `GET` | `https://economy.roblox.com/v2/assets/:id/details` | 200 | `—` | `—` | `{AssetId, AssetTypeId, CollectibleItemId, CollectibleProductId, CollectiblesItemDetails, ContentRatingTypeId, Created, Creator, …}` | probe:economy.roblox.com |
| `GET` | `https://ecsv2.roblox.com/www/e.png` | 200 | `btn, ctx, errorMessage, errorName, evt, feedCollectionIds, feedComponentTypes, feedItemPositions, gid, lt, pageContext, preAuthLandingPageSessionInfo, url, dataUpdateDurationMs, fcp, lcp, pageKey, requestStatus, sduiTreeBuildDurationMs, startSource, state, timeToFirstSduiPaintMs, totalDurationMs, ttfb, actionType, attributionId, componentType, contentType, httpReferrer, impressionThreshold, interactionUuid, itemId, placeId, shareLinkId, shareLinkType, universeId` | `—` | `<non-json:image/png>` | /, /home, /catalog, /games/1818 (+18) |
| `GET` | `https://fra4-128-116-44-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /games/1818 |
| `GET` | `https://games.roblox.com/v1/games` | 200 | `languageCode, universeIds, urlLocale` | `—` | `{data}` | /games/1818, /create |
| `GET` | `https://games.roblox.com/v1/games/multiget-playability-status` | 200 | `universeIds, urlLocale` | `—` | `[{isPlayable, playabilityStatus, playableUxTreatment, privatePlaytestInfo, universeId, unplayableDisplayText, …}]` | /games/1818 |
| `GET` | `https://games.roblox.com/v1/games/recommendations/game/:id` | 200 | `maxRows, urlLocale` | `—` | `{games, nextPaginationKey}` | /games/1818 |
| `GET` | `https://games.roblox.com/v2/games/:id/media` | 200 | `urlLocale` | `—` | `{data}` | /games/1818 |
| `GET` | `https://groups.roblox.com/v1/groups/metadata` | 200 | `urlLocale` | `—` | `{areGroupBansEnabled, areProfileGroupsHidden, canEnableGroupNotifications, currentGroupCount, groupLimit, groupStatusMaxLength, isGroupDetailsPolicyEnabled, showPreviousGroupNames}` | /groups |
| `GET` | `https://groups.roblox.com/v1/groups/search` | 200 | `keyword, urlLocale` | `—` | `{data, keyword, nextPageCursor, previousPageCursor, totalResults}` | /groups |
| `GET` | `https://groups.roblox.com/v1/groups/search/metadata` | 200 | `urlLocale` | `—` | `{ShowFriendsGroupsSort, SuggestedGroupKeywords}` | /groups |
| `GET` | `https://groups.roblox.com/v1/users/null/groups/roles` | 400 | `urlLocale` | `—` | `{errors}` | /groups |
| `GET` | `https://gru1-128-116-86-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog |
| `GET` | `https://lms-aws-us-east-1-lim-1a.roblox.com/1x1.png` | 200 | `—` | `—` | `<non-json:image/png>` | /games/1818 |
| `GET` | `https://lms-aws-us-east-2.roblox.com/1x1.png` | 200 | `—` | `—` | `<non-json:image/png>` | /catalog |
| `GET` | `https://lms.roblox.com/recipe` | 200 | `iteration` | `—` | `{ctx, name, next, pulse_delay, pulse_timeout, pulses, targets, type}` | /catalog, /games/1818 |
| `GET` | `https://locale.roblox.com/v1/locales` | 200 | `urlLocale` | `—` | `{data}` | /giftcards |
| `GET` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | 200 | `urlLocale` | `—` | `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}` | /, /home, /games/1818, /develop (+2) |
| `POST` | `https://metrics.roblox.com/v1/games/report-event` | 200 | `name, urlLocale` | `<json-string>` | `{}` | /, /games/1818 |
| `GET` | `https://metrics.roblox.com/v1/thumbnails/metadata` | 200 | `—` | `—` | `{logRatio}` | /, /home, /catalog, /games/1818 (+18) |
| `GET` | `https://mia4-128-116-45-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /games/1818 |
| `GET` | `https://mnl2-128-116-33-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog |
| `GET` | `https://ord2-128-116-48-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /games/1818 |
| `GET` | `https://pulsar.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /games/1818 |
| `GET` | `https://sea1-128-116-115-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /games/1818 |
| `GET` | `https://silver.roblox.com/_/_/1px.gif` | — | `—` | `—` | `—` | /catalog, /games/1818 |
| `GET` | `https://sin2-128-116-97-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog |
| `GET` | `https://sin6-128-116-54-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /catalog |
| `GET` | `https://syd1-128-116-51-3.roblox.com/_/_/1px.gif` | 200 | `—` | `—` | `<non-json:image/gif>` | /games/1818 |
| `POST` | `https://thumbnails.roblox.com/v1/batch` | 200 | `urlLocale` | `[].format,requestId,size,targetId,type, [].format,requestId,size,targetId,token,type,version` | `{data}` | /, /catalog, /discover, /groups |
| `GET` | `https://thumbnails.roblox.com/v1/games/multiget/thumbnails` | 200 | `countPerUniverse, defaults, format, size, universeIds` | `—` | `{data}` | /create |
| `GET` | `https://thumbnails.roblox.com/v1/places/gameicons` | 200 | `format, placeIds, returnPolicy, size` | `—` | `{data}` | /create |
| `POST` | `https://tracing.roblox.com/v1/traces` | 200 | `—` | `—` | `{partialSuccess}` | /settings |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CommonUI.Controls.json` | 200 | `—` | `—` | `{Action.Accept, Action.AcceptAll, Action.Agree, Action.Allow, Action.Apply, Action.Approve, Action.Back, Action.BuyRobux, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Advanced.json` | 200 | `—` | `—` | `{Description.DisableConfirmationV2, Description.DisableConfirmationV3, Description.ForAccountSessionProtectionOffV2, Description.ForAccountSessionProtectionOnV2, Description.NoProtection, Description.NoProtectionWarning, Description.NoProtectionWarningV2, Description.PasswordVerification, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AgreementsUpdate.json` | 200 | `—` | `—` | `{Button.Accept, Button.Reject, Description.AgreementsUpdate, Description.EnterElectronicSignature, Description.ReviewStatementsToSubmit, Heading.AgreementsUpdate, Label.ChildrenPrivacyPolicy, Label.ConsentFlow, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Analytics.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AssetTypes.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AvatarAnalytics.json` | 200 | `—` | `—` | `{Action.AvatarZeroState, Description.AvatarZeroState, Description.ExportFromTransactionPage, Description.SalesRevenueDateRange, Description.SalesRevenueDateSummary, Description.SeeAllAvatarItems, Heading.AvatarItems, Heading.AvatarZeroState, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Community.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Controls.json` | 200 | `—` | `—` | `{Action.Accept, Action.Acknowledge, Action.Add, Action.AddVideo, Action.Agree, Action.Apply, Action.Back, Action.Cancel, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Creations.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DataCollectionSettings.json` | 200 | `—` | `—` | `{Action.Contribute, Action.LearnMore, Description.ConfirmSubmission1, Description.DataSharing1, Description.DataSharing2, Description.DataSharing3, Heading.ConfirmSubmission, Heading.DataSharing, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DeveloperProducts.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DevEx.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Error.json` | 200 | `—` | `—` | `{Action.BackToProduct, Action.FailedToLoadPage, Action.ReturnToProduct1, Action.ReturnToProduct2, Description.AccessDenied, Description.AccessDeniedAgeOrRegion, Description.BadRequest, Description.FailedToLoadPage, …}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Features.json` | 200 | `—` | `—` | `{Label.CreatorDashboard, Label.DevEx}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.FiatPaidAccess.json` | 200 | `—` | `—` | `{Action.Cancel, Action.Close, Action.Retry, Action.SendRequest, Description.CleanModHistory, Description.CleanModHistoryShort, Description.ConnectTipalti, Description.ConnectTipaltiShort, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameStringTranslation.json` | 200 | `—` | `—` | `{Description.LockTranslation, Label.AddEntry, Label.AffectedLanguages, Label.ApplyChanges, Label.AutomaticTranslation, Label.Cancel, Label.CancelOnlyFirstCharCap, Label.ClearAll, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameTranslation.json` | 200 | `—` | `—` | `{Action.Back, Action.Cancel, Action.Delete, Action.Remove, Action.Save, Action.Upload, Description.Characters, Description.ReviewImage, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Home.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Landing.json` | 200 | `—` | `—` | `{Action.AccessCreatorHub, Action.DownloadStudio, Action.GetRobloxStudio, Action.ManageMyContent, Action.StartCreating, Action.StartCreatingWithStudio, Action.VisitCreatorHub, Description.AnalyticsTool, …}` | /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Licenses.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.MarketplaceOnboarding.json` | 200 | `—` | `—` | `{Acrtion.EditAccount, Action.Edit, Action.EditInformation, Action.EnableTwoStepVerification, Action.LearnMore, Action.Next, Action.ReadMore, Action.Verify, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Navigation.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Notifications.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Organization.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PageTitles.json` | 200 | `—` | `—` | `{Heading.CategoryCloudServices, Heading.CategoryCreatorAnalytics, Heading.CategoryCreatorComments, Heading.CategoryCreatorExperiencePermissions, Heading.CategoryCreatorGroups, Heading.CategoryCreatorMonetizationTools, Heading.CategoryCreatorOutreach, Heading.CategoryCreatorStore, …}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Passes.json` | 200 | `—` | `—` | `{Action.CancelSale, Action.ConfigurePass, Action.CreatePass, Action.ManagePasses, Description.CurrentListEmpty, Description.ItemForPromotions, Description.RequiresDynamicPrices, Description.SalesLimitReached, …}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PlayerFeedback.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Preferences.json` | 200 | `—` | `—` | `{Description.BetaMachineTranslations, Description.BetaMachineTranslationsWithoutLink, Description.DocumentationLanguage, Description.SetPreferenceFailed, Description.SetPreferenceSuccessful, Description.SyncDevice, Description.SyncWWW, Heading.Appearance, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PublicReach.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RevenueShareAgreements.json` | 200 | `—` | `—` | `{Heading.RevenueShare, Label.SearchRecipients}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RightsPortal.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RoadMap.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Settings.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ShareLinkAnalytics.json` | 200 | `—` | `—` | `{Description.ASPS, Description.BookingsPerReactivationSpender, Description.BookingsPerSignupSpender, Description.EmptyState, Description.EstimatedAffiliatePayout, Description.LifetimeLinkMetrics, Description.LinkVisits, Description.QualifiedReactivationSpenders, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.StoreAnalytics.json` | 200 | `—` | `—` | `{Action.StoreZeroState, Action.StoreZeroState.ViewItems, Description.Adoption, Description.OpportunityRank, Description.SearchVolume, Description.StoreOpportunityInsights, Heading.CreatorStoreItems, Heading.RevenueAndSales, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.TalentHubV2.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.TaxDocumentation.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Wallet.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.APIReference.json` | 200 | `—` | `—` | `{Description.DefaultValue, Description.TypeArray, Description.TypeDictionary, Description.TypeObjects, Description.TypeVariant, Description.TypeVoid, Label.API, Label.APIReference, …}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Common.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Navigation.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Search.json` | 200 | `—` | `—` | `{Description.NoSearchResultsFound, Description.SearchScreenReaderHelpText, Description.SearchTooltip, Label.Article, Label.AskAssistant, Label.AskAssistantAbout, Label.FilterByCategory, Label.GoToPage, …}` | /develop |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Privacy.json` | 200 | `—` | `—` | `{Action.Close, Action.Ok, Body.Error, Body.GpcDetectedSettingDisabledEligible, Body.GpcDetectedSettingDisabledIneligible, Body.GpcDetectedSettingEnabledEligible, Body.GpcDetectedSettingEnabledIneligible, Body.GpcMissingSettingEligible, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Tracking.json` | 200 | `—` | `—` | `{Action.RequestData, Action.SavePreferences, Action.SetCookieOptions, Description.CookieBannerContent, Description.CookiePreferenceLink, Description.CookieT, Description.DataCollected, Description.DataRetention, …}` | /develop, /create |
| `GET` | `https://translations-cdn.roblox.com/:id/latest/en_us/Notifications.Preferences.json` | 200 | `—` | `—` | `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}` | /develop, /create |
| `GET` | `https://users.roblox.com/v1/users/authenticated` | 401 | `—` | `—` | `{errors}` | /develop, /create |
| `GET` | `https://voice.roblox.com/v1/settings/universe/:id` | 401 | `urlLocale` | `—` | `{errors}` | /games/1818 |
| `GET` | `https://www.roblox.com/games/votingservice/:id` | 200 | `urlLocale` | `—` | `<non-json:text/html>` | /games/1818 |

## 3. Route-by-Route Observed Endpoints

### `/`
- **Final URL:** `https://www.roblox.com/` (HTTP `200`)
- **Observed XHR/Fetch endpoints (12):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/beacon-api/v1/measurements` -> `200` `{message}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://assetdelivery.roblox.com/v2/asset` -> `429` `{errors}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` -> `200` `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}`
  - `POST` `https://metrics.roblox.com/v1/games/report-event` -> `200` `{}`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`
  - `POST` `https://thumbnails.roblox.com/v1/batch` -> `200` `{data}`

### `/home`
- **Final URL:** `https://www.roblox.com/Login` (HTTP `200`)
- **Redirects:** `302` -> `https://www.roblox.com/Login`
- **Note:** Unauthenticated request redirected to login.
- **Observed XHR/Fetch endpoints (17):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `GET` `https://apis.roblox.com/auth-token-service/v1/login/metadata` -> `200` `{IsCodeValidationDisplayed, IsLoginCodeButtonDisplayed, ShouldEnableCrossDeviceLoginConfirmerExperiments, ShouldEnableCrossDeviceLoginInitiatorExperiments}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/content-rating-logo` -> `200` `{displayBrazilRatingLogo, displayItalyRatingLogo}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `GET` `https://apis.roblox.com/otp-service/v1/metadata` -> `200` `{IsOtpEnabled, OtpCodeLength}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/Website.Login.CrossDeviceLogin.DisplayCode/values` -> `200` `{alt_device_specific_instruction, alt_instruction, alt_title}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `POST` `https://auth.roblox.com/v1/passkey/StartAuthentication` -> `200` `{authenticationOptions, sessionId}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` -> `200` `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/catalog`
- **Final URL:** `https://www.roblox.com/catalog?taxonomy=tZsUsd2BqGViQrJ9Vs3Wah&salesTypeFilter=1` (HTTP `200`)
- **Observed XHR/Fetch endpoints (30):**
  - `GET` `https://ams2-128-116-21-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/beacon-api/v1/measurements` -> `200` `{message}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/vng-buy-robux` -> `200` `{shouldShowVng}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `<non-json:text/javascript>`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://bom2-128-116-47-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://catalog.roblox.com/v1/catalog/metadata` -> `200` `{LCEnabledInEditorAndCatalog, autocompleteAvatarSearchNumToDisplay, autocompleteOmniSearchNumToDisplay, categoryOptimizationEnabled, is3dInEachItemCardAbTestingEnabled, is3dInEachItemCardEnabled, isAutocompleteEnabled, isCatalogAdsRowOnRecommendedPageEnabled, …}`
  - `GET` `https://catalog.roblox.com/v1/search/navigation-menu-items` -> `200` `{allCategories, categories, categoriesWithCreator, creatorFilters, customRobuxFilter, defaultCategory, defaultCategoryIdForRecommendedSearch, defaultCreator, …}`
  - `POST` `https://catalog.roblox.com/v1/topic/get-topics` -> `200` `{error, queries, topics}`
  - `GET` `https://catalog.roblox.com/v2/search/items/details` -> `200` `{data, keyword, nextPageCursor, previousPageCursor}`
  - `GET` `https://cdg2-128-116-13-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://dfw2-128-116-95-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://economy.roblox.com/v1/users/null/currency` -> `401` `{errors}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://gru1-128-116-86-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://lms-aws-us-east-2.roblox.com/1x1.png` -> `200` `<non-json:image/png>`
  - `GET` `https://lms.roblox.com/recipe` -> `200` `{ctx, name, next, pulse_delay, pulse_timeout, pulses, targets, type}`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`
  - `GET` `https://mnl2-128-116-33-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://silver.roblox.com/_/_/1px.gif` -> `` `—`
  - `GET` `https://sin2-128-116-97-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://sin6-128-116-54-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `POST` `https://thumbnails.roblox.com/v1/batch` -> `200` `{data}`

### `/games/1818`
- **Final URL:** `https://www.roblox.com/games/1818/Crossroads` (HTTP `200`)
- **Redirects:** `301` -> `https://www.roblox.com/games/1818/Crossroads`
- **Observed XHR/Fetch endpoints (37):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `GET` `https://apis.roblox.com/asset-text-filter-settings/public/universe/:id` -> `200` `{Profanity}`
  - `POST` `https://apis.roblox.com/experience-guidelines-api/experience-guidelines/get-age-recommendation` -> `200` `{ageRecommendationDetails, contentLanguage, headerDisplayName, headerDisplayNameShort}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/explore-api/v1/get-sort-ids` -> `200` `{genreToSortId}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `GET` `https://apis.roblox.com/music-discovery/v1/experience-songs` -> `200` `—`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://apis.roblox.com/virtual-events/v1/universes/:id/virtual-events` -> `200` `{data, nextPageCursor, previousPageCursor}`
  - `GET` `https://badges.roblox.com/v1/universes/:id/badges` -> `200` `{data, nextPageCursor, previousPageCursor}`
  - `GET` `https://cdg2-128-116-13-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://contentdelivery.roblox.com/test-50kb` -> `200` `<non-json:image/png>`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://fra4-128-116-44-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://games.roblox.com/v1/games` -> `200` `{data}`
  - `GET` `https://games.roblox.com/v1/games/multiget-playability-status` -> `200` `[{isPlayable, playabilityStatus, playableUxTreatment, privatePlaytestInfo, universeId, unplayableDisplayText, …}]`
  - `GET` `https://games.roblox.com/v1/games/recommendations/game/:id` -> `200` `{games, nextPaginationKey}`
  - `GET` `https://games.roblox.com/v2/games/:id/media` -> `200` `{data}`
  - `GET` `https://lms-aws-us-east-1-lim-1a.roblox.com/1x1.png` -> `200` `<non-json:image/png>`
  - `GET` `https://lms.roblox.com/recipe` -> `200` `{ctx, name, next, pulse_delay, pulse_timeout, pulses, targets, type}`
  - `GET` `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` -> `200` `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}`
  - `POST` `https://metrics.roblox.com/v1/games/report-event` -> `200` `{}`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`
  - `GET` `https://mia4-128-116-45-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://ord2-128-116-48-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://pulsar.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://sea1-128-116-115-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://silver.roblox.com/_/_/1px.gif` -> `` `—`
  - `GET` `https://syd1-128-116-51-3.roblox.com/_/_/1px.gif` -> `200` `<non-json:image/gif>`
  - `GET` `https://voice.roblox.com/v1/settings/universe/:id` -> `401` `{errors}`
  - `GET` `https://www.roblox.com/games/votingservice/:id` -> `200` `<non-json:text/html>`

### `/discover`
- **Final URL:** `https://www.roblox.com/charts?device=computer&country=us` (HTTP `200`)
- **Redirects:** `301` -> `https://www.roblox.com/charts`
- **Observed XHR/Fetch endpoints (12):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/explore-api/v1/get-sorts` -> `200` `{header, nextSortsPageToken, sorts}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`
  - `POST` `https://thumbnails.roblox.com/v1/batch` -> `200` `—`

### `/library`
- **Final URL:** `https://www.roblox.com/library` (HTTP `404`)
- **Observed XHR/Fetch endpoints (12):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/beacon-api/v1/measurements` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/avatar`
- **Final URL:** `https://www.roblox.com/avatar` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/avatar/editor`
- **Final URL:** `https://www.roblox.com/avatar/editor` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/groups`
- **Final URL:** `https://www.roblox.com/search/communities` (HTTP `200`)
- **Redirects:** `302` -> `https://www.roblox.com/my/communities` => `302` -> `https://www.roblox.com/search/communities`
- **Observed XHR/Fetch endpoints (17):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/beacon-api/v1/measurements` -> `200` `{message}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://groups.roblox.com/v1/groups/metadata` -> `200` `{areGroupBansEnabled, areProfileGroupsHidden, canEnableGroupNotifications, currentGroupCount, groupLimit, groupStatusMaxLength, isGroupDetailsPolicyEnabled, showPreviousGroupNames}`
  - `GET` `https://groups.roblox.com/v1/groups/search` -> `200` `{data, keyword, nextPageCursor, previousPageCursor, totalResults}`
  - `GET` `https://groups.roblox.com/v1/groups/search/metadata` -> `200` `{ShowFriendsGroupsSort, SuggestedGroupKeywords}`
  - `GET` `https://groups.roblox.com/v1/users/null/groups/roles` -> `400` `{errors}`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`
  - `POST` `https://thumbnails.roblox.com/v1/batch` -> `200` `{data}`

### `/marketplace`
- **Final URL:** `https://www.roblox.com/marketplace` (HTTP `404`)
- **Observed XHR/Fetch endpoints (10):**
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `429` `{errors}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/search/users`
- **Final URL:** `https://www.roblox.com/search/users` (HTTP `200`)
- **Observed XHR/Fetch endpoints (14):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` -> `200` `{plusIdentityBadgeEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/web-rename-friends` -> `200` `{connectionsToFriendsRenameEnabled, renameFriendsToConnections}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/search`
- **Final URL:** `https://www.roblox.com/search` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/develop`
- **Final URL:** `https://www.roblox.com/login?returnUrl=https%3a%2f%2fapis.roblox.com%2foauth%2fv1%2fauthorize%3fclient_id%3d4273917941353191905%26response_type%3dnone%26redirect_uri%3dhttps%253a%252f%252fcreate.roblox.com%252fdashboard%252fcreations%26scope%3dopenid%26prompt%3dnone%26rlt%3d[REDACTED]` (HTTP `200`)
- **Redirects:** `301` -> `https://create.roblox.com/dashboard/creations` => `302` -> `https://www.roblox.com/login?returnUrl=https%3a%2f%2fapis.roblox.com%2foauth%2fv1%2fauthorize%3fclient_id%3d4273917941353191905%26response_type%3dnone%26redirect_uri%3dhttps%253a%252f%252fcreate.roblox.com%252fdashboard%252fcreations%26scope%3dopenid%26prompt%3dnone%26rlt%3d[REDACTED]`
- **Note:** Unauthenticated request redirected to login.
- **Observed XHR/Fetch endpoints (75):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `GET` `https://apis.roblox.com/auth-token-service/v1/login/metadata` -> `200` `{IsCodeValidationDisplayed, IsLoginCodeButtonDisplayed, ShouldEnableCrossDeviceLoginConfirmerExperiments, ShouldEnableCrossDeviceLoginInitiatorExperiments}`
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/content-access-and-inventory/flags` -> `401` `{errors}`
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-business/flags` -> `401` `{errors}`
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-creations/flags` -> `401` `{errors}`
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/groups/flags` -> `401` `{errors}`
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/override-status` -> `401` `{errors}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/content-rating-logo` -> `200` `{displayBrazilRatingLogo, displayItalyRatingLogo}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` -> `200` `{showGermanyOnlyLink}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` -> `200` `{showCreatorStoreLink}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `GET` `https://apis.roblox.com/oauth/.well-known/openid-configuration` -> `200` `{authorization_endpoint, claims_supported, code_challenge_methods_supported, id_token_signing_alg_values_supported, introspection_endpoint, issuer, jwks_uri, registration_endpoint, …}`
  - `GET` `https://apis.roblox.com/otp-service/v1/metadata` -> `200` `{IsOtpEnabled, OtpCodeLength}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values` -> `200` `{searchVersion}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values` -> `200` `{UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values` -> `200` `{UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values` -> `200` `{enableTalentHubV2M2}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/Website.Login.CrossDeviceLogin.DisplayCode/values` -> `200` `{alt_device_specific_instruction, alt_instruction, alt_title}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `POST` `https://auth.roblox.com/v1/passkey/StartAuthentication` -> `200` `{authenticationOptions, sessionId}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` -> `200` `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CommonUI.Controls.json` -> `200` `{Action.Accept, Action.AcceptAll, Action.Agree, Action.Allow, Action.Apply, Action.Approve, Action.Back, Action.BuyRobux, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Advanced.json` -> `200` `{Description.DisableConfirmationV2, Description.DisableConfirmationV3, Description.ForAccountSessionProtectionOffV2, Description.ForAccountSessionProtectionOnV2, Description.NoProtection, Description.NoProtectionWarning, Description.NoProtectionWarningV2, Description.PasswordVerification, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AgreementsUpdate.json` -> `200` `{Button.Accept, Button.Reject, Description.AgreementsUpdate, Description.EnterElectronicSignature, Description.ReviewStatementsToSubmit, Heading.AgreementsUpdate, Label.ChildrenPrivacyPolicy, Label.ConsentFlow, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Analytics.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AssetTypes.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AvatarAnalytics.json` -> `200` `{Action.AvatarZeroState, Description.AvatarZeroState, Description.ExportFromTransactionPage, Description.SalesRevenueDateRange, Description.SalesRevenueDateSummary, Description.SeeAllAvatarItems, Heading.AvatarItems, Heading.AvatarZeroState, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Community.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Controls.json` -> `200` `{Action.Accept, Action.Acknowledge, Action.Add, Action.AddVideo, Action.Agree, Action.Apply, Action.Back, Action.Cancel, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Creations.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DataCollectionSettings.json` -> `200` `{Action.Contribute, Action.LearnMore, Description.ConfirmSubmission1, Description.DataSharing1, Description.DataSharing2, Description.DataSharing3, Heading.ConfirmSubmission, Heading.DataSharing, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DeveloperProducts.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DevEx.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Error.json` -> `200` `{Action.BackToProduct, Action.FailedToLoadPage, Action.ReturnToProduct1, Action.ReturnToProduct2, Description.AccessDenied, Description.AccessDeniedAgeOrRegion, Description.BadRequest, Description.FailedToLoadPage, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Features.json` -> `200` `{Label.CreatorDashboard, Label.DevEx}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.FiatPaidAccess.json` -> `200` `{Action.Cancel, Action.Close, Action.Retry, Action.SendRequest, Description.CleanModHistory, Description.CleanModHistoryShort, Description.ConnectTipalti, Description.ConnectTipaltiShort, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameStringTranslation.json` -> `200` `{Description.LockTranslation, Label.AddEntry, Label.AffectedLanguages, Label.ApplyChanges, Label.AutomaticTranslation, Label.Cancel, Label.CancelOnlyFirstCharCap, Label.ClearAll, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameTranslation.json` -> `200` `{Action.Back, Action.Cancel, Action.Delete, Action.Remove, Action.Save, Action.Upload, Description.Characters, Description.ReviewImage, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Home.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Licenses.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.MarketplaceOnboarding.json` -> `200` `{Acrtion.EditAccount, Action.Edit, Action.EditInformation, Action.EnableTwoStepVerification, Action.LearnMore, Action.Next, Action.ReadMore, Action.Verify, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Navigation.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Notifications.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Organization.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PageTitles.json` -> `200` `{Heading.CategoryCloudServices, Heading.CategoryCreatorAnalytics, Heading.CategoryCreatorComments, Heading.CategoryCreatorExperiencePermissions, Heading.CategoryCreatorGroups, Heading.CategoryCreatorMonetizationTools, Heading.CategoryCreatorOutreach, Heading.CategoryCreatorStore, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Passes.json` -> `200` `{Action.CancelSale, Action.ConfigurePass, Action.CreatePass, Action.ManagePasses, Description.CurrentListEmpty, Description.ItemForPromotions, Description.RequiresDynamicPrices, Description.SalesLimitReached, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PlayerFeedback.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Preferences.json` -> `200` `{Description.BetaMachineTranslations, Description.BetaMachineTranslationsWithoutLink, Description.DocumentationLanguage, Description.SetPreferenceFailed, Description.SetPreferenceSuccessful, Description.SyncDevice, Description.SyncWWW, Heading.Appearance, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PublicReach.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RevenueShareAgreements.json` -> `200` `{Heading.RevenueShare, Label.SearchRecipients}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RightsPortal.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RoadMap.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Settings.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ShareLinkAnalytics.json` -> `200` `{Description.ASPS, Description.BookingsPerReactivationSpender, Description.BookingsPerSignupSpender, Description.EmptyState, Description.EstimatedAffiliatePayout, Description.LifetimeLinkMetrics, Description.LinkVisits, Description.QualifiedReactivationSpenders, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.StoreAnalytics.json` -> `200` `{Action.StoreZeroState, Action.StoreZeroState.ViewItems, Description.Adoption, Description.OpportunityRank, Description.SearchVolume, Description.StoreOpportunityInsights, Heading.CreatorStoreItems, Heading.RevenueAndSales, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.TalentHubV2.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.TaxDocumentation.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Wallet.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.APIReference.json` -> `200` `{Description.DefaultValue, Description.TypeArray, Description.TypeDictionary, Description.TypeObjects, Description.TypeVariant, Description.TypeVoid, Label.API, Label.APIReference, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Common.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Navigation.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Search.json` -> `200` `{Description.NoSearchResultsFound, Description.SearchScreenReaderHelpText, Description.SearchTooltip, Label.Article, Label.AskAssistant, Label.AskAssistantAbout, Label.FilterByCategory, Label.GoToPage, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Privacy.json` -> `200` `{Action.Close, Action.Ok, Body.Error, Body.GpcDetectedSettingDisabledEligible, Body.GpcDetectedSettingDisabledIneligible, Body.GpcDetectedSettingEnabledEligible, Body.GpcDetectedSettingEnabledIneligible, Body.GpcMissingSettingEligible, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Tracking.json` -> `200` `{Action.RequestData, Action.SavePreferences, Action.SetCookieOptions, Description.CookieBannerContent, Description.CookiePreferenceLink, Description.CookieT, Description.DataCollected, Description.DataRetention, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/Notifications.Preferences.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://users.roblox.com/v1/users/authenticated` -> `401` `{errors}`

### `/create`
- **Final URL:** `https://create.roblox.com/landing` (HTTP `200`)
- **Redirects:** `301` -> `https://create.roblox.com/landing`
- **Observed XHR/Fetch endpoints (45):**
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-business/flags` -> `401` `{errors}`
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/groups/flags` -> `401` `{errors}`
  - `GET` `https://apis.roblox.com/barista-feature-flags/v1/override-status` -> `401` `{errors}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` -> `200` `{showGermanyOnlyLink}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` -> `200` `{showCreatorStoreLink}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values` -> `200` `{searchVersion}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values` -> `200` `{UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values` -> `200` `{UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values` -> `200` `{enableTalentHubV2M2}`
  - `GET` `https://games.roblox.com/v1/games` -> `200` `{data}`
  - `GET` `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` -> `200` `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}`
  - `GET` `https://thumbnails.roblox.com/v1/games/multiget/thumbnails` -> `200` `{data}`
  - `GET` `https://thumbnails.roblox.com/v1/places/gameicons` -> `200` `{data}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CommonUI.Controls.json` -> `200` `{Action.Accept, Action.AcceptAll, Action.Agree, Action.Allow, Action.Apply, Action.Approve, Action.Back, Action.BuyRobux, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Advanced.json` -> `200` `{Description.DisableConfirmationV2, Description.DisableConfirmationV3, Description.ForAccountSessionProtectionOffV2, Description.ForAccountSessionProtectionOnV2, Description.NoProtection, Description.NoProtectionWarning, Description.NoProtectionWarningV2, Description.PasswordVerification, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AgreementsUpdate.json` -> `200` `{Button.Accept, Button.Reject, Description.AgreementsUpdate, Description.EnterElectronicSignature, Description.ReviewStatementsToSubmit, Heading.AgreementsUpdate, Label.ChildrenPrivacyPolicy, Label.ConsentFlow, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AvatarAnalytics.json` -> `200` `{Action.AvatarZeroState, Description.AvatarZeroState, Description.ExportFromTransactionPage, Description.SalesRevenueDateRange, Description.SalesRevenueDateSummary, Description.SeeAllAvatarItems, Heading.AvatarItems, Heading.AvatarZeroState, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Community.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Controls.json` -> `200` `{Action.Accept, Action.Acknowledge, Action.Add, Action.AddVideo, Action.Agree, Action.Apply, Action.Back, Action.Cancel, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Creations.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DataCollectionSettings.json` -> `200` `{Action.Contribute, Action.LearnMore, Description.ConfirmSubmission1, Description.DataSharing1, Description.DataSharing2, Description.DataSharing3, Heading.ConfirmSubmission, Heading.DataSharing, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DevEx.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Features.json` -> `200` `{Label.CreatorDashboard, Label.DevEx}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.FiatPaidAccess.json` -> `200` `{Action.Cancel, Action.Close, Action.Retry, Action.SendRequest, Description.CleanModHistory, Description.CleanModHistoryShort, Description.ConnectTipalti, Description.ConnectTipaltiShort, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameStringTranslation.json` -> `200` `{Description.LockTranslation, Label.AddEntry, Label.AffectedLanguages, Label.ApplyChanges, Label.AutomaticTranslation, Label.Cancel, Label.CancelOnlyFirstCharCap, Label.ClearAll, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameTranslation.json` -> `200` `{Action.Back, Action.Cancel, Action.Delete, Action.Remove, Action.Save, Action.Upload, Description.Characters, Description.ReviewImage, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Home.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Landing.json` -> `200` `{Action.AccessCreatorHub, Action.DownloadStudio, Action.GetRobloxStudio, Action.ManageMyContent, Action.StartCreating, Action.StartCreatingWithStudio, Action.VisitCreatorHub, Description.AnalyticsTool, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.MarketplaceOnboarding.json` -> `200` `{Acrtion.EditAccount, Action.Edit, Action.EditInformation, Action.EnableTwoStepVerification, Action.LearnMore, Action.Next, Action.ReadMore, Action.Verify, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Notifications.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Organization.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Preferences.json` -> `200` `{Description.BetaMachineTranslations, Description.BetaMachineTranslationsWithoutLink, Description.DocumentationLanguage, Description.SetPreferenceFailed, Description.SetPreferenceSuccessful, Description.SyncDevice, Description.SyncWWW, Heading.Appearance, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PublicReach.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RoadMap.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Settings.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ShareLinkAnalytics.json` -> `200` `{Description.ASPS, Description.BookingsPerReactivationSpender, Description.BookingsPerSignupSpender, Description.EmptyState, Description.EstimatedAffiliatePayout, Description.LifetimeLinkMetrics, Description.LinkVisits, Description.QualifiedReactivationSpenders, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.StoreAnalytics.json` -> `200` `{Action.StoreZeroState, Action.StoreZeroState.ViewItems, Description.Adoption, Description.OpportunityRank, Description.SearchVolume, Description.StoreOpportunityInsights, Heading.CreatorStoreItems, Heading.RevenueAndSales, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Wallet.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Navigation.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Privacy.json` -> `200` `{Action.Close, Action.Ok, Body.Error, Body.GpcDetectedSettingDisabledEligible, Body.GpcDetectedSettingDisabledIneligible, Body.GpcDetectedSettingEnabledEligible, Body.GpcDetectedSettingEnabledIneligible, Body.GpcMissingSettingEligible, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Tracking.json` -> `200` `{Action.RequestData, Action.SavePreferences, Action.SetCookieOptions, Description.CookieBannerContent, Description.CookiePreferenceLink, Description.CookieT, Description.DataCollected, Description.DataRetention, …}`
  - `GET` `https://translations-cdn.roblox.com/:id/latest/en_us/Notifications.Preferences.json` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://users.roblox.com/v1/users/authenticated` -> `401` `{errors}`

### `/plugins`
- **Final URL:** `https://www.roblox.com/plugins` (HTTP `404`)
- **Observed XHR/Fetch endpoints (10):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/docs`
- **Final URL:** `https://www.roblox.com/docs` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/friends`
- **Final URL:** `https://www.roblox.com/NewLogin?ReturnUrl=%2Fusers%2Ffriends` (HTTP `200`)
- **Redirects:** `301` -> `https://www.roblox.com/users/friends` => `302` -> `https://www.roblox.com/NewLogin?ReturnUrl=%2Fusers%2Ffriends`
- **Observed XHR/Fetch endpoints (18):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `GET` `https://apis.roblox.com/auth-token-service/v1/login/metadata` -> `200` `{IsCodeValidationDisplayed, IsLoginCodeButtonDisplayed, ShouldEnableCrossDeviceLoginConfirmerExperiments, ShouldEnableCrossDeviceLoginInitiatorExperiments}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` -> `200` `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/content-rating-logo` -> `200` `{displayBrazilRatingLogo, displayItalyRatingLogo}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `GET` `https://apis.roblox.com/otp-service/v1/metadata` -> `200` `{IsOtpEnabled, OtpCodeLength}`
  - `GET` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/Website.Login.CrossDeviceLogin.DisplayCode/values` -> `200` `{alt_device_specific_instruction, alt_instruction, alt_title}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `POST` `https://auth.roblox.com/v1/passkey/StartAuthentication` -> `200` `{authenticationOptions, sessionId}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` -> `200` `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/messages`
- **Final URL:** `https://www.roblox.com/messages` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/notifications`
- **Final URL:** `https://www.roblox.com/notifications` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/settings`
- **Final URL:** `https://www.roblox.com/settings` (HTTP `404`)
- **Observed XHR/Fetch endpoints (12):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`
  - `POST` `https://tracing.roblox.com/v1/traces` -> `200` `{partialSuccess}`

### `/membership`
- **Final URL:** `https://www.roblox.com/membership` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/giftcards`
- **Final URL:** `https://www.roblox.com/giftcards` (HTTP `200`)
- **Observed XHR/Fetch endpoints (5):**
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://locale.roblox.com/v1/locales` -> `200` `{data}`

### `/codes`
- **Final URL:** `https://www.roblox.com/codes` (HTTP `404`)
- **Observed XHR/Fetch endpoints (10):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

### `/referrals`
- **Final URL:** `https://www.roblox.com/referrals` (HTTP `404`)
- **Observed XHR/Fetch endpoints (11):**
  - `POST` `https://apis.roblox.com/account-security-service/v1/metrics/record` -> `200` `{}`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` -> `200` `—`
  - `POST` `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` -> `200` `—`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` -> `200` `{EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` -> `200` `{IsPrivacyChoiceModalEnabled}`
  - `GET` `https://apis.roblox.com/guac-v2/v1/bundles/intl-auth-compliance` -> `200` `{disableSignupCheckbox}`
  - `POST` `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` -> `200` `{layers, platformType, platformTypeId, projectId, publishedAt, userAgent, version}`
  - `GET` `https://apis.roblox.com/rotating-client-service/v1/defer/raven` -> `200` `—`
  - `POST` `https://apis.roblox.com/rotating-client-service/v1/register` -> `200` `{robloxApiKeyBase64, robloxSignature}`
  - `GET` `https://ecsv2.roblox.com/www/e.png` -> `200` `<non-json:image/png>`
  - `GET` `https://metrics.roblox.com/v1/thumbnails/metadata` -> `200` `{logRatio}`

## 4. Direct Read-Only API Host Probes

### `api.roblox.com`
- `GET` `https://api.roblox.com/marketplace/productinfo` -> HTTP `ERR` (fetch error: fetch failed) — `—`
- `GET` `https://api.roblox.com/users/get-by-username` -> HTTP `ERR` (fetch error: fetch failed) — `—`

### `apis.roblox.com`
- `GET` `https://apis.roblox.com/explore-api/v1/get-sorts` -> HTTP `200` — `{header, nextSortsPageToken, sorts}`
- `GET` `https://apis.roblox.com/universal-app-configuration/v1/behaviors/account-settings-ui/content` -> HTTP `200` — `{<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>}`
- `GET` `https://apis.roblox.com/search-api/omni-search` -> HTTP `200` — `{filteredSearchQuery, nextPageToken, paginationMethod, sdui, searchResults, sorts, vertical}`

### `economy.roblox.com`
- `GET` `https://economy.roblox.com/v2/assets/:id/details` -> HTTP `200` — `{AssetId, AssetTypeId, CollectibleItemId, CollectibleProductId, CollectiblesItemDetails, ContentRatingTypeId, Created, Creator, …}`
- `GET` `https://economy.roblox.com/v1/assets/:id/resellers` -> HTTP `401` — `{errors}`

### `auth.roblox.com`
- `GET` `https://auth.roblox.com/v2/passwords/current-status` -> HTTP `401` — `{errors}`
- `GET` `https://auth.roblox.com/v1/account/pin` -> HTTP `401` — `{errors}`

### `clientsettingscdn.roblox.com`
- `GET` `https://clientsettingscdn.roblox.com/v2/client-settings.json` -> HTTP `404` — `{errors}`
- `GET` `https://clientsettingscdn.roblox.com/v2/client-version.json` -> HTTP `404` — `{errors}`
- `GET` `https://clientsettingscdn.roblox.com/v2/client-version/WindowsPlayer` -> HTTP `200` — `{bootstrapperVersion, clientVersionUpload, version}`
- `GET` `https://clientsettingscdn.roblox.com/v2/settings/application/PCDesktopClient` -> HTTP `200` — `{applicationSettings}`

## 5. Client-Side Inventory (Key Names Only — Zero Values Logged)

- **`localStorage` keys (23):** `CachedUserId`, `PXbf8PROpW_px-ff`, `PXbf8PROpW_px_fp`, `PXbf8PROpW_px_hvd`, `RBXAuthIntent`, `RBXReturn`, `Roblox.Api.Locales.getLocales`, `Roblox.AvatarMarketplace.Cart:`, `Roblox.CreatorHub.CrossTabCommunication.Kingmaker.masterId`, `Roblox.CreatorHub.CrossTabCommunication.Kingmaker.masterIdRequest`, `Roblox.CreatorHub.CrossTabCommunication.Kingmaker.masterLastResponseTime`, `Roblox.CrossTabCommunication.Kingmaker.masterId`, `Roblox.CrossTabCommunication.Kingmaker.masterIdRequest`, `Roblox.CrossTabCommunication.Kingmaker.masterIdResponse`, `Roblox.CrossTabCommunication.Kingmaker.masterLastResponseTime`, `Roblox.RealTime.Events.ConnectionEvent`, `Roblox.RealTime.Events.RequestForConnectionStatus`, `RobloxLocaleCode`, `RobloxUse3DThumbnailsV2`, `_navigation_v3`, `expiryList`, `identityVerificationLoginTicket`, `x-csrf-token`
- **`sessionStorage` keys (4):** `PXbf8PROpW_px_c_p_PXbf8PROpW`, `PXbf8PROpW_pxtiming`, `eventTracker`, `pxsid`
- **`document.cookie` keys (16):** `GuestData`, `RBXEventTrackerV2`, `RBXPaymentsFlowContext`, `RBXSource`, `RBXcb`, `UnifiedLoggerSession`, `__utma`, `__utmb`, `__utmc`, `__utmz`, `_ga`, `_ga_F8VP9T1NT3`, `_px3`, `_pxvid`, `pxcts`, `rbx-ip2`
- **Service workers (0):** none
- **Loaded font families (6):** `Builder Extended`, `Builder Mono`, `Builder Sans`, `Comic Neue`, `Roboto Condensed`, `text-security-disc`

### Web Fonts (`@font-face`)

| Family | Weight | Style | Sources |
| --- | --- | --- | --- |
| `Builder Extended` | 300 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Light.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Light.woff2` |
| `Builder Extended` | 300 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-LightItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-LightItalic.woff2` |
| `Builder Extended` | 400 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Regular.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Regular.woff2` |
| `Builder Extended` | 400 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Italic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Italic.woff2` |
| `Builder Extended` | 600 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-SemiBold.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-SemiBold.woff2` |
| `Builder Extended` | 600 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-SemiBoldItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-SemiBoldItalic.woff2` |
| `Builder Extended` | 700 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Bold.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Bold.woff2` |
| `Builder Extended` | 700 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-BoldItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-BoldItalic.woff2` |
| `Builder Extended` | 800 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-ExtraBold.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-ExtraBold.woff2` |
| `Builder Extended` | 800 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-ExtraBoldItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-ExtraBoldItalic.woff2` |
| `Builder Mono` | 400 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-mono/BuilderMono-Regular.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-mono/BuilderMono-Regular.woff2` |
| `Builder Sans` | 100 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Thin.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Thin.woff2` |
| `Builder Sans` | 100 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ThinItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ThinItalic.woff2` |
| `Builder Sans` | 300 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Light.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Light.woff2` |
| `Builder Sans` | 300 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-LightItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-LightItalic.woff2` |
| `Builder Sans` | 400 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Regular.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Regular.woff2` |
| `Builder Sans` | 400 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Italic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Italic.woff2` |
| `Builder Sans` | 500 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Medium.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Medium.woff2` |
| `Builder Sans` | 500 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-MediumItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-MediumItalic.woff2` |
| `Builder Sans` | 600 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-SemiBold.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-SemiBold.woff2` |
| `Builder Sans` | 600 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-SemiBoldItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-SemiBoldItalic.woff2` |
| `Builder Sans` | 700 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Bold.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Bold.woff2` |
| `Builder Sans` | 700 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-BoldItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-BoldItalic.woff2` |
| `Builder Sans` | 800 | normal | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ExtraBold.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ExtraBold.woff2` |
| `Builder Sans` | 800 | italic | `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ExtraBoldItalic.woff`<br>`https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ExtraBoldItalic.woff2` |
| `Comic Neue` | 400 | normal | `https://css.rbxcdn.com/7a41d8172d76c558.woff2` |
| `Comic Neue` | 700 | normal | `https://css.rbxcdn.com/7a22b12771b98d4d.woff2` |
| `Roboto Condensed` | 400 | normal | `https://css.rbxcdn.com/1565de5acad52727.woff`<br>`https://css.rbxcdn.com/1b7e4cfca5d99629.woff`<br>`https://css.rbxcdn.com/244381ffa53596d1.woff2`<br>`https://css.rbxcdn.com/270e4f93f5d7a3ec.woff`<br>`https://css.rbxcdn.com/3e9e21a7c4e96393.woff2`<br>`https://css.rbxcdn.com/3f09e25ddb175183.woff2`<br>`https://css.rbxcdn.com/44d7919f134d201d.woff`<br>`https://css.rbxcdn.com/4ab3e4818f2bd6ee.woff`<br>`https://css.rbxcdn.com/565d5774337f3413.woff2`<br>`https://css.rbxcdn.com/6758afed9dfbf859.woff`<br>`https://css.rbxcdn.com/72760fb21c4adfd6.woff2`<br>`https://css.rbxcdn.com/ad8fc9409e6a1a6d.woff2` |
| `text-security-disc` | normal | normal | `https://css.rbxcdn.com/5dd0242f1370b7ed.woff`<br>`https://css.rbxcdn.com/5dd0242f1370b7ed.woff2` |

### Network Font URLs

- `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-Bold.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-extended/BuilderExtended-ExtraBold.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Bold.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-ExtraBold.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Italic.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Light.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Medium.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-Regular.woff2`
- `https://cdn.foundation.roblox.com/current/fonts/builder-sans/BuilderSans-SemiBold.woff2`

### Icon, Sprite & Manifest URLs

- `https://apis.roblox.com/guac-v2/v1/bundles/content-rating-logo?urlLocale=en_us`
- `https://apis.roblox.com/guac-v2/v1/bundles/vng-buy-robux?urlLocale=en_us`
- `https://assets.create.roblox.com/8dc8ab9396ecbc7bd4fdfe77fe353093fff3d271/_next/static/sSzU2NWmTfRptSTmuDrWf/_buildManifest.js`
- `https://assets.create.roblox.com/8dc8ab9396ecbc7bd4fdfe77fe353093fff3d271/_next/static/sSzU2NWmTfRptSTmuDrWf/_clientMiddlewareManifest.js`
- `https://assets.create.roblox.com/8dc8ab9396ecbc7bd4fdfe77fe353093fff3d271/_next/static/sSzU2NWmTfRptSTmuDrWf/_ssgManifest.js`
- `https://assets.create.roblox.com/8dc8ab9396ecbc7bd4fdfe77fe353093fff3d271/assets/navigation/privacy_icon.webp`
- `https://cdn.foundation.roblox.com/current/roblox-tilt/apple-touch-icon.png`
- `https://cdn.foundation.roblox.com/current/roblox-tilt/favicon.ico`
- `https://cdn.foundation.roblox.com/current/roblox-tilt/favicon.svg`
- `https://images.rbxcdn.com/0ae22886dca83e99.svg`
- `https://images.rbxcdn.com/0bcfca506b32337d.svg`
- `https://images.rbxcdn.com/28cef7d049096fa2b31630f1c094da3e-robux_156x169.png`
- `https://images.rbxcdn.com/2afc3d05da3db9b1.svg`
- `https://images.rbxcdn.com/2b967a925b86540c43b97878bbfc0632-lock.svg`
- `https://images.rbxcdn.com/30161bc534c4de1a4fb50063405cf4ee-economy_28x28_light.svg`
- `https://images.rbxcdn.com/30dcb238ed97d2fd4ef12d7e54322e88-trade_icon.svg`
- `https://images.rbxcdn.com/31cd250c9d768fd8.svg`
- `https://images.rbxcdn.com/3845f52509127327.svg`
- `https://images.rbxcdn.com/39e04b356097bbf28154d5d06ba5b21e-ten_percent_more.svg`
- `https://images.rbxcdn.com/3db361bbb7b87ce1.svg`
- `https://images.rbxcdn.com/3ebc87949bc669c2.svg`
- `https://images.rbxcdn.com/411336b6c87f038f.svg`
- `https://images.rbxcdn.com/424995aeeb54e41f.svg`
- `https://images.rbxcdn.com/4521c2f80ff092cfe1d678e68b1deaca-economy_small_light.svg`
- `https://images.rbxcdn.com/45cad2c976079683.svg`
- `https://images.rbxcdn.com/4c534716156acb6c.svg`
- `https://images.rbxcdn.com/60bedb6518a319544c9445c519ba8d0e-robux_130x130.svg`
- `https://images.rbxcdn.com/6750a91668ddb26c.svg`
- `https://images.rbxcdn.com/7848b1fcc93c818196e84dbe20054111-premium_xmas_large.svg`
- `https://images.rbxcdn.com/7954b96cb143df92.png`
- `https://images.rbxcdn.com/851c0bd958784fdf.svg`
- `https://images.rbxcdn.com/87685ed0b827a94d.svg`
- `https://images.rbxcdn.com/905bd722ee0a6ceda3caacde54c0b081.png`
- `https://images.rbxcdn.com/93b2b986f95cbd3d.svg`
- `https://images.rbxcdn.com/9793294d8625131ce8ac16d9b629666f-oof_92x81_dark.svg`
- `https://images.rbxcdn.com/9a3716f4b327244da4a47a53b0be94fe-economy_medium_dark.svg`
- `https://images.rbxcdn.com/9fa217abcb507eac.svg`
- `https://images.rbxcdn.com/a45a2c4db559f443613c4b3ee06cbe7d-glint_vfx.png`
- `https://images.rbxcdn.com/acf70d53171c9eef23d5173c027b8cb1-economy_medium_light.svg`
- `https://images.rbxcdn.com/af78d942d302a0aa.svg`
- `https://images.rbxcdn.com/b48b9cc9bf67813b.svg`
- `https://images.rbxcdn.com/b7639eda12d0857e.svg`
- `https://images.rbxcdn.com/bc5f0a53bc666c421d91820f8319254d-premium_120x120.svg`
- `https://images.rbxcdn.com/c60e594093a45c3f.svg`
- `https://images.rbxcdn.com/c711a674668c54a5.svg`
- `https://images.rbxcdn.com/ca4417fce7c1be96.svg`
- `https://images.rbxcdn.com/ca6ae61edf36db67.svg`
- `https://images.rbxcdn.com/cd6bd52df5b537cc.svg`
- `https://images.rbxcdn.com/d54a1343154a8d07.svg`
- `https://images.rbxcdn.com/d55a8e47f89fbf68.svg`
- `https://images.rbxcdn.com/dd3d182d023f3ac0e7812d7172ba6c6b-oof_92x81_light.svg`
- `https://images.rbxcdn.com/e3fed0d20e85a51518b2756e66343a5e-economy_small_dark.svg`
- `https://images.rbxcdn.com/e5588d48a87d54c2.svg`
- `https://images.rbxcdn.com/e5e40430d74ac9243accf5de8948c537-economy_28x28_dark.svg`
- `https://images.rbxcdn.com/e854eb7b2951ac03edba9a2681032bba.ico`
- `https://images.rbxcdn.com/f2327451cd5349ff.svg`
- `https://images.rbxcdn.com/f6278bdb80b2f24c.svg`
- `https://images.rbxcdn.com/f6d39fbab06f1ad69f6e6c36ffeff02e-SocialLinkSquareIconsV4.svg`
- `https://images.rbxcdn.com/f7fc53c4105dc9eb.svg`
- `https://images.rbxcdn.com/fb2fc761829d97bd.svg`
- `https://thumbnails.roblox.com/v1/places/gameicons?placeIds=2753915549%2C16732694052%2C920587237%2C6872265039%2C8737899170%2C6516141723%2C142823291%2C15101393044&returnPolicy=PlaceHolder&size=150x150&format=webp`
- `https://www-assets.roblox.com/_next/static/media/apple-icon.15h-oggu1ofey.png`
- `https://www-assets.roblox.com/_next/static/media/favicon.00.0asm3f8ksh.ico`
- `https://www-assets.roblox.com/_next/static/media/icon.svg.0rh1lrs3kspfi.svg`
- `https://www-assets.roblox.com/_next/static/media/roblox_logo_text_dark.svg.0.9vpds.u-p.v.svg`

