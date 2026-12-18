/**
 * Safe subprocess execution with explicit argv arrays, streaming line callbacks, and output limits.
 */
import { spawn } from "node:child_process";

const MAX_CAPTURE_BYTES = 512 * 1024;

function appendCapped(existing, chunk) {
  if (existing.length >= MAX_CAPTURE_BYTES) return existing;
  const remaining = MAX_CAPTURE_BYTES - existing.length;
  return existing + chunk.slice(0, remaining);
}

export function runCommand(cmd, args = [], options = {}) {
  const {
    cwd = process.cwd(),
    env = process.env,
    timeoutMs = 300_000,
    onLine = null,
    input = null,
  } = options;

  const t0 = Date.now();
  return new Promise((resolve) => {
    let stdout = "";
    let stderr = "";
    let settled = false;
    let timedOut = false;

    const spawnCmd =
      process.platform === "win32" && /^(npm|npx|pnpm|corepack)$/i.test(cmd) ? `${cmd}.cmd` : cmd;
    const child = spawn(spawnCmd, args, {
      cwd,
      env,
      stdio: ["pipe", "pipe", "pipe"],
      windowsHide: true,
    });

    const timer = timeoutMs > 0
      ? setTimeout(() => {
          timedOut = true;
          try {
            child.kill("SIGTERM");
          } catch {}
          setTimeout(() => {
            try {
              child.kill("SIGKILL");
            } catch {}
          }, 2000).unref();
        }, timeoutMs)
      : null;

    if (timer) timer.unref();

    const feedLines = (streamName, chunkText, carryRef) => {
      if (!onLine) return;
      carryRef.buf += chunkText;
      let nl;
      while ((nl = carryRef.buf.indexOf("\n")) !== -1) {
        const line = carryRef.buf.slice(0, nl).replace(/\r$/, "");
        carryRef.buf = carryRef.buf.slice(nl + 1);
        try {
          onLine(line, streamName);
        } catch {}
      }
    };

    const outCarry = { buf: "" };
    const errCarry = { buf: "" };

    child.stdout.setEncoding("utf8");
    child.stderr.setEncoding("utf8");

    child.stdout.on("data", (chunk) => {
      stdout = appendCapped(stdout, chunk);
      feedLines("stdout", chunk, outCarry);
    });

    child.stderr.on("data", (chunk) => {
      stderr = appendCapped(stderr, chunk);
      feedLines("stderr", chunk, errCarry);
    });

    child.on("error", (err) => {
      if (settled) return;
      settled = true;
      if (timer) clearTimeout(timer);
      resolve({
        ok: false,
        exitCode: null,
        signal: null,
        timedOut,
        durationMs: Date.now() - t0,
        stdout,
        stderr: stderr || err.message,
        spawnError: err.message,
      });
    });

    child.on("close", (code, signal) => {
      if (settled) return;
      settled = true;
      if (timer) clearTimeout(timer);
      if (onLine && outCarry.buf) onLine(outCarry.buf, "stdout");
      if (onLine && errCarry.buf) onLine(errCarry.buf, "stderr");
      resolve({
        ok: code === 0 && !timedOut,
        exitCode: code,
        signal,
        timedOut,
        durationMs: Date.now() - t0,
        stdout,
        stderr: timedOut ? `${stderr}\nProcess timed out after ${timeoutMs}ms` : stderr,
      });
    });

    if (input !== null && input !== undefined) {
      child.stdin.write(input);
    }
    child.stdin.end();
  });
}
