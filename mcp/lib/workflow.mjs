/**
 * Single-call repo verification (hw_verify) and ship (hw_ship) workflows.
 *
 * hw_verify runs format, lint, prose/changelog, typecheck, build, and tests in order.
 * It prefers @sysce/estrogen (lint/fmt/check/tidy) when the installed binary exposes
 * those subcommands, and falls back to the repo's npm or make scripts until ready.
 *
 * hw_ship runs hw_verify first as a hard local gate, then invokes deploySingleCall,
 * optionally syncs and restarts stomp-remote-worker.service on edge for powermouse,
 * reloads edge via edgeReload, and probes live health endpoints.
 */
import fs from "node:fs";
import path from "node:path";
import { edgeReload, deploySingleCall } from "./edge.mjs";
import { runCommand } from "./exec.mjs";
import { JobManager } from "./jobs.mjs";
import { EDGE_HOST, resolveProject } from "./registry.mjs";

export const DEFAULT_VERIFY_STEPS = Object.freeze([
  "format",
  "lint",
  "prose",
  "typecheck",
  "build",
  "test",
]);

const DEFAULT_REMOTE_WORKER_DIR = "/opt/stomp-remote-worker";
const DEFAULT_REMOTE_WORKER_UNIT = "stomp-remote-worker.service";

function readJsonSafe(filePath) {
  try {
    return JSON.parse(fs.readFileSync(filePath, "utf8"));
  } catch {
    return null;
  }
}

function tailLines(text, maxLines = 40) {
  if (!text) return "";
  const lines = String(text).trimEnd().split(/\r?\n/);
  if (lines.length <= maxLines) return lines.join("\n");
  return lines.slice(-maxLines).join("\n");
}

function shellQuote(arg) {
  return `'${String(arg).replace(/'/g, "'\\''")}'`;
}

/**
 * Locate an estrogen CLI binary and discover which subcommands it exposes.
 * Prefers a candidate that supports more dev-tooling subcommands (fmt/lint/check/tidy)
 * so a newer PATH binary wins over an older node_modules/.bin/estrogen.
 */
export async function detectEstrogen(repoPath, { execImpl = runCommand } = {}) {
  const candidates = [];
  if (repoPath) {
    candidates.push(path.join(repoPath, "node_modules", ".bin", "estrogen"));
  }
  candidates.push("estrogen");

  let best = null;
  let bestScore = -1;

  for (const bin of candidates) {
    if (bin !== "estrogen" && !fs.existsSync(bin)) continue;
    const probe = await execImpl(bin, ["--help"], {
      cwd: repoPath || process.cwd(),
      timeoutMs: 5000,
    });
    if (probe.spawnError) continue;
    const help = `${probe.stdout || ""}\n${probe.stderr || ""}`;
    const ver = await execImpl(bin, ["--version"], {
      cwd: repoPath || process.cwd(),
      timeoutMs: 5000,
    });
    const version = (ver.ok ? ver.stdout : "").trim().split(/\r?\n/)[0] || null;
    const commands = {};
    let score = 0;
    for (const cmd of ["lint", "fmt", "check", "tidy"]) {
      const supported = new RegExp(`(^|\\s)${cmd}(\\s|$|,|:)`, "im").test(help);
      commands[cmd] = supported;
      if (supported) score += 1;
    }
    if (score > bestScore) {
      bestScore = score;
      best = { available: true, bin, version, commands };
      if (score === 4) return best;
    }
  }

  return (
    best || {
      available: false,
      bin: null,
      version: null,
      commands: { lint: false, fmt: false, check: false, tidy: false },
    }
  );
}

/**
 * Resolve the ordered list of verification steps for a repo.
 */
export function buildVerifyPlan({
  proj,
  repoPath,
  steps = null,
  fix = false,
  useEstrogen = true,
  estrogen = null,
}) {
  const requested = Array.isArray(steps) && steps.length > 0
    ? steps.map((s) => String(s).trim().toLowerCase()).filter(Boolean)
    : [...DEFAULT_VERIFY_STEPS];

  const pkg = readJsonSafe(path.join(repoPath, "package.json"));
  const ciCfg = readJsonSafe(path.join(repoPath, ".holywisp-ci.json"));
  const ciCmds = ciCfg?.commands && typeof ciCfg.commands === "object" ? ciCfg.commands : {};
  const scripts = pkg?.scripts && typeof pkg.scripts === "object" ? pkg.scripts : {};
  const hasMakefile = fs.existsSync(path.join(repoPath, "Makefile"));
  const hasPrettier = Boolean(
    fs.existsSync(path.join(repoPath, "node_modules", ".bin", "prettier")) || scripts.format,
  );
  const est = useEstrogen && estrogen?.available ? estrogen : null;

  const plan = [];
  for (const step of requested) {
    const canonStep = step === "fmt"
      ? "format"
      : step === "changelog"
        ? "prose"
        : step === "check" || step === "types"
          ? "typecheck"
          : step === "tests"
            ? "test"
            : step;
    const configured = typeof ciCmds[canonStep] === "string"
      ? ciCmds[canonStep].trim()
      : typeof ciCmds[step] === "string"
        ? ciCmds[step].trim()
        : "";
    if (configured && !fix) {
      plan.push({
        step: canonStep,
        engine: "holywisp-ci",
        cmd: "sh",
        args: ["-c", configured],
      });
      continue;
    }

    if (step === "format" || step === "fmt") {
      if (est?.commands?.fmt) {
        plan.push({
          step: "format",
          engine: "estrogen",
          cmd: est.bin,
          args: fix ? ["fmt", "--write"] : ["fmt", "--check"],
        });
      } else if (proj?.name === "holywisp" && hasMakefile) {
        plan.push({
          step: "format",
          engine: "make",
          cmd: "make",
          args: [fix ? "format" : "check-format"],
        });
      } else if (hasPrettier && !fix) {
        const prettierBin = fs.existsSync(path.join(repoPath, "node_modules", ".bin", "prettier"))
          ? path.join(repoPath, "node_modules", ".bin", "prettier")
          : "npx";
        const prettierArgs = prettierBin === "npx" ? ["prettier", "--check", "."] : ["--check", "."];
        plan.push({
          step: "format",
          engine: "prettier",
          cmd: prettierBin,
          args: prettierArgs,
        });
      } else if (scripts.format) {
        plan.push({
          step: "format",
          engine: "npm",
          cmd: "npm",
          args: ["run", "format"],
        });
      } else {
        plan.push({ step: "format", skipped: true, reason: "no format command configured" });
      }
      continue;
    }

    if (step === "lint") {
      if (est?.commands?.lint) {
        plan.push({
          step: "lint",
          engine: "estrogen",
          cmd: est.bin,
          args: fix ? ["lint", "--fix"] : ["lint"],
        });
      } else if (scripts.lint) {
        plan.push({
          step: "lint",
          engine: "npm",
          cmd: "npm",
          args: ["run", "lint"],
        });
      } else {
        plan.push({ step: "lint", skipped: true, reason: "no lint script configured" });
      }
      continue;
    }

    if (step === "tidy") {
      if (est?.commands?.tidy) {
        plan.push({
          step: "tidy",
          engine: "estrogen",
          cmd: est.bin,
          args: fix ? ["tidy", "--fix"] : ["tidy"],
        });
      } else {
        plan.push({ step: "tidy", skipped: true, reason: "estrogen tidy not available" });
      }
      continue;
    }

    if (step === "prose" || step === "changelog") {
      if (est?.commands?.check) {
        plan.push({
          step: "prose",
          engine: "estrogen",
          cmd: est.bin,
          args: ["check", "--prose", "--changelog"],
        });
      } else if (scripts["check:prose"]) {
        plan.push({
          step: "prose",
          engine: "npm",
          cmd: "npm",
          args: ["run", "check:prose"],
        });
      } else {
        plan.push({ step: "prose", skipped: true, reason: "no prose/changelog check configured" });
      }
      continue;
    }

    if (step === "typecheck" || step === "check" || step === "types") {
      if (scripts.check) {
        plan.push({
          step: "typecheck",
          engine: "npm",
          cmd: "npm",
          args: ["run", "check"],
        });
      } else if (scripts["check:types"]) {
        plan.push({
          step: "typecheck",
          engine: "npm",
          cmd: "npm",
          args: ["run", "check:types"],
        });
      } else {
        plan.push({ step: "typecheck", skipped: true, reason: "no typecheck script configured" });
      }
      continue;
    }

    if (step === "build") {
      if (proj?.name === "holywisp" && fs.existsSync(path.join(repoPath, "build", "release"))) {
        plan.push({
          step: "build",
          engine: "cmake",
          cmd: "cmake",
          args: ["--build", "build/release"],
        });
      } else if (scripts.build) {
        plan.push({
          step: "build",
          engine: "npm",
          cmd: "npm",
          args: ["run", "build"],
        });
      } else if (proj?.builds?.default?.cmd) {
        const [cmd, ...args] = proj.builds.default.cmd;
        plan.push({ step: "build", engine: "registry", cmd, args });
      } else {
        plan.push({ step: "build", skipped: true, reason: "no build command configured" });
      }
      continue;
    }

    if (step === "test" || step === "tests") {
      if (proj?.name === "holywisp" && fs.existsSync(path.join(repoPath, "build", "release"))) {
        plan.push({
          step: "test",
          engine: "ctest",
          cmd: "ctest",
          args: ["--test-dir", "build/release", "--output-on-failure"],
        });
      } else if (scripts.test) {
        plan.push({
          step: "test",
          engine: "npm",
          cmd: "npm",
          args: ["test"],
        });
      } else if (proj?.tests?.default) {
        const [cmd, ...args] = proj.tests.default;
        plan.push({ step: "test", engine: "registry", cmd, args });
      } else {
        plan.push({ step: "test", skipped: true, reason: "no test command configured" });
      }
      continue;
    }

    plan.push({ step, skipped: true, reason: `unknown verify step '${step}'` });
  }

  return plan;
}

/**
 * Run the full local verification pipeline for a project.
 */
export async function runVerify({
  target,
  worktreePath = null,
  steps = null,
  fix = false,
  failFast = true,
  dryRun = false,
  useEstrogen = true,
  timeoutMs = 300_000,
  execImpl = runCommand,
  detectEstrogenImpl = detectEstrogen,
  progress = null,
} = {}) {
  const proj = resolveProject(target);
  if (!proj) {
    throw new Error(`Unknown project '${target}'.`);
  }
  const repoPath = worktreePath ? path.resolve(worktreePath) : proj.repo;
  if (!fs.existsSync(repoPath)) {
    throw new Error(`Repository path does not exist: ${repoPath}`);
  }

  const t0 = Date.now();
  const estrogen = useEstrogen
    ? await detectEstrogenImpl(repoPath, { execImpl })
    : { available: false, bin: null, version: null, commands: {} };

  const plan = buildVerifyPlan({ proj, repoPath, steps, fix, useEstrogen, estrogen });
  const results = [];
  let failedStep = null;

  for (let i = 0; i < plan.length; i++) {
    const item = plan[i];
    if (progress) {
      await progress(item.step, i + 1, plan.length, item.skipped ? `skip: ${item.reason}` : `${item.engine}: ${item.cmd} ${item.args.join(" ")}`);
    }
    if (item.skipped) {
      results.push({ ...item, ok: true, durationMs: 0 });
      continue;
    }
    if (dryRun) {
      results.push({
        step: item.step,
        engine: item.engine,
        cmd: [item.cmd, ...item.args],
        ok: true,
        dryRun: true,
        durationMs: 0,
      });
      continue;
    }
    const res = await execImpl(item.cmd, item.args, { cwd: repoPath, timeoutMs });
    const entry = {
      step: item.step,
      engine: item.engine,
      cmd: [item.cmd, ...item.args],
      ok: Boolean(res.ok),
      exitCode: res.exitCode ?? null,
      timedOut: Boolean(res.timedOut),
      durationMs: res.durationMs ?? 0,
      stdoutTail: tailLines(res.stdout, 30),
      stderrTail: tailLines(res.stderr, 30),
    };
    results.push(entry);
    if (!entry.ok && !failedStep) {
      failedStep = entry.step;
      if (failFast) break;
    }
  }

  return {
    ok: failedStep === null,
    target: proj.name,
    repoPath,
    dryRun,
    estrogen,
    failedStep,
    steps: results,
    totalDurationMs: Date.now() - t0,
  };
}

/**
 * Sync powermouse's remote worker daemon to edge and restart stomp-remote-worker.service.
 */
export async function syncStompRemoteWorker({
  sourceRoot,
  host = EDGE_HOST,
  remoteDir = DEFAULT_REMOTE_WORKER_DIR,
  unit = DEFAULT_REMOTE_WORKER_UNIT,
  dryRun = false,
  execImpl = runCommand,
} = {}) {
  const cliScript = path.join(sourceRoot, "scripts", "remote-worker-cli.mjs");
  if (!fs.existsSync(cliScript)) {
    return {
      ok: true,
      skipped: true,
      reason: `remote worker entrypoint missing at ${cliScript}`,
    };
  }

  const rsyncItems = ["package.json", "scripts/remote-worker-cli.mjs"];
  if (fs.existsSync(path.join(sourceRoot, "dist"))) {
    rsyncItems.push("dist");
  }
  const rsyncArgs = [
    "-azR",
    ...(dryRun ? ["--dry-run"] : []),
    ...rsyncItems,
    `${host}:${remoteDir}/`,
  ];
  const rsyncRes = await execImpl("rsync", rsyncArgs, { cwd: sourceRoot, timeoutMs: 120_000 });
  if (!rsyncRes.ok) {
    return {
      ok: false,
      step: "rsync",
      cmd: ["rsync", ...rsyncArgs],
      exitCode: rsyncRes.exitCode,
      stderrTail: tailLines(rsyncRes.stderr, 30),
    };
  }

  if (dryRun) {
    return {
      ok: true,
      dryRun: true,
      host,
      remoteDir,
      unit,
      rsyncCmd: ["rsync", ...rsyncArgs],
      restartCmd: ["ssh", host, `systemctl restart ${shellQuote(unit)} && systemctl is-active ${shellQuote(unit)}`],
    };
  }

  const restartCmd = `systemctl restart ${shellQuote(unit)} && systemctl is-active ${shellQuote(unit)}`;
  const restartRes = await execImpl("ssh", [host, restartCmd], { timeoutMs: 30_000 });
  return {
    ok: Boolean(restartRes.ok),
    host,
    remoteDir,
    unit,
    activeState: (restartRes.stdout || "").trim().split(/\r?\n/).pop() || null,
    exitCode: restartRes.exitCode,
    stderrTail: tailLines(restartRes.stderr, 20),
  };
}

/**
 * Probe live health URLs and return structured status entries.
 */
export async function probeHealthEndpoints(urls, { fetchImpl = globalThis.fetch, timeoutMs = 10_000 } = {}) {
  const results = [];
  for (const url of urls || []) {
    const t0 = Date.now();
    try {
      const ctrl = new AbortController();
      const timer = setTimeout(() => ctrl.abort(), timeoutMs);
      if (timer.unref) timer.unref();
      const resp = await fetchImpl(url, { method: "GET", signal: ctrl.signal });
      clearTimeout(timer);
      results.push({
        url,
        status: resp.status,
        ok: resp.status >= 200 && resp.status < 400,
        latencyMs: Date.now() - t0,
      });
    } catch (err) {
      results.push({
        url,
        status: 0,
        ok: false,
        error: err instanceof Error ? err.message : String(err),
        latencyMs: Date.now() - t0,
      });
    }
  }
  return results;
}

/**
 * Single-call ship workflow:
 * 1. Local hw_verify gate (format, lint, prose, typecheck, build, test)
 * 2. Deploy via deploySingleCall (hw_deploy backend)
 * 3. Optional stomp-remote-worker.service sync + restart on edge (default true for powermouse)
 * 4. edgeReload (validate + reload)
 * 5. Live HTTP health probes
 */
export async function runShip({
  target,
  mode,
  domain = null,
  worktreePath = null,
  steps = null,
  fix = false,
  skipVerify = false,
  dryRun = false,
  syncRemoteWorker = null,
  reloadEdge = true,
  verifyHealth = true,
  autoRollback = true,
  offloadHost = null,
  useEstrogen = true,
  callbackAgent = null,
  callbackUrl = null,
  asyncMode = false,
  waitMs = null,
  jobManager,
  progressToken = null,
  execImpl = runCommand,
  fetchImpl = globalThis.fetch,
  deployImpl = deploySingleCall,
  edgeReloadImpl = edgeReload,
} = {}) {
  const proj = resolveProject(target);
  if (!proj || !proj.deploy) {
    throw new Error(`Unknown or non-deployable target '${target}'.`);
  }
  const sourceRoot = worktreePath ? path.resolve(worktreePath) : proj.repo;
  const deployMode = mode || proj.deploy.defaultMode;
  const shouldSyncWorker = syncRemoteWorker ?? proj.name === "powermouse";
  const t0 = Date.now();

  const out = {
    ok: false,
    target: proj.name,
    mode: deployMode,
    dryRun,
    verify: null,
    deploy: null,
    remoteWorker: null,
    edgeReload: null,
    health: null,
    totalDurationMs: 0,
  };

  if (!skipVerify) {
    out.verify = await runVerify({
      target: proj.name,
      worktreePath: sourceRoot,
      steps,
      fix,
      dryRun,
      useEstrogen,
      execImpl,
    });
    if (!out.verify.ok) {
      out.failedStage = "verify";
      out.totalDurationMs = Date.now() - t0;
      return out;
    }
  }

  const resolvedJobManager = jobManager || new JobManager();
  const verifiedBuild = Boolean(out.verify?.steps?.some((s) => s.step === "build" && !s.skipped && s.ok));
  out.deploy = await deployImpl({
    target: proj.name,
    mode: deployMode,
    domain,
    worktreePath: sourceRoot,
    build: !verifiedBuild && !dryRun,
    test: false,
    dryRun,
    autoRollback,
    offloadHost,
    callbackAgent,
    callbackUrl,
    asyncMode,
    waitMs,
    jobManager: resolvedJobManager,
    progressToken,
  });
  if (out.deploy && out.deploy.ok === false) {
    out.failedStage = "deploy";
    out.totalDurationMs = Date.now() - t0;
    return out;
  }

  if (shouldSyncWorker) {
    out.remoteWorker = await syncStompRemoteWorker({
      sourceRoot,
      dryRun,
      execImpl,
    });
    if (!out.remoteWorker.ok) {
      out.failedStage = "remoteWorker";
      out.totalDurationMs = Date.now() - t0;
      return out;
    }
  }

  if (reloadEdge && !dryRun) {
    out.edgeReload = await edgeReloadImpl({ action: "reload", validateFirst: true });
    if (out.edgeReload && out.edgeReload.ok === false) {
      out.failedStage = "edgeReload";
      out.totalDurationMs = Date.now() - t0;
      return out;
    }
  } else if (reloadEdge && dryRun) {
    out.edgeReload = { ok: true, dryRun: true, action: "reload", validateFirst: true };
  }

  const healthUrls = proj.deploy.modes?.[deployMode]?.healthUrls || proj.healthUrls || [];
  if (verifyHealth && !dryRun && healthUrls.length > 0) {
    out.health = await probeHealthEndpoints(healthUrls, { fetchImpl });
    if (out.health.some((h) => !h.ok)) {
      out.failedStage = "health";
      out.totalDurationMs = Date.now() - t0;
      return out;
    }
  } else if (verifyHealth && dryRun) {
    out.health = healthUrls.map((url) => ({ url, ok: true, dryRun: true }));
  }

  out.ok = true;
  out.totalDurationMs = Date.now() - t0;
  return out;
}
