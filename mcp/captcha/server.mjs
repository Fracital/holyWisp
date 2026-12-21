#!/usr/bin/env node
/**
 * holywisp-captcha-mcp: JSON-RPC 2.0 stdio MCP server (and route module for
 * mcp/server.mjs) for the holyWisp captcha conveyor belt.
 *
 * Corpus privacy model:
 * - Talks ONLY to the local holyWisp C captcha service over loopback HTTP
 *   (127.0.0.1) or a local Unix socket; never reads corpus files off disk.
 * - No tool response ever returns an answer set, solution hash, tile seed,
 *   or enumerable corpus path/URL.
 */
import fs from "node:fs";
import path from "node:path";
import readline from "node:readline";
import { fileURLToPath } from "node:url";
import {
  CaptchaConveyorClient,
  CHALLENGE_FAMILIES,
  DEFAULT_CAPTCHA_URL,
  MAX_DIFFICULTY,
  MAX_GENERATE_TILES,
  MIN_DIFFICULTY,
} from "./lib/conveyor.mjs";

const SERVER_INFO = {
  name: "holywisp-captcha-mcp",
  version: "1.0.0",
};

const PROTOCOL_VERSION = "2024-11-05";

export const CAPTCHA_TOOLS = Object.freeze([
  {
    name: "captcha_status",
    description:
      "Read-only conveyor belt stats from the local holyWisp captcha service: pool depth, generated total, served total, dropped total, current generation rate, mode (idle/ramping/active), and configured watermarks.",
    inputSchema: {
      type: "object",
      properties: {},
    },
  },
  {
    name: "captcha_generate_tiles",
    description:
      "Generate N procedural tiles (bounded, 1..1000) using an explicit seed for reproducibility. Returns tile metadata (class, difficulty, bytes) only — never corpus paths, URLs, or the seed.",
    inputSchema: {
      type: "object",
      required: ["seed"],
      properties: {
        count: {
          type: "integer",
          minimum: 1,
          maximum: MAX_GENERATE_TILES,
          description: `Number of tiles to generate (1..${MAX_GENERATE_TILES}, default 10).`,
        },
        seed: {
          oneOf: [{ type: "string" }, { type: "integer" }],
          description: "Explicit deterministic seed for reproducibility (never echoed in response).",
        },
        difficulty: {
          type: "integer",
          minimum: MIN_DIFFICULTY,
          maximum: MAX_DIFFICULTY,
          description: `Target difficulty (${MIN_DIFFICULTY}..${MAX_DIFFICULTY}, default 5).`,
        },
      },
    },
  },
  {
    name: "captcha_make_challenge",
    description:
      "Build one captcha challenge of a given family (grid-select, dot-target, count, odd-one-out, sequence) at a chosen difficulty. Returns ONLY the client-safe payload (challengeId, imageRef, query, expectedCount, expiresAt) — NEVER the answer set, seed, or tile labels.",
    inputSchema: {
      type: "object",
      required: ["family"],
      properties: {
        family: {
          type: "string",
          enum: [...CHALLENGE_FAMILIES],
          description: `Challenge family: ${CHALLENGE_FAMILIES.join(", ")}.`,
        },
        difficulty: {
          type: "integer",
          minimum: MIN_DIFFICULTY,
          maximum: MAX_DIFFICULTY,
          description: `Challenge difficulty (${MIN_DIFFICULTY}..${MAX_DIFFICULTY}, default 5).`,
        },
      },
    },
  },
  {
    name: "captcha_verify",
    description:
      "Verify a proposed answer against a challengeId via the local holyWisp C captcha service over loopback HTTP. Returns accept/reject verdict and reasonCode only.",
    inputSchema: {
      type: "object",
      required: ["challengeId", "answer"],
      properties: {
        challengeId: {
          type: "string",
          description: "Opaque challenge identifier returned by captcha_make_challenge.",
        },
        answer: {
          description: "Proposed answer (array of tile indices, integer target index, or ordered sequence).",
        },
      },
    },
  },
  {
    name: "captcha_audit",
    description:
      "Health and quality audit report for the captcha conveyor: tiles generated per class, difficulty distribution, pending challenge count, pool age distribution, and detected anomalies (e.g. missing classes, stalled refill).",
    inputSchema: {
      type: "object",
      properties: {},
    },
  },
  {
    name: "captcha_export_sheet",
    description:
      "Render a PNG tile contact sheet for HUMAN visual inspection (debugging/eyeball tool). Requires explicit human_review: true, is strictly rate-limited, and writes to a private non-web-servable temp path.",
    inputSchema: {
      type: "object",
      required: ["human_review"],
      properties: {
        human_review: {
          type: "boolean",
          const: true,
          description: "Explicit human review gate; MUST be boolean true.",
        },
        count: {
          type: "integer",
          minimum: 1,
          maximum: 100,
          description: "Number of tiles to include in the review sheet (1..100, default 9).",
        },
        columns: {
          type: "integer",
          minimum: 1,
          maximum: 16,
          description: "Grid columns for the sheet (1..16, default ceil(sqrt(count))).",
        },
        difficulty: {
          type: "integer",
          minimum: MIN_DIFFICULTY,
          maximum: MAX_DIFFICULTY,
          description: `Difficulty for rendered sample tiles (${MIN_DIFFICULTY}..${MAX_DIFFICULTY}, default 5).`,
        },
        seed: {
          oneOf: [{ type: "string" }, { type: "integer" }],
          description: "Optional deterministic seed for reproducing a visual bug (never echoed in response).",
        },
      },
    },
  },
]);

let sharedDefaultClient = null;

function resolveClient(ctx = {}) {
  if (ctx?.captchaClient) return ctx.captchaClient;
  if (ctx?.captchaRuntime?.client) return ctx.captchaRuntime.client;
  if (ctx?.captchaOptions) return new CaptchaConveyorClient(ctx.captchaOptions);
  if (!sharedDefaultClient) {
    sharedDefaultClient = new CaptchaConveyorClient({
      baseUrl: process.env.HW_CAPTCHA_URL || DEFAULT_CAPTCHA_URL,
      socketPath: process.env.HW_CAPTCHA_SOCKET || null,
    });
  }
  return sharedDefaultClient;
}

export function createCaptchaRuntime(options = {}) {
  const client = new CaptchaConveyorClient(options);
  return { client };
}

export async function executeCaptchaTool(name, args = {}, ctx = {}) {
  const client = resolveClient(ctx);
  let data;
  switch (name) {
    case "captcha_status":
      data = await client.getStatus(args);
      break;
    case "captcha_generate_tiles":
      data = await client.generateTiles(args);
      break;
    case "captcha_make_challenge":
      data = await client.makeChallenge(args);
      break;
    case "captcha_verify":
      data = await client.verifyChallenge(args);
      break;
    case "captcha_audit":
      data = await client.auditHealth(args);
      break;
    case "captcha_export_sheet":
      data = await client.exportSheet(args);
      break;
    default:
      throw new Error(`Unknown captcha tool: ${name}`);
  }
  return {
    data,
    content: [{ type: "text", text: JSON.stringify(data, null, 2) }],
  };
}

export async function handleCaptchaRpcMessage(msg, runtime = createCaptchaRuntime()) {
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
      result: { tools: CAPTCHA_TOOLS },
    };
  }

  if (method === "tools/call") {
    const toolName = params?.name;
    const toolArgs = params?.arguments || {};
    try {
      const out = await executeCaptchaTool(toolName, toolArgs, { captchaRuntime: runtime });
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
  const runtime = createCaptchaRuntime();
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
      .then(() => handleCaptchaRpcMessage(parsed, runtime))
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
