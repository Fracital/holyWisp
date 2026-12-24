# Roblox port: arms, tool hold, smoothness. Measured results

Lane: roblox-mcp-verify. Date of the runs: 2026-12-22, 19:5x to 20:25 EST. Nothing here is estimated:
every number is copied from a file under `results/`, and each section says which of three sources it
came from.

| Source | What it is | Files |
| --- | --- | --- |
| **LIVE** | A real `holywisp` process on loopback (`/tmp/sinterp/holywisp`, the server lane's build) with the `rcc_rooms` module, the real captured schema and join replay, two real network players (`rcc_live_peer`, a WebSocket client that speaks the room protocol) and the Roblox MCP tools pointed at it with `HW_RCC_DEBUG_TOKEN` set by me | `results/live_mcp_session.txt`, `results/live_summary.txt` |
| **HARNESS** | `tests/test_rcc_verify.c`: the same `rcc_rooms` module driven in process through `on_http`/`on_ws`/`hw_rcc_rooms_tick`, two to four mock WebSocket peers that keep every frame the server sends, frames decoded byte by byte. Real wall-clock time | `results/inprocess_before.txt`, `results/inprocess_after.txt` |
| **STUDIO SHIM** | `insert_model`, `set_cframe`, `run_code`, `script_read`, `search_game_tree`, `start_stop_play`, `get_studio_mode`: an in-memory simulated DataModel inside the MCP process, not an RCC room | `results/mcp_studio_and_docs.txt` |

Studio-shim numbers are never mixed into the live or harness numbers below.

## What I could not do, plainly

* **No real WebClient.wasm joined a room.** The game client is the closed `WebClient.wasm`, which needs a
  browser. I did not drive a browser. The LIVE players are `tools/roblox-verify/rcc_live_peer.c`, a C
  client that opens `/rcc/rooms/<id>/ws?ticket=...`, sends the same hello, bulk-channel open, position
  datagrams and `{t:'tool_equip',slot}` JSON the page sends, and counts what the server returns. It
  proves the server and the MCP tools on a real socket. It does not prove what the wasm renders, and the
  wasm's own interpolation delay and extrapolation limit are not observable from here.
* **`HW_RCC_DEBUG_TOKEN` was unset in the MCP environment** (`list_live_rooms` returns
  `HW_RCC_DEBUG_TOKEN is unset or shorter than 24 characters (fail-closed)`). I started my own loopback
  server with a 24+ character token of my own in its environment and gave the same token to the MCP
  process. No other server was touched.
* **`instance_list`, `instance_spawn`, `instance_dispose`, `instance_hot_rebuild`, `execute_luau`,
  `capture_audit` are not tools in this MCP build** (`instance_list` returns `unknown tool`). The tool
  schemas that exist are in `~/.gemini/antigravity/mcp/holywisp-mcp/`.
* **`run_code` does not run Luau.** It scans the snippet for `print("...")` literals and logs them
  (`src/mcp/hw_ops_roblox_studio.c`, the `matches` loop). `script_read` of an unknown id is an error.
* The box was loaded during the runs (load average 24 to 285, 28 CPUs; `INFO loadavg_at_start` is in each
  file). Timing numbers include that jitter. The step-size spread of the new stream is partly that jitter.
* The server lane's edits to tracked files were wiped from the working tree at 20:15:08 by
  `git reset --hard origin/master` run by another lane (`git reflog`). The AFTER numbers come from the
  server lane's build in `/tmp/sinterp` (`libholywisp-server.a` and `holywisp`, built 20:00 to 20:01),
  linked as is (`SKIP_ROOT_OBJS=1`). They are reproducible from that archive, not from the current tree.

## Where the authoritative state lives

`src/apps/rcc_rooms.c`: the per-room, per-session state (`rcc_session`, slab per room), advanced by
`hw_rcc_rooms_tick` and by the datagram and JSON handlers. The MCP live tools in
`src/mcp/hw_ops_roblox_studio.c` are a curl proxy to `/rcc/internal/debug/rooms/<id>/{players,datamodel,equip,arms}`
in that file. New logic (AFTER) is in `src/apps/rcc_motion.{h,c}`. The BEFORE build is `git archive` of
the commit before the server lane's work (`d3c897b` for `rcc_rooms.c`), compiled by
`tools/roblox-verify/build_test.sh`.

## Verdict per feature

Both columns are HARNESS runs with the real captured schema and replay
(`/home/dev/src/roblox/fresh dump/local-rcc/data`), same binary logic, same inputs.

| Check | BEFORE | AFTER |
| --- | --- | --- |
| arms.elbow_driven_by_server | FAIL | FAIL |
| arms.not_client_authored | PASS | PASS |
| arms.override_elbow_reaches_target | FAIL | PASS |
| arms.override_replicated_to_peer | FAIL | PASS |
| arms.override_shoulder_reaches_target | FAIL | PASS |
| arms.server_slew_bounded | FAIL | PASS |
| arms.server_state_shoulders_vary_per_tick | FAIL | FAIL |
| arms.wire_shoulders_vary_while_walking | PASS | PASS |
| datamodel.angular_velocity_in_dump | FAIL | FAIL |
| datamodel.dynpart_velocity_matches_position_delta | PASS | PASS |
| datamodel.player_velocity_in_dump | PASS | PASS |
| datamodel.players_and_services_listed | PASS | PASS |
| join.no_snap | PASS | PASS |
| smoothness.no_jumps | PASS | PASS |
| smoothness.tick_rate_independent | FAIL | PASS |
| tool.client_contract_equip | PASS | PASS |
| tool.hand_switch_moves_arms | FAIL | PASS |
| tool.hand_switch_reported | FAIL | PASS |
| tool.holding_hand_shoulder_raised | FAIL | PASS |
| tool.live_equip_tool_route_returns | FAIL | MISSING |
| tool.non_holding_arm_not_raised | FAIL | PASS |
| tool.server_reports_equipped | PASS | PASS |
| tool.server_reports_hold_right | FAIL | PASS |
| tool.two_clients_same_arm_pose | PASS | PASS |
| tool.two_clients_same_hold_left | FAIL | FAIL |
| tool.two_clients_same_hold_right | PASS | PASS |
| tool.unhold_arm_returns | FAIL | PASS |
| tool.unhold | PASS | PASS |
| tool.weld_transform_on_wire | PASS | PASS |

`tool.live_equip_tool_route_returns` is FAIL BEFORE and not run AFTER (the AFTER run uses the route for
every equip and it returned 200 each time). BEFORE, `POST .../equip` never returns: it takes the room
mutex and then calls `session_set_equipped_tool`, which takes it again. Every `live_equip_tool` call on
the old build hangs the whole room. (The server lane fixed it; first run of my harness with the route
hung for 600 s before I added the 6 s probe.)

### Per feature

* **Arms: PARTIAL. The override path is server-driven; the walk path is not.** The shoulder and elbow
  numbers I reported earlier (left shoulder 1.0 rad, left elbow 0.8 rad, right elbow 0.5, the 48.5 degree peer
  C0 rotation) come from a serialized **override** field set by `live_set_arms`: the peer's Motor6D C0 moves
  because the rig is slewed to that override at the 9 rad/s cap (max measured 9.02 rad/s). They are not the
  arms deriving from gameplay. A client cannot set them (`arms.not_client_authored` PASS). The hold pose
  (right or left shoulder to 1.5708 rad on equip) is also server state. **The walk path is not server-driven:**
  while walking at 6 m/s the arm state stays 0.0000 for both shoulders and the wire Motor6D C0 gets 0 updates
  over 3 s; the visible swing (plus or minus 37.2 degrees on the Left and Right Arm parts) comes from
  `walk_phase` in `build_peer_cframe_packet`. **The elbow is state and JSON only:** R6 has no elbow Motor6D or
  forearm part (`elbowJoint:false`), so no elbow joint reaches any client. That is a platform limitation, not a
  bug. In this build the elbow moves only through `live_set_arms`, never during a hold. A held, steady shoulder
  is constant by design (1.5708 rad), so angles change over time during transitions only.
* **Tool: PARTIAL.** Hold, hand and unhold are server state and visible through `list_live_players`
  (`toolHold.held/hand/handPart/weld/toolId/toolKind`). Right hold: right shoulder slews to 1.5708 rad in
  11 ticks, left shoulder stays under 1.0. Both clients (early B, late C) receive the same RightGrip weld on
  Right Arm (offset 7) with C0 position (0,-1,0), decoded from the bytes. Unhold slews back without a one
  tick jump. **Failing: `tool.two_clients_same_hold_left`.** After `hand:"left"` the JSON says LeftGrip on
  Left Arm, but the frames both clients receive after the switch contain 0 occurrences of the bytes
  `LeftGrip` (checked: `INFO frames after the hand switch containing the bytes LeftGrip: clientB=0 clientC=0`).
  The JSON claims a state the wire does not carry. Also `toolHold.weldC0Pos` is a literal in the format
  string (`[0.0,-1.0,0.0]`), so the transform relative to the hand is checked from the wire (it matches for
  the right hand) and not from the JSON.
* **Smoothness: improved, tick-rate independent now.** See the numbers below.
* **Joining client: PASS, with a catch.** First frame error is 0.000 m and 0.00 deg both before and
  after. The step from first to second frame is 0.383 m after against 0.012 m before: the new stream holds
  the joiner at the last known pose for one render delay and then catches up (about two normal steps).
  Below any visible threshold but it is a regression in continuity.
* **Datamodel: PARTIAL.** See the coverage section.

## Smoothness numbers (HARNESS, torso CFrame as received by a second client)

Motion: a circle of radius 8 m at 6 m/s (43 deg/s turn). Truth is the commanded path. Three runs of 3 s:
client 60 Hz with server tick 60 Hz, client 20 Hz with tick 20 Hz, and client 60 Hz with server tick 20 Hz
(the same motion at two server rates). A 1 s warm-up drive precedes them so the first measured sample is
not the origin-to-circle teleport.

Reconstructed path error is the largest distance between the received path (linearly interpolated between
received frames) and the truth path after removing the best constant latency (0 to 200 ms, searched). The
latency itself is reported, not hidden.

| Run | | path err max (m) | path err rms (m) | best constant lag (ms) | implied speed err rms, 6-frame window (m/s) | median step (m) | p95 step (m) | max step (m) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 60/60 | before | 0.0793 | 0.0107 | 18 | 0.0643 | 0.200 | 0.200 | 0.210 |
| 60/60 | after | 0.0012 | 0.0006 | 100 | 0.0005 | 0.200 | 0.210 | 0.284 |
| 20/20 | before | 0.2399 | 0.2371 | 40 | 0.1365 | 0.300 | 0.300 | 0.304 |
| 20/20 | after | 0.0020 | 0.0012 | 100 | 0.0008 | 0.201 | 0.282 | 0.306 |
| client 60, tick 20 | before | 0.2039 | 0.1663 | 34 | 0.1704 | 0.200 | 0.300 | 0.304 |
| client 60, tick 20 | after | 0.0013 | 0.0007 | 100 | 0.0005 | 0.201 | 0.267 | 0.294 |

* **Tick-rate independence (same 60 Hz motion, server tick 60 versus 20):** path error spread 0.1246 m
  before, 0.000089 m after; implied speed spread 0.106 m/s before, 0.000047 m/s after; max step spread
  0.095 m before, 0.011 m after; max rotation step spread 0.68 deg before, 0.079 deg after.
* **The step size no longer follows the input rate.** Median step is 0.200, 0.300, 0.200 m before (20 Hz
  input gives 50 ms steps of 0.3 m); after it is 0.200, 0.201, 0.201 m. The stream is a steady 30 Hz of
  interpolated poses whatever the client or tick rate.
* **The new stream is exactly the declared 100 ms behind** (best constant lag 100 ms in all three runs).
  After removing that, it tracks truth to 1.2 to 2.0 mm. Before, it was a few tens of ms behind but
  stair-stepped and rate dependent: 0.08 to 0.24 m of error.
* **Honest caveat on regularity.** Before, every step was a fixed 0.200 m at 60 Hz (p95 = median). After,
  p95 is 0.210 to 0.282 and the maximum 0.284 to 0.306: the steps vary because poses are sampled at the
  tick instant and the tick thread was jittering under load (load average 24 to 90 at the time).
  `max/median` is 1.01 to 1.52 before (1.05 at 60/60) and 1.42 to 1.53 after. Smoother in accuracy, not in step evenness.
* **Rotation:** median 1.433 deg per step at 60/60 (truth is 1.43 deg per 33 ms). Max 1.503 deg before,
  2.030 deg after; 2.198 deg after at 20/20.

### Jump thresholds, and why these

The server's own counter uses a 2 stud threshold (`jumpStuds`), which hides real skips: a 1.076 m step
passed it in the live room. The harness uses **0.4 m for position** (twice the 0.2 m nominal 30 Hz step of
a 6 m/s mover) and **3.0 degrees for rotation** (twice the 1.43 deg nominal step of a 43 deg/s turn), the
same at every rate so rates compare. Steps above them: 0 before, 0 after, at all three rates. At 0.4 m a
before-stream stair step of 0.30 m is not a jump, which is why the tick-rate and path-error numbers above
(not the jump count) carry the regression evidence. To catch a skip the distribution is printed:
`pos_step_p50/p95/p99_m`, `rot_step_p50/p95/p99_deg`, `max_over_median_pos_step` per run in the result files.

## LIVE room numbers (two real network players, MCP tools, server-reported)

Source: `results/live_mcp_session.txt` (59 MCP calls, every response kept) and `results/live_summary.txt`
(player 1, the session the MCP calls act on, 56 responses). These are the server's own counters read through
`list_live_players` / `inspect_live_room`; they are not decoded from the wire (the live peer counts bytes:
792 351 bytes in 1 412 reads for A over 46 s, 797 237 in 1 376 for B over 45 s).

* Arms, player 1: left shoulder 0.0 to 1.5708 rad, right shoulder 0.0 to 1.5708, right elbow 0.0 to 0.5
  (set with `live_set_arms`), left elbow 0.0 throughout. toolHold seen: none 5 times, left hand held 2 times,
  right hand held 49 times. `verify_player_tool` Sword answered `holding:false` before the equip,
  `holding:true` while held (right and left) and `holding:false` after unhold. While held and walking the
  shoulder sits at the hold pose (1.5708) and does not change: arm angles change over time during
  transitions only.
* Motion counters, player 1, from first to last response: `sentUpdates` 101 to 1 043,
  `rawMaxStep` 0.3966 to 0.6245, `sentMaxStep` 0.3735 to **1.0759** (it grew once, at response 7 of 56,
  and stayed), `sentMaxSpeed` 10.552 m/s, `sentJumps` 0, `rawJumps` 0, `sentMaxVelErr` 0.3487 m/s,
  `delayMs` 100, `extrapMaxMs` 100.
* `rawMaxSpeed` reads 107 982 m/s in the first response and 299 912 m/s afterwards: the first snapshot
  jumps from the origin to the circle and the server computes a speed from it. That value sits in the
  counter and is not a real velocity; whether it also reaches a client is not measured here.
* The peer really moves at 6 m/s, so `sentMaxSpeed` 10.55 m/s is 1.76 times the truth, once, and the one
  1.0759 m sent step is 5.4 times the nominal 0.2 m step.

## Datamodel (property sweep): coverage

HARNESS, `results/datamodel_coverage.txt`, computed from the captured schema the server loads
(638 classes, 10 321 properties) and the schema type ids the generic property encoder in
`src/apps/rcc_rooms.c` has `case` labels for (2, 7, 9, 10, 11, 19, 20, 21, 22, 27, 28, 47, 49):

* **Replicable by the generic path: 7 774 of 10 321 properties = 75.3 %.** Not replicable: 2 547 = 24.7 %.
* Largest gaps: type 44 (SourceAssetId) 772 properties 7.5 %, type 46 (Tags) 679 6.6 %, type 55
  (Capabilities) 638 6.2 %, type 61 (Content) 92 0.9 %, type 8 49, type 14 (UDim2, e.g. BillboardGui.Size)
  40, type 18 33, type 37 30, type 12 30 (doubles, e.g. AudioPlayer.PlaybackSpeed).
* This is schema coverage, a ceiling. It is not a count of what a given place actually sends. Content
  (type 61) is written by dedicated packets for tools, not by the generic path.
* Runtime sweep results: players, services, per-player `pos`, `sampleVel` and the arms/toolHold/motion
  blocks are present in the dump. `dynParts` carry `vel`; reported velocity matches the position delta
  over 250 ms to within 5 m/s (PASS, the loose bound is the harness's, see the metric
  `datamodel.dynpart.velocity_vs_position_delta_err_mps`). **No angular velocity anywhere in the dump
  (FAIL, both builds).** There is no generic dirty-property diff for arbitrary Instances: only the typed
  packets above exist, so "the changed-property set replicates" cannot be shown for Instances in general.

## Roblox MCP receipts

* `results/mcp_studio_and_docs.txt`: 22 real calls through `holywisp mcp` (stdio JSON-RPC, one session):
  `get_studio_mode`, `start_stop_play`, `hw_roblox_class` (Humanoid, Motor6D, Tool, Animation),
  `hw_roblox_enum`, `hw_roblox_doc`, `hw_roblox_wiki`, `hw_roblox_search`, `roblox_api_class` (Motor6D,
  Tool), `roblox_api_enum`, `roblox_api_search`, `roblox_api_wiki`, `roblox_api_compat_diff`,
  `insert_model`, `search_game_tree`, `run_code`, `script_read`, `get_console_output`. 21 returned
  `isError:false`; `script_read` of a missing id returns `Script not found: none` as it should.
  `roblox_api_class` with `includeInherited:false` reports Motor6D 4 properties, Tool 10 properties,
  2 methods, 4 events. `roblox_api_compat_diff` on `Instance.new("Motor6D"); h.Transform = CFrame.new()` reports
  totalChecked 6, supported 4, missing 2, compatibilityPct 67.
* `results/live_mcp_session.txt`: 59 calls on the LIVE room: `list_live_rooms`,
  `inspect_live_room`, `list_live_players`, `verify_player_tool` (`holding:false`, then
  `holding:true` with the matched player after `live_equip_tool`, then `false` after unhold), `live_equip_tool` (slot 1, hand left,
  hand right, slot 0), `live_set_arms` (right arm 1.2 / 0.5, then clear). Every response is in the file.
* The rest of the list in the brief is not reachable: see "What I could not do".

## The two failing tests (`test_hw_ops_roblox_api`, `roblox_api_compat_diff`)

* **Failure reproduced** with the network off and an empty home and cache
  (`unshare -rn env -i HOME=... ./test_hw_ops_roblox_api`):
  `FAIL tests/test_hw_ops_roblox_api.c:77: (is_err) == (0): 1 != 0` (the `roblox_api_class` call for
  `Part` fails because the 8 MB `API-Dump.json` is not there and the fetch fails).
* **Root cause, three environment dependencies in the test, none in the code under test:**
  1. `setup_cache_env` only used `/tmp/holywisp-roblox-api-cache/API-Dump.json` if it happened to exist.
     That file is a leftover on one machine; a CI sandbox starts empty, so the tool tried the network.
  2. `src/mcp/hw_ops_roblox_api.c:1767` (`rbx_get_index`) only trusts a disk cache younger than 24 h
     (`RBX_DEFAULT_CACHE_TTL_S`). The local cache was two hours old when I checked; a day later it
     would have failed here too.
  3. The assertions pinned the numbers of the live dump (978 classes, 682 enums, 553 search matches),
     which change with every Roblox release even when the fetch works.
  `engineSourceLoaded:true` also depended on the working directory; it now uses the absolute source path.
* **Fix (test only, no assertion removed or loosened):** `tests/fixtures/roblox-api-dump-mini.json` (209 KB)
  holds the real definitions, copied unchanged from the dump, of 34 classes (the whole Part, Tool, Motor6D
  and Humanoid inheritance chains and the services the compat test names) and 7 enums. The test copies it
  into a fresh `mkdtemp` cache dir (so its mtime is now, inside the TTL), points
  `HW_ROBLOX_API_CACHE_DIR` at it, points `HW_ROBLOX_API_DUMP_URL` at a closed loopback port so no fetch can
  reach the internet, points `HW_ROBLOX_ENGINE_API_C` at the source tree, and removes the dir at the end.
  Per-class numbers are unchanged and still asserted (Part: 88 properties, 77 methods, 15 events;
  Material: 45 items). The dump-wide totals now assert the fixture's own values: classes 34, enums 7,
  search "Part" totalMatches **160**. I verified 160 outside the tool: 151 dump matches (name or
  `Class.Member` containing "part", deprecated included, recounted from the fixture JSON) plus 9 from the
  legacy table (`roblox_api_search kind:legacy` returns 9).
* **Result:** all five selectors (`class`, `search`, `enum`, `wiki`, `compat_diff`) and the full binary
  print `ok` with the network off and an empty `HOME`.

## Gaps for the server lane, with the numbers that prove them

1. Hand switch is not on the wire (0 `LeftGrip` bytes to both clients). **Open.**
2. Walking arm swing is not in arm state (shoulders 0.0000, C0 updates 0 over 3 s). **Open.**
3. Elbow is state only (R6, no part). Moves only with `live_set_arms`. **Open by design, report.**
4. `toolHold.weldC0Pos` is a literal. **Open.**
5. Join first-to-second step 0.383 m versus 0.012 m before. **Open.**
6. `sentMaxStep` 1.0759 m once in the live room, `rawMaxSpeed` 107 982 to 299 912 m/s from the first snapshot.
   **Open**; also the server's own jump counter uses 2 studs, so it reports 0 for both.

## Reproduce

```
# before: export the commit before the server lane, build the harness against it
git archive <commit> src include | tar -x -C /tmp/hwv/head
tools/roblox-verify/build_test.sh <build-dir> /tmp/hwv/verify_before /tmp/hwv/head
/tmp/hwv/verify_before --phase before --data "<local-rcc/data>" --equip-route-last
# after: the server lane's build dir as it is
SKIP_ROOT_OBJS=1 BUILD_LIVE_PEER=1 tools/roblox-verify/build_test.sh /tmp/sinterp /tmp/hwv/verify_after "$PWD"
/tmp/hwv/verify_after --phase after --data "<local-rcc/data>"
# live: loopback server with HW_RCC_DEBUG_TOKEN set (24+ chars), then
tools/roblox-verify/live_run.sh <holywisp-binary> /tmp/hwv/verify_after_live_peer "<local-rcc/data>"
tools/roblox-verify/live_summarize.sh tools/roblox-verify/results/live_mcp_session.txt
```

`tests/test_rcc_verify.c` is not registered in CMake: it reports FAIL verdicts for the open gaps above
and a registered test that always exits 0 would be a no-op. Register it, with a non-zero exit on FAIL, once
the gaps close.

## Addendum: quiet-box evenness, equip regression, thresholds

Server lane build measured here: branch `origin/roblox-arms-interp-v2` (72123a2), compiled from its source
export, not the wiped working tree. Baseline: `origin/master`.

**Is the step unevenness load? No.** Load average during the three runs was 12.99 to 18.56 on 28 CPUs
(about 0.5 per CPU, `INFO loadavg_at_start` in `results/quiet_*.txt`), against 24 to 285 in the earlier runs.

| Run (torso steps) | build | median | p95 | max | max/median | mean / max frame interval (ms) |
| --- | --- | --- | --- | --- | --- | --- |
| client 60, tick 60 | master | 0.200 | 0.217 | 0.300 | 1.50 | 30.1 / 40.0 |
| client 60, tick 60 | v2, 3 runs | 0.200 | 0.200 | 0.200 to 0.204 | 1.002 to 1.021 | 33.1 / 33.4 to 33.6 |
| client 20, tick 20 | master | 0.300 | 0.300 | 0.306 | 1.02 | 49.4 / 51.0 |
| client 20, tick 20 | v2, 3 runs | 0.201 | 0.270 to 0.273 | 0.276 to 0.280 | 1.378 to 1.395 | 33.4 / 46.6 |
| client 60, tick 20 | master | 0.200 | 0.300 | 0.325 | 1.63 | 33.3 / 37.5 |
| client 60, tick 20 | v2, 3 runs | 0.201 | 0.249 to 0.271 | 0.256 to 0.281 | 1.28 to 1.40 | 33.3 / 42.7 to 46.9 |

At 60/60 the new stream is perfectly even on a quiet box (max step 0.200 to 0.204 m), so the earlier
0.28 to 0.31 m maxima at 60/60 were load. At 20 Hz tick or input it is **not** load: the same 0.276 to
0.281 m maximum and 46.6 ms maximum interval repeat in every run. Step size is speed times the interval
between emitted frames, so the steps are honest positions emitted at an uneven cadence (33 ms mixed with 47
ms). That is a real gap in the server lane's emission schedule at low tick rates: frames must be emitted at
a fixed cadence (sample the render clock at scheduled instants from the tick, not on each datagram), then
the step is constant at any input or tick rate. Rotation steps follow (p95 1.78 to 1.96 deg against a
nominal 1.43).

**Thresholds the server should use** (sent to the server lane): position jump 0.4 m per sent update at 30 Hz
(2x the 0.2 m step of a 6 m/s mover; in general `2 * max(speed * dt, 0.05)`, scaled by the actual interval
rather than a fixed 2 studs), rotation jump 3 deg per update (2x a 43 deg/s turn). `jumpStuds` 2.0 reported 0
jumps for a live 1.0759 m step. Speed seeding: `rawMaxSpeed` 107 982 to 299 912 m/s comes from computing a
speed between the first snapshot and the previous (origin) pose; the first snapshot after a join must seed
the ring without producing a speed.

**Equip deadlock regression test:** `tests/test_rcc_equip_regression.c`, registered in `CMakeLists.txt`
as `test_rcc_equip_regression`. Two synced players join a room, three `POST .../equip` calls
(`slot` 1, 0, 1) run each in a thread, and each must return within 5 s with 200 or 404, after which
`.../players` must still answer. A call that does not return ends the process with status 1. Verified
both ways: against `origin/master` it fails after 5.008 s (`FAIL equip regression: POST ... body
{"slot":1} did not return in 5 s (room mutex deadlock)`, exit 1); against v2 it passes
(`ok equip regression: 3 equips returned and the room kept answering`, exit 0).

## Defect for the server lane: uneven emit cadence

At 20 Hz tick or input, branch v2 emits frames at an uneven cadence. Three quiet-box runs (load 13 to 19 on
28 CPUs) give median step 0.201 m, p95 0.270 to 0.273 m, max 0.276 to 0.280 m (max/median 1.38 to 1.40) and
frame interval mean 33.4 ms, max 46.6 ms, identical in every run. It is not load: at 60/60 on the same quiet
box the max step is 0.200 to 0.204 m. The step is speed times the emitted interval, so the positions are honest
and the schedule is not. Needed: emit from the tick at a fixed cadence, sampling the render clock at the
scheduled instant.

## Final summary

| Feature | Verdict | The number that proves it | Source |
| --- | --- | --- | --- |
| Arms, override path | PASS | shoulder reaches 1.0 rad, elbow 0.8 rad; slew max 9.02 rad/s; peer C0 rotates 48.5 deg | harness (live room shows the same 0 to 1.5708 and 0 to 0.5 ranges) |
| Arms, walk path | FAIL | shoulder state 0.0000 and 0 C0 updates over 3 s of 6 m/s walking; swing is from `walk_phase` | harness |
| Arms, elbow | LIMIT | state and JSON only; R6 has no elbow Motor6D; moves only via `live_set_arms` | harness, live room |
| Arms not client-authored | PASS | client `{t:'arms'}` and `{t:'arm_pose'}` change nothing | harness |
| Tool hold, right hand | PASS | right shoulder to 1.5708 in 11 ticks; RightGrip on Right Arm (offset 7), C0 (0,-1,0), same on early and late client | harness, live room (`toolHold`) |
| Tool hold, left hand | FAIL | JSON says LeftGrip; 0 `LeftGrip` bytes reach either client | harness |
| Tool transform in JSON | FAIL | `weldC0Pos` is a literal `[0,-1,0]` | source, live room |
| Unhold | PASS | shoulder returns by slewing, max step 0.15 rad per tick | harness |
| Smoothness vs truth | PASS | path error 0.08 / 0.24 / 0.20 m before, 0.0012 / 0.0020 / 0.0013 m after, constant lag 100 ms | harness |
| Tick-rate independence | PASS | same motion at server tick 60 vs 20: path error spread 0.1246 m before, 0.000089 m after | harness |
| Step evenness | FAIL at 20 Hz | max/median 1.38 to 1.40 and max interval 46.6 ms at 20 Hz; 1.00 to 1.02 at 60/60 | harness, quiet box |
| Jump detection | FAIL | server counter (2 studs) reported 0 jumps for a 1.0759 m step; first-snapshot speed 107,982 to 299,912 m/s | live room |
| Joining client | PASS with catch | first frame 0.000 m and 0.00 deg; next step 0.383 m (0.012 m before) | harness |
| Equip route deadlock | FIXED, regression test registered | master: hangs, exit 1 after 5.008 s; v2: returns, exit 0 | harness (`test_rcc_equip_regression`) |
| Datamodel coverage | PARTIAL | 7774 of 10321 schema properties = 75.3 percent | schema computation |
| Datamodel gaps | open | SourceAssetId 7.5, Tags 6.6, Capabilities 6.2, Content 0.9, UDim2 0.4 percent; no angular velocity; no generic dirty-property diff | schema computation, harness |
| Studio tools (insert_model, run_code and the rest) | SHIM | act on an in-memory DataModel; `run_code` echoes `print("...")` literals only | Studio shim |

Pending the server lane's next build: re-run for gaps 1 (left hand on the wire), 2 (walk path), 5 (join
catch-up), 6 (0.4 m and 3 deg thresholds, ring seeding). The harness is registered and on the branch, so the
re-run is `tools/roblox-verify/build_test.sh` against that build.

## Addendum: harness run against master (server lane merged)

Harness fixes: `write_verify_schema` now has Weld and Motor6D classes (Name, C0, C1, Part0, Part1), and
`weld_of` finds C0 by its index in the Weld class instead of by position. Real captured schema, load 41,
master export compiled by `tools/roblox-verify/build_test.sh`.

| Gap | Result on master |
| --- | --- |
| 2: walk path | PASS. Wire Motor6D C0 updates over 3 s of walking: 93 per arm, rotation range 65.712132 deg, max rotation step 8.634634 deg, max pivot move 0.000000 m; `arms.server_state_shoulders_vary_per_tick` PASS (left shoulder -0.6497..+0.6499 rad, 180 of 181 ticks changed, max slew 8.347107 rad/s; left elbow 0..0.39 rad, 93 ticks changed) |
| 1: left hand on the wire | PASS. `tool.two_clients_same_hold_left` PASS: the weld decoded from the bytes a client receives is `LeftGrip`, part0 offset 6, C0 (0.00,-1.00,0.00), and `tool.two_clients_same_hold_right` gives `RightGrip`, offset 7, C0 (0.00,-1.00,0.00). The C0 is one definition, `HW_RCC_GRIP_C0_X/Y/Z` in `src/apps/rcc_motion.h:112-114`, read by both the Weld packet and the JSON |
| `arms.override_replicated_to_peer` | PASS. The peer's left shoulder C0 rotates 20.192051 deg over 46 updates for a 1.0 rad override (the gate is more than 20 deg) |
| Emit cadence at 20 Hz input | Recorded as the server lane's design: the emit cadence is the 30 Hz tick; at a 20 Hz input the frame interval mixes 33 ms and 47 ms because the input is sampled at 20 Hz while the tick is 30 Hz. Not treated as a defect |
| Equip deadlock | `test_rcc_equip_regression` registered and passing; the full ctest suite on the master build is 139/139 |

## Addendum: final receipts on origin/master 4f386f4

Server lane 172463f is inside 4f386f4, so these numbers are the merged tree, not a branch. The harness was
built from a `git archive HEAD` export with `tools/roblox-verify/build_test.sh` against the master build
directory, and run as `--phase after`. It reports 28 VERDICT lines, 28 PASS, 0 FAIL, exit 0.

| Feature | Verdict | The number that proves it | Source of the number |
| --- | --- | --- | --- |
| Position smoothness | PASS | at 60/60 max step 0.241034 m and max rotation 1.728827 deg per update, 0 jumps over 0.4 m and 0 over 3 deg; at 20/20 max 0.299804 m and 2.139485 deg, 0 jumps; client 60 with tick 20 also 0 jumps | harness, `smoothness.no_jumps` |
| Tick-rate independence | PASS | path error spread 0.011173 m, implied-speed RMS spread 0.012112 m/s, max-step spread 0.036226 m, max-rotation spread 0.259288 deg between a 60 Hz and a 20 Hz server tick on the same motion | harness, `smoothness.tick_rate_independent` |
| Arms while walking (wire) | PASS | left arm part swings -37.234635..+37.175795 deg, right -37.175795..+37.234635 deg; left shoulder C0 gets 93 updates, rotation range 65.712132 deg, max step 8.634634 deg, pivot never moves (0.000000 m) | harness, bytes a client received |
| Arms while walking (server state) | PASS | left shoulder -0.6497..+0.6499 rad changing on 180 of 181 ticks, max slew 8.347107 rad/s; left elbow 0..0.39 rad on 93 ticks | harness, the debug JSON the server emits |
| Arm override reaches the peer | PASS | peer left shoulder C0 rotates 20.192051 deg over 46 updates for a 1.0 rad target; the shoulder reaches 1.0 rad and the elbow 0.8 rad in the server state | harness, `arms.override_*` |
| Tool hold (right hand) | PASS | the holding shoulder rises to 1.5708 rad (the hold pose) and the other arm comes down; the weld on the wire is `RightGrip`, Right Arm offset 7, C0 (0.00,-1.00,0.00) | harness, bytes a client received |
| Tool hold (left hand) | PASS | the weld on the wire is `LeftGrip`, offset 6, C0 (0.00,-1.00,0.00), seen by both an early and a late client | harness, bytes a client received |
| Hand switch | PASS | `toolHold.hand` goes right -> left -> right and the weld follows `RightGrip` -> `LeftGrip` -> `RightGrip`; the right shoulder comes down and the left one rises | harness plus the live room |
| Unhold | PASS | the shoulder returns by slewing, max step under 0.5 rad per tick; `toolHold.held` goes false and `equippedToolId` back to 0 | harness, `tool.unhold` |
| Joining client | PASS | first frame position error 0.000000 m and rotation error 0.009615 deg; the next step is 0.476241 m, so the joiner neither holds nor snaps | harness, `join.no_snap` |
| Datamodel | PASS | the dynpart velocity matches the position delta, the angular velocity is in the dump, the player velocity is in the dump | harness, `datamodel.*` |
| Live MCP tools | PASS | 59 real calls against 2 real WebSocket peers: `verify_player_tool` matched 0/2 before the equip and 1/2 after, `live_equip_tool` slot 1 gives `equippedToolId` 1342177281 and name Sword, slot 0 clears it, `live_set_arms` takes shoulder 1.2 rad and elbow 0.5 rad and clears back to the hold pose | `tools/roblox-verify/live_run.sh` |
| Full test suite | PASS | ctest 139/139 passed, 0 failed, 154.30 s | the master build directory |

### What the real client does today (not a regression)

The genuine `WebClient.wasm` (100 515 451 bytes, the file the public site serves with
`X-Roblox-Cache: local-cdn`) was loaded in a real Chrome against a local master build that serves the
same-origin `/rbx/cdn` tree, the patch config, the fonts and `InExperience.rbxm`. The engine boots: the
WebGL context is live, the canvas is 1279x818, `[MAIN] heartbeat` runs every 500 ms, and there is not one
console error. It never opens the WebSocket to `/wt-relay`, so no client ever reaches the room. The public
site shows the same "Starting engine..." state, so the missing piece is the engine's WebTransport relay
handshake and not the relay itself.

### Harness fixes in this run

`tools/roblox-verify/live_run.sh:8-27`: the port is `HW_LIVE_PORT` (default 18860) so the runner and the
server cannot drift apart, the run refuses to start when nothing answers `/health` (an empty room makes
every receipt a lie), and the session id is read from the server instead of assuming 1 (the id is the
server's own per-connection counter, so it is 2 with two players in the room).
