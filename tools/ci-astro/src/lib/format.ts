// Shared formatting, API normalization, and log-step parsing helpers for holyWisp CI.

export interface CiTargetResult {
  name: string;
  status: string;
  exitCode: number | null;
  durationMs: number | null;
  log: string;
}

export interface CiStep {
  name: string;
  status: string;
  exitCode: number | null;
  durationMs: number | null;
  startedAtMs: number | null;
  finishedAtMs: number | null;
  targets: CiTargetResult[];
  log?: string;
}

export interface CiRun {
  id: string;
  repo: string;
  slug: string;
  sha: string;
  branch: string;
  runner: string;
  status: string;
  conclusion: string;
  /** Resolved display state: conclusion when completed, otherwise status/state. */
  effectiveState: string;
  startedAt: number | null;
  finishedAt: number | null;
  heartbeatAt: number | null;
  durationMs: number | null;
  worktreeSetupMs: number | null;
  depInstallMs: number | null;
  bwrapSetupMs: number | null;
  url: string;
  event: string;
  sandboxed: boolean | null;
  error: string;
  stepsSummary: string;
  steps: CiStep[];
  targets: CiTargetResult[];
  hasTargets: boolean;
}

export interface ParsedStepGroup {
  id: string;
  name: string;
  subtitle: string;
  status: string;
  exitCode: number | null;
  durationMs: number | null;
  startedAtMs: number | null;
  finishedAtMs: number | null;
  startLine: number;
  lines: { num: number; text: string }[];
  targets: CiTargetResult[];
}

export type CanonicalState =
  | 'success'
  | 'failure'
  | 'running'
  | 'queued'
  | 'cancelled'
  | 'skipped'
  | 'info'
  | 'unknown';

export function canonicalState(state: string): CanonicalState {
  const s = (state || '').toLowerCase();
  if (s === 'success' || s === 'passed' || s === 'ok') return 'success';
  if (s === 'failure' || s === 'failed' || s === 'error' || s === 'timed_out') return 'failure';
  if (s === 'running' || s === 'in_progress') return 'running';
  if (s === 'queued' || s === 'pending') return 'queued';
  if (s === 'cancelled' || s === 'superseded') return 'cancelled';
  if (s === 'skipped' || s === 'neutral') return 'skipped';
  if (s === 'info') return 'info';
  return 'unknown';
}

function asString(v: unknown, fallback = ''): string {
  return typeof v === 'string' ? v : fallback;
}

function asNumberOrNull(v: unknown): number | null {
  if (typeof v === 'number' && Number.isFinite(v)) return v;
  if (typeof v === 'string' && v.trim() !== '') {
    const n = Number(v);
    if (Number.isFinite(n)) return n;
  }
  return null;
}

/**
 * Parse a timestamp that may be unix seconds, unix milliseconds, or an ISO-8601 string.
 * Returns unix milliseconds or null if missing/zero.
 */
export function parseTimestampMs(v: unknown): number | null {
  if (v === null || v === undefined || v === '' || v === 0) return null;
  if (typeof v === 'number' && Number.isFinite(v)) {
    if (v <= 0) return null;
    return v < 1e12 ? v * 1000 : v;
  }
  if (typeof v === 'string') {
    const trimmed = v.trim();
    if (!trimmed || trimmed === '0') return null;
    if (/^\d+$/.test(trimmed)) {
      const n = Number(trimmed);
      if (n <= 0) return null;
      return n < 1e12 ? n * 1000 : n;
    }
    const parsed = Date.parse(trimmed);
    return Number.isNaN(parsed) ? null : parsed;
  }
  return null;
}

function resolveMeasuredDuration(
  rawDurationMs: number | null,
  status: string,
  startedAtMs: number | null,
  finishedAtMs: number | null,
): number | null {
  const canon = canonicalState(status);
  // Active, queued, skipped, cancelled, and unknown states with 0ms were not measured.
  if (canon === 'running' || canon === 'queued' || canon === 'skipped' || canon === 'cancelled' || canon === 'unknown' || canon === 'info') {
    if (rawDurationMs !== null && rawDurationMs > 0 && finishedAtMs !== null) {
      return rawDurationMs;
    }
    if (finishedAtMs !== null && startedAtMs !== null && finishedAtMs > startedAtMs) {
      return finishedAtMs - startedAtMs;
    }
    return null;
  }
  if (rawDurationMs !== null && rawDurationMs > 0) {
    return rawDurationMs;
  }
  if (finishedAtMs !== null && startedAtMs !== null && finishedAtMs >= startedAtMs) {
    return finishedAtMs - startedAtMs;
  }
  return null;
}

export function normalizeTarget(raw: unknown): CiTargetResult | null {
  if (!raw || typeof raw !== 'object') return null;
  const o = raw as Record<string, unknown>;
  const name = asString(o.name).trim();
  if (!name) return null;
  const exitCode = asNumberOrNull(o.exitCode ?? o.rc);
  const rawStatus = asString(o.status || o.state).toLowerCase();
  const status = rawStatus || (exitCode === 0 ? 'success' : exitCode !== null ? 'failure' : 'unknown');
  const rawDur = asNumberOrNull(o.durationMs);
  return {
    name,
    status,
    exitCode,
    durationMs: resolveMeasuredDuration(rawDur, status, null, null),
    log: asString(o.log),
  };
}

export function normalizeStep(raw: unknown): CiStep | null {
  if (!raw || typeof raw !== 'object') return null;
  const o = raw as Record<string, unknown>;
  const name = asString(o.name).trim();
  if (!name) return null;
  const exitCode = asNumberOrNull(o.exitCode ?? o.rc);
  const rawStatus = asString(o.status || o.state).toLowerCase();
  const status = rawStatus || (exitCode === 0 ? 'success' : exitCode !== null ? 'failure' : 'unknown');
  const startedAtMs = parseTimestampMs(o.startedAtMs ?? o.startedAt);
  const finishedAtMs = parseTimestampMs(o.finishedAtMs ?? o.finishedAt);
  const rawDur = asNumberOrNull(o.durationMs);
  const durationMs = resolveMeasuredDuration(rawDur, status, startedAtMs, finishedAtMs);
  const targetsRaw = Array.isArray(o.targets) ? o.targets : [];
  const targets: CiTargetResult[] = [];
  for (const t of targetsRaw) {
    const nt = normalizeTarget(t);
    if (nt) targets.push(nt);
  }
  return {
    name,
    status,
    exitCode,
    durationMs,
    startedAtMs,
    finishedAtMs,
    targets,
    log: typeof o.log === 'string' ? o.log : undefined,
  };
}

export function resolveEffectiveState(status: string, conclusion: string, legacyState: string): string {
  const st = (status || '').toLowerCase();
  const conc = (conclusion || '').toLowerCase();
  const leg = (legacyState || '').toLowerCase();
  if (st === 'completed' && conc) return conc;
  if (conc && (!st || st === 'completed')) return conc;
  return st || conc || leg || 'unknown';
}

export function isRunActive(state: string): boolean {
  const s = (state || '').toLowerCase();
  return s === 'running' || s === 'in_progress' || s === 'queued' || s === 'pending';
}

export function normalizeRun(raw: unknown): CiRun {
  const o = (raw && typeof raw === 'object' ? raw : {}) as Record<string, unknown>;
  const status = asString(o.status || o.state);
  const conclusion = asString(o.conclusion);
  const legacyState = asString(o.state);
  const effectiveState = resolveEffectiveState(status, conclusion, legacyState);

  const startedAt = parseTimestampMs(o.startedAt ?? o.createdAt);
  const finishedAt = parseTimestampMs(o.finishedAt);
  const heartbeatAt = parseTimestampMs(o.heartbeatAt);
  const rawDur = asNumberOrNull(o.durationMs);
  const durationMs = resolveMeasuredDuration(rawDur, effectiveState, startedAt, finishedAt);

  const steps: CiStep[] = [];
  let stepsSummary = '';

  if (Array.isArray(o.steps)) {
    for (const s of o.steps) {
      const ns = normalizeStep(s);
      if (ns) steps.push(ns);
    }
    stepsSummary = steps.map((s) => s.name).join(',');
  } else if (typeof o.steps === 'string') {
    stepsSummary = o.steps;
  }

  if (steps.length === 0 && Array.isArray(o.stepResults)) {
    for (const s of o.stepResults) {
      const ns = normalizeStep(s);
      if (ns) steps.push(ns);
    }
    if (!stepsSummary && steps.length > 0) {
      stepsSummary = steps.map((s) => s.name).join(',');
    }
  }

  const targets: CiTargetResult[] = [];
  if (Array.isArray(o.targets)) {
    for (const t of o.targets) {
      const nt = normalizeTarget(t);
      if (nt) targets.push(nt);
    }
  }

  const id = asString(o.id);
  const repo = asString(o.repo);
  const slug = asString(o.slug);

  return {
    id,
    repo: repo || slug || 'unknown',
    slug,
    sha: asString(o.sha),
    branch: asString(o.branch),
    runner: asString(o.runner).trim(),
    status: status || effectiveState,
    conclusion,
    effectiveState,
    startedAt,
    finishedAt,
    heartbeatAt,
    durationMs,
    worktreeSetupMs: asNumberOrNull(o.worktreeSetupMs),
    depInstallMs: asNumberOrNull(o.depInstallMs),
    bwrapSetupMs: asNumberOrNull(o.bwrapSetupMs),
    url: asString(o.url || o.targetUrl) || (id ? `/runs/${encodeURIComponent(id)}` : '/'),
    event: asString(o.event),
    sandboxed: typeof o.sandboxed === 'boolean' ? o.sandboxed : null,
    error: asString(o.error),
    stepsSummary,
    steps,
    targets,
    hasTargets: typeof o.hasTargets === 'boolean' ? o.hasTargets : targets.length > 0,
  };
}

export function extractRunList(payload: unknown): CiRun[] {
  const arr = Array.isArray(payload)
    ? payload
    : payload && typeof payload === 'object' && Array.isArray((payload as Record<string, unknown>).runs)
      ? ((payload as Record<string, unknown>).runs as unknown[])
      : [];
  return arr.map(normalizeRun);
}

export interface CiStats {
  totalRuns: number;
  passed: number;
  failed: number;
  active: number;
  queued: number;
  medianDurationMs: number | null;
  busiestRepo: string;
  busiestRepoCount: number;
  byRepo: Record<string, number>;
  byTarget: Record<string, number>;
}

export function computeMedianDurationMs(runs: CiRun[]): number | null {
  const durs = runs
    .map((r) => r.durationMs)
    .filter((d): d is number => typeof d === 'number' && Number.isFinite(d) && d > 0)
    .sort((a, b) => a - b);
  if (durs.length === 0) return null;
  const mid = Math.floor(durs.length / 2);
  return durs.length % 2 === 1 ? durs[mid] : Math.round((durs[mid - 1] + durs[mid]) / 2);
}

export function computeClientStats(runs: CiRun[]): CiStats {
  let passed = 0;
  let failed = 0;
  let active = 0;
  let queued = 0;
  const repoCounts = new Map<string, number>();

  for (const r of runs) {
    const st = canonicalState(r.effectiveState);
    if (st === 'success') passed++;
    else if (st === 'failure') failed++;
    else if (st === 'running') active++;
    else if (st === 'queued') queued++;
    if (r.repo) repoCounts.set(r.repo, (repoCounts.get(r.repo) || 0) + 1);
  }

  let busiestRepo = '';
  let busiestRepoCount = 0;
  for (const [repo, cnt] of repoCounts.entries()) {
    if (cnt > busiestRepoCount) {
      busiestRepo = repo;
      busiestRepoCount = cnt;
    }
  }

  return {
    totalRuns: runs.length,
    passed,
    failed,
    active,
    queued,
    medianDurationMs: computeMedianDurationMs(runs),
    busiestRepo,
    busiestRepoCount,
    byRepo: Object.fromEntries(repoCounts.entries()),
    byTarget: {},
  };
}

function asCountMap(v: unknown): Record<string, number> {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return {};
  const out: Record<string, number> = {};
  for (const [k, val] of Object.entries(v as Record<string, unknown>)) {
    const n = asNumberOrNull(val);
    if (n !== null) out[k] = n;
  }
  return out;
}

export function normalizeStats(payload: unknown, fallbackRuns: CiRun[] = []): CiStats {
  if (!payload || typeof payload !== 'object') {
    return computeClientStats(fallbackRuns);
  }
  const o = payload as Record<string, unknown>;
  const src = (o.stats && typeof o.stats === 'object' ? o.stats : o) as Record<string, unknown>;
  const totalRuns = asNumberOrNull(src.totalRuns ?? src.total ?? src.runs);
  if (totalRuns === null) {
    return computeClientStats(fallbackRuns);
  }
  const passed = asNumberOrNull(src.passed ?? src.success) ?? 0;
  const failed = asNumberOrNull(src.failed ?? src.failure) ?? 0;
  const active = asNumberOrNull(src.active ?? src.running) ?? 0;
  const queued = asNumberOrNull(src.queued ?? src.pending) ?? 0;
  const rawMedian = asNumberOrNull(src.medianDurationMs ?? src.medianMs);
  const medianDurationMs = rawMedian !== null && rawMedian > 0 ? rawMedian : null;
  const byRepo = asCountMap(src.byRepo);
  const byTarget = asCountMap(src.byTarget);

  let busiestRepo = '';
  let busiestRepoCount = 0;
  if (typeof src.busiestRepo === 'string') {
    busiestRepo = src.busiestRepo;
    busiestRepoCount = asNumberOrNull(src.busiestRepoCount) ?? 0;
  } else if (src.busiestRepo && typeof src.busiestRepo === 'object') {
    const br = src.busiestRepo as Record<string, unknown>;
    busiestRepo = asString(br.repo || br.fullName || br.name);
    busiestRepoCount = asNumberOrNull(br.count ?? br.runs) ?? 0;
  }
  if (!busiestRepo) {
    for (const [k, cnt] of Object.entries(byRepo)) {
      if (cnt > busiestRepoCount) {
        busiestRepo = k;
        busiestRepoCount = cnt;
      }
    }
  }
  if (!busiestRepo && fallbackRuns.length > 0) {
    const fb = computeClientStats(fallbackRuns);
    busiestRepo = fb.busiestRepo;
    busiestRepoCount = fb.busiestRepoCount;
  }
  return {
    totalRuns,
    passed,
    failed,
    active,
    queued,
    medianDurationMs,
    busiestRepo,
    busiestRepoCount,
    byRepo,
    byTarget,
  };
}

/**
 * Format a measured duration in milliseconds. Returns '' when unmeasured (null/undefined/NaN/negative).
 */
export function formatDuration(ms?: number | null): string {
  if (ms === undefined || ms === null || Number.isNaN(ms) || ms < 0) return '';
  if (ms < 1000) return `${Math.round(ms)}ms`;
  const roundedTenths = Math.round(ms / 100) / 10;
  if (roundedTenths < 60) {
    return `${roundedTenths.toFixed(1)}s`;
  }
  const totalSec = Math.round(ms / 1000);
  const mins = Math.floor(totalSec / 60);
  const secs = totalSec % 60;
  if (mins < 60) return `${mins}m ${secs}s`;
  const hrs = Math.floor(mins / 60);
  return `${hrs}h ${mins % 60}m`;
}

export function formatRelativeTime(ms?: number | null): string {
  if (!ms || !Number.isFinite(ms)) return '';
  const diffSec = Math.floor((Date.now() - ms) / 1000);
  if (diffSec < 0) {
    const abs = Math.abs(diffSec);
    if (abs < 60) return 'just now';
    return new Date(ms).toLocaleString();
  }
  if (diffSec < 10) return 'just now';
  if (diffSec < 60) return `${diffSec}s ago`;
  const diffMin = Math.floor(diffSec / 60);
  if (diffMin < 60) return `${diffMin}m ago`;
  const diffHr = Math.floor(diffMin / 60);
  if (diffHr < 24) return `${diffHr}h ago`;
  const diffDay = Math.floor(diffHr / 24);
  if (diffDay < 30) return `${diffDay}d ago`;
  return new Date(ms).toLocaleDateString();
}

export function formatAbsoluteTime(ms?: number | null): string {
  if (!ms || !Number.isFinite(ms)) return '';
  try {
    return new Date(ms).toISOString().replace('T', ' ').replace(/\.\d+Z$/, ' UTC');
  } catch {
    return '';
  }
}

export function shortSha(sha?: string): string {
  if (!sha) return '';
  return sha.length > 7 ? sha.slice(0, 7) : sha;
}

export function splitLogLines(raw: string, startLine = 1): { num: number; text: string }[] {
  if (!raw) return [];
  const parts = raw.replace(/\r\n/g, '\n').split('\n');
  if (parts.length > 0 && parts[parts.length - 1] === '') {
    parts.pop();
  }
  return parts.map((text, idx) => ({ num: startLine + idx, text }));
}

export function parseLogIntoSteps(run: CiRun, rawLogs: string): ParsedStepGroup[] {
  const rawLines = rawLogs ? rawLogs.replace(/\r\n/g, '\n').split('\n') : [];
  if (rawLines.length > 0 && rawLines[rawLines.length - 1] === '') {
    rawLines.pop();
  }

  const groups: ParsedStepGroup[] = [];
  const byName = new Map<string, ParsedStepGroup>();
  let current: ParsedStepGroup | null = null;

  // Engine emits both sequential `[step:build] sandbox=bwrap ...` and parallel output sections
  // `[step:test:output exit=0 ms=15892]`. Merge `:output` sections into their parent step.
  const stepOutputRe = /^\[step:([^:\]]+):output(?:\s+([^\]]*))?\]\s*(.*)$/;
  const stepHeaderRe = /^\[step:([^\]]+)\]\s*(.*)$/;
  const doneLineRe = /^\[holywisp-ci\]\s+finished\s+state=(\S+)\s+durationMs=(\d+)/;

  for (let i = 0; i < rawLines.length; i++) {
    const lineNum = i + 1;
    const text = rawLines[i];

    const outMatch = stepOutputRe.exec(text);
    if (outMatch) {
      const name = outMatch[1].trim();
      const meta = outMatch[2] || '';
      const exitMatch = /\bexit=(-?\d+)/.exec(meta);
      const msMatch = /\bms=(\d+)/.exec(meta);
      const parsedExit = exitMatch ? parseInt(exitMatch[1], 10) : null;
      const parsedMs = msMatch ? parseInt(msMatch[1], 10) : null;

      let target = byName.get(name) || null;
      if (!target) {
        target = {
          id: `step-${groups.length + 1}`,
          name,
          subtitle: '',
          status: parsedExit === 0 ? 'success' : parsedExit !== null ? 'failure' : 'unknown',
          exitCode: parsedExit,
          durationMs: parsedMs !== null && parsedMs > 0 ? parsedMs : null,
          startedAtMs: null,
          finishedAtMs: null,
          startLine: lineNum,
          lines: [],
          targets: [],
        };
        groups.push(target);
        byName.set(name, target);
      } else {
        if (parsedExit !== null && target.exitCode === null) {
          target.exitCode = parsedExit;
          target.status = parsedExit === 0 ? 'success' : 'failure';
        }
        if (parsedMs !== null && parsedMs > 0 && target.durationMs === null) {
          target.durationMs = parsedMs;
        }
      }
      target.lines.push({ num: lineNum, text });
      current = target;
      continue;
    }

    const m = stepHeaderRe.exec(text);
    if (m) {
      const name = m[1].trim();
      const subtitle = m[2].trim();
      let target = byName.get(name) || null;
      if (!target) {
        target = {
          id: `step-${groups.length + 1}`,
          name,
          subtitle,
          status: isRunActive(run.effectiveState) ? 'running' : 'unknown',
          exitCode: null,
          durationMs: null,
          startedAtMs: null,
          finishedAtMs: null,
          startLine: lineNum,
          lines: [{ num: lineNum, text }],
          targets: [],
        };
        groups.push(target);
        byName.set(name, target);
      } else {
        if (subtitle && !target.subtitle) target.subtitle = subtitle;
        target.lines.push({ num: lineNum, text });
      }
      current = target;
      continue;
    }

    if (doneLineRe.test(text) && current) {
      current.lines.push({ num: lineNum, text });
      continue;
    }

    if (!current) {
      current = {
        id: `step-${groups.length + 1}`,
        name: 'Setup',
        subtitle: '',
        status: 'info',
        exitCode: null,
        durationMs: null,
        startedAtMs: null,
        finishedAtMs: null,
        startLine: lineNum,
        lines: [],
        targets: [],
      };
      groups.push(current);
      byName.set('Setup', current);
    }
    current.lines.push({ num: lineNum, text });
  }

  // Merge structured steps from run.steps (or normalized run.stepResults)
  if (run.steps.length > 0) {
    const ordered: ParsedStepGroup[] = [];
    const usedLogIndices = new Set<number>();

    // Keep Setup preamble first if it has meaningful lines
    const setupIdx = groups.findIndex((g) => g.name === 'Setup' && g.lines.some((l) => l.text.trim() !== ''));
    if (setupIdx !== -1) {
      usedLogIndices.add(setupIdx);
      ordered.push(groups[setupIdx]);
    }

    for (let idx = 0; idx < run.steps.length; idx++) {
      const sr = run.steps[idx];
      const matchIdx = groups.findIndex((g, gi) => !usedLogIndices.has(gi) && g.name === sr.name);
      if (matchIdx !== -1) {
        usedLogIndices.add(matchIdx);
        const match = groups[matchIdx];
        match.status = sr.status || match.status;
        match.exitCode = sr.exitCode !== null ? sr.exitCode : match.exitCode;
        match.durationMs = sr.durationMs !== null ? sr.durationMs : match.durationMs;
        match.startedAtMs = sr.startedAtMs ?? match.startedAtMs;
        match.finishedAtMs = sr.finishedAtMs ?? match.finishedAtMs;
        match.targets = sr.targets.length > 0 ? sr.targets : match.targets;
        if (match.lines.length === 0 && sr.log) {
          match.lines = splitLogLines(sr.log);
        }
        ordered.push(match);
      } else {
        ordered.push({
          id: `step-${idx + 1}`,
          name: sr.name,
          subtitle: '',
          status: sr.status,
          exitCode: sr.exitCode,
          durationMs: sr.durationMs,
          startedAtMs: sr.startedAtMs,
          finishedAtMs: sr.finishedAtMs,
          startLine: 0,
          lines: sr.log ? splitLogLines(sr.log) : [],
          targets: sr.targets,
        });
      }
    }

    // Preserve any unmatched log sections
    groups.forEach((g, gi) => {
      if (!usedLogIndices.has(gi)) {
        ordered.push(g);
      }
    });

    ordered.forEach((g, idx) => {
      g.id = `step-${idx + 1}`;
    });
    return ordered;
  }

  if (groups.length > 0) {
    // Infer step statuses from run.effectiveState and run.error for older runs without structured steps
    const errStepMatch = run.error ? /step '([^']+)' exited (-?\d+)/.exec(run.error) : null;
    const failedStepName = errStepMatch ? errStepMatch[1] : null;
    const failedExitCode = errStepMatch ? parseInt(errStepMatch[2], 10) : null;
    const runCanon = canonicalState(run.effectiveState);

    for (let i = 0; i < groups.length; i++) {
      const g = groups[i];
      if (g.name === 'Setup' && g.status === 'info') continue;
      const isLast = i === groups.length - 1;
      const isSkipped = g.lines.some((l) => l.text.startsWith('[skip]'));
      if (failedStepName && g.name === failedStepName) {
        g.status = 'failure';
        g.exitCode = failedExitCode;
      } else if (runCanon === 'failure' && isLast && !failedStepName) {
        g.status = 'failure';
        g.exitCode = g.exitCode ?? 1;
      } else if (runCanon === 'cancelled' && isLast) {
        g.status = 'cancelled';
      } else if (isRunActive(run.effectiveState) && isLast) {
        g.status = run.effectiveState;
      } else if (isSkipped) {
        g.status = 'skipped';
        g.exitCode = null;
      } else if (g.status === 'unknown') {
        g.status = runCanon === 'success' ? 'success' : runCanon === 'cancelled' ? 'cancelled' : 'unknown';
      }
    }
    return groups;
  }

  if (run.stepsSummary) {
    const planned = run.stepsSummary.split(',').map((s) => s.trim()).filter(Boolean);
    const runCanon = canonicalState(run.effectiveState);
    planned.forEach((name, idx) => {
      groups.push({
        id: `step-${idx + 1}`,
        name,
        subtitle: '',
        status: runCanon === 'running' && idx === 0 ? 'running' : runCanon === 'queued' ? 'queued' : runCanon,
        exitCode: null,
        durationMs: null,
        startedAtMs: null,
        finishedAtMs: null,
        startLine: 0,
        lines: [],
        targets: [],
      });
    });
  }

  return groups;
}
