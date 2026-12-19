import assert from "node:assert/strict";
import { Readable } from "node:stream";
import test from "node:test";
import {
  formatBytes,
  normalizeBackupPath,
  parseResticFindOutput,
  parseResticLsOutput,
  resolveBackupConnection,
  shellQuote,
  startBackupExplorerServer,
  validateSearchPattern,
  validateSnapshotId,
} from "../lib/backup.mjs";

test("validateSnapshotId accepts latest and hex hashes and rejects shell metacharacters", () => {
  assert.equal(validateSnapshotId("latest"), "latest");
  assert.equal(validateSnapshotId("655c072a"), "655c072a");
  assert.equal(
    validateSnapshotId("655c072ad4bf208e95d1591d6bab1378cdd4023c25c605b3f24356bfec841422"),
    "655c072ad4bf208e95d1591d6bab1378cdd4023c25c605b3f24356bfec841422",
  );
  assert.throws(() => validateSnapshotId("latest; rm -rf /"));
  assert.throws(() => validateSnapshotId("../etc/passwd"));
  assert.throws(() => validateSnapshotId("abc"));
});

test("normalizeBackupPath normalizes absolute paths and rejects traversal and NUL", () => {
  assert.equal(normalizeBackupPath(""), "/");
  assert.equal(normalizeBackupPath("/"), "/");
  assert.equal(normalizeBackupPath("/var/backups/divide-stage/"), "/var/backups/divide-stage");
  assert.equal(normalizeBackupPath("/etc//pve/./qemu-server"), "/etc/pve/qemu-server");
  assert.throws(() => normalizeBackupPath("etc/pve"));
  assert.throws(() => normalizeBackupPath("/var/../etc/shadow"));
  assert.throws(() => normalizeBackupPath("/etc/hosts\0bad"));
});

test("shellQuote and validateSearchPattern escape unsafe input", () => {
  assert.equal(shellQuote("/etc/hosts"), "'/etc/hosts'");
  assert.equal(shellQuote("a'b"), "'a'\\''b'");
  assert.equal(validateSearchPattern("*.env"), "*.env");
  assert.throws(() => validateSearchPattern(""));
  assert.throws(() => validateSearchPattern("a\0b"));
});

test("parseResticLsOutput lists direct children sorted dirs-first and builds root view", () => {
  const rootEntries = parseResticLsOutput("", "/", ["/etc/pve", "/etc/hosts", "/var/backups/divide-stage"]);
  assert.deepEqual(
    rootEntries.map((e) => e.path),
    ["/etc", "/var"],
  );

  const ndjson = [
    JSON.stringify({ message_type: "snapshot", id: "655c072a" }),
    JSON.stringify({ path: "/var/backups/divide-stage", type: "dir" }),
    JSON.stringify({ path: "/var/backups/divide-stage/notes.txt", type: "file", size: 42 }),
    JSON.stringify({ path: "/var/backups/divide-stage/edge", type: "dir", size: 0 }),
    JSON.stringify({ path: "/var/backups/divide-stage/edge/etc/holywisp", type: "dir", size: 0 }),
    JSON.stringify({ path: "/var/backups/divide-stage/amph", type: "dir", size: 0 }),
  ].join("\n");

  const entries = parseResticLsOutput(ndjson, "/var/backups/divide-stage");
  assert.deepEqual(
    entries.map((e) => `${e.type}:${e.name}`),
    ["dir:amph", "dir:edge", "file:notes.txt"],
  );
  assert.equal(entries[2].size, 42);
});

test("parseResticFindOutput flattens batches and formatBytes formats sizes", () => {
  const raw = JSON.stringify([
    {
      snapshot: "655c072a",
      matches: [
        { path: "/var/backups/divide-stage/edge/etc/holywisp/holywisp.conf", type: "file", size: 2048 },
      ],
    },
  ]);
  const matches = parseResticFindOutput(raw);
  assert.equal(matches.length, 1);
  assert.equal(matches[0].size, 2048);
  assert.equal(formatBytes(0), "0 B");
  assert.equal(formatBytes(2048), "2.0 KiB");
});

test("startBackupExplorerServer serves UI and JSON/stream API routes", async () => {
  const mockClient = {
    getStatus: async () => ({
      status: "ok",
      snapshotCount: 4,
      remoteSize: { count: 441, bytes: 7607731827 },
      terpdb: { status: "ok", bytes: 3755669594 },
      containerList: [{ vmid: 201, name: "edge", status: "ok", stagedBytes: 357351659 }],
    }),
    listSnapshots: async () => [{ id: "655c072a1234", shortId: "655c072a", time: "2026-12-19T03:48:45Z", paths: ["/etc/hosts"] }],
    listDir: async (snap, dirPath) => ({
      snapshot: snap,
      path: dirPath,
      entries: [{ name: "hosts", path: "/etc/hosts", type: "file", size: 12 }],
    }),
    findFiles: async (snap, query) => ({
      snapshot: snap,
      query,
      matches: [{ path: "/etc/hosts", type: "file", size: 12 }],
    }),
    previewFile: async (snap, filePath) => ({
      snapshot: snap,
      path: filePath,
      size: 12,
      truncated: false,
      isBinary: false,
      text: "127.0.0.1 hi",
    }),
    streamFile: () => ({
      stdout: Readable.from(["127.0.0.1 hi"]),
      stderr: Readable.from([]),
      kill() {},
    }),
    checkRepo: async () => ({ ok: true, output: "no errors were found" }),
  };

  const srv = await startBackupExplorerServer({ port: 0, client: mockClient });
  try {
    const htmlRes = await fetch(`${srv.url}/`);
    assert.equal(htmlRes.status, 200);
    assert.match(await htmlRes.text(), /holyWisp Backup Explorer/);

    const stRes = await fetch(`${srv.url}/api/status`);
    assert.equal(stRes.status, 200);
    assert.equal((await stRes.json()).status, "ok");

    const snapsRes = await fetch(`${srv.url}/api/snapshots`);
    assert.equal((await snapsRes.json()).snapshots[0].shortId, "655c072a");

    const lsRes = await fetch(`${srv.url}/api/ls?snapshot=latest&path=/etc`);
    assert.equal((await lsRes.json()).entries[0].name, "hosts");

    const findRes = await fetch(`${srv.url}/api/find?snapshot=latest&q=hosts`);
    assert.equal((await findRes.json()).matches[0].path, "/etc/hosts");

    const prevRes = await fetch(`${srv.url}/api/preview?snapshot=latest&path=/etc/hosts`);
    assert.equal((await prevRes.json()).text, "127.0.0.1 hi");

    const dlRes = await fetch(`${srv.url}/api/download?snapshot=latest&path=/etc/hosts`);
    assert.equal(dlRes.status, 200);
    assert.match(dlRes.headers.get("content-disposition") || "", /hosts/);
    assert.equal(await dlRes.text(), "127.0.0.1 hi");

    const chkRes = await fetch(`${srv.url}/api/check`, { method: "POST" });
    assert.equal((await chkRes.json()).ok, true);

    const badRes = await fetch(`${srv.url}/api/ls?snapshot=bad;id&path=/etc`);
    assert.equal(badRes.status, 400);
  } finally {
    await srv.close();
  }
});

test("resolveBackupConnection picks working private key and falls back to wisp.baby hop", async () => {
  const calls = [];
  const connKey = await resolveBackupConnection({
    candidateKeys: ["/tmp/bad-key", "/tmp/good-key"],
    execFileImpl: async (_cmd, args) => {
      calls.push(args);
      if (args.includes("/tmp/good-key") && args.includes("root@91.199.82.174")) {
        return { stdout: "OK\n", stderr: "" };
      }
      throw new Error("Permission denied");
    },
  });
  assert.equal(connKey.host, "root@91.199.82.174");
  assert.equal(connKey.identityFile, "/tmp/good-key");
  assert.equal(connKey.viaWispBaby, false);
  assert.ok(calls.length >= 2);

  const connJump = await resolveBackupConnection({
    candidateKeys: ["/tmp/wisp-key"],
    execFileImpl: async (_cmd, args) => {
      if (args.includes("wisp.baby") && args.includes("/tmp/wisp-key")) {
        return { stdout: "OK\n", stderr: "" };
      }
      throw new Error("Unreachable");
    },
  });
  assert.equal(connJump.host, "wisp.baby");
  assert.equal(connJump.identityFile, "/tmp/wisp-key");
  assert.equal(connJump.viaWispBaby, true);
});
