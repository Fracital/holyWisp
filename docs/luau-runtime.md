# Luau Script Runtime (`src/engine/luau_upstream/`, `src/engine/luau_bridge.cpp`, `src/engine/luau_vm.{h,c}`, `src/engine/luau_roblox_api.{h,c}`)

Sandboxed, deterministic Luau runtime and 2006-2026 Roblox API surface for holyWisp's game engine.

## Architecture: Roblox Upstream Luau + C11 `extern "C"` Bridge

By default (`-DHW_WITH_LUAU_UPSTREAM=ON`, enabled automatically when a C++17 compiler is present),
holyWisp compiles and runs scripts directly on **Roblox's open-source Luau (`luau-lang/luau`)**:

- **Vendored upstream commit SHA**: `658989e5a686c2983fc47bbf28c20a4733aef232`
- **Vendored layout (`src/engine/luau_upstream/`, ~2.8 MiB)**: `Common/`, `Ast/`, `Bytecode/`,
  `Compiler/`, `VM/`, and `LICENSE` (MIT).
- **CMake isolation**: `holywisp-luau-upstream` (C++17) and `holywisp-luau` (`src/engine/luau_bridge.cpp`,
  C++17 with `-Wall -Wextra -Werror`) link into `holywisp-server` without altering the strict C11
  `-Werror` flags on any `.c` file in holyWisp.
- **Unchanged C11 public API (`src/engine/luau_vm.h`)**: `src/engine/luau_bridge.cpp` implements
  every `hw_luau_*` symbol via `extern "C"`, compiling source with `Luau::compile()` into native
  Luau bytecode (`hw_luau_program`) and executing on a real `lua_State`.
- **Clean C11 fallback (`-DHW_WITH_LUAU_UPSTREAM=OFF`)**: when built without C++, `holywisp-server`
  falls back cleanly to the in-tree C11 Luau-subset interpreter in `src/engine/luau_vm.c`.

## Full Luau Language Features

With `HW_WITH_LUAU_UPSTREAM=ON`, scripts get full upstream Luau semantics:
- Native Luau bytecode compilation (`Luau::compile()`), full type annotation syntax (`local x: number = 1`,
  `type Foo = { ... }`, `expr :: Type`), string interpolation (`` `v={x}` ``), `continue`,
  compound assignments (`+=`, `-=`, `*=`, `/=`, `%=`, `^=`, `..=`), `if ... then ... else ...`
  expressions, generalized iteration (`for k, v in tbl do`), `bit32`, `utf8`, `buffer`, `vector`,
  and full `string` pattern matching.

## Sandbox Guarantees

Archived place scripts are untrusted input. Both the upstream Luau bridge and the C11 fallback enforce:

1. **Zero host/OS/IO/module access**: only safe standard libraries are opened (`base`, `coroutine`,
   `table`, `string`, `math`, `bit32`, `utf8`, `buffer`, `vector`). `os`, `io`, `require`, `dofile`,
   `loadfile`, `load`, `loadstring`, `debug`, `package`, `collectgarbage`, `getfenv`, and `setfenv`
   are never registered (`nil`). `HttpService:GetAsync` / `PostAsync` / `RequestAsync` error in the
   sandbox.
2. **Read-only standard libraries**: `luaL_sandbox(L)` freezes all builtin library tables and
   metatables, while `luaL_sandboxthread(L)` gives each VM its own writable global overlay.
3. **Hard CPU-step budget (`step_budget`)**: `lua_callbacks(L)->interrupt` counts VM safepoints
   (loop back-edges, calls, pattern steps) and aborts with `HW_LUAU_ERR_STEP_BUDGET` once
   `steps_used > step_budget` (default `100,000`).
4. **Hard memory cap (`mem_limit`)**: `lua_newstate` uses a tracked `lua_Alloc` enforcing
   `mem_limit` (default `2 MiB`) and returning `HW_LUAU_ERR_OOM` cleanly on exhaustion.
5. **Non-swallowable sandbox limits**: custom `pcall` / `xpcall` / `ypcall` wrappers propagate
   `HW_LUAU_ERR_STEP_BUDGET` and `HW_LUAU_ERR_OOM` immediately so scripts cannot catch and ignore
   CPU or memory termination.
6. **Stack-overflow & syntax-error isolation**: infinite recursion returns `HW_LUAU_ERR_DEPTH`;
   syntax errors return `HW_LUAU_ERR_SYNTAX` non-fatally.

## Determinism

- **No wall clock**: zero `clock_gettime`, `time()`, or `gettimeofday` calls in the runtime.
- **Tick-driven simulation**: `hw_luau_roblox_tick(vm, tick, dt)` sets `sim_time = tick * dt`,
  which drives `time()`, `tick()`, `elapsedTime()`, `workspace.DistributedGameTime`, `task.delay`,
  `Debris:AddItem`, and `TweenService`.
- **Deterministic PRNG & GUIDs**: `math.random` / `math.randomseed` use a per-VM `xorshift64*`
  seeded from `cfg.rng_seed` (`HW_LUAU_DEFAULT_SEED`), and `HttpService:GenerateGUID` uses a
  deterministic per-VM sequence.

## 2006-2026 Roblox API Surface (`src/engine/luau_roblox_api.{h,c}`)

Registered via `hw_luau_roblox_register(vm)`:

- **Legacy 2006-2017**: `Game`/`game`, `Workspace`/`workspace`, `ypcall`, `LoadLibrary`
  (`RbxUtility` with `Create`/`CreateSignal`/`EncodeJSON`/`DecodeJSON`, `RbxGui`, `RbxStamper`),
  `wait`/`Wait`, `spawn`/`Spawn`, `delay`/`Delay`, `elapsedTime`/`ElapsedTime`, `Version`/`version`,
  `settings`/`UserSettings`, camelCase & PascalCase `Instance` methods (`children`/`GetChildren`,
  `remove`/`Remove`, `Destroy`, `clone`/`Clone`, `findFirstChild`/`FindFirstChild`,
  `FindFirstChildOfClass`, `FindFirstChildWhichIsA`, `WaitForChild`, `GetDescendants`, `IsA`/`isA`,
  `IsDescendantOf`, `ClearAllChildren`, `GetFullName`), `Model` (`makeJoints`/`MakeJoints`,
  `breakJoints`/`BreakJoints`, `MoveTo`, `GetPrimaryPartCFrame`, `SetPrimaryPartCFrame`, `PivotTo`,
  `GetPivot`), lowercase signal `:connect()` / `:disconnect()`, `BodyVelocity`, `BodyPosition`,
  `BodyGyro`, `BodyForce`, `BodyThrust`, `RocketPropulsion`, `HopperBin`, `Tool`, `Hint`, `Message`,
  `Humanoid` (`TakeDamage`, `Died`, `HealthChanged`), `Seat`, `VehicleSeat`, `ClickDetector`,
  `ProximityPrompt`, `BindableEvent`, `BindableFunction`, `RemoteEvent`, `RemoteFunction`,
  `ValueBase` (`IntValue`, `NumberValue`, `StringValue`, `BoolValue`, `ObjectValue`, `CFrameValue`,
  `Vector3Value`, `Color3Value`, `BrickColorValue`).
- **Modern Services**: `Players`, `Workspace` (with `Terrain`), `ReplicatedStorage`,
  `ReplicatedFirst`, `ServerStorage`, `ServerScriptService`, `StarterGui`, `StarterPack`,
  `StarterPlayer`, `Lighting`, `SoundService`, `Debris`, `RunService` (`Heartbeat`, `Stepped`,
  `RenderStepped`, `IsServer`, `IsClient`), `TweenService`, `CollectionService` (`AddTag`,
  `RemoveTag`, `HasTag`, `GetTagged`), `DataStoreService` (per-VM in-memory mock with `GetAsync`,
  `SetAsync`, `UpdateAsync`, `IncrementAsync`, `RemoveAsync`), `PhysicsService`,
  `MarketplaceService`, `BadgeService`, `TeleportService`, `PathfindingService`, `HttpService`
  (`JSONEncode`, `JSONDecode`, `GenerateGUID`, sandboxed outbound HTTP), `Teams`, `Chat`,
  `TextService`, `UserInputService`, `ContextActionService`, `GuiService`, `Stats`.
- **Datatypes & Enums**: `Vector2`, `Vector3`, `CFrame`, `Color3`, `BrickColor`, `UDim`, `UDim2`,
  `Rect`, `Ray`, `Region3`, `NumberRange`, `NumberSequence`, `NumberSequenceKeypoint`,
  `ColorSequence`, `ColorSequenceKeypoint`, `TweenInfo`, `RaycastParams`, `OverlapParams`,
  `GetAttribute`/`SetAttribute`/`GetAttributes`, and `Enum.*` (`Material`, `PartType`, `SurfaceType`,
  `EasingStyle`, `EasingDirection`, `HumanoidStateType`, `HumanoidRigType`, `KeyCode`,
  `UserInputType`, `RaycastFilterType`, `NormalId`, `Axis`, `Font`, `BinType`, `ChatColor`,
  `PathStatus`, `PlaybackState`, plus dynamic fallback).
