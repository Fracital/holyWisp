#!/usr/bin/env node
/**
 * holywisp-roblox-api-mcp: JSON-RPC 2.0 stdio MCP server (and route module for
 * mcp/server.mjs) for querying ANY past or present Roblox class, property,
 * method, event, enum, deprecated/legacy API (2006-2026), Creator Docs / Fandom
 * Roblox Wiki article, and Luau engine compatibility diff.
 */
import fs from "node:fs";
import path from "node:path";
import readline from "node:readline";
import { fileURLToPath } from "node:url";
import {
  DEFAULT_API_DUMP_URL,
  DEFAULT_CACHE_DIR,
  DEFAULT_CACHE_TTL_MS,
  getClassReflection,
  getEnumInfo,
  loadApiDump,
  searchApi,
} from "./lib/api_dump.mjs";
import { DEFAULT_ENGINE_API_C_PATH, scanScriptCompatibility } from "./lib/compat.mjs";
import { lookupRobloxWiki } from "./lib/wiki.mjs";

const SERVER_INFO = {
  name: "holywisp-roblox-api-mcp",
  version: "1.0.0",
};

const PROTOCOL_VERSION = "2024-11-05";

export const ROBLOX_API_TOOLS = Object.freeze([
  {
    name: "roblox_api_class",
    description:
      "Full Roblox class reflection from live API-Dump.json + 2006-2026 legacy table: superclass chain, subclasses, properties, methods, events, callbacks, tags (Deprecated, ReadOnly, NotScriptable, Hidden), and historical aliases/notes.",
    inputSchema: {
      type: "object",
      required: ["name"],
      properties: {
        name: {
          type: "string",
          description: "Roblox class name (e.g. BasePart, Workspace, Players, HopperBin, Hint, BodyVelocity).",
        },
        includeInherited: {
          type: "boolean",
          description: "Include members inherited from superclasses (default true).",
        },
        includeDeprecated: {
          type: "boolean",
          description: "Include Deprecated members (default true).",
        },
      },
    },
  },
  {
    name: "roblox_api_search",
    description:
      "Instant search across all Roblox classes, properties, methods, events, callbacks, enums, enum items, and 2006-2026 legacy/deprecated APIs.",
    inputSchema: {
      type: "object",
      required: ["query"],
      properties: {
        query: {
          type: "string",
          description: "Substring or exact API name to search for.",
        },
        kind: {
          type: "string",
          enum: ["all", "class", "member", "property", "method", "event", "callback", "enum", "legacy", "global"],
          description: "Filter results by API kind (default 'all').",
        },
        includeDeprecated: {
          type: "boolean",
          description: "Include deprecated APIs in search results (default true).",
        },
        limit: {
          type: "integer",
          minimum: 1,
          maximum: 200,
          description: "Maximum number of results to return (default 25).",
        },
      },
    },
  },
  {
    name: "roblox_api_enum",
    description:
      "Look up a Roblox Enum and all its EnumItem names, integer values, tags, and LegacyNames (e.g. Material, PartType, HumanoidStateType).",
    inputSchema: {
      type: "object",
      required: ["name"],
      properties: {
        name: {
          type: "string",
          description: "Roblox Enum name (with or without 'Enum.' prefix).",
        },
      },
    },
  },
  {
    name: "roblox_api_wiki",
    description:
      "Live read-only documentation lookup across Roblox Creator Docs, Fandom Roblox Wiki (roblox.fandom.com/api.php), and cached API-Dump context, returning clean structured text and sections.",
    inputSchema: {
      type: "object",
      required: ["topic"],
      properties: {
        topic: {
          type: "string",
          description: "Roblox class, enum, legacy API, or wiki article title/topic.",
        },
        source: {
          type: "string",
          enum: ["auto", "creator-docs", "fandom", "api-dump"],
          description: "Preferred source: 'auto' (default), 'creator-docs', 'fandom', or 'api-dump'.",
        },
      },
    },
  },
  {
    name: "roblox_api_compat_diff",
    description:
      "Static scanner over any Lua/Luau script listing every Roblox service, class, method, property, global, enum, datatype, and legacy API used, cross-referenced against API-Dump.json and holyWisp's src/engine/luau_roblox_api.c to flag missing or deprecated APIs.",
    inputSchema: {
      type: "object",
      required: ["scriptSource"],
      properties: {
        scriptSource: {
          type: "string",
          description: "Raw Lua/Luau script source code to analyze.",
        },
      },
    },
  },
]);

export function createRobloxApiRuntime(options = {}) {
  return {
    apiDumpUrl: options.apiDumpUrl || DEFAULT_API_DUMP_URL,
    cacheDir: options.cacheDir || DEFAULT_CACHE_DIR,
    ttlMs: options.ttlMs ?? DEFAULT_CACHE_TTL_MS,
    fetchImpl: options.fetchImpl || globalThis.fetch,
    engineSourcePath: options.engineSourcePath || DEFAULT_ENGINE_API_C_PATH,
    apiIndex: options.apiIndex || null,
  };
}

let sharedDefaultRuntime = null;

function resolveRuntime(ctx = {}) {
  if (ctx?.robloxApiRuntime) return ctx.robloxApiRuntime;
  if (ctx?.robloxApiOptions) return createRobloxApiRuntime(ctx.robloxApiOptions);
  if (ctx?.fetchImpl) {
    return createRobloxApiRuntime({ fetchImpl: ctx.fetchImpl });
  }
  if (!sharedDefaultRuntime) {
    sharedDefaultRuntime = createRobloxApiRuntime();
  }
  return sharedDefaultRuntime;
}

async function ensureIndex(runtime) {
  if (runtime.apiIndex) return runtime.apiIndex;
  const idx = await loadApiDump({
    url: runtime.apiDumpUrl,
    cacheDir: runtime.cacheDir,
    ttlMs: runtime.ttlMs,
    fetchImpl: runtime.fetchImpl,
  });
  runtime.apiIndex = idx;
  return idx;
}

export async function executeRobloxApiTool(name, args = {}, ctx = {}) {
  const runtime = resolveRuntime(ctx);
  let data;

  switch (name) {
    case "roblox_api_class": {
      const idx = await ensureIndex(runtime);
      data = getClassReflection(idx, args.name, {
        includeInherited: args.includeInherited ?? true,
        includeDeprecated: args.includeDeprecated ?? true,
      });
      break;
    }
    case "roblox_api_search": {
      const idx = await ensureIndex(runtime);
      data = searchApi(idx, args.query, {
        kind: args.kind || "all",
        includeDeprecated: args.includeDeprecated ?? true,
        limit: args.limit ?? 25,
      });
      break;
    }
    case "roblox_api_enum": {
      const idx = await ensureIndex(runtime);
      data = getEnumInfo(idx, args.name);
      break;
    }
    case "roblox_api_wiki": {
      let idx = null;
      try {
        idx = await ensureIndex(runtime);
      } catch {
        idx = null;
      }
      data = await lookupRobloxWiki(args.topic, {
        source: args.source || "auto",
        index: idx,
        cacheDir: runtime.cacheDir,
        ttlMs: runtime.ttlMs,
        fetchImpl: runtime.fetchImpl,
      });
      break;
    }
    case "roblox_api_compat_diff": {
      const idx = await ensureIndex(runtime);
      data = scanScriptCompatibility(args.scriptSource, {
        index: idx,
        engineSourcePath: runtime.engineSourcePath,
      });
      break;
    }
    default:
      throw new Error(`Unknown roblox_api tool: ${name}`);
  }

  return {
    data,
    content: [{ type: "text", text: JSON.stringify(data, null, 2) }],
  };
}

export async function handleRobloxApiRpcMessage(msg, runtime = createRobloxApiRuntime()) {
  if (!msg || typeof msg !== "object") return null;
  const { id, method, params } = msg;

  if (method === "notifications/initialized" || method === "notifications/cancelled") {
    return null;
  }

  if (method === "initialize") {
    return {
      jsonrpc: "2.0",
      id,
      result: {
        protocolVersion: PROTOCOL_VERSION,
        capabilities: {
          tools: {},
        },
        serverInfo: SERVER_INFO,
      },
    };
  }

  if (method === "ping") {
    return { jsonrpc: "2.0", id, result: {} };
  }

  if (method === "tools/list") {
    return {
      jsonrpc: "2.0",
      id,
      result: { tools: ROBLOX_API_TOOLS },
    };
  }

  if (method === "tools/call") {
    const toolName = params?.name;
    const toolArgs = params?.arguments || {};
    try {
      const out = await executeRobloxApiTool(toolName, toolArgs, { robloxApiRuntime: runtime });
      const isErr = out.data && out.data.ok === false;
      return {
        jsonrpc: "2.0",
        id,
        result: {
          content: out.content,
          isError: Boolean(isErr),
        },
      };
    } catch (err) {
      return {
        jsonrpc: "2.0",
        id,
        result: {
          content: [{ type: "text", text: `Error: ${err?.message || String(err)}` }],
          isError: true,
        },
      };
    }
  }

  if (id === undefined) return null;
  return {
    jsonrpc: "2.0",
    id,
    error: { code: -32601, message: `Method not found: ${method}` },
  };
}

function startStdioServer() {
  const runtime = createRobloxApiRuntime();
  const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });
  let rpcQueue = Promise.resolve();
  rl.on("line", (line) => {
    const trimmed = line.trim();
    if (!trimmed) return;
    let parsed;
    try {
      parsed = JSON.parse(trimmed);
    } catch {
      return;
    }
    rpcQueue = rpcQueue
      .then(() => handleRobloxApiRpcMessage(parsed, runtime))
      .then((resp) => {
        if (resp) {
          process.stdout.write(`${JSON.stringify(resp)}\n`);
        }
      })
      .catch(() => {});
  });
}

const isMain =
  process.argv[1] && path.resolve(fs.realpathSync(process.argv[1])) === path.resolve(fileURLToPath(import.meta.url));
if (isMain) {
  startStdioServer();
}
