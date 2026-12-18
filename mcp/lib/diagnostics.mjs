/**
 * Structured error and warning parser for C/C++, CMake, Rust/Cargo, TypeScript, Vite/Astro,
 * holyWisp configs, git worktrees, SSH/rsync, systemd, and HTTP health checks.
 */

const RE_GCC = /^([^\s:][^:]*):(\d+):(?:(\d+):)?\s*(fatal error|error|warning|note):\s*(.+)$/;
const RE_RUST_HEAD = /^(error|warning)(?:\[(E\d+)\])?:\s*(.+)$/;
const RE_RUST_LOC = /^\s*-->\s*([^:]+):(\d+):(\d+)\s*$/;
const RE_TSC_PAREN = /^([^\s(][^(]*)\((\d+),(\d+)\):\s*(error|warning)\s+(TS\d+):\s*(.+)$/;
const RE_TSC_COLON = /^([^\s:][^:]*):(\d+):(\d+)\s*-\s*(error|warning)\s+(TS\d+):\s*(.+)$/;
const RE_CMAKE_ERR = /^CMake Error(?:\s+at\s+([^:]+):(\d+)(?:\s+\(([^)]+)\))?)?:(.*)$/;
const RE_VITE_FILE = /^\s*file:\s*([^\s:]+):(\d+):(\d+)\s*$/;
const RE_ESBUILD_ERR = /^\s*(X|▲)\s*\[(ERROR|WARNING)\]\s*(.+)$/;
const RE_HOLYWISP_LOG = /^\d{4}-\d{2}-\d{2}T[^\s]+\s+\[(error|warn)\]\s+(.+)$/;
const RE_HOLYWISP_CFG_REFUSED = /^holywisp:\s*configuration refused:\s*([^:]+):(\d+):\s*(.+)$/;
const RE_NGINX_ERR = /(?:nginx_conf|holywisp(?:\s+-[Tt])?):\s*(.+?)(?:\s+in\s+([^\s:]+):(\d+))?$/;

export function tailLines(text, maxLines = 40) {
  if (!text) return [];
  const lines = String(text).replace(/\r\n/g, "\n").split("\n");
  while (lines.length && lines[lines.length - 1] === "") lines.pop();
  return lines.slice(-maxLines);
}

export function parseDiagnostics(rawOutput, context = {}) {
  const text = String(rawOutput || "");
  const lines = text.replace(/\r\n/g, "\n").split("\n");
  const diagnostics = [];
  const seen = new Set();

  const pushDiag = (d) => {
    const key = `${d.severity}:${d.file || ""}:${d.line || 0}:${d.code || ""}:${d.message}`;
    if (seen.has(key)) return;
    seen.add(key);
    diagnostics.push(d);
  };

  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    if (!line.trim()) continue;

    let m;
    if ((m = RE_TSC_PAREN.exec(line))) {
      pushDiag({
        tool: "tsc",
        severity: m[4],
        file: m[1].trim(),
        line: Number(m[2]),
        col: Number(m[3]),
        code: m[5],
        message: m[6].trim(),
      });
      continue;
    }

    if ((m = RE_TSC_COLON.exec(line))) {
      pushDiag({
        tool: "tsc",
        severity: m[4],
        file: m[1].trim(),
        line: Number(m[2]),
        col: Number(m[3]),
        code: m[5],
        message: m[6].trim(),
      });
      continue;
    }

    if ((m = RE_GCC.exec(line))) {
      const sev = m[4] === "fatal error" ? "error" : m[4];
      pushDiag({
        tool: "cc",
        severity: sev,
        file: m[1],
        line: Number(m[2]),
        col: m[3] ? Number(m[3]) : null,
        code: null,
        message: m[5].trim(),
      });
      continue;
    }

    if ((m = RE_RUST_HEAD.exec(line))) {
      let file = null;
      let lineNum = null;
      let col = null;
      for (let j = i + 1; j < Math.min(i + 5, lines.length); j++) {
        const lm = RE_RUST_LOC.exec(lines[j]);
        if (lm) {
          file = lm[1].trim();
          lineNum = Number(lm[2]);
          col = Number(lm[3]);
          break;
        }
      }
      pushDiag({
        tool: "cargo",
        severity: m[1],
        file,
        line: lineNum,
        col,
        code: m[2] || null,
        message: m[3].trim(),
      });
      continue;
    }

    if ((m = RE_CMAKE_ERR.exec(line))) {
      const msgTail = (m[4] || "").trim();
      const nextLine = lines[i + 1] ? lines[i + 1].trim() : "";
      pushDiag({
        tool: "cmake",
        severity: "error",
        file: m[1] || null,
        line: m[2] ? Number(m[2]) : null,
        col: null,
        code: m[3] || null,
        message: [msgTail, nextLine].filter(Boolean).join(" "),
      });
      continue;
    }

    if ((m = RE_ESBUILD_ERR.exec(line))) {
      const sev = m[2] === "WARNING" ? "warning" : "error";
      let file = null;
      let lineNum = null;
      let col = null;
      for (let j = i + 1; j < Math.min(i + 6, lines.length); j++) {
        const loc = /^\s*([^\s:][^:]*):(\d+):(\d+):/.exec(lines[j]);
        if (loc) {
          file = loc[1];
          lineNum = Number(loc[2]);
          col = Number(loc[3]);
          break;
        }
      }
      pushDiag({
        tool: "esbuild/vite",
        severity: sev,
        file,
        line: lineNum,
        col,
        code: null,
        message: m[3].trim(),
      });
      continue;
    }

    if ((m = RE_VITE_FILE.exec(line))) {
      const prev = i > 0 ? lines[i - 1].trim() : "Build error";
      pushDiag({
        tool: "vite/rollup",
        severity: "error",
        file: m[1],
        line: Number(m[2]),
        col: Number(m[3]),
        code: null,
        message: prev,
      });
      continue;
    }

    if ((m = RE_HOLYWISP_LOG.exec(line))) {
      const sev = m[1] === "warn" ? "warning" : "error";
      pushDiag({
        tool: "holywisp",
        severity: sev,
        file: null,
        line: null,
        col: null,
        code: null,
        message: m[2].trim(),
      });
      continue;
    }

    if ((m = RE_HOLYWISP_CFG_REFUSED.exec(line))) {
      pushDiag({
        tool: "holywisp-config",
        severity: "error",
        file: m[1].trim(),
        line: Number(m[2]),
        col: null,
        code: null,
        message: m[3].trim(),
      });
      continue;
    }

    if ((m = RE_NGINX_ERR.exec(line))) {
      pushDiag({
        tool: "holywisp-config",
        severity: "error",
        file: m[2] || null,
        line: m[3] ? Number(m[3]) : null,
        col: null,
        code: null,
        message: m[1].trim(),
      });
      continue;
    }

    if (
      /^(?:ssh:|rsync:|FATAL:|Permission denied|Host key verification failed|Connection refused|Connection timed out|systemctl:|Job for .+ failed)/i.test(
        line.trim(),
      )
    ) {
      pushDiag({
        tool: "deploy/ssh",
        severity: "error",
        file: null,
        line: null,
        col: null,
        code: null,
        message: line.trim(),
      });
    }
  }

  let category = context.category || "unknown";
  if (category === "unknown") {
    if (diagnostics.some((d) => d.tool === "tsc")) category = "typecheck";
    else if (diagnostics.some((d) => d.tool === "cc" || d.tool === "cargo" || d.tool === "cmake")) category = "compile";
    else if (diagnostics.some((d) => d.tool === "esbuild/vite" || d.tool === "vite/rollup")) category = "bundler";
    else if (diagnostics.some((d) => d.tool === "holywisp-config")) category = "config";
    else if (diagnostics.some((d) => d.tool === "deploy/ssh")) category = "deploy";
  }

  const errors = diagnostics.filter((d) => d.severity === "error");
  const warnings = diagnostics.filter((d) => d.severity === "warning");

  let summary = "";
  if (errors.length > 0) {
    const first = errors[0];
    const loc = first.file ? `${first.file}${first.line ? `:${first.line}` : ""}: ` : "";
    summary = `${category} error (${errors.length} error(s), ${warnings.length} warning(s)): ${loc}${first.message}`;
  } else if (warnings.length > 0) {
    summary = `${warnings.length} warning(s), 0 parsed errors`;
  } else {
    const tail = tailLines(text, 3).join(" | ");
    summary = tail || "Command failed with no structured diagnostic lines.";
  }

  return {
    category,
    summary,
    errorCount: errors.length,
    warningCount: warnings.length,
    diagnostics: diagnostics.slice(0, 80),
  };
}

export function formatFailureReport({ stage, command, exitCode, signal, durationMs, stdout, stderr, category }) {
  const combined = [stderr || "", stdout || ""].filter(Boolean).join("\n");
  const parsed = parseDiagnostics(combined, { category });
  return {
    ok: false,
    stage: stage || "command",
    command: Array.isArray(command) ? command.join(" ") : command || "",
    exitCode: exitCode ?? null,
    signal: signal ?? null,
    durationMs: durationMs ?? 0,
    ...parsed,
    stderrTail: tailLines(stderr, 40),
    stdoutTail: tailLines(stdout, 30),
  };
}
