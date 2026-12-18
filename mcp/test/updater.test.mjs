import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { checkAndUpdate, gitBlobSha1, readInstallState, writeShims } from "../lib/updater.mjs";

const REPO_ROOT = path.resolve(import.meta.dirname, "../..");
const MCP_ROOT = path.resolve(import.meta.dirname, "..");

function runAsync(cmd, args, options = {}) {
  return new Promise((resolve, reject) => {
    const child = spawn(cmd, args, {
      stdio: ["ignore", "pipe", "pipe"],
      ...options,
    });
    let stdout = "";
    let stderr = "";
    child.stdout.setEncoding("utf8");
    child.stderr.setEncoding("utf8");
    child.stdout.on("data", (d) => {
      stdout += d;
    });
    child.stderr.on("data", (d) => {
      stderr += d;
    });
    child.on("error", reject);
    child.on("close", (status) => resolve({ status, stdout, stderr }));
  });
}

function collectMcpFiles(overrides = {}) {
  const files = new Map();
  function walk(dir, prefix) {
    for (const dirent of fs.readdirSync(dir, { withFileTypes: true })) {
      if (dirent.name === ".git" || dirent.name === "node_modules") continue;
      const full = path.join(dir, dirent.name);
      const rel = `${prefix}/${dirent.name}`;
      if (dirent.isDirectory()) {
        walk(full, rel);
      } else if (dirent.isFile()) {
        const buf = overrides[rel] ?? fs.readFileSync(full);
        files.set(rel, {
          buf,
          sha: gitBlobSha1(buf),
        });
      }
    }
  }
  walk(MCP_ROOT, "mcp");
  return files;
}

async function startMockGithubServer() {
  const state = {
    sha: "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    files: collectMcpFiles(),
    tamperSha: false,
  };

  const server = http.createServer((req, res) => {
    const url = new URL(req.url, "http://127.0.0.1");
    if (url.pathname === "/repos/Fracital/holyWisp/commits/master") {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(
        JSON.stringify({
          sha: state.sha,
          commit: {
            message: "mock commit",
            committer: { date: "2026-12-18T00:00:00Z" },
          },
        }),
      );
      return;
    }

    if (url.pathname === `/repos/Fracital/holyWisp/git/trees/${state.sha}`) {
      const tree = [];
      for (const [rel, item] of state.files.entries()) {
        tree.push({
          path: rel,
          type: "blob",
          sha: state.tamperSha && rel === "mcp/cli.mjs" ? "0000000000000000000000000000000000000000" : item.sha,
        });
      }
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ sha: state.sha, tree }));
      return;
    }

    const rawPrefix = `/Fracital/holyWisp/${state.sha}/`;
    if (url.pathname.startsWith(rawPrefix)) {
      const rel = url.pathname.slice(rawPrefix.length);
      const item = state.files.get(rel);
      if (!item) {
        res.writeHead(404);
        res.end("not found");
        return;
      }
      res.writeHead(200, { "Content-Type": "application/octet-stream" });
      res.end(item.buf);
      return;
    }

    res.writeHead(404);
    res.end("not found");
  });

  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const addr = server.address();
  return {
    baseUrl: `http://127.0.0.1:${addr.port}`,
    state,
    close: () =>
      new Promise((resolve) => {
        if (typeof server.closeAllConnections === "function") server.closeAllConnections();
        server.close(resolve);
      }),
  };
}

test("install.mjs, shims, tampered-blob guard, explicit update, and background auto-update work end-to-end", async () => {
  const mock = await startMockGithubServer();
  const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "hw-updater-test-"));
  const homeDir = path.join(tmpRoot, "home");
  const binDir = path.join(tmpRoot, "bin");
  const winBinDir = path.join(tmpRoot, "winbin");

  try {
    // 1. Fresh install from install.mjs against mock GitHub HTTP server.
    const inst = await runAsync(process.execPath, [
      path.join(REPO_ROOT, "install.mjs"),
      "--home",
      homeDir,
      "--bin-dir",
      binDir,
      "--api-base",
      mock.baseUrl,
      "--raw-base",
      mock.baseUrl,
      "--no-path",
      "--json",
    ]);
    assert.equal(inst.status, 0, inst.stderr);
    const instJson = JSON.parse(inst.stdout);
    assert.equal(instJson.ok, true);
    assert.equal(instJson.sha, mock.state.sha);
    assert.ok(fs.existsSync(path.join(homeDir, "mcp", "cli.mjs")));
    assert.ok(fs.existsSync(path.join(homeDir, "mcp", "completions", "holywisp.bash")));
    assert.ok(fs.existsSync(path.join(homeDir, "version.json")));
    assert.ok(fs.existsSync(path.join(binDir, "holywisp")));
    assert.ok(fs.existsSync(path.join(binDir, "holywisp-mcp")));
    assert.ok(fs.existsSync(instJson.bashCompletion));

    // Verify Windows shim generation output.
    const winShims = writeShims({
      homeDir,
      binDir: winBinDir,
      mcpDir: path.join(homeDir, "mcp"),
      platform: "win32",
    });
    assert.equal(winShims.length, 4);
    assert.ok(fs.existsSync(path.join(winBinDir, "holywisp.cmd")));
    assert.ok(fs.existsSync(path.join(winBinDir, "holywisp.ps1")));
    assert.ok(fs.existsSync(path.join(winBinDir, "holywisp-mcp.cmd")));
    assert.ok(fs.existsSync(path.join(winBinDir, "holywisp-mcp.ps1")));

    // 2. Installed shim reports version & standalone mode.
    const cliShim = path.join(binDir, "holywisp");
    const ver = await runAsync(cliShim, ["version", "--json"]);
    assert.equal(ver.status, 0, ver.stderr);
    const verJson = JSON.parse(ver.stdout);
    assert.equal(verJson.mode, "standalone");
    assert.equal(verJson.sha, mock.state.sha);
    assert.equal(verJson.homeDir, homeDir);
    assert.equal(verJson.binDir, binDir);

    // 3. Reject tampered blob SHA-1 without replacing live mcp/.
    mock.state.sha = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    mock.state.tamperSha = true;
    await assert.rejects(
      () =>
        checkAndUpdate({
          homeDir,
          binDir,
          apiBaseUrl: mock.baseUrl,
          rawBaseUrl: mock.baseUrl,
        }),
      /SHA-1 mismatch/,
    );
    assert.equal(readInstallState(path.join(homeDir, "version.json")).sha, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");

    // 4. Advance commit SHA cleanly & run installed `<binDir>/holywisp update --json`.
    mock.state.tamperSha = false;
    const upd = await runAsync(cliShim, [
      "update",
      "--json",
      "--api-base",
      mock.baseUrl,
      "--raw-base",
      mock.baseUrl,
    ]);
    assert.equal(upd.status, 0, upd.stderr);
    const updJson = JSON.parse(upd.stdout);
    assert.equal(updJson.ok, true);
    assert.equal(updJson.updated, true);
    assert.equal(updJson.previousSha, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    assert.equal(updJson.sha, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");

    const leftovers = fs
      .readdirSync(homeDir)
      .filter((name) => name.startsWith(".mcp-prev-") || name.startsWith(".mcp-staging-"));
    assert.deepEqual(leftovers, []);

    // 5. Background auto-update: stale lastCheckAt triggers detached update without corrupting --json output.
    const thirdSha = "cccccccccccccccccccccccccccccccccccccccc";
    mock.state.sha = thirdSha;
    const vPath = path.join(homeDir, "version.json");
    const curState = readInstallState(vPath);
    curState.lastCheckAt = Date.now() - 10_000;
    fs.writeFileSync(vPath, `${JSON.stringify(curState, null, 2)}\n`, "utf8");

    const listRun = await runAsync(cliShim, ["list", "--local-only", "--json"], {
      env: {
        ...process.env,
        HOLYWISP_HOME: homeDir,
        HOLYWISP_BIN_DIR: binDir,
        HOLYWISP_UPDATE_INTERVAL_MS: "1",
        HOLYWISP_GITHUB_API: mock.baseUrl,
        HOLYWISP_GITHUB_RAW: mock.baseUrl,
      },
    });
    assert.equal(listRun.status, 0, listRun.stderr);
    const parsedList = JSON.parse(listRun.stdout);
    assert.equal(parsedList.ok, true);

    const deadline = Date.now() + 5000;
    while (Date.now() < deadline) {
      if (readInstallState(vPath)?.sha === thirdSha) break;
      await new Promise((r) => setTimeout(r, 50));
    }
    assert.equal(readInstallState(vPath)?.sha, thirdSha);
  } finally {
    await mock.close();
    fs.rmSync(tmpRoot, { recursive: true, force: true });
  }
});

test("bash completion script, CLI subcommand, and installer --completion-dir work", async () => {
  const compPath = path.join(MCP_ROOT, "completions", "holywisp.bash");
  const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "hw-comp-test-"));
  const compDir = path.join(tmpRoot, "completions");
  const homeDir = path.join(tmpRoot, "home");
  const binDir = path.join(tmpRoot, "bin");

  try {
    // 1. Valid bash syntax.
    const syntax = await runAsync("bash", ["-n", compPath]);
    assert.equal(syntax.status, 0, syntax.stderr);

    // 2. CLI `completion bash` prints script cleanly.
    const out = await runAsync(process.execPath, [path.join(MCP_ROOT, "cli.mjs"), "completion", "bash"]);
    assert.equal(out.status, 0, out.stderr);
    assert.ok(out.stdout.includes("_holywisp_complete"));
    assert.ok(out.stdout.includes("complete -F _holywisp_complete holywisp"));

    // 3. CLI `completion install --dir <tmp> --json` installs script with mode 0644.
    const instCli = await runAsync(process.execPath, [
      path.join(MCP_ROOT, "cli.mjs"),
      "completion",
      "install",
      "--dir",
      compDir,
      "--json",
    ]);
    assert.equal(instCli.status, 0, instCli.stderr);
    const instCliJson = JSON.parse(instCli.stdout);
    assert.equal(instCliJson.ok, true);
    assert.equal(instCliJson.installed, true);
    assert.equal(instCliJson.path, path.join(compDir, "holywisp"));
    assert.ok(fs.existsSync(instCliJson.path));

    // 4. Real bash completion invocations.
    const probe = await runAsync("bash", [
      "-c",
      [
        `source "${instCliJson.path}"`,
        "check_comp() {",
        "  local words=(\"$@\")",
        "  local cword=$(( ${#words[@]} - 1 ))",
        "  COMP_WORDS=(\"${words[@]}\")",
        "  COMP_CWORD=$cword",
        "  _holywisp_complete",
        "  printf '%s\\n' \"${COMPREPLY[*]}\"",
        "}",
        "check_comp holywisp li",
        "check_comp holywisp lis",
        "check_comp holywisp test q",
        "check_comp holywisp test --su",
        "check_comp holywisp -s r",
        "check_comp holywisp completion i",
        "check_comp holywisp test h",
        "check_comp holywisp test --suite d",
      ].join("\n"),
    ]);
    assert.equal(probe.status, 0, probe.stderr);
    const lines = probe.stdout.trim().split("\n");
    assert.deepEqual(lines, ["list libs", "list", "quick", "--suite", "reload", "install", "holywisp holt", "default"]);

    // 5. install.mjs --source ... --completion-dir installs completion alongside shims.
    const srcInstDir = path.join(tmpRoot, "src-comp");
    const srcInst = await runAsync(process.execPath, [
      path.join(REPO_ROOT, "install.mjs"),
      "--source",
      REPO_ROOT,
      "--home",
      homeDir,
      "--bin-dir",
      binDir,
      "--completion-dir",
      srcInstDir,
      "--no-path",
      "--json",
    ]);
    assert.equal(srcInst.status, 0, srcInst.stderr);
    const srcInstJson = JSON.parse(srcInst.stdout);
    assert.equal(srcInstJson.bashCompletion, path.join(srcInstDir, "holywisp"));
    assert.ok(fs.existsSync(srcInstJson.bashCompletion));
  } finally {
    fs.rmSync(tmpRoot, { recursive: true, force: true });
  }
});
