import test from "node:test";
import assert from "node:assert/strict";
import { createStudioState, handleRobloxStudioTool, ROBLOX_STUDIO_TOOLS } from "../server.mjs";

test("exports Studio MCP tool surface", () => {
  const names = new Set(ROBLOX_STUDIO_TOOLS.map((t) => t.name));
  for (const req of [
    "search_game_tree",
    "get_instance_properties",
    "set_instance_property",
    "set_cframe",
    "insert_model",
    "script_read",
    "multi_edit",
    "run_code",
    "get_console_output",
    "start_stop_play",
    "get_studio_mode",
    "list_live_rooms",
    "list_live_players",
    "verify_player_tool",
    "live_equip_tool",
  ]) {
    assert.ok(names.has(req), `missing tool ${req}`);
  }
});

test("DataModel CRUD, CFrame, Script edits, Play mode, and console", async () => {
  const st = createStudioState();
  const ins = await handleRobloxStudioTool("insert_model", { name: "TestBrick", position: [1, 2, 3] }, st);
  assert.equal(ins.ok, true);
  assert.ok(ins.id);

  const cf = await handleRobloxStudioTool("set_cframe", { id: ins.id, position: [10, 20, 30], rotation: [0, 90, 0] }, st);
  assert.deepEqual(cf.instance.position, [10, 20, 30]);
  assert.deepEqual(cf.instance.rotation, [0, 90, 0]);

  const ed = await handleRobloxStudioTool(
    "multi_edit",
    { id: "mainscript", edits: [{ oldText: "Studio room initialized", newText: "Ready" }] },
    st,
  );
  assert.equal(ed.ok, true);
  assert.equal(ed.applied, 1);

  const rd = await handleRobloxStudioTool("script_read", { id: "mainscript" }, st);
  assert.match(rd.source, /Ready/);

  const mode = await handleRobloxStudioTool("start_stop_play", { mode: "play" }, st);
  assert.equal(mode.mode, "play");

  const run = await handleRobloxStudioTool("run_code", { code: "print('hello studio')" }, st);
  assert.deepEqual(run.output, ["hello studio"]);

  const out = await handleRobloxStudioTool("get_console_output", { limit: 10 }, st);
  assert.ok(out.lines.some((l) => l.message === "hello studio"));
});

test("prototype pollution rejected on set_instance_property", async () => {
  const st = createStudioState();
  const bad = await handleRobloxStudioTool("set_instance_property", { id: "baseplate", property: "__proto__", value: {} }, st);
  assert.equal(bad.ok, false);
});

test("live tools fail closed without HW_RCC_DEBUG_TOKEN", async () => {
  const prev = process.env.HW_RCC_DEBUG_TOKEN;
  delete process.env.HW_RCC_DEBUG_TOKEN;
  try {
    await assert.rejects(() => handleRobloxStudioTool("list_live_rooms", {}), /HW_RCC_DEBUG_TOKEN/);
  } finally {
    if (prev !== undefined) process.env.HW_RCC_DEBUG_TOKEN = prev;
  }
});
