/**
 * SSH-secured server-side audit log (/var/log/holywisp/audit.jsonl on edge).
 *
 * The client sends action/target/result plus local desktop, hostname, and username;
 * the edge SSH session itself extracts the real request IP from $SSH_CONNECTION / $SSH_CLIENT
 * and prunes audit entries older than 7 days atomically on every append.
 */
import os from "node:os";
import { runCommand } from "./exec.mjs";
import { EDGE_HOST } from "./registry.mjs";
import { createTheme, getTermWidth, renderResponsiveTable, shouldUseColor } from "./tui.mjs";

const SSH_OPTS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5"];
const AUDIT_FILE = "/var/log/holywisp/audit.jsonl";
const RETENTION_DAYS = 7;

export function getClientIdentity() {
  let username = "unknown";
  try {
    username = os.userInfo().username || "unknown";
  } catch {}
  const sudoUser = process.env.SUDO_USER || null;
  const hostname = os.hostname();
  const desktop =
    process.platform === "win32"
      ? process.env.WT_SESSION
        ? "Windows Terminal"
        : "Windows Desktop"
      : process.platform === "darwin"
        ? process.env.TERM_PROGRAM || "macOS"
        : process.env.XDG_CURRENT_DESKTOP ||
          process.env.DESKTOP_SESSION ||
          process.env.TERM_PROGRAM ||
          (process.env.WAYLAND_DISPLAY
            ? "Wayland"
            : process.env.DISPLAY
              ? "X11"
              : "headless");
  const osInfo = `${os.type()} ${os.release()} (${os.arch()})`;
  return {
    user: sudoUser && sudoUser !== username ? `${sudoUser}(${username})` : username,
    hostname,
    desktop,
    os: osInfo,
  };
}

export async function recordEdgeAudit({
  host = EDGE_HOST,
  action,
  target = null,
  ok = true,
  summary = "",
  details = null,
}) {
  const identity = getClientIdentity();
  const payload = JSON.stringify({
    action: String(action || "unknown"),
    target: target ? String(target) : null,
    ok: Boolean(ok),
    summary: String(summary || "").slice(0, 500),
    details: details || null,
    client: identity,
  });

  const shQuote = (s) => `'${String(s).replace(/'/g, `'\\''`)}'`;
  const remotePy = `import grp, json, os, sys, tempfile, time
audit_file = ${JSON.stringify(AUDIT_FILE)}
log_dir = os.path.dirname(audit_file)
os.makedirs(log_dir, mode=0o750, exist_ok=True)
data = json.loads(sys.stdin.read() or "{}")
ssh_conn = (os.environ.get("SSH_CONNECTION") or os.environ.get("SSH_CLIENT") or "").split()
req_ip = ssh_conn[0] if ssh_conn else "local"
now = time.time()
cutoff = now - (${RETENTION_DAYS} * 86400)
entry = {
    "ts": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(now)),
    "epoch": int(now),
    "requestIp": req_ip,
    "user": (data.get("client") or {}).get("user"),
    "hostname": (data.get("client") or {}).get("hostname"),
    "desktop": (data.get("client") or {}).get("desktop"),
    "os": (data.get("client") or {}).get("os"),
    "sshUser": os.environ.get("USER") or "root",
    "action": data.get("action"),
    "target": data.get("target"),
    "ok": bool(data.get("ok")),
    "summary": data.get("summary") or "",
}
if data.get("details") is not None:
    entry["details"] = data["details"]
kept = []
if os.path.exists(audit_file):
    with open(audit_file, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
                if float(rec.get("epoch", now)) >= cutoff:
                    kept.append(json.dumps(rec, separators=(",", ":")))
            except Exception:
                continue
kept.append(json.dumps(entry, separators=(",", ":")))
fd, tmp = tempfile.mkstemp(dir=log_dir, prefix=".audit.")
try:
    with os.fdopen(fd, "w", encoding="utf-8") as out:
        out.write("\\n".join(kept) + "\\n")
    os.chmod(tmp, 0o640)
    try:
        gid = grp.getgrnam("abulxt-wisp").gr_gid
        os.chown(tmp, 0, gid)
    except Exception:
        pass
    os.replace(tmp, audit_file)
except Exception:
    try:
        os.unlink(tmp)
    except Exception:
        pass
    raise
print(json.dumps(entry))`;

  const res = await runCommand("ssh", [...SSH_OPTS, host, `python3 -c ${shQuote(remotePy)}`], {
    timeoutMs: 8000,
    input: payload,
  });
  if (!res.ok) {
    return { ok: false, error: res.stderr || res.stdout || "audit append failed" };
  }
  try {
    return { ok: true, entry: JSON.parse(res.stdout.trim()) };
  } catch {
    return { ok: true };
  }
}

export async function readEdgeAudit({
  host = EDGE_HOST,
  lines = 50,
  action = null,
  user = null,
  sinceDays = RETENTION_DAYS,
} = {}) {
  const maxLines = Math.max(1, Math.min(1000, Number(lines) || 50));
  const days = Math.max(1, Math.min(365, Number(sinceDays) || RETENTION_DAYS));

  const remotePy = `python3 - <<'PY'
import json, os, time
audit_file = ${JSON.stringify(AUDIT_FILE)}
max_lines = ${maxLines}
cutoff = time.time() - (${days} * 86400)
act_filter = json.loads(${JSON.stringify(JSON.stringify(action ? String(action).toLowerCase() : null))})
usr_filter = json.loads(${JSON.stringify(JSON.stringify(user ? String(user).toLowerCase() : null))})
entries = []
if os.path.exists(audit_file):
    with open(audit_file, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except Exception:
                continue
            if float(rec.get("epoch", 0)) < cutoff:
                continue
            if act_filter and act_filter not in str(rec.get("action") or "").lower():
                continue
            if usr_filter and usr_filter not in str(rec.get("user") or "").lower():
                continue
            entries.append(rec)
print(json.dumps({"total": len(entries), "entries": entries[-max_lines:]}))
PY`;

  const res = await runCommand("ssh", [...SSH_OPTS, host, remotePy], { timeoutMs: 8000 });
  if (!res.ok) {
    return { ok: false, host, error: res.stderr || res.stdout || "Failed to read edge audit log" };
  }
  const parsed = JSON.parse(res.stdout.trim() || '{"total":0,"entries":[]}');
  return {
    ok: true,
    host,
    auditFile: AUDIT_FILE,
    retentionDays: RETENTION_DAYS,
    totalMatched: parsed.total,
    entries: parsed.entries,
    table: renderAuditTable(parsed.entries),
  };
}

function padCell(s, w) {
  const str = String(s ?? "-");
  return str.length >= w ? str.slice(0, w) : str + " ".repeat(w - str.length);
}

export function renderAuditTable(entries = [], opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  if (!entries.length) return theme.gray("(no audit entries matching filter)");
  const columns = [
    { key: "ts", title: "timestamp", priority: 1, format: (v, _r, t) => t.gray(v) },
    { key: "action", title: "action", priority: 1, format: (v, _r, t) => t.cyan(v) },
    { key: "target", title: "target", priority: 1, maxWidth: 28 },
    {
      key: "status",
      title: "ok",
      priority: 1,
      format: (v, _r, t) => (v === "ok" ? t.green(v) : t.red(v)),
    },
    { key: "requestIp", title: "request_ip", priority: 2 },
    { key: "actor", title: "user@host", priority: 2 },
    { key: "desktop", title: "desktop", priority: 3 },
    { key: "summary", title: "summary", priority: 3, maxWidth: 48 },
  ];
  const rows = entries.map((e) => ({
    ts: String(e.ts || "-").replace("T", " ").replace("Z", ""),
    action: e.action || "-",
    target: e.target || "-",
    status: e.ok ? "ok" : "ERR",
    requestIp: e.requestIp || "-",
    actor: `${e.user || "?"}@${e.hostname || "?"}`,
    desktop: e.desktop || "-",
    summary: String(e.summary || "-").slice(0, 64),
  }));
  return renderResponsiveTable({ columns, rows, width, theme });
}
