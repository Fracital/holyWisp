/**
 * Persistent deploy/build job tracker with live MCP progress notifications, agy-agents callbacks,
 * and optional HTTP webhook callbacks.
 */
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { AGY_AGENTS_BIN, STATE_ROOT } from "./registry.mjs";
import { runCommand } from "./exec.mjs";

const JOBS_DIR = path.join(STATE_ROOT, "jobs");
const JOB_RETENTION_MS = 7 * 86400 * 1000;

function ensureJobsDir() {
  fs.mkdirSync(JOBS_DIR, { recursive: true });
}

function pruneOldJobFiles() {
  ensureJobsDir();
  const cutoff = Date.now() - JOB_RETENTION_MS;
  for (const name of fs.readdirSync(JOBS_DIR)) {
    const full = path.join(JOBS_DIR, name);
    try {
      const st = fs.statSync(full);
      if (st.isFile() && st.mtimeMs < cutoff) {
        fs.unlinkSync(full);
      }
    } catch {}
  }
}

function jobJsonPath(jobId) {
  return path.join(JOBS_DIR, `${jobId}.json`);
}

function jobLogPath(jobId) {
  return path.join(JOBS_DIR, `${jobId}.log`);
}

function saveJob(job) {
  ensureJobsDir();
  const tmp = `${jobJsonPath(job.jobId)}.tmp`;
  fs.writeFileSync(tmp, `${JSON.stringify(job, null, 2)}\n`);
  fs.renameSync(tmp, jobJsonPath(job.jobId));
}

function isValidHttpUrl(value) {
  if (!value) return false;
  try {
    const u = new URL(value);
    if (u.protocol !== "http:" && u.protocol !== "https:") return false;
    // Block SSRF to arbitrary internal/metadata endpoints unless explicitly opted in.
    if (process.env.HW_MCP_ALLOW_EXTERNAL_CALLBACKS === "1") return true;
    const host = u.hostname.toLowerCase();
    return host === "127.0.0.1" || host === "localhost" || host === "::1" || host === "[::1]";
  } catch {
    return false;
  }
}

export class JobManager {
  constructor(notifyFn) {
    this.notifyFn = typeof notifyFn === "function" ? notifyFn : () => {};
    this.jobs = new Map();
    pruneOldJobFiles();
  }

  createJob({ kind, target, mode, worktreePath, callbackAgent, callbackUrl, callbackOnStage, progressToken }) {
    const id = `${Date.now().toString(36)}-${crypto.randomBytes(3).toString("hex")}`;
    const job = {
      jobId: id,
      kind,
      target,
      mode: mode || "default",
      worktreePath: worktreePath || null,
      status: "running",
      stage: "init",
      progress: 0,
      total: 100,
      message: `Starting ${kind} for ${target}`,
      startedAt: new Date().toISOString(),
      updatedAt: new Date().toISOString(),
      finishedAt: null,
      durationMs: 0,
      stages: [],
      result: null,
      error: null,
      logPath: jobLogPath(id),
      callbackAgent: callbackAgent || null,
      callbackUrl: isValidHttpUrl(callbackUrl) ? callbackUrl : null,
      callbackOnStage: Boolean(callbackOnStage),
      progressToken: progressToken ?? null,
    };
    this.jobs.set(id, job);
    fs.writeFileSync(job.logPath, `[${job.startedAt}] Job ${id}: ${job.message}\n`);
    saveJob(job);
    return job;
  }

  appendLog(jobId, line, stream = "info") {
    const job = this.jobs.get(jobId);
    const p = job ? job.logPath : jobLogPath(jobId);
    try {
      fs.appendFileSync(p, `[${new Date().toISOString()}] [${stream}] ${line}\n`);
    } catch {}
  }

  async updateStage(jobId, stage, progress, total, message, extra = {}) {
    const job = this.jobs.get(jobId);
    if (!job) return;
    const now = new Date().toISOString();
    job.stage = stage;
    job.progress = progress;
    job.total = total;
    job.message = message;
    job.updatedAt = now;
    job.durationMs = Date.now() - Date.parse(job.startedAt);
    job.stages.push({ stage, progress, message, at: now, ...extra });
    this.appendLog(jobId, `[stage:${stage} ${progress}/${total}] ${message}`);
    saveJob(job);

    if (job.progressToken !== null && job.progressToken !== undefined) {
      this.notifyFn("notifications/progress", {
        progressToken: job.progressToken,
        progress,
        total,
        message: `[${job.target}:${stage}] ${message}`,
      });
    }
    this.notifyFn("notifications/message", {
      level: "info",
      logger: "holywisp-mcp",
      data: `[job ${jobId}] [${job.target}:${stage}] ${message}`,
    });

    if (job.callbackOnStage) {
      await this.dispatchCallbacks(job, false);
    }
  }

  async finishJob(jobId, ok, payload) {
    const job = this.jobs.get(jobId);
    if (!job) return null;
    const now = new Date().toISOString();
    job.status = ok ? "succeeded" : "failed";
    job.stage = ok ? "complete" : payload?.stage || job.stage;
    job.progress = ok ? job.total : job.progress;
    job.finishedAt = now;
    job.updatedAt = now;
    job.durationMs = Date.now() - Date.parse(job.startedAt);
    if (ok) {
      job.result = payload;
      job.message = payload?.message || `${job.target} ${job.kind} succeeded in ${job.durationMs}ms`;
    } else {
      job.error = payload;
      job.message = payload?.summary || payload?.message || `${job.target} ${job.kind} failed`;
    }
    this.appendLog(jobId, `[${job.status}] ${job.message}`, ok ? "info" : "error");
    saveJob(job);

    if (job.progressToken !== null && job.progressToken !== undefined) {
      this.notifyFn("notifications/progress", {
        progressToken: job.progressToken,
        progress: job.progress,
        total: job.total,
        message: job.message,
      });
    }
    this.notifyFn("notifications/message", {
      level: ok ? "info" : "error",
      logger: "holywisp-mcp",
      data: `[job ${jobId}] ${job.message}`,
    });

    await this.dispatchCallbacks(job, true);
    return job;
  }

  async dispatchCallbacks(job, isFinal) {
    const tasks = [];

    if (job.callbackAgent && fs.existsSync(AGY_AGENTS_BIN)) {
      const header = isFinal
        ? `holywisp-mcp job ${job.jobId} (${job.target}/${job.mode}) ${job.status.toUpperCase()} in ${job.durationMs}ms`
        : `holywisp-mcp job ${job.jobId} (${job.target}/${job.mode}) stage=${job.stage} (${job.progress}/${job.total})`;
      const detail = job.status === "failed" && job.error
        ? `\nError [${job.error.category || "error"}]: ${job.error.summary || job.message}`
        : `\nStatus: ${job.message}`;
      const text = `${header}${detail}`;
      tasks.push(
        runCommand(AGY_AGENTS_BIN, ["send", job.callbackAgent, text], { timeoutMs: 10_000 }).catch(() => null),
      );
    }

    if (job.callbackUrl) {
      const body = JSON.stringify({
        jobId: job.jobId,
        kind: job.kind,
        target: job.target,
        mode: job.mode,
        status: job.status,
        stage: job.stage,
        progress: job.progress,
        total: job.total,
        durationMs: job.durationMs,
        message: job.message,
        result: job.result,
        error: job.error,
        final: isFinal,
      });
      tasks.push(
        fetch(job.callbackUrl, {
          method: "POST",
          headers: { "content-type": "application/json" },
          redirect: "error",
          body,
          signal: AbortSignal.timeout(5000),
        }).catch(() => null),
      );
    }

    if (tasks.length > 0) {
      await Promise.allSettled(tasks);
    }
  }

  getJob(jobId, includeLogLines = 50) {
    let job = this.jobs.get(jobId) || null;
    if (!job && /^[a-zA-Z0-9_-]+$/.test(String(jobId || ""))) {
      const p = jobJsonPath(jobId);
      if (fs.existsSync(p)) {
        try {
          job = JSON.parse(fs.readFileSync(p, "utf8"));
        } catch {}
      }
    }
    if (!job) return null;
    let logTail = [];
    if (includeLogLines > 0 && job.logPath && fs.existsSync(job.logPath)) {
      const raw = fs.readFileSync(job.logPath, "utf8").split("\n").filter(Boolean);
      logTail = raw.slice(-includeLogLines);
    }
    return { ...job, logTail };
  }

  listJobs(limit = 20) {
    ensureJobsDir();
    const files = fs
      .readdirSync(JOBS_DIR)
      .filter((f) => f.endsWith(".json"))
      .map((f) => path.join(JOBS_DIR, f));
    const items = [];
    for (const f of files) {
      try {
        const j = JSON.parse(fs.readFileSync(f, "utf8"));
        items.push({
          jobId: j.jobId,
          kind: j.kind,
          target: j.target,
          mode: j.mode,
          status: j.status,
          stage: j.stage,
          durationMs: j.durationMs,
          startedAt: j.startedAt,
          finishedAt: j.finishedAt,
          message: j.message,
        });
      } catch {}
    }
    items.sort((a, b) => String(b.startedAt).localeCompare(String(a.startedAt)));
    return items.slice(0, limit);
  }
}
