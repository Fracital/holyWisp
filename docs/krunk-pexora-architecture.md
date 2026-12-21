# Pekora / RCCService Architectural Teardown & KrunkNative Mapping

Read-only architectural teardown of `pekora-latest-src` (`/home/dev/src/holyWisp/.scratch/pekora-latest-src/`, 18,117 files) mapped onto **KrunkNative** (`/home/dev/src/KrunkNative/`) to guide the ground-up experimental Roblox client rewrite (`docs/krunk-experimental-build.md`).

> **Factual note on target engine language:** KrunkNative is written in **C11** (`set(CMAKE_C_STANDARD 11)` in `/home/dev/src/KrunkNative/CMakeLists.txt`), not C++. All paths below are verified against the read-only checkouts of both repositories.

> **Factual note on `pekora-latest-src` scope:** `pekora-latest-src` is a full Roblox revival backend + orchestrator stack (2016–2021 era), not a C++ Roblox client source tree. It ships binary Windows `RCCService.exe` builds (`RCCService/`), a .NET 6 ASP.NET Core backend (`Roblox/`), a Bun/TypeScript thumbnail render orchestrator (`game-renderer/`), a Node.js game/render process manager (`game-server/`), a Next.js 2016-style web frontend (`frontend/`), PostgreSQL Knex migrations (`api/`), an admin panel (`admin/`), and a Go asset validator (`AssetValidationServiceV2/`).

---

## 1. `RCCService/` & Control-Plane Protocols

### 1.1 Binary & Asset Layout (`RCCService/`)

`pekora-latest-src/RCCService/` packages four era-specific Windows `RCCService.exe` trees:

- **Root (`RCCService/`, 2016 era):** `RCCService.exe`, `AppSettings.xml` (`BaseUrl = http://www.silrev.biz`, `ContentFolder = content`), `gameserver.txt`, `gameserver1.txt`, `OPENGL32.dll`, `OSMESA32.dll`, `d3dx9_35.dll`, `SDL2.dll`, `fmod.dll`, `content/` (`places/AvatarEditor.rbxl`, `places/Lobby3D.rbxl`, `sky/`, `textures/`), `platformcontent/`, `shaders/`.
- **`RCCService2017/`, `RCCService2018/`:** Era-specific `RCCService.exe`, `AppSettings.xml`, `internalscripts/`, `content/`, `platformcontent/`, `shaders/`.
- **`RCCService2020/`:** `RCCService.exe`, `Settings.json` (`{"applicationSettings":{}}`), `AppSettings.xml`, `ExtraContent/`, `ssl/`, `internalscripts/` (`thumbnails/*.lua`, `thumbnails/modules/*.lua`, `modules/assetValidation/Hat.lua`, `scripts/MonitoringScript.lua`, `scripts/ValidateUgcContent.lua`), and four dedicated render-worker launchers (`start.bat` -> `RCCPlayerRender.bat` on port `1621`, `RCCImageRender.bat`, `RCCGameRender.bat`, `RCCCatalogRender.bat`).

### 1.2 Protocol 1: RCCService SOAP/XML-over-HTTP RPC

`RCCService.exe` listens on a local HTTP port (`-Console -Port <port>`, default `64989` in `game-server`, or role-specific ports like `1621` in `RCCService2020`).

| Dialect | Caller | HTTP Method / Headers | SOAP Operation | Payload & Response |
|---|---|---|---|---|
| **Legacy Lua-in-SOAP** (2016–2018) | `game-server/src/controllers/index.ts` (`createSoapRequest`, `createShutdownRequest`) | `POST http://localhost:<port>/`<br>`Content-Type: text/xml; charset=utf-8` | `OpenJobEx` (`xmlns="http://silrev.biz/"`, `category=0`, `cores=1`, `expirationInSeconds=43200`)<br>`CloseJob` (`jobID`) | `<script><name>GameStart</name><script><![CDATA[ ...Lua... ]]></script></script>`. Render scripts POST base64 results back to `game-server` `/api/upload-thumbnail-v1`. |
| **Modern JSON-in-SOAP** (2020) | `game-renderer/src/Utilities/Libraries/SOAP.ts`, `Request.ts`, `Controllers/BaseController.ts` | `POST ${Config.RCCUrl}:<port>`<br>`Content-Type: text/xml` | `BatchJob` (`xmlns:ns1="${baseUrl}"`, `cores=1`, `expirationInSeconds`) | `<ns1:script><![CDATA[ {"Mode":"Thumbnail","Settings":{"Type":"Avatar_R15_Action","Arguments":[...]},"Arguments":{}} ]]></ns1:script>`. Synchronous SOAP response `SOAP-ENV:Envelope -> Body -> BatchJobResponse -> BatchJobResult[0].value` (base64 PNG or JSON 3D OBJ/MTL/camera/AABB). |

**Readiness probe:** `game-server` polls `GET http://localhost:<port>/` every 250 ms (10 s timeout) and sleeps an extra **1,500 ms** after the first response because `RCCService.exe` accepts TCP before its SOAP dispatcher is ready (`isRccReady` / `waitForRcc`).

### 1.3 Protocol 2: `game-server` <-> `Roblox.Rendering` WebSocket RPC

Implemented by `game-server/src/server.ts` (server, `ws` library) and `Roblox/Roblox.Rendering/CommandHandler.cs` (client, `System.Net.WebSockets.ClientWebSocket`):

- **Endpoint:** `ws://<host>:<thumbnailWebsocketPort|3040>/?key=<url-encoded-secret>` (`CommandHandler.cs` also falls back to `ws://localhost:3189` in retry loops).
- **Auth handshake:** Query parameter `?key=` compared strictly against `conf.authorization`. Missing URL, missing query string, missing `key`, or mismatch immediately closes the socket (`c.close()`). The companion HTTP endpoint `POST /api/public-method` authenticates via header `roblox-server-authorization: <secret>` (returning HTTP 500 on mismatch); `POST /api/upload-thumbnail-v1` bypasses header auth and verifies `body.accessKey === conf.authorization` inside the JSON body.
- **Framing:** RFC 6455 UTF-8 text frames (`WebSocketMessageType.Text`). C# allocates an 8 MiB receive buffer (`MemoryPool<byte>.Shared.Rent(8 * 1024 * 1024)`).
  - **Client -> Server (`RenderRequest`):**
    ```json
    { "command": "GenerateThumbnail", "args": [ /* positional args */ ], "id": "<uuid>" }
    ```
  - **Server -> Client (`RenderResponse<string>`):**
    ```json
    { "status": 200, "data": "<base64-png-or-json>", "id": "<uuid>" }
    ```
    Error responses carry `{ "status": 404|500, "code": "InvalidCommand"|"InternalServerError", "errorDetails": ..., "id": "<uuid>" }`.
- **Keepalive & Reconnect:** Neither side sends application-level WS ping/pong frames. `CommandHandler.ConnectionManager()` loops continuously, checking `ws.State` and reconnecting after a 5 s backoff on `Aborted | Closed | None | CloseReceived | CloseSent`. Cancellation sends a follow-up `{ "command": "Cancel", "args": ["<jobId>"], "id": "<new-uuid>" }`.
- **Message / Command Types (`game-server/src/controllers/index.ts`):**
  - Control & lifecycle: `status`, `getStatus`, `startGame(placeId, id, port)`, `closeGame(serverId)`, `shutdown(serverId)`, `Cancel(jobId)`.
  - Rendering: `GenerateThumbnail(avatarReq)`, `GenerateThumbnailHeadshot(avatarReq)`, `GenerateThumbnailAsset(assetId)`, `GenerateThumbnailMesh(assetId)`, `GenerateThumbnailGame(assetId, x, y)`, `GenerateThumbnailTexture(assetId, assetTypeId)`, `GenerateThumbnailTeeShirt(assetId, contentId)`.
  - Conversion: `ConvertRobloxPlace(base64)`, `ConvertHat(base64)`.

### 1.4 Protocol 3: SignalR / WebSocket `MessageRouterHub` (`MessagingService`)

Implemented in `Roblox/Roblox.Website/Hubs/MessageRouterHub.cs` and mounted at `/v1/router/signalr` (`Program.cs:224-226`):

- **Auth handshake:** HTTP header `accesskey` must equal `Configuration.RccAuthorization` in `OnConnectedAsync()`, otherwise `Context.Abort()`. Scoped by query string `?universeId=<id>`.
- **Message types:**
  - `Subscribe(string topic, int flags)` — registers `Context.ConnectionId` under `_universes[UniverseId][topic]`.
  - `Publish(string topic, string messageJson, int flags)` — fans out `Clients.Client(id).SendAsync("Message", topic, messageJson)` to all subscribed RCC instances in that universe.

### 1.5 Protocol 4: In-Game Transport (`NetworkServer` vs. holyWisp `rcc_rooms` / `wt-relay`)

In Pekora, player-to-RCC game traffic uses native Roblox RakNet/UDP (`NetworkServer:Start(port)` in `gameserver.lua`). In holyWisp's web/experimental stack (`docs/rcc-rooms.md`), this game plane is bridged over `/rcc/rooms/<id>/ws` or `/wt-relay` (or KrunkNative's 0-byte raw UDP `/knet/` WebTransport/WebSocket endpoint in `KrunkNative/client/src/net/net_wisp.c`):
- **Text control handshake:** `{"url":"...","certHashes":[...]}` -> `{"t":"ready","maxDatagramSize":1200}`.
- **Binary wt-relay frame:** `[type u8][id u32 BE][payload]` (`1=DGRAM`, `2=OPEN`, `3=DATA`, `4=FIN`, `5=RESET`, `6=INCOMING`, `7=CANCEL`).
- **Stream channels:** 7-byte header (`06 01 04 00 00 00 01` bulk join/replication; `06 01 06 00 00 00 01` keepalive echo) + `[u32 BE len|flag][body]`.
- **Datagrams:** Time sync (`0x0c` -> `0x05`), Ping (`0x02 ba 10 16` -> `0x07 ba b9 01`), Spatial AOI (`0xA1` 16-byte LE `[x,y,z,yaw,flags]`).

---

## 2. `Roblox/` (.NET 6 Backend Module Layout, Boot Order, State Machine & Services)

### 2.1 Solution Module Layout (`Roblox/Roblox.sln`)

| Project | Responsibility |
|---|---|
| `Roblox.Website` | ASP.NET Core host (`Program.cs`), middleware pipeline, `Controllers/{RobloxApi,Internal,v1,v2,WellKnown}`, SignalR hubs (`MessageRouterHub`, `ChatHub`), Razor pages. |
| `Roblox.Services` | Domain services (`ServiceBase`, `ServiceProvider`, Dapper `Database`, Redis `Cache`), `Games/{Games,GameServer,PlaceLauncher,PlayerSecurity,PrivateServerFactory,Badges,Sets}`, `Assets/*`, `Users/*`, `Economy`, `Thumbnails`, `Chat`, `Signer`, `App/FeatureFlags`. |
| `Roblox.Rendering` | Dual render clients: legacy WS `CommandHandler.cs` (`game-server`) and HTTP `RenderingHandler.cs` (`game-renderer` on `:7832`) + `SixLabors.ImageSharp` post-resize + `internalscripts/`. |
| `Roblox.Models` / `Roblox.Dto` | Enumerations (`JoinStatus`, `ModerationStatus`, `Assets.Type`, `CurrencyType`) and wire DTOs. |
| `Roblox.Libraries` | `EasyJwt`, `Password`, `RobloxApi` (upstream asset proxy), `Assets` (`ContentFormatters`), `TwitterApi`. |
| `Roblox.Configuration` / `Roblox.Cache` / `Roblox.Logging` / `Roblox.Metrics` / `Roblox.Exceptions` / `Roblox.AbuseDetection` / `Roblox.EconomyChat` | Static config holder, distributed/memory Redis cache, structured logging, InfluxDB/render metrics, domain exceptions, abuse/chat subsystems. |
| `FixJitter/` | Hardcoded patched `.rbxm` animation files (`507766388.rbxm`, `507766666.rbxm`) served directly by `Asset.cs`. |

### 2.2 Exact Backend Boot Phase Order (`Roblox/Roblox.Website/Program.cs`)

1. **Process guard:** Set `REGEX_DEFAULT_MATCH_TIMEOUT = 5s` (`AppDomain.CurrentDomain`).
2. **Configuration load:** Read `appsettings.json` and `game-servers.json`.
3. **Datastores:** `Database.Configure(Postgres)` and `Cache.Configure(Redis)`.
4. **Paths & secrets:** Populate `Roblox.Configuration.*` directories (`Asset`, `Storage`, `Thumbnails`, `GroupIcons`, `Public`, `XmlTemplates`, `JsonData`, `ScriptsData`, `RCCLuaScripts`, `AdminBundle`), URLs (`BaseUrl`, `CdnBaseUrl`), OAuth/HCaptcha keys, and auth tokens (`GameServerAuthorization`, `BotAuthorization`, `RccAuthorization`, `ArbiterAuthorization`).
5. **Runtime singletons:** `GameServerService.Configure(jwtKey)`, `FeatureFlags.StartUpdateFlagTask()`, `StaffFilter.Configure(ownerUserIds)`.
6. **DI & protocol registration:** `AddRazorPages`, `AddRequestDecompression`, `AddControllers` (XML + JSON `JsonStringEnumConverter`), `AddSignalR`, `AddSwaggerGen`, `AddMvc`.
7. **HTTP pipeline & static mounts:** `UseRouting`, static files (`/css`, `/js`, `/UnsecuredContent`, `/images/thumbnails`, `/images/groups`, `/img`).
8. **Ordered middleware chain:**
   1. `UseRobloxSessionMiddleware()` (`PEKOSECURITY` JWT session)
   2. `ThumbnailMiddleware` (on-disk thumbnail serving)
   3. `RobloxLoggingMiddleware`
   4. `UseRobloxPlayerCorsMiddleware()` (auth-dependent CORS)
   5. `UseRobloxCsrfMiddleware()`
   6. `UseApplicationGuardMiddleware()`
   7. `FrontendProxyMiddleware` (proxies web UI routes to Next.js `frontend/`)
   8. `UseExceptionHandler("/error")`
   9. `RenderingHandler.Configure()` + `SessionMiddleware.Configure(jwtSecret)`
   10. `UseTimerMiddleware()` (must be last)
9. **Crypto & background jobs:** `SignService.Setup()` (loads `Keys/PrivateKeyBlob.txt` RSA-1024 + `Keys/PrivateKey2048.pem` RSA-2048), background `AssetsService.FixAssetImagesWithoutMetadata()` and `AvatarService.StartTimerClear3D()`.
10. **Endpoint binding & start:** `MapControllers()`, `MapRazorPages()`, `UseWebSockets()`, `MapHub<MessageRouterHub>("/v1/router/signalr")`, `app.Run()`.

### 2.3 Client Join & Matchmaking State Machine

```mermaid
stateDiagram-v2
    [*] --> WebLaunch: GET /game/get-join-script?placeId=P
    WebLaunch --> ProtocolInvoke: pekora-player:1+launchmode:play+clientversion:V+gameinfo:COOKIE+placelauncherurl:...
    ProtocolInvoke --> AuthNegotiate: GET /Login/Negotiate.ashx?suggest=COOKIE
    AuthNegotiate --> PlaceLauncher: GET /Game/PlaceLauncher.ashx?request=RequestGame|RequestGameJob|CloudEdit
    PlaceLauncher --> Loading: status=Loading (Arbiter /start-game-server spawning RCC)
    Loading --> PlaceLauncher: Client polls PlaceLauncher.ashx
    PlaceLauncher --> Joining: status=Joining + joinScriptUrl=/Game/Join.ashx?jobId=J
    PlaceLauncher --> GameFull: status=GameFull
    PlaceLauncher --> Unauthorized: status=Unauthorized
    PlaceLauncher --> Error: status=Error (unapproved / year=2016)
    Joining --> FetchJoinScript: GET /Game/Join.ashx -> signed JSON (--rbxsig% / --rbxsig2%)
    FetchJoinScript --> ClientTicketAuth: Connect UDP MachineAddress:ServerPort w/ ClientTicket V1..V4
    ClientTicketAuth --> InExperience: RCC /gs/players/report + avatar-fetch + replication
```

- **Feature flags (`Controllers/RobloxApi/FeatureFlagsRoblox.cs`):**
  - Legacy (2017/2018): `GET|POST /Setting/Get/{type}?apiKey=...` (maps GUID API keys to `ClientAppSettings2017.json`, `ClientAppSettings2018.json`, `RCCService2018.json`, etc.).
  - Modern (2019–2021): `GET|POST /v2/settings/application?applicationName=<name>` (allowlisted: `PCDesktopClient`, `PCDesktopClient2019/2021`, `RCCService2019/2020/2021`, `AndroidApp`, `iOSApp`, `PCStudioApp`).
- **UniversalApp config (`Controllers/RobloxApi/UniversalApp.cs`):**
  - `GET /universal-app-configuration/v1/behaviors/app-patch/content` -> `{ SchemeVersion: "1", CanaryUserIds: [], CanaryPercentage: 0 }`.
  - `GET /universal-app-configuration/v1/behaviors/app-policy/content` -> serves `JsonDataDirectory/AppPolicy.json`.
- **Ticket signing (`Roblox.Services/Signer.cs`):**
  - Join script signature: `--rbxsig%<base64-RSA1024-SHA1>%\r\n<json>` (2012–2017) or `--rbxsig2%<base64-RSA2048-SHA1>%\r\n<json>` (2018–2021).
  - ClientTicket versions: V1 (2017, RSA-1024), V2 (2018, RSA-2048, `;2`), V3 (2019, `;3`), V4 (2020–2021, includes `accountAgeDays`, `membership`, `countryCode`, `DisplayName`).

---

## 3. `game-renderer/` + `game-server/` (Render Pipeline, Simulation & Network Tick)

### 3.1 `game-renderer/` Render Pipeline (Bun / TypeScript / `ultimate-express`)

- **Entry (`game-renderer/src/Main.ts`):** Listens on `Config.Ports.Process` (`7832` in `RenderingHandler.cs`), 250 MB body limit, mounts `/player`, `/image`, `/catalog`, `/game`.
- **Scheduling (`Utilities/Libraries/Queue.ts`):** Each controller owns a `QueueBox<Response>` backed by N per-port FIFO `Queue`s (`Config.Ports.RCC.{Player,Place,...}`). `Enqueue()` selects the queue with the fewest pending jobs and drains sequentially per RCC port.
- **Execution (`Controllers/BaseController.ts` -> `RCCService2020`):**
  1. Clones a JSON job template (`scripts/{Avatar,Closeup,Place,Hat,Head,Mesh,MeshPart,Model,Clothing,Decal,Image,BodyPart,Package,AvatarAnimation,AnimationSilhouette}.json`).
  2. Injects `BaseUrl`, `v1.1/avatar-fetch?placeId=0&userId=<id>` (or `/v1/asset?id=<id>`), output format (`"PNG"` or `"OBJ"` for 3D thumbnails), and resolution (`840x840` avatar, `720x720` headshot, `352x352` 3D).
  3. Wraps JSON in SOAP `BatchJob` and POSTs to `RCCService2020`.
  4. Inside RCC (`RCCService2020/internalscripts/thumbnails/Avatar_R15_Action.lua`): sets `ContentProvider:SetBaseUrl`, disables user scripts, creates local player, calls `player:LoadCharacterBlocking()`, applies R15 `KeyframeSequence` Motor6D joint poses + tool `Attachment` welds, and invokes `ThumbnailGenerator:Click(fileExtension, x, y, ...)` returning PNG base64 or a 3D JSON bundle (`{ camera, AABB, files: { "scene.obj", "scene.mtl" } }`).

### 3.2 `game-server/` Process Manager & RCC Simulation/Tick Model

- **Process lifecycle (`game-server/src/controllers/index.ts`):**
  - Spawns one `RCCService.exe -Console -Port <freePort 6001..49999>` (or Docker `start-rcc.sh`) per game server (hard cap: **5** concurrent games).
  - Render pool (`RenderRcc`): recycles RCC workers after `maxRendersBeforeRestart = 100` renders; `Sharp` downscales 4× supersampled renders (`resolutionMultiplier`: `game=4`, `userThumbnail=4`, `userHeadshot=4`, `asset=1`) to PNG compression level 9; tee-shirts composite `TeeShirtTemplate.png` + 250×250 decal in Node.js without RCC.
- **RCC Simulation & Network Boot (`game-server/scripts/gameserver.lua` & `RCCService/gameserver.txt`):**
  1. Wait for `RunService` singleton (`while runService == nil do wait(0.1) end`).
  2. Create `RobloxReplicatedStorage` events (`NewFollower`, `SetDialogInUse`) or load `ServerCoreScripts/ServerSocialScript`.
  3. Configure engine scheduler & network replication:
     - `settings()["Task Scheduler"].PriorityMethod = Enum.PriorityMethod.AccumulatedError`
     - `settings().Network.UseInstancePacketCache = true`
     - `settings().Network.UsePhysicsPacketCache = true`
     - `settings().Network.PhysicsSend = Enum.PhysicsSendMethod.TopNErrors`
     - `settings().Network.ExperimentalPhysicsEnabled = true`
     - `settings().Diagnostics.LuaRamLimit = 0`
  4. Disable place scripts (`scriptContext.ScriptsDisabled = true`), configure `ContentProvider`, `InsertService`, `BadgeService`, `Players` URLs, and enforce `NetworkServer:SetIsPlayerAuthenticationRequired(true)`.
  5. Yield 1 heartbeat (`wait()`), then load place binary: `game:Load(url .. "/asset/?id=" .. placeId)`.
  6. Bind UDP server socket: `ns:Start(port)`.
  7. Re-enable scripts (`scriptContext:SetTimeout(10); scriptContext.ScriptsDisabled = false`) and start physics/simulation step: `game:GetService("RunService"):Run()`.
  8. **Network / Liveness Tick:**
     - Lua coroutine `pollToReportActivity()` POSTs `/gs/ping` every **5 s**; `PlayerAdded`/`PlayerRemoving` POST `/gs/players/report`.
     - `game-server` polls `POST /gs/activity` every **30 s**; if `!isAlive`, sends SOAP `CloseJob`, POSTs `/gs/delete`, and kills the RCC process.

### 3.3 Comparison with KrunkNative's Frame Loop, Physics & Network Tick

- **Client frame loop (`KrunkNative/client/src/main.c` `client_tick`):**
  `html_ui_update()` -> `rt_prewarm_tick()` -> `backend_frame()` -> `app_mode_frame()` -> `glClear()` -> `client_offline_pump()` / `demo_play_pump()` -> `client_tick_net()` -> `client_game_events_tick()` -> `client_tick_game()` (clamped `INPUT_FRAME_MAX_MS = 33.0f`, pointer lock, local prediction, 3D scene/shadow/RT/sky/VFX render) -> `audio_set_rate()` / `sound_events_tick()` / `voice_update()` -> `client_menu_tick()` + HUD ticks -> `html_ui_render_page()` -> `viewer_embed_frame()` -> `html_ui_render_top()`.
- **Server tick (`KrunkNative/server/src/server_core.c` `server_core_tick`):**
  `game_tick(&g_server->game, now, delta)` (deterministic physics + collision + projectiles + AI) -> `ks_server_tick(delta)` (KrunkScript) -> `accounts_tick()` -> `game_captcha_tick()` -> `brain_events_tick()` -> `trade_tick()` -> `net_check_idle_clients()` -> `net_broadcast_states()` -> `demo_rec_tick()` -> `server_transport_flush_all()`.
- **Transport (`KrunkNative/shared/include/knet.h`, `doc/transport.md`):**
  Pure sans-IO UDP protocol (`MTU=1000`, `KNET_KEEPALIVE=0.5s`, `KNET_TIMEOUT=10.0s`, stateless SipHash cookie handshake) with three channels: reliable-ordered byte stream, unreliable sequenced generations (`STATE`), and redundant-history frames (`INPUT`, `PING`/`PONG`). Rides natively over UDP (`net_udp.c`), or in browsers over WebRTC (`net_rtc.c`), WebTransport (`net_wt.c`), holyWisp 0-byte raw UDP `/knet/` (`net_wisp.c`), or WebSocket (`net_web.c`).

---

## 4. `frontend/` + `api/` (Host Site & Persistence Layer)

### 4.1 `frontend/` (Next.js Web Shell)

- **Root shell (`frontend/pages/_app.js`):** React/Next.js app wrapping pages in nested context stores: `AuthenticationStore` -> (`LoginModalStore` -> `NavigationStore` -> `Navbar`) + `GlobalAlert` + `FeedbackStore` -> `MainWrapper` -> `ThumbnailStore` -> `<Component />` + `<Chat />` + `Footer`.
- **Player launch flow (`frontend/services/games.js`):**
  - `launchGame({ placeId })` calls `GET /game/get-join-script?placeId=<id>` (or `launchGameFromJobId` -> `/game/get-join-script-fromjobid`), receives `{ prefix: "pekora-player", joinScriptUrl: ":1+launchmode:play+..." }`, and clicks an ephemeral `<a>` tag to invoke the native protocol handler.
  - On mobile WebViews (`ROBLOX Android App` / `ROBLOX iOS App`), redirects directly to `games/start?placeid=<id>`.
  - `frontend/components/thumbnail3D.js` renders 3D avatar previews from `game-renderer`'s OBJ/MTL/texture output.
- **Routing integration:** `Roblox.Website` fronts `frontend/` via `FrontendProxyMiddleware`, mapping `/apisite/{subdomain}{path}` to internal ASP.NET controllers.

### 4.2 `api/` & `AssetValidationServiceV2/`

- **`api/`:** Legacy Node.js / Knex migration repository (`knexfile.js`, `migrations/*.js` — 60+ PostgreSQL schema migrations defining `users`, `avatars`, `assets`, `asset_media`, `datastores`, `friends`, `trades`, `forums`, `chat`, `badges`, `headshots`, `bans`, `outfits`, etc.) plus `public/` static web assets.
- **`AssetValidationServiceV2/` (`main.go`, `validate/validate.go`):** Go Fiber HTTP server on `:4300` (30 MiB body limit, semaphore cap of 5 concurrent validations) exposing `POST /api/v1/validate-{place,item,animation,model}` returning `{ "isValid": bool }`.

---

## 5. Asset Pipeline Comparison

| Stage | Pekora (`pekora-latest-src`) | Real Roblox WebClient WASM + holyWisp (`docs/roblox-universalapp-architecture.md`, `docs/rcc-rooms.md`) | KrunkNative (`/home/dev/src/KrunkNative/`) |
|---|---|---|---|
| **Manifest / Discovery** | None upfront; RCC & client resolve `rbxassetid://<id>` lazily via `ContentProvider:SetBaseUrl()` -> `GET /v1/asset/?id=<id>` or batch `POST /v1/assets/batch`. | `WebClient.metadata.json` (2,862 static VFS paths) registered via `rbx_fs_register_asset(path, size)`; `UniversalAppPatchConfig_fcache.json` + `InExperience_fcache.rbxm` (14.3 MB Zstd RBXM, 36,964 instances / 34,225 Luau `ModuleScript`s). | `content` manifest in `assets_path()` (`client/src/asset_fetch_client.c`, `client/src/net/asset_fetch.c`) + community `user-assets/<id>/` + ZIP `mod_pack.c`. |
| **Fetch & Fallback** | `Asset.cs` checks local Postgres + disk (`AssetDirectory`), falls back to upstream Roblox via `RobloxAssetService.GetAssetById` (HTTP 302 redirect), and caches negative lookups in Redis (`InvalidAssetIdForConversionV1:<id>`). | Optional 20-way prefetch if `FFlagWasmPrefetchAllAssets="true"`, otherwise on-demand `js_fetch_file` + OPFS cache (`__asyncjs__rbx_opfs_*`, `rbx_opfs_read_sync_if_cached`). | Background HTTP worker (`asset_fetch_start`) writes atomically (`kn_fs_write_atomic`); web build drains `Module.knArrivals` time-sliced (`<= 4` uploads & `<= 4.0 ms`/frame). |
| **Scene / VFS Mounting** | RCC `game:Load("/asset/?id=P")` parses `.rbxl`/`.rbxm` into DataModel; TeeShirt/Shirt/Pants return dynamic XML wrappers (`ContentFormatters`); `507766388`/`507766666` override to `FixJitter/*.rbxm`. | `rbx_fs_set_base_url` + `rbx_fs_preload_asset` + `rbx_fs_add_file("/appData/LocalStorage/appStorage.json")`; `InExperience.rbxm` mounts under `PatchRoot/DataModelInstances/{CorePackages,CoreGui}` and `PatchRoot/CoreScripts/`. On join, holyWisp `rcc_rooms` loads `schema.json` + replays `template.replay` + injects Zstd `ba 16 04` join batch. | `loaders.c` creates immediate GPU placeholders; on arrival `asset_fetch_client_frame()` hot-swaps in place via `texture_cache_reload`, `geometry_cache_reload`, `gltf_model_forget`, `user_asset_arrived`, `audio_reload` without blocking the frame loop. |
| **Upload Validation** | `AssetValidationServiceV2` (Go Fiber `:4300`) validates RBXL/RBXM/mesh/animation before DB commit. | holyWisp `POST /rcc/places` validates `.rbxl`/`.rbxm` via `hw_rcc_place_load()` (max 64 MiB) before atomic publish. | `shared/src/map_validate.c` validates map JSON before server load/publish. |

---

## 6. Pekora / RCCService -> KrunkNative Mapping Table

| Pekora / RCCService Concept | Target KrunkNative Module (Exact Path) | Status / Gap Analysis |
|---|---|---|
| **Process Bootstrap & Window / GL Context** (`RobloxPlayer` / `WasmPlayer.js` + `WebClient.js`) | `/home/dev/src/KrunkNative/client/src/main.c`<br>`/home/dev/src/KrunkNative/client/src/app_window.c`<br>`/home/dev/src/KrunkNative/client/src/headless.c`<br>`/home/dev/src/KrunkNative/platform/web/hot-loader.js` | **Ready.** Supports native GL 4.5 / ANGLE ES 3.0, `--headless` EGL pbuffer (ideal for parity capture), and Emscripten WebGL2. |
| **UniversalApp / In-Experience UI & WebView** (`frontend/`, `UniversalApp`, `CoreGui`, `BrowserService`) | `/home/dev/src/KrunkNative/client/src/html/html_ui.c`<br>`/home/dev/src/KrunkNative/client/src/html/engine/` (Lexbor + FreeType + GL)<br>`/home/dev/src/KrunkNative/client/src/html/web_dom.c`<br>`/home/dev/src/KrunkNative/client/src/ui/` | **Partial / Gap:** HTML/CSS UI engine and `web_dom.c` exist, but **no Roblox `ScreenGui` / `BillboardGui` / `SurfaceGui` / UDim2 layout tree** exists. Needs a `rbx_gui` adapter translating Roblox GUI instances onto `html_dom.h` or direct 2D GL quads. |
| **Client Settings / Feature Flags** (`FeatureFlagsRoblox.cs`, `ClientSettings.json`) | `/home/dev/src/KrunkNative/client/include/client_settings.h`<br>`/home/dev/src/KrunkNative/shared/src/game_config.c`<br>`/home/dev/src/KrunkNative/services/common/src/config.c` | **Gap:** KrunkNative stores flat client settings (`knSettings`), not a 22k-key `FFlag`/`DFFlag`/`FInt`/`FString` registry with HTTP `/v2/settings/application` fetch. Needs a lightweight `rbx_fflags` hash table. |
| **Auth / Session / Join Ticket** (`SessionMiddleware`, `PlaceLauncherService`, `Signer.cs` V1–V4) | `/home/dev/src/KrunkNative/client/src/net/backend_native.c`<br>`/home/dev/src/KrunkNative/client/src/net/backend_web.c`<br>`/home/dev/src/KrunkNative/shared/src/auth_join.c`<br>`/home/dev/src/KrunkNative/services/brain/v10_account.c` | **Gap:** Needs a Pekora/Roblox join adapter (`PlaceLauncher.ashx` -> `Join.ashx` / holyWisp `POST /rcc/rooms/<id>/join` ticket exchange) and `--rbxsig`/`--rbxsig2` signature verifier (or holyWisp HMAC-SHA256 room ticket pass-through). |
| **Game Transport (UDP / WebTransport / WebSocket)** (`NetworkServer`, `wt-relay`, `rcc_rooms`) | `/home/dev/src/KrunkNative/shared/src/knet.c`<br>`/home/dev/src/KrunkNative/client/src/net/net_udp.c`<br>`/home/dev/src/KrunkNative/client/src/net/net_wt.c`<br>`/home/dev/src/KrunkNative/client/src/net/net_wisp.c`<br>`/home/dev/src/KrunkNative/client/src/net/net_web.c` | **Strong base + Gap:** `net_wisp.c` already speaks holyWisp WebTransport/WebSocket raw UDP, and `knet.c` handles reliable/unreliable/redundant datagrams. **Gap:** Needs a Roblox `wt-relay` / RakNet replication codec (`0x01..0x07` stream framing + `ba 16 04` Zstd join batch + `schema.json` bitstream decoder) ported from holyWisp's `src/apps/rcc_rooms.c`. |
| **Control-Plane WebSocket & MessagingService** (`game-server/src/server.ts`, `MessageRouterHub.cs`) | `/home/dev/src/KrunkNative/services/common/src/ws.c`<br>`/home/dev/src/KrunkNative/services/common/src/ws_frame.c`<br>`/home/dev/src/KrunkNative/services/brain/internal_ws.c`<br>`/home/dev/src/KrunkNative/client/src/net/krunker_ws.c` | **Ready for transport; Gap for protocol:** `knsvc/ws.h` and `krunker_ws.c` provide full RFC 6455 WS client/server. SignalR JSON framing (`\x1e` record separator) and Pekora `{command,args,id}` RPC are trivial to layer on top. |
| **3D Scene Graph, Lighting, Sky, Shadows, Materials** (`RCCService` renderer, `Lighting`, `Sky`, `BasePart`) | `/home/dev/src/KrunkNative/client/src/scene.c`<br>`/home/dev/src/KrunkNative/client/src/mesh.c`<br>`/home/dev/src/KrunkNative/client/src/shader.c`<br>`/home/dev/src/KrunkNative/client/src/shadow.c`<br>`/home/dev/src/KrunkNative/client/src/sky.c`<br>`/home/dev/src/KrunkNative/client/src/sky_physical.c`<br>`/home/dev/src/KrunkNative/client/src/map_environment.c`<br>`/home/dev/src/KrunkNative/client/src/env_map.c` | **Strong base + Gap:** KrunkNative has PBR/GLB reflections, physical sky, sun shadows, fog, and even CPU/GPU ray tracing (`client/src/rt/`). **Gap:** Needs Roblox `DataModel` -> `Scene` bridge (Part/Wedge/Sphere/Cylinder/MeshPart/SpecialMesh/Decal/SurfaceAppearance/Lighting CFrame + BrickColor/Color3 + studs/material mapping). |
| **Avatar Rigging & Animation** (`R6`/`R15`, `Motor6D`, `KeyframeSequence`, `Avatar_R15_Action.lua`) | `/home/dev/src/KrunkNative/client/src/player_mesh.c`<br>`/home/dev/src/KrunkNative/client/src/player_pose_render.c`<br>`/home/dev/src/KrunkNative/shared/src/player_anim.c`<br>`/home/dev/src/KrunkNative/shared/src/player_pose.c`<br>`/home/dev/src/KrunkNative/client/src/gltf.c` | **Gap:** KrunkNative animates Krunker's blocky rig + GLTF skeletal meshes. **Needs new work:** R6 (6-part) and R15 (15-part) `Motor6D` hierarchy solver, `Accessory`/`Attachment` welder, `Shirt`/`Pants`/`TeeShirt` texture compositor, and Roblox `KeyframeSequence` evaluator. |
| **Asset Fetch, Caching & VFS** (`Asset.cs`, `WebClient.metadata.json`, OPFS, `InExperience_fcache.rbxm`) | `/home/dev/src/KrunkNative/client/src/asset_fetch_client.c`<br>`/home/dev/src/KrunkNative/client/src/net/asset_fetch.c`<br>`/home/dev/src/KrunkNative/client/src/loaders.c`<br>`/home/dev/src/KrunkNative/client/src/mod_pack.c`<br>`/home/dev/src/KrunkNative/client/src/zip_read.c` | **Gap:** Needs **RBXM/RBXL binary & XML parser** (with Zstd chunk decompression, matching holyWisp `hw_rcc_place_load`), **Roblox Mesh v1–v5 decoder** (in addition to `fast_obj.c` / `gltf.c`), and an `rbxasset://` + `rbxassetid://` VFS resolver over `WebClient.metadata.json` / OPFS. |
| **Scripting VM** (`ScriptContext`, Luau `LocalScript` / `ModuleScript` / `CoreScripts`) | `/home/dev/src/KrunkNative/shared/src/ks/` (KrunkScript VM)<br>`/home/dev/src/KrunkNative/client/src/ks/ks_client_host.c`<br>`/home/dev/src/KrunkNative/server/src/ks_server_host.c` | **Major Gap:** KrunkNative runs KrunkScript (`ks`), not Luau. Running real `InExperience_fcache.rbxm` (34,225 compiled Luau `ModuleScript`s) or place `LocalScript`s requires embedding **Luau** (or a C-bridged Luau VM; see holyWisp `docs/luau-runtime.md`) bound to a `DataModel`/`Instance`/`RunService`/`UserInputService` API. |
| **Physics & Simulation Step** (`RunService:Run()`, `Workspace`, `Humanoid`) | `/home/dev/src/KrunkNative/shared/src/game.c`<br>`/home/dev/src/KrunkNative/shared/src/player.c`<br>`/home/dev/src/KrunkNative/shared/src/collision_tri.c`<br>`/home/dev/src/KrunkNative/shared/src/map_spatial.c`<br>`/home/dev/src/KrunkNative/server/src/server_core.c` | **Partial / Gap:** KrunkNative has deterministic AABB/triangle collision and spatial hashing (`map_spatial.c`). **Gap:** Needs Roblox `Humanoid` state machine (Jump/Climb/Swim/Seated/Ragdoll) and rigid-body `BasePart` solver (`Anchored=false`, `AssemblyLinearVelocity`, `Weld`/`Motor6D` assemblies). |
| **Audio & Voice** (`fmod.dll`, `Sound`, `Voice.cs`) | `/home/dev/src/KrunkNative/client/src/audio.c` (miniaudio)<br>`/home/dev/src/KrunkNative/client/src/sound_events.c`<br>`/home/dev/src/KrunkNative/client/src/voice.c` (Opus) | **Ready.** `audio.c` supports 3D positional audio and dynamic rate; add OGG/MP3/WAV decode hooks for `rbxassetid://` sound IDs. |
| **Offline / Thumbnail Renderer** (`game-renderer/`, `RCCService2020`) | `/home/dev/src/KrunkNative/client/src/headless.c`<br>`/home/dev/src/KrunkNative/client/src/debug_capture.c`<br>`/home/dev/src/KrunkNative/client/src/png_write.c`<br>`/home/dev/src/KrunkNative/client/src/viewer/` | **Ready.** `--headless` EGL pbuffer + `png_write.c` + `viewer/` 3D showcase can replace `RCCService2020` thumbnail workers once RBXM/R15 loaders land. |
| **Backend Services (Accounts, Economy, Matchmaker, DB)** (`Roblox.Services`, `api/`) | `/home/dev/src/KrunkNative/services/brain/` (`v10_account.c`, `finder.c`, `avatar.c`, `db_economy.c`, `db_social.c`)<br>`/home/dev/src/KrunkNative/services/common/` (`http.c`, `store_postgres.c`, `redis.c`, `migrate.c`) | **Ready** for standalone backend use; in holyWisp deployments, holyWisp's `roblox_api_compat.c` + `rcc_rooms.c` already own the Roblox HTTP/WS API surface. |

---

## 7. Boot Phase Contract (Frame-Parity Eligibility)

To pass `scripts/krunk-release-gate.sh` (`docs/krunk-experimental-build.md`) and `tools/krunk-frame-parity/phase_trace.mjs` (**100% phase match: `missing=0`, `misordered=0`, `extra=0`**) before pixel-exact frame diffing (`diff_frames.mjs`), the experimental KrunkNative client **MUST** emit and execute the following **12 ordered boot phases** cleanly and deterministically:

| # | Phase ID | Canonical Trigger / Milestone | Reference Source (`WebClient.wasm` / Pekora) | KrunkNative Implementation Hook |
|---|---|---|---|---|
| **1** | `boot:host_config` | Host config & channel/version resolved (`engineBase`, `baseUrl`, `placeId?`, `experimental=1`) | `WasmLoader.js` -> `window.__wasmLoaderContext` | `main.c` (`client_resolve_flavor`, `parse_startup_args`, `backend_parse_args`) |
| **2** | `boot:session_lock` | Single-tab / single-instance mutex acquired, crash handler & PRNG seeded | `WasmPlayer.js` `navigator.locks("roblox-webclient-active")` | `main.c` (`crash_report_init`, `pcg32_srandom`) + web lock shim |
| **3** | `boot:settings_fflags` | Application settings / FFlags fetched & applied (`v2/settings/application` / `ClientSettings.json`) | `WasmPlayer.js` `set_preloaded_flags()` / `FeatureFlagsRoblox.cs` | `client_settings_startup` + new `rbx_fflags_load()` |
| **4** | `boot:auth_session` | User session & locale verified (`users/v1/users/authenticated` + `appStorage.json` / `Negotiate.ashx`) | `WasmPlayer.js` auth check + `set_account_locales()` | `backend_startup()` + `rbx_auth_verify()` |
| **5** | `boot:gfx_context` | Window / canvas + GL/WebGL2 context created, core shaders prewarmed, FreeType initialized | `createWebClient()` WebGL2 init + `/shaders/shaders_glsles3_web.pack` | `main.c` (`headless_glfw_init`, `glfwCreateWindow`, `kn_gl_load`, `prewarm_core_shaders`, `FT_Init_FreeType`) |
| **6** | `boot:vfs_mount` | Static asset manifest registered (`WebClient.metadata.json` / `assets_path()`) + persistent cache ready (OPFS / disk) | `rbx_fs_set_base_url` + `rbx_fs_register_asset` (2,862 entries) + OPFS | `asset_fetch_client_init()` + `mod_pack_set_hooks()` + `rbx_vfs_mount()` |
| **7** | `boot:ui_shell_ready` | UI shell / CorePackages / OTA patch mounted (`InExperience_fcache.rbxm` / `ui/index.html`) and first DOM layout ready | `PatchRoot/DataModelInstances/CorePackages` + `CoreGui` + `html_ui_is_ready()` | `html_ui_init()` -> `html_ui_page_ready()` + `rbx_patch_mount()` |
| **8** | `boot:audio_input_ready` | Audio device initialized, input/gamepad/pointer-lock/resize callbacks bound | `audio-processor-fast.js` + DOM input/ResizeObserver hooks | `audio_init()`, `gamepad_init()`, GLFW input callbacks |
| **9** | `boot:join_negotiate` | Place/room resolved & join ticket minted (`PlaceLauncher.ashx` + `Join.ashx` or `POST /rcc/rooms/<id>/join`) | `PlaceLauncherService` (`Loading -> Joining`) / `rcc_rooms` `/join` | `net_join.c` / `rbx_join_negotiate()` |
| **10** | `boot:transport_connected` | Game transport handshake complete (`wt-relay` `{"t":"ready"}` / `knet` `ACCEPT` / RakNet) & bulk/keepalive channels open | `rbx_wasm_rna_*` / `rcc_rooms` `HW_RCC_T_OPEN` | `net_wisp.c` / `net_wt.c` / `net_udp.c` (`NET_STATUS_CONNECTED`) |
| **11** | `boot:datamodel_replicated` | `template.replay` + Zstd `ba 16 04` join batch + `ba dd` service props applied into `DataModel` / `Scene`, place scripts enabled | `rcc_rooms` bulk channel replay / `gameserver.lua` `game:Load()` + `ScriptsDisabled=false` | `client_load_map()` + `rbx_replicate_join_batch()` + `scene_warm` |
| **12** | `boot:first_frame_interactive` | Simulation running (`RunService:Run()`), default loading screen dismissed after 2 rendered frames, interactive loop active | `window.__onDefaultLoadingScreenRemoved()` (2 `rAF`s) / `DFFlagLuaAppInteractiveSignalFireOnce` | `client_tick()` -> `client_tick_game()` -> 2nd presented frame (`g_frames_presented >= 2`) |

### Parity Harness Integration Notes
- **Deterministic phase capture:** Each phase boundary emits a structured trace event `{ phase, seq, tsMs }` consumed by `tools/krunk-frame-parity/phase_trace.mjs`.
- **Frame capture points:** `capture_krunk.mjs` (running KrunkNative in `--headless` or WebGL2 mode) and `capture_wasm.mjs` capture PNG frames at phases `7` (`boot:ui_shell_ready`), `11` (`boot:datamodel_replicated`), and `12` (`boot:first_frame_interactive`) for `diff_frames.mjs` pixel-exact verification.
- **Zero-regression boundary:** Phases `1–12` execute strictly behind `?experimental=1` (`window.__ROBLOX_EXPERIMENTAL__`), leaving the production `WebClient.wasm` path on `https://roblox.fracit.al` completely untouched.
