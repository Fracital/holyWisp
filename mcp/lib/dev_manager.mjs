/**
 * Local dev server lifecycle manager across projects, holyWisp static previews, and git worktrees.
 */
import { spawn, spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import net from "node:net";
import path from "node:path";
import { parseDiagnostics, tailLines } from "./diagnostics.mjs";
import { HOLYWISP_RELEASE_BIN, resolveProject, STATE_ROOT } from "./registry.mjs";

const DEV_DIR = path.join(STATE_ROOT, "dev");
const DEV_RETENTION_MS = 7 * 86400 * 1000;

function ensureDevDir() {
  fs.mkdirSync(DEV_DIR, { recursive: true });
}

function pruneOldDevFiles() {
  ensureDevDir();
  const cutoff = Date.now() - DEV_RETENTION_MS;
  for (const name of fs.readdirSync(DEV_DIR)) {
    const full = path.join(DEV_DIR, name);
    try {
      const st = fs.statSync(full);
      if (!st.isFile() || st.mtimeMs >= cutoff) continue;
      if (name.endsWith(".json")) {
        const meta = JSON.parse(fs.readFileSync(full, "utf8"));
        if (isPidAlive(meta.pid)) continue;
      }
      fs.unlinkSync(full);
    } catch {}
  }
}

function devMetaPath(id) {
  return path.join(DEV_DIR, `${id}.json`);
}

function devLogPath(id) {
  return path.join(DEV_DIR, `${id}.log`);
}

function devConfigPath(id) {
  return path.join(DEV_DIR, `${id}.nginx.conf`);
}

function isPidAlive(pid) {
  if (!pid || !Number.isInteger(pid) || pid <= 1) return false;
  try {
    process.kill(pid, 0);
    return true;
  } catch {
    return false;
  }
}

export function allocatePort(host = "127.0.0.1") {
  return new Promise((resolve, reject) => {
    const srv = net.createServer();
    srv.unref();
    srv.on("error", reject);
    srv.listen(0, host, () => {
      const addr = srv.address();
      const port = typeof addr === "object" && addr ? addr.port : 0;
      srv.close(() => resolve(port));
    });
  });
}

function saveMeta(meta) {
  ensureDevDir();
  const tmp = `${devMetaPath(meta.id)}.tmp`;
  fs.writeFileSync(tmp, `${JSON.stringify(meta, null, 2)}\n`);
  fs.renameSync(tmp, devMetaPath(meta.id));
}

function loadMeta(id) {
  if (!/^[a-zA-Z0-9._-]+$/.test(String(id || ""))) return null;
  const p = devMetaPath(id);
  if (!fs.existsSync(p)) return null;
  try {
    const meta = JSON.parse(fs.readFileSync(p, "utf8"));
    meta.running = isPidAlive(meta.pid);
    return meta;
  } catch {
    return null;
  }
}

async function probeHttp(url, timeoutMs = 1500) {
  try {
    const resp = await fetch(url, { signal: AbortSignal.timeout(timeoutMs) });
    return { ok: resp.status > 0, status: resp.status };
  } catch {
    return { ok: false, status: 0 };
  }
}

function buildStaticNginxConfig({ port, rootDir, baseNginxConfig }) {
  if (baseNginxConfig && fs.existsSync(baseNginxConfig)) {
    const raw = fs.readFileSync(baseNginxConfig, "utf8");
    const rewritten = raw
      .replace(/^\s*listen\s+[^;]+;/gm, `    listen ${port};`)
      .replace(/^\s*(root|site)\s+([^;{\s]+)/gm, (_, kw) => `    ${kw} ${rootDir}`);
    return rewritten;
  }
  return [
    "server {",
    `    listen ${port};`,
    "    server_name _;",
    `    root ${rootDir};`,
    "    location / {",
    "        try_files $uri $uri.html $uri/ /index.html;",
    "    }",
    "}",
    "",
  ].join("\n");
}

function resolveDevSpec(opts) {
  const { project, mode, worktreePath, rootDir, configPath, command, args, port } = opts;
  const proj = project ? resolveProject(project) : null;
  const cwd = worktreePath
    ? path.resolve(worktreePath)
    : proj
      ? proj.repo
      : rootDir
        ? path.resolve(rootDir)
        : process.cwd();

  if (command) {
    return {
      projectName: proj ? proj.name : project || "custom",
      modeName: mode || "custom",
      cwd,
      cmd: command,
      argv: (args || []).map((a) => String(a).replaceAll("{port}", String(port))),
      extraEnv: { PORT: String(port) },
      readyPath: opts.readyPath || "/",
      readyRegex: opts.readyRegex || null,
      cleanupFiles: [],
    };
  }

  if (configPath) {
    const bin = fs.existsSync(HOLYWISP_RELEASE_BIN) ? HOLYWISP_RELEASE_BIN : "holywisp";
    return {
      projectName: proj ? proj.name : "holywisp",
      modeName: "config",
      cwd,
      cmd: bin,
      argv: ["--host", "127.0.0.1", "--port", String(port), "--nginx-config", path.resolve(configPath)],
      extraEnv: {},
      readyPath: opts.readyPath || "/health",
      readyRegex: "listening|workers|ready",
      cleanupFiles: [],
    };
  }

  if (project === "static" || mode === "static" || (!proj && rootDir)) {
    const serveRoot = rootDir
      ? path.resolve(rootDir)
      : proj?.dev?.static?.rootSubdir
        ? path.join(cwd, proj.dev.static.rootSubdir)
        : path.join(cwd, "dist");
    if (!fs.existsSync(serveRoot)) {
      throw new Error(`Static root does not exist: ${serveRoot}`);
    }
    const cfgContent = buildStaticNginxConfig({
      port,
      rootDir: serveRoot,
      baseNginxConfig: proj?.dev?.static?.nginxConfig || null,
    });
    const cfgFile = devConfigPath(opts.id);
    fs.writeFileSync(cfgFile, cfgContent);
    const bin = fs.existsSync(HOLYWISP_RELEASE_BIN) ? HOLYWISP_RELEASE_BIN : "holywisp";
    return {
      projectName: proj ? proj.name : "static",
      modeName: "static",
      cwd,
      cmd: bin,
      argv: ["--host", "127.0.0.1", "--port", String(port), "--workers", "2", "--nginx-config", cfgFile],
      extraEnv: {},
      readyPath: opts.readyPath || "/",
      readyRegex: null,
      cleanupFiles: [cfgFile],
    };
  }

  if (!proj) {
    throw new Error(`Unknown project '${project}'. Pass a known project or explicit rootDir/command.`);
  }

  const chosenMode = mode || Object.keys(proj.dev || {})[0] || "default";
  const spec = proj.dev?.[chosenMode];
  if (!spec) {
    throw new Error(`Project '${proj.name}' has no dev mode '${chosenMode}'. Available: ${Object.keys(proj.dev || {}).join(", ") || "static"}`);
  }

  if (spec.type === "holywisp-config") {
    const bin = fs.existsSync(path.join(cwd, "build/release/holywisp"))
      ? path.join(cwd, "build/release/holywisp")
      : HOLYWISP_RELEASE_BIN;
    return {
      projectName: proj.name,
      modeName: chosenMode,
      cwd,
      cmd: bin,
      argv: [
        "--host",
        "127.0.0.1",
        "--port",
        String(port),
        "--workers",
        "2",
        "--local-runtime",
        "on",
        "--allow-loopback",
        "on",
      ],
      extraEnv: {},
      readyPath: opts.readyPath || spec.readyPath || "/health",
      readyRegex: null,
      cleanupFiles: [],
    };
  }

  if (spec.type === "holywisp-static") {
    return resolveDevSpec({
      ...opts,
      project: "static",
      rootDir: path.join(cwd, spec.rootSubdir || "dist"),
      readyPath: opts.readyPath || spec.readyPath || "/",
    });
  }

  const [cmd, ...rawArgs] = spec.cmd;
  const argv = rawArgs.map((a) => a.replaceAll("{port}", String(port)));
  const extraEnv = spec.portEnv ? { [spec.portEnv]: String(port) } : { PORT: String(port) };
  return {
    projectName: proj.name,
    modeName: chosenMode,
    cwd,
    cmd,
    argv,
    extraEnv,
    readyPath: opts.readyPath || spec.readyPath || null,
    readyRegex: opts.readyRegex || spec.readyRegex || null,
    cleanupFiles: [],
  };
}

export class DevServerManager {
  constructor() {
    pruneOldDevFiles();
    this.children = new Map();
  }

  async start(opts = {}) {
    const id =
      opts.id && /^[a-zA-Z0-9._-]+$/.test(opts.id)
        ? opts.id
        : `${(opts.project || "dev").toLowerCase().replace(/[^a-z0-9_-]/g, "")}-${crypto.randomBytes(3).toString("hex")}`;

    const existing = loadMeta(id);
    if (existing && existing.running) {
      return {
        ok: true,
        alreadyRunning: true,
        ...existing,
      };
    }

    const port = opts.port ? Number(opts.port) : await allocatePort("127.0.0.1");
    const spec = resolveDevSpec({ ...opts, id, port });
    const logPath = devLogPath(id);
    fs.writeFileSync(logPath, "");
    const logFd = fs.openSync(logPath, "a");

    const env = {
      ...process.env,
      ...spec.extraEnv,
      ...(opts.env || {}),
    };

    const child = spawn(spec.cmd, spec.argv, {
      cwd: spec.cwd,
      env,
      detached: true,
      stdio: ["ignore", logFd, logFd],
    });
    fs.closeSync(logFd);

    const meta = {
      id,
      project: spec.projectName,
      mode: spec.modeName,
      cwd: spec.cwd,
      worktreePath: opts.worktreePath ? path.resolve(opts.worktreePath) : null,
      host: "127.0.0.1",
      port,
      url: `http://127.0.0.1:${port}`,
      command: [spec.cmd, ...spec.argv].join(" "),
      pid: child.pid,
      logPath,
      cleanupFiles: spec.cleanupFiles,
      readyPath: spec.readyPath,
      keepAlive: Boolean(opts.keepAlive),
      startedAt: new Date().toISOString(),
      exitCode: null,
      signal: null,
      running: true,
    };

    this.children.set(id, child);
    saveMeta(meta);

    let exitedEarly = false;
    child.on("close", (code, signal) => {
      exitedEarly = true;
      meta.running = false;
      meta.exitCode = code;
      meta.signal = signal;
      meta.stoppedAt = new Date().toISOString();
      this.children.delete(id);
      saveMeta(meta);
    });

    child.unref();

    const readyTimeoutMs = Number(opts.readyTimeoutMs ?? 15_000);
    const readyRegex = spec.readyRegex ? new RegExp(spec.readyRegex, "i") : null;
    const deadline = Date.now() + readyTimeoutMs;
    let ready = false;

    while (!exitedEarly && Date.now() < deadline) {
      if (spec.readyPath) {
        const probe = await probeHttp(`http://127.0.0.1:${port}${spec.readyPath}`, 1000);
        if (probe.ok) {
          ready = true;
          break;
        }
      }
      if (readyRegex) {
        try {
          const text = fs.readFileSync(logPath, "utf8");
          if (readyRegex.test(text)) {
            ready = true;
            break;
          }
        } catch {}
      }
      await new Promise((r) => setTimeout(r, 150));
    }

    if (exitedEarly || !isPidAlive(meta.pid)) {
      const logText = fs.existsSync(logPath) ? fs.readFileSync(logPath, "utf8") : "";
      const diag = parseDiagnostics(logText, { category: "dev-server" });
      return {
        ok: false,
        id,
        project: meta.project,
        mode: meta.mode,
        cwd: meta.cwd,
        port,
        exitCode: meta.exitCode,
        signal: meta.signal,
        ...diag,
        logTail: tailLines(logText, 40),
      };
    }

    return {
      ok: true,
      ready,
      ...meta,
    };
  }

  async stop(id) {
    const meta = loadMeta(id);
    if (!meta) {
      return { ok: false, error: `Unknown dev server '${id}'` };
    }
    const wasRunning = isPidAlive(meta.pid);
    if (wasRunning) {
      try {
        process.kill(-meta.pid, "SIGTERM");
      } catch {
        try {
          process.kill(meta.pid, "SIGTERM");
        } catch {}
      }
      const deadline = Date.now() + 3000;
      while (Date.now() < deadline && isPidAlive(meta.pid)) {
        await new Promise((r) => setTimeout(r, 100));
      }
      if (isPidAlive(meta.pid)) {
        if (process.platform === "win32") {
          try {
            spawnSync("taskkill", ["/PID", String(meta.pid), "/T", "/F"], {
              stdio: "ignore",
              windowsHide: true,
            });
          } catch {}
        }
        if (isPidAlive(meta.pid)) {
          try {
            process.kill(-meta.pid, "SIGKILL");
          } catch {
            try {
              process.kill(meta.pid, "SIGKILL");
            } catch {}
          }
        }
      }
    }
    meta.running = false;
    meta.stoppedAt = new Date().toISOString();
    this.children.delete(id);
    for (const f of meta.cleanupFiles || []) {
      try {
        fs.unlinkSync(f);
      } catch {}
    }
    saveMeta(meta);
    return { ok: true, id, stopped: wasRunning, pid: meta.pid, port: meta.port };
  }

  async restart(opts) {
    const meta = loadMeta(opts.id);
    if (!meta) {
      return { ok: false, error: `Unknown dev server '${opts.id}'` };
    }
    await this.stop(opts.id);
    return this.start({
      id: meta.id,
      project: meta.project,
      mode: meta.mode,
      worktreePath: meta.worktreePath || meta.cwd,
      port: opts.port || meta.port,
      keepAlive: meta.keepAlive,
    });
  }

  list({ includeStopped = false } = {}) {
    ensureDevDir();
    const out = [];
    for (const file of fs.readdirSync(DEV_DIR)) {
      if (!file.endsWith(".json")) continue;
      const meta = loadMeta(file.slice(0, -5));
      if (!meta) continue;
      if (!includeStopped && !meta.running) continue;
      out.push(meta);
    }
    out.sort((a, b) => String(b.startedAt).localeCompare(String(a.startedAt)));
    return out;
  }

  logs({ id, lines = 80, parseErrors = true } = {}) {
    const meta = loadMeta(id);
    if (!meta) {
      return { ok: false, error: `Unknown dev server '${id}'` };
    }
    const raw = meta.logPath && fs.existsSync(meta.logPath) ? fs.readFileSync(meta.logPath, "utf8") : "";
    const tailed = tailLines(raw, lines);
    const res = {
      ok: true,
      id: meta.id,
      running: meta.running,
      pid: meta.pid,
      port: meta.port,
      url: meta.url,
      lineCount: tailed.length,
      lines: tailed,
    };
    if (parseErrors) {
      res.diagnostics = parseDiagnostics(tailed.join("\n"), { category: "dev-server" });
    }
    return res;
  }

  async stopForWorktree(worktreePath) {
    const abs = path.resolve(worktreePath);
    const stopped = [];
    for (const srv of this.list({ includeStopped: false })) {
      const matchCwd = srv.cwd && (srv.cwd === abs || srv.cwd.startsWith(`${abs}/`));
      const matchWt = srv.worktreePath && (srv.worktreePath === abs || srv.worktreePath.startsWith(`${abs}/`));
      if (matchCwd || matchWt) {
        await this.stop(srv.id);
        stopped.push(srv.id);
      }
    }
    return stopped;
  }

  async shutdownNonPersistent() {
    for (const srv of this.list({ includeStopped: false })) {
      if (!srv.keepAlive && this.children.has(srv.id)) {
        await this.stop(srv.id);
      }
    }
  }
}
