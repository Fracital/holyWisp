/**
 * Agent-safe git worktree management: enforces e9x remotes, tracks heavy build dir disk usage,
 * surfaces merge/rebase conflicts clearly, and cleans up dev servers + build dirs safely.
 */
import fs from "node:fs";
import path from "node:path";
import { parseDiagnostics } from "./diagnostics.mjs";
import { runCommand } from "./exec.mjs";
import { resolveProject } from "./registry.mjs";

const SAFE_NAME_RE = /^[a-zA-Z0-9._/-]+$/;
const HEAVY_BUILD_DIRS = [
  "target",
  "build",
  "dist",
  "dist-lite",
  "build-c",
  "build-c-release",
  "rust/stomp-edge/target",
  ".astro",
  ".next",
];

function resolveRepoRoot({ project, repoPath }) {
  if (repoPath) return path.resolve(repoPath);
  if (project) {
    const p = resolveProject(project);
    if (p) return p.repo;
  }
  throw new Error("Provide a known `project` or an explicit `repoPath`.");
}

function parsePorcelainWorktrees(stdout) {
  const entries = [];
  let cur = null;
  for (const rawLine of stdout.split("\n")) {
    const line = rawLine.trimEnd();
    if (!line) {
      if (cur) entries.push(cur);
      cur = null;
      continue;
    }
    if (line.startsWith("worktree ")) {
      if (cur) entries.push(cur);
      cur = { path: line.slice(9).trim(), head: null, branch: null, bare: false, detached: false, locked: false, prunable: false };
    } else if (cur) {
      if (line.startsWith("HEAD ")) cur.head = line.slice(5).trim();
      else if (line.startsWith("branch ")) cur.branch = line.slice(7).replace(/^refs\/heads\//, "").trim();
      else if (line === "bare") cur.bare = true;
      else if (line === "detached") cur.detached = true;
      else if (line.startsWith("locked")) cur.locked = true;
      else if (line.startsWith("prunable")) cur.prunable = true;
    }
  }
  if (cur) entries.push(cur);
  return entries;
}

async function getDiskFreeGb(targetPath) {
  const res = await runCommand("df", ["-BG", "--output=avail", targetPath], { timeoutMs: 5000 });
  if (!res.ok) return null;
  const lines = res.stdout.trim().split("\n");
  const val = lines[lines.length - 1]?.trim().replace(/G$/, "");
  const num = Number(val);
  return Number.isFinite(num) ? num : null;
}

async function measureBuildDirsMb(wtPath) {
  let totalMb = 0;
  const breakdown = {};
  for (const sub of HEAVY_BUILD_DIRS) {
    const full = path.join(wtPath, sub);
    if (!fs.existsSync(full)) continue;
    const res = await runCommand("du", ["-sm", full], { timeoutMs: 8000 });
    if (res.ok) {
      const mb = Number.parseInt(res.stdout.trim().split(/\s+/)[0], 10);
      if (Number.isFinite(mb)) {
        totalMb += mb;
        breakdown[sub] = mb;
      }
    }
  }
  return { totalMb, breakdown };
}

export async function inspectWorktreeState(wtPath) {
  const abs = path.resolve(wtPath);
  if (!fs.existsSync(abs)) {
    return { ok: false, path: abs, exists: false, error: `Worktree path does not exist: ${abs}` };
  }

  const [statusRes, revRes, remoteRes] = await Promise.all([
    runCommand("git", ["-C", abs, "status", "--porcelain=v1", "-b"], { timeoutMs: 10_000 }),
    runCommand("git", ["-C", abs, "rev-parse", "--short", "HEAD"], { timeoutMs: 5000 }),
    runCommand("git", ["-C", abs, "remote", "get-url", "origin"], { timeoutMs: 5000 }),
  ]);

  if (!statusRes.ok) {
    return { ok: false, path: abs, error: statusRes.stderr || statusRes.stdout || "git status failed" };
  }

  const lines = statusRes.stdout.split("\n").filter(Boolean);
  const header = lines[0] || "";
  const fileLines = lines.slice(1);
  const dirtyFiles = [];
  const untrackedFiles = [];
  const conflicts = [];

  for (const l of fileLines) {
    const xy = l.slice(0, 2);
    const file = l.slice(3).trim();
    if (xy === "??") {
      untrackedFiles.push(file);
    } else {
      dirtyFiles.push({ status: xy, file });
      if (xy.includes("U") || xy === "AA" || xy === "DD") {
        conflicts.push(file);
      }
    }
  }

  let ahead = 0;
  let behind = 0;
  const abMatch = /\[(?:ahead (\d+))?(?:,\s*)?(?:behind (\d+))?\]/.exec(header);
  if (abMatch) {
    ahead = abMatch[1] ? Number(abMatch[1]) : 0;
    behind = abMatch[2] ? Number(abMatch[2]) : 0;
  }

  const branchMatch = /^##\s+([^\s.]+)/.exec(header);
  const branch = branchMatch ? branchMatch[1] : null;
  const originUrl = remoteRes.ok ? remoteRes.stdout.trim() : null;
  const originIsGithub2 = Boolean(originUrl && /(?:github2|jail-github2)/i.test(originUrl));

  let gitDir = path.join(abs, ".git");
  try {
    const st = fs.statSync(gitDir);
    if (st.isFile()) {
      const ptr = fs.readFileSync(gitDir, "utf8").trim();
      if (ptr.startsWith("gitdir:")) {
        gitDir = path.resolve(abs, ptr.slice(7).trim());
      }
    }
  } catch {}

  const rebaseInProgress =
    fs.existsSync(path.join(gitDir, "rebase-merge")) || fs.existsSync(path.join(gitDir, "rebase-apply"));
  const mergeInProgress = fs.existsSync(path.join(gitDir, "MERGE_HEAD"));

  const buildDisk = await measureBuildDirsMb(abs);

  return {
    ok: true,
    path: abs,
    head: revRes.ok ? revRes.stdout.trim() : null,
    branch,
    ahead,
    behind,
    clean: dirtyFiles.length === 0 && untrackedFiles.length === 0,
    dirtyCount: dirtyFiles.length,
    untrackedCount: untrackedFiles.length,
    conflictCount: conflicts.length,
    conflicts,
    dirtyFiles: dirtyFiles.slice(0, 60),
    untrackedFiles: untrackedFiles.slice(0, 60),
    rebaseInProgress,
    mergeInProgress,
    originUrl,
    originViolation: originIsGithub2 ? "Remote uses github2 alias; must use e9x (github.com)." : null,
    buildDirsMb: buildDisk.totalMb,
    buildDirsBreakdown: buildDisk.breakdown,
  };
}

export async function listWorktrees({ project, repoPath, devManager = null }) {
  const repo = resolveRepoRoot({ project, repoPath });
  const res = await runCommand("git", ["-C", repo, "worktree", "list", "--porcelain"], { timeoutMs: 10_000 });
  if (!res.ok) {
    return { ok: false, repo, error: res.stderr || "git worktree list failed" };
  }
  const raw = parsePorcelainWorktrees(res.stdout);
  const runningDevs = devManager ? devManager.list({ includeStopped: false }) : [];
  const diskFreeGb = await getDiskFreeGb(repo);

  const enriched = await Promise.all(
    raw.map(async (wt) => {
      const state = fs.existsSync(wt.path) ? await inspectWorktreeState(wt.path) : null;
      const devServers = runningDevs
        .filter((d) => d.worktreePath === wt.path || d.cwd === wt.path)
        .map((d) => ({ id: d.id, port: d.port, url: d.url, mode: d.mode }));
      return {
        ...wt,
        isPrimary: wt.path === repo,
        clean: state?.clean ?? null,
        dirtyCount: state?.dirtyCount ?? 0,
        untrackedCount: state?.untrackedCount ?? 0,
        conflictCount: state?.conflictCount ?? 0,
        ahead: state?.ahead ?? 0,
        behind: state?.behind ?? 0,
        buildDirsMb: state?.buildDirsMb ?? 0,
        rebaseInProgress: state?.rebaseInProgress ?? false,
        mergeInProgress: state?.mergeInProgress ?? false,
        devServers,
      };
    }),
  );

  const nonPrimaryCount = enriched.filter((w) => !w.isPrimary).length;
  return {
    ok: true,
    repo,
    count: enriched.length,
    nonPrimaryCount,
    diskFreeGb,
    worktrees: enriched,
  };
}

export async function createWorktree({ project, repoPath, name, branch, baseRef = "HEAD", worktreePath, detach = false }) {
  const repo = resolveRepoRoot({ project, repoPath });
  if (!name && !worktreePath) {
    throw new Error("Provide `name` or `worktreePath`.");
  }
  if (name && !SAFE_NAME_RE.test(name)) {
    throw new Error(`Invalid worktree name '${name}'.`);
  }
  const dest = worktreePath ? path.resolve(worktreePath) : path.join(repo, ".worktrees", name);
  if (fs.existsSync(dest)) {
    return { ok: false, error: `Target worktree path already exists: ${dest}` };
  }

  const [remoteRes, listRes, diskFreeGb] = await Promise.all([
    runCommand("git", ["-C", repo, "remote", "get-url", "origin"], { timeoutMs: 5000 }),
    runCommand("git", ["-C", repo, "worktree", "list", "--porcelain"], { timeoutMs: 5000 }),
    getDiskFreeGb(repo),
  ]);

  const originUrl = remoteRes.ok ? remoteRes.stdout.trim() : "";
  if (/(?:github2|jail-github2)/i.test(originUrl)) {
    return {
      ok: false,
      error: `Refusing to branch worktree from disallowed remote '${originUrl}'. Switch remote to e9x (git@github.com:...) first.`,
    };
  }

  const existingCount = listRes.ok ? parsePorcelainWorktrees(listRes.stdout).length : 1;
  const warnings = [];
  if (existingCount >= 3) {
    warnings.push(`Repo already has ${existingCount} worktrees; coordinate with lil xan if keeping >3 worktrees or heavy build/target dirs.`);
  }
  if (diskFreeGb !== null && diskFreeGb < 25) {
    warnings.push(`Low free disk on devbox (${diskFreeGb}G); avoid large target/ copies.`);
  }

  fs.mkdirSync(path.dirname(dest), { recursive: true });
  const args = ["-C", repo, "worktree", "add"];
  if (detach) {
    args.push("--detach", dest, baseRef);
  } else {
    const branchName = branch || name;
    if (!SAFE_NAME_RE.test(branchName)) {
      throw new Error(`Invalid branch name '${branchName}'.`);
    }
    const branchExists = await runCommand("git", ["-C", repo, "show-ref", "--verify", "--quiet", `refs/heads/${branchName}`]);
    if (branchExists.ok) {
      args.push(dest, branchName);
    } else {
      args.push("-b", branchName, dest, baseRef);
    }
  }

  const addRes = await runCommand("git", args, { timeoutMs: 30_000 });
  if (!addRes.ok) {
    return {
      ok: false,
      repo,
      path: dest,
      error: addRes.stderr || addRes.stdout || "git worktree add failed",
      ...parseDiagnostics(`${addRes.stderr}\n${addRes.stdout}`, { category: "git" }),
    };
  }

  const state = await inspectWorktreeState(dest);
  return {
    ok: true,
    repo,
    ...state,
    warnings,
  };
}

export async function syncWorktree({ path: wtPath, mode = "fetch", remote = "origin", branch, abortOnConflict = false }) {
  const abs = path.resolve(wtPath);
  const fetchRes = await runCommand("git", ["-C", abs, "fetch", remote, "--prune"], { timeoutMs: 30_000 });
  if (!fetchRes.ok) {
    return {
      ok: false,
      stage: "fetch",
      path: abs,
      error: fetchRes.stderr || fetchRes.stdout || "git fetch failed",
    };
  }

  if (mode === "fetch") {
    return { ok: true, mode, ...(await inspectWorktreeState(abs)) };
  }

  const cur = await inspectWorktreeState(abs);
  const targetRef = branch ? `${remote}/${branch}` : "@{u}";
  const gitArgs =
    mode === "ff"
      ? ["-C", abs, "merge", "--ff-only", targetRef]
      : ["-C", abs, "rebase", targetRef];

  const syncRes = await runCommand("git", gitArgs, { timeoutMs: 30_000 });
  if (!syncRes.ok) {
    const after = await inspectWorktreeState(abs);
    if (abortOnConflict && mode === "rebase" && after.rebaseInProgress) {
      await runCommand("git", ["-C", abs, "rebase", "--abort"], { timeoutMs: 10_000 });
    }
    return {
      ok: false,
      stage: mode,
      path: abs,
      branch: cur.branch,
      conflicts: after.conflicts,
      rebaseInProgress: !abortOnConflict && after.rebaseInProgress,
      error: syncRes.stderr || syncRes.stdout || `git ${mode} failed`,
      hint:
        mode === "rebase" && after.conflicts.length > 0
          ? "Resolve conflicted files and run `git rebase --continue`, or run `git rebase --abort`."
          : undefined,
    };
  }

  return { ok: true, mode, ...(await inspectWorktreeState(abs)) };
}

export async function cleanupWorktree({
  path: wtPath,
  force = false,
  removeBranch = false,
  devManager = null,
}) {
  const abs = path.resolve(wtPath);
  const state = await inspectWorktreeState(abs);
  if (!state.ok && state.exists === false) {
    return { ok: false, path: abs, error: state.error };
  }

  const commonDirRes = await runCommand("git", ["-C", abs, "rev-parse", "--path-format=absolute", "--git-common-dir"], {
    timeoutMs: 5000,
  });
  const commonDir = commonDirRes.ok ? commonDirRes.stdout.trim() : null;
  const mainRepo = commonDir ? path.dirname(commonDir) : null;

  if (mainRepo && abs === mainRepo) {
    return { ok: false, path: abs, error: "Refusing to remove the primary repository checkout." };
  }

  if (state.ok && !state.clean && !force) {
    return {
      ok: false,
      path: abs,
      error: "Worktree has uncommitted changes or untracked files. Commit/stash them or pass force=true.",
      dirtyFiles: state.dirtyFiles,
      untrackedFiles: state.untrackedFiles,
      conflicts: state.conflicts,
    };
  }

  const stoppedDevServers = devManager ? await devManager.stopForWorktree(abs) : [];

  const duBeforeRes = await runCommand("du", ["-sm", abs], { timeoutMs: 10_000 });
  const totalMbBefore = duBeforeRes.ok ? Number.parseInt(duBeforeRes.stdout.trim().split(/\s+/)[0], 10) : state.buildDirsMb || 0;

  for (const sub of HEAVY_BUILD_DIRS) {
    const full = path.join(abs, sub);
    if (fs.existsSync(full)) {
      fs.rmSync(full, { recursive: true, force: true });
    }
  }

  const repoForRemove = mainRepo || path.dirname(abs);
  const removeArgs = ["-C", repoForRemove, "worktree", "remove"];
  if (force) removeArgs.push("--force");
  removeArgs.push(abs);

  const rmRes = await runCommand("git", removeArgs, { timeoutMs: 20_000 });
  if (!rmRes.ok) {
    return {
      ok: false,
      path: abs,
      stoppedDevServers,
      error: rmRes.stderr || rmRes.stdout || "git worktree remove failed",
    };
  }

  await runCommand("git", ["-C", repoForRemove, "worktree", "prune"], { timeoutMs: 10_000 });

  let branchDeleted = false;
  if (removeBranch && state.branch && state.branch !== "master" && state.branch !== "main") {
    const delArgs = ["-C", repoForRemove, "branch", force ? "-D" : "-d", state.branch];
    const delRes = await runCommand("git", delArgs, { timeoutMs: 5000 });
    branchDeleted = delRes.ok;
  }

  const diskFreeGb = await getDiskFreeGb(repoForRemove);

  return {
    ok: true,
    removedPath: abs,
    freedMb: Number.isFinite(totalMbBefore) ? totalMbBefore : 0,
    stoppedDevServers,
    branchDeleted,
    branch: state.branch,
    diskFreeGb,
    noteForLilXan: `Removed worktree ${abs} (freed ~${Number.isFinite(totalMbBefore) ? totalMbBefore : 0} MB; devbox free ${diskFreeGb ?? "?"}G).`,
  };
}
