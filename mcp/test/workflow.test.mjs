import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { buildVerifyPlan, detectEstrogen, runShip, runVerify } from "../lib/workflow.mjs";
import { executeTool, HOLYWISP_TOOLS } from "../server.mjs";

function makeTempRepo(pkg = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "hw-workflow-test-"));
  fs.writeFileSync(path.join(dir, "package.json"), JSON.stringify(pkg, null, 2));
  return dir;
}

test("mcp/server exposes hw_verify and hw_ship tool definitions", () => {
  const names = new Set(HOLYWISP_TOOLS.map((t) => t.name));
  assert.ok(names.has("hw_verify"));
  assert.ok(names.has("hw_ship"));
});

test("buildVerifyPlan falls back to repo npm scripts when estrogen is unavailable", () => {
  const dir = makeTempRepo({
    scripts: {
      format: "prettier --write .",
      lint: "eslint src",
      "check:prose": "node scripts/check-prose.mjs",
      check: "tsc --noEmit",
      build: "node build.js",
      test: "node test/run.mjs",
    },
  });
  try {
    const plan = buildVerifyPlan({
      proj: { name: "powermouse", repo: dir },
      repoPath: dir,
      estrogen: { available: false, bin: null, commands: {} },
    });
    assert.deepEqual(
      plan.map((p) => [p.step, p.engine]),
      [
        ["format", "prettier"],
        ["lint", "npm"],
        ["prose", "npm"],
        ["typecheck", "npm"],
        ["build", "npm"],
        ["test", "npm"],
      ],
    );
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("buildVerifyPlan prefers @sysce/estrogen subcommands when available", () => {
  const dir = makeTempRepo({
    scripts: {
      format: "prettier --write .",
      lint: "eslint src",
      "check:prose": "node scripts/check-prose.mjs",
      check: "tsc --noEmit",
      build: "node build.js",
      test: "node test/run.mjs",
    },
  });
  try {
    const plan = buildVerifyPlan({
      proj: { name: "powermouse", repo: dir },
      repoPath: dir,
      estrogen: {
        available: true,
        bin: "/usr/local/bin/estrogen",
        commands: { fmt: true, lint: true, tidy: true, check: true },
      },
    });
    assert.deepEqual(
      plan.map((p) => [p.step, p.engine, p.args]),
      [
        ["format", "estrogen", ["fmt", "--check"]],
        ["lint", "estrogen", ["lint"]],
        ["prose", "estrogen", ["check", "--prose", "--changelog"]],
        ["typecheck", "npm", ["run", "check"]],
        ["build", "npm", ["run", "build"]],
        ["test", "npm", ["test"]],
      ],
    );
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("runShip stops at verify gate and never calls deployImpl on failure", async () => {
  const dir = makeTempRepo({ scripts: { lint: "eslint src" } });
  let deployCalled = false;
  try {
    const res = await runShip({
      target: "powermouse",
      worktreePath: dir,
      steps: ["lint"],
      useEstrogen: false,
      execImpl: async () => ({ ok: false, exitCode: 1, stdout: "", stderr: "lint failed", durationMs: 5 }),
      deployImpl: async () => {
        deployCalled = true;
        return { ok: true };
      },
    });
    assert.equal(res.ok, false);
    assert.equal(res.failedStage, "verify");
    assert.equal(deployCalled, false);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("runShip executes verify, deploy, remote worker sync/restart, edgeReload, and health probes", async () => {
  const dir = makeTempRepo({ scripts: { lint: "eslint src", build: "node build.js" } });
  fs.mkdirSync(path.join(dir, "scripts"), { recursive: true });
  fs.writeFileSync(path.join(dir, "scripts", "remote-worker-cli.mjs"), "// worker\n");
  const calls = [];
  try {
    const res = await runShip({
      target: "powermouse",
      mode: "so",
      worktreePath: dir,
      steps: ["lint", "build"],
      useEstrogen: false,
      execImpl: async (cmd, args) => {
        calls.push([cmd, ...args]);
        return { ok: true, exitCode: 0, stdout: "active\n", stderr: "", durationMs: 3 };
      },
      deployImpl: async (opts) => {
        calls.push(["deploy", opts.target, opts.mode, opts.build]);
        return { ok: true, target: opts.target, mode: opts.mode };
      },
      edgeReloadImpl: async (opts) => {
        calls.push(["edgeReload", opts.action, opts.validateFirst]);
        return { ok: true };
      },
      fetchImpl: async (url) => {
        calls.push(["fetch", url]);
        return { status: 200 };
      },
    });
    assert.equal(res.ok, true);
    assert.equal(res.verify.ok, true);
    assert.equal(res.deploy.ok, true);
    assert.equal(res.remoteWorker.ok, true);
    assert.equal(res.remoteWorker.activeState, "active");
    assert.equal(res.edgeReload.ok, true);
    assert.ok(res.health.every((h) => h.ok && h.status === 200));
    assert.ok(calls.some((c) => c[0] === "rsync"));
    assert.ok(calls.some((c) => c[0] === "ssh" && c[2].includes("stomp-remote-worker.service")));
    assert.ok(calls.some((c) => c[0] === "edgeReload"));
    assert.ok(calls.some((c) => c[0] === "fetch"));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("detectEstrogen prefers candidate exposing more subcommands over older local bin", async () => {
  const dir = makeTempRepo();
  const binDir = path.join(dir, "node_modules", ".bin");
  fs.mkdirSync(binDir, { recursive: true });
  const localBin = path.join(binDir, "estrogen");
  fs.writeFileSync(localBin, "#!/bin/sh\n");
  try {
    const res = await detectEstrogen(dir, {
      execImpl: async (bin, args) => {
        if (bin === localBin && args[0] === "--help") {
          return { ok: true, stdout: "Commands:\n  build  obfuscate\n", stderr: "" };
        }
        if (bin === "estrogen" && args[0] === "--help") {
          return { ok: true, stdout: "Commands:\n  lint\n  fmt\n  check\n  tidy\n", stderr: "" };
        }
        return { ok: true, stdout: "estrogen 0.5.9\n", stderr: "" };
      },
    });
    assert.equal(res.available, true);
    assert.equal(res.bin, "estrogen");
    assert.deepEqual(res.commands, { lint: true, fmt: true, check: true, tidy: true });
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("runShip defaults jobManager when omitted by direct callers", async () => {
  const dir = makeTempRepo({ scripts: { lint: "eslint src" } });
  let gotJobManager = null;
  try {
    const res = await runShip({
      target: "powermouse",
      worktreePath: dir,
      steps: ["lint"],
      useEstrogen: false,
      reloadEdge: false,
      verifyHealth: false,
      syncRemoteWorker: false,
      execImpl: async () => ({ ok: true, exitCode: 0, stdout: "", stderr: "", durationMs: 1 }),
      deployImpl: async (opts) => {
        gotJobManager = opts.jobManager;
        return { ok: true };
      },
    });
    assert.equal(res.ok, true);
    assert.equal(typeof gotJobManager?.createJob, "function");
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("executeTool supports hw_verify dryRun end-to-end", async () => {
  const out = await executeTool("hw_verify", {
    target: "holywisp",
    steps: ["format", "build", "test"],
    dryRun: true,
    useEstrogen: false,
  });
  assert.equal(out.data.ok, true);
  assert.equal(out.data.dryRun, true);
  assert.deepEqual(
    out.data.steps.map((s) => s.step),
    ["format", "build", "test"],
  );
});
