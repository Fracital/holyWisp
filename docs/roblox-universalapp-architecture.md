# Roblox UniversalApp & WebClient WASM Architectural Teardown

Read-only architectural teardown of Roblox's real WebClient WASM (`v0.745.0.7451145`, `version-75f1039cb4964863`) and UniversalApp / `InExperience` Luau bundles, mapped to holyWisp's C11 (`src/apps/roblox_web.c`, `src/apps/roblox_api_compat.c`, `src/apps/roblox_portal.c`) and Astro/TypeScript (`tools/roblox-astro/src/`) stack.

**Inspected artifacts (read-only):**
- `/home/dev/src/roblox/WasmLoader.js` (9.8 KB)
- `/home/dev/src/roblox/fresh dump/cdn/WasmPlayer.js` (34 KB)
- `/home/dev/src/roblox/fresh dump/cdn/WebClient.js` (133 KB, Emscripten glue + WebTransport/WebView/Linking shims)
- `/home/dev/src/roblox/fresh dump/cdn/WebClient.wasm` (96 MB)
- `/home/dev/src/roblox/fresh dump/cdn/WebClient.metadata.json` (217 KB, 2,862 VFS asset entries)
- `/home/dev/src/roblox/fresh dump/cdn/ClientSettings.json` (1.3 MB, 22,893 `applicationSettings` FFlags)
- `/home/dev/src/roblox/fresh dump/cdn/ExtraContent/` (LuaPackages icons/spritesheets, CoreScripts descriptors, models, places, textures, translations)
- `/home/dev/src/roblox/UniversalAppPatchConfig_fcache.json`
- `/home/dev/src/roblox/InExperience_fcache.rbxm` (14.3 MB Zstd-compressed binary RBXM: 4 classes, 36,964 instances, 34,225 compiled Luau `ModuleScript`s)

---

## 1. UniversalApp & WebClient WASM Boot Sequence

```mermaid
flowchart TD
    A["Host HTML + window.robloxWasmHostConfig"] --> B["WasmLoader.js"]
    B -->|"1. GET clientsettings /v2/user-channel?binaryType=WebClientApp"| C["Channel & Engine Base Resolution"]
    C -->|"2. GET clientsettings /v2/client-version/WebClientApp[/channel/:ch]"| D["engineBase = setup.rbxcdn.com/webclient/<upload>-RobloxWebClient"]
    D -->|"sets window.__wasmLoaderContext"| E["Inject <script src=engineBase/WasmPlayer.js>"]
    E --> F["Tab Mutex (navigator.locks 'roblox-webclient-active' / localStorage fallback)"]
    F --> G["Parallel Fetch + Streaming Compile"]
    G --> G1["WebAssembly.compileStreaming(WebClient.wasm)"]
    G --> G2["Inject WebClient.js (createWebClient)"]
    G --> G3["GET clientsettingscdn /v2/settings/application/WebClientApp"]
    G --> G4["GET WebClient.metadata.json (2,862 VFS paths)"]
    G --> G5["GET locale /v1/locales/user-localization-locus-supported-locales"]
    G --> G6["Auth check: users.roblox.com/v1/users/authenticated"]
    G1 & G2 & G3 & G4 & G5 & G6 --> H["createWebClient(Module) w/ Shared WebAssembly.Memory"]
    H --> I["onRuntimeInitialized: VFS mount + appStorage.json + flags + IXP + placeId"]
    I --> J["WebClient.wasm main() -> CorePackages / ExtraContent VFS + OTA Patch"]
    J --> K["UniversalApp Patch Config (UniversalApp.rbxm / InExperience.rbxm)"]
    K --> L{"placeId present?"}
    L -->|"Yes (Direct Experience Join)"| M["GameJoin -> WebTransport RNA -> InExperience CoreScripts -> __onDefaultLoadingScreenRemoved"]
    L -->|"No (UniversalApp Shell)"| N["UniversalApp AppRouter -> HomePage (AppPage.Home) + DiscoveryRouting"]
```

### Stage 1: `WasmLoader.js` (Version & Channel Bootstrap)
1. Reads `window.robloxWasmHostConfig` (`server`: `"prod" | "st1" | "st2" | "st3"`, optional `useCdnBinary`, `engineVersion`, `workerStubUrl`).
2. Resolves user channel via `GET https://clientsettings.roblox.com/v2/user-channel?binaryType=WebClientApp` (`credentials: "include"`).
3. Resolves engine upload hash via `GET https://clientsettings.roblox.com/v2/client-version/WebClientApp` (or `/channel/<ch>` with `Roblox-Channel-Token` header), caching the result in `localStorage["clientVersion_<server>"]`.
4. Computes `engineBase = https://setup.rbxcdn.com/webclient/<clientVersionUpload>-RobloxWebClient` (e.g. `version-75f1039cb4964863-RobloxWebClient`).
5. Publishes `window.__wasmLoaderContext = { engineBase, channel, server, workerStubUrl? }` and appends `<script crossorigin="anonymous" src="${engineBase}/WasmPlayer.js">`.

### Stage 2: `WasmPlayer.js` (Tab Lock, Preload & Engine Init)
1. **Single-tab mutex:** Acquires `navigator.locks.request("roblox-webclient-active", { ifAvailable: true })`, falling back to a `localStorage` lease (`roblox-webclient-active-tab-v1`). Contention blocks boot and adds `.tab-lock-contended`.
2. **Host telemetry & loading screen:** Collects OS/browser/DPI/WebGL2 GPU vendor+renderer (`WEBGL_debug_renderer_info`), `deviceMemory`, `hardwareConcurrency`, and `RBXEventTrackerV2` `browserid` cookie. If `?placeId=<id>` is present, fetches experience presentation metadata in parallel:
   - `GET economy.roblox.com/v2/assets/<placeId>/details`
   - `GET apis.roblox.com/universes/v1/places/<placeId>/universe`
   - `GET thumbnails.roblox.com/v1/games/icons?universeIds=<uid>&size=256x256&format=Png`
   - `GET thumbnails.roblox.com/v1/games/multiget/thumbnails?universeIds=<uid>&countPerUniverse=1&size=768x432&format=Png` (polled with backoff `[250, 500, 1000, 2000]` ms while `state === "Pending"`).
3. **Parallel asset/flag pipeline:**
   - Starts `WebAssembly.compileStreaming(WebClient.wasm)` with a `TransformStream` progress meter.
   - Injects `WebClient.js` (exposing `createWebClient` and WebWorker `stub.js` redirect).
   - Fetches `clientsettingscdn.roblox.com/v2/settings/application/WebClientApp` (or `/bucket/<ch>`).
   - Fetches `WebClient.metadata.json` (2,862 entries: 1,779 `/content/textures`, 666 `/ExtraContent/textures`, 119 `/content/fonts`, 73 `/content/avatar`, 60 `/ExtraContent/LuaPackages` icons/spritesheets, 51 `/PlatformContent/pc`, 37 `/content/configs`, 17 `/content/models`, 12 `/content/sky`, 11 `/content/sounds`, 7 `/ExtraContent/animations`, 6 `/ExtraContent/Reactions`, 6 `/ExtraContent/places`, 4 `/ExtraContent/models`, 3 `/ExtraContent/scripts`, 3 `/content/guac`, 2 `/ExtraContent/translations`, 1 `/shaders/shaders_glsles3_web.pack`).
   - Fetches account locales from `locale.roblox.com/v1/locales/user-localization-locus-supported-locales`.
   - Verifies auth via `users.roblox.com/v1/users/authenticated` (redirects to `/login` on non-OK when on `*.roblox.com`).
   - Optional full-asset prefetch: if `FFlagWasmPrefetchAllAssets === "true"`, fetches all 2,862 metadata paths at concurrency 20 into `window.__prefetchedAssets` (`Map<path, ArrayBuffer>`). Otherwise assets are fetched on-demand via `js_fetch_file` / OPFS cache (`__asyncjs__rbx_opfs_*`).
4. **Shared WASM memory & Emscripten instantiation:**
   - Allocates shared `WebAssembly.Memory({ initial: pages, maximum: pages, shared: true })` where `pages = parseInt(FIntWasmMemoryPages ?? "32768")` (**2 GiB** default, 64 KiB/page).
   - Calls `createWebClient(Module)` with `wasmMemory`, `hostInfo`, `locateFile`, `instantiateWasm`, `audioProcessorUrl` (`audio-processor-fast.js`), `saveIxpSettings` (`localStorage["rbxIxpSettings.v1"]`).

### Stage 3: `WebClient.js` -> `WebClient.wasm` `onRuntimeInitialized` -> `main()`
Inside `onRuntimeInitialized` (before C++ `main()` executes):
1. **VFS registration:** Calls exported C functions via `cwrap`:
   - `rbx_fs_set_base_url(engineBase)`
   - `rbx_fs_register_asset(entry.path, entry.size)` for all 2,862 entries in `WebClient.metadata.json`
   - `rbx_fs_preload_asset(path, ptr, len)` for any prefetched buffers
   - `rbx_fs_add_file("/appData/LocalStorage/appStorage.json", json)` (and sitetest1–3 variants) containing `{ WebLogin: "2", RobloxLocaleId, GameLocaleId }`.
2. **Engine configuration (embind exports):**
   - `set_roblox_base_url("https://<host>/")`
   - `set_channel(channel)`
   - `set_pretend_platform("mobile" | "desktop")`
   - `set_preloaded_flags(JSON.stringify(flags))` (with `BaseUrl` injected; `FFlagHideCursorForNonMouseUsers="False"` forced on desktop)
   - `set_cached_ixp_settings(localStorage["rbxIxpSettings.v1"])`
   - `set_account_locales(robloxLocaleId, gameLocaleId)`
   - `set_place_id(placeId)` (if launching directly into an experience)
   - `set_browser_tracker_id(browserId)`
3. **DOM input/display hooks:** Binds `#input-textarea`/`#input-input` (`on_virtual_text_changed`, `on_return_pressed`), `fullscreenchange` (`notify_fullscreen_change`), DPR `matchMedia` (`update_pixel_ratio`), `navigator.virtualKeyboard` (`update_virtual_keyboard_bounds`), `ResizeObserver` (`applyPendingResize`), and first-gesture `resume_audio()`.
4. **WASM `main()` & JSPI/OPFS runtime:** Enters `main()` (logged via `Lr[8548418]`), initializes pthreads, JSPI fibers (`__asyncjs__create_suspended_fiber_js`, `__asyncjs__fiber_transfer_js`, `__asyncjs__rbxFutexWaitMainJspi`), OPFS persistent cache (`__asyncjs__rbx_opfs_*`, `rbx_opfs_read_sync_if_cached`), and WebTransport RNA (`rbx_wasm_rna_*`).

### Stage 4: `ExtraContent/LuaPackages` & OTA Patch Mounting (`UniversalApp` / `InExperience`)
- `ExtraContent/LuaPackages/` in the CDN dump holds static UI assets (`BuilderIcons-Filled.ttf`, `BuilderIcons-Regular.ttf`, `BuilderIcons.json`, and 1x/2x/3x `FoundationImages` sprite sheets).
- The actual Luau runtime code (34,225 `ModuleScript`s, 68.3 MB uncompressed) is delivered as Zstd-compressed binary RBXM patch packages mounted under `PatchRoot/`:
  - `UniversalAppPatchConfig_fcache.json` defines the UniversalApp OTA bundle:
    ```json
    {
      "AppStorageResetId": "0",
      "AssetId": "118593852151835",
      "AssetVersion": "16012",
      "IsForcedUpdate": false,
      "LocalAssetURI": "rbxasset://models/UniversalApp/UniversalApp.rbxm",
      "LocalAssetHash": "5b76d60957f482b235935e214f67e412",
      "MaxAppVersion": "745"
    }
    ```
  - `ExtraContent/models/InExperience/InExperience.rbxm` (14.3 MB, matching `InExperience_fcache.rbxm`) mounts `PatchRoot/DataModelInstances/CorePackages/` (`Packages/` + `Workspace/Packages/_Index/` + `_Workspace/`), `PatchRoot/DataModelInstances/CoreGui/RobloxGui/`, and `PatchRoot/CoreScripts/` (`StarterScript`, `LoadingScript`, `Connection`, `AppChatMain`, `ExperienceChatMain`, etc.).
- Note on WebClient production routing: in `WasmPlayer.js`, when running on `*.roblox.com` **without** `?placeId=`, `WasmPlayer.js` redirects to `https://www.roblox.com` (`if (s && !m) { window.location.replace(...); return; }`). When running off-origin (dev/self-hosted) without `placeId`, `Ae()` boots the engine into UniversalApp mode and dismisses the loading overlay immediately (`p.dismiss()`).
- Inside UniversalApp, `RobloxAppEnums/AppPage` defines the full route table (`Startup`, `Login`, `LoginV2`, `Home`, `Build`, `Games`, `GamesList`, `DeeplinkGamesList`, `ExperienceDetail`, `GameDetail`, `SearchPage`, `AvatarExperienceRoot`, `Catalog`, `Chat`, `Moments`, `ContentFeed`, `More`, `Settings`, `AccountSettings`, `Events`, etc.). `DiscoveryRouting` (`OpenInfoPeekView`, `OpenCloseOnlyInteractiveAlert`, `OpenPlayButtonUpsellDialog`, `OpenSongDetail`, `OpenSongList`, `hasPageInCurrentRoute`) dispatches navigation through `NavigationRodux/Thunks/NavigateDown` and `RobloxAppNavigation/NavigationCommands` (gated by `FFlagSignalsNavP3Dispatch`).

---

## 2. `omni-recommendations` & HomePage Feed Payload Shape

Extracted directly from `MakeOmniRecommendationsRequest`, `OmniFeedConnector`, `OmniFeedResolver`, `HomeConstants`, `HomeOmniFeedCache`, `HomePageFocusedFetchUtils`, and `PerformFetch` inside `InExperience_fcache.rbxm`.

### Endpoints
1. **Primary Omni Feed:** `POST https://apis.roblox.com/discovery-api/omni-recommendation`
2. **Additional Sort Metadata:** `POST https://apis.roblox.com/discovery-api/omni-recommendation-metadata`
3. **SDUI v2 Home Page:** `POST https://apis.roblox.com/discovery-api/v2/home-page` (`HomeConstants.ApiName = "discovery-api/v2/home-page"`, `ContentIdentifier = "home_page_feed"`, `FeedEntryCacheKey = "Home_home_page_feed"`)

### Request Body (`MakeOmniRecommendationsRequest`)
```json
{
  "pageType": "Home",
  "sessionId": "<uuid>",
  "pageToken": "<opaque-cursor-or-null>",
  "supportedTreatmentTypes": ["SortlessGrid", "Carousel", "HeroUnit"],
  "sduiTreatmentTypes": ["Carousel:674", "HeroUnit:674", "AvatarCarousel:692"],
  "requestIntent": "appLaunch",
  "topicIds": [],
  "contextFeatures": {},
  "includePymkSortProfileFrame": true
}
```
- `requestIntent` values (`HomeConstants.RequestIntent`): `appLaunch`, `logIn`, `manualRefresh`, `autoRefresh`, `gameExit`, `gameExitRecommendation`, `friendPresenceChange`, `flyoutPanel`, `ampUpsellFeatureGranted`, `optionSelector`.
- `sduiTreatmentTypes` is populated from `FStringOmniSupportedSduiTreatmentTypes` (`"Carousel:674,HeroUnit:674,AvatarCarousel:692"`).

### Response Payload Shape (`OmniFeedResolver`)
```json
{
  "pageType": "Home",
  "requestId": "<uuid>",
  "recommendationsId": "<uuid>",
  "sortsRefreshInterval": 300,
  "sortsExpirationTime": 1761874800,
  "nextPageToken": "<opaque-token-or-null>",
  "isSessionExpired": false,
  "globalLayoutData": {},
  "sorts": [
    {
      "topic": "Recommended For You",
      "topicId": 100000001,
      "treatmentType": "Carousel",
      "topicLayoutData": {},
      "hasMoreRows": true,
      "recommendationList": [
        {
          "contentType": "Game",
          "contentId": 1818,
          "contentStringId": "1818"
        }
      ]
    }
  ],
  "contentMetadata": {
    "Game": {
      "1818": {
        "universeId": 1818,
        "placeId": 1818,
        "rootPlaceId": 1818,
        "name": "Classic: Crossroads",
        "playerCount": 420,
        "totalUpVotes": 12000,
        "totalDownVotes": 350,
        "under9": false,
        "under13": false,
        "isSponsored": false,
        "adId": "",
        "EncryptedAdTrackingData": ""
      }
    },
    "CatalogAsset": {},
    "CatalogBundle": {},
    "RecommendedFriend": {}
  }
}
```
- **Apollo cache merging:** `ApolloLocalState/typePolicies/OmniFeedItem` merges paginated `sorts` using `makeMergeOverlappingArraysPolicy` keyed by `contentId` (`GetFFlagEnableMergeOmniFeedSorts`), combining `recommendations`, `experiences`, `topicLayoutData`, and `hasMoreRows`.
- **Non-game SDUI topic IDs:** `isSduiGameOmniFeedItem` identifies non-game sorts via `SduiNonGameTopicIds` (`"300000000, 600000000, 100000010"`).
- **Pagination:** Subsequent pages pass `pageToken: nextPageToken`; `FFlagFixFetchNextOmniWithoutPageToken3: True` guards against issuing next-page fetches when `nextPageToken` is absent.
- **Offline/local caching:** `HomeOmniFeedCache` persists capped per-topic slices (`getTopicIdToNumCacheItems`) under `CacheKey = "HomeOmniFeedCache"` via `setJsonStorageData` (controlled by `FFlagLuaAppOmniRecommendationsCacheRead3`, `FFlagLuaAppOmniRecommendationsCacheWrite1`, `FFlagLuaAppOmniRecommendationsCacheClearOnLogout`).

### Thumbnail Batching
- **Batch endpoint:** `POST https://thumbnails.roblox.com/v1/batch` (and `GET /v1/games/icons`, `GET /v1/games/multiget/thumbnails` for single-experience loading screens).
- **Batch size limit:** `DFIntBatchThumbnailLimit = 100` requests per batch (`ClientSettings.json`).
- **Timeouts:** `DFIntThumbnailContentProviderTimeoutSecs = 10`, `DFIntThumbnailTextureLoadTimeoutSecs = 10`.
- **Request/response lifecycle:** `Http/PerformFetch` + `createPerformFetchMiddleware` coalesces per-item `FetchingStatus` transitions (`NotStarted` -> `Fetching` -> `Done` | `Failed`) via `BatchUpdateFetchingStatus`. Each batch item carries `{ requestId, targetId, type, size, format, isCircular }` and returns `{ requestId, errorCode, errorMessage, targetId, state: "Completed" | "Pending" | "Error", imageUrl, version }`. `Pending` items are retried with exponential backoff (`[250, 500, 1000, 2000]` ms).

### Chunked Prefetch & Focused Fetch
1. **Native Prefetch Protocol (`PrefetchProtocol`):** Uses `MessageBus` (`POP_GUID_DESCRIPTOR` -> `popPendingPrefetchGuid`) so native C++ (`EnableNativeOmniPrefetch`, `EnableHomePageSduiPrefetch`) can start fetching `omni-recommendation` / `v2/home-page` in parallel with Luau VM startup, handing the pending GUID to `Home` once mounted. `DFFlagPrefetchWaitForAppStorage: True` ensures auth/storage is ready; `DFFlagUseStdAsyncForPrefetchCacheWrite: True` offloads cache writes; `FFlagEnableRetryOnPrefetch401: True` retries after auth refresh.
2. **Focused/Chunked Feed Refresh (`HomePageFocusedFetchUtils`):** Refreshes individual `topicIds` with `concurrencyPolicy = LatestWins` and `mergeStrategy` (`merge` / `preserve` / `replace`) over `content_pools` / `entry_map` without re-fetching the entire Home feed.
3. **WASM VFS Asset Prefetch (`WasmPlayer.js`):** Controlled by `FFlagWasmPrefetchAllAssets` (not enabled in prod `ClientSettings.json`, so all 2,862 `WebClient.metadata.json` assets default to lazy on-demand fetch + OPFS caching; when `"true"`, fetched in 20-way parallel chunks before `createWebClient`).

---

## 3. Key `ClientSettings.json` FFlags (Exact Names & Values)

From `/home/dev/src/roblox/fresh dump/cdn/ClientSettings.json` (22,893 total keys) and `WasmPlayer.js` defaults:

### WASM / WebClient Runtime
| Flag Name | Value in `ClientSettings.json` | Purpose |
|---|---|---|
| `FIntWasmMemoryPages` | *(engine default: `32768`)* | Shared `WebAssembly.Memory` size (32,768 × 64 KiB = 2 GiB) |
| `FFlagWasmPrefetchAllAssets` | *(absent / default off)* | When `"true"`, preloads all 2,862 metadata assets at 20-way concurrency |
| `FFlagHideCursorForNonMouseUsers` | `True` *(overridden `"False"` on desktop in `WasmPlayer.js`)* | Cursor visibility on touch vs desktop |
| `DFFlagRbxTransportWasmFixConnOwnership` | `True` | Guards `WebTransport` close callbacks against stale connection handles |
| `DFFlagRbxTransportWasmReportConnectionLost` | `True` | Propagates `WebTransport.closed` to RNA connection-lost callback |
| `FFlagRbxTransportWasmUtf8CloseReason` | `True` | Decodes UTF-8 WebTransport close reasons |
| `DFFlagTelemetryAddWasmAppArch` | `True` | Adds WASM architecture tag to telemetry |
| `FFlagRenderWebGLWasmCompatibilityFallbacks` | `True` | Enables WebGL2 WASM shader/format fallbacks |

### UniversalApp & Navigation Chrome
| Flag Name | Value in `ClientSettings.json` | Purpose |
|---|---|---|
| `FFlagAppChatUniversalAppNavbarNewConfig` | `True` | UniversalApp persistent navbar layout config |
| `FFlagAddIxpLayerUniversalAppUnifyShortcutBar` | `True` | Unified shortcut/nav bar IXP layer |
| `FFlagRouteStandaloneAmpThroughUniversalApp` | `True` | Routes standalone Account Management/Access prompts through UniversalApp |
| `FFlagAppNavBarFooterVisibleWithoutScrollAway` | `True` | Keeps persistent footer/bottom nav bar visible without scroll-away |
| `FFlagAppNavBarGateFooterVisibleOnPlacement` | `True` | Gates bottom bar visibility by `AppSystemBarPlacements` (`Left` vs `Bottom`) |
| `FFlagAppNavUseNavBarSize` | `True` | Uses `TOP_BAR_SIZE` / `BOTTOM_BAR_SIZE` / `GAMEPAD_BOTTOM_BAR_SIZE` |
| `FFlagAppNavBarPerItemThemeOverride2` | `True` | Per-item theme styling on nav bar items |
| `FFlagLuaAppCompositionTopBarFullBleed` | `True` | Full-bleed top navigation bar composition |
| `FFlagLuaAppTopBarHeightScaling` | `True` | Responsive top bar height scaling |
| `FFlagBuildExperienceHideNavBarOnSubPages` | `True` | Hides persistent nav bar on deep sub-pages |
| `FFlagEnablePostExperienceLuaAppDestroy4` | `False` | Keeps UniversalApp mounted across experience exit |
| `FFlagEnableDestroyLuaAppV2Experiment2` | `False` | Keeps LuaApp alive rather than tearing down between sessions |
| `DFFlagLuaAppInteractiveSignalFireOnce` | `True` | Fires interactive signal once on boot |
| `FFlagImplementLuaAppsRemoteAllowList` | `True` | Enforces allow-list for remote LuaApp URLs |

### HomePage, Omni-Recommendations, Prefetch & Thumbnails
| Flag Name | Value in `ClientSettings.json` | Purpose |
|---|---|---|
| `DFFlagHomepageInteractiveNativeCallback` | `True` | Fires native interactive callback when HomePage becomes interactive |
| `FFlagDeferOTAPostHomePageInteractive` | `True` | Defers OTA signature/patch finalization until HomePage is interactive |
| `FFlagEnableContextFeaturesForOmniRecommendations` | `True` | Sends `contextFeatures` in `omni-recommendation` POST body |
| `FFlagEnableOmniSduiTreatmentTypesForPrefetchProtocolCore` | `True` | Includes SDUI treatment types in native prefetch request |
| `FStringOmniSupportedSduiTreatmentTypes` | `"Carousel:674,HeroUnit:674,AvatarCarousel:692"` | Supported SDUI treatment types + schema versions |
| `FFlagHomePageSduiPrefetchExtendedClientCapabilities` | `True` | Advertises extended SDUI client capabilities on Home prefetch |
| `FFlagEnableHomePageSduiPrefetch_IXP` | `"1;PlayerApp.HomePage.UX;P13N.Home.SDUIMigration.V3.MobileOnly;1892595674;flagbank"` | IXP experiment binding for SDUI Home prefetch |
| `FFlagFixFetchNextOmniWithoutPageToken3` | `True` | Prevents redundant pagination requests when `nextPageToken` is null |
| `FFlagLuaAppOmniRecommendationsCacheRead3` | `True` | Reads cached Home omni feed on cold start |
| `FFlagLuaAppOmniRecommendationsCacheWrite1` | `True` | Writes Home omni feed to `HomeOmniFeedCache` |
| `FFlagLuaAppOmniRecommendationsCacheClearOnLogout` | `True` | Purges `HomeOmniFeedCache` on logout |
| `FFlagLuaAppMigrateToOmniFeedItemsContainer` | `True` | Uses unified `OmniFeedItemsContainer` |
| `FFlagLuaAppSduiOmniFeedSignals2` | `True` | Reactive signals for SDUI omni feed items |
| `DFFlagPrefetchWaitForAppStorage` | `True` | Delays native prefetch until `appStorage.json` is ready |
| `DFFlagUseStdAsyncForPrefetchCacheWrite` | `True` | Async prefetch cache persistence |
| `FFlagEnableRetryOnPrefetch401` | `True` | Retries prefetched Home/Omni request on HTTP 401 |
| `DFIntBatchThumbnailLimit` | `100` | Max items per `/v1/batch` thumbnail request |
| `DFIntThumbnailContentProviderTimeoutSecs` | `10` | Thumbnail HTTP fetch timeout |
| `DFIntThumbnailTextureLoadTimeoutSecs` | `10` | Thumbnail texture decode/upload timeout |

### Services (`BrowserService`, `LinkingProtocol`, `ExperienceService`)
| Flag Name | Value in `ClientSettings.json` | Purpose |
|---|---|---|
| `FFlagBrowserServiceBridgeURLFormattingChange` | `True` | Standardized URL formatting on `BrowserService` bridge |
| `FFlagLinkingProtocolUseNewMessageBus` | `True` | Routes `LinkingProtocol` calls through new `MessageBus` |
| `DFFlagLinkingProtocolAddSessionInfo` | `True` | Attaches session info to deep-link telemetry |
| `FFlagEnableRetryForLinkingProtocolFetch` | `True` | Retries linking resolution fetches |
| `FFlagEnableExperienceServiceCrossExtensions` | `True` | Cross-experience extension calls on `ExperienceService` |
| `FFlagExperienceServiceFollowUserIdEnabled` | `True` | Enables `LaunchExperience` by `userId` |
| `FFlagReturnExperienceServiceConnections` | `True` | Returns connection handles from `RegisterForExperienceJoin/Leave` |
| `FStringGameLaunchLinkURL` | Regex matching `https?://\w+\.roblox(?:labs)?\.com(?:/<locale>)?/games/start\?...` and `roblox(?:mobile)?://(?:experiences/start\?)?...` | Canonical experience launch deep-link matcher (`placeid`, `id`, `userID`, `gameInstanceId`, `linkCode`, `accessCode`, `reservedServerAccessCode`, `launchData`, `joinAttemptId`) |

---

## 4. In-WASM Site Navigation & Bridge Mapping to holyWisp (C11 + TS)

In Roblox's WASM WebClient, **all navigation crosses a thin Emscripten JS/WASM boundary** defined in `WebClient.js` (`Lr` EM_ASM table + `Ee` wasmImports + `n_` wasmExports). There are four distinct navigation mechanisms:

### 4.1 `BrowserService` / In-WASM WebView Overlay
- **Luau/C++ side:** `BrowserService::openBrowserWindow`, `BrowserService::openNativeOverlay`, `BrowserService::closeBrowserWindow`, `openNativePurchaseWindow` (`[WebView] openBrowser: calling js_create_webview with proxyUrl=%s`).
- **JS bridge (`WebClient.js` `Lr` table):**
  - `Lr[8555868]` (`js_create_webview`): Creates a full-viewport DOM overlay `#rbx-webview-container` with title bar (`#rbx-webview-title`), close button (`#rbx-webview-close`), and sandboxed `<iframe id="rbx-webview-iframe" sandbox="allow-scripts allow-same-origin allow-forms allow-popups">`. Also installs a `window.addEventListener("message")` listener accepting `genericChallengeResponse` from `*.roblox.com` / `*.rbxcdn.com` / `*.robloxlabs.com` / `*.rbx.com`, wrapping it as `{ moduleID: "Navigation", functionName: "navigateToFeature", params: { params: { feature, data } } }` and calling `Module._webview_on_message()`.
  - `Lr[8554677]` (`js_mutate_webview`): Updates iframe URL, title, visibility, and back button state.
  - `Lr[8551747]` (`js_close_webview`): Hides `#rbx-webview-container`, sets iframe `src = "about:blank"`, and on user close invokes `Module._webview_on_close(step, 0)`.
  - `Lr[8552882]` / `Lr[8552177]` / `Lr[8552768]` (New-tab WebView flow): For flows that cannot run in an iframe (e.g. external OAuth/billing), opens a modal prompt (`window.__rbxTabPrompt`) that calls `window.open(url, "_blank")`, blocks gameplay until the user clicks "Done", and resolves via `Module._webview_on_close(step, cancelled ? 1 : 0)`.

### 4.2 `LinkingProtocol` (Deep Links & External URLs)
- **Luau side (`LinkingProtocol`):** Exposes `openURL`, `detectURL`, `registerURL`, `isURLRegistered`, `listenForLuaURLs` (`OnLuaUrl` / `StartLuaUrlDelivery` / `StopLuaUrlDelivery`), `getLastLuaURL`, `getAndClearLastPendingUrl`, `createInternalDlic`, `detectDeeplinkIntent`.
- **JS bridge (`WebClient.js` `js_linking_open_url` -> `Nn(urlPtr, reqId)`):**
  1. Validates scheme is strictly `http:` or `https:` (rejects everything else, returning `0`).
  2. If `navigator.userActivation?.isActive`, opens immediately via `window.open(url, "_blank")` with `win.opener = null` and returns `1`.
  3. Otherwise displays `window.__rbxTabPrompt` ("Open link in a new tab"), returns `2` (pending), and calls `Module._linking_on_prompt_result(reqId, opened ? 1 : 0)` when the user accepts or cancels.

### 4.3 `ExperienceService` (Launching, Joining & Exiting Experiences)
- **Luau side (`ExperienceServiceWrapper` & `GameParams`):** `LaunchExperience`, `LaunchExperienceFromSource`, `LaunchExperienceFromSourceWithCallback`, `RegisterForExperienceJoin`, `RegisterForExperienceLeave`, `LeaveExperienceWithReason`, `GetPendingJoinAttempt`, `OnNewJoinAttempt`. Parameters: `placeId`, `userId`, `gameInstanceId`, `conversationId`, `referralPage`, `isTeamTest`.
- **JS bridge (`WebClient.js` `Lr` table + `WasmPlayer.js`):**
  - `Lr[8547734]`: `window.__onExperienceJoined(placeId)`
  - `Lr[8548352]`: `window.__onExperienceLeft(placeId)`
  - `Lr[8548203]`: `window.__onDefaultLoadingScreenRemoved()` -> `LoadingScreen.dismissAfterRenderedFrame()` (waits 2 `requestAnimationFrame`s before fading overlay)
  - `Lr[8547917]`: `window.__onEngineLoadingStatus({ kind: "status"|"failure", source: "join"|"teleport"|"gui-service", message, errorCode, statusCode })`
  - `Lr[8547804]` / `Lr[8548583]` / `Lr[8548634]` / `Lr[8548295]` / `Lr[8560678]`: `window.__resolveGameExit({ reason: "leave"|"native_exit"|"join_failed"|"teleport_failed"|"crash", statusCode?, errorType?, errorMessage? })` -> `WasmPlayer.js` posts `{ type: "gameExit", ...d }` to `window.opener`.

### 4.4 UniversalApp Persistent Top / Bottom Navigation Bar
- **Device-adaptive chrome (embedded in `WebClient.wasm` & `AppSystemBar` / `UIBlox/App/Navigation/SystemBar`):**
  - Embedded policy JSON in `WebClient.wasm`: `"UseBottomBar": true`, `"UseWidthBasedFormFactorRule": false`, `"UseHomePageWithAvatarAndPanel": false`, `"AvatarEditorShowBuyRobuxOnTopBar": true`.
  - `AppSystemBar/Enum/AppSystemBarPlacements`: switches between `Left` (desktop/landscape rail) and `Bottom` (mobile/portrait tab bar), sized by `AppSystemBar/Constants` (`TOP_BAR_SIZE`, `BOTTOM_BAR_SIZE`, `GAMEPAD_BOTTOM_BAR_SIZE`).
  - Core tabs (`WebClient.wasm` telemetry events & `AppPage`): `Home` (`HomePageFromTabBar`), `Charts/Discover` (`GamePageFromTabBar`), `Avatar` (`AvatarEditorPageFromTabBar`), `Connect/Chat` (`ChatFromTabBar`), `More` (`AppPage.More`).
  - Sub-pages (e.g. `ExperienceDetail`, `AccountSettings`, `ProfileMomentsFeed`, try-on from Home) hide the bottom/left tab bar via `FFlagBuildExperienceHideNavBarOnSubPages`, `FFlagAXHideTabBarsOnTryOnFromHome`, etc., while preserving the top bar (`TopBar` / `PeekViewTopBar`) for back navigation and Robux balance.

### 4.5 Complete Bridge Mapping: Roblox WASM -> holyWisp C11 + Astro/TS Layer

| Roblox UniversalApp / WASM Call | Roblox JS/WASM Mechanism | holyWisp C11 Layer (`src/apps/`) | holyWisp TS / Astro Layer (`tools/roblox-astro/src/`) |
|---|---|---|---|
| **Bootstrap / Version / Flags** (`WasmLoader.js`, `clientsettingscdn`) | `GET /v2/user-channel`, `/v2/client-version/WebClientApp`, `/v2/settings/application/WebClientApp` | `roblox_web.c`: `K_REWRITE_RULES` (`clientsettings`, `clientsettingscdn`, `cdn`, `rbxcdn`, `fts`) with local `cdn_dir` `sendfile` fast-path + `serve_fallback_wasm_loader()` (`ClientSettings.json` served locally) | `layouts/Shell.astro` + `lib/api.ts`: fetches `/roblox-web/config` to discover local `cdn_dir`, `rooms_api`, `accounts_api`, `stomp_url` |
| **GUAC / UniversalApp Policy** (`/guac-v2/...`) | `GET apis.roblox.com/guac-v2/...` | `roblox_web.c` (`proxy_rewrite_request`): local offline stub returning deterministic policy JSON (`X-Roblox-Local-Stub: guac-v2`) | `lib/shell.ts`: applies session/theme/policy state to `document.documentElement.dataset` |
| **Omni-Recommendations Feed** (`POST /discovery-api/omni-recommendation`) | `OmniFeedConnector` -> `OmniFeedResolver` | `roblox_api_compat.c`: `handle_omni_recommendations()` at `/v1/omni-recommendations` (needs alias `/discovery-api/omni-recommendation` + `sortsRefreshInterval`, `recommendationsId`, `placeId`, `nextPageToken` pagination support) | `pages/home.astro` + `components/GameShelf.astro` + `components/GameCard.astro`: renders `sorts[]` carousels backed by `contentMetadata.Game` |
| **Thumbnail Batching** (`POST /v1/batch`, `DFIntBatchThumbnailLimit=100`) | `PerformFetch` + `BatchUpdateFetchingStatus` | `roblox_api_compat.c`: `handle_thumbnails_batch()` at `/v1/thumbnails/batch` (add `/v1/batch` alias + `GameIcon`/`GameThumbnail`/`AvatarHeadShot` batching up to 100) + `roblox_web.c` `thumb`/`thumbnails`/`tr` rules | `lib/api.ts` + `lib/render.ts`: batched thumbnail fetcher with `Pending` retry backoff (`250/500/1000/2000ms`) |
| **Telemetry Blackhole** (`ecsv2`, `ephemeralcounters`, `tracing`) | `emscripten_start_fetch` | `roblox_web.c`: `telemetry_blackhole = 1` returns `200 {}` locally (`X-Roblox-Telemetry: blackholed`) | N/A (zero client noise) |
| **`BrowserService::openBrowserWindow` / `openNativeOverlay`** | `js_create_webview` / `js_mutate_webview` / `js_close_webview` (`#rbx-webview-container` iframe + `postMessage` `genericChallengeResponse` -> `_webview_on_message` / `_webview_on_close`) | `roblox_web.c` serves same-origin portal/auth/catalog/settings pages so sandboxed iframes avoid cross-origin blocks; `roblox_accounts.c` handles auth/challenge state | `components/Modal.astro` + `components/SignInModal.astro` + new UniversalApp WebView overlay controller in `lib/shell.ts` listening for `postMessage` and routing internal URLs in-shell instead of spawning external tabs |
| **`LinkingProtocol.openURL` / `detectURL`** | `js_linking_open_url` (`Nn`) -> `window.open` or `__rbxTabPrompt` -> `_linking_on_prompt_result` | `roblox_portal.c` & `roblox_web.c`: canonical route handling for `/games/<id>`, `/catalog/<id>`, `/users/<id>`, `/groups/<id>`, `/home`, `/charts` | `lib/shell.ts`: intercept `roblox://`, `robloxmobile://`, and same-origin `https://<host>/*` links to route directly inside the UniversalApp shell (SPA/Astro navigation); only prompt/open `_blank` for true external `http(s):` URLs |
| **`ExperienceService.LaunchExperience` / `LeaveExperience`** | `set_place_id()`, `__onExperienceJoined`, `__onExperienceLeft`, `__onDefaultLoadingScreenRemoved`, `__onEngineLoadingStatus`, `__resolveGameExit`, `rbx_wasm_rna_*` (WebTransport) | `roblox_web.c` (`join` rule -> `rcc-rooms` / `gamejoin.roblox.com`), `src/apps/rcc_rooms.c` (room allocation + ticket), holyWisp native WebTransport/Wisp relay (`src/quic/`, `src/server/`) | UniversalApp shell launches WASM player overlay/iframe with `?placeId=<id>` (keeping shell mounted per `FFlagEnablePostExperienceLuaAppDestroy4=False`), listens for `gameExit` `postMessage`, and transitions back to `Home`/`ExperienceDetail` cleanly |
| **Persistent Top/Bottom Nav Bar** (`AppSystemBar` `Left`/`Bottom`, `TopBar`) | `SystemBar` (`Left` rail on desktop, `Bottom` tab bar on mobile) + `TopBar` | Static shell HTML/CSS served via `roblox_web.c` `static_dir` | `layouts/Shell.astro`, `components/TopNav.astro`, `components/Sidebar.astro`, `components/TabBar.astro`: desktop persistent `TopNav` + `Sidebar` (`Left` placement), mobile persistent `TabBar` (`Bottom` placement) for Home / Charts / Avatar / Connect / More, hidden on deep sub-pages & active gameplay |
| **Auth / Locale / Account** (`users`, `auth`, `locale`, `presence`, `friends`) | `appStorage.json`, `set_account_locales()`, `GET /v1/users/authenticated` | `roblox_accounts.c` + `roblox_api_compat.c` (`/v2/login`, `/v2/signup`, `/v2/logout`, `/v1/presence/users`, `/v1/avatar`, `/v1/chat/conversations`, `/v1/notifications/unread-count`) | `lib/api.ts` (`AccountApi`, `SocialApi`, `ChatApi`) + `lib/shell.ts` (`applySessionUI`, `window.__RBX_SESSION__`) |

---

## 5. Actionable Parity Gaps Identified for holyWisp

1. **Omni endpoint path & fields:** `src/apps/roblox_api_compat.c` currently serves `/v1/omni-recommendations` with a single static sort and `nextPageToken: null`. Adding `/discovery-api/omni-recommendation` (and `/discovery-api/v2/home-page`) aliases, `sortsRefreshInterval`, `sortsExpirationTime`, `recommendationsId`, `placeId` alongside `rootPlaceId`, and cursor-based `nextPageToken` pagination makes it wire-compatible with UniversalApp's `OmniFeedConnector`.
2. **Thumbnail batch path:** `src/apps/roblox_api_compat.c` handles `/v1/thumbnails/batch`; real UniversalApp/WebClient calls `POST thumbnails.roblox.com/v1/batch` (up to `DFIntBatchThumbnailLimit = 100`). Adding `/v1/batch` as an alias avoids 404s when proxying or running offline.
3. **Keep UniversalApp shell alive across gameplay:** Production `ClientSettings.json` sets `FFlagEnablePostExperienceLuaAppDestroy4: False` and `FFlagEnableDestroyLuaAppV2Experiment2: False`. Our Astro/TS shell should mirror this by hosting the WASM canvas/player in a full-screen overlay layer over the persistent shell and handling `gameExit` (`leave` / `native_exit` / `join_failed` / `teleport_failed` / `crash`) without reloading the portal.
4. **In-shell interception of `LinkingProtocol` & `BrowserService`:** Any `roblox://experiences/start?...` or same-origin `/games/<id>`, `/catalog/<id>`, `/users/<id>` URL emitted by `js_linking_open_url` or `js_create_webview` should route directly into the holyWisp shell / `ExperienceService` launcher rather than opening a blank browser tab.
