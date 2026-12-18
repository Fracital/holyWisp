#!/usr/bin/env node
/**
 * Standalone cross-platform installer for holywisp CLI & MCP server (Linux, macOS, Windows).
 *
 * Usage:
 *   node install.mjs [--home DIR] [--bin-dir DIR] [--repo OWNER/REPO] [--branch BRANCH]
 *                    [--source DIR] [--api-base URL] [--raw-base URL] [--no-path] [--json]
 */
import { execFileSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const DEFAULT_REPO = "Fracital/holyWisp";
const DEFAULT_BRANCH = "master";
const DEFAULT_API_BASE = "https://api.github.com";
const DEFAULT_RAW_BASE = "https://raw.githubusercontent.com";

function parseArgs(argv) {
  const opts = {
    homeDir: process.env.HOLYWISP_HOME || path.join(os.homedir(), ".holywisp"),
    binDir: process.env.HOLYWISP_BIN_DIR || null,
    repo: process.env.HOLYWISP_REPO_SLUG || DEFAULT_REPO,
    branch: process.env.HOLYWISP_BRANCH || DEFAULT_BRANCH,
    sourceDir: null,
    completionDir: null,
    noCompletion: false,
    apiBaseUrl: process.env.HOLYWISP_GITHUB_API || DEFAULT_API_BASE,
    rawBaseUrl: process.env.HOLYWISP_GITHUB_RAW || DEFAULT_RAW_BASE,
    noPath: false,
    json: false,
    help: false,
  };

  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    if (arg === "--home" && argv[i + 1]) opts.homeDir = argv[++i];
    else if (arg === "--bin-dir" && argv[i + 1]) opts.binDir = argv[++i];
    else if (arg === "--repo" && argv[i + 1]) opts.repo = argv[++i];
    else if (arg === "--branch" && argv[i + 1]) opts.branch = argv[++i];
    else if (arg === "--source" && argv[i + 1]) opts.sourceDir = argv[++i];
    else if (arg === "--completion-dir" && argv[i + 1]) opts.completionDir = argv[++i];
    else if (arg === "--no-completion") opts.noCompletion = true;
    else if (arg === "--api-base" && argv[i + 1]) opts.apiBaseUrl = argv[++i];
    else if (arg === "--raw-base" && argv[i + 1]) opts.rawBaseUrl = argv[++i];
    else if (arg === "--no-path") opts.noPath = true;
    else if (arg === "--json") opts.json = true;
    else if (arg === "--help" || arg === "-h") opts.help = true;
  }

  opts.homeDir = path.resolve(opts.homeDir);
  opts.binDir = path.resolve(
    opts.binDir ||
      (process.platform === "win32"
        ? path.join(opts.homeDir, "bin")
        : path.join(os.homedir(), ".local", "bin")),
  );
  if (opts.sourceDir) opts.sourceDir = path.resolve(opts.sourceDir);
  if (opts.completionDir) opts.completionDir = path.resolve(opts.completionDir);
  return opts;
}

function resolveDefaultCompletionDir(homeDir) {
  if (process.env.BASH_COMPLETION_USER_DIR) {
    return path.join(path.resolve(process.env.BASH_COMPLETION_USER_DIR), "completions");
  }
  if (process.env.XDG_DATA_HOME) {
    return path.join(path.resolve(process.env.XDG_DATA_HOME), "bash-completion", "completions");
  }
  const defaultHome = path.resolve(process.env.HOLYWISP_HOME || path.join(os.homedir(), ".holywisp"));
  if (path.resolve(homeDir) !== defaultHome) {
    return path.join(path.resolve(homeDir), "completions");
  }
  return path.join(os.homedir(), ".local", "share", "bash-completion", "completions");
}

function installPosixBashCompletion({ homeDir, mcpDir, completionDir }) {
  if (process.platform === "win32") return null;
  const srcPath = path.join(mcpDir, "completions", "holywisp.bash");
  if (!fs.existsSync(srcPath)) return null;
  const dir = path.resolve(completionDir || resolveDefaultCompletionDir(homeDir));
  fs.mkdirSync(dir, { recursive: true });
  const destPath = path.join(dir, "holywisp");
  const tmpPath = `${destPath}.tmp-${process.pid}-${Date.now()}`;
  fs.writeFileSync(tmpPath, fs.readFileSync(srcPath, "utf8"), { encoding: "utf8", mode: 0o644 });
  fs.chmodSync(tmpPath, 0o644);
  fs.renameSync(tmpPath, destPath);
  return destPath;
}

function checkNodeVersion() {
  const major = Number.parseInt(process.versions.node.split(".")[0], 10);
  if (!Number.isFinite(major) || major < 20) {
    throw new Error(`Node.js >= 20 is required (found ${process.version}).`);
  }
}

function gitBlobSha1(buf) {
  const header = Buffer.from(`blob ${buf.length}\0`, "utf8");
  return crypto.createHash("sha1").update(header).update(buf).digest("hex");
}

function assertSafeRelativePath(rel) {
  if (
    !rel ||
    rel.includes("\0") ||
    rel.startsWith("/") ||
    rel.includes("\\") ||
    rel.split("/").some((seg) => !seg || seg === "." || seg === "..")
  ) {
    throw new Error(`Unsafe archive path rejected: '${rel}'`);
  }
}

function atomicSwapDir({ stagingDir, targetDir }) {
  const parent = path.dirname(targetDir);
  fs.mkdirSync(parent, { recursive: true });
  const prevDir = path.join(parent, `.mcp-prev-${process.pid}-${Date.now()}`);
  let movedPrev = false;
  try {
    if (fs.existsSync(targetDir)) {
      fs.renameSync(targetDir, prevDir);
      movedPrev = true;
    }
    fs.renameSync(stagingDir, targetDir);
    if (movedPrev) {
      fs.rmSync(prevDir, { recursive: true, force: true });
    }
  } catch (err) {
    try {
      if (!fs.existsSync(targetDir) && movedPrev && fs.existsSync(prevDir)) {
        fs.renameSync(prevDir, targetDir);
      }
    } catch {}
    try {
      fs.rmSync(stagingDir, { recursive: true, force: true });
    } catch {}
    throw err;
  }
}

function setPosixPermissions(mcpDir) {
  if (process.platform === "win32") return;
  for (const name of ["cli.mjs", "server.mjs"]) {
    const p = path.join(mcpDir, name);
    if (fs.existsSync(p)) {
      try {
        fs.chmodSync(p, 0o755);
      } catch {}
    }
  }
}

async function fetchWithTimeout(url, headers = {}, timeoutMs = 20_000) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  if (timer.unref) timer.unref();
  try {
    return await fetch(url, {
      headers: {
        "User-Agent": "holywisp-installer",
        ...headers,
      },
      signal: controller.signal,
    });
  } finally {
    clearTimeout(timer);
  }
}

async function syncFromGithub({ repo, branch, apiBaseUrl, rawBaseUrl, targetMcpDir }) {
  const apiBase = apiBaseUrl.replace(/\/+$/, "");
  const rawBase = rawBaseUrl.replace(/\/+$/, "");
  const commitUrl = `${apiBase}/repos/${repo}/commits/${encodeURIComponent(branch)}`;
  const commitRes = await fetchWithTimeout(commitUrl, { Accept: "application/vnd.github+json" });
  if (!commitRes.ok) {
    throw new Error(`GitHub commit lookup failed (${commitRes.status} ${commitRes.statusText}) at ${commitUrl}`);
  }
  const commitData = await commitRes.json();
  const sha = commitData?.sha ? String(commitData.sha) : null;
  if (!sha) {
    throw new Error(`Malformed commit response from ${commitUrl}`);
  }

  const treeUrl = `${apiBase}/repos/${repo}/git/trees/${encodeURIComponent(sha)}?recursive=1`;
  const treeRes = await fetchWithTimeout(treeUrl, { Accept: "application/vnd.github+json" });
  if (!treeRes.ok) {
    throw new Error(`GitHub tree lookup failed (${treeRes.status} ${treeRes.statusText}) at ${treeUrl}`);
  }
  const treeData = await treeRes.json();
  const entries = (treeData?.tree || []).filter(
    (entry) => entry && entry.type === "blob" && typeof entry.path === "string" && entry.path.startsWith("mcp/"),
  );
  if (entries.length === 0) {
    throw new Error(`No mcp/ files found in ${repo}@${sha}`);
  }

  for (const entry of entries) {
    assertSafeRelativePath(entry.path.slice("mcp/".length));
  }

  const downloaded = new Array(entries.length);
  let nextIdx = 0;
  async function worker() {
    while (nextIdx < entries.length) {
      const idx = nextIdx++;
      const entry = entries[idx];
      const rel = entry.path.slice("mcp/".length);
      const rawUrl = `${rawBase}/${repo}/${encodeURIComponent(sha)}/${entry.path}`;
      const res = await fetchWithTimeout(rawUrl);
      if (!res.ok) {
        throw new Error(`Failed downloading ${entry.path} (${res.status} ${res.statusText})`);
      }
      const buf = Buffer.from(await res.arrayBuffer());
      if (entry.sha) {
        const actualSha = gitBlobSha1(buf);
        if (actualSha !== entry.sha) {
          throw new Error(`SHA-1 mismatch for ${entry.path}: expected ${entry.sha}, got ${actualSha}`);
        }
      }
      downloaded[idx] = { rel, buf };
    }
  }
  await Promise.all(Array.from({ length: Math.min(8, entries.length) }, () => worker()));

  const parent = path.dirname(targetMcpDir);
  fs.mkdirSync(parent, { recursive: true });
  const stagingDir = path.join(parent, `.mcp-staging-${process.pid}-${Date.now()}`);
  fs.mkdirSync(stagingDir, { recursive: true });
  try {
    for (const item of downloaded) {
      const dest = path.join(stagingDir, ...item.rel.split("/"));
      fs.mkdirSync(path.dirname(dest), { recursive: true });
      fs.writeFileSync(dest, item.buf);
    }
    setPosixPermissions(stagingDir);
    atomicSwapDir({ stagingDir, targetDir: targetMcpDir });
  } catch (err) {
    try {
      fs.rmSync(stagingDir, { recursive: true, force: true });
    } catch {}
    throw err;
  }

  return {
    sha,
    commitDate: commitData.commit?.committer?.date || commitData.commit?.author?.date || null,
    commitMessage: typeof commitData.commit?.message === "string" ? commitData.commit.message.split("\n")[0] : null,
    fileCount: downloaded.length,
  };
}

function copyDirRecursive(src, dst, counter) {
  fs.mkdirSync(dst, { recursive: true });
  for (const dirent of fs.readdirSync(src, { withFileTypes: true })) {
    if (dirent.name === ".git" || dirent.name === "node_modules") continue;
    const srcPath = path.join(src, dirent.name);
    const dstPath = path.join(dst, dirent.name);
    if (dirent.isDirectory()) {
      copyDirRecursive(srcPath, dstPath, counter);
    } else if (dirent.isFile()) {
      fs.copyFileSync(srcPath, dstPath);
      counter.fileCount++;
    }
  }
}

function syncFromLocal({ sourceDir, targetMcpDir }) {
  const candidateMcp = fs.existsSync(path.join(sourceDir, "mcp", "cli.mjs"))
    ? path.join(sourceDir, "mcp")
    : sourceDir;
  if (!fs.existsSync(path.join(candidateMcp, "cli.mjs"))) {
    throw new Error(`Invalid source directory (missing mcp/cli.mjs): ${sourceDir}`);
  }
  const repoRoot = fs.existsSync(path.join(sourceDir, ".git")) ? sourceDir : path.dirname(candidateMcp);
  let sha = "local";
  try {
    sha = execFileSync("git", ["-C", repoRoot, "rev-parse", "HEAD"], {
      encoding: "utf8",
      stdio: ["ignore", "pipe", "ignore"],
    }).trim();
  } catch {}

  const parent = path.dirname(targetMcpDir);
  fs.mkdirSync(parent, { recursive: true });
  const stagingDir = path.join(parent, `.mcp-staging-${process.pid}-${Date.now()}`);
  fs.mkdirSync(stagingDir, { recursive: true });
  const counter = { fileCount: 0 };

  try {
    copyDirRecursive(candidateMcp, stagingDir, counter);
    setPosixPermissions(stagingDir);
    atomicSwapDir({ stagingDir, targetDir: targetMcpDir });
  } catch (err) {
    try {
      fs.rmSync(stagingDir, { recursive: true, force: true });
    } catch {}
    throw err;
  }

  return { sha, commitDate: null, commitMessage: null, fileCount: counter.fileCount, source: candidateMcp };
}

function writeShims({ homeDir, binDir, mcpDir }) {
  fs.mkdirSync(binDir, { recursive: true });
  const cliScript = path.join(mcpDir, "cli.mjs");
  const serverScript = path.join(mcpDir, "server.mjs");
  const written = [];

  if (process.platform === "win32") {
    const cliCmd = path.join(binDir, "holywisp.cmd");
    const cliPs1 = path.join(binDir, "holywisp.ps1");
    const mcpCmd = path.join(binDir, "holywisp-mcp.cmd");
    const mcpPs1 = path.join(binDir, "holywisp-mcp.ps1");

    const mkCmd = (targetScript) =>
      [
        "@echo off",
        "setlocal",
        `if not defined HOLYWISP_HOME set "HOLYWISP_HOME=${homeDir}"`,
        `if not defined HOLYWISP_BIN_DIR set "HOLYWISP_BIN_DIR=${binDir}"`,
        'if defined HOLYWISP_NODE_BIN (set "NODE_EXE=%HOLYWISP_NODE_BIN%") else (set "NODE_EXE=node")',
        `"%NODE_EXE%" "${targetScript}" %*`,
        "exit /b %ERRORLEVEL%",
        "",
      ].join("\r\n");

    const mkPs1 = (targetScript) =>
      [
        `if (-not $env:HOLYWISP_HOME) { $env:HOLYWISP_HOME = '${homeDir.replace(/'/g, "''")}' }`,
        `if (-not $env:HOLYWISP_BIN_DIR) { $env:HOLYWISP_BIN_DIR = '${binDir.replace(/'/g, "''")}' }`,
        '$nodeExe = if ($env:HOLYWISP_NODE_BIN) { $env:HOLYWISP_NODE_BIN } else { "node" }',
        `& $nodeExe '${targetScript.replace(/'/g, "''")}' @args`,
        "exit $LASTEXITCODE",
        "",
      ].join("\r\n");

    fs.writeFileSync(cliCmd, mkCmd(cliScript), "utf8");
    fs.writeFileSync(cliPs1, mkPs1(cliScript), "utf8");
    fs.writeFileSync(mcpCmd, mkCmd(serverScript), "utf8");
    fs.writeFileSync(mcpPs1, mkPs1(serverScript), "utf8");
    written.push(cliCmd, cliPs1, mcpCmd, mcpPs1);
  } else {
    const cliBin = path.join(binDir, "holywisp");
    const mcpBin = path.join(binDir, "holywisp-mcp");
    const mkSh = (targetScript) => {
      const escaped = targetScript.replace(/'/g, `'\\''`);
      const homeEsc = homeDir.replace(/'/g, `'\\''`);
      const binEsc = binDir.replace(/'/g, `'\\''`);
      return [
        "#!/bin/sh",
        `if [ -z "\${HOLYWISP_HOME:-}" ]; then HOLYWISP_HOME='${homeEsc}'; fi`,
        `if [ -z "\${HOLYWISP_BIN_DIR:-}" ]; then HOLYWISP_BIN_DIR='${binEsc}'; fi`,
        "export HOLYWISP_HOME HOLYWISP_BIN_DIR",
        `exec "\${HOLYWISP_NODE_BIN:-node}" '${escaped}' "$@"`,
        "",
      ].join("\n");
    };

    fs.writeFileSync(cliBin, mkSh(cliScript), { mode: 0o755 });
    fs.chmodSync(cliBin, 0o755);
    fs.writeFileSync(mcpBin, mkSh(serverScript), { mode: 0o755 });
    fs.chmodSync(mcpBin, 0o755);
    written.push(cliBin, mcpBin);
  }

  return written;
}

function isOnPath(binDir) {
  const sep = process.platform === "win32" ? ";" : ":";
  const parts = String(process.env.PATH || "")
    .split(sep)
    .filter(Boolean)
    .map((p) => path.resolve(p));
  const norm = path.resolve(binDir);
  return parts.some((p) => (process.platform === "win32" ? p.toLowerCase() === norm.toLowerCase() : p === norm));
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  if (opts.help) {
    process.stdout.write(
      [
        "holyWisp CLI installer (Linux, macOS, Windows)",
        "",
        "Usage:",
        "  node install.mjs [--home DIR] [--bin-dir DIR] [--completion-dir DIR] [--no-completion]",
        "                   [--repo OWNER/REPO] [--branch BRANCH] [--source DIR]",
        "                   [--api-base URL] [--raw-base URL] [--no-path] [--json]",
        "",
      ].join("\n"),
    );
    process.exit(0);
  }

  checkNodeVersion();

  const mcpDir = path.join(opts.homeDir, "mcp");
  const versionFile = path.join(opts.homeDir, "version.json");
  const now = Date.now();

  let prevState = {};
  try {
    if (fs.existsSync(versionFile)) {
      prevState = JSON.parse(fs.readFileSync(versionFile, "utf8")) || {};
    }
  } catch {}

  const syncInfo = opts.sourceDir
    ? syncFromLocal({ sourceDir: opts.sourceDir, targetMcpDir: mcpDir })
    : await syncFromGithub({
        repo: opts.repo,
        branch: opts.branch,
        apiBaseUrl: opts.apiBaseUrl,
        rawBaseUrl: opts.rawBaseUrl,
        targetMcpDir: mcpDir,
      });

  const shims = writeShims({
    homeDir: opts.homeDir,
    binDir: opts.binDir,
    mcpDir,
  });

  let bashCompletion = null;
  if (!opts.noCompletion) {
    try {
      bashCompletion = installPosixBashCompletion({
        homeDir: opts.homeDir,
        mcpDir,
        completionDir: opts.completionDir,
      });
    } catch {}
  }

  const state = {
    repo: opts.repo,
    branch: opts.branch,
    sha: syncInfo.sha,
    commitDate: syncInfo.commitDate,
    commitMessage: syncInfo.commitMessage,
    fileCount: syncInfo.fileCount,
    installedAt: prevState.installedAt || new Date(now).toISOString(),
    updatedAt: new Date(now).toISOString(),
    lastCheckAt: now,
  };
  fs.mkdirSync(opts.homeDir, { recursive: true });
  const tmpState = `${versionFile}.tmp-${process.pid}-${now}`;
  fs.writeFileSync(tmpState, `${JSON.stringify(state, null, 2)}\n`, "utf8");
  fs.renameSync(tmpState, versionFile);

  const onPath = isOnPath(opts.binDir);
  const result = {
    ok: true,
    sha: syncInfo.sha,
    fileCount: syncInfo.fileCount,
    homeDir: opts.homeDir,
    mcpDir,
    binDir: opts.binDir,
    shims,
    bashCompletion,
    onPath,
    autoUpdateIntervalHours: 6,
  };

  if (opts.json) {
    process.stdout.write(`${JSON.stringify(result, null, 2)}\n`);
    return;
  }

  process.stdout.write(
    [
      `Installed holywisp CLI (${String(syncInfo.sha).slice(0, 12)}, ${syncInfo.fileCount} files)`,
      `  Home:  ${opts.homeDir}`,
      `  Bin:   ${opts.binDir}`,
      `  Shims: ${shims.map((s) => path.basename(s)).join(", ")}`,
      ...(bashCompletion ? [`  Bash:  ${bashCompletion}`] : []),
      onPath
        ? "Run 'holywisp help' or 'holywisp version' to start."
        : `Add ${opts.binDir} to PATH, then run 'holywisp help'.`,
      "",
    ].join("\n"),
  );
}

main().catch((err) => {
  process.stderr.write(`holywisp install failed: ${err.message}\n`);
  process.exit(1);
});
