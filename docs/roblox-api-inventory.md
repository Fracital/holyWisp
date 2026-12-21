# Live Roblox Web API Inventory & holyWisp C-Module Mapping

Derived from the 10-route live CDP capture (`tools/roblox-cdp-capture/out/*/network.json`, `cookie-inventory.json`, `summary.json` — 2,568 total requests across 45 hosts, 76 unique API/document endpoints) cross-referenced with the authenticated parity audit (`docs/roblox-web-parity-audit.md`) and holyWisp C11 backend modules (`src/apps/`).

> **Capture auth state**: The live CDP browser (`127.0.0.1:9222`) has **no `.ROBLOSECURITY` cookie** (8 `.roblox.com` anonymous cookies only: `rbx-ip2`, `RBXEventTrackerV2`, `GuestData`, `RBXPaymentsFlowContext`, `_pxvid`, `RBXcb`, `_px3`, `pxcts`). Consequently, 5 auth-gated routes (`/home`, `/my/avatar`, `/users/friends`, `/transactions`, `/trades`) redirected to `/Login` or `/NewLogin`, while `/charts`, `/catalog`, `/communities` (`/search/communities`), `/inventory` (404), and `/users/1/profile` rendered directly. `capture.cjs` did not store HTTP methods or response bodies (strict read-only / zero-PII policy); `POST` methods below are inferred from CORS `Preflight` entries and Roblox REST conventions.

---

## 1. Observed Requests Grouped by the 10 Parity Domains

### Domain 1 — Shell Chrome, Navigation, Locale & Policy Chrome
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `apis.roblox.com` | `/guac-v2/v1/bundles/cookie-policy` | `GET` | `urlLocale` | `application/json` | `200` | All 10 routes |
| `apis.roblox.com` | `/guac-v2/v1/bundles/footer-ui` | `GET` | `urlLocale` | `application/json` | `200` | All 10 routes |
| `apis.roblox.com` | `/guac-v2/v1/bundles/app-policy` | `GET` | `urlLocale` | `application/json` | `200` | `/catalog`, `/home`, `/my/avatar`, `/trades`, `/transactions`, `/users/friends` |
| `apis.roblox.com` | `/guac-v2/v1/bundles/intl-auth-compliance` | `GET` | `urlLocale` | `application/json` | `200` | All 10 routes |
| `apis.roblox.com` | `/guac-v2/v1/bundles/content-rating-logo` | `GET` | `urlLocale` | `application/json` | `200` | `/Login`, `/NewLogin` (5 routes) |
| `apis.roblox.com` | `/guac-v2/v1/bundles/vng-buy-robux` | `GET` | `urlLocale` | `application/json` | `200` | `/catalog` |
| `locale.roblox.com` | `/v1/locales` | `GET` | `urlLocale` | `application/json` | `200` | `/home` (`/Login`) |
| `locale.roblox.com` | `/v1/locales/user-localization-locus-supported-locales` | `GET` | `urlLocale` | `application/json` | `200` | `/Login`, `/NewLogin` (5 routes) |
| `economy.roblox.com` | `/v1/users/null/currency` | `GET` | `urlLocale` | `application/json` | `401` (anon) | `/catalog` |

### Domain 2 — Home & Discover / Charts
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `www.roblox.com` | `/charts` | `GET` | `device`, `country` | `text/html` | `200` | `/charts` |
| `apis.roblox.com` | `/explore-api/v1/get-sorts` | `GET` | `cpuCores`, `maxMemory`, `maxResolution`, `sessionId`, `urlLocale` | `application/json` | `200` | `/charts` |
| `thumbnails.roblox.com` | `/v1/batch` | `POST` | `urlLocale` | `application/json` | `200` | `/charts`, `/catalog`, `/communities`, `/users/1/profile` |
| `metrics.roblox.com` | `/v1/thumbnails/metadata` | `GET` | — | `application/json` | `200` | All 10 routes |

### Domain 3 — Game / Experience Detail Page (`/games/<placeId>`)
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `games.roblox.com` | `/v1/games` | `GET` | `universeIds`, `urlLocale` | `application/json` | `200` | `/users/1/profile` |
| `games.roblox.com` | `/v1/games/votes` | `GET` | `universeIds`, `urlLocale` | `application/json` | `200` | `/users/1/profile` |
| `metrics.roblox.com` | `/v1/games/report-event` | `POST` | `name`, `urlLocale` | `application/json` | `200` | `/catalog`, `/users/1/profile` |

### Domain 4 — Accounts, Auth, Profile & Settings
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `www.roblox.com` | `/Login` | `GET` | — | `text/html` | `200` | `/home` (redirect target) |
| `www.roblox.com` | `/NewLogin` | `GET` | `ReturnUrl` | `text/html` | `200` | `/my/avatar`, `/users/friends`, `/transactions`, `/trades` |
| `www.roblox.com` | `/users/{id}/profile` | `GET` | — | `text/html` | `200` | `/users/1/profile` |
| `apis.roblox.com` | `/profile-platform-api/v1/profiles/get` | `POST` | `urlLocale` | `application/json` | `200` | `/users/1/profile` |
| `apis.roblox.com` | `/auth-token-service/v1/login/metadata` | `GET` | `urlLocale` | `application/json` | `200` | `/Login`, `/NewLogin` (5 routes) |
| `apis.roblox.com` | `/otp-service/v1/metadata` | `GET` | `Origin`, `urlLocale` | `application/json` | `200` | `/Login`, `/NewLogin` (5 routes) |
| `auth.roblox.com` | `/v1/passkey/StartAuthentication` | `POST` | `urlLocale` | `application/json` | `200` | `/Login`, `/NewLogin` (5 routes) |
| `apis.roblox.com` | `/account-security-service/v1/metrics/record` | `POST` | — | `application/json` | `200` | All 10 routes |

### Domain 5 — Friends, Presence, Chat & Messages
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `apis.roblox.com` | `/guac-v2/v1/bundles/web-trusted-friends` | `GET` | `urlLocale` | `application/json` | `200` | `/users/1/profile` |
| *(All other Domain 5 endpoints require auth; see Section 3)* | — | — | — | — | — | Redirected to `/NewLogin` |

### Domain 6 — Avatar Editor (`/my/avatar`)
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| *(Auth-gated — `/my/avatar` redirected to `/NewLogin`; see Section 3)* | — | — | — | — | — | — |

### Domain 7 — Marketplace / Catalog, Inventory & Trading
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `www.roblox.com` | `/catalog` | `GET` | `taxonomy`, `salesTypeFilter` | `text/html` | `200` | `/catalog` |
| `www.roblox.com` | `/inventory` | `GET` | — | `text/html` | `404` | `/inventory` (invalid path; real path is `/users/inventory`) |
| `catalog.roblox.com` | `/v1/catalog/metadata` | `GET` | `urlLocale` | `application/json` | `200` | `/catalog` |
| `catalog.roblox.com` | `/v1/search/navigation-menu-items` | `GET` | `urlLocale` | `application/json` | `200` | `/catalog` |
| `catalog.roblox.com` | `/v1/topic/get-topics` | `GET` | `urlLocale` | `application/json` | `200` | `/catalog` |
| `catalog.roblox.com` | `/v2/search/items/details` | `GET` | `categoryFilter`, `limit`, `salesTypeFilter`, `taxonomy`, `urlLocale` | `application/json` | `200` | `/catalog` |
| `catalog.roblox.com` | `/v1/catalog/items/details` | `POST` | `urlLocale` | `application/json` | `200`, `429` | `/users/1/profile` |

### Domain 8 — Groups / Communities (`/communities`)
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `www.roblox.com` | `/search/communities` | `GET` | — | `text/html` | `200` | `/communities` (anon redirect target) |
| `groups.roblox.com` | `/v1/groups/metadata` | `GET` | `urlLocale` | `application/json` | `200` | `/communities` |
| `groups.roblox.com` | `/v1/groups/search/metadata` | `GET` | `urlLocale` | `application/json` | `200` | `/communities` |
| `groups.roblox.com` | `/v1/groups/search` | `GET` | `keyword`, `urlLocale` | `application/json` | `200` | `/communities` |
| `groups.roblox.com` | `/v1/users/null/groups/roles` | `GET` | `urlLocale` | `application/json` | `400` (anon) | `/communities` |

### Domain 9 — Create / Creator Hub (`/create`)
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| *(Not in the 10-route CDP list; lives on `create.roblox.com`; see Section 3)* | — | — | — | — | — | — |

### Domain 10 — STomp API Surface, Runtime, Experimentation, Anti-Bot & Telemetry
| Host | Path | Method | Query Param Names | MIME | Status | Routes Observed |
|---|---|---|---|---|---|---|
| `apis.roblox.com` | `/product-experimentation-platform/v1/projects/{id}/values` | `POST` | `urlLocale` | `application/json` | `200` | All 10 routes |
| `apis.roblox.com` | `/product-experimentation-platform/v1/projects/{id}/layers/Website.Login.CrossDeviceLogin.DisplayCode/values` | `GET` | `parameters`, `urlLocale` | `application/json` | `200` | `/Login`, `/NewLogin` (5 routes) |
| `apis.roblox.com` | `/rotating-client-service/v1/defer/raven` | `GET` | `pathname` | `text/javascript` | `200` | All 10 routes |
| `apis.roblox.com` | `/rotating-client-service/v1/register` | `POST` | — | `application/json` | `200`, `403` | All 10 routes (`403` on `/home`) |
| `apis.roblox.com` | `/experience-signals-ingest/public/v1/events/single` | `POST` | — | `application/proto` | `200` | All 10 routes |
| `apis.roblox.com` | `/beacon-api/v1/measurements` | `POST` | `urlLocale` | `application/json` | `200` | `/catalog`, `/charts`, `/users/1/profile` |
| `lms.roblox.com` | `/recipe` | `GET` | `iteration` | `application/json` | `200` | `/catalog`, `/users/1/profile` |
| `lms.roblox.com` | `/report` | `POST` | `urlLocale` | `application/json` | `400` | `/users/1/profile` |
| `ecsv2.roblox.com` | `/www/e.png` | `GET` | `ctx`, `evt`, `gid`, `lt`, `url`, `page`, `btn`, `sortPos`, `universeIds`, `rootPlaceIds`, `appliedFilters`, `profileId`, ... | `image/png` | `200` | All 10 routes (blackhole locally) |
| `{atl4,bom2,cdg2,gru1,iad5,lax4,lga4,lhr4,mia2,nrt2,sea1,syd1}-*.roblox.com`, `pulsar.roblox.com` | `/_/_/1px.gif` | `GET` | — | `image/gif` | `200` | `/catalog`, `/users/1/profile` (latency probes — blackhole) |
| `lms-aws-{af-south-1,us-east-2}.roblox.com` | `/1x1.png` | `GET` | — | `image/png` | `200` | `/users/1/profile` (latency probes — blackhole) |
| `contentdelivery.roblox.com`, `sc0ak.rbxcdn.com`, `sc0aws.rbxcdn.com`, `roblox-poc.global.ssl.fastly.net` | `/test-50kb(.png)` | `GET` | — | `image/png` | `200` | `/catalog` (CDN throughput probes — blackhole) |
| `collector-pxbf8propw.px-cloud.net`, `ift.px-cloud.net`, `client.px-cloud.net` | `/api/v2/collector`, `/ns` | `POST`/`GET` | `c` | `application/json` / `text/html` | `200` | All 10 routes (PerimeterX bot-defense — blackhole) |
| `o293668.ingest.us.sentry.io` | `/api/{id}/envelope/` | `POST` | `sentry_key`, `sentry_version` | `application/json` | `200` | All 10 routes (Sentry — blackhole) |
| `js.rbxcdn.com`, `css.rbxcdn.com`, `static.rbxcdn.com`, `tr.rbxcdn.com`, `images.rbxcdn.com`, `cdn.foundation.roblox.com`, `assetdelivery.roblox.com` | Static JS/CSS/Image/Font CDN | `GET` | — | `text/javascript`, `text/css`, `image/*`, `font/woff2` | `200` | All 10 routes (1,973 static reqs) |

---

## 2. JSON Response Key Structure Per Endpoint (KEYS ONLY — Zero PII)

Because `capture.cjs` strictly omits response bodies, the schemas below reflect Roblox's public v1/v2 REST response contracts paired with holyWisp's native JSON shapes (no personal values anywhere):

| Endpoint | JSON Key Structure (Keys Only) |
|---|---|
| `apis.roblox.com/explore-api/v1/get-sorts` | `{ sorts: [{ sortDisplayName, gameSetTypeId, gameSetTargetId, sortId, topicLayoutData, games: [{ universeId, rootPlaceId, name, playerCount, totalUpVotes, totalDownVotes, ageRecommendationDisplayName, minimumAge, isSponsored, nativeAdData }] }], nextSortsPageToken, filters: [{ filterId, filterDisplayName, filterOptions: [{ optionId, optionDisplayName }] }] }` |
| `thumbnails.roblox.com/v1/batch` | `{ data: [{ requestId, errorCode, errorMessage, targetId, state, imageUrl, version }] }` |
| `games.roblox.com/v1/games` | `{ data: [{ id, rootPlaceId, name, description, sourceName, sourceDescription, creator: { id, name, type, isRNVAccount, hasVerifiedBadge }, price, allowedGearGenres, allowedGearCategories, isGenreEnforced, copyingAllowed, playing, visits, maxPlayers, created, updated, studioAccessToApisAllowed, createVipServersAllowed, universeAvatarType, genre, genre_l1, genre_l2, isAllGenre, isFavoritedByUser, favoritedCount }] }` |
| `games.roblox.com/v1/games/votes` | `{ data: [{ id, upVotes, downVotes }] }` |
| `apis.roblox.com/profile-platform-api/v1/profiles/get` | `{ profileId, profileType, components: { UserProfileHeader: { names: { combinedName, username, displayName, alias }, counts: { friendsCount, followersCount, followingsCount }, isVerified, isPremium, userPresenceType }, About: { description, joinDate, placeVisits }, CurrentlyWearing: { assets: [{ assetId }] }, Collections, Groups, Experiences, Badges } }` |
| `catalog.roblox.com/v2/search/items/details` | `{ keyword, previousPageCursor, nextPageCursor, data: [{ id, itemType, bundleType, name, description, productId, genres, itemStatus, itemRestrictions, creatorHasVerifiedBadge, creatorType, creatorTargetId, creatorName, price, lowestPrice, lowestResalePrice, unitsAvailableForConsumption, purchaseCount, favoriteCount, offSaleDeadline, collectibleItemId, totalQuantity, saleLocationType, hasResellers, priceStatus }] }` |
| `catalog.roblox.com/v1/catalog/items/details` | `{ data: [{ id, itemType, assetType, name, description, productId, itemStatus, itemRestrictions, creatorHasVerifiedBadge, creatorType, creatorTargetId, creatorName, price, favoriteCount, offSaleDeadline, collectibleItemId, lowestPrice, lowestResalePrice, totalQuantity, unitsAvailableForConsumption }] }` |
| `catalog.roblox.com/v1/catalog/metadata` | `{ robuxIconUrl, isCatalogSearchEnabled, isAvatarShopEnabled, ... }` |
| `catalog.roblox.com/v1/search/navigation-menu-items` | `{ categories: [{ name, taxonomy, categoryId, subcategories: [{ name, taxonomy, subcategoryId }] }] }` |
| `catalog.roblox.com/v1/topic/get-topics` | `{ topics: [{ displayName, originalTopicName, taxonomy }] }` |
| `groups.roblox.com/v1/groups/search` | `{ keyword, previousPageCursor, nextPageCursor, data: [{ id, name, description, memberCount, previousName, publicEntryAllowed, created, updated, hasVerifiedBadge }] }` |
| `groups.roblox.com/v1/groups/metadata` | `{ groupLimit, currentGroupCount, groupStatusMaxLength, groupPostMaxLength, isFunCaptchaEnabled, isGroupWallNotificationsEnabled, areGroupFundsVisible, areGroupGamesVisible, isGroupNameChangeEnabled }` |
| `groups.roblox.com/v1/groups/search/metadata` | `{ SuggestedGroupKeywords, ShowFriendsGroupsSort }` |
| `economy.roblox.com/v1/users/{id}/currency` | `{ robux }` (401 error: `{ errors: [{ code, message }] }`) |
| `apis.roblox.com/guac-v2/v1/bundles/{bundle}` | Policy boolean/enum map per bundle (`{ isSubjectToChinaPolicies, areAdsAllowed, isPaidItemTradingAllowed, ... }`) |
| `locale.roblox.com/v1/locales` | `{ data: [{ id, locale, name, nativeName, language: { id, name, nativeName, languageCode } }] }` |
| `apis.roblox.com/auth-token-service/v1/login/metadata` | `{ isCrossDeviceLoginEnabled, codeLength, ... }` |
| `apis.roblox.com/otp-service/v1/metadata` | `{ isOtpEnabled, otpLength, resendCooldownSeconds, ... }` |
| `auth.roblox.com/v1/passkey/StartAuthentication` | `{ authenticationOptions, sessionId }` |
| `metrics.roblox.com/v1/thumbnails/metadata` | `{ isWebappUseCacheEnabled, webappCacheExpirationTimespan, requestMinCooldown, requestMaxCooldown, requestMaxRetryAttempts, requestBatchSize, concurrentThumbnailRequestCount }` |
| `apis.roblox.com/product-experimentation-platform/v1/projects/{id}/values` | `{ layers: { <layerName>: { <flagKey> } } }` |
| `lms.roblox.com/recipe` | `{ targets: [{ url, region, weight }], iteration }` |

---

## 3. Still Unknown (Gaps, 4xx Responses & Next Capture Actions)

### 3.1 Routes Blocked or Redirected in Unauthenticated CDP Capture
- **`/home` -> `/Login`**, **`/my/avatar` -> `/NewLogin`**, **`/users/friends` -> `/NewLogin`**, **`/transactions` -> `/NewLogin`**, **`/trades` -> `/NewLogin`**: No `.ROBLOSECURITY` cookie present in the CDP profile, so zero authenticated XHRs fired on these 5 routes.
- **`/inventory` -> HTTP `404`**: Live Roblox returns `404 | Page Not found`. The canonical authenticated route is `/users/inventory#!/accessories`.
- **`/communities` -> `/search/communities`**: Anonymous session redirects to community search instead of loading the user's joined communities, wall, shout, roles, or store.
- **`/games/<placeId>` & `/create`**: Not included in the 10-route CDP capture list (though `/games/2753915549/Blox-Fruits` DOM was captured in `browser_sandbox/outputs/step_34.json`).

### 3.2 Endpoints That Returned 4xx in Live CDP Capture
- **`403`**: `apis.roblox.com/rotating-client-service/v1/register` (anti-bot client registration rejected on `/home`).
- **`401`**: `economy.roblox.com/v1/users/null/currency` (expected when unauthenticated; userId resolved to literal `"null"`).
- **`400`**: `groups.roblox.com/v1/users/null/groups/roles` (literal `"null"` userId when unauthenticated) and `lms.roblox.com/report` (rejected empty/aborted latency report).
- **`429`**: `catalog.roblox.com/v1/catalog/items/details` (hit anonymous rate limit during `/users/1/profile` batch wearing lookup).

### 3.3 Endpoints Referenced in JS / `play.roblox.com.zip` / Parity Audit But Not Fired in Passive Logged-Out Load
- **Home**: `apis.roblox.com/discovery-api/omni-recommendation`
- **Experience Detail & Servers**: `games.roblox.com/v2/games/{placeId}/servers/Public`, `games.roblox.com/v1/games/{placeId}/private-servers`, `games.roblox.com/v1/games/recommendations/game/{universeId}`, `apis.roblox.com/virtual-events/v1/*`, `badges.roblox.com/v1/universes/{id}/badges`, `games.roblox.com/v1/games/{universeId}/game-passes`
- **Social / Friends / Presence / Chat / Messages / Notifications**: `friends.roblox.com/v1/*`, `presence.roblox.com/v1/presence/users`, `apis.roblox.com/platform-chat-api/v1/*`, `privatemessages.roblox.com/v1/*`, `notifications.roblox.com/v2/stream-notifications/*`, `apis.roblox.com/user-profile-api/v1/user/profiles/get-profiles`
- **Avatar**: `avatar.roblox.com/v1/avatar-rules`, `avatar.roblox.com/v4/avatar`, `avatar.roblox.com/v1/users/{id}/outfits`
- **Economy / Transactions / Trades / Inventory**: `apis.roblox.com/transaction-records/v1/users/{id}/transaction-types`, `economy.roblox.com/v2/metadata`, `trades.roblox.com/v1/trades/{status}`, `inventory.roblox.com/v2/users/{id}/inventory/{assetTypeId}`
- **Groups (Authenticated)**: `groups.roblox.com/v1/groups/{id}`, `.../wall/posts`, `.../status`, `.../roles`, `.../users`
- **Creator / Runtime**: `develop.roblox.com/v1/*`, `publish.roblox.com/v1/*`, `voice.roblox.com/v1/*`, `fts.roblox.com/*`, `gameinternationalization.roblox.com/v1/*`, `accountsettings.roblox.com/v1/*`

### 3.4 Lazy-Loaded Panels & What to Click Next (Authenticated Read-Only Pass)
1. Sign into a test account in the CDP browser (or re-run `capture.cjs` against the authenticated profile) and add `/users/inventory#!/accessories`, `/games/2753915549/Blox-Fruits`, and `/my/account` to the route list.
2. Extend `capture.cjs` to record `request.method` and **JSON response key trees ONLY** (strip all leaf values -> type names) so every authenticated response schema is verified mechanically with zero PII.
3. Read-only interactive triggers to capture lazy panels:
   - Click **Servers** and **Store** tabs on `/games/<placeId>` -> captures `servers/Public`, `private-servers`, `game-passes`.
   - Click **Chat** bar at bottom-right -> captures `platform-chat-api/v1/get-user-conversations` + message list keys.
   - Click **Notifications bell** & **Settings gear** in top nav -> captures `stream-notifications` + `accountsettings`.
   - Switch **Transaction Type** dropdown on `/transactions` -> captures `transaction-records` pagination keys.
   - Switch **Friends / Requests / Following / Followers** tabs on `/users/friends` -> captures all `friends.roblox.com/v1/*` shapes.
   - Click **Wall / Store / Affiliates** tabs on `/communities/<id>` -> captures group sub-resource endpoints.

---

## 4. Endpoint -> holyWisp C Module -> Wave Ticket Mapping Table

| Live Roblox Endpoint | Domain | Target holyWisp C Module | Native holyWisp Endpoint / Behavior | Wave & Ticket |
|---|---|---|---|---|
| `www.roblox.com/{home,charts,catalog,games/*,my/*,users/*,communities,transactions,trades}` | 1, 2, 3, 4, 7, 8 | `roblox_web` + `roblox_portal` | Serve Astro SPA shell (`index.html`) + COOP/COEP headers; alias `/inventory` -> `/users/inventory` | Wave-1 (`W1-WEB-1`, `W1-WEB-2`) |
| `apis.roblox.com/guac-v2/v1/bundles/*` | 1, 5, 10 | `roblox_web` | Local static JSON policy bundles (zero upstream dependency) | Wave-2 (`W2-WEB-2`) |
| `locale.roblox.com/v1/locales*` | 1 | `roblox_web` | Local `en_us` locale metadata JSON | Wave-2 (`W2-WEB-2`) |
| `apis.roblox.com/explore-api/v1/get-sorts` | 2 | `roblox_catalog` | `GET /roblox/catalog/entries?sort=curated\|popular\|top_rated\|updated` + sort metadata | Wave-1 (`W1-CAT-1`) / Wave-2 (`W2-CAT-1`) |
| `apis.roblox.com/discovery-api/omni-recommendation` | 2 | `roblox_catalog` + `roblox_portal` | `GET /roblox/catalog/home` (Continue + Recommended + Friends Playing + `krunk.io` card) | Wave-2 (`W2-CAT-1`) |
| `krunk.io` playable card on Home/Charts | 2, 10 | `roblox_krunk` | `/krunk/` runtime proxy & launch route | Wave-1/2 (`roblox_krunk`) |
| `thumbnails.roblox.com/v1/batch` | 2, 3, 7, 10 | `roblox_web` + `roblox_catalog` | Local thumbnail batch resolver + STomp `thumbnails` cache | Wave-2 (`W2-WEB-2`) |
| `games.roblox.com/v1/games`, `/v1/games/votes` | 3 | `roblox_catalog` | `GET /roblox/catalog/entries/<id>`, `PUT /roblox/catalog/entries/<id>/vote` | Wave-1 (`W1-CAT-1`) |
| `games.roblox.com/v2/games/{placeId}/servers/Public` | 3 | `rcc_rooms` | `GET /rcc/rooms?place=<id>&sortOrder=&excludeFullGames=` | Wave-1 (`W1-RCC-1`) |
| `games.roblox.com/v1/games/{placeId}/private-servers` | 3 | `rcc_rooms` | `GET/POST /rcc/rooms` (`isPrivate`, `accessCode`) | Wave-1 (`W1-RCC-1`) |
| `games.roblox.com/v1/games/recommendations/game/{id}`, `virtual-events/v1/*`, `badges.roblox.com/v1/*` | 3, 4 | `roblox_catalog` | `GET /roblox/catalog/entries/<id>/{recommendations,events,badges}` | Wave-2 (`W2-CAT-1`) |
| `apis.roblox.com/profile-platform-api/v1/profiles/get`, `user-profile-api/v1/*`, `users.roblox.com/v1/users/{id}` | 4 | `roblox_accounts` | `GET /roblox/account/users/<id>`, batch `POST /roblox/account/users/batch` | Wave-1 (`W1-ACCT-1`) / Wave-2 (`W2-ACCT-2`) |
| `auth.roblox.com/v1/passkey/*`, `auth-token-service/v1/*`, `otp-service/v1/*` | 4 | `roblox_accounts` | `POST /roblox/account/{signup,session,password}`, `GET/DELETE /roblox/account/sessions` | Wave-1 (`W1-ACCT-1`) |
| `friends.roblox.com/v1/*`, `presence.roblox.com/v1/*` | 5 | `roblox_accounts` | `/roblox/social/friends/*`, `/roblox/social/follow/<id>`, `/roblox/social/presence/{heartbeat,users}` | Wave-1 (`W1-ACCT-2`) |
| `apis.roblox.com/platform-chat-api/v1/*`, `privatemessages.roblox.com/v1/*`, `notifications.roblox.com/v2/*` | 1, 5 | `roblox_accounts` + `roblox_web` | `/roblox/social/{chat,messages,notifications}/*` | Wave-1 (`W1-ACCT-2` counts) / Wave-2 (`W2-ACCT-2`) |
| `avatar.roblox.com/v1/avatar-rules`, `/v4/avatar` | 6 | `roblox_accounts` | `GET /roblox/avatar/rules`, `GET/PUT/PATCH /roblox/avatar/me` | Wave-2 (`W2-ACCT-1`) |
| `catalog.roblox.com/v2/search/items/details`, `/v1/catalog/items/details`, `/v1/catalog/metadata`, `/v1/search/navigation-menu-items`, `/v1/topic/get-topics` | 7 | `roblox_market` | `GET /roblox/market/{listings,categories,subcategories,topics,metadata}`, `POST /roblox/market/items/details` | Wave-1 (`W1-MKT-1`) / Wave-2 (`W2-MKT-1`) |
| `economy.roblox.com/v1/users/{id}/currency`, `/v2/metadata`, `apis.roblox.com/transaction-records/v1/*` | 1, 7 | `roblox_market` | `GET /roblox/market/{balances/me,transactions,metadata}` | Wave-1 (`W1-MKT-1`, `W1-WEB-2`) / Wave-2 (`W2-MKT-1`) |
| `trades.roblox.com/v1/trades/*`, `inventory.roblox.com/v2/*` | 7 | `roblox_market` | `GET/POST /roblox/market/trade-offers/*`, `GET /roblox/market/ownership/me` | Wave-1 (`W1-MKT-1`, `W1-WEB-3`) |
| `groups.roblox.com/v1/groups/{metadata,search,*}`, `/v1/users/{id}/groups/roles` | 8 | `roblox_accounts` + `roblox_portal` | `/roblox/groups{,/<id>,/<id>/join,/<id>/leave,/<id>/wall,/<id>/shout,/<id>/roles,/<id>/members}` | Wave-2 (`W2-ACCT-3`) |
| `develop.roblox.com/v1/*`, `publish.roblox.com/v1/*` | 9 | `rcc_rooms` + `roblox_catalog` | `GET/POST /rcc/places` (`.rbxl` upload) + `POST/PATCH /roblox/catalog/entries` | Wave-1 (`W1-RCC-1`, `W1-CAT-1`) / Wave-2 (`W2-WEB-1`) |
| `ecsv2.roblox.com`, `metrics.roblox.com`, `beacon-api`, `experience-signals-ingest`, `lms.roblox.com`, `*.px-cloud.net`, `sentry.io`, `rotating-client-service`, `product-experimentation-platform`, `1px.gif`/`test-50kb` probes | 10 | `roblox_web` | Local `200 {}` (or `204` / 1px transparent) telemetry/anti-bot blackhole — never dialed upstream | Wave-1 (`W1-WEB-1`) |
