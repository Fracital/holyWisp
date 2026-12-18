/**
 * Zero-dependency cross-platform updater, integrity verifier, and CLI/MCP shim writer.
 * Runs on Linux, macOS, and Windows (Node >= 20).
 */
import { execFileSync, spawn } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import zlib from "node:zlib";
import { getBashCompletionPath, installBashCompletion } from "./completion.mjs";

export const DEFAULT_REPO = "Fracital/holyWisp";
export const DEFAULT_BRANCH = "master";
export const DEFAULT_API_BASE = "https://api.github.com";
export const DEFAULT_RAW_BASE = "https://raw.githubusercontent.com";
export const DEFAULT_RELEASE_BASE = "https://github.com";
export const DEFAULT_CHECK_INTERVAL_MS = 6 * 60 * 60 * 1000;

export const NATIVE_TARGETS = Object.freeze({
  "linux-x64": "package/bin/linux-x64/holywisp",
  "linux-arm64": "package/bin/linux-arm64/holywisp",
  "darwin-x64": "package/bin/darwin-x64/holywisp",
  "darwin-arm64": "package/bin/darwin-arm64/holywisp",
  "win32-x64": "package/bin/win32-x64/holywisp.exe",
  "win32-arm64": "package/bin/win32-arm64/holywisp.exe",
});

export function getInstallPaths(overrides = {}) {
  const platform = overrides.platform || process.platform;
  const homeDir = path.resolve(
    overrides.homeDir || process.env.HOLYWISP_HOME || path.join(os.homedir(), ".holywisp"),
  );
  const mcpDir = path.join(homeDir, "mcp");
  const binDir = path.resolve(
    overrides.binDir ||
      process.env.HOLYWISP_BIN_DIR ||
      (platform === "win32" ? path.join(homeDir, "bin") : path.join(os.homedir(), ".local", "bin")),
  );
  const versionFile = path.join(homeDir, "version.json");
  const runningMcpDir = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
  const isGitCheckout =
    fs.existsSync(path.join(runningMcpDir, "..", ".git")) &&
    path.resolve(runningMcpDir) !== path.resolve(mcpDir);

  return {
    platform,
    homeDir,
    mcpDir,
    binDir,
    versionFile,
    runningMcpDir,
    isGitCheckout,
  };
}

export function gitBlobSha1(buf) {
  const header = Buffer.from(`blob ${buf.length}\0`, "utf8");
  return crypto.createHash("sha1").update(header).update(buf).digest("hex");
}

export function readInstallState(versionFile) {
  try {
    if (!fs.existsSync(versionFile)) return null;
    const raw = fs.readFileSync(versionFile, "utf8");
    const parsed = JSON.parse(raw);
    return parsed && typeof parsed === "object" ? parsed : null;
  } catch {
    return null;
  }
}

export function writeInstallState(versionFile, state) {
  fs.mkdirSync(path.dirname(versionFile), { recursive: true });
  const tmp = `${versionFile}.tmp-${process.pid}-${Date.now()}`;
  fs.writeFileSync(tmp, `${JSON.stringify(state, null, 2)}\n`, "utf8");
  fs.renameSync(tmp, versionFile);
}

async function fetchWithTimeout(url, headers = {}, timeoutMs = 20_000) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  if (timer.unref) timer.unref();
  try {
    return await fetch(url, {
      headers: {
        "User-Agent": "holywisp-cli",
        ...headers,
      },
      signal: controller.signal,
    });
  } finally {
    clearTimeout(timer);
  }
}

export async function fetchLatestCommit({
  repo = DEFAULT_REPO,
  branch = DEFAULT_BRANCH,
  apiBaseUrl = DEFAULT_API_BASE,
  timeoutMs = 15_000,
} = {}) {
  const base = apiBaseUrl.replace(/\/+$/, "");
  const url = `${base}/repos/${repo}/commits/${encodeURIComponent(branch)}`;
  const res = await fetchWithTimeout(url, { Accept: "application/vnd.github+json" }, timeoutMs);
  if (!res.ok) {
    throw new Error(`GitHub commit lookup failed (${res.status} ${res.statusText}) at ${url}`);
  }
  const data = await res.json();
  if (!data?.sha) {
    throw new Error(`Malformed commit response from ${url}`);
  }
  return {
    sha: String(data.sha),
    date: data.commit?.committer?.date || data.commit?.author?.date || null,
    message: typeof data.commit?.message === "string" ? data.commit.message.split("\n")[0] : null,
  };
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

function setPosixPermissions(mcpDir, platform) {
  if (platform === "win32") return;
  for (const name of ["cli.mjs", "server.mjs"]) {
    const p = path.join(mcpDir, name);
    if (fs.existsSync(p)) {
      try {
        fs.chmodSync(p, 0o755);
      } catch {}
    }
  }
}

function readTarString(buf, start, length) {
  const slice = buf.subarray(start, start + length);
  const nul = slice.indexOf(0);
  return slice.subarray(0, nul === -1 ? slice.length : nul).toString("utf8");
}

function parseTarOctal(buf, start, length) {
  if (length > 0 && (buf[start] & 0x80) !== 0) {
    let val = BigInt(buf[start] & 0x7f);
    for (let i = 1; i < length; i++) {
      val = (val << 8n) | BigInt(buf[start + i]);
    }
    return Number(val);
  }
  const raw = readTarString(buf, start, length).trim();
  if (!raw) return 0;
  if (!/^[0-7]+$/.test(raw)) {
    throw new Error(`Invalid tar octal field: '${raw}'`);
  }
  return Number.parseInt(raw, 8);
}

function verifyTarChecksum(header) {
  const chksumRaw = readTarString(header, 148, 8).trim();
  if (!chksumRaw) return;
  if (!/^[0-7]+$/.test(chksumRaw)) {
    throw new Error(`Invalid tar header checksum field: '${chksumRaw}'`);
  }
  const expected = Number.parseInt(chksumRaw, 8);
  let unsignedSum = 0;
  let signedSum = 0;
  for (let i = 0; i < 512; i++) {
    const b = i >= 148 && i < 156 ? 0x20 : header[i];
    unsignedSum += b;
    signedSum += b < 128 ? b : b - 256;
  }
  if (expected !== unsignedSum && expected !== signedSum) {
    throw new Error(`Invalid tar header checksum: expected ${expected}, got ${unsignedSum}`);
  }
}

function parsePaxRecords(buf) {
  const out = { path: null, size: null };
  let pos = 0;
  while (pos < buf.length) {
    const spaceIdx = buf.indexOf(0x20, pos);
    if (spaceIdx === -1) break;
    const lenStr = buf.subarray(pos, spaceIdx).toString("ascii");
    const recLen = Number.parseInt(lenStr, 10);
    if (!Number.isFinite(recLen) || recLen <= 0 || pos + recLen > buf.length) break;
    const rec = buf.subarray(spaceIdx + 1, pos + recLen).toString("utf8").replace(/\n$/, "");
    const eqIdx = rec.indexOf("=");
    if (eqIdx !== -1) {
      const key = rec.slice(0, eqIdx);
      const val = rec.slice(eqIdx + 1);
      if (key === "path") out.path = val;
      else if (key === "size") {
        const parsed = Number(val);
        if (Number.isFinite(parsed) && parsed >= 0) out.size = parsed;
      }
    }
    pos += recLen;
  }
  return out;
}

export function extractTarGzSingleFile(tgzBuffer, targetEntryPath) {
  const tar = zlib.gunzipSync(tgzBuffer);
  const wanted = String(targetEntryPath || "").replace(/^\.\//, "");
  if (!wanted) throw new Error("Missing target entry path for tar extraction");

  let offset = 0;
  let nextLongName = null;
  let nextPaxPath = null;
  let nextPaxSize = null;

  while (offset + 512 <= tar.length) {
    const header = tar.subarray(offset, offset + 512);
    let allZero = true;
    for (let i = 0; i < 512; i++) {
      if (header[i] !== 0) {
        allZero = false;
        break;
      }
    }
    if (allZero) break;

    verifyTarChecksum(header);

    const name = readTarString(header, 0, 100);
    const size = parseTarOctal(header, 124, 12);
    const typeByte = header[156];
    const typeflag = typeByte === 0 ? "0" : String.fromCharCode(typeByte);
    const prefix = readTarString(header, 345, 155);

    const effectiveSize = nextPaxSize !== null ? nextPaxSize : size;
    const dataStart = offset + 512;
    const dataEnd = dataStart + effectiveSize;
    if (dataEnd > tar.length) {
      throw new Error(`Truncated tar archive while reading '${name}'`);
    }
    const nextOffset = dataStart + Math.ceil(effectiveSize / 512) * 512;

    if (typeflag === "L") {
      nextLongName = tar.subarray(dataStart, dataEnd).toString("utf8").replace(/\0+$/, "");
      offset = nextOffset;
      continue;
    }
    if (typeflag === "K") {
      offset = nextOffset;
      continue;
    }
    if (typeflag === "x") {
      const pax = parsePaxRecords(tar.subarray(dataStart, dataEnd));
      if (pax.path !== null) nextPaxPath = pax.path;
      if (pax.size !== null) nextPaxSize = pax.size;
      offset = nextOffset;
      continue;
    }
    if (typeflag === "g") {
      offset = nextOffset;
      continue;
    }

    const ustarPath = prefix ? `${prefix.replace(/\/+$/, "")}/${name}` : name;
    const entryPath = (nextPaxPath ?? nextLongName ?? ustarPath).replace(/^\.\//, "");
    nextLongName = null;
    nextPaxPath = null;
    nextPaxSize = null;

    if (typeflag === "0" && entryPath === wanted) {
      return Buffer.from(tar.subarray(dataStart, dataEnd));
    }

    offset = nextOffset;
  }

  throw new Error(`Archive does not contain expected entry '${wanted}'`);
}

export function parseSha256SumsTgz(text) {
  let fallback = null;
  for (const rawLine of String(text || "").split(/\r?\n/)) {
    const line = rawLine.trim();
    if (!line) continue;
    const match = /^([a-f0-9]{64})\s+\*?([^\s]+\.tgz)$/i.exec(line);
    if (!match) continue;
    const assetName = match[2];
    if (assetName.includes("/") || assetName.includes("\\") || assetName === "." || assetName === "..") {
      continue;
    }
    const entry = { sha256: match[1].toLowerCase(), assetName };
    if (/^holywisp-.*\.tgz$/i.test(assetName)) return entry;
    if (!fallback) fallback = entry;
  }
  return fallback;
}

export async function syncNativeBinaryFromRelease({
  repo = DEFAULT_REPO,
  releaseBaseUrl = DEFAULT_RELEASE_BASE,
  homeDir,
  platform = process.platform,
  arch = process.arch,
  currentSha256 = null,
  force = false,
  timeoutMs = 60_000,
} = {}) {
  const target = `${platform}-${arch}`;
  const entryPath = NATIVE_TARGETS[target];
  if (!entryPath) {
    return {
      ok: false,
      skipped: true,
      reason: "unsupported-platform",
      target,
      binaryPath: null,
    };
  }

  const binaryName = platform === "win32" ? "holywisp-bin.exe" : "holywisp-bin";
  const binaryDir = path.join(homeDir, "bin");
  const binaryPath = path.join(binaryDir, binaryName);

  const base = releaseBaseUrl.replace(/\/+$/, "");
  const sumsUrl = `${base}/${repo}/releases/download/latest/SHA256SUMS`;
  const sumsRes = await fetchWithTimeout(sumsUrl, {}, timeoutMs);
  if (!sumsRes.ok) {
    const err = new Error(`Release SHA256SUMS lookup failed (${sumsRes.status} ${sumsRes.statusText}) at ${sumsUrl}`);
    err.status = sumsRes.status;
    throw err;
  }

  const parsed = parseSha256SumsTgz(await sumsRes.text());
  if (!parsed) {
    throw new Error(`No holywisp-*.tgz entry found in ${sumsUrl}`);
  }

  if (!force && currentSha256 && currentSha256.toLowerCase() === parsed.sha256 && fs.existsSync(binaryPath)) {
    return {
      ok: true,
      updated: false,
      upToDate: true,
      target,
      binaryAsset: parsed.assetName,
      binarySha256: parsed.sha256,
      binaryPath,
    };
  }

  const tgzUrl = `${base}/${repo}/releases/download/latest/${encodeURIComponent(parsed.assetName)}`;
  const tgzRes = await fetchWithTimeout(tgzUrl, {}, timeoutMs);
  if (!tgzRes.ok) {
    const err = new Error(`Failed downloading ${parsed.assetName} (${tgzRes.status} ${tgzRes.statusText}) at ${tgzUrl}`);
    err.status = tgzRes.status;
    throw err;
  }

  const tgzBuf = Buffer.from(await tgzRes.arrayBuffer());
  const actualSha256 = crypto.createHash("sha256").update(tgzBuf).digest("hex").toLowerCase();
  if (actualSha256 !== parsed.sha256) {
    const err = new Error(
      `SHA-256 mismatch for ${parsed.assetName}: expected ${parsed.sha256}, got ${actualSha256}`,
    );
    err.code = "ERR_SHA256_MISMATCH";
    err.isTamperError = true;
    throw err;
  }

  const binBuf = extractTarGzSingleFile(tgzBuf, entryPath);
  fs.mkdirSync(binaryDir, { recursive: true });
  const tmpPath = path.join(binaryDir, `.holywisp-bin.tmp-${process.pid}-${Date.now()}`);
  try {
    fs.writeFileSync(tmpPath, binBuf, platform === "win32" ? undefined : { mode: 0o755 });
    if (platform !== "win32") {
      fs.chmodSync(tmpPath, 0o755);
    }
    fs.renameSync(tmpPath, binaryPath);
  } catch (err) {
    try {
      fs.rmSync(tmpPath, { force: true });
    } catch {}
    throw err;
  }

  return {
    ok: true,
    updated: true,
    target,
    binaryAsset: parsed.assetName,
    binarySha256: parsed.sha256,
    binaryPath,
    size: binBuf.length,
  };
}

export async function syncMcpFromGithub({
  repo = DEFAULT_REPO,
  sha,
  targetMcpDir,
  apiBaseUrl = DEFAULT_API_BASE,
  rawBaseUrl = DEFAULT_RAW_BASE,
  timeoutMs = 20_000,
  platform = process.platform,
} = {}) {
  if (!sha) throw new Error("Missing commit sha for GitHub sync");
  const apiBase = apiBaseUrl.replace(/\/+$/, "");
  const rawBase = rawBaseUrl.replace(/\/+$/, "");
  const treeUrl = `${apiBase}/repos/${repo}/git/trees/${encodeURIComponent(sha)}?recursive=1`;
  const treeRes = await fetchWithTimeout(treeUrl, { Accept: "application/vnd.github+json" }, timeoutMs);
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
    const rel = entry.path.slice("mcp/".length);
    assertSafeRelativePath(rel);
  }

  const downloaded = new Array(entries.length);
  const concurrency = 8;
  let nextIdx = 0;

  async function worker() {
    while (nextIdx < entries.length) {
      const idx = nextIdx++;
      const entry = entries[idx];
      const rel = entry.path.slice("mcp/".length);
      const rawUrl = `${rawBase}/${repo}/${encodeURIComponent(sha)}/${entry.path}`;
      const res = await fetchWithTimeout(rawUrl, {}, timeoutMs);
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

  await Promise.all(Array.from({ length: Math.min(concurrency, entries.length) }, () => worker()));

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
    setPosixPermissions(stagingDir, platform);
    atomicSwapDir({ stagingDir, targetDir: targetMcpDir });
  } catch (err) {
    try {
      fs.rmSync(stagingDir, { recursive: true, force: true });
    } catch {}
    throw err;
  }

  return { fileCount: downloaded.length };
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

export function syncMcpFromLocal({ sourceMcpDir, targetMcpDir, platform = process.platform }) {
  if (!fs.existsSync(path.join(sourceMcpDir, "cli.mjs"))) {
    throw new Error(`Invalid mcp source directory (missing cli.mjs): ${sourceMcpDir}`);
  }
  const parent = path.dirname(targetMcpDir);
  fs.mkdirSync(parent, { recursive: true });
  const stagingDir = path.join(parent, `.mcp-staging-${process.pid}-${Date.now()}`);
  fs.mkdirSync(stagingDir, { recursive: true });
  const counter = { fileCount: 0 };

  try {
    copyDirRecursive(sourceMcpDir, stagingDir, counter);
    setPosixPermissions(stagingDir, platform);
    atomicSwapDir({ stagingDir, targetDir: targetMcpDir });
  } catch (err) {
    try {
      fs.rmSync(stagingDir, { recursive: true, force: true });
    } catch {}
    throw err;
  }

  return counter;
}

export function writeShims({
  homeDir,
  binDir,
  mcpDir,
  platform = process.platform,
  completionDir = null,
} = {}) {
  fs.mkdirSync(binDir, { recursive: true });
  const cliScript = path.join(mcpDir, "cli.mjs");
  const serverScript = path.join(mcpDir, "server.mjs");
  const written = [];

  if (platform === "win32") {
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
    if (fs.existsSync(getBashCompletionPath(mcpDir))) {
      try {
        const comp = installBashCompletion({
          mcpDir,
          targetDir: completionDir,
          homeDir,
          platform,
        });
        if (comp.installed && comp.path) {
          written.push(comp.path);
        }
      } catch {}
    }
  }

  return written;
}

function tryReadLocalGitSha(repoRoot) {
  try {
    return execFileSync("git", ["-C", repoRoot, "rev-parse", "HEAD"], {
      encoding: "utf8",
      stdio: ["ignore", "pipe", "ignore"],
    }).trim();
  } catch {
    return "local";
  }
}

export async function checkAndUpdate(opts = {}) {
  const repo = opts.repo || process.env.HOLYWISP_REPO_SLUG || DEFAULT_REPO;
  const branch = opts.branch || process.env.HOLYWISP_BRANCH || DEFAULT_BRANCH;
  const apiBaseUrl = opts.apiBaseUrl || process.env.HOLYWISP_GITHUB_API || DEFAULT_API_BASE;
  const rawBaseUrl = opts.rawBaseUrl || process.env.HOLYWISP_GITHUB_RAW || DEFAULT_RAW_BASE;
  const releaseBaseUrl = opts.releaseBaseUrl || process.env.HOLYWISP_GITHUB_RELEASE_BASE || DEFAULT_RELEASE_BASE;
  const checkOnly = Boolean(opts.checkOnly);
  const force = Boolean(opts.force);
  const noBinary = Boolean(opts.noBinary);
  const withBinary = Boolean(opts.withBinary);
  const binaryStrict = Boolean(opts.binaryStrict);
  const arch = opts.arch || process.arch;
  const sourceDir = opts.sourceDir ? path.resolve(opts.sourceDir) : null;

  const paths = getInstallPaths({
    homeDir: opts.homeDir,
    binDir: opts.binDir,
    platform: opts.platform,
  });

  if (paths.isGitCheckout && !force && !opts.homeDir && !sourceDir) {
    return {
      ok: true,
      skipped: true,
      reason: "git-checkout",
      message: "Running inside a git checkout; use git pull or pass --force/--home to update standalone install.",
      ...paths,
    };
  }

  const state = readInstallState(paths.versionFile) || {};
  const now = Date.now();

  if (sourceDir) {
    const candidateMcp = fs.existsSync(path.join(sourceDir, "mcp", "cli.mjs"))
      ? path.join(sourceDir, "mcp")
      : sourceDir;
    const repoRoot = fs.existsSync(path.join(sourceDir, ".git"))
      ? sourceDir
      : path.dirname(candidateMcp);
    const localSha = tryReadLocalGitSha(repoRoot);
    const { fileCount } = syncMcpFromLocal({
      sourceMcpDir: candidateMcp,
      targetMcpDir: paths.mcpDir,
      platform: paths.platform,
    });
    const shims = writeShims({
      homeDir: paths.homeDir,
      binDir: paths.binDir,
      mcpDir: paths.mcpDir,
      platform: paths.platform,
      completionDir: opts.completionDir || null,
    });
    const nextState = {
      repo,
      branch,
      sha: localSha,
      source: candidateMcp,
      fileCount,
      ...(state.binaryAsset ? { binaryAsset: state.binaryAsset } : {}),
      ...(state.binarySha256 ? { binarySha256: state.binarySha256 } : {}),
      ...(state.binaryPath ? { binaryPath: state.binaryPath } : {}),
      installedAt: state.installedAt || new Date(now).toISOString(),
      updatedAt: new Date(now).toISOString(),
      lastCheckAt: now,
    };
    writeInstallState(paths.versionFile, nextState);
    return {
      ok: true,
      updated: true,
      previousSha: state.sha || null,
      sha: localSha,
      fileCount,
      shims,
      ...paths,
    };
  }

  const latest = await fetchLatestCommit({ repo, branch, apiBaseUrl });
  const nextCheckState = {
    ...state,
    repo,
    branch,
    lastCheckAt: now,
  };

  const mcpUpToDate = Boolean(
    state.sha && state.sha === latest.sha && fs.existsSync(path.join(paths.mcpDir, "cli.mjs")) && !force,
  );

  if (checkOnly) {
    if (fs.existsSync(paths.homeDir)) {
      writeInstallState(paths.versionFile, nextCheckState);
    }
    if (mcpUpToDate) {
      return {
        ok: true,
        updated: false,
        upToDate: true,
        sha: latest.sha,
        date: latest.date,
        message: latest.message,
        ...paths,
      };
    }
    return {
      ok: true,
      updated: false,
      updateAvailable: true,
      currentSha: state.sha || null,
      latestSha: latest.sha,
      date: latest.date,
      message: latest.message,
      ...paths,
    };
  }

  async function trySyncBinary() {
    if (noBinary) return { skipped: true, reason: "no-binary" };
    try {
      return await syncNativeBinaryFromRelease({
        repo,
        releaseBaseUrl,
        homeDir: paths.homeDir,
        platform: paths.platform,
        arch,
        currentSha256: state.binarySha256 || null,
        force: Boolean(force || withBinary),
      });
    } catch (err) {
      if (err.isTamperError || binaryStrict) {
        throw err;
      }
      return { ok: false, error: err.message };
    }
  }

  if (mcpUpToDate) {
    const binRes = await trySyncBinary();
    if (binRes.updated) {
      const updatedState = {
        ...nextCheckState,
        binaryAsset: binRes.binaryAsset,
        binarySha256: binRes.binarySha256,
        binaryPath: binRes.binaryPath,
        updatedAt: new Date(now).toISOString(),
      };
      writeInstallState(paths.versionFile, updatedState);
      return {
        ok: true,
        updated: true,
        binaryUpdated: true,
        previousSha: state.sha || null,
        sha: latest.sha,
        date: latest.date,
        message: latest.message,
        fileCount: state.fileCount ?? 0,
        binaryAsset: binRes.binaryAsset,
        binarySha256: binRes.binarySha256,
        binaryPath: binRes.binaryPath,
        ...paths,
      };
    }

    if (fs.existsSync(paths.homeDir)) {
      writeInstallState(paths.versionFile, nextCheckState);
    }
    return {
      ok: true,
      updated: false,
      upToDate: true,
      sha: latest.sha,
      date: latest.date,
      message: latest.message,
      ...(binRes.binaryAsset ? { binaryAsset: binRes.binaryAsset } : {}),
      ...(binRes.binarySha256 ? { binarySha256: binRes.binarySha256 } : {}),
      ...(binRes.binaryPath ? { binaryPath: binRes.binaryPath } : {}),
      ...(binRes.error ? { binaryError: binRes.error } : {}),
      ...paths,
    };
  }

  const { fileCount } = await syncMcpFromGithub({
    repo,
    sha: latest.sha,
    targetMcpDir: paths.mcpDir,
    apiBaseUrl,
    rawBaseUrl,
    platform: paths.platform,
  });
  const shims = writeShims({
    homeDir: paths.homeDir,
    binDir: paths.binDir,
    mcpDir: paths.mcpDir,
    platform: paths.platform,
    completionDir: opts.completionDir || null,
  });
  const binRes = await trySyncBinary();
  const binaryAsset = binRes.binaryAsset || state.binaryAsset || null;
  const binarySha256 = binRes.binarySha256 || state.binarySha256 || null;
  const binaryPath = binRes.binaryPath || state.binaryPath || null;

  writeInstallState(paths.versionFile, {
    repo,
    branch,
    sha: latest.sha,
    commitDate: latest.date,
    commitMessage: latest.message,
    fileCount,
    ...(binaryAsset ? { binaryAsset } : {}),
    ...(binarySha256 ? { binarySha256 } : {}),
    ...(binaryPath ? { binaryPath } : {}),
    installedAt: state.installedAt || new Date(now).toISOString(),
    updatedAt: new Date(now).toISOString(),
    lastCheckAt: now,
  });

  return {
    ok: true,
    updated: true,
    previousSha: state.sha || null,
    sha: latest.sha,
    date: latest.date,
    message: latest.message,
    fileCount,
    shims,
    ...(binRes.updated ? { binaryUpdated: true } : {}),
    ...(binaryAsset ? { binaryAsset } : {}),
    ...(binarySha256 ? { binarySha256 } : {}),
    ...(binaryPath ? { binaryPath } : {}),
    ...(binRes.error ? { binaryError: binRes.error } : {}),
    ...paths,
  };
}

export function maybeTriggerBackgroundUpdate({ cliPath, args = [] } = {}) {
  try {
    if (process.env.HOLYWISP_NO_AUTO_UPDATE === "1" || process.env.CI === "true") {
      return { triggered: false, reason: "env-disabled" };
    }
    const sub = args[0];
    if (
      sub === "update" ||
      sub === "mcp" ||
      sub === "version" ||
      sub === "completion" ||
      sub === "help" ||
      sub === "--help" ||
      sub === "-h" ||
      args.includes("--background")
    ) {
      return { triggered: false, reason: "subcommand-excluded" };
    }
    const paths = getInstallPaths();
    if (paths.isGitCheckout) {
      return { triggered: false, reason: "git-checkout" };
    }
    const state = readInstallState(paths.versionFile);
    if (!state) {
      return { triggered: false, reason: "no-state" };
    }
    const envInterval = Number(process.env.HOLYWISP_UPDATE_INTERVAL_MS);
    const intervalMs = Number.isFinite(envInterval) && envInterval >= 0 ? envInterval : DEFAULT_CHECK_INTERVAL_MS;
    const now = Date.now();
    if (now - (Number(state.lastCheckAt) || 0) < intervalMs) {
      return { triggered: false, reason: "fresh" };
    }

    // Stamp lastCheckAt synchronously before spawning so parallel CLI calls do not pile up.
    writeInstallState(paths.versionFile, { ...state, lastCheckAt: now });

    const bgArgs = [cliPath, "update", "--background", "--quiet", "--home", paths.homeDir, "--bin-dir", paths.binDir];
    if (state.repo) bgArgs.push("--repo", state.repo);
    if (state.branch) bgArgs.push("--branch", state.branch);

    const child = spawn(process.execPath, bgArgs, {
      detached: true,
      stdio: "ignore",
      windowsHide: true,
      env: {
        ...process.env,
        HOLYWISP_NO_AUTO_UPDATE: "1",
      },
    });
    child.unref();
    return { triggered: true, pid: child.pid };
  } catch {
    return { triggered: false, reason: "error" };
  }
}
