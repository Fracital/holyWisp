# Roblox Asset, Legacy Client & Source Archive Inventory

Catalog and download pipeline for archived Roblox textures, legacy client builds (2004–2020), Roblox Studio 2013 assets, real Roblox Lua plugin/CoreScript source, and top `mediatype:image` covers/thumbnails from Archive.org.

- **Pipeline script**: [`tools/rbx-archive/assets.py`](../tools/rbx-archive/assets.py) (stdlib-only Python 3.10+, resumable HTTP Range downloads, `>= 10 GiB` disk-free guard)
- **Asset manifest**: [`tools/rbx-archive/assets.jsonl`](../tools/rbx-archive/assets.jsonl) (1,022 rows, 1.6482 GiB / 1,769,738,658 B)
- **Schema**: `{kind, name, item, bytes, format, url, era}` where `kind` is one of `texture | client | studio | lua_source | cover | image`
- **Local storage (`host-bench`)**: `~/rbx-archive/assets/`

---

## 1. Asset Inventory Summary (`assets.jsonl`)

### By Category (`kind`)

| Kind | Files | Size (MiB) | Size (GiB) | Notes |
| --- | ---: | ---: | ---: | --- |
| `client` | 33 | 1,523.82 | 1.4881 | Legacy clients 2004–2020 (`dynablocks`, `ROBLOX20072013`, `roblox-2009-client`, `2019-2020-roblox-client`) |
| `image` | 132 | 70.87 | 0.0692 | Top `roblox AND mediatype:image` screenshots and artwork (capped at 10 MiB/file) |
| `studio` | 279 | 64.55 | 0.0630 | `studio-2013-archive` binaries, DLLs, shaders, meshes, fonts, sounds, `AppSettings.xml` |
| `texture` | 505 | 22.88 | 0.0223 | 194 Studio UI PNGs (`roblox-studio-textures`) + 311 Studio 2013 textures/skyboxes/icons |
| `cover` | 63 | 5.49 | 0.0054 | Item tiles, thumbnails, logos, and covers from `mediatype:image` + core items |
| `lua_source` | 10 | 0.15 | 0.0001 | Real Roblox Lua source (`studio-2013-archive` `BuiltInPlugins/terrain/*.lua`) |
| **Total** | **1,022** | **1,687.76** | **1.6482** | **1,769,738,658 bytes** |

### By Core Archive.org Item

| IA Identifier | Title | Enumerated Files | Size (MiB) | Era |
| --- | --- | ---: | ---: | --- |
| `roblox-studio-textures` | Almost All the Roblox Studio Textures | 194 | 1.72 | 2013–2020 |
| `ROBLOX20072013` | ROBLOX Client Collection | 19 | 611.21 | 2007–2017 |
| `studio-2013-archive` | Roblox Studio 2013 | 602 | 85.87 | 2013 |
| `dynablocks` | Dynablocks 2004 Roblox client | 11 | 12.44 | 2004 |
| `roblox-2009-client` | Roblox 2009 Client | 1 | 14.17 | 2009 |
| `2019-2020-roblox-client` | April 2019 & July 2020 Roblox Client + Other Stuff | 2 | 886.00 | 2015–2020 |
| `mediatype:image` (top 200 search) | Top genuine Roblox image items (out of 3,195 total IA matches) | 193 | 76.35 | 2004–2026 |

Broader IA client/Studio catalog search (`title:(roblox client) OR title:(roblox studio)`) returns **545 items** (led by `ROBLOX20072013`, `studio-2013-archive`, `dynablocks`, `roblox-2009-client`, `roblox-studio-textures`, `roblox-20080116`, `roblox-2019-client-versions-alco-rs-11`, `roblox-2007-client`, `roblox_20220622`, `roblox_20240727_1848`, and `roblox-2022-clients`).

---

## 2. Legacy Client Timeline (2004 → 2020)

| Era / Date | Version / Build | IA Item | Filename | Bytes | Format |
| --- | --- | --- | --- | ---: | --- |
| 2004 | Dynablocks (G3D prototype) | `dynablocks` | `Dynablocks/dynablocks.exe`, `G3DTest.exe`, 6 `.rbxl` test places | 13,040,967 | EXE / RBXL |
| 2007-03 | `v0.3.368.0` | `ROBLOX20072013` | `Roblox_0.3.368.0-master.zip` | 9,535,211 | ZIP |
| 2007-08-18 | `v0.3.488.0` | `ROBLOX20072013` | `August 18 2007 (0.3.488.0).zip` | 5,200,225 | ZIP |
| 2007 | `v0.3.503.0` | `ROBLOX20072013` | `0.3.503.0-whole.7z` | 3,828,630 | 7z |
| 2007 | `v0.3.562.0` | `ROBLOX20072013` | `0.3.562.0-whole.7z` | 5,526,701 | 7z |
| 2007 | `v0.3.631.0` | `ROBLOX20072013` | `0.3.631.0-whole.7z` | 5,515,541 | 7z |
| 2007-11-15 | `v0.3.634.0` | `ROBLOX20072013` | `November 15 2007 (0.3.634.0).zip` | 7,774,496 | ZIP |
| 2007-12-29 | `v0.3.676.0` | `ROBLOX20072013` | `December 29 2007 (0.3.676.0).zip` | 7,748,506 | ZIP |
| 2008-01-16 | `v0.3.696.0` | `ROBLOX20072013` | `RobloxSetup_0.3.696.0 January 16 2008.exe` | 10,040,509 | EXE |
| 2008-02-08 | `v0.3.699.0` | `ROBLOX20072013` | `February 8 2008 (0.3.699.0).zip` | 7,826,338 | ZIP |
| 2008-03-05 | `v0.3.719.0` | `ROBLOX20072013` | `March 5 2008 (0.3.719.0).zip` | 7,839,587 | ZIP |
| 2008-04-24 | `v0.3.764.0` | `ROBLOX20072013` | `April 24 2008 (0.3.764.0).zip` | 8,463,792 | ZIP |
| 2008-05-14 | `v0.3.783.0` | `ROBLOX20072013` | `May 14 2008 (0.3.783.0).zip` | 8,468,755 | ZIP |
| 2008-06-17 | `v0.3.807.0` | `ROBLOX20072013` | `June 17 2008 (0.3.807.0).zip` | 8,212,699 | ZIP |
| 2008-06-22 | `v0.3.809.0` | `ROBLOX20072013` | `June 22 2008 (0.3.809.0).zip` | 8,209,771 | ZIP |
| 2008-08-07 | `v0.4.2.9` | `ROBLOX20072013` | `August 7 2008 (0.4.2.9).zip` | 8,490,337 | ZIP |
| 2009 | 2009 Client (`RobloxApp.exe` + Ogre/D3D9) | `roblox-2009-client` | `Roblox-2009-Client-master.zip` | 14,857,825 | ZIP |
| 2007–2013 | Full multi-year pack (8,863 entries: 2007, 2008 Jun/Late, 2009–2013 Early/Mid/Late) | `ROBLOX20072013` | `ROBLOX 2007-2013.zip` | 392,621,385 | ZIP |
| 2011-04-20 | `v0.38.0.169` (`version-c8f7acfc993e4051`) | `ROBLOX20072013` | `Roblox_v0.38.0.169_version-c8f7acfc993e4051_2011-04-20.7z` | 13,835,028 | 7z |
| 2013 | Studio 2013 (`version-6bf9f42070594fb4`) | `studio-2013-archive` | Unpacked 602-file tree (terrain plugins, shaders, textures, sounds) | 90,041,000 | Mixed |
| 2014-10-16 | `v0.172.1.52866` (`version-f6bfa7285fd0495d`) | `ROBLOX20072013` | `Roblox_v0.172.1.52866_version-f6bfa7285fd0495d_2014-10-16.7z` | 72,320,405 | 7z |
| 2017-01-05 | Internal build | `ROBLOX20072013` | `roblox_2017-01-05_internalbuild.7z` | 49,439,323 | 7z |
| 2015–2020 | Apr 2019 & Jul 2020 clients + extras | `2019-2020-roblox-client` | `Random Roblox Stuff (2015-2020) + Other Stuff.7z` & `.zip` | 929,040,890 | 7z / ZIP |

---

## 3. Real Roblox Lua Source & Leaked Engine Source Verdict

### A. Shipped Client/Studio Lua Source (Enumerated & Downloaded)

1. **`studio-2013-archive` (`version-6bf9f42070594fb4/BuiltInPlugins/terrain/`)** — **10 real Roblox Lua files** (161,187 B total) + `AppSettings.xml` (149 B):
   - `00 - terrain.lua` (37,166 B)
   - `01 - builder.lua` (11,217 B)
   - `02 - remover.lua` (8,603 B)
   - `03 - elevation.lua` (18,213 B)
   - `04 - brush.lua` (18,662 B)
   - `06 - craters.lua` (6,230 B)
   - `08 - roads.lua` (8,142 B)
   - `09 - materialpaint.lua` (19,063 B)
   - `10 - stamper.lua` (10,073 B)
   - `11 - floodfill.lua` (23,818 B)
   - **CoreScripts verdict for `studio-2013-archive`**: **NOT present.** The item contains `BuiltInPlugins/terrain/` and `shaders/materials/scripts/` (Ogre `.material` / `.cg` shaders), but no `content/scripts/CoreScripts/` directory.
2. **`ROBLOX20072013` (`ROBLOX 2007-2013.zip`)** — **76 real Roblox Lua files** across Late 2011 (`version-09a201d8e5f247c7`), Early/Mid/Late 2012, and 2013 (`BuiltInPlugins/terrain/00..11`, including `05 - plateaus.lua` and `07 - orbs.lua`, plus `BuiltInPlugins/utilities/00 - time.lua` and `01 - inputinfo.lua`).

### B. Leaked Engine Source & CoreScripts Hunt (Read-Only IA Inventory)

Probed via Archive.org `advancedsearch` (`roblox AND source` -> 3,844 matches; `"roblox engine"` -> 14; `"roblox source code"` -> 4; `"rbxl source"` -> 0; `roblox AND leak` -> 103; `roblox AND (corescripts OR "core scripts" OR rccservice)` -> 29) and verified by remote ZIP central-directory inspection (HTTP `Range` requests, zero full download required):

| IA Identifier | Title | File(s) | Size | Verified Contents |
| --- | --- | --- | ---: | --- |
| `sixteensrc_202610` | 2016 Roblox source code leak | `sixteensrc.zip` | 361,779,458 B (345.0 MiB) | **Confirmed real 2016 C++ engine + CoreScripts**: 13,787 ZIP entries, **4,849 C/C++ files** (`App/` 1,264, `Rendering/` 1,260, `RobloxStudio/` 1,158, `Network/` 728, `App.BulletPhysics/` 600, `CSG/` 419, `RCCService/` 75, `WindowsClient/` 60, `XboxClient/` 57, `RobloxMac/` 41, `iOS/` 1,315, `Android/` 1,024, `Base/` 124, `GameChat/` 75) + **167 Lua files** including full `content/scripts/CoreScripts/` (`BubbleChat.lua`, `Topbar.lua`, `HealthScript.lua`, `NotificationScript2.lua`, `PurchasePromptScript2.lua`, `DeveloperConsole.lua`, `GamepadMenu.lua`, `VehicleHud.lua`, `BuildToolsScripts/*`), `content/scripts/Libraries/` (`RbxGui.lua`, `RbxStamper.lua`, `RbxUtility.lua`), `content/scripts/Modules/` (`BackpackScript.lua`, `Chat.lua`, `PlayerlistModule.lua`, `Settings/*`), and `BuiltInPlugins/terrain/*.lua`. |
| `roblox-2016-source-code` | Roblox 2016 Source Code | `Roblox 2016 Source Code.zip` | 361,779,458 B (345.0 MiB) | Exact byte-size mirror of `sixteensrc.zip`. |
| `roblox-master` | ROBLOX 2016 Source Code Leak | `roblox-master.zip` | 819,978,080 B (782.0 MiB) | Larger GitHub re-upload of the 2016 leaked repository (65,535+ ZIP entries, 21.0 MiB central directory). |
| `20152021RCC` | Roblox Compute Cloud Service (2008-2021) | 67 original files (`.msi`, `.exe`, `.7z`, `.zip`, `.linux`) | 1.32 GiB | Official RCCService server builds from `0.3.764.0.msi` (2008) through `0.460.0.23006.zip` (2021), including the leaked 2020 Linux server binary `0.418.0.379407.linux` (43,864,624 B). |
| `roblox-20220921T185242Z` | roblox 2022 leak | `roblox-20220921T185242Z.rar` | 3,897,707,340 B (3.63 GiB) | Uninspected RAR archive (not downloaded). |

**What does NOT exist on Archive.org**:
- `"rbxl source"` returns **0** items.
- No 2004–2013 C++ engine source leak was found on IA (only compiled binaries for 2004–2014 and the 2016 C++ source leak).
- `studio-2013-archive` does **not** contain `CoreScripts` (only `BuiltInPlugins/terrain/*.lua`).

---

## 4. Download Procedure & `host-bench` Verification

### Exact Commands

```bash
# 1. Enumerate IA items into tools/rbx-archive/assets.jsonl
python3 tools/rbx-archive/assets.py enumerate -o tools/rbx-archive/assets.jsonl

# 2. Inspect inventory breakdown
python3 tools/rbx-archive/assets.py stats -m tools/rbx-archive/assets.jsonl

# 3. Run read-only leaked-source & CoreScripts probe
python3 tools/rbx-archive/assets.py hunt

# 4. Sync to host-bench and download high-value subset (resumable, >= 10 GiB free guard)
scp tools/rbx-archive/assets.py tools/rbx-archive/assets.jsonl host-bench:~/rbx-archive/
ssh host-bench 'python3 ~/rbx-archive/assets.py download -m ~/rbx-archive/assets.jsonl -d ~/rbx-archive/assets --workers 6'
```

### High-Value Download Selection (`host-bench:~/rbx-archive/assets`)

- **All** of `roblox-studio-textures` (194 files, 1.72 MiB)
- **All** of `ROBLOX20072013` client archives (19 files, 611.21 MiB — full `ROBLOX 2007-2013.zip` + all 18 individual 2007–2017 zips/7z/exe)
- **Targeted** `studio-2013-archive`: all 10 `BuiltInPlugins/terrain/*.lua` files + `AppSettings.xml` (11 files, 0.15 MiB)
- **All** of `dynablocks` (11 files, 12.44 MiB), `roblox-2009-client` (1 file, 14.17 MiB), and `2019-2020-roblox-client` (2 files, 886.00 MiB)
- **All** 193 enumerated top `roblox AND mediatype:image` covers/thumbnails (76.35 MiB, <= 10 MiB/file)

### Verified `host-bench` Download Results (`~/rbx-archive/assets`)

Completed in **778.5 s** (~2.06 MiB/s aggregate across 6 workers), recorded in `host-bench:~/rbx-archive/assets/download-summary.json`:

| Kind | Downloaded Files | Bytes | MiB / GiB | Notes |
| --- | ---: | ---: | ---: | --- |
| `client` | 33 / 33 | 1,597,838,321 | 1.4881 GiB | 100% of `dynablocks`, `ROBLOX20072013` (full 392 MB pack + all 18 era archives), `roblox-2009-client`, `2019-2020-roblox-client` |
| `image` | 132 / 132 | 74,311,719 | 70.87 MiB | 100% of open `mediatype:image` rows |
| `cover` | 36 / 62 | 5,525,874 | 5.27 MiB | Includes `roblox-studio-textures` cover + open thumbnails; 26 IA login-gated `hqdefault*.webp` items returned `HTTP 401/403` |
| `texture` | 193 / 193 | 1,800,558 | 1.72 MiB | 100% of `roblox-studio-textures` PNGs |
| `lua_source` | 10 / 10 | 161,187 | 0.15 MiB | 100% of `studio-2013-archive` `BuiltInPlugins/terrain/*.lua` |
| `studio` | 1 / 1 | 149 | 0.00 MiB | `studio-2013-archive` `version-6bf9f42070594fb4/AppSettings.xml` |
| **Total** | **405 / 431** | **1,679,637,808** | **1.5643 GiB (1.68 GB)** | **0 core-item errors; 26 `HTTP 401/403` on login-gated YouTube thumbnail items** |
