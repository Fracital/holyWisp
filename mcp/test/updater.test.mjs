import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import zlib from "node:zlib";
import {
  checkAndUpdate,
  extractTarGzSingleFile,
  gitBlobSha1,
  NATIVE_TARGETS,
  readInstallState,
  syncNativeBinaryFromRelease,
  writeShims,
} from "../lib/updater.mjs";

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

function sha256Hex(buf) {
  return crypto.createHash("sha256").update(buf).digest("hex");
}

function writeTarOctal(buf, offset, length, value) {
  const oct = value.toString(8).padStart(length - 1, "0");
  buf.write(`${oct}\0`, offset, length, "ascii");
}

function buildUstarHeader({ name, prefix = "", size = 0, mode = 0o755, typeflag = "0" }) {
  const header = Buffer.alloc(512, 0);
  header.write(name, 0, Math.min(name.length, 100), "utf8");
  writeTarOctal(header, 100, 8, mode);
  writeTarOctal(header, 108, 8, 0);
  writeTarOctal(header, 116, 8, 0);
  writeTarOctal(header, 124, 12, size);
  writeTarOctal(header, 136, 12, 1700000000);
  header.fill(0x20, 148, 156);
  header.write(typeflag, 156, 1, "ascii");
  header.write("ustar\0", 257, 6, "ascii");
  header.write("00", 263, 2, "ascii");
  if (prefix) {
    header.write(prefix, 345, Math.min(prefix.length, 155), "utf8");
  }
  let sum = 0;
  for (let i = 0; i < 512; i++) sum += header[i];
  const sumStr = sum.toString(8).padStart(6, "0");
  header.write(`${sumStr}\0 `, 148, 8, "ascii");
  return header;
}

function buildUstarTarGz(entries) {
  const chunks = [];
  for (const entry of entries) {
    const data = Buffer.isBuffer(entry.data) ? entry.data : Buffer.from(entry.data || "");
    const header = buildUstarHeader({
      name: entry.name,
      prefix: entry.prefix || "",
      size: data.length,
      mode: entry.mode ?? 0o755,
      typeflag: entry.typeflag || "0",
    });
    chunks.push(header);
    if (data.length > 0) {
      chunks.push(data);
      const pad = (512 - (data.length % 512)) % 512;
      if (pad > 0) chunks.push(Buffer.alloc(pad, 0));
    }
  }
  chunks.push(Buffer.alloc(1024, 0));
  return zlib.gzipSync(Buffer.concat(chunks));
}

function buildReleaseTgz(entryPath, binaryBuf) {
  return buildUstarTarGz([
    { name: "package/package.json", data: Buffer.from('{"name":"holywisp","version":"0.5.5"}\n'), mode: 0o644 },
    { name: entryPath, data: binaryBuf, mode: 0o755 },
  ]);
}

async function startMockGithubServer() {
  const target = `${process.platform}-${process.arch}`;
  const targetEntry = NATIVE_TARGETS[target] || `package/bin/${target}/holywisp`;
  const initialBinary = Buffer.from("#!/bin/sh\necho holywisp-mock-v1\n");
  const initialTgz = buildReleaseTgz(targetEntry, initialBinary);

  const state = {
    sha: "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    files: collectMcpFiles(),
    tamperSha: false,
    releaseTgzName: "holywisp-0.5.5.tgz",
    releaseBinary: initialBinary,
    releaseTgz: initialTgz,
    releaseSha256: sha256Hex(initialTgz),
    tamperReleaseSha: false,
    tamperReleaseTgz: false,
    releaseMissing: false,
  };

  function setReleaseBinary(buf, tgzName = state.releaseTgzName) {
    state.releaseBinary = Buffer.isBuffer(buf) ? buf : Buffer.from(buf);
    state.releaseTgzName = tgzName;
    state.releaseTgz = buildReleaseTgz(targetEntry, state.releaseBinary);
    state.releaseSha256 = sha256Hex(state.releaseTgz);
  }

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

    if (url.pathname === "/Fracital/holyWisp/releases/download/latest/SHA256SUMS") {
      if (state.releaseMissing) {
        res.writeHead(404);
        res.end("not found");
        return;
      }
      const sum = state.tamperReleaseSha ? "f".repeat(64) : state.releaseSha256;
      res.writeHead(200, { "Content-Type": "text/plain" });
      res.end(
        [
          "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  holywisp-linux-x64.tar.gz",
          `${sum}  ${state.releaseTgzName}`,
          "",
        ].join("\n"),
      );
      return;
    }

    if (url.pathname === `/Fracital/holyWisp/releases/download/latest/${state.releaseTgzName}`) {
      if (state.releaseMissing) {
        res.writeHead(404);
        res.end("not found");
        return;
      }
      res.writeHead(200, { "Content-Type": "application/octet-stream" });
      res.end(state.tamperReleaseTgz ? Buffer.from("corrupted-tarball") : state.releaseTgz);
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
    targetEntry,
    setReleaseBinary,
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
    // 1. Fresh install from install.mjs against mock GitHub HTTP server (including native binary).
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
      "--release-base",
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

    const nativeBinName = process.platform === "win32" ? "holywisp-bin.exe" : "holywisp-bin";
    const nativeBinPath = path.join(homeDir, "bin", nativeBinName);
    assert.ok(fs.existsSync(nativeBinPath));
    assert.deepEqual(fs.readFileSync(nativeBinPath), mock.state.releaseBinary);
    if (process.platform !== "win32") {
      const mode = fs.statSync(nativeBinPath).mode & 0o777;
      assert.equal(mode & 0o111, 0o111);
    }
    const instState = readInstallState(path.join(homeDir, "version.json"));
    assert.equal(instState.binarySha256, mock.state.releaseSha256);
    assert.equal(instState.binaryAsset, mock.state.releaseTgzName);
    assert.equal(instState.binaryPath, nativeBinPath);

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
          releaseBaseUrl: mock.baseUrl,
        }),
      /SHA-1 mismatch/,
    );
    assert.equal(readInstallState(path.join(homeDir, "version.json")).sha, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");

    // 4. Advance commit SHA & release binary cleanly & run installed `<binDir>/holywisp update --json`.
    mock.state.tamperSha = false;
    const v2Binary = Buffer.from("#!/bin/sh\necho holywisp-mock-v2\n");
    mock.setReleaseBinary(v2Binary, "holywisp-0.5.6.tgz");
    const upd = await runAsync(
      cliShim,
      [
        "update",
        "--json",
        "--api-base",
        mock.baseUrl,
        "--raw-base",
        mock.baseUrl,
      ],
      {
        env: {
          ...process.env,
          HOLYWISP_GITHUB_RELEASE_BASE: mock.baseUrl,
        },
      },
    );
    assert.equal(upd.status, 0, upd.stderr);
    const updJson = JSON.parse(upd.stdout);
    assert.equal(updJson.ok, true);
    assert.equal(updJson.updated, true);
    assert.equal(updJson.previousSha, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    assert.equal(updJson.sha, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    assert.equal(updJson.binaryAsset, "holywisp-0.5.6.tgz");
    assert.equal(updJson.binarySha256, mock.state.releaseSha256);
    assert.deepEqual(fs.readFileSync(nativeBinPath), v2Binary);

    const leftovers = fs
      .readdirSync(homeDir)
      .filter((name) => name.startsWith(".mcp-prev-") || name.startsWith(".mcp-staging-"));
    assert.deepEqual(leftovers, []);
    const binLeftovers = fs
      .readdirSync(path.join(homeDir, "bin"))
      .filter((name) => name.startsWith(".holywisp-bin.tmp-"));
    assert.deepEqual(binLeftovers, []);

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
        HOLYWISP_GITHUB_RELEASE_BASE: mock.baseUrl,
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
    assert.deepEqual(lines, ["list links libs", "list", "quick", "--suite", "reload", "install", "holywisp holt", "default"]);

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

test("pure-Node ustar tar+gzip extractor handles prefix, PAX x/g, and GNU longname L", () => {
  const paxPayload = "16 path=ignored\n";
  const tgz = buildUstarTarGz([
    { name: "PaxHeader", data: Buffer.from("30 comment=global\n"), typeflag: "g", mode: 0o644 },
    { name: "PaxHeader", data: Buffer.from(paxPayload), typeflag: "x", mode: 0o644 },
    { name: "placeholder", data: Buffer.from("pax-body"), mode: 0o644 },
    {
      name: "holywisp",
      prefix: "package/bin/linux-x64",
      data: Buffer.from("binary-via-prefix"),
      mode: 0o755,
    },
    {
      name: "././@LongLink",
      data: Buffer.from("package/bin/darwin-arm64/holywisp\0"),
      typeflag: "L",
      mode: 0o644,
    },
    {
      name: "truncated-name",
      data: Buffer.from("binary-via-longname"),
      mode: 0o755,
    },
  ]);

  assert.equal(extractTarGzSingleFile(tgz, "package/bin/linux-x64/holywisp").toString("utf8"), "binary-via-prefix");
  assert.equal(extractTarGzSingleFile(tgz, "package/bin/darwin-arm64/holywisp").toString("utf8"), "binary-via-longname");
  assert.equal(extractTarGzSingleFile(tgz, "ignored").toString("utf8"), "pax-body");
  assert.throws(() => extractTarGzSingleFile(tgz, "package/bin/missing"), /does not contain/);
});

test("native binary SHA-256 tamper guard, binary-only updates, --no-binary, and 404 soft-warn", async () => {
  const mock = await startMockGithubServer();
  const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "hw-native-bin-test-"));
  const homeDir = path.join(tmpRoot, "home");
  const binDir = path.join(tmpRoot, "bin");
  const nativeBinName = process.platform === "win32" ? "holywisp-bin.exe" : "holywisp-bin";
  const nativeBinPath = path.join(homeDir, "bin", nativeBinName);

  try {
    // 1. Install v1 binary cleanly.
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
      "--release-base",
      mock.baseUrl,
      "--no-path",
      "--json",
    ]);
    assert.equal(inst.status, 0, inst.stderr);
    const v1Binary = Buffer.from(mock.state.releaseBinary);
    const v1Sha256 = mock.state.releaseSha256;
    assert.deepEqual(fs.readFileSync(nativeBinPath), v1Binary);

    // 2. Tampered SHA256SUMS rejects without overwriting existing native binary.
    mock.state.tamperReleaseSha = true;
    await assert.rejects(
      () =>
        syncNativeBinaryFromRelease({
          homeDir,
          releaseBaseUrl: mock.baseUrl,
        }),
      /SHA-256 mismatch/,
    );
    await assert.rejects(
      () =>
        checkAndUpdate({
          homeDir,
          binDir,
          apiBaseUrl: mock.baseUrl,
          rawBaseUrl: mock.baseUrl,
          releaseBaseUrl: mock.baseUrl,
        }),
      /SHA-256 mismatch/,
    );
    const tamperedInstall = await runAsync(process.execPath, [
      path.join(REPO_ROOT, "install.mjs"),
      "--home",
      homeDir,
      "--bin-dir",
      binDir,
      "--api-base",
      mock.baseUrl,
      "--raw-base",
      mock.baseUrl,
      "--release-base",
      mock.baseUrl,
      "--no-path",
      "--json",
    ]);
    assert.notEqual(tamperedInstall.status, 0);
    assert.match(tamperedInstall.stderr, /SHA-256 mismatch/);
    assert.deepEqual(fs.readFileSync(nativeBinPath), v1Binary);
    assert.equal(readInstallState(path.join(homeDir, "version.json")).binarySha256, v1Sha256);

    // 3. Tampered .tgz payload rejects without overwriting existing native binary.
    mock.state.tamperReleaseSha = false;
    mock.state.tamperReleaseTgz = true;
    await assert.rejects(
      () =>
        checkAndUpdate({
          homeDir,
          binDir,
          apiBaseUrl: mock.baseUrl,
          rawBaseUrl: mock.baseUrl,
          releaseBaseUrl: mock.baseUrl,
          withBinary: true,
        }),
      /SHA-256 mismatch/,
    );
    assert.deepEqual(fs.readFileSync(nativeBinPath), v1Binary);

    // 4. Advance release binary WITHOUT advancing commit SHA -> checkAndUpdate updates binary atomically.
    mock.state.tamperReleaseTgz = false;
    const v2Binary = Buffer.from("#!/bin/sh\necho holywisp-mock-release-only-v2\n");
    mock.setReleaseBinary(v2Binary, "holywisp-0.5.7.tgz");
    const binUpd = await checkAndUpdate({
      homeDir,
      binDir,
      apiBaseUrl: mock.baseUrl,
      rawBaseUrl: mock.baseUrl,
      releaseBaseUrl: mock.baseUrl,
    });
    assert.equal(binUpd.ok, true);
    assert.equal(binUpd.updated, true);
    assert.equal(binUpd.binaryUpdated, true);
    assert.equal(binUpd.binaryAsset, "holywisp-0.5.7.tgz");
    assert.equal(binUpd.binarySha256, mock.state.releaseSha256);
    assert.deepEqual(fs.readFileSync(nativeBinPath), v2Binary);

    // 5. Missing binary on disk is restored even when binarySha256 matches version.json.
    fs.rmSync(nativeBinPath);
    const restored = await checkAndUpdate({
      homeDir,
      binDir,
      apiBaseUrl: mock.baseUrl,
      rawBaseUrl: mock.baseUrl,
      releaseBaseUrl: mock.baseUrl,
    });
    assert.equal(restored.updated, true);
    assert.equal(restored.binaryUpdated, true);
    assert.deepEqual(fs.readFileSync(nativeBinPath), v2Binary);

    // 6. Release 404 soft-warns on install.mjs without failing CLI/shim install, and --no-binary skips release fetch.
    const softHome = path.join(tmpRoot, "soft-home");
    const softBin = path.join(tmpRoot, "soft-bin");
    mock.state.releaseMissing = true;
    const softInst = await runAsync(process.execPath, [
      path.join(REPO_ROOT, "install.mjs"),
      "--home",
      softHome,
      "--bin-dir",
      softBin,
      "--api-base",
      mock.baseUrl,
      "--raw-base",
      mock.baseUrl,
      "--release-base",
      mock.baseUrl,
      "--no-path",
      "--json",
    ]);
    assert.equal(softInst.status, 0, softInst.stderr);
    const softJson = JSON.parse(softInst.stdout);
    assert.equal(softJson.ok, true);
    assert.match(softJson.binaryError, /404/);
    assert.ok(fs.existsSync(path.join(softHome, "mcp", "cli.mjs")));
    assert.ok(fs.existsSync(path.join(softBin, "holywisp")));
    assert.equal(fs.existsSync(path.join(softHome, "bin", nativeBinName)), false);

    const noBinHome = path.join(tmpRoot, "nobin-home");
    const noBinBin = path.join(tmpRoot, "nobin-bin");
    const noBinInst = await runAsync(process.execPath, [
      path.join(REPO_ROOT, "install.mjs"),
      "--home",
      noBinHome,
      "--bin-dir",
      noBinBin,
      "--api-base",
      mock.baseUrl,
      "--raw-base",
      mock.baseUrl,
      "--release-base",
      mock.baseUrl,
      "--no-binary",
      "--no-path",
      "--json",
    ]);
    assert.equal(noBinInst.status, 0, noBinInst.stderr);
    const noBinJson = JSON.parse(noBinInst.stdout);
    assert.equal(noBinJson.ok, true);
    assert.equal(noBinJson.binaryError, undefined);
    assert.equal(fs.existsSync(path.join(noBinHome, "bin", nativeBinName)), false);

    // 7. Unsupported platform returns skipped: true without throwing.
    const unsupRes = await syncNativeBinaryFromRelease({
      homeDir,
      releaseBaseUrl: mock.baseUrl,
      platform: "freebsd",
      arch: "x64",
    });
    assert.equal(unsupRes.skipped, true);
    assert.equal(unsupRes.reason, "unsupported-platform");
  } finally {
    await mock.close();
    fs.rmSync(tmpRoot, { recursive: true, force: true });
  }
});
