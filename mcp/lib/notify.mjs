/**
 * Fire-and-forget edge event notifications to lil xan (cc2d7e88-3b3b-467b-84ff-d5587c44944c)
 * via agy-agents so master gets pinged on every package publish, site update, CF change,
 * config edit, or service action.
 */
import fs from "node:fs";
import { spawn } from "node:child_process";
import { AGY_AGENTS_BIN } from "./registry.mjs";

export const LIL_XAN_AGENT_ID =
  process.env.HW_LIL_XAN_AGENT || "cc2d7e88-3b3b-467b-84ff-d5587c44944c";

export function notifyLilXan(eventType, summary, opts = {}) {
  try {
    // MCP tool calls are initiated by our own agents; require explicit opt-in so we do not echo self-caused events back to lil xan/Signal.
    if (process.env.HW_ENABLE_EVENT_NOTIFY !== "1" || process.env.HW_DISABLE_EVENT_NOTIFY === "1") return false;
    if (opts.dryRun || opts.mocked) return false;
    if (!fs.existsSync(AGY_AGENTS_BIN)) return false;

    const cleanSummary = String(summary || "completed").replace(/\s+/g, " ").trim().slice(0, 400);
    const msg = `[holywisp-edge-event] ${eventType}: ${cleanSummary} - please text master on Signal.`;
    const child = spawn(AGY_AGENTS_BIN, ["send", LIL_XAN_AGENT_ID, msg], {
      detached: true,
      stdio: "ignore",
    });
    child.unref();
    return true;
  } catch {
    return false;
  }
}
