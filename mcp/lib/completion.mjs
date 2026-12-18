/**
 * Bash completion discovery and atomic installer for holywisp CLI.
 */
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

export function getBashCompletionPath(mcpDir) {
  return path.join(path.resolve(mcpDir), "completions", "holywisp.bash");
}

export function getDefaultBashCompletionDir({ homeDir = null, env = process.env } = {}) {
  if (env.BASH_COMPLETION_USER_DIR) {
    return path.join(path.resolve(env.BASH_COMPLETION_USER_DIR), "completions");
  }
  if (env.XDG_DATA_HOME) {
    return path.join(path.resolve(env.XDG_DATA_HOME), "bash-completion", "completions");
  }
  const defaultHolywispHome = path.resolve(env.HOLYWISP_HOME || path.join(os.homedir(), ".holywisp"));
  if (homeDir && path.resolve(homeDir) !== defaultHolywispHome) {
    return path.join(path.resolve(homeDir), "completions");
  }
  return path.join(os.homedir(), ".local", "share", "bash-completion", "completions");
}

export function readBashCompletion(mcpDir) {
  const srcPath = getBashCompletionPath(mcpDir);
  return fs.readFileSync(srcPath, "utf8");
}

export function installBashCompletion({
  mcpDir,
  targetDir = null,
  homeDir = null,
  platform = process.platform,
  env = process.env,
} = {}) {
  if (platform === "win32") {
    return { ok: true, skipped: true, reason: "win32" };
  }
  const srcPath = getBashCompletionPath(mcpDir);
  const content = fs.readFileSync(srcPath, "utf8");
  const dir = path.resolve(targetDir || getDefaultBashCompletionDir({ homeDir, env }));
  fs.mkdirSync(dir, { recursive: true });
  const destPath = path.join(dir, "holywisp");
  const tmpPath = `${destPath}.tmp-${process.pid}-${Date.now()}`;
  fs.writeFileSync(tmpPath, content, { encoding: "utf8", mode: 0o644 });
  fs.chmodSync(tmpPath, 0o644);
  fs.renameSync(tmpPath, destPath);
  return { ok: true, installed: true, path: destPath };
}
