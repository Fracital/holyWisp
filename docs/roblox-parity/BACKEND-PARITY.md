# Roblox Backend API Parity (`https://roblox.in.net`)

Implemented in `src/apps/roblox_api_compat.c` (per `#579` stop-ship notice: extended the live `roblox_api_compat` module in place instead of creating a shadow `roblox_api.c`, preserving route registration order and `hw_roblox_sid` session lookup).

Golden contract unit tests live in `tests/test_roblox_api.c` (wired in `CMakeLists.txt` alongside `tests/test_roblox_api_compat.c`).

## Response Headers & Error Envelopes

All responses from `roblox_api_compat` now emit:
- `X-Roblox-Edge: hw01`
- `Roblox-Machine-Id: 00000000-0000-4000-8000-000000000001`
- `X-Frame-Options: DENY`
- `X-Content-Type-Options: nosniff`
- `Content-Type: application/json; charset=utf-8`

Standardized Roblox error envelopes match the 3 shapes captured in `docs/roblox-parity/api-contracts.json`:
- `401`: `{"errors":[{"code":0,"message":"Authorization has been denied for this request.","subcode":0}]}`
- `400`: `{"errors":[{"code":3,"message":"The user is invalid.","userFacingMessage":"Something went wrong"}]}`
- `404`: `{"errors":[{"code":0,"message":"NotFound"}]}`

## Implemented & Upgraded Endpoint Table (59/59 Live Contract Diff PASS)

| Method | Path | Status | Captured Upstream Host | Notes |
| --- | --- | --- | --- | --- |
| `GET` | `/v1/games` | `200` | `games.roblox.com` | Added `canonicalUrlPath`, `isCommunityLicensed`, `isContentRestricted`, `isOfficiallyLicensed`, `untranslated_genre_l1`, `sourceName: null`, `sourceDescription: null` |
| `GET` | `/v1/games/multiget-playability-status` | `200` | `games.roblox.com` | Array of 7-key playability objects |
| `GET` | `/v1/games/recommendations/game/:id` | `200` | `games.roblox.com` | `{games, nextPaginationKey}` |
| `GET` | `/v2/games/:id/media` | `200` | `games.roblox.com` | `{data: [{altText, approved, assetType, assetTypeId, imageId, videoHash, videoTitle}]}` |
| `POST` | `/v1/batch` | `200` | `thumbnails.roblox.com` | Alias for `/v1/thumbnails/batch` |
| `GET` | `/v1/games/multiget/thumbnails` | `200` | `thumbnails.roblox.com` | `{data: [{error, thumbnails, universeId}]}` |
| `GET` | `/v1/places/gameicons` | `200` | `thumbnails.roblox.com` | `{data: [{imageUrl, state, targetId, version}]}` |
| `GET` | `/v1/universes/:id/badges` | `200` | `badges.roblox.com` | Integer `winRatePercentage`, `previousPageCursor`/`nextPageCursor` |
| `GET` | `/v1/catalog/metadata` | `200` | `catalog.roblox.com` | Full 22-key metadata object |
| `GET` | `/v1/search/navigation-menu-items` | `200` | `catalog.roblox.com` | Full 21-key nav/category/sort menu |
| `POST` | `/v1/topic/get-topics` | `200` | `catalog.roblox.com` | `{error, queries, topics}` |
| `GET` | `/v2/search/items/details` | `200` | `catalog.roblox.com` | 27-key item objects + pagination cursors |
| `GET` | `/v2/assets/:id/details` | `200` | `economy.roblox.com` | 29-key PascalCase asset details + `Creator` |
| `GET` | `/v1/assets/:id/resellers` | `401` | `economy.roblox.com` | Roblox 401 error envelope (`subcode: 0`) |
| `GET` | `/v1/users/null/currency` | `401` | `economy.roblox.com` | Roblox 401 error envelope (`subcode: 0`) |
| `GET` | `/v1/groups/metadata` | `200` | `groups.roblox.com` | Full 8-key group metadata |
| `GET` | `/v1/groups/search` | `200` | `groups.roblox.com` | Added `totalResults` and string `previousName` |
| `GET` | `/v1/groups/search/metadata` | `200` | `groups.roblox.com` | `{ShowFriendsGroupsSort, SuggestedGroupKeywords}` |
| `GET` | `/v1/users/:id/groups/roles` | `200` | `groups.roblox.com` | Added v1 alias alongside v2 |
| `GET` | `/v1/users/null/groups/roles` | `400` | `groups.roblox.com` | Roblox 400 error envelope (`userFacingMessage`) |
| `GET` | `/v1/locales` | `200` | `locale.roblox.com` | `{data: [{locale, isEnabledFor*}]}` |
| `GET` | `/v1/locales/user-localization-locus-supported-locales` | `200` | `locale.roblox.com` | `{generalExperience, showRobloxTranslations, signupAndLogin, ugc}` |
| `GET` | `/v2/client-version/WindowsPlayer` | `200` | `clientsettingscdn.roblox.com` | `{bootstrapperVersion, clientVersionUpload, version}` |
| `GET` | `/v2/settings/application/PCDesktopClient` | `200` | `clientsettingscdn.roblox.com` | `{applicationSettings}` |
| `GET` | `/v2/client-settings.json`, `/v2/client-version.json` | `404` | `clientsettingscdn.roblox.com` | Roblox 404 `{errors: [{code: 0, message: "NotFound"}]}` |
| `POST` | `/v1/games/report-event` | `200` | `metrics.roblox.com` | `{}` |
| `GET` | `/v1/thumbnails/metadata` | `200` | `metrics.roblox.com` | `{logRatio}` |
| `POST` | `/v1/traces` | `200` | `tracing.roblox.com` | `{partialSuccess: {}}` |
| `GET` | `/v1/settings/universe/:id` | `401` | `voice.roblox.com` | Roblox 401 error envelope |
| `GET` | `/v1/account/pin`, `/v2/passwords/current-status` | `401` | `auth.roblox.com` | Roblox 401 error envelope |
| `POST` | `/v1/passkey/StartAuthentication` | `200` | `auth.roblox.com` | `{authenticationOptions, sessionId}` |
| `GET` | `/explore-api/v1/get-sort-ids` | `200` | `apis.roblox.com` | 14-genre `genreToSortId` map |
| `GET` | `/explore-api/v1/get-sorts` | `200` | `apis.roblox.com` | Live `roblox_trending`-backed sorts carousel |
| `GET` | `/search-api/omni-search` | `200` | `apis.roblox.com` | Live `roblox_trending`-backed omni-search |
| `POST` | `/experience-guidelines-api/experience-guidelines/get-age-recommendation` | `200` | `apis.roblox.com` | Full nested `ageRecommendationDetails` |
| `GET` | `/virtual-events/v1/universes/:id/virtual-events` | `200` | `apis.roblox.com` | `{data, nextPageCursor, previousPageCursor}` |
| `GET` | `/guac-v2/v1/bundles/:name` (all 10 bundles) | `200` | `apis.roblox.com` | `app-policy`, `content-rating-logo`, `cookie-policy`, `creator-hub-footer-link`, `creator-hub-store`, `footer-ui`, `intl-auth-compliance`, `vng-buy-robux`, `web-plus-identity-badge`, `web-rename-friends` |
| `GET` | `/auth-token-service/v1/login/metadata` | `200` | `apis.roblox.com` | 4-key PascalCase metadata |
| `GET` | `/otp-service/v1/metadata` | `200` | `apis.roblox.com` | `{IsOtpEnabled, OtpCodeLength}` |
| `GET` | `/asset-text-filter-settings/public/universe/:id` | `200` | `apis.roblox.com` | `{Profanity}` |
| `GET` | `/universal-app-configuration/v1/behaviors/account-settings-ui/content` | `200` | `apis.roblox.com` | Account settings UI behavior flags |
| `GET/POST` | `/product-experimentation-platform/v1/projects/:id/{layers/:layer/values,values}` | `200` | `apis.roblox.com` | All 5 captured layers + project values |
| `GET` | `/oauth/.well-known/openid-configuration` | `200` | `apis.roblox.com` | 17-key OIDC discovery doc (same-origin `roblox.in.net`) |
| `GET` | `/barista-feature-flags/v1/*` | `401` | `apis.roblox.com` | Roblox 401 error envelope |
| `POST/GET` | `/account-security-service/v1/metrics/record`, `/beacon-api/v1/measurements`, `/experience-signals-ingest/public/v1/events/{optimized,single}`, `/music-discovery/v1/experience-songs`, `/rotating-client-service/v1/{defer/raven,register}`, `/recipe` | `200` | `apis.roblox.com` / `lms.roblox.com` | Exact captured shapes |

## Build, Test & Live Verification

- `clang-format --dry-run --Werror src/apps/roblox_api_compat.c tests/test_roblox_api.c`: clean.
- `cmake --build build/release -j --target holywisp-bin test_roblox_api test_roblox_api_compat`: **0 warnings** under `-Werror`.
- `ctest --test-dir build/release -R 'roblox|rcc' --output-on-failure`: **13/13 PASS** (`0.20s`), including new `test_roblox_api` and existing `test_roblox_api_compat`.
- Deployed safely to `edge:/opt/abulxt-wisp/holywisp` with `.prev` backup, `holywisp.new --check-config --config /etc/abulxt/holywisp.conf` (`configuration ok`), and `abulxt-edge-wisp.service` restarted (`active`).
- Live recursive JSON schema + header diff against `docs/roblox-parity/api-contracts.json` on `https://roblox.in.net`: **59/59 PASS, 0 FAIL**.
