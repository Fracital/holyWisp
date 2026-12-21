# Authenticated Roblox Routes & API Contracts

- **Captured at**: `2026-12-20T21:28:32.716547+00:00`
- **Capture mode**: Read-only Firefox WebDriver BiDi (`<= 2 req/s`, sequential, single tab)
- **Routes scanned**: `32`
- **API host probe groups**: `5`
- **Unique endpoints observed**: `467`
- **Blocked by challenge**: `0`
- **Security**: Zero cookie values, auth tokens, session IDs, or storage values recorded (key names & recursive JSON schemas only).

## Route Summary

| Route | Status | HTTP | Final Path Pattern | Authed Shell | Endpoints | Notes |
| --- | --- | --- | --- | --- | ---: | --- |
| `/home` | `ok` | `200` | `https://www.roblox.com/home` | yes | 65 |  |
| `/friends` | `ok` | `200` | `https://www.roblox.com/users/friends` | yes | 59 |  |
| `/users/me` | `ok` | `404` | `https://www.roblox.com/users/me` | yes | 30 |  |
| `/username` | `ok` | `404` | `https://www.roblox.com/username` | yes | 28 |  |
| `/inventory` | `ok` | `404` | `https://www.roblox.com/inventory` | yes | 29 |  |
| `/avatar` | `ok` | `404` | `https://www.roblox.com/avatar` | yes | 29 |  |
| `/avatar/editor` | `ok` | `404` | `https://www.roblox.com/avatar/editor` | yes | 29 |  |
| `/messages` | `ok` | `404` | `https://www.roblox.com/messages` | yes | 31 |  |
| `/notifications` | `ok` | `404` | `https://www.roblox.com/notifications` | yes | 29 |  |
| `/settings` | `ok` | `404` | `https://www.roblox.com/settings` | yes | 28 |  |
| `/marketplace` | `ok` | `404` | `https://www.roblox.com/marketplace` | yes | 30 |  |
| `/library` | `ok` | `404` | `https://www.roblox.com/library` | yes | 34 |  |
| `/groups` | `ok` | `200` | `https://www.roblox.com/communities/:id/Capybara-Evolution` | yes | 99 |  |
| `/develop` | `ok` | `200` | `https://create.roblox.com/dashboard/creations` | unknown | 96 | Redirected to create.roblox.com |
| `/create` | `ok` | `200` | `https://create.roblox.com/landing` | unknown | 55 | Redirected to create.roblox.com |
| `/plugins` | `ok` | `404` | `https://www.roblox.com/plugins` | yes | 28 |  |
| `/docs` | `ok` | `404` | `https://www.roblox.com/docs` | yes | 29 |  |
| `/membership` | `ok` | `404` | `https://www.roblox.com/membership` | yes | 29 |  |
| `/transactions` | `ok` | `200` | `https://www.roblox.com/transactions` | yes | 50 |  |
| `/giftcards` | `ok` | `200` | `https://www.roblox.com/giftcards` | unknown | 14 |  |
| `/codes` | `ok` | `404` | `https://www.roblox.com/codes` | yes | 45 |  |
| `/referrals` | `ok` | `404` | `https://www.roblox.com/referrals` | yes | 31 |  |
| `/users/profile` | `ok` | `200` | `https://www.roblox.com/users/:id/profile` | yes | 80 |  |
| `/my/avatar` | `ok` | `200` | `https://www.roblox.com/my/avatar` | yes | 62 |  |
| `/my/messages` | `ok` | `200` | `https://www.roblox.com/my/messages` | yes | 41 |  |
| `/my/account` | `ok` | `200` | `https://www.roblox.com/my/account` | yes | 89 |  |
| `/catalog` | `ok` | `200` | `https://www.roblox.com/catalog?salesTypeFilter=*&taxonomy=*` | yes | 67 |  |
| `/upgrades/robux` | `ok` | `200` | `https://www.roblox.com/upgrades/robux` | yes | 51 |  |
| `/trades` | `ok` | `200` | `https://www.roblox.com/trades?tab=*` | yes | 51 |  |
| `https://create.roblox.com/store/plugins` | `ok` | `200` | `https://create.roblox.com/store/category/plugins` | unknown | 49 | Redirected to create.roblox.com |
| `https://create.roblox.com/docs` | `ok` | `200` | `https://create.roblox.com/docs` | unknown | 31 | Redirected to create.roblox.com |
| `https://create.roblox.com/store/models` | `ok` | `200` | `https://create.roblox.com/store/models` | unknown | 48 | Redirected to create.roblox.com |

## API Host Read-Only GET Probes

| Host Group | Endpoint Pattern | Status | Content-Type | JSON Schema Top Keys |
| --- | --- | --- | --- | --- |
| `apis.roblox.com` | `https://apis.roblox.com/explore-api/v1/get-sorts?sessionId=*` | `200` | `application/json` | `header, nextSortsPageToken, sorts` |
| `apis.roblox.com` | `https://apis.roblox.com/universal-app-configuration/v1/behaviors/account-settings-ui/content` | `200` | `application/json` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `apis.roblox.com` | `https://apis.roblox.com/search-api/omni-search?searchQuery=*&sessionId=*` | `200` | `application/json` | `filteredSearchQuery, nextPageToken, paginationMethod, sdui, searchResults, sorts, vertical` |
| `apis.roblox.com` | `https://apis.roblox.com/notifications/v2/stream-notifications/unread-count` | `404` | `application/json` | `errors` |
| `apis.roblox.com` | `https://apis.roblox.com/user-settings-api/v1/user-settings` | `200` | `application/json` | `accountTheme, allowAIRephrase, allowAnnouncementsEmailNotifications, allowCrossAgeGroupStudioCollaboration, allowFacialAgeEstimation, allowMarketingEmailNotifications, allowPersonalizedAdvertising, allowSellShareData (+32)` |
| `apis.roblox.com` | `https://apis.roblox.com/discovery-api/omni-recommendation-metadata` | `404` | `application/json` | `errors` |
| `apis.roblox.com/mesh-api` | `https://apis.roblox.com/mesh-api/v1/health` | `404` | `application/json` | `errors` |
| `apis.roblox.com/mesh-api` | `https://apis.roblox.com/mesh-api/v1/meshes/:id` | `404` | `application/json` | `errors` |
| `apis.roblox.com/mesh-api` | `https://apis.roblox.com/mesh-api/v1/assets/:id` | `404` | `application/json` | `errors` |
| `economy.roblox.com` | `https://economy.roblox.com/v1/user/currency` | `200` | `application/json` | `robux` |
| `economy.roblox.com` | `https://economy.roblox.com/v2/assets/:id/details` | `200` | `application/json` | `AssetId, AssetTypeId, CollectibleItemId, CollectibleProductId, CollectiblesItemDetails, ContentRatingTypeId, Created, Creator (+20)` |
| `economy.roblox.com` | `https://economy.roblox.com/v1/assets/:id/resellers?limit=*` | `410` | `application/json` | `errors` |
| `economy.roblox.com` | `https://economy.roblox.com/v2/metadata` | `200` | `application/json` | `IsIpLicenseTransactionsDownloadEnabled, IsTransactionRecordsApiEnabled, isAffiliatePayoutsEnabled, isCommissionRecordsDownloadEnabled, isCreatorHubTransactionsBannerEnabled, isGroupCommissionsPageEnabled, isGroupSalesAmountTooltipEnabled, isItemsXchangeEnabled (+7)` |
| `develop.roblox.com` | `https://develop.roblox.com/v1/user/universes?isArchived=*&limit=*&sortOrder=*` | `200` | `application/json` | `data, nextPageCursor, previousPageCursor` |
| `develop.roblox.com` | `https://develop.roblox.com/v1/user/groups/canmanage` | `200` | `application/json` | `data` |
| `develop.roblox.com` | `https://develop.roblox.com/v1/user/studiodata?clientKey=*` | `404` | `application/json` | `errors` |
| `develop.roblox.com` | `https://develop.roblox.com/v1/assets/genres` | `200` | `application/json` | `data` |
| `clientsettingscdn.roblox.com` | `https://clientsettingscdn.roblox.com/v2/client-settings.json` | `404` | `application/json` | `errors` |
| `clientsettingscdn.roblox.com` | `https://clientsettingscdn.roblox.com/v2/client-version.json` | `404` | `application/json` | `errors` |
| `clientsettingscdn.roblox.com` | `https://clientsettingscdn.roblox.com/v2/client-version/WindowsPlayer` | `200` | `application/json` | `bootstrapperVersion, clientVersionUpload, version` |
| `clientsettingscdn.roblox.com` | `https://clientsettingscdn.roblox.com/v2/settings/application/PCDesktopClient` | `200` | `application/json` | `<unparseable-json>` |

## Per-Route Observed Endpoints

### `/home` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/home`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=26, sessionStorage=5

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `POST` | `200` | `https://apis.roblox.com/challenge/v1/continue` | `challengeID, challengeMetadata, challengeType` | `challengeId, challengeMetadata, challengeType` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/discovery-api/omni-recommendation` | `cpuCores, maxResolution, pageType, sduiTreatmentTypes, sessionId, supportedTreatmentTypes` | `DebugInfoGroups, contentMetadata, contentMetadataByStringId, globalLayoutData, isPartialFeed, isSessionExpired (+6)` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/free-communication-infographics` | `-` | `cameraLearnMoreLink, displayUnifiedChatSettings, hideCameraSetting, requireExplicitVoiceConsent, showVoiceToggleInfographic, useExitBetaLanguage (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `GET` | `200` | `https://apis.roblox.com/modals-api/v1/prompts?entryPoint=*` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/fetch?challengeId=*&identifier=*` | `-` | `-` |
| `GET` | `200,403` | `https://apis.roblox.com/rotating-client-service/v1/heartbeat?pathname=*` | `-` | `errors` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/submit` | `btid, challengeId, params, payloadV2, userId` | `btid, challengeId, params, payload, payloadV2, userId` |
| `GET` | `200` | `https://apis.roblox.com/upsellCard/type` | `-` | `localizedBodyTextOverride, localizedTitleTextOverride, upsellCardType, upsellCardV2Config, upsellCardVersion` |
| `POST` | `200` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://contentdelivery.roblox.com/test-50kb` | `-` | `-` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `OPTIONS` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/my/new-friend-requests/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/my/new-friend-requests/count` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/count` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?userSort=*` | `-` | `HasMore, NextCursor, PageItems, PreviousCursor` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?userSort=*` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/online` | `-` | `data` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/online` | `-` | `-` |
| `GET` | `200` | `https://lms.roblox.com/recipe?iteration=*` | `-` | `ctx, name, next, pulse_delay, pulse_timeout, pulses (+2)` |
| `POST` | `400` | `https://lms.roblox.com/report` | `ctx, data, name, type` | `error, status` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `<json-str>` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version, [].format,requestId,size,targetId,token,type,version, [].format,requestId,size,targetId,type` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://usermoderation.roblox.com/v1/reminder` | `-` | `contentVariant, experimentVariant, interventionId, nudgeType, policyViolation, reminderNumber (+1)` |
| `GET` | `200` | `https://www.roblox.com/home` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/friends` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/users/friends`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=5

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `OPTIONS` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/Social.Friends/values?parameters=*` | `-` | `friend_recommendation_source, show_join_game_button_in_friend_card, show_join_game_button_in_friend_card_desktop_only, show_tc_management_hub` |
| `OPTIONS` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/Social.Friends/values?parameters=*` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/metadata?targetUserId=*` | `-` | `displayName, frequentFriendSortRollout, isFriendsFilterBarEnabled, isFriendsPageSortExperimentEnabled, isFriendsUserDataStoreCacheEnabled, userName` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/metadata?targetUserId=*` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/my/trusted-friends/:id/status` | `-` | `status` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/my/trusted-friends/:id/status` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/count` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?cursor=*&limit=*&userSort=*` | `-` | `HasMore, NextCursor, PageItems, PreviousCursor` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?cursor=*&limit=*&userSort=*` | `-` | `-` |
| `GET` | `200` | `https://games.roblox.com/v1/games/multiget-playability-status?universeIds[]=*` | `-` | `[array]` |
| `OPTIONS` | `200` | `https://games.roblox.com/v1/games/multiget-playability-status?universeIds[]=*` | `-` | `-` |
| `GET` | `200` | `https://lms.roblox.com/recipe?iteration=*` | `-` | `ctx, name, next, pulse_delay, pulse_timeout, pulses (+2)` |
| `POST` | `400` | `https://lms.roblox.com/report` | `ctx, data, name, type` | `error, status` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `-` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `301` | `https://www.roblox.com/friends` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/users/friends` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/users/me` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/users/me`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=5

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/users/me` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/username` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/username`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=5

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/username` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/inventory` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/inventory`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/inventory` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/avatar` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/avatar`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/avatar` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/avatar/editor` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/avatar/editor`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/avatar/editor` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/messages` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/messages`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/messages` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/notifications` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/notifications`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/notifications` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/settings` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/settings`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/settings` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/marketplace` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/marketplace`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://thumbnails.roblox.com/v1/batch` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/marketplace` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/library` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/library`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `OPTIONS` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `-` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `OPTIONS` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `-` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/library` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/groups` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/communities/:id/Capybara-Evolution`
- **Storage/Cookie key counts** (names only, no values): cookies=17, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `204` | `https://apis.roblox.com/community-links/v1/groups/:id/community` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/community-links/v1/groups/:id/community` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/group-details-ui?u=*` | `-` | `checkGroupOrigin, checkTwoWayCommunicationsUpsell, displayDescription, displayGroupAnnouncementPublishing, displayGroupAnnouncements, displayGroupEvents (+18)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/group-details-ui?cCB=*` | `-` | `checkGroupOrigin, checkTwoWayCommunicationsUpsell, displayDescription, displayGroupAnnouncementPublishing, displayGroupAnnouncements, displayGroupEvents (+18)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/group-details-ui?u=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/group-details-ui?cCB=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/profile-platform-api/v1/profiles/get` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/profile-platform-api/v1/profiles/get` | `components, includeComponentOrdering, profileId, profileType` | `componentOrdering, components, gracefulDegradationEnabled, onlyEssentialComponents, profileId, profileType` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://apis.roblox.com/virtual-events/v1/virtual-events/groups/:id` | `-` | `data, nextPageCursor, previousPageCursor` |
| `OPTIONS` | `200` | `https://apis.roblox.com/virtual-events/v1/virtual-events/groups/:id` | `-` | `-` |
| `GET` | `200` | `https://catalog.roblox.com/v1/search/items?category=*&creatorTargetId=*&creatorType=*&cursor=*&limit=*&sortOrder=*&sortType=*` | `-` | `data, keyword, nextPageCursor, previousPageCursor` |
| `OPTIONS` | `200` | `https://catalog.roblox.com/v1/search/items?category=*&creatorTargetId=*&creatorType=*&cursor=*&limit=*&sortOrder=*&sortType=*` | `-` | `-` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `-` |
| `GET` | `200` | `https://games.roblox.com/v1/games?universeIds=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://games.roblox.com/v1/games?universeIds=*` | `-` | `-` |
| `GET` | `200` | `https://games.roblox.com/v1/games/votes?universeIds=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://games.roblox.com/v1/games/votes?universeIds=*` | `-` | `-` |
| `GET` | `200` | `https://games.roblox.com/v2/groups/:id/gamesv2?accessFilter=*&cursor=*&limit=*&sortOrder=*` | `-` | `data, nextPageCursor, previousPageCursor` |
| `OPTIONS` | `200` | `https://games.roblox.com/v2/groups/:id/gamesv2?accessFilter=*&cursor=*&limit=*&sortOrder=*` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id` | `-` | `communityTier, description, hasSocialModules, hasVerifiedBadge, id, isBuildersClubOnly (+5)` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/announcements?announcementIds=*` | `-` | `data, nextPageCursor, previousPageCursor` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/announcements?announcementIds=*` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/community-feature-freezes` | `-` | `features` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/community-feature-freezes` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/emotes` | `-` | `emoteSets` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/emotes` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/forums` | `-` | `data, nextPageCursor, previousPageCursor` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/forums` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/forums/updates?limit=*` | `-` | `data, nextPageCursor, previousPageCursor` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/forums/updates?limit=*` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/membership` | `-` | `areEnemiesAllowed, areGroupFundsVisible, areGroupGamesVisible, canConfigure, canViewMemberList, channelPermissions (+6)` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/membership?includeNotificationPreferences=*` | `-` | `areEnemiesAllowed, areGroupFundsVisible, areGroupGamesVisible, canConfigure, canViewMemberList, channelPermissions (+8)` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/membership` | `-` | `-` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/membership?includeNotificationPreferences=*` | `-` | `-` |
| `GET` | `403` | `https://groups.roblox.com/v1/groups/:id/payouts` | `-` | `errors` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/payouts` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/product-features` | `-` | `AnnouncementAnalytics, AnnouncementArchive, AnnouncementPolls, AnnouncementReactions, AnnouncementsRichTextRead, AnnouncementsRichTextWrite (+33)` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/product-features` | `-` | `-` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/realtime/token` | `-` | `-` |
| `POST` | `200` | `https://groups.roblox.com/v1/groups/:id/realtime/token` | `topicType` | `token` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/relationships/allies?maxRows=*&sortOrder=*&startRowIndex=*` | `-` | `groupId, nextRowIndex, relatedGroups, relationshipType, totalGroupCount` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/relationships/allies?maxRows=*&sortOrder=*&startRowIndex=*` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/:id/roles` | `-` | `groupId, roles` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/:id/roles` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/groups/metadata` | `-` | `areGroupBansEnabled, areProfileGroupsHidden, canEnableGroupNotifications, currentGroupCount, groupLimit, groupStatusMaxLength (+2)` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/metadata` | `-` | `-` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/groups/policies` | `-` | `-` |
| `POST` | `200` | `https://groups.roblox.com/v1/groups/policies` | `groupIds` | `groups` |
| `GET` | `200` | `https://groups.roblox.com/v1/users/:id/groups/roles?includeLocked=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/users/:id/groups/roles?includeLocked=*` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v2/groups/:id/categories/:uuid/permissions/resolved` | `-` | `permissions` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v2/groups/:id/categories/:uuid/permissions/resolved` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `-` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `OPTIONS` | `200` | `https://presence.roblox.com/v1/presence/users` | `-` | `-` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version, [].format,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://www.roblox.com/communities/:id/Capybara-Evolution` | `-` | `-` |
| `GET` | `302` | `https://www.roblox.com/groups` | `-` | `-` |
| `GET` | `302` | `https://www.roblox.com/my/communities` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/develop` (`ok`)

- **Note**: Redirected to create.roblox.com
- **Final URL pattern**: `https://create.roblox.com/dashboard/creations`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=7, sessionStorage=0

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&nameSpace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `GET` | `200` | `https://apis.roblox.com/affiliate-links/v1/links/metadata` | `-` | `isAllowedToCreateForAnyExperience, isEligibleToCreate` |
| `GET` | `200` | `https://apis.roblox.com/affiliate-links/v1/links/requirements` | `-` | `Requirements` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/avatar-marketplace/flags` | `-` | `applicationId, flags, namespace` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/content-access-and-inventory/flags` | `-` | `applicationId, flags, namespace` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-business/flags` | `-` | `applicationId, flags, namespace` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-creations/flags` | `-` | `applicationId, flags, namespace` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/groups/flags` | `-` | `applicationId, flags, namespace` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/override-status` | `-` | `isOverrideAllowed` |
| `GET` | `200` | `https://apis.roblox.com/content-safety/v1/places/:id/safety-status` | `-` | `placeSafetyStatus` |
| `OPTIONS` | `200` | `https://apis.roblox.com/core-content/v1/universe-eligibility/batch` | `-` | `-` |
| `POST` | `200,403` | `https://apis.roblox.com/core-content/v1/universe-eligibility/batch` | `universeIds` | `errors, universeEligibilities` |
| `GET` | `200` | `https://apis.roblox.com/core-content/v2/user/:id/publish-permissions` | `-` | `ageBracket, countryCode, currentTier, notices, requirements, tierOrder` |
| `GET` | `200` | `https://apis.roblox.com/creator-home-api/v1/groups?surface=*` | `-` | `groups` |
| `GET` | `200` | `https://apis.roblox.com/creator-notifications/v1/creator-stream-notifications/users/:id/notifications?count=*&full-refresh=*&notificationChannel=*` | `-` | `creatorStreamNotifications, nextCursor` |
| `GET` | `200` | `https://apis.roblox.com/creator-settings/v2/settings/user/:id/setting/GENERIC_CREATOR_SETTING_TYPE_THEME` | `-` | `settingType, settingValue, userId` |
| `GET` | `200` | `https://apis.roblox.com/creator-transparency-service/v1/creator-acknowledgments` | `-` | `items` |
| `OPTIONS` | `200` | `https://apis.roblox.com/experience-guidelines-service/v1beta1/multi-age-recommendation` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-guidelines-service/v1beta1/multi-age-recommendation` | `universeIds` | `ageRecommendationDetailsByUniverse, headerDisplayName, headerDisplayNameShort` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` | `-` | `showGermanyOnlyLink` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` | `-` | `showCreatorStoreLink` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Creations.Permission/values?parameters=*` | `-` | `enableAtRiskAnnotationOnExperiences, enableAudienceControls, enableAudienceReachOnOverviewPage, enableAudiencesReplacement` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values?parameters=*` | `-` | `searchVersion` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values?parameters=*` | `-` | `enableTalentHubV2M2` |
| `OPTIONS` | `200` | `https://apis.roblox.com/team-create-service/v1/AreUniversesImpacted` | `-` | `-` |
| `POST` | `200,403` | `https://apis.roblox.com/team-create-service/v1/AreUniversesImpacted` | `universeIds` | `Results, errors` |
| `GET` | `200` | `https://apis.roblox.com/teamcreate/v1/MultiGetUniversesActiveSessionMembers?ids=*&maxUsers=*` | `-` | `data` |
| `GET` | `200` | `https://apis.roblox.com/toolbox-service/v1/frontend-flags/values?flags=*` | `-` | `data` |
| `GET` | `200` | `https://apis.roblox.com/universes/v1/search?CreatorTargetId=*&CreatorType=*&IsArchived=*&NeedsAssetOptions=*&SortOrder=*&SortParam=*&Surface=*` | `-` | `data, nextResultIndex, totalHits, totalResults` |
| `GET` | `200` | `https://apis.roblox.com/universes/v1/search?CreatorTargetId=*&CreatorType=*&IsArchived=*&NeedsAssetOptions=*&NeedsReachStatus=*&PageSize=*&SortOrder=*&SortParam=*&Surface=*` | `-` | `data, nextResultIndex, totalHits, totalResults` |
| `GET` | `200` | `https://apis.roblox.com/user-agreements/v1/agreements-resolution/Studio` | `-` | `[array]` |
| `GET` | `200` | `https://create.roblox.com/dashboard/creations` | `-` | `-` |
| `GET` | `200` | `https://itemconfiguration.roblox.com/v1/permissions/item-types?action=*&targetTypes=*` | `-` | `allowedAssetTypes, allowedBundleTypes` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/csp/report?type=*` | `-` | `-` |
| `POST` | `400` | `https://metrics.roblox.com/v1/csp/report?type=*` | `[].age,body,type,url,user_agent` | `errors` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/games/icons?format=*&returnPolicy=*&size=*&universeIds=*` | `-` | `data` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/users/avatar-headshot?format=*&size=*&userIds=*` | `-` | `data` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CommonUI.Controls.json` | `-` | `Action.Accept, Action.AcceptAll, Action.Agree, Action.Allow, Action.Apply, Action.Approve (+69)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Advanced.json` | `-` | `Description.DisableConfirmationV2, Description.DisableConfirmationV3, Description.ForAccountSessionProtectionOffV2, Description.ForAccountSessionProtectionOnV2, Description.NoProtection, Description.NoProtectionWarning (+22)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AgreementsUpdate.json` | `-` | `Button.Accept, Button.Reject, Description.AgreementsUpdate, Description.EnterElectronicSignature, Description.ReviewStatementsToSubmit, Heading.AgreementsUpdate (+10)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Analytics.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AssetTypes.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AvatarAnalytics.json` | `-` | `Action.AvatarZeroState, Description.AvatarZeroState, Description.ExportFromTransactionPage, Description.SalesRevenueDateRange, Description.SalesRevenueDateSummary, Description.SeeAllAvatarItems (+43)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Community.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ConfigureItem.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Controls.json` | `-` | `Action.Accept, Action.Acknowledge, Action.Add, Action.AddVideo, Action.Agree, Action.Apply (+38)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Creations.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DataCollectionSettings.json` | `-` | `Action.Contribute, Action.LearnMore, Description.ConfirmSubmission1, Description.DataSharing1, Description.DataSharing2, Description.DataSharing3 (+20)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DevEx.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DeveloperProducts.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Error.json` | `-` | `Action.BackToProduct, Action.FailedToLoadPage, Action.ReturnToProduct1, Action.ReturnToProduct2, Description.AccessDenied, Description.AccessDeniedAgeOrRegion (+62)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ExperienceReleases.json` | `-` | `Description.ExcludeFromRecommendations, Description.Unlisted, Error.BetaAccessDisabled, Error.ReleaseStatusEnablement, Heading.AdsAlertTitle, Heading.BetaMode (+13)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Features.json` | `-` | `Label.CreatorDashboard, Label.DevEx` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.FiatPaidAccess.json` | `-` | `Action.Cancel, Action.Close, Action.Retry, Action.SendRequest, Description.CleanModHistory, Description.CleanModHistoryShort (+33)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameStringTranslation.json` | `-` | `Description.LockTranslation, Label.AddEntry, Label.AffectedLanguages, Label.ApplyChanges, Label.AutomaticTranslation, Label.Cancel (+67)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameTranslation.json` | `-` | `Action.Back, Action.Cancel, Action.Delete, Action.Remove, Action.Save, Action.Upload (+73)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Home.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Licenses.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.MarketplaceOnboarding.json` | `-` | `Acrtion.EditAccount, Action.Edit, Action.EditInformation, Action.EnableTwoStepVerification, Action.LearnMore, Action.Next (+61)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Navigation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Notifications.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Organization.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PageTitles.json` | `-` | `Heading.CategoryCloudServices, Heading.CategoryCreatorAnalytics, Heading.CategoryCreatorComments, Heading.CategoryCreatorExperiencePermissions, Heading.CategoryCreatorGroups, Heading.CategoryCreatorMonetizationTools (+12)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Passes.json` | `-` | `Action.CancelSale, Action.ConfigurePass, Action.CreatePass, Action.ManagePasses, Description.CurrentListEmpty, Description.ItemForPromotions (+51)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PlayerFeedback.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Preferences.json` | `-` | `Description.BetaMachineTranslations, Description.BetaMachineTranslationsWithoutLink, Description.DocumentationLanguage, Description.SetPreferenceFailed, Description.SetPreferenceSuccessful, Description.SyncDevice (+12)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PublicReach.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RevenueShareAgreements.json` | `-` | `Heading.RevenueShare, Label.SearchRecipients` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RightsPortal.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RoadMap.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ServerManagement.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Settings.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ShareLinkAnalytics.json` | `-` | `Description.ASPS, Description.BookingsPerReactivationSpender, Description.BookingsPerSignupSpender, Description.EmptyState, Description.EstimatedAffiliatePayout, Description.LifetimeLinkMetrics (+29)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ShareLinksManagament.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.StoreAnalytics.json` | `-` | `Action.StoreZeroState, Action.StoreZeroState.ViewItems, Description.Adoption, Description.OpportunityRank, Description.SearchVolume, Description.StoreOpportunityInsights (+37)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.TalentHubV2.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.TaxDocumentation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Taxonomy.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Wallet.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.APIReference.json` | `-` | `Description.DefaultValue, Description.TypeArray, Description.TypeDictionary, Description.TypeObjects, Description.TypeVariant, Description.TypeVoid (+63)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Common.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Navigation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Search.json` | `-` | `Description.NoSearchResultsFound, Description.SearchScreenReaderHelpText, Description.SearchTooltip, Label.Article, Label.AskAssistant, Label.AskAssistantAbout (+17)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Privacy.json` | `-` | `Action.Close, Action.Ok, Body.Error, Body.GpcDetectedSettingDisabledEligible, Body.GpcDetectedSettingDisabledIneligible, Body.GpcDetectedSettingEnabledEligible (+8)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Tracking.json` | `-` | `Action.RequestData, Action.SavePreferences, Action.SetCookieOptions, Description.CookieBannerContent, Description.CookiePreferenceLink, Description.CookieT (+46)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Notifications.Preferences.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://users.roblox.com/v1/users/:id` | `-` | `created, displayName, externalAppDisplayName, hasVerifiedBadge, id, isBanned (+1)` |
| `GET` | `200` | `https://users.roblox.com/v1/users/authenticated` | `-` | `displayName, id, name` |
| `GET` | `301` | `https://www.roblox.com/develop` | `-` | `-` |

### `/create` (`ok`)

- **Note**: Redirected to create.roblox.com
- **Final URL pattern**: `https://create.roblox.com/landing`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=7, sessionStorage=0

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&nameSpace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/creator-business/flags` | `-` | `applicationId, flags, namespace` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/applications/creator-dashboard/namespaces/groups/flags` | `-` | `applicationId, flags, namespace` |
| `GET` | `200` | `https://apis.roblox.com/barista-feature-flags/v1/override-status` | `-` | `isOverrideAllowed` |
| `GET` | `200` | `https://apis.roblox.com/creator-home-api/v1/groups?surface=*` | `-` | `groups` |
| `GET` | `200` | `https://apis.roblox.com/creator-notifications/v1/creator-stream-notifications/users/:id/notifications?count=*&full-refresh=*&notificationChannel=*` | `-` | `creatorStreamNotifications, nextCursor` |
| `GET` | `200` | `https://apis.roblox.com/creator-settings/v2/settings/user/:id/setting/GENERIC_CREATOR_SETTING_TYPE_THEME` | `-` | `settingType, settingValue, userId` |
| `GET` | `200` | `https://apis.roblox.com/creator-transparency-service/v1/creator-acknowledgments` | `-` | `items` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` | `-` | `showGermanyOnlyLink` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` | `-` | `showCreatorStoreLink` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values?parameters=*` | `-` | `searchVersion` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values?parameters=*` | `-` | `enableTalentHubV2M2` |
| `GET` | `200` | `https://apis.roblox.com/user-agreements/v1/agreements-resolution/Studio` | `-` | `[array]` |
| `GET` | `200` | `https://create.roblox.com/landing` | `-` | `-` |
| `GET` | `200` | `https://games.roblox.com/v1/games?universeIds=*` | `-` | `data` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `POST` | `400` | `https://metrics.roblox.com/v1/csp/report?type=*` | `[].age,body,type,url,user_agent` | `errors` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/games/multiget/thumbnails?countPerUniverse=*&defaults=*&format=*&size=*&universeIds=*` | `-` | `data` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/places/gameicons?format=*&placeIds=*&returnPolicy=*&size=*` | `-` | `data` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/users/avatar-headshot?format=*&size=*&userIds=*` | `-` | `data` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CommonUI.Controls.json` | `-` | `Action.Accept, Action.AcceptAll, Action.Agree, Action.Allow, Action.Apply, Action.Approve (+69)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Advanced.json` | `-` | `Description.DisableConfirmationV2, Description.DisableConfirmationV3, Description.ForAccountSessionProtectionOffV2, Description.ForAccountSessionProtectionOnV2, Description.NoProtection, Description.NoProtectionWarning (+22)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AgreementsUpdate.json` | `-` | `Button.Accept, Button.Reject, Description.AgreementsUpdate, Description.EnterElectronicSignature, Description.ReviewStatementsToSubmit, Heading.AgreementsUpdate (+10)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AvatarAnalytics.json` | `-` | `Action.AvatarZeroState, Description.AvatarZeroState, Description.ExportFromTransactionPage, Description.SalesRevenueDateRange, Description.SalesRevenueDateSummary, Description.SeeAllAvatarItems (+43)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Community.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Controls.json` | `-` | `Action.Accept, Action.Acknowledge, Action.Add, Action.AddVideo, Action.Agree, Action.Apply (+38)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Creations.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DataCollectionSettings.json` | `-` | `Action.Contribute, Action.LearnMore, Description.ConfirmSubmission1, Description.DataSharing1, Description.DataSharing2, Description.DataSharing3 (+20)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.DevEx.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Features.json` | `-` | `Label.CreatorDashboard, Label.DevEx` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.FiatPaidAccess.json` | `-` | `Action.Cancel, Action.Close, Action.Retry, Action.SendRequest, Description.CleanModHistory, Description.CleanModHistoryShort (+33)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameStringTranslation.json` | `-` | `Description.LockTranslation, Label.AddEntry, Label.AffectedLanguages, Label.ApplyChanges, Label.AutomaticTranslation, Label.Cancel (+67)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.GameTranslation.json` | `-` | `Action.Back, Action.Cancel, Action.Delete, Action.Remove, Action.Save, Action.Upload (+73)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Home.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Landing.json` | `-` | `Action.AccessCreatorHub, Action.DownloadStudio, Action.GetRobloxStudio, Action.ManageMyContent, Action.StartCreating, Action.StartCreatingWithStudio (+68)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.MarketplaceOnboarding.json` | `-` | `Acrtion.EditAccount, Action.Edit, Action.EditInformation, Action.EnableTwoStepVerification, Action.LearnMore, Action.Next (+61)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Notifications.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Organization.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Preferences.json` | `-` | `Description.BetaMachineTranslations, Description.BetaMachineTranslationsWithoutLink, Description.DocumentationLanguage, Description.SetPreferenceFailed, Description.SetPreferenceSuccessful, Description.SyncDevice (+12)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.PublicReach.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.RoadMap.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Settings.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.ShareLinkAnalytics.json` | `-` | `Description.ASPS, Description.BookingsPerReactivationSpender, Description.BookingsPerSignupSpender, Description.EmptyState, Description.EstimatedAffiliatePayout, Description.LifetimeLinkMetrics (+29)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.StoreAnalytics.json` | `-` | `Action.StoreZeroState, Action.StoreZeroState.ViewItems, Description.Adoption, Description.OpportunityRank, Description.SearchVolume, Description.StoreOpportunityInsights (+37)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Wallet.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Navigation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Privacy.json` | `-` | `Action.Close, Action.Ok, Body.Error, Body.GpcDetectedSettingDisabledEligible, Body.GpcDetectedSettingDisabledIneligible, Body.GpcDetectedSettingEnabledEligible (+8)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Tracking.json` | `-` | `Action.RequestData, Action.SavePreferences, Action.SetCookieOptions, Description.CookieBannerContent, Description.CookiePreferenceLink, Description.CookieT (+46)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Notifications.Preferences.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://users.roblox.com/v1/users/authenticated` | `-` | `displayName, id, name` |
| `GET` | `301` | `https://www.roblox.com/create` | `-` | `-` |

### `/plugins` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/plugins`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/plugins` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/docs` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/docs`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/docs` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/membership` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/membership`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/membership` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/transactions` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/transactions`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=27, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/fiat-paid-access-service/v1/purchase/check-by-user` | `-` | `hasPurchases` |
| `OPTIONS` | `200` | `https://apis.roblox.com/fiat-paid-access-service/v1/purchase/check-by-user` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/legal-text-eea-uk` | `-` | `displayEEAUKLegalText` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/legal-text-eea-uk` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `GET` | `200` | `https://apis.roblox.com/transaction-records/v1/users/:id/transaction-totals?timeFrame=*&transactionType=*&usedTypes=*` | `-` | `adRewardsTotal, adSpendTotal, adsRevsharePayoutsTotal, affiliatePayoutTotal, affiliateSalesTotal, creatorRewardsPayoutsTotal (+29)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/transaction-records/v1/users/:id/transaction-totals?timeFrame=*&transactionType=*&usedTypes=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/transaction-records/v1/users/:id/transaction-types` | `-` | `HasAdRewards, HasAdSpend, HasAdsRevsharePayout, HasAffiliatePayout, HasAffiliateSale, HasCSAdjustment (+22)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/transaction-records/v1/users/:id/transaction-types` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://economy.roblox.com/v2/metadata` | `-` | `IsIpLicenseTransactionsDownloadEnabled, IsTransactionRecordsApiEnabled, isAffiliatePayoutsEnabled, isCommissionRecordsDownloadEnabled, isCreatorHubTransactionsBannerEnabled, isGroupCommissionsPageEnabled (+9)` |
| `OPTIONS` | `200` | `https://economy.roblox.com/v2/metadata` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://www.roblox.com/transactions` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/giftcards` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/giftcards`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=28, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/user-agreements/v1/agreements-resolution/web` | `-` | `[array]` |
| `OPTIONS` | `200` | `https://apis.roblox.com/user-agreements/v1/agreements-resolution/web` | `-` | `-` |
| `POST` | `200,403` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `errors, message, sessionId, status` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales` | `-` | `data` |
| `OPTIONS` | `200` | `https://locale.roblox.com/v1/locales` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/giftcards` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/codes` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/codes`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=28, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `OPTIONS` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `OPTIONS` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `OPTIONS` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `OPTIONS` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `OPTIONS` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `404` | `https://www.roblox.com/codes` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/referrals` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/referrals`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=28, sessionStorage=6

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://thumbnails.roblox.com/v1/batch` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `-` |
| `GET` | `404` | `https://www.roblox.com/referrals` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/users/profile` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/users/:id/profile`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=29, sessionStorage=7

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `OPTIONS` | `200` | `https://apis.roblox.com/experience-guidelines-service/v2beta1/batch-rating-display` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-guidelines-service/v2beta1/batch-rating-display` | `universeIds` | `displayRating` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-trusted-friends` | `-` | `enableTrustedFriendsManagementOnWeb` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-trusted-friends` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/profile-platform-api/v1/profiles/get` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/profile-platform-api/v1/profiles/get` | `components, includeComponentOrdering, profileId, profileType` | `componentOrdering, components, gracefulDegradationEnabled, onlyEssentialComponents, profileId, profileType` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200,403` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `errors, namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200,403` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `errors, message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `302` | `https://assetdelivery.roblox.com/v1/asset/?id=*` | `-` | `-` |
| `GET` | `200` | `https://badges.roblox.com/v1/badges/:id` | `-` | `awardingUniverse, created, description, displayDescription, displayIconImageId, displayName (+6)` |
| `OPTIONS` | `200` | `https://badges.roblox.com/v1/badges/:id` | `-` | `-` |
| `OPTIONS` | `200` | `https://catalog.roblox.com/v1/catalog/items/details` | `-` | `-` |
| `POST` | `200,403` | `https://catalog.roblox.com/v1/catalog/items/details` | `items` | `data, errors` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/my/new-friend-requests/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/my/new-friend-requests/count` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/count` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?userSort=*` | `-` | `HasMore, NextCursor, PageItems, PreviousCursor` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?userSort=*` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/online` | `-` | `data` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/online` | `-` | `-` |
| `GET` | `200` | `https://games.roblox.com/v1/games?universeIds=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://games.roblox.com/v1/games?universeIds=*` | `-` | `-` |
| `GET` | `200` | `https://games.roblox.com/v1/games/votes?universeIds=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://games.roblox.com/v1/games/votes?universeIds=*` | `-` | `-` |
| `GET` | `200` | `https://groups.roblox.com/v1/users/:id/groups/roles?includeLocked=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://groups.roblox.com/v1/users/:id/groups/roles?includeLocked=*` | `-` | `-` |
| `GET` | `200` | `https://lms.roblox.com/recipe?iteration=*` | `-` | `ctx, name, next, pulse_delay, pulse_timeout, pulses (+2)` |
| `OPTIONS` | `200` | `https://lms.roblox.com/report` | `-` | `-` |
| `POST` | `400` | `https://lms.roblox.com/report` | `ctx, data, name, type` | `error, status` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales` | `-` | `data` |
| `OPTIONS` | `200` | `https://locale.roblox.com/v1/locales` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `-` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `-` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `OPTIONS` | `200` | `https://presence.roblox.com/v1/presence/users` | `-` | `-` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `OPTIONS` | `200` | `https://thumbnails.roblox.com/v1/batch` | `-` | `-` |
| `POST` | `200,429` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version, [].format,requestId,size,targetId,token,type,version, [].format,requestId,size,targetId,type` | `data, errors` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `OPTIONS` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/users/:id/profile` | `-` | `-` |
| `GET` | `302` | `https://www.roblox.com/users/profile` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/my/avatar` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/my/avatar`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=29, sessionStorage=7

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/feature-access?featureNames=*&nameSpace=*` | `-` | `features` |
| `OPTIONS` | `200` | `https://apis.roblox.com/access-management/v1/feature-access?featureNames=*&nameSpace=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `POST` | `200,403` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `errors, message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://avatar.roblox.com/v1/avatar-inventory?itemCategories[0].ItemSubType=*&itemCategories[0].ItemType=*&pageLimit=*&sortOption=*` | `-` | `avatarInventoryItems, nextPageToken` |
| `GET` | `200` | `https://avatar.roblox.com/v1/avatar-inventory?pageLimit=*&sortOption=*` | `-` | `avatarInventoryItems, nextPageToken` |
| `OPTIONS` | `200` | `https://avatar.roblox.com/v1/avatar-inventory?itemCategories[0].ItemSubType=*&itemCategories[0].ItemType=*&pageLimit=*&sortOption=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://avatar.roblox.com/v1/avatar-inventory?pageLimit=*&sortOption=*` | `-` | `-` |
| `GET` | `200` | `https://avatar.roblox.com/v1/avatar-rules` | `-` | `accessoryRefinementLowerBounds, accessoryRefinementTypes, accessoryRefinementUpperBounds, basicBodyColorsPalette, bodyColorsPalette, bundlesEnabledForUser (+7)` |
| `OPTIONS` | `200` | `https://avatar.roblox.com/v1/avatar-rules` | `-` | `-` |
| `GET` | `200` | `https://avatar.roblox.com/v4/avatar?selectionTypes=*` | `-` | `avatarConfigurations, avatarModel` |
| `OPTIONS` | `200` | `https://avatar.roblox.com/v4/avatar?selectionTypes=*` | `-` | `-` |
| `GET` | `200` | `https://avatar.roblox.com/v4/outfits/:id/details?checkAssetAvailability=*` | `-` | `outfitConfigurations, outfitModel` |
| `OPTIONS` | `200` | `https://avatar.roblox.com/v4/outfits/:id/details?checkAssetAvailability=*` | `-` | `-` |
| `POST` | `429` | `https://catalog.roblox.com/v1/catalog/items/details` | `items` | `errors` |
| `GET` | `200` | `https://catalog.roblox.com/v1/catalog/metadata` | `-` | `LCEnabledInEditorAndCatalog, autocompleteAvatarSearchNumToDisplay, autocompleteOmniSearchNumToDisplay, categoryOptimizationEnabled, is3dInEachItemCardAbTestingEnabled, is3dInEachItemCardEnabled (+16)` |
| `OPTIONS` | `200` | `https://catalog.roblox.com/v1/catalog/metadata` | `-` | `-` |
| `GET` | `200` | `https://catalog.roblox.com/v1/categories` | `-` | `[array]` |
| `OPTIONS` | `200` | `https://catalog.roblox.com/v1/categories` | `-` | `-` |
| `GET` | `200` | `https://catalog.roblox.com/v1/subcategories` | `-` | `Accessories, All, AllBundles, AnimationBundles, AnimationPackage, Audio (+51)` |
| `OPTIONS` | `200` | `https://catalog.roblox.com/v1/subcategories` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `GET` | `200` | `https://inventory.roblox.com/v1/users/:id/items/:id/:id/is-owned` | `-` | `-` |
| `OPTIONS` | `200` | `https://inventory.roblox.com/v1/users/:id/items/:id/:id/is-owned` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales` | `-` | `data` |
| `OPTIONS` | `200` | `https://locale.roblox.com/v1/locales` | `-` | `-` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `-` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `<json-str>` | `` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,type, [].format,includeBackground,requestId,size,targetId,type,version, [].format,requestId,size,targetId,type` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://users.roblox.com/v1/users/:id` | `-` | `created, displayName, externalAppDisplayName, hasVerifiedBadge, id, isBanned (+1)` |
| `OPTIONS` | `200` | `https://users.roblox.com/v1/users/:id` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/my/avatar` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/my/messages` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/my/messages`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=29, sessionStorage=7

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/private-messages-ui?version=*` | `-` | `displayInboxDeprecationBanner, displayInboxDeprecationBannerV2, displayInboxDeprecationBannerV3, displayInboxDeprecationBannerV4, displayNewsTab, enableCursorPagination (+1)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/private-messages-ui?version=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `POST` | `200,403` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `errors, message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales` | `-` | `data` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/announcements/metadata` | `-` | `numOfAnnouncements` |
| `OPTIONS` | `200` | `https://privatemessages.roblox.com/v1/announcements/metadata` | `-` | `-` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages?messageTab=*&pageSize=*&useCursor=*` | `-` | `collection, firstPageToken, hasMore, pageNumber, pageWindow, totalCollectionSize (+1)` |
| `OPTIONS` | `200` | `https://privatemessages.roblox.com/v1/messages?messageTab=*&pageSize=*&useCursor=*` | `-` | `-` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,type` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://users.roblox.com/v1/users/:id` | `-` | `created, displayName, externalAppDisplayName, hasVerifiedBadge, id, isBanned (+1)` |
| `GET` | `200` | `https://www.roblox.com/my/messages` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/my/account` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/my/account`
- **Storage/Cookie key counts** (names only, no values): cookies=20, localStorage=29, sessionStorage=7

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://accountinformation.roblox.com/v1/phone` | `-` | `canBypassPasswordForPhoneUpdate, countryCode, isVerified, phone, prefix, verificationCodeLength` |
| `OPTIONS` | `200` | `https://accountinformation.roblox.com/v1/phone` | `-` | `-` |
| `GET` | `200` | `https://accountsettings.roblox.com/v1/account/settings/account-country` | `-` | `value` |
| `OPTIONS` | `200` | `https://accountsettings.roblox.com/v1/account/settings/account-country` | `-` | `-` |
| `GET` | `200` | `https://accountsettings.roblox.com/v1/emails` | `-` | `pendingEmail, verifiedEmail` |
| `OPTIONS` | `200` | `https://accountsettings.roblox.com/v1/emails` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `OPTIONS` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/account-management-api/graphql/AccountSettingsQuery/pI4yH8pYRe-ns_3r0y_FIA?variables=*` | `-` | `data` |
| `OPTIONS` | `200` | `https://apis.roblox.com/account-management-api/graphql/AccountSettingsQuery/pI4yH8pYRe-ns_3r0y_FIA?variables=*` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `GET` | `200` | `https://apis.roblox.com/age-verification-service/v1/age-verification/undo-age-verification-eligibility` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/age-verification-service/v1/age-verification/undo-age-verification-eligibility` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/age-verification-service/v1/age-verification/verified-age` | `-` | `isSeventeenPlus, isVerified, verifiedAge` |
| `OPTIONS` | `200` | `https://apis.roblox.com/age-verification-service/v1/age-verification/verified-age` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/account-info-age-verification` | `-` | `acceptDownageAvailable, faeAvailable, idvAvailable, requireIDReverification, undoAgeVerificationAvailable, vpcForFaeAvailable` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/account-info-age-verification` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/account-settings-ui` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/account-settings-ui` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/display-names` | `-` | `RealNamesInDisplayNamesEnabled` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/display-names` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `GET` | `200` | `https://apis.roblox.com/parental-controls-api/v1/parental-controls/consents?childUserId=*&consentStatus=*&consentType=*` | `-` | `consents, nextCursor` |
| `OPTIONS` | `200` | `https://apis.roblox.com/parental-controls-api/v1/parental-controls/consents?childUserId=*&consentStatus=*&consentType=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/parental-controls-api/v1/parental-controls/get-linked-parents` | `-` | `canAddParent, eligibleAddParentUpsellVariant, eligibleParentTypesToAdd, parents` |
| `OPTIONS` | `200` | `https://apis.roblox.com/parental-controls-api/v1/parental-controls/get-linked-parents` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200,403` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `errors, namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `GET` | `200` | `https://apis.roblox.com/test-pilot-api/v1/beta-programs` | `-` | `betaPrograms` |
| `OPTIONS` | `200` | `https://apis.roblox.com/test-pilot-api/v1/beta-programs` | `-` | `-` |
| `POST` | `200,403` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `errors, message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://apis.roblox.com/user-settings-api/v1/account-insights/age-group` | `-` | `ageGroupTranslationKey, ageVerificationDeadline, estimatedAge, estimatedAgeGroupTranslationKey, isChecked, isPendingWithUnknownDeadline` |
| `OPTIONS` | `200` | `https://apis.roblox.com/user-settings-api/v1/account-insights/age-group` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/user-settings-api/v1/user-settings` | `-` | `accountTheme, allowAIRephrase, allowAnnouncementsEmailNotifications, allowCrossAgeGroupStudioCollaboration, allowFacialAgeEstimation, allowMarketingEmailNotifications (+34)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/user-settings-api/v1/user-settings` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/user-settings-api/v1/user-settings/metadata` | `-` | `displayAdsSettings, displaySpendLimitSettings, displayUpdateFriendsAboutMyActivitySetting, hideEmailAddressChangeField, hideParentPin, isAccountRestrictionsDoubleWriteEnabled (+9)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/user-settings-api/v1/user-settings/metadata` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/user-settings-api/v1/user-settings/settings-and-options` | `-` | `accountTheme, allowAIRephrase, allowAnnouncementsEmailNotifications, allowCrossAgeGroupStudioCollaboration, allowEnableEmailNotifications, allowEnableExperienceNotifications (+37)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/user-settings-api/v1/user-settings/settings-and-options` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/user-settings-api/v2/user-settings/settings-and-options-subset` | `-` | `accountTheme, aggregatedDesktopNotifications, allowAIRephrase, allowCrossAgeGroupStudioCollaboration, allowIdentityVerification, allowPresetChat (+16)` |
| `OPTIONS` | `200` | `https://apis.roblox.com/user-settings-api/v2/user-settings/settings-and-options-subset` | `-` | `-` |
| `GET` | `200` | `https://auth.roblox.com/v1/metadata` | `-` | `IsAccountRecoveryPromptEnabled, IsAltBrowserTracker, IsContactMethodRequiredAtSignup, IsEmailUpsellAtLogoutEnabled, IsLoginRedirectPageEnabled, IsPasskeyFeatureEnabled (+5)` |
| `OPTIONS` | `200` | `https://auth.roblox.com/v1/metadata` | `-` | `-` |
| `OPTIONS` | `200` | `https://auth.roblox.com/v1/passkey/ListCredentials` | `-` | `-` |
| `POST` | `200,403` | `https://auth.roblox.com/v1/passkey/ListCredentials` | `all` | `code, credentials, message` |
| `GET` | `200` | `https://auth.roblox.com/v1/username/change/price` | `-` | `basePriceInRobux, isFreeUsernameChange, priceInRobux` |
| `OPTIONS` | `200` | `https://auth.roblox.com/v1/username/change/price` | `-` | `-` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `-` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://users.roblox.com/v1/birthdate` | `-` | `birthDay, birthMonth, birthYear` |
| `OPTIONS` | `200` | `https://users.roblox.com/v1/birthdate` | `-` | `-` |
| `GET` | `200` | `https://users.roblox.com/v1/gender` | `-` | `gender` |
| `OPTIONS` | `200` | `https://users.roblox.com/v1/gender` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/my/account` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/my/settings/json` | `-` | `AccountAgeInDays, AccountSettingsApiDomain, AgeBracket, AllowedNotificationSourceTypes, AllowedReceiverDestinationTypes, ApiProxyDomain (+57)` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/catalog` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/catalog?salesTypeFilter=*&taxonomy=*`
- **Storage/Cookie key counts** (names only, no values): cookies=20, localStorage=30, sessionStorage=7

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `OPTIONS` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `OPTIONS` | `200` | `https://apis.roblox.com/challenge/v1/continue` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/challenge/v1/continue` | `challengeID, challengeMetadata, challengeType` | `challengeId, challengeMetadata, challengeType` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/app-policy` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/vng-buy-robux` | `-` | `shouldShowVng` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/vng-buy-robux` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `GET` | `200` | `https://apis.roblox.com/marketplace-sales/v1/offers?featureKey=*&userId=*` | `-` | `offers` |
| `OPTIONS` | `200` | `https://apis.roblox.com/marketplace-sales/v1/offers?featureKey=*&userId=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/marketplace-widgets/v1/widgets/web?requestId=*` | `-` | `widgets` |
| `OPTIONS` | `200` | `https://apis.roblox.com/marketplace-widgets/v1/widgets/web?requestId=*` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/fetch?challengeId=*&identifier=*` | `-` | `-` |
| `GET` | `200,403` | `https://apis.roblox.com/rotating-client-service/v1/heartbeat?pathname=*` | `-` | `errors` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/heartbeat?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/submit` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/submit` | `btid, challengeId, params, payloadV2, userId` | `btid, challengeId, params, payload, payloadV2, userId` |
| `POST` | `200` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `POST` | `200` | `https://catalog.roblox.com/v1/catalog/items/details` | `items` | `data` |
| `GET` | `200` | `https://catalog.roblox.com/v1/catalog/metadata` | `-` | `LCEnabledInEditorAndCatalog, autocompleteAvatarSearchNumToDisplay, autocompleteOmniSearchNumToDisplay, categoryOptimizationEnabled, is3dInEachItemCardAbTestingEnabled, is3dInEachItemCardEnabled (+16)` |
| `GET` | `200` | `https://catalog.roblox.com/v1/search/navigation-menu-items` | `-` | `allCategories, categories, categoriesWithCreator, creatorFilters, customRobuxFilter, defaultCategory (+16)` |
| `OPTIONS` | `200` | `https://catalog.roblox.com/v1/search/navigation-menu-items` | `-` | `-` |
| `OPTIONS` | `200` | `https://catalog.roblox.com/v1/topic/get-topics` | `-` | `-` |
| `POST` | `200` | `https://catalog.roblox.com/v1/topic/get-topics` | `items, maxResult, selectTopics` | `error, queries, topics` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends?userSort=*` | `-` | `data` |
| `GET` | `200` | `https://lms.roblox.com/recipe?iteration=*` | `-` | `ctx, name, next, pulse_delay, pulse_timeout, pulses (+2)` |
| `OPTIONS` | `200` | `https://lms.roblox.com/report` | `-` | `-` |
| `POST` | `400` | `https://lms.roblox.com/report` | `ctx, data, name, type` | `error, status` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `-` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `<json-str>` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version, [].format,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://www.roblox.com/catalog` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/upgrades/robux` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/upgrades/robux`
- **Storage/Cookie key counts** (names only, no values): cookies=20, localStorage=31, sessionStorage=7

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/texas-u18-vpc-optimization` | `-` | `texasU18VPCOptimizationEnabled, texasU18VPCOptimizationEnabledForEveryone` |
| `OPTIONS` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/texas-u18-vpc-optimization` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `GET` | `200` | `https://apis.roblox.com/payments-gateway/v1/feature/metadata?userId=*` | `-` | `iosRedesignMetadata, legalDisclosureMetadata, personalizedBonusMetadata, shouldShowFirstTimePurchaseConsent` |
| `OPTIONS` | `200` | `https://apis.roblox.com/payments-gateway/v1/feature/metadata?userId=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/payments-gateway/v1/get-quick-pay-metadata?productIds=*&quickPayFlowType=*` | `-` | `isUserEligible, legalDisclosureTranslationKey, subscribedRobuxProductOffers` |
| `OPTIONS` | `200` | `https://apis.roblox.com/payments-gateway/v1/get-quick-pay-metadata?productIds=*&quickPayFlowType=*` | `-` | `-` |
| `POST` | `200,403` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, errors, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200,403` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `errors, namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `GET` | `200` | `https://apis.roblox.com/subscriptions/v2/referrals?PageSize=*&Status=*` | `-` | `hasMore, nextCursor, referrals` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?userSort=*` | `-` | `HasMore, NextCursor, PageItems, PreviousCursor` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/find?userSort=*` | `-` | `-` |
| `GET` | `200` | `https://friends.roblox.com/v1/users/:id/friends/online` | `-` | `data` |
| `OPTIONS` | `200` | `https://friends.roblox.com/v1/users/:id/friends/online` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `-` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version, [].format,requestId,size,targetId,type` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://www.roblox.com/upgrades/robux` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `/trades` (`ok`)

- **Final URL pattern**: `https://www.roblox.com/trades?tab=*`
- **Storage/Cookie key counts** (names only, no values): cookies=20, localStorage=32, sessionStorage=7

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/access-management/v1/upsell-feature-access?featureName=*&namespace=*` | `-` | `access, featureName, recourse, recourses, shouldPrompt, v2Recourses` |
| `POST` | `200` | `https://apis.roblox.com/account-security-service/v1/metrics/record` | `identifier, labelValues, name, value` | `` |
| `GET` | `200` | `https://apis.roblox.com/account-security-service/v1/prompt-assignments?shouldReturnMetadata=*` | `-` | `[array]` |
| `POST` | `200` | `https://apis.roblox.com/beacon-api/v1/measurements` | `[].jsonData,metricName` | `message` |
| `GET` | `200` | `https://apis.roblox.com/credit-balance/v1/get-credit-balance-for-navigation` | `-` | `creditBalance, creditDisplayConfig, currencyCode` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/optimized` | `<body:application/x-protobuf>` | `-` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/chat-ui` | `-` | `chatTimeoutsLearnMoreUrl, expandedChatEnabled, isWebChatTcEnabled, useChatTimeouts, useDurableReplayGapRefetch, useOneToOneOsaContextCards (+1)` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/cookie-policy` | `-` | `EssentialCookieList, NonEssentialCookieList, RestrictNonEssentialTrackingConsent, ShouldCallEvidon, ShouldDisplayCookieBannerV3` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/footer-ui` | `-` | `IsPrivacyChoiceModalEnabled` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/navigation-header-ui` | `-` | `notificationsCanAccessStream, shouldShowVng` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-agreements-policy` | `-` | `cooldownPeriodInMs` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/user-heartbeats` | `-` | `intervalTimeMs, isEnabled, rolloutPercentage` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/web-plus-identity-badge` | `-` | `plusIdentityBadgeEnabled` |
| `POST` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-chat-moderation-statuses` | `ids` | `conversation_timeout_ranges, user_timeout_range` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-conversation-metadata` | `-` | `global_unread_count, global_unread_message_count` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/get-user-conversations?include_user_data=*&pageSize=*` | `-` | `conversations, next_cursor` |
| `GET` | `200` | `https://apis.roblox.com/platform-chat-api/v1/metadata?userId=*` | `-` | `cachedDataFromLocalStorageExpirationMS, chatDataFromLocalStorageExpirationSeconds, isAliasChatForClientSideEnabled, isChatDataFromLocalStorageEnabled, isChatEnabled, isChatEnabledByGlobalRules (+24)` |
| `POST` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/values` | `layers` | `layers, platformType, platformTypeId, projectId, publishedAt, userAgent (+1)` |
| `GET` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/config` | `-` | `namespaces` |
| `POST` | `200` | `https://apis.roblox.com/realtime-replay-api/v1/replay` | `namespaceLastSeenSequenceNumbers` | `namespacesWithGap, notifications, updatedSequenceNumbers` |
| `GET` | `200` | `https://apis.roblox.com/robuxbadge/v1/robuxbadge` | `-` | `active_virtual_item_start_time_seconds_utc, is_virtual_item_available` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://apis.roblox.com/rotating-client-service/v1/defer/raven?pathname=*` | `-` | `-` |
| `GET` | `200` | `https://apis.roblox.com/rotating-client-service/v1/prelude/latest` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/rotating-client-service/v1/register` | `identifier, key` | `robloxApiKeyBase64, robloxSignature` |
| `POST` | `200` | `https://apis.roblox.com/user-heartbeats-api/pulse` | `clientSideTimestampEpochMs, locationInfo, sessionInfo` | `message, sessionId, status` |
| `POST` | `200` | `https://apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles` | `fields, userIds` | `errors, profileDetails` |
| `GET` | `200` | `https://apis.roblox.com/user-settings-api/v1/user-settings` | `-` | `accountTheme, allowAIRephrase, allowAnnouncementsEmailNotifications, allowCrossAgeGroupStudioCollaboration, allowFacialAgeEstimation, allowMarketingEmailNotifications (+34)` |
| `GET` | `200` | `https://economy.roblox.com/v1/users/:id/currency` | `-` | `robux` |
| `GET` | `200` | `https://friends.roblox.com/v1/user/friend-requests/count` | `-` | `count` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `-` |
| `POST` | `200` | `https://metrics.roblox.com/v1/games/report-event?name=*` | `-` | `` |
| `GET` | `200` | `https://metrics.roblox.com/v1/thumbnails/metadata` | `-` | `logRatio` |
| `GET` | `200` | `https://notifications.roblox.com/v2/stream-notifications/unread-count` | `-` | `statusMessage, unreadNotifications` |
| `POST` | `200` | `https://presence.roblox.com/v1/presence/users` | `userIds` | `userPresences` |
| `GET` | `200` | `https://privatemessages.roblox.com/v1/messages/unread/count` | `-` | `count` |
| `GET` | `200` | `https://realtime-signalr.roblox.com/userhub` | `-` | `-` |
| `POST` | `200` | `https://thumbnails.roblox.com/v1/batch` | `[].format,includeBackground,includeProfileFrame,requestId,size,targetId,token,type,version` | `data` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/Inbound?cursor=*&limit=*&sortOrder=*` | `-` | `data, nextPageCursor, previousPageCursor` |
| `OPTIONS` | `200` | `https://trades.roblox.com/v1/trades/Inbound?cursor=*&limit=*&sortOrder=*` | `-` | `-` |
| `OPTIONS` | `200` | `https://trades.roblox.com/v1/trades/expire-outdated` | `-` | `-` |
| `POST` | `200` | `https://trades.roblox.com/v1/trades/expire-outdated` | `-` | `` |
| `GET` | `200` | `https://trades.roblox.com/v1/trades/inbound/count` | `-` | `count` |
| `GET` | `200` | `https://trades.roblox.com/v2/users/:id/tradableItems?limit=*&sortBy=*&sortOrder=*` | `-` | `items, nextPageCursor, userId` |
| `OPTIONS` | `200` | `https://trades.roblox.com/v2/users/:id/tradableItems?limit=*&sortBy=*&sortOrder=*` | `-` | `-` |
| `GET` | `200` | `https://trades.roblox.com/v2/users/me/can-trade` | `-` | `canTrade, currencyTransferEligibility, freeTradesAllowance, tradeEligibility, userId` |
| `OPTIONS` | `200` | `https://trades.roblox.com/v2/users/me/can-trade` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/trades` | `-` | `-` |
| `GET` | `200` | `https://www.roblox.com/worker-resources/script/?component=*&v=*` | `-` | `-` |

### `https://create.roblox.com/store/plugins` (`ok`)

- **Note**: Redirected to create.roblox.com
- **Final URL pattern**: `https://create.roblox.com/store/category/plugins`
- **Storage/Cookie key counts** (names only, no values): cookies=18, localStorage=7, sessionStorage=0

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/creator-home-api/v1/groups?surface=*` | `-` | `groups` |
| `GET` | `200` | `https://apis.roblox.com/creator-notifications/v1/creator-stream-notifications/users/:id/notifications?count=*&full-refresh=*&notificationChannel=*` | `-` | `creatorStreamNotifications, nextCursor` |
| `GET` | `200` | `https://apis.roblox.com/creator-settings/v2/settings/user/:id/setting/GENERIC_CREATOR_SETTING_TYPE_THEME` | `-` | `settingType, settingValue, userId` |
| `POST` | `200` | `https://apis.roblox.com/experience-signals-ingest/public/v1/events/single` | `<body:application/x-protobuf>` | `-` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` | `-` | `showGermanyOnlyLink` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` | `-` | `showCreatorStoreLink` |
| `GET` | `200` | `https://apis.roblox.com/marketplace-fiat-service/v1/purchaser/status` | `-` | `purchaserStatus` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values?parameters=*` | `-` | `searchVersion` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values?parameters=*` | `-` | `enableTalentHubV2M2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorMarketplace/values?parameters=*` | `-` | `asset_details_redesign, get_assets_from_edge` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorStoreDiscovery/values?parameters=*` | `-` | `enableCommunityTemplates` |
| `GET` | `200` | `https://apis.roblox.com/toolbox-service/v1/frontend-flags/values?flags=*` | `-` | `data` |
| `GET` | `200` | `https://apis.roblox.com/toolbox-service/v1/home/:id/configuration?locale=*` | `-` | `sections` |
| `OPTIONS` | `200` | `https://apis.roblox.com/toolbox-service/v2/assets:search` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/toolbox-service/v2/assets:search` | `categoryPath, maxPageSize, pageNumber, searchCategoryType, searchView, swimlane` | `creatorStoreAssets, filteredKeyword, nextPageToken, queryFacets, totalResults` |
| `GET` | `200` | `https://apis.roblox.com/toolbox-service/v2/home/configuration?locale=*` | `-` | `children, defaultGrid, displayName, swimlanes` |
| `GET` | `200` | `https://create.roblox.com/store/category/plugins` | `-` | `-` |
| `GET` | `301` | `https://create.roblox.com/store/plugins` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `OPTIONS` | `200` | `https://metrics.roblox.com/v1/csp/report?type=*` | `-` | `-` |
| `POST` | `400` | `https://metrics.roblox.com/v1/csp/report?type=*` | `[].age,body,type,url,user_agent` | `errors` |
| `GET` | `200,429` | `https://thumbnails.roblox.com/v1/assets?assetIds=*&format=*&returnPolicy=*&size=*` | `-` | `data, errors` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/users/avatar-headshot?format=*&size=*&userIds=*` | `-` | `data` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CommonUI.Controls.json` | `-` | `Action.Accept, Action.AcceptAll, Action.Agree, Action.Allow, Action.Apply, Action.Approve (+69)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AssetTypes.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Controls.json` | `-` | `Action.Accept, Action.Acknowledge, Action.Add, Action.AddVideo, Action.Agree, Action.Apply (+38)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Error.json` | `-` | `Action.BackToProduct, Action.FailedToLoadPage, Action.ReturnToProduct1, Action.ReturnToProduct2, Description.AccessDenied, Description.AccessDeniedAgeOrRegion (+62)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Licenses.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Moderation.json` | `-` | `Action.GoToRoblox, Action.Logout, Action.ReactivateAccount, Action.RequestAppeal, Action.UserAgree, Description.AvoidSelectRemoval (+12)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Navigation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.APIReference.json` | `-` | `Description.DefaultValue, Description.TypeArray, Description.TypeDictionary, Description.TypeObjects, Description.TypeVariant, Description.TypeVoid (+63)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Common.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Navigation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Search.json` | `-` | `Description.NoSearchResultsFound, Description.SearchScreenReaderHelpText, Description.SearchTooltip, Label.Article, Label.AskAssistant, Label.AskAssistantAbout (+17)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.AudioCategories.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Browse.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Common.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Error.json` | `-` | `Description.AccessDenied, Description.PageNotFound, Description.UnknownError, Error.AssetArchived, Error.AssetModerated, Error.AudioPreviewUnavailableOnBrowser (+19)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.ItemDetails.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Navigation.json` | `-` | `Action.AllAudio, Action.AllDecals, Action.AllFonts, Action.AllGameplay, Action.AllMeshParts, Action.AllModels (+17)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Reviews.json` | `-` | `Label.Assettype, Label.AuthenticatedUserReview, Label.ContainsInappropriateContent, Label.CreateReview, Label.CreatorReply, Label.Delete (+39)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Saves.json` | `-` | `Action.Remove, Description.DeleteSaves, Error.MaxSavesReached, Heading.DeleteSave, Heading.DeleteSaves, Label.AddToSaves (+34)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.AppealsPortal.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Moderation.json` | `-` | `Foreshadow.1Day, Foreshadow.3Day, Foreshadow.7Day, Foreshadow.Ban, Foreshadow.General, Foreshadow.Title (+17)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.NotApproved.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://users.roblox.com/v1/users/:id` | `-` | `created, displayName, externalAppDisplayName, hasVerifiedBadge, id, isBanned (+1)` |
| `GET` | `200` | `https://users.roblox.com/v1/users/authenticated` | `-` | `displayName, id, name` |

### `https://create.roblox.com/docs` (`ok`)

- **Note**: Redirected to create.roblox.com
- **Final URL pattern**: `https://create.roblox.com/docs`
- **Storage/Cookie key counts** (names only, no values): cookies=19, localStorage=7, sessionStorage=0

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `GET` | `200` | `https://apis.roblox.com/creator-home-api/v1/groups?surface=*` | `-` | `groups` |
| `GET` | `200` | `https://apis.roblox.com/creator-notifications/v1/creator-stream-notifications/users/:id/notifications?count=*&full-refresh=*&notificationChannel=*` | `-` | `creatorStreamNotifications, nextCursor` |
| `GET` | `200` | `https://apis.roblox.com/creator-settings/v2/settings/user/:id/setting/GENERIC_CREATOR_SETTING_TYPE_THEME` | `-` | `settingType, settingValue, userId` |
| `GET` | `200` | `https://apis.roblox.com/creator-updates-api/v1/changelog/posts?lang=*&pageSize=*` | `-` | `page, pageSize, posts, totalCount` |
| `GET` | `200` | `https://apis.roblox.com/feedback/v1/channels/documentation` | `-` | `channel` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` | `-` | `showGermanyOnlyLink` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` | `-` | `showCreatorStoreLink` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values?parameters=*` | `-` | `searchVersion` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.UserId/values?parameters=*` | `-` | `enableHubSearch` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableIAM2, enableLuobu (+1)` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values?parameters=*` | `-` | `enableTalentHubV2M2` |
| `GET` | `200` | `https://create.roblox.com/docs` | `-` | `-` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/assets.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/avatar.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/cloud.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/creator-programs.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/experiences.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/get-started.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/index.json` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/learn/more.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/production/analytics.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/reference/engine.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/samples.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/studio.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://create.roblox.com/docs/_next/data/PIhSyJfI-HYKdn9Q3ZN3X/tutorials.json?slugs=*` | `-` | `__N_SSG, pageProps` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `POST` | `400` | `https://metrics.roblox.com/v1/csp/report?type=*` | `[].age,body,type,url,user_agent` | `errors` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/users/avatar-headshot?format=*&size=*&userIds=*` | `-` | `data` |
| `GET` | `200` | `https://users.roblox.com/v1/users/:id` | `-` | `created, displayName, externalAppDisplayName, hasVerifiedBadge, id, isBanned (+1)` |
| `GET` | `200` | `https://users.roblox.com/v1/users/authenticated` | `-` | `displayName, id, name` |

### `https://create.roblox.com/store/models` (`ok`)

- **Note**: Redirected to create.roblox.com
- **Final URL pattern**: `https://create.roblox.com/store/models`
- **Storage/Cookie key counts** (names only, no values): cookies=19, localStorage=7, sessionStorage=0

| Method | Status | URL Pattern | Request Body Keys | Schema Type / Top Keys |
| --- | --- | --- | --- | --- |
| `OPTIONS` | `200` | `https://apis.roblox.com/content-licensing-api/v1/recommendations/license-recommendations` | `-` | `-` |
| `POST` | `200` | `https://apis.roblox.com/content-licensing-api/v1/recommendations/license-recommendations` | `creatorId, creatorType, includeFeatured` | `recommendations, requestId` |
| `GET` | `200` | `https://apis.roblox.com/creator-home-api/v1/groups?surface=*` | `-` | `groups` |
| `GET` | `200` | `https://apis.roblox.com/creator-notifications/v1/creator-stream-notifications/users/:id/notifications?count=*&full-refresh=*&notificationChannel=*` | `-` | `creatorStreamNotifications, nextCursor` |
| `GET` | `200` | `https://apis.roblox.com/creator-settings/v2/settings/user/:id/setting/GENERIC_CREATOR_SETTING_TYPE_THEME` | `-` | `settingType, settingValue, userId` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-footer-link` | `-` | `showGermanyOnlyLink` |
| `GET` | `200` | `https://apis.roblox.com/guac-v2/v1/bundles/creator-hub-store` | `-` | `showCreatorStoreLink` |
| `GET` | `200` | `https://apis.roblox.com/marketplace-fiat-service/v1/purchaser/status` | `-` | `purchaserStatus` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.CreatorDocumentation.Search.UserId/values?parameters=*` | `-` | `searchVersion` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation.User/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.Navigation/values?parameters=*` | `-` | `UpdatedIA, creatorEventsVariant, disableProducts, enableAssistant, enableLuobu, enableNotificationsM2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorHub.TalentHub.UserId/values?parameters=*` | `-` | `enableTalentHubV2M2` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorMarketplace/values?parameters=*` | `-` | `asset_details_redesign, get_assets_from_edge` |
| `GET` | `200` | `https://apis.roblox.com/product-experimentation-platform/v1/projects/:id/layers/CreatorStoreDiscovery/values?parameters=*` | `-` | `enableCommunityTemplates` |
| `GET` | `200` | `https://apis.roblox.com/toolbox-service/v1/frontend-flags/values?flags=*` | `-` | `data` |
| `GET` | `200` | `https://apis.roblox.com/toolbox-service/v1/home/:id/configuration?locale=*` | `-` | `sections` |
| `POST` | `200` | `https://apis.roblox.com/toolbox-service/v2/assets:search` | `categoryPath, maxPageSize, pageNumber, searchCategoryType, searchView, swimlane` | `creatorStoreAssets, filteredKeyword, nextPageToken, queryFacets, totalResults` |
| `GET` | `200` | `https://apis.roblox.com/toolbox-service/v2/home/configuration?locale=*` | `-` | `children, defaultGrid, displayName, swimlanes` |
| `GET` | `200` | `https://create.roblox.com/store/models` | `-` | `-` |
| `GET` | `200` | `https://locale.roblox.com/v1/locales/user-localization-locus-supported-locales` | `-` | `generalExperience, showRobloxTranslations, signupAndLogin, ugc` |
| `POST` | `400` | `https://metrics.roblox.com/v1/csp/report?type=*` | `[].age,body,type,url,user_agent` | `errors` |
| `GET` | `200,429` | `https://thumbnails.roblox.com/v1/assets?assetIds=*&format=*&returnPolicy=*&size=*` | `-` | `data, errors` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/games/multiget/thumbnails?countPerUniverse=*&defaults=*&format=*&size=*&universeIds=*` | `-` | `data` |
| `GET` | `200` | `https://thumbnails.roblox.com/v1/users/avatar-headshot?format=*&size=*&userIds=*` | `-` | `data` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CommonUI.Controls.json` | `-` | `Action.Accept, Action.AcceptAll, Action.Agree, Action.Allow, Action.Apply, Action.Approve (+69)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.AssetTypes.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Controls.json` | `-` | `Action.Accept, Action.Acknowledge, Action.Add, Action.AddVideo, Action.Agree, Action.Apply (+38)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Error.json` | `-` | `Action.BackToProduct, Action.FailedToLoadPage, Action.ReturnToProduct1, Action.ReturnToProduct2, Description.AccessDenied, Description.AccessDeniedAgeOrRegion (+62)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Licenses.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Moderation.json` | `-` | `Action.GoToRoblox, Action.Logout, Action.ReactivateAccount, Action.RequestAppeal, Action.UserAgree, Description.AvoidSelectRemoval (+12)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDashboard.Navigation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.APIReference.json` | `-` | `Description.DefaultValue, Description.TypeArray, Description.TypeDictionary, Description.TypeObjects, Description.TypeVariant, Description.TypeVoid (+63)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Common.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Navigation.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorDocumentation.Search.json` | `-` | `Description.NoSearchResultsFound, Description.SearchScreenReaderHelpText, Description.SearchTooltip, Label.Article, Label.AskAssistant, Label.AskAssistantAbout (+17)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.AudioCategories.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Browse.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Common.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Error.json` | `-` | `Description.AccessDenied, Description.PageNotFound, Description.UnknownError, Error.AssetArchived, Error.AssetModerated, Error.AudioPreviewUnavailableOnBrowser (+19)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.ItemDetails.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Navigation.json` | `-` | `Action.AllAudio, Action.AllDecals, Action.AllFonts, Action.AllGameplay, Action.AllMeshParts, Action.AllModels (+17)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Reviews.json` | `-` | `Label.Assettype, Label.AuthenticatedUserReview, Label.ContainsInappropriateContent, Label.CreateReview, Label.CreatorReply, Label.Delete (+39)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/CreatorMarketplace.Saves.json` | `-` | `Action.Remove, Description.DeleteSaves, Error.MaxSavesReached, Heading.DeleteSave, Heading.DeleteSaves, Label.AddToSaves (+34)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.AppealsPortal.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.Moderation.json` | `-` | `Foreshadow.1Day, Foreshadow.3Day, Foreshadow.7Day, Foreshadow.Ban, Foreshadow.General, Foreshadow.Title (+17)` |
| `GET` | `200` | `https://translations-cdn.roblox.com/:id/latest/en_us/Feature.NotApproved.json` | `-` | `<dynamicMapKeyCount>, <sampleKeys>, <valueSchema>` |
| `GET` | `200` | `https://users.roblox.com/v1/users/:id` | `-` | `created, displayName, externalAppDisplayName, hasVerifiedBadge, id, isBanned (+1)` |
| `GET` | `200` | `https://users.roblox.com/v1/users/authenticated` | `-` | `displayName, id, name` |

