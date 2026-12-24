# RobloxStudioBeta.exe byte-for-byte match ledger

Date: 2026-12-24
Workspace: `/home/dev/src/holyWisp/src/studio_decomp`
Comparator binary: `/home/dev/src/holyWisp/src/studio_decomp/build/verify_match`

## Target binary metadata

- File: `/home/dev/.cache/vibeos-roblox-studio/stage/RobloxStudioBeta.exe`
- Version: `0.578.0.5780566`
- File size: `91M` (`94935168` bytes)
- Format: PE32 i386 (`Machine = 0x014c`)
- ImageBase: `0x00400000`
- PE header offset (`e_lfanew`): `0x170`
- Sections: `8`
- Compiler from PE Rich header (`0x158`, XOR key `0x11211b1d`):
  - **MSVC `19.29.30148` x86** (Visual Studio 2019 16.11.22)
  - C++ translation units: `prod_id=261 build=30148 count=5190`
  - C translation units: `prod_id=260 build=30148 count=554`
  - Additional `30148` records: `prod_id=257 count=20`, `prod_id=256 count=1`, `prod_id=255 count=1`, `prod_id=258 count=1`

## Baseline comparator summary

- Compiler used for current objects: `i686-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror`
- Total matched functions across compiled objects: `72`
- Functions with 100.00% Raw% and 100.00% Mask% inside original byte span (differing only in trailing 16-byte COFF alignment padding): `4`
  - `client_bridge/rbx_replicator_send_data_stub` (`0x013507f0`, 8B orig, 16B obj)
  - `client_bridge/rbx_run_service_is_running` (`0x019a2610`, 8B orig, 16B obj)
  - `client_bridge/rbx_datamodel_get_run_mode` (`0x011e3ea0`, 7B orig, 16B obj)
  - `engine_surfaces/rbx_content_provider_base_url_getter` (`0x0195bea0`, 7B orig, 16B obj)
- Overall average Raw%: `9.92%`
- Overall average Mask%: `9.70%`
- Best Raw% / Mask%: `100.00%` / `100.00%` (4 functions above)
- Note on `engine_surfaces/render_viewport.o`: symbol `_rbx_camera_ctor_minimal` is mapped to `rbx_camera_ctor` (`0x01af1d20:1933`) as a minimal C11 reconstruction.

### Per-subsystem rollup

| Subsystem | Mapped/Total Header Entries | Avg Raw% | Avg Mask% | Best Raw% | Best Mask% |
|---|---:|---:|---:|---:|---:|
| `serializer` | 11 / 11 | 1.41% | 2.24% | 3.31% | 4.29% |
| `auth` | 4 / 4 | 4.20% | 3.13% | 5.23% | 4.94% |
| `plugins` | 13 / 13 | 3.77% | 4.24% | 13.73% | 13.73% |
| `client_bridge` | 15 / 15 | 26.45% | 25.98% | 100.00% | 100.00% |
| `engine_surfaces` | 19 / 19 | 11.20% | 9.88% | 100.00% | 100.00% |
| `verbs` | 10 / 10 | 2.32% | 2.85% | 5.98% | 6.94% |
| `ui` | 0 / 16 | N/A | N/A | N/A | N/A |
| `world` | 0 / 16 | N/A | N/A | N/A | N/A |
| **Total** | **72 / 104** | **9.92%** | **9.70%** | **100.00%** | **100.00%** |

Unmapped / unbuilt entries:
- `ui`: `build/mingw/ui/ribbon_main_window.o` exports 14 `rbx_ribbon_mw_*` state-machine helpers rather than 1:1 named mirrors of the 16 functions in `ui/ui_orig_bytes.h` (8) and `ui/ui_dispatch_orig_bytes.h` (8).
- `world`: `world/world_orig_bytes.h` lists 16 functions (`rbx_camera_ctor` overlaps with `engine_surfaces`), and `world/*.c` is not yet compiled into `build/mingw/world/`.

## Per-function baseline table (`i686-w64-mingw32-gcc -std=c11 -O2`)

### serializer

Objects: `build/mingw/serializer/serializer_header.o`, `serializer_chunk.o`, `serializer_binary.o`

| Function | VA | Orig | Obj | Raw% | Mask% | First Mismatch |
|---|---|---:|---:|---:|---:|---|
| `hw_serializer_check_header_for_xml` | `0x01665c60` | 133 | 192 | 0.75% | 0.75% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `hw_validate_xml_header` | `0x01665e80` | 110 | 176 | 0.00% | 0.00% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `hw_serializer_load` | `0x01665ef0` | 121 | 352 | 3.31% | 2.65% | `raw+0x1 / mask+0x1 (reloc=8B)` |
| `hw_serializer_binary_read_chunk` | `0x01589a00` | 550 | 592 | 2.18% | 1.82% | `raw+0x1 / mask+0x1 (reloc=56B)` |
| `hw_read_physical_properties` | `0x0158a8d0` | 676 | 672 | 1.48% | 1.27% | `raw+0x1 / mask+0x1 (reloc=40B)` |
| `hw_serializer_binary_read_meta` | `0x01586650` | 866 | 368 | 1.39% | 2.03% | `raw+0x1 / mask+0x1 (reloc=24B)` |
| `hw_serializer_binary_read_inst` | `0x015859b0` | 3225 | 736 | 0.78% | 2.45% | `raw+0x1 / mask+0x1 (reloc=84B)` |
| `hw_serializer_binary_read_prop` | `0x01586e70` | 413 | 144 | 1.45% | 4.29% | `raw+0x0 / mask+0x0 (reloc=4B)` |
| `hw_serializer_binary_read_prnt` | `0x015869c0` | 1199 | 544 | 2.09% | 4.17% | `raw+0x1 / mask+0x1 (reloc=64B)` |
| `hw_serializer_binary_read_sign` | `0x01587010` | 995 | 416 | 1.31% | 2.34% | `raw+0x1 / mask+0x1 (reloc=32B)` |
| `hw_serializer_binary_deserialize` | `0x015874b0` | 7109 | 1568 | 0.76% | 2.92% | `raw+0x1 / mask+0x1 (reloc=96B)` |

### auth

Objects: `build/mingw/auth/app_init.o`, `auth_login.o`

| Function | VA | Orig | Obj | Raw% | Mask% | First Mismatch |
|---|---|---:|---:|---:|---:|---|
| `rbx_app_init_default_font` | `0x00bfe2a0` | 599 | 640 | 4.34% | 2.51% | `raw+0x1 / mask+0x1 (reloc=120B)` |
| `rbx_studio_embedded_auth_dialog_ctor` | `0x00908dc0` | 842 | 816 | 5.23% | 4.94% | `raw+0x0 / mask+0x0 (reloc=148B)` |
| `rbx_main_window_login_gate` | `0x00ebd930` | 249 | 256 | 3.61% | 2.54% | `raw+0x0 / mask+0x0 (reloc=52B)` |
| `rbx_main_window_on_login_success` | `0x00ec53a0` | 1163 | 1216 | 3.61% | 2.55% | `raw+0x1 / mask+0x1 (reloc=260B)` |

### plugins

Objects: `build/mingw/plugins/plugin_gui.o`, `plugin_manager.o`, `plugin_security.o`

| Function | VA | Orig | Obj | Raw% | Mask% | First Mismatch |
|---|---|---:|---:|---:|---:|---|
| `rbx_plugin_create_dock_widget_gui` | `0x015cac90` | 503 | 848 | 4.57% | 4.28% | `raw+0x1 / mask+0x1 (reloc=12B)` |
| `rbx_plugin_dock_widget_panel_ctor` | `0x02efacb0` | 703 | 208 | 2.70% | 6.25% | `raw+0x0 / mask+0x0 (reloc=48B)` |
| `rbx_plugin_get_mouse` | `0x00b9e930` | 51 | 80 | 13.73% | 13.73% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_plugin_activate` | `0x015ca6a0` | 225 | 192 | 4.00% | 5.00% | `raw+0x1 / mask+0x1 (reloc=12B)` |
| `rbx_plugin_deactivate` | `0x015cc250` | 156 | 128 | 5.77% | 5.17% | `raw+0x0 / mask+0x0 (reloc=12B)` |
| `rbx_plugin_get_setting` | `0x015d10c0` | 236 | 208 | 3.39% | 2.08% | `raw+0x1 / mask+0x1 (reloc=16B)` |
| `rbx_plugin_set_setting` | `0x015d3a90` | 248 | 192 | 2.82% | 3.89% | `raw+0x0 / mask+0x0 (reloc=12B)` |
| `rbx_plugin_create_toolbar` | `0x015cb8d0` | 1110 | 816 | 3.42% | 4.14% | `raw+0x1 / mask+0x1 (reloc=68B)` |
| `rbx_plugin_manager_load_plugin_cb` | `0x015c1c70` | 196 | 96 | 1.02% | 1.09% | `raw+0x0 / mask+0x0 (reloc=4B)` |
| `rbx_plugin_manager_run_plugin_lambda` | `0x015bf040` | 859 | 496 | 1.86% | 2.05% | `raw+0x1 / mask+0x1 (reloc=56B)` |
| `rbx_ota_plugin_paths_init` | `0x02f0b090` | 1179 | 112 | 0.51% | 3.12% | `raw+0x0 / mask+0x0 (reloc=16B)` |
| `rbx_studio_game_state_apply` | `0x00c43d20` | 265 | 176 | 4.91% | 4.29% | `raw+0x1 / mask+0x1 (reloc=36B)` |
| `rbx_security_permission_to_json` | `0x007b38a0` | 281 | 112 | 0.36% | 0.00% | `raw+0x0 / mask+0x0 (reloc=24B)` |

### client_bridge

Objects: `build/mingw/client_bridge/network_replicator.o`, `play_session.o`, `task_scheduler.o`

| Function | VA | Orig | Obj | Raw% | Mask% | First Mismatch |
|---|---|---:|---:|---:|---:|---|
| `rbx_replicator_send_data_stub` | `0x013507f0` | 8 | 16 | 100.00% | 100.00% | `raw+0x8 / mask+0x8 (reloc=0B)` |
| `rbx_replicator_destroy_inner` | `0x01350800` | 28 | 48 | 3.57% | 0.00% | `raw+0x0 / mask+0x0 (reloc=4B)` |
| `rbx_run_service_is_studio` | `0x007d6f70` | 3 | 16 | 33.33% | 33.33% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_run_service_run` | `0x00dd2930` | 8 | 32 | 0.00% | 0.00% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_run_service_pause` | `0x01042240` | 8 | 32 | 0.00% | 0.00% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_run_service_stop` | `0x00c4d800` | 8 | 32 | 12.50% | 12.50% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_run_service_is_running` | `0x019a2610` | 8 | 16 | 100.00% | 100.00% | `raw+0x8 / mask+0x8 (reloc=0B)` |
| `rbx_datamodel_get_run_mode` | `0x011e3ea0` | 7 | 16 | 100.00% | 100.00% | `raw+0x7 / mask+0x7 (reloc=0B)` |
| `rbx_datamodel_has_server_flag` | `0x01abc8a0` | 11 | 16 | 36.36% | 36.36% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_instance_is_client` | `0x01f9b140` | 107 | 144 | 3.74% | 1.05% | `raw+0x0 / mask+0x0 (reloc=12B)` |
| `rbx_instance_is_server` | `0x01f905a0` | 109 | 144 | 0.92% | 1.03% | `raw+0x0 / mask+0x0 (reloc=12B)` |
| `rbx_run_service_is_client` | `0x019a25e0` | 10 | 144 | 0.00% | 0.00% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_run_service_is_server` | `0x019a2620` | 10 | 144 | 0.00% | 0.00% | `raw+0x0 / mask+0x0 (reloc=0B)` |
| `rbx_run_service_is_run_mode` | `0x019a2550` | 30 | 48 | 0.00% | 0.00% | `raw+0x0 / mask+0x0 (reloc=4B)` |
| `rbx_run_service_set_state` | `0x019a3680` | 396 | 336 | 6.31% | 5.41% | `raw+0x1 / mask+0x1 (reloc=40B)` |

### engine_surfaces

Objects: `build/mingw/engine_surfaces/http_assets.o`, `luau_script_context.o`, `reflection_history.o`, `render_viewport.o`

| Function | VA | Orig | Obj | Raw% | Mask% | First Mismatch |
|---|---|---:|---:|---:|---:|---|
| `rbx_content_provider_normalize_asset_url` | `0x00d3c390` | 362 | 400 | 5.80% | 4.62% | `raw+0x0 / mask+0x0 (reloc=16B)` |
| `rbx_content_provider_base_url_getter` | `0x0195bea0` | 7 | 16 | 100.00% | 100.00% | `raw+0x7 / mask+0x7 (reloc=0B)` |
| `rbx_content_provider_base_url_reg` | `0x00613cc0` | 302 | 416 | 5.63% | 3.42% | `raw+0x0 / mask+0x0 (reloc=68B)` |
| `rbx_http_rbx_api_service_desc_init` | `0x01c5d240` | 243 | 256 | 6.17% | 4.43% | `raw+0x0 / mask+0x0 (reloc=85B)` |
| `rbx_script_debugger_set_breakpoint_impl` | `0x0177cea0` | 111 | 112 | 3.60% | 0.00% | `raw+0x0 / mask+0x0 (reloc=4B)` |
| `rbx_script_debugger_set_breakpoint_reg` | `0x005ea6e0` | 190 | 192 | 8.95% | 5.97% | `raw+0x0 / mask+0x0 (reloc=56B)` |
| `rbx_script_context_desc_init` | `0x014d91e0` | 243 | 256 | 6.17% | 4.43% | `raw+0x0 / mask+0x0 (reloc=85B)` |
| `rbx_script_editor_service_desc_init` | `0x00cc6c10` | 243 | 256 | 5.76% | 3.80% | `raw+0x0 / mask+0x0 (reloc=85B)` |
| `rbx_luau_require_handler` | `0x021b0de0` | 492 | 640 | 2.03% | 2.14% | `raw+0x1 / mask+0x1 (reloc=24B)` |
| `rbx_property_descriptor_thunk` | `0x02a014e0` | 12 | 16 | 0.00% | 0.00% | `raw+0x0 / mask+0x0 (reloc=4B)` |
| `rbx_change_history_reset_waypoints` | `0x01bb5680` | 62 | 80 | 12.90% | 4.00% | `raw+0x0 / mask+0x0 (reloc=12B)` |
| `rbx_change_history_set_enabled` | `0x01bb5cf0` | 51 | 64 | 15.69% | 15.56% | `raw+0x0 / mask+0x0 (reloc=6B)` |
| `rbx_change_history_set_waypoint_impl` | `0x01bb5330` | 118 | 80 | 5.08% | 2.78% | `raw+0x0 / mask+0x0 (reloc=8B)` |
| `rbx_change_history_service_desc_init` | `0x01bae9d0` | 243 | 256 | 6.58% | 4.43% | `raw+0x0 / mask+0x0 (reloc=85B)` |
| `rbx_change_history_set_waypoint_reg` | `0x0064afb0` | 407 | 416 | 7.86% | 4.68% | `raw+0x0 / mask+0x0 (reloc=108B)` |
| `rbx_graphics_mode_desc_ctor` | `0x00caf7c0` | 85 | 64 | 4.71% | 1.92% | `raw+0x0 / mask+0x0 (reloc=12B)` |
| `rbx_graphics_can_use_global_instancing` | `0x010fbd30` | 638 | 592 | 4.23% | 4.27% | `raw+0x1 / mask+0x1 (reloc=100B)` |
| `rbx_graphics_mode_prop_reg` | `0x0051a850` | 315 | 336 | 6.67% | 2.98% | `raw+0x0 / mask+0x0 (reloc=80B)` |
| `rbx_camera_ctor_minimal` | `0x01af1d20` | 1933 | 512 | 5.02% | 18.20% | `raw+0x0 / mask+0x0 (reloc=12B)` |

### verbs

Objects: `build/mingw/verbs/edit_verbs.o`

| Function | VA | Orig | Obj | Raw% | Mask% | First Mismatch |
|---|---|---:|---:|---:|---:|---|
| `rbx_copy_verb_do_it` | `0x00c9bb30` | 2656 | 1328 | 1.88% | 2.55% | `raw+0x1 / mask+0x1 (reloc=152B)` |
| `rbx_cut_verb_do_it` | `0x00c9c5a0` | 403 | 144 | 2.98% | 2.50% | `raw+0x0 / mask+0x0 (reloc=24B)` |
| `rbx_insert_object_verb_do_it` | `0x00c9a250` | 1714 | 736 | 1.81% | 2.76% | `raw+0x1 / mask+0x1 (reloc=156B)` |
| `rbx_color_verb_do_it` | `0x00c9df00` | 1082 | 368 | 1.29% | 1.12% | `raw+0x1 / mask+0x1 (reloc=100B)` |
| `rbx_group_selection_under_model_verb_do_it` | `0x00c750d0` | 1198 | 544 | 2.25% | 2.36% | `raw+0x1 / mask+0x1 (reloc=120B)` |
| `rbx_ungroup_selection_verb_do_it` | `0x00c75580` | 2556 | 784 | 0.90% | 2.33% | `raw+0x1 / mask+0x1 (reloc=96B)` |
| `rbx_toggle_collision_check_verb_do_it` | `0x00c7bd70` | 219 | 192 | 1.37% | 0.78% | `raw+0x0 / mask+0x0 (reloc=64B)` |
| `rbx_toggle_joint_creation_verb_do_it` | `0x00c7be50` | 184 | 192 | 5.98% | 5.65% | `raw+0x0 / mask+0x0 (reloc=60B)` |
| `rbx_dragger_mode_changed_verb_do_it` | `0x00c7bb70` | 290 | 288 | 1.72% | 1.47% | `raw+0x1 / mask+0x1 (reloc=84B)` |
| `rbx_start_team_test_verb_do_it` | `0x00c7a0f0` | 720 | 352 | 3.06% | 6.94% | `raw+0x1 / mask+0x1 (reloc=64B)` |

## Why `i686-w64-mingw32-gcc` only reaches 0.78% to 6.94% on typical functions

On non-trivial functions (for example `verbs/edit_verbs.o` at `0.78%` to `6.94%` Mask%, `serializer` at `0.00%` to `4.29%` Mask%, `auth` at `2.51%` to `4.94%` Mask%), `i686-w64-mingw32-gcc -std=c11 -O2` diverges from the original `RobloxStudioBeta.exe` bytes for compiler and ABI reasons:

1. **Different compiler and optimizer**: `RobloxStudioBeta.exe` was built with MSVC `19.29.30148` x86 (VS 2019 16.11.22). GCC picks different register allocation, instruction selection, basic-block ordering, and loop layouts, so even identical logic shifts byte offsets immediately after the prologue (`raw+0x0` or `raw+0x1`).
2. **Prologue and SEH frame differences**: MSVC x86 emits `push ebp; mov ebp, esp; push -1; push __ehhandler; mov eax, fs:[0]; push eax; mov fs:[0], esp` for functions with C++ unwind handlers, whereas GCC emits standard `cdecl` prologues without MSVC SEH records.
3. **Calling convention mismatch**: The target binary uses MSVC `__thiscall` (passing `this` in `ecx` and cleaning callee stack arguments with `ret N`). Pure C11 compiled by GCC passes the object pointer on the stack using `cdecl` (`ret`).
4. **C11 host abstractions vs inlined MSVC STL**: Many reconstructed functions replace MSVC `std::string` SSO, `std::shared_ptr` refcount atomics, and Qt `QString` helpers with plain C11 structs and host-supplied callbacks, changing both function sizes and relocation density.
5. **16-byte COFF alignment padding**: `verify_match` computes symbol size from the gap to the next symbol in `.text`, so even the 4 byte-identical 7B-8B getters/stubs report `Obj = 16` and `raw+0x7`/`raw+0x8` instead of `exact`.

## Steps to install MSVC `19.29.30148` x86 under Wine 10.0 for `verify-msvc`

Current host status (verified 2026-12-24):
- `/usr/bin/wine` is installed: `wine-10.0 (Debian 10.0~repack-6)`.
- `wine32:i386` is **not** installed yet (running `wine --version` prints: `dpkg --add-architecture i386 && apt-get update && apt-get install wine32:i386`).

To reach 100% masked byte-for-byte matching with a `verify-msvc` target:

1. **Enable 32-bit Wine on devbox** (requires root):
   ```bash
   sudo dpkg --add-architecture i386
   sudo apt-get update
   sudo apt-get install -y wine32:i386
   ```
2. **Acquire the exact MSVC `19.29.30148` x86 toolchain** (VS 2019 16.11.22 Build Tools):
   - Option A: Extract `Microsoft.VC.14.29.16.11.Tools.HostX86.TargetX86` and Windows SDK headers/libs using `xwin` or `msvc-wine` (`install.sh`) into `~/.local/opt/msvc-14.29.30148/`.
   - Option B: Copy an existing VS 2019 16.11.22 `VC/Tools/MSVC/14.29.30148/bin/Hostx86/x86` directory from a licensed Windows host into `~/.local/opt/msvc-14.29.30148/`.
3. **Create a clean 32-bit Wine prefix and confirm `cl.exe` version**:
   ```bash
   WINEPREFIX=~/.cache/wine-msvc WINEARCH=win32 wineboot --init
   WINEPREFIX=~/.cache/wine-msvc wine ~/.local/opt/msvc-14.29.30148/bin/Hostx86/x86/cl.exe /Bv
   ```
   Expected compiler banner: `19.29.30148` for x86.
4. **Compile and compare with `verify_match`** (matching flags for VS 2019 Release `/O2 /Ob2 /Oi /Gy /arch:SSE2 /MD /GS-`):
   ```bash
   WINEPREFIX=~/.cache/wine-msvc wine ~/.local/opt/msvc-14.29.30148/bin/Hostx86/x86/cl.exe \
     /nologo /c /O2 /Ob2 /Oi /Gy /arch:SSE2 /GS- \
     /Fo:build/msvc/client_bridge/play_session.obj client_bridge/play_session.c
   ./build/verify_match /home/dev/.cache/vibeos-roblox-studio/stage/RobloxStudioBeta.exe \
     --map rbx_run_service_is_running=0x019a2610:8 \
     build/msvc/client_bridge/play_session.obj
   ```
5. **Re-record results**: Add a `verify-msvc` target to `Makefile` once `cl.exe` is staged, and update this ledger with side-by-side MinGW GCC vs MSVC `19.29.30148` Mask% columns.

## Reproducing the baseline check

No `Makefile` or `wasm_host_api.c` files were modified. To rerun any subsystem directly:

```bash
./build/verify_match /home/dev/.cache/vibeos-roblox-studio/stage/RobloxStudioBeta.exe \
  --map <symbol>=<0xVA>:<len> build/mingw/<subsystem>/<file>.o
```
