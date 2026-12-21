# Legacy Roblox Client Playback (`engine/legacy_client`)

The `src/engine/legacy_client.{h,c}` module provides era-aware playback for archived classic Roblox
places (2006–2013+) using extracted era clients (e.g. `archive.org` item `ROBLOX20072013`), plus a
native script-extraction fallback that executes place scripts directly inside holyWisp's sandboxed
Luau VM (`src/engine/luau_vm.h`) and deterministic physics engine (`src/engine/physics.h`).

## Era Table & Compatibility Matrix

`hw_legacy_version_parse()` extracts dotted version tuples (`major.minor.patch[.build]`) and/or
4-digit years (`2004..2029`) from build directories and archives (for example
`August 18 2007 (0.3.488.0).zip`, `0.3.503.0-whole.elling.7z`, `RobloxPlayerBeta-0.130.0.0`).

| Era Enum | Era Name | Client Version Range | Place Years | Typical Place Indicators | Compatible Place Eras |
| --- | --- | --- | --- | --- | --- |
| `HW_LEGACY_ERA_2006_2007` | `2006-2007` | `0.3.0.0` – `0.3.599.x` | 2006–2007 | `PlaceVersion` 2006–2007, `RobloxPlaceId < 100,000`, `HopperBin` / `Hint` / `Message` | `2006-2007` (exact) |
| `HW_LEGACY_ERA_2008_2009` | `2008-2009` | `0.3.600.0` – `0.3.999.x` | 2008–2009 | `PlaceVersion` 2008–2009, `RobloxPlaceId < 2,000,000`, classic Lua APIs | `2008-2009` (exact), `2006-2007` (warn) |
| `HW_LEGACY_ERA_2010_2011` | `2010-2011` | `0.4.0.0` – `0.69.x.x` | 2010–2011 | `PlaceVersion` 2010–2011, `RobloxPlaceId < 20,000,000`, Terrain v1 | `2010-2011` (exact), `2008-2009` (warn) |
| `HW_LEGACY_ERA_2012_2013` | `2012-2013` | `0.70.0.0` – `0.140.x.x` | 2012–2013 | `PlaceVersion` 2012–2013, `RobloxPlaceId < 140,000,000`, binary `.rbxl`, `RemoteEvent`, `ModuleScript` | `2012-2013` (exact), `2010-2011` (warn) |
| `HW_LEGACY_ERA_2014_PLUS` | `2014+` | `0.141.0.0+` / `1.x+` | 2014+ | `PlaceVersion >= 2014`, `RobloxPlaceId >= 140,000,000`, `MeshPart`, `StarterPlayer`, `task.wait` | `2014+` (exact), `2012-2013` (warn) |

### Validation Rules (`hw_legacy_client_validate_place`)

- **`HW_LEGACY_COMPAT_EXACT`**: place era equals client era.
- **`HW_LEGACY_COMPAT_WARN`**: client is exactly one era newer than the place (forward-compatible
  within adjacent eras, e.g. a 2008–2009 place on a 2010–2011 client).
- **`HW_LEGACY_COMPAT_MISMATCH`**: era gap is 2 or more (e.g. a 2007 place on a 2013 client), or
  the client is older than the place (e.g. a 2013 place on a 2007 client). `hw_legacy_client_launch`
  refuses to launch on `HW_LEGACY_COMPAT_MISMATCH` unless `opts.allow_era_mismatch = 1`, and sets
  `res.fallback_recommended = 1`.
- **`HW_LEGACY_COMPAT_UNKNOWN`**: either the place or client build lacks era metadata.

## Isolated Sandbox Layout

Every call to `hw_legacy_client_launch()` creates a fresh per-launch temporary directory under
`/tmp/holywisp-legacy-<pid>-<seq>` with mode `0700` and removes it recursively after the process
exits (unless `opts.keep_sandbox = 1`). Removal enforces a hard prefix check requiring
`/tmp/holywisp-legacy-` and rejecting `..`.

```text
/tmp/holywisp-legacy-<pid>-<seq>/
├── client/                              # Read-only staged copy of client_dir
│   ├── AppSettings.xml                  # Generated offline config (BaseUrl=http://127.0.0.1:0/)
│   ├── RobloxPlayer.exe / roblox-client
│   └── *.dll, *.pak, *.dat, content/
├── place/
│   └── <place-file>.rbxl                # Mode 0400 copy of the archived place
├── AppData/
│   ├── Local/
│   │   └── Roblox/
│   │       ├── Versions/
│   │       ├── logs/                    # Scanned for join-stage markers on exit
│   │       └── GlobalBasicSettings_13.xml
│   └── Roaming/
├── home/                                # Child HOME (never touches host $HOME)
├── tmp/                                 # Child TMPDIR
└── wine/                                # Isolated WINEPREFIX (never touches host ~/.wine)
```

### Offline & Network Isolation

By default (`opts.offline_only = 1`), the sandbox blocks outbound network access at three layers:

1. **Client config (`AppSettings.xml`)**: sets `<BaseUrl>http://127.0.0.1:0/</BaseUrl>`,
   `<OfflineMode>true</OfflineMode>`, and `<DisableNetwork>true</DisableNetwork>` so legacy clients
   never contact `roblox.com` or external CDNs.
2. **Linux network namespace (`CLONE_NEWUSER | CLONE_NEWNET`)**: on Linux, the forked child calls
   `unshare(CLONE_NEWUSER | CLONE_NEWNET)` and `prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)` before
   `execve()`. When unprivileged user namespaces are enabled on the host, the child runs in an
   empty network namespace with no external interfaces and no routes (`res.used_netns = 1`).
3. **Scrubbed environment**: the child inherits only sandbox-scoped variables (`HOME`, `USERPROFILE`,
   `LOCALAPPDATA`, `APPDATA`, `TMPDIR`, `WINEPREFIX`, `ROBLOX_OFFLINE=1`,
   `http_proxy=http://127.0.0.1:0`, `https_proxy=http://127.0.0.1:0`, `NO_PROXY=`), preventing
   accidental writes to any real host Roblox install or proxy bypass.

## Launch Procedure

1. **Discover builds**: call `hw_legacy_client_find_build(root)` to walk a client archive/build
   tree and obtain builds sorted in ascending version order. Select the era-appropriate build with
   `hw_legacy_build_list_pick_for_era(list, place_era)`.
2. **Initialize handle**: call `hw_legacy_client_init(&c, place_path, client_dir, err, sizeof(err))`.
   Binary `.rbxl`/`.rbxm` places are parsed via `hw_rcc_place_load()`; legacy XML `.rbxl` places
   are accepted cleanly with `c.has_place = 0`.
3. **Index client assets**: call `hw_legacy_client_scan_assets(&c)` to recursively enumerate all
   `*.dll`, `*.pak`, `*.xml`, and `*.dat` files with byte size and `mtime`, queryable in
   `O(log n)` via `hw_legacy_asset_index_find(&c.assets, name)`.
4. **Validate era**: call `hw_legacy_client_validate_place(&c, &val)`.
5. **Launch in sandbox**: call `hw_legacy_client_launch(&c, &opts, &res)`. The parent collects
   rolling `4 KiB` tails of `stdout` and `stderr` under `opts.timeout_ms`, detects whether the
   client reached the join stage (`NetworkClient`, `Replicator`, `Connection accepted`,
   `JoinScript`, `GameJoin`, `Loading place`, or `stage=join` in stdout/stderr/logs), and cleans
   up `/tmp/holywisp-legacy-<pid>-<seq>`.

## Fallback Path: Native Luau VM + Physics Engine

When the real legacy client cannot run (for example: Windows PE binary on a Linux server without
Wine, missing client executable, or an era mismatch), `hw_legacy_client_launch()` sets
`res.fallback_recommended = 1`. Callers then execute the place natively in holyWisp:

1. Parse the place with `hw_rcc_place_load()` (or reuse `c.place`).
2. Extract all `Script`, `LocalScript`, and `ModuleScript` instances from `hw_rcc_place` using
   `hw_legacy_client_extract_scripts(&place, &scripts)` — reading each instance's `Name`,
   `Disabled`, and `Source` (`HW_RCC_PT_STRING`, `HW_RCC_PT_CONTENT`, or `HW_RCC_PT_SHAREDSTRING`).
3. Hand the extracted sources directly to holyWisp's sandboxed Luau VM (`src/engine/luau_vm.h`) via
   `hw_legacy_client_exec_in_luau(&place, vm, HW_LEGACY_RUN_DEFAULT, &run_res)` (or
   `hw_legacy_client_run_scripts()` with a custom `hw_legacy_luau_exec_fn`).
4. Drive simulation ticks with `src/engine/physics.h` (`hw_physics_world_advance`) and
   `src/engine/lobby_orch.h`, delivering deterministic server-authoritative playback with zero
   dependency on legacy Windows binaries.
