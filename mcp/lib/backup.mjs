/**
 * Encrypted divide backup explorer for holyWisp (`holywisp backup` / `holywisp-backup`).
 * Decrypts and browses restic snapshots stored on Google Drive via SSH to `divide`
 * (or locally when RESTIC_* / RCLONE_CONFIG are configured with --local).
 */
import { execFile as execFileCb, spawn } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import { promisify } from "node:util";
import { discoverCandidatePrivateKeys, readAuthCache } from "./rbac.mjs";

const execFileAsync = promisify(execFileCb);

export const DEFAULT_BACKUP_HOST = "root@91.199.82.174";
export const DEFAULT_WISP_JUMP_HOST = "wisp.baby";
export const DEFAULT_EXPLORER_PORT = 8765;
export const DEFAULT_EXPLORER_BIND = "127.0.0.1";
const REMOTE_RESTIC_ENV =
  "HOME=/root XDG_CACHE_HOME=/var/cache/restic RESTIC_REPOSITORY=rclone:gdrive:divide-backups RESTIC_PASSWORD_FILE=/root/.config/divide-backup/restic-password RCLONE_CONFIG=/root/.config/rclone/rclone.conf RCLONE_DRIVE_CHUNK_SIZE=64M";

export const QUICK_PATHS = [
  { label: "divide /etc/pve", path: "/etc/pve", group: "host" },
  { label: "terp.db dumps", path: "/var/backups/terp-db", group: "db" },
  { label: "edge (CT 201)", path: "/var/backups/divide-stage/edge", group: "ct" },
  { label: "amph (CT 213)", path: "/var/backups/divide-stage/amph", group: "ct" },
  { label: "db (CT 219)", path: "/var/backups/divide-stage/db", group: "ct" },
  { label: "devbox (CT 218)", path: "/var/backups/divide-stage/devbox", group: "ct" },
  { label: "ci (CT 208)", path: "/var/backups/divide-stage/ci", group: "ct" },
  { label: "snootbox (CT 222)", path: "/var/backups/divide-stage/snootbox", group: "ct" },
  { label: "splash (CT 223)", path: "/var/backups/divide-stage/splash", group: "ct" },
  { label: "achroma (CT 224)", path: "/var/backups/divide-stage/achroma", group: "ct" },
];

export function shellQuote(arg) {
  return `'${String(arg).replace(/'/g, "'\\''")}'`;
}

export function validateSnapshotId(id = "latest") {
  const clean = String(id || "latest").trim();
  if (clean === "latest" || /^[0-9a-f]{6,64}$/i.test(clean)) {
    return clean;
  }
  throw new Error(`Invalid snapshot id: ${clean}`);
}

export function normalizeBackupPath(input = "/") {
  const raw = String(input ?? "/").trim();
  if (raw.includes("\0")) {
    throw new Error("Backup path must not contain NUL bytes");
  }
  if (!raw || raw === "/") return "/";
  if (!raw.startsWith("/")) {
    throw new Error(`Backup path must be absolute: ${raw}`);
  }
  const parts = raw.split("/").filter(Boolean);
  for (const part of parts) {
    if (part === "..") {
      throw new Error(`Backup path must not contain '..': ${raw}`);
    }
  }
  const cleaned = `/${parts.filter((p) => p !== ".").join("/")}`;
  return cleaned || "/";
}

export function validateSearchPattern(pattern) {
  const clean = String(pattern || "").trim();
  if (!clean) {
    throw new Error("Search pattern is required");
  }
  if (clean.includes("\0") || clean.length > 256) {
    throw new Error("Invalid search pattern");
  }
  return clean;
}

export function formatBytes(bytes) {
  const n = Number(bytes || 0);
  if (!Number.isFinite(n) || n <= 0) return "0 B";
  const units = ["B", "KiB", "MiB", "GiB", "TiB"];
  let val = n;
  let idx = 0;
  while (val >= 1024 && idx < units.length - 1) {
    val /= 1024;
    idx += 1;
  }
  return idx === 0 ? `${Math.round(val)} ${units[idx]}` : `${val.toFixed(val >= 100 ? 0 : 1)} ${units[idx]}`;
}

export function parseResticLsOutput(stdout, targetDir = "/", snapshotPaths = []) {
  const normDir = normalizeBackupPath(targetDir);
  const children = new Map();
  const lines = String(stdout || "").split(/\r?\n/);

  const addChild = (entry) => {
    if (!entry || !entry.name || entry.name === "." || entry.name === "..") return;
    if (!children.has(entry.name)) {
      children.set(entry.name, entry);
    }
  };

  if (normDir === "/" && Array.isArray(snapshotPaths) && snapshotPaths.length > 0) {
    for (const sp of snapshotPaths) {
      const clean = normalizeBackupPath(sp);
      const top = clean.split("/").filter(Boolean)[0];
      if (!top) continue;
      addChild({
        name: top,
        path: `/${top}`,
        type: "dir",
        size: 0,
        mtime: null,
        mode: "drwxr-xr-x",
        linktarget: null,
      });
    }
  }

  for (const line of lines) {
    const trimmed = line.trim();
    if (!trimmed) continue;
    let obj;
    try {
      obj = JSON.parse(trimmed);
    } catch {
      continue;
    }
    if (obj.message_type === "snapshot" || obj.struct_type === "snapshot") {
      continue;
    }
    if (!obj.path || typeof obj.path !== "string") continue;
    const itemPath = normalizeBackupPath(obj.path);
    if (itemPath === normDir) continue;
    const prefix = normDir === "/" ? "/" : `${normDir}/`;
    if (!itemPath.startsWith(prefix)) continue;
    const rel = itemPath.slice(prefix.length);
    const segs = rel.split("/").filter(Boolean);
    if (segs.length === 0) continue;
    if (segs.length === 1) {
      addChild({
        name: segs[0],
        path: itemPath,
        type: obj.type || "file",
        size: Number(obj.size || 0),
        mtime: obj.mtime || null,
        mode: obj.mode != null ? String(obj.mode) : "",
        linktarget: obj.linktarget || null,
      });
    } else {
      addChild({
        name: segs[0],
        path: `${prefix}${segs[0]}`,
        type: "dir",
        size: 0,
        mtime: null,
        mode: "",
        linktarget: null,
      });
    }
  }

  return [...children.values()].sort((a, b) => {
    const aDir = a.type === "dir" ? 0 : 1;
    const bDir = b.type === "dir" ? 0 : 1;
    if (aDir !== bDir) return aDir - bDir;
    return a.name.localeCompare(b.name);
  });
}

export function parseResticFindOutput(stdout) {
  const results = [];
  const trimmed = String(stdout || "").trim();
  if (!trimmed) return results;
  let parsed;
  try {
    parsed = JSON.parse(trimmed);
  } catch {
    return results;
  }
  const batches = Array.isArray(parsed) ? parsed : [parsed];
  for (const batch of batches) {
    if (!batch || !Array.isArray(batch.matches)) continue;
    for (const m of batch.matches) {
      if (!m || typeof m.path !== "string") continue;
      results.push({
        path: m.path,
        type: m.type || "file",
        size: Number(m.size || 0),
        mtime: m.mtime || null,
        mode: m.mode != null ? String(m.mode) : "",
      });
    }
  }
  return results;
}

export async function resolveBackupConnection({
  host = null,
  sshKey = null,
  local = false,
  execFileImpl = execFileAsync,
  homeDir = os.homedir(),
  cwd = process.cwd(),
  candidateKeys = null,
} = {}) {
  if (local) {
    return { mode: "local", host: "local", identityFile: null, viaWispBaby: false };
  }

  const explicitHost = host || process.env.HOLYWISP_BACKUP_HOST || null;
  const targets = explicitHost
    ? [{ host: explicitHost, viaWispBaby: false }]
    : [
        { host: DEFAULT_BACKUP_HOST, viaWispBaby: false },
        { host: "divide", viaWispBaby: false },
        { host: DEFAULT_WISP_JUMP_HOST, viaWispBaby: true },
      ];

  let cachedAuth = null;
  try {
    cachedAuth = readAuthCache();
  } catch {
    cachedAuth = null;
  }

  const keys = [];
  const seenKeys = new Set();
  const addKey = (k) => {
    const val = k ? String(k).trim() : "";
    if (!val) return;
    if (seenKeys.has(val)) return;
    seenKeys.add(val);
    keys.push(val);
  };

  addKey(sshKey);
  addKey(process.env.HOLYWISP_BACKUP_SSH_KEY);
  addKey(process.env.HOLYWISP_SSH_KEY);
  addKey(cachedAuth?.identityFile);

  // Try default SSH config / agent first (represented by null) before explicit key files.
  const keyOrder = [...keys, null];
  const discovered = Array.isArray(candidateKeys)
    ? candidateKeys
    : discoverCandidatePrivateKeys({ homeDir, cwd });
  for (const dk of discovered) {
    if (!seenKeys.has(dk)) {
      seenKeys.add(dk);
      keyOrder.push(dk);
    }
  }

  const probeCmdBase = "test -r /root/.config/divide-backup/restic-password && echo OK";
  let lastErr = null;

  for (const target of targets) {
    const remoteProbe = target.viaWispBaby
      ? `ssh -o BatchMode=yes -o ConnectTimeout=5 ${shellQuote(DEFAULT_BACKUP_HOST)} ${shellQuote(probeCmdBase)}`
      : probeCmdBase;
    for (const keyPath of keyOrder) {
      const sshArgs = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5"];
      if (keyPath) {
        sshArgs.push("-i", keyPath, "-o", "IdentitiesOnly=yes");
      }
      sshArgs.push(target.host, remoteProbe);
      try {
        const { stdout } = await execFileImpl("ssh", sshArgs, {
          timeout: 10_000,
          maxBuffer: 1024 * 1024,
        });
        if (String(stdout || "").trim().endsWith("OK")) {
          return {
            mode: "ssh",
            host: target.host,
            identityFile: keyPath,
            viaWispBaby: target.viaWispBaby,
          };
        }
      } catch (err) {
        lastErr = err;
      }
    }
  }

  throw new Error(
    `Could not connect to divide backups via direct SSH or ${DEFAULT_WISP_JUMP_HOST}: ${lastErr?.message || "no matching SSH key"}`,
  );
}

export function createBackupClient(options = {}) {
  const requestedHost = options.host || process.env.HOLYWISP_BACKUP_HOST || null;
  const local = Boolean(options.local);
  const requestedKey = options.sshKey || process.env.HOLYWISP_BACKUP_SSH_KEY || null;
  const execFileImpl = options.execFileImpl || execFileAsync;
  const spawnImpl = options.spawnImpl || spawn;
  const cacheTtlMs = Number.isFinite(options.cacheTtlMs) ? options.cacheTtlMs : 20_000;

  let resolvedConn = null;
  let resolvePromise = null;
  let snapshotsCache = null;
  let snapshotsCacheAt = 0;
  const lsCache = new Map();

  async function ensureConnection() {
    if (resolvedConn) return resolvedConn;
    if (!resolvePromise) {
      resolvePromise = resolveBackupConnection({
        host: requestedHost,
        sshKey: requestedKey,
        local,
        execFileImpl,
      }).then((conn) => {
        resolvedConn = conn;
        return conn;
      });
    }
    return resolvePromise;
  }

  function sshBaseArgs(conn) {
    const args = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "ServerAliveInterval=15"];
    if (conn.identityFile) {
      args.push("-i", conn.identityFile, "-o", "IdentitiesOnly=yes");
    }
    args.push(conn.host);
    return args;
  }

  function wrapRemoteCmd(conn, remoteCmd) {
    if (conn.viaWispBaby) {
      return `ssh -o BatchMode=yes -o ConnectTimeout=10 ${shellQuote(DEFAULT_BACKUP_HOST)} ${shellQuote(remoteCmd)}`;
    }
    return remoteCmd;
  }

  async function runRemoteShell(remoteCmd, execOpts = {}) {
    const conn = await ensureConnection();
    const args = [...sshBaseArgs(conn), wrapRemoteCmd(conn, remoteCmd)];
    const { stdout, stderr } = await execFileImpl("ssh", args, {
      maxBuffer: 32 * 1024 * 1024,
      timeout: execOpts.timeout ?? 120_000,
    });
    return { stdout: String(stdout || ""), stderr: String(stderr || "") };
  }

  async function runResticArgs(resticArgs, execOpts = {}) {
    const conn = await ensureConnection();
    if (conn.mode === "local") {
      const { stdout, stderr } = await execFileImpl("restic", resticArgs, {
        maxBuffer: 32 * 1024 * 1024,
        timeout: execOpts.timeout ?? 120_000,
      });
      return { stdout: String(stdout || ""), stderr: String(stderr || "") };
    }
    const cmd = `${REMOTE_RESTIC_ENV} restic ${resticArgs.map(shellQuote).join(" ")}`;
    return runRemoteShell(cmd, execOpts);
  }

  function spawnResticDump(snapshotId, targetPath) {
    const snap = validateSnapshotId(snapshotId);
    const normPath = normalizeBackupPath(targetPath);
    if (local) {
      return spawnImpl("restic", ["dump", snap, normPath], { stdio: ["ignore", "pipe", "pipe"] });
    }
    const conn = resolvedConn || {
      mode: "ssh",
      host: requestedHost || DEFAULT_BACKUP_HOST,
      identityFile: requestedKey || null,
      viaWispBaby: false,
    };
    const cmd = `${REMOTE_RESTIC_ENV} restic dump ${shellQuote(snap)} ${shellQuote(normPath)}`;
    return spawnImpl("ssh", [...sshBaseArgs(conn), wrapRemoteCmd(conn, cmd)], {
      stdio: ["ignore", "pipe", "pipe"],
    });
  }

  async function getStatus() {
    if (local) {
      const snaps = await listSnapshots();
      return {
        mode: "local",
        host: "local",
        repository: process.env.RESTIC_REPOSITORY || "rclone:gdrive:divide-backups",
        status: snaps.length > 0 ? "ok" : "unknown",
        snapshotCount: snaps.length,
        latestSnapshot: snaps[0] || null,
        timer: null,
        remoteSize: null,
        containers: {},
        containerList: [],
      };
    }

    const script = [
      "status_json=$(cat /var/backups/divide-backup-status.json 2>/dev/null || echo '{}')",
      "timer_state=$(systemctl show divide-backup.timer --property=ActiveState,NextElapseUSecRealtime --no-pager 2>/dev/null || echo '')",
      "rclone_size=$(RCLONE_CONFIG=/root/.config/rclone/rclone.conf rclone size gdrive:divide-backups --json 2>/dev/null || echo '{}')",
      "python3 - \"$status_json\" \"$timer_state\" \"$rclone_size\" <<'PY'",
      "import json, sys",
      "def parse_json(s):",
      "    try: return json.loads(s)",
      "    except Exception: return {}",
      "status = parse_json(sys.argv[1])",
      "timer = {}",
      "for line in sys.argv[2].splitlines():",
      "    if '=' in line:",
      "        k, v = line.split('=', 1)",
      "        timer[k.strip()] = v.strip()",
      "rsize = parse_json(sys.argv[3])",
      "status['mode'] = 'ssh'",
      "status['timer'] = {",
      "    'activeState': timer.get('ActiveState') or None,",
      "    'nextRun': timer.get('NextElapseUSecRealtime') or None,",
      "}",
      "status['remoteSize'] = {",
      "    'count': rsize.get('count'),",
      "    'bytes': rsize.get('bytes'),",
      "} if rsize else None",
      "print(json.dumps(status))",
      "PY",
    ].join("\n");

    const conn = await ensureConnection();
    const { stdout } = await runRemoteShell(script, { timeout: 30_000 });
    const parsed = JSON.parse(stdout.trim() || "{}");
    parsed.resolvedConnection = {
      host: conn.host,
      viaWispBaby: Boolean(conn.viaWispBaby),
      identityFile: conn.identityFile ? path.basename(conn.identityFile) : null,
    };
    return parsed;
  }

  async function listSnapshots({ force = false } = {}) {
    if (!force && snapshotsCache && Date.now() - snapshotsCacheAt < cacheTtlMs) {
      return snapshotsCache;
    }
    const { stdout } = await runResticArgs(["snapshots", "--json"]);
    let raw = [];
    try {
      raw = JSON.parse(stdout || "[]");
    } catch {
      raw = [];
    }
    const list = (Array.isArray(raw) ? raw : [])
      .map((s) => ({
        id: s.id || "",
        shortId: s.short_id || String(s.id || "").slice(0, 8),
        time: s.time || null,
        hostname: s.hostname || "",
        tags: Array.isArray(s.tags) ? s.tags : [],
        paths: Array.isArray(s.paths) ? s.paths : [],
        summary: s.summary || null,
      }))
      .sort((a, b) => String(b.time || "").localeCompare(String(a.time || "")));
    snapshotsCache = list;
    snapshotsCacheAt = Date.now();
    return list;
  }

  async function resolveSnapshot(snapshotId) {
    const clean = validateSnapshotId(snapshotId);
    const snaps = await listSnapshots();
    if (clean === "latest") return snaps[0] || null;
    return snaps.find((s) => s.id === clean || s.shortId === clean || s.id.startsWith(clean)) || null;
  }

  async function listDir(snapshotId = "latest", dirPath = "/", { force = false } = {}) {
    const snap = validateSnapshotId(snapshotId);
    const normPath = normalizeBackupPath(dirPath);
    const cacheKey = `${snap}:${normPath}`;
    if (!force) {
      const hit = lsCache.get(cacheKey);
      if (hit && Date.now() - hit.at < cacheTtlMs) {
        return hit.data;
      }
    }
    const snapMeta = await resolveSnapshot(snap);
    if (normPath === "/") {
      const entries = parseResticLsOutput("", "/", snapMeta?.paths || []);
      const data = { snapshot: snapMeta?.shortId || snap, path: "/", entries };
      lsCache.set(cacheKey, { at: Date.now(), data });
      return data;
    }
    const { stdout } = await runResticArgs(["ls", snap, "--json", normPath]);
    const entries = parseResticLsOutput(stdout, normPath, snapMeta?.paths || []);
    const data = { snapshot: snapMeta?.shortId || snap, path: normPath, entries };
    lsCache.set(cacheKey, { at: Date.now(), data });
    return data;
  }

  async function findFiles(snapshotId = "latest", pattern) {
    const snap = validateSnapshotId(snapshotId);
    const cleanPattern = validateSearchPattern(pattern);
    const { stdout } = await runResticArgs(["find", "--json", "-s", snap, cleanPattern]);
    const matches = parseResticFindOutput(stdout);
    return { snapshot: snap, query: cleanPattern, matches };
  }

  async function previewFile(snapshotId = "latest", filePath, maxBytes = 512 * 1024) {
    await ensureConnection();
    const normPath = normalizeBackupPath(filePath);
    const child = spawnResticDump(snapshotId, normPath);
    return new Promise((resolve, reject) => {
      const chunks = [];
      let total = 0;
      let truncated = false;
      let stderrBuf = "";
      let finished = false;

      child.stderr.on("data", (chunk) => {
        if (stderrBuf.length < 2048) stderrBuf += chunk.toString("utf8");
      });
      child.stdout.on("data", (chunk) => {
        if (truncated) return;
        const remaining = maxBytes - total;
        if (chunk.length > remaining) {
          chunks.push(chunk.subarray(0, remaining));
          total += remaining;
          truncated = true;
          try {
            child.kill("SIGTERM");
          } catch {}
        } else {
          chunks.push(chunk);
          total += chunk.length;
        }
      });
      child.on("error", (err) => {
        if (finished) return;
        finished = true;
        reject(err);
      });
      child.on("close", (code) => {
        if (finished) return;
        finished = true;
        if (!truncated && code !== 0) {
          reject(new Error(stderrBuf.trim() || `restic dump exited with code ${code}`));
          return;
        }
        const buf = Buffer.concat(chunks);
        const isBinary = buf.includes(0);
        resolve({
          snapshot: validateSnapshotId(snapshotId),
          path: normPath,
          size: total,
          truncated,
          isBinary,
          text: isBinary ? "" : buf.toString("utf8"),
        });
      });
    });
  }

  async function pullPath(snapshotId = "latest", targetPath, destPath) {
    await ensureConnection();
    const normPath = normalizeBackupPath(targetPath);
    const resolvedDest = path.resolve(destPath);
    const child = spawnResticDump(snapshotId, normPath);
    fs.mkdirSync(path.dirname(resolvedDest), { recursive: true });
    const outStream = fs.createWriteStream(resolvedDest);
    return new Promise((resolve, reject) => {
      let stderrBuf = "";
      let bytes = 0;
      child.stderr.on("data", (chunk) => {
        if (stderrBuf.length < 2048) stderrBuf += chunk.toString("utf8");
      });
      child.stdout.on("data", (chunk) => {
        bytes += chunk.length;
      });
      child.stdout.pipe(outStream);
      child.on("error", reject);
      outStream.on("error", reject);
      child.on("close", (code) => {
        outStream.end(() => {
          if (code !== 0) {
            reject(new Error(stderrBuf.trim() || `restic dump exited with code ${code}`));
            return;
          }
          resolve({ snapshot: validateSnapshotId(snapshotId), path: normPath, dest: resolvedDest, bytes });
        });
      });
    });
  }

  async function checkRepo({ readDataSubset = "" } = {}) {
    const args = ["check"];
    if (readDataSubset) {
      const clean = String(readDataSubset).trim();
      if (!/^[0-9]{1,3}%$/.test(clean) && !/^[0-9]+\/[0-9]+$/.test(clean)) {
        throw new Error(`Invalid read-data-subset: ${clean}`);
      }
      args.push(`--read-data-subset=${clean}`);
    }
    const { stdout, stderr } = await runResticArgs(args, { timeout: 300_000 });
    return { ok: true, output: `${stdout}${stderr}`.trim() };
  }

  return {
    host: requestedHost || DEFAULT_BACKUP_HOST,
    local,
    ensureConnection,
    getStatus,
    listSnapshots,
    listDir,
    findFiles,
    previewFile,
    streamFile: spawnResticDump,
    pullPath,
    checkRepo,
  };
}

export function renderBackupStatusText(status) {
  if (!status || typeof status !== "object") {
    return "No backup status available.\n";
  }
  const lines = [
    `holyWisp Backup Status (${status.host || "divide"})`,
    `  Repository : ${status.repository || "gdrive:divide-backups"}`,
    `  Status     : ${status.status || "unknown"}`,
    `  Snapshot   : ${status.snapshotId ? String(status.snapshotId).slice(0, 8) : status.latestSnapshot?.shortId || "none"} (${status.snapshotCount ?? 0} total)`,
    `  Finished   : ${status.finishedAt || status.latestSnapshot?.time || "unknown"}`,
    `  Duration   : ${status.durationSec != null ? `${status.durationSec}s` : "n/a"}`,
    `  Processed  : ${status.totalBytesProcessed != null ? formatBytes(status.totalBytesProcessed) : "n/a"}`,
    `  Added      : ${status.dataAddedPackedBytes != null ? formatBytes(status.dataAddedPackedBytes) : "n/a"}`,
  ];
  if (status.remoteSize && status.remoteSize.bytes != null) {
    lines.push(`  Drive Size : ${formatBytes(status.remoteSize.bytes)} (${status.remoteSize.count ?? "?"} objects)`);
  }
  if (status.resolvedConnection) {
    const rc = status.resolvedConnection;
    const keyLabel = rc.identityFile || "default/agent";
    const route = rc.viaWispBaby ? `${rc.host} -> ${DEFAULT_BACKUP_HOST}` : rc.host;
    lines.push(`  Connection : ${route} (key: ${keyLabel})`);
  }
  if (status.timer && status.timer.activeState) {
    lines.push(`  Timer      : ${status.timer.activeState}${status.timer.nextRun ? ` (next: ${status.timer.nextRun})` : ""}`);
  }
  if (status.terpdb) {
    lines.push(`  terp.db    : ${status.terpdb.status} (${formatBytes(status.terpdb.bytes || 0)})`);
  }
  const list = Array.isArray(status.containerList) ? status.containerList : [];
  if (list.length > 0) {
    lines.push("", "  Containers:");
    for (const ct of list) {
      const name = String(ct.name || "").padEnd(10);
      const st = String(ct.status || "").padEnd(7);
      const sz = formatBytes(ct.stagedBytes || 0).padStart(10);
      lines.push(`    CT ${String(ct.vmid).padEnd(3)} ${name} ${st} ${sz}  ${ct.durationSec ?? 0}s`);
    }
  }
  return `${lines.join("\n")}\n`;
}

export function renderSnapshotsText(snapshots) {
  const list = Array.isArray(snapshots) ? snapshots : [];
  if (list.length === 0) return "No snapshots found.\n";
  const lines = ["ID        TIME                  HOST    TAGS          SIZE"];
  for (const s of list) {
    const id = String(s.shortId || s.id || "").padEnd(8);
    const t = String(s.time || "").replace("T", " ").slice(0, 19).padEnd(19);
    const h = String(s.hostname || "").padEnd(7);
    const tags = (s.tags || []).join(",").padEnd(13);
    const sz = s.summary?.total_bytes_processed != null ? formatBytes(s.summary.total_bytes_processed) : "";
    lines.push(`${id}  ${t}   ${h} ${tags} ${sz}`);
  }
  return `${lines.join("\n")}\n`;
}

const EXPLORER_HTML = `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8" />
<meta name="viewport" content="width=device-width, initial-scale=1" />
<title>holyWisp Backup Explorer</title>
<style>
  :root {
    --bg: #0f1117;
    --panel: #161922;
    --panel-2: #1d2230;
    --border: #2a3142;
    --fg: #e6ebf5;
    --muted: #8f9bb3;
    --accent: #7aa2f7;
    --ok: #3fb950;
    --warn: #d29922;
    --err: #f85149;
    --mono: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
  }
  * { box-sizing: border-box; }
  html, body { margin: 0; height: 100%; background: var(--bg); color: var(--fg); font: 13px/1.45 system-ui, -apple-system, sans-serif; }
  .app { display: flex; flex-direction: column; height: 100%; }
  header { display: flex; align-items: center; gap: 12px; padding: 10px 14px; background: var(--panel); border-bottom: 1px solid var(--border); flex-wrap: wrap; }
  .brand { font-weight: 700; font-size: 14px; color: var(--fg); display: flex; align-items: center; gap: 8px; }
  .badge { display: inline-flex; align-items: center; padding: 2px 8px; border-radius: 999px; font-size: 11px; font-weight: 600; background: var(--panel-2); border: 1px solid var(--border); color: var(--muted); }
  .badge.ok { color: var(--ok); border-color: rgba(63,185,80,0.4); }
  .badge.err { color: var(--err); border-color: rgba(248,81,73,0.4); }
  .spacer { flex: 1; }
  select, input, button { background: var(--panel-2); color: var(--fg); border: 1px solid var(--border); border-radius: 6px; padding: 6px 10px; font: inherit; }
  button { cursor: pointer; }
  button:hover { border-color: var(--accent); }
  button.primary { background: rgba(122,162,247,0.16); border-color: rgba(122,162,247,0.5); color: var(--accent); }
  .chips { display: flex; gap: 6px; padding: 6px 14px; background: var(--panel); border-bottom: 1px solid var(--border); flex-wrap: wrap; font-size: 11px; }
  .chip { padding: 2px 8px; border-radius: 4px; background: var(--panel-2); border: 1px solid var(--border); color: var(--muted); }
  .chip.ok { border-color: rgba(63,185,80,0.35); color: var(--fg); }
  .main { display: grid; grid-template-columns: 220px 1fr 42%; flex: 1; min-height: 0; }
  aside { background: var(--panel); border-right: 1px solid var(--border); overflow-y: auto; padding: 10px; }
  aside h3 { margin: 8px 6px 4px; font-size: 11px; text-transform: uppercase; letter-spacing: 0.05em; color: var(--muted); }
  .nav-btn { display: block; width: 100%; text-align: left; border: 0; background: transparent; padding: 6px 8px; border-radius: 6px; color: var(--fg); }
  .nav-btn:hover { background: var(--panel-2); }
  .browser { display: flex; flex-direction: column; min-width: 0; min-height: 0; border-right: 1px solid var(--border); }
  .toolbar { display: flex; gap: 8px; align-items: center; padding: 8px 12px; border-bottom: 1px solid var(--border); background: var(--panel); }
  .crumbs { display: flex; align-items: center; gap: 4px; flex: 1; min-width: 0; overflow-x: auto; font-family: var(--mono); font-size: 12px; }
  .crumb { border: 0; background: transparent; padding: 2px 4px; color: var(--accent); cursor: pointer; }
  .table-wrap { flex: 1; overflow: auto; }
  table { width: 100%; border-collapse: collapse; }
  th, td { text-align: left; padding: 7px 12px; border-bottom: 1px solid rgba(42,49,66,0.55); white-space: nowrap; }
  th { position: sticky; top: 0; background: var(--panel); color: var(--muted); font-size: 11px; font-weight: 600; }
  tr:hover td { background: rgba(122,162,247,0.06); }
  td.name { white-space: normal; word-break: break-all; width: 100%; }
  .link { color: var(--accent); cursor: pointer; text-decoration: none; }
  .link.file { color: var(--fg); }
  .mono { font-family: var(--mono); font-size: 12px; }
  .muted { color: var(--muted); }
  .preview { display: flex; flex-direction: column; min-width: 0; min-height: 0; background: var(--bg); }
  .preview-head { display: flex; align-items: center; gap: 8px; padding: 8px 12px; background: var(--panel); border-bottom: 1px solid var(--border); }
  .preview-path { flex: 1; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-family: var(--mono); font-size: 12px; }
  pre { margin: 0; padding: 12px; flex: 1; overflow: auto; font-family: var(--mono); font-size: 12px; line-height: 1.5; white-space: pre-wrap; word-break: break-word; }
  .empty { padding: 24px; color: var(--muted); }
  @media (max-width: 980px) { .main { grid-template-columns: 180px 1fr; } .preview { display: none; } }
</style>
</head>
<body>
<div class="app">
  <header>
    <div class="brand">holyWisp Backup Explorer <span id="statusBadge" class="badge">loading</span></div>
    <span id="metaText" class="muted mono"></span>
    <span class="spacer"></span>
    <select id="snapSelect" title="Select snapshot"></select>
    <button id="checkBtn" class="primary" type="button">Verify Repo</button>
    <button id="refreshBtn" type="button">Refresh</button>
  </header>
  <div id="chips" class="chips"></div>
  <div class="main">
    <aside id="sidebar"></aside>
    <section class="browser">
      <div class="toolbar">
        <div id="crumbs" class="crumbs"></div>
        <form id="searchForm" style="display:flex;gap:6px;">
          <input id="searchInput" type="search" placeholder="Find files (e.g. *.env, vault*)" style="width:210px;" />
          <button type="submit">Find</button>
        </form>
      </div>
      <div class="table-wrap">
        <table>
          <thead><tr><th>Name</th><th>Size</th><th>Modified</th><th>Actions</th></tr></thead>
          <tbody id="rows"></tbody>
        </table>
      </div>
    </section>
    <section class="preview">
      <div class="preview-head">
        <div id="previewPath" class="preview-path muted">Select a file to decrypt and preview</div>
        <button id="copyBtn" type="button" disabled>Copy</button>
        <a id="downloadLink" href="#" style="display:none;"><button class="primary" type="button">Download</button></a>
      </div>
      <pre id="previewBody" class="empty">Decrypted bytes stream directly from restic on demand. Nothing is stored unencrypted on disk.</pre>
    </section>
  </div>
</div>
<script>
const QUICK = ${JSON.stringify(QUICK_PATHS)};
let currentSnap = "latest";
let currentPath = "/var/backups/divide-stage";
let lastPreviewText = "";

function fmtBytes(n) {
  n = Number(n || 0);
  if (!Number.isFinite(n) || n <= 0) return "-";
  const u = ["B","KiB","MiB","GiB","TiB"];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return i === 0 ? Math.round(n) + " " + u[i] : n.toFixed(n >= 100 ? 0 : 1) + " " + u[i];
}
function dlUrl(p) {
  return "/api/download?snapshot=" + encodeURIComponent(currentSnap) + "&path=" + encodeURIComponent(p);
}
function renderSidebar() {
  const sb = document.getElementById("sidebar");
  sb.innerHTML = "<h3>Quick Jump</h3>";
  const rootBtn = document.createElement("button");
  rootBtn.className = "nav-btn";
  rootBtn.textContent = "/ (snapshot root)";
  rootBtn.onclick = () => loadDir("/");
  sb.appendChild(rootBtn);
  const stageBtn = document.createElement("button");
  stageBtn.className = "nav-btn";
  stageBtn.textContent = "All Guests (/divide-stage)";
  stageBtn.onclick = () => loadDir("/var/backups/divide-stage");
  sb.appendChild(stageBtn);
  for (const q of QUICK) {
    const b = document.createElement("button");
    b.className = "nav-btn";
    b.textContent = q.label;
    b.onclick = () => loadDir(q.path);
    sb.appendChild(b);
  }
}
function renderCrumbs(p) {
  const el = document.getElementById("crumbs");
  el.innerHTML = "";
  const root = document.createElement("button");
  root.className = "crumb";
  root.textContent = "/";
  root.onclick = () => loadDir("/");
  el.appendChild(root);
  const parts = p.split("/").filter(Boolean);
  let acc = "";
  for (const part of parts) {
    acc += "/" + part;
    const target = acc;
    const sep = document.createElement("span");
    sep.className = "muted";
    sep.textContent = "/";
    el.appendChild(sep);
    const b = document.createElement("button");
    b.className = "crumb";
    b.textContent = part;
    b.onclick = () => loadDir(target);
    el.appendChild(b);
  }
}
function renderRows(entries, isSearch) {
  const tbody = document.getElementById("rows");
  tbody.innerHTML = "";
  if (!entries || entries.length === 0) {
    tbody.innerHTML = '<tr><td colspan="4" class="empty">No entries found.</td></tr>';
    return;
  }
  for (const e of entries) {
    const tr = document.createElement("tr");
    const tdName = document.createElement("td");
    tdName.className = "name";
    const a = document.createElement("a");
    a.className = e.type === "dir" ? "link" : "link file";
    a.textContent = (e.type === "dir" ? "[dir] " : "") + (isSearch ? e.path : e.name);
    a.onclick = (ev) => {
      ev.preventDefault();
      if (e.type === "dir") loadDir(e.path);
      else loadPreview(e.path);
    };
    tdName.appendChild(a);
    const tdSize = document.createElement("td");
    tdSize.className = "mono muted";
    tdSize.textContent = e.type === "dir" ? "-" : fmtBytes(e.size);
    const tdTime = document.createElement("td");
    tdTime.className = "mono muted";
    tdTime.textContent = e.mtime ? String(e.mtime).replace("T", " ").slice(0, 19) : "-";
    const tdAct = document.createElement("td");
    const dl = document.createElement("a");
    dl.className = "link";
    dl.href = dlUrl(e.path);
    dl.textContent = e.type === "dir" ? "tar" : "download";
    tdAct.appendChild(dl);
    tr.append(tdName, tdSize, tdTime, tdAct);
    tbody.appendChild(tr);
  }
}
async function loadStatus() {
  const res = await fetch("/api/status");
  const st = await res.json();
  const badge = document.getElementById("statusBadge");
  badge.textContent = st.status || "unknown";
  badge.className = "badge " + (st.status === "ok" ? "ok" : "err");
  const parts = [];
  if (st.snapshotCount != null) parts.push(st.snapshotCount + " snapshots");
  if (st.remoteSize && st.remoteSize.bytes != null) parts.push(fmtBytes(st.remoteSize.bytes) + " on Drive");
  if (st.finishedAt) parts.push("last: " + st.finishedAt.replace("T", " ").replace("Z", " UTC"));
  document.getElementById("metaText").textContent = parts.join(" | ");
  const chips = document.getElementById("chips");
  chips.innerHTML = "";
  if (st.terpdb) {
    const c = document.createElement("span");
    c.className = "chip " + (st.terpdb.status === "ok" ? "ok" : "");
    c.textContent = "terp.db: " + st.terpdb.status + " (" + fmtBytes(st.terpdb.bytes) + ")";
    chips.appendChild(c);
  }
  for (const ct of (st.containerList || [])) {
    const c = document.createElement("span");
    c.className = "chip " + (ct.status === "ok" ? "ok" : "");
    c.textContent = ct.name + ": " + fmtBytes(ct.stagedBytes);
    chips.appendChild(c);
  }
}
async function loadSnapshots() {
  const res = await fetch("/api/snapshots");
  const data = await res.json();
  const sel = document.getElementById("snapSelect");
  sel.innerHTML = "";
  for (const s of (data.snapshots || [])) {
    const opt = document.createElement("option");
    opt.value = s.shortId || s.id;
    const sz = s.summary && s.summary.total_bytes_processed ? " (" + fmtBytes(s.summary.total_bytes_processed) + ")" : "";
    opt.textContent = s.shortId + "  " + String(s.time || "").replace("T", " ").slice(0, 19) + sz;
    sel.appendChild(opt);
  }
  if (sel.options.length > 0 && currentSnap === "latest") {
    currentSnap = sel.options[0].value;
  }
  sel.value = currentSnap;
}
async function loadDir(p) {
  currentPath = p;
  renderCrumbs(p);
  document.getElementById("rows").innerHTML = '<tr><td colspan="4" class="empty">Decrypting listing...</td></tr>';
  const res = await fetch("/api/ls?snapshot=" + encodeURIComponent(currentSnap) + "&path=" + encodeURIComponent(p));
  const data = await res.json();
  if (!res.ok) {
    document.getElementById("rows").innerHTML = '<tr><td colspan="4" class="empty">' + (data.error || "Error") + '</td></tr>';
    return;
  }
  renderRows(data.entries || [], false);
}
async function loadPreview(p) {
  const head = document.getElementById("previewPath");
  const body = document.getElementById("previewBody");
  const copyBtn = document.getElementById("copyBtn");
  const dlLink = document.getElementById("downloadLink");
  head.textContent = p;
  body.textContent = "Decrypting " + p + "...";
  body.className = "empty";
  dlLink.href = dlUrl(p);
  dlLink.style.display = "inline-block";
  copyBtn.disabled = true;
  const res = await fetch("/api/preview?snapshot=" + encodeURIComponent(currentSnap) + "&path=" + encodeURIComponent(p));
  const data = await res.json();
  if (!res.ok) {
    body.textContent = data.error || "Preview failed";
    return;
  }
  if (data.isBinary) {
    body.textContent = "Binary file (" + fmtBytes(data.size) + (data.truncated ? "+" : "") + "). Use Download to save the decrypted file.";
    lastPreviewText = "";
    return;
  }
  body.className = "";
  lastPreviewText = data.text || "";
  body.textContent = lastPreviewText + (data.truncated ? "\\n\\n[truncated at " + fmtBytes(data.size) + "; click Download for full file]" : "");
  copyBtn.disabled = false;
}
document.getElementById("snapSelect").onchange = (ev) => {
  currentSnap = ev.target.value;
  loadDir(currentPath);
};
document.getElementById("refreshBtn").onclick = () => { loadStatus(); loadSnapshots(); loadDir(currentPath); };
document.getElementById("copyBtn").onclick = async () => {
  if (!lastPreviewText) return;
  await navigator.clipboard.writeText(lastPreviewText);
  const b = document.getElementById("copyBtn");
  b.textContent = "Copied";
  setTimeout(() => { b.textContent = "Copy"; }, 1200);
};
document.getElementById("checkBtn").onclick = async () => {
  const body = document.getElementById("previewBody");
  document.getElementById("previewPath").textContent = "restic check";
  body.className = "";
  body.textContent = "Running restic check on repository...";
  const res = await fetch("/api/check", { method: "POST" });
  const data = await res.json();
  body.textContent = data.output || data.error || (data.ok ? "OK" : "Failed");
};
document.getElementById("searchForm").onsubmit = async (ev) => {
  ev.preventDefault();
  const q = document.getElementById("searchInput").value.trim();
  if (!q) { loadDir(currentPath); return; }
  document.getElementById("rows").innerHTML = '<tr><td colspan="4" class="empty">Searching snapshot...</td></tr>';
  const res = await fetch("/api/find?snapshot=" + encodeURIComponent(currentSnap) + "&q=" + encodeURIComponent(q));
  const data = await res.json();
  if (!res.ok) {
    document.getElementById("rows").innerHTML = '<tr><td colspan="4" class="empty">' + (data.error || "Search failed") + '</td></tr>';
    return;
  }
  renderRows(data.matches || [], true);
};
renderSidebar();
loadStatus().catch(() => {});
loadSnapshots().then(() => loadDir(currentPath)).catch(() => loadDir(currentPath));
</script>
</body>
</html>
`;

function sendJson(res, statusCode, payload) {
  const body = JSON.stringify(payload);
  res.writeHead(statusCode, {
    "Content-Type": "application/json; charset=utf-8",
    "Cache-Control": "no-store",
    "Content-Length": Buffer.byteLength(body),
  });
  res.end(body);
}

export async function startBackupExplorerServer(options = {}) {
  const port = options.port ?? DEFAULT_EXPLORER_PORT;
  const bind = options.bind || DEFAULT_EXPLORER_BIND;
  const client =
    options.client ||
    createBackupClient({
      host: options.host,
      local: options.local,
      sshKey: options.sshKey,
    });

  const server = http.createServer(async (req, res) => {
    try {
      const url = new URL(req.url || "/", `http://${req.headers.host || "127.0.0.1"}`);
      const p = url.pathname;

      if (req.method === "GET" && p === "/") {
        res.writeHead(200, {
          "Content-Type": "text/html; charset=utf-8",
          "Cache-Control": "no-store",
        });
        res.end(EXPLORER_HTML);
        return;
      }

      if (req.method === "GET" && p === "/api/status") {
        const status = await client.getStatus();
        sendJson(res, 200, status);
        return;
      }

      if (req.method === "GET" && p === "/api/snapshots") {
        const force = url.searchParams.get("force") === "1";
        const snapshots = await client.listSnapshots({ force });
        sendJson(res, 200, { snapshots });
        return;
      }

      if (req.method === "GET" && p === "/api/ls") {
        const snap = validateSnapshotId(url.searchParams.get("snapshot") || "latest");
        const dirPath = normalizeBackupPath(url.searchParams.get("path") || "/");
        const force = url.searchParams.get("force") === "1";
        const data = await client.listDir(snap, dirPath, { force });
        sendJson(res, 200, data);
        return;
      }

      if (req.method === "GET" && p === "/api/find") {
        const snap = validateSnapshotId(url.searchParams.get("snapshot") || "latest");
        const q = validateSearchPattern(url.searchParams.get("q") || "");
        const data = await client.findFiles(snap, q);
        sendJson(res, 200, data);
        return;
      }

      if (req.method === "GET" && p === "/api/preview") {
        const snap = validateSnapshotId(url.searchParams.get("snapshot") || "latest");
        const filePath = normalizeBackupPath(url.searchParams.get("path") || "/");
        const data = await client.previewFile(snap, filePath);
        sendJson(res, 200, data);
        return;
      }

      if (req.method === "GET" && p === "/api/download") {
        const snap = validateSnapshotId(url.searchParams.get("snapshot") || "latest");
        const filePath = normalizeBackupPath(url.searchParams.get("path") || "/");
        const baseName = path.posix.basename(filePath) || "backup-root";
        const safeName = baseName.replace(/[^a-zA-Z0-9._-]/g, "_");
        const child = client.streamFile(snap, filePath);
        res.writeHead(200, {
          "Content-Type": "application/octet-stream",
          "Content-Disposition": `attachment; filename="${safeName}"`,
          "Cache-Control": "no-store",
        });
        child.stdout.pipe(res);
        if (typeof child.on === "function") {
          child.on("error", () => {
            if (!res.headersSent) sendJson(res, 500, { error: "Stream failed" });
            else res.end();
          });
        }
        req.on("close", () => {
          try {
            child.kill?.("SIGTERM");
          } catch {}
        });
        return;
      }

      if (req.method === "POST" && p === "/api/check") {
        const subset = url.searchParams.get("subset") || "";
        const data = await client.checkRepo({ readDataSubset: subset });
        sendJson(res, 200, data);
        return;
      }

      sendJson(res, 404, { error: "Not found" });
    } catch (err) {
      if (!res.headersSent) sendJson(res, 400, { error: err?.message || String(err) });
      else res.end();
    }
  });

  await new Promise((resolve, reject) => {
    server.once("error", reject);
    server.listen(port, bind, () => {
      server.removeListener("error", reject);
      resolve();
    });
  });

  const addr = server.address();
  const actualPort = typeof addr === "object" && addr ? addr.port : port;
  const displayHost = bind === "0.0.0.0" || bind === "::" ? "127.0.0.1" : bind;
  const url = `http://${displayHost}:${actualPort}`;
  return {
    server,
    port: actualPort,
    bind,
    url,
    close: () =>
      new Promise((resolve) => {
        server.close(() => resolve());
      }),
  };
}
