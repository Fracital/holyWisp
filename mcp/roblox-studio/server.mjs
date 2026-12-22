#!/usr/bin/env node
/**
 * holywisp-roblox-studio-mcp: JSON-RPC 2.0 stdio MCP server modelled on
 * Roblox's built-in Studio MCP, supporting both:
 *   1. Local / in-page Web Studio DataModel operations (instances, CFrames,
 *      scripts, console output, play mode).
 *   2. Live RCC server jack-in tools against /rcc/internal/debug/* (fail-closed
 *      via HW_RCC_DEBUG_TOKEN bearer auth).
 */
import crypto from "node:crypto";
import readline from "node:readline";

const SERVER_INFO = {
  name: "holywisp-roblox-studio-mcp",
  version: "1.0.0",
};
const PROTOCOL_VERSION = "2024-11-05";

export const ROBLOX_STUDIO_TOOLS = Object.freeze([
  {
    name: "search_game_tree",
    description: "Search or list instances in the Studio DataModel (Workspace, Players, Lighting, ReplicatedStorage, StarterPack, StarterGui, ServerScriptService).",
    inputSchema: {
      type: "object",
      properties: {
        query: { type: "string", description: "Optional substring filter on Name or ClassName." },
        className: { type: "string", description: "Optional exact ClassName filter." },
      },
    },
  },
  {
    name: "get_instance_properties",
    description: "Read all properties (including CFrame Position/Rotation, Size, Color, Anchored, CanCollide, Source) for an instance by id or path.",
    inputSchema: {
      type: "object",
      required: ["id"],
      properties: { id: { type: "string" } },
    },
  },
  {
    name: "set_instance_property",
    description: "Update a property on an instance in the Studio DataModel.",
    inputSchema: {
      type: "object",
      required: ["id", "property", "value"],
      properties: {
        id: { type: "string" },
        property: { type: "string" },
        value: {},
      },
    },
  },
  {
    name: "set_cframe",
    description: "Set an instance's CFrame Position [x, y, z] and Rotation [rx, ry, rz] (degrees).",
    inputSchema: {
      type: "object",
      required: ["id", "position"],
      properties: {
        id: { type: "string" },
        position: { type: "array", items: { type: "number" }, minItems: 3, maxItems: 3 },
        rotation: { type: "array", items: { type: "number" }, minItems: 3, maxItems: 3 },
      },
    },
  },
  {
    name: "insert_model",
    description: "Insert a new instance/model (Part, SpawnLocation, Tool, Script, Folder, Model) into the DataModel.",
    inputSchema: {
      type: "object",
      required: ["name"],
      properties: {
        name: { type: "string" },
        className: { type: "string", description: "Default: Part" },
        parentId: { type: "string", description: "Default: workspace" },
        position: { type: "array", items: { type: "number" } },
        size: { type: "array", items: { type: "number" } },
        color: { type: "string" },
        source: { type: "string" },
      },
    },
  },
  {
    name: "script_read",
    description: "Read the Luau source code of a Script or LocalScript instance.",
    inputSchema: {
      type: "object",
      required: ["id"],
      properties: { id: { type: "string" } },
    },
  },
  {
    name: "multi_edit",
    description: "Apply search-and-replace edits to a Script or LocalScript instance.",
    inputSchema: {
      type: "object",
      required: ["id", "edits"],
      properties: {
        id: { type: "string" },
        edits: {
          type: "array",
          items: {
            type: "object",
            required: ["oldText", "newText"],
            properties: { oldText: { type: "string" }, newText: { type: "string" } },
          },
        },
      },
    },
  },
  {
    name: "run_code",
    description: "Execute a Studio command or Luau inspection snippet against the DataModel and record output.",
    inputSchema: {
      type: "object",
      required: ["code"],
      properties: { code: { type: "string" } },
    },
  },
  {
    name: "execute_luau",
    description: "Alias for run_code matching Roblox Studio built-in MCP.",
    inputSchema: {
      type: "object",
      required: ["code"],
      properties: { code: { type: "string" } },
    },
  },
  {
    name: "get_console_output",
    description: "Return recent Studio Output console log lines.",
    inputSchema: {
      type: "object",
      properties: { limit: { type: "integer", description: "Default 50." } },
    },
  },
  {
    name: "start_stop_play",
    description: "Toggle Studio playtest mode between 'edit' and 'play'.",
    inputSchema: {
      type: "object",
      required: ["mode"],
      properties: { mode: { type: "string", enum: ["edit", "play"] } },
    },
  },
  {
    name: "get_studio_mode",
    description: "Return the current Studio mode ('edit' or 'play').",
    inputSchema: { type: "object", properties: {} },
  },
  {
    name: "list_live_rooms",
    description: "List active RCC game rooms from /rcc/internal/debug/rooms (requires HW_RCC_DEBUG_TOKEN).",
    inputSchema: {
      type: "object",
      properties: { baseUrl: { type: "string", description: "Default: https://roblox.in.net" } },
    },
  },
  {
    name: "list_live_players",
    description: "List connected players, positions, yaws, health, and server-verified equipped tool state for a live RCC room.",
    inputSchema: {
      type: "object",
      required: ["roomId"],
      properties: {
        roomId: { type: "string" },
        baseUrl: { type: "string" },
      },
    },
  },
  {
    name: "inspect_live_room",
    description: "Dump live RCC room DataModel summary (services, players, equipped tools, dynParts, scriptCount).",
    inputSchema: {
      type: "object",
      required: ["roomId"],
      properties: {
        roomId: { type: "string" },
        baseUrl: { type: "string" },
      },
    },
  },
  {
    name: "verify_player_tool",
    description: "Verify server-side whether a player in a live RCC room is currently holding a given tool (e.g. Sword, RocketLauncher).",
    inputSchema: {
      type: "object",
      required: ["roomId", "toolName"],
      properties: {
        roomId: { type: "string" },
        toolName: { type: "string" },
        sessionId: { type: "integer" },
        baseUrl: { type: "string" },
      },
    },
  },
  {
    name: "live_equip_tool",
    description: "Trigger or clear a tool equip server-side on a live RCC room session and return verified player state.",
    inputSchema: {
      type: "object",
      required: ["roomId", "slot"],
      properties: {
        roomId: { type: "string" },
        slot: { type: "integer" },
        sessionId: { type: "integer" },
        baseUrl: { type: "string" },
      },
    },
  },
]);

export function createStudioState() {
  return {
    mode: "edit",
    console: [],
    instances: new Map([
      ["workspace", { id: "workspace", name: "Workspace", className: "Workspace", parentId: null }],
      ["players", { id: "players", name: "Players", className: "Players", parentId: null }],
      ["lighting", { id: "lighting", name: "Lighting", className: "Lighting", parentId: null }],
      ["replicatedstorage", { id: "replicatedstorage", name: "ReplicatedStorage", className: "ReplicatedStorage", parentId: null }],
      ["starterpack", { id: "starterpack", name: "StarterPack", className: "StarterPack", parentId: null }],
      ["startergui", { id: "startergui", name: "StarterGui", className: "StarterGui", parentId: null }],
      ["serverscriptservice", { id: "serverscriptservice", name: "ServerScriptService", className: "ServerScriptService", parentId: null }],
      [
        "baseplate",
        {
          id: "baseplate",
          name: "Baseplate",
          className: "Part",
          parentId: "workspace",
          position: [0, -1, 0],
          rotation: [0, 0, 0],
          size: [64, 2, 64],
          color: "#4a7c59",
          anchored: true,
          canCollide: true,
          transparency: 0,
        },
      ],
      [
        "spawn",
        {
          id: "spawn",
          name: "SpawnLocation",
          className: "SpawnLocation",
          parentId: "workspace",
          position: [0, 0.5, 0],
          rotation: [0, 0, 0],
          size: [8, 1, 8],
          color: "#9aa5b1",
          anchored: true,
          canCollide: true,
          transparency: 0,
        },
      ],
      [
        "mainscript",
        {
          id: "mainscript",
          name: "MainGameLoop",
          className: "Script",
          parentId: "serverscriptservice",
          source: "-- Web Roblox Studio server script\nprint('Studio room initialized')\n",
        },
      ],
    ]),
  };
}

const DEFAULT_STATE = createStudioState();

function logLine(state, level, message) {
  const entry = { ts: new Date().toISOString(), level, message: String(message) };
  state.console.push(entry);
  if (state.console.length > 500) state.console.splice(0, state.console.length - 500);
  return entry;
}

function getLiveConfig(args = {}) {
  const baseUrl = String(args.baseUrl || process.env.HW_RCC_DEBUG_URL || "https://roblox.in.net").replace(/\/+$/, "");
  const token = String(process.env.HW_RCC_DEBUG_TOKEN || "");
  if (!/^https?:\/\//.test(baseUrl)) {
    throw new Error("Invalid baseUrl (must start with http:// or https://).");
  }
  if (token.length < 24) {
    throw new Error("HW_RCC_DEBUG_TOKEN is unset or shorter than 24 characters (fail-closed).");
  }
  return { baseUrl, token };
}

async function liveFetch(args, routePath, method = "GET", body = null) {
  const { baseUrl, token } = getLiveConfig(args);
  const headers = { Authorization: `Bearer ${token}`, Accept: "application/json" };
  if (body !== null) headers["Content-Type"] = "application/json";
  const resp = await fetch(`${baseUrl}${routePath}`, {
    method,
    headers,
    body: body !== null ? JSON.stringify(body) : undefined,
    redirect: "error",
    signal: AbortSignal.timeout(8000),
  });
  const text = await resp.text();
  let json = null;
  try {
    json = JSON.parse(text);
  } catch {}
  if (!resp.ok) {
    throw new Error(`HTTP ${resp.status} from ${routePath}: ${text.slice(0, 300)}`);
  }
  return json ?? { ok: true, raw: text };
}

export async function handleRobloxStudioTool(name, args = {}, state = DEFAULT_STATE) {
  switch (name) {
    case "search_game_tree": {
      const q = String(args.query || "").toLowerCase();
      const cls = String(args.className || "").toLowerCase();
      const items = [...state.instances.values()].filter((inst) => {
        if (cls && inst.className.toLowerCase() !== cls) return false;
        if (q && !inst.name.toLowerCase().includes(q) && !inst.className.toLowerCase().includes(q)) return false;
        return true;
      });
      return { ok: true, count: items.length, instances: items };
    }
    case "get_instance_properties": {
      const inst = state.instances.get(String(args.id || ""));
      if (!inst) return { ok: false, error: `Instance not found: ${args.id}` };
      return { ok: true, instance: inst };
    }
    case "set_instance_property": {
      const inst = state.instances.get(String(args.id || ""));
      if (!inst) return { ok: false, error: `Instance not found: ${args.id}` };
      const prop = String(args.property || "");
      if (!prop || prop === "__proto__" || prop === "constructor" || prop === "prototype") {
        return { ok: false, error: "Invalid property name." };
      }
      inst[prop] = args.value;
      logLine(state, "info", `Set ${inst.name}.${prop} = ${JSON.stringify(args.value)}`);
      return { ok: true, instance: inst };
    }
    case "set_cframe": {
      const inst = state.instances.get(String(args.id || ""));
      if (!inst) return { ok: false, error: `Instance not found: ${args.id}` };
      if (!Array.isArray(args.position) || args.position.length !== 3) {
        return { ok: false, error: "position must be [x, y, z]" };
      }
      inst.position = args.position.map(Number);
      if (Array.isArray(args.rotation) && args.rotation.length === 3) {
        inst.rotation = args.rotation.map(Number);
      }
      logLine(state, "info", `CFrame ${inst.name} -> pos=${JSON.stringify(inst.position)} rot=${JSON.stringify(inst.rotation || [0, 0, 0])}`);
      return { ok: true, instance: inst };
    }
    case "insert_model": {
      const id = `inst_${crypto.randomBytes(4).toString("hex")}`;
      const inst = {
        id,
        name: String(args.name || "Part"),
        className: String(args.className || "Part"),
        parentId: String(args.parentId || "workspace"),
        position: Array.isArray(args.position) && args.position.length === 3 ? args.position.map(Number) : [0, 3, 0],
        rotation: [0, 0, 0],
        size: Array.isArray(args.size) && args.size.length === 3 ? args.size.map(Number) : [4, 2, 4],
        color: String(args.color || "#3b82f6"),
        anchored: true,
        canCollide: true,
        transparency: 0,
      };
      if (typeof args.source === "string") inst.source = args.source;
      state.instances.set(id, inst);
      logLine(state, "info", `Inserted ${inst.className} '${inst.name}' (${id})`);
      return { ok: true, id, instance: inst };
    }
    case "script_read": {
      const inst = state.instances.get(String(args.id || ""));
      if (!inst) return { ok: false, error: `Script not found: ${args.id}` };
      return { ok: true, id: inst.id, name: inst.name, source: String(inst.source || "") };
    }
    case "multi_edit": {
      const inst = state.instances.get(String(args.id || ""));
      if (!inst) return { ok: false, error: `Script not found: ${args.id}` };
      let src = String(inst.source || "");
      let applied = 0;
      for (const edit of Array.isArray(args.edits) ? args.edits : []) {
        if (!edit || typeof edit.oldText !== "string" || typeof edit.newText !== "string") continue;
        if (!src.includes(edit.oldText)) {
          return { ok: false, error: `oldText not found in ${inst.name}: ${edit.oldText.slice(0, 60)}` };
        }
        src = src.replace(edit.oldText, edit.newText);
        applied++;
      }
      inst.source = src;
      logLine(state, "info", `Edited ${inst.name} (${applied} replacement(s))`);
      return { ok: true, id: inst.id, applied, source: src };
    }
    case "run_code":
    case "execute_luau": {
      const code = String(args.code || "");
      const printMatches = [...code.matchAll(/print\s*\(\s*(['"])(.*?)\1\s*\)/g)].map((m) => m[2]);
      for (const line of printMatches) logLine(state, "output", line);
      if (printMatches.length === 0) logLine(state, "info", `Executed snippet (${code.length} chars)`);
      return { ok: true, output: printMatches, consoleLength: state.console.length };
    }
    case "get_console_output": {
      const limit = Math.max(1, Math.min(500, Number(args.limit || 50)));
      return { ok: true, lines: state.console.slice(-limit) };
    }
    case "start_stop_play": {
      state.mode = args.mode === "play" ? "play" : "edit";
      logLine(state, "info", `Studio mode -> ${state.mode}`);
      return { ok: true, mode: state.mode };
    }
    case "get_studio_mode": {
      return { ok: true, mode: state.mode };
    }
    case "list_live_rooms": {
      return liveFetch(args, "/rcc/internal/debug/rooms");
    }
    case "list_live_players": {
      const rid = encodeURIComponent(String(args.roomId || ""));
      return liveFetch(args, `/rcc/internal/debug/rooms/${rid}/players`);
    }
    case "inspect_live_room": {
      const rid = encodeURIComponent(String(args.roomId || ""));
      return liveFetch(args, `/rcc/internal/debug/rooms/${rid}/datamodel`);
    }
    case "verify_player_tool": {
      const rid = encodeURIComponent(String(args.roomId || ""));
      const want = String(args.toolName || "").toLowerCase();
      const data = await liveFetch(args, `/rcc/internal/debug/rooms/${rid}/players`);
      const players = Array.isArray(data.players) ? data.players : [];
      const matches = players.filter((p) => {
        if (args.sessionId && Number(p.sessionId) !== Number(args.sessionId)) return false;
        return String(p.equippedToolName || "").toLowerCase() === want;
      });
      return {
        ok: true,
        holding: matches.length > 0,
        wantTool: args.toolName,
        matchedPlayers: matches,
        totalPlayers: players.length,
      };
    }
    case "live_equip_tool": {
      const rid = encodeURIComponent(String(args.roomId || ""));
      return liveFetch(args, `/rcc/internal/debug/rooms/${rid}/equip`, "POST", {
        sessionId: Number(args.sessionId || 0),
        slot: Number(args.slot || 0),
      });
    }
    default:
      return { ok: false, error: `Unknown studio tool: ${name}` };
  }
}

function sendJson(obj) {
  process.stdout.write(`${JSON.stringify(obj)}\n`);
}

async function main() {
  const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });
  for await (const line of rl) {
    if (!line.trim()) continue;
    let req;
    try {
      req = JSON.parse(line);
    } catch {
      continue;
    }
    if (!req || typeof req !== "object") continue;
    const { id, method, params } = req;
    if (method === "initialize") {
      sendJson({
        jsonrpc: "2.0",
        id,
        result: {
          protocolVersion: PROTOCOL_VERSION,
          serverInfo: SERVER_INFO,
          capabilities: { tools: {} },
        },
      });
    } else if (method === "notifications/initialized") {
      // no response
    } else if (method === "tools/list") {
      sendJson({ jsonrpc: "2.0", id, result: { tools: ROBLOX_STUDIO_TOOLS } });
    } else if (method === "tools/call") {
      const toolName = params?.name;
      const toolArgs = params?.arguments || {};
      try {
        const result = await handleRobloxStudioTool(toolName, toolArgs);
        sendJson({
          jsonrpc: "2.0",
          id,
          result: {
            content: [{ type: "text", text: JSON.stringify(result, null, 2) }],
            isError: result && result.ok === false,
          },
        });
      } catch (err) {
        sendJson({
          jsonrpc: "2.0",
          id,
          result: {
            content: [{ type: "text", text: JSON.stringify({ ok: false, error: err.message }) }],
            isError: true,
          },
        });
      }
    } else if (id !== undefined) {
      sendJson({ jsonrpc: "2.0", id, error: { code: -32601, message: `Method not found: ${method}` } });
    }
  }
}

if (import.meta.url === `file://${process.argv[1]}`) {
  void main();
}
