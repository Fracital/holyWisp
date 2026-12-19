import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import {
  autoDetectAuth,
  buildRbacPayload,
  buildRbacSshArgs,
  clearAuthCache,
  discoverCandidatePrivateKeys,
  expandHome,
  isNonRootSshUser,
  isRbacClientMode,
  isRbacUserName,
  parseSshConfigOutput,
  rbacSiteEdit,
  rbacSiteRestart,
  rbacSiteRollback,
  readAuthCache,
  writeAuthCache,
} from "../lib/rbac.mjs";

test("isRbacClientMode detects non-root hosts, unified holywisp user, and cached rbac profile", () => {
  const prevMode = process.env.HOLYWISP_RBAC_MODE;
  const prevUser = process.env.HOLYWISP_RBAC_USER;
  const prevHome = process.env.HOLYWISP_HOME;
  const tmpHome = fs.mkdtempSync(path.join(os.tmpdir(), "hw-rbac-home-"));
  delete process.env.HOLYWISP_RBAC_MODE;
  delete process.env.HOLYWISP_RBAC_USER;
  process.env.HOLYWISP_HOME = tmpHome;

  try {
    assert.equal(isNonRootSshUser("edge"), false);
    assert.equal(isNonRootSshUser("root@172.16.5.10"), false);
    assert.equal(isNonRootSshUser("holywisp@172.16.5.10"), true);
    assert.equal(isNonRootSshUser("deploy-rhw@172.16.5.10"), true);

    assert.equal(isRbacClientMode("edge"), false);
    assert.equal(isRbacClientMode("holywisp@172.16.5.10"), true);
    assert.equal(isRbacClientMode("deploy-carbon@edge"), true);

    writeAuthCache({ host: "holywisp@172.16.5.10", mode: "rbac", principal: "carbon" });
    assert.equal(isRbacClientMode(), true);
    assert.equal(readAuthCache().principal, "carbon");
    clearAuthCache();
    assert.equal(readAuthCache(), null);

    process.env.HOLYWISP_RBAC_MODE = "1";
    assert.equal(isRbacClientMode("edge"), true);
  } finally {
    fs.rmSync(tmpHome, { recursive: true, force: true });
    if (prevMode === undefined) delete process.env.HOLYWISP_RBAC_MODE;
    else process.env.HOLYWISP_RBAC_MODE = prevMode;
    if (prevUser === undefined) delete process.env.HOLYWISP_RBAC_USER;
    else process.env.HOLYWISP_RBAC_USER = prevUser;
    if (prevHome === undefined) delete process.env.HOLYWISP_HOME;
    else process.env.HOLYWISP_HOME = prevHome;
  }
});

test("buildRbacSshArgs adds IdentitiesOnly when identityFile set and uses rbac-rpc for holywisp user", () => {
  const rootArgs = buildRbacSshArgs({ host: "edge" });
  assert.equal(rootArgs.at(-2), "edge");
  assert.equal(rootArgs.at(-1), "/usr/local/sbin/holywisp-rbac-exec --principal root");

  const tenantArgs = buildRbacSshArgs({
    host: "holywisp@172.16.5.10",
    identityFile: "/tmp/carbon_key",
  });
  assert.ok(tenantArgs.includes("-i"));
  assert.ok(tenantArgs.includes("/tmp/carbon_key"));
  assert.ok(tenantArgs.includes("IdentitiesOnly=yes"));
  assert.equal(tenantArgs.at(-2), "holywisp@172.16.5.10");
  assert.equal(tenantArgs.at(-1), "rbac-rpc");

  const deployArgs = buildRbacSshArgs({
    host: "deploy-rhw@172.16.5.10",
    command: "deploy-tarball splash-docs",
  });
  assert.equal(deployArgs.at(-1), "deploy-tarball splash-docs");
});

test("discoverCandidatePrivateKeys finds PEM/OpenSSH private keys and skips .pub files", () => {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "hw-keyscan-"));
  const sshDir = path.join(tmpDir, ".ssh");
  const cwdDir = path.join(tmpDir, "work");
  fs.mkdirSync(sshDir, { recursive: true });
  fs.mkdirSync(cwdDir, { recursive: true });

  const keyBody = "-----BEGIN OPENSSH PRIVATE KEY-----\nabc123\n-----END OPENSSH PRIVATE KEY-----\n";
  const privA = path.join(sshDir, "id_ed25519");
  const pubA = path.join(sshDir, "id_ed25519.pub");
  const privB = path.join(cwdDir, "carbon-achroma-ed25519");
  const junk = path.join(sshDir, "known_hosts");
  fs.writeFileSync(privA, keyBody);
  fs.writeFileSync(pubA, "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAItest");
  fs.writeFileSync(privB, keyBody);
  fs.writeFileSync(junk, "172.16.5.10 ssh-ed25519 ...\n");

  try {
    const found = discoverCandidatePrivateKeys({ cwd: cwdDir, homeDir: tmpDir, envKey: null });
    assert.ok(found.includes(privA));
    assert.ok(found.includes(privB));
    assert.ok(!found.includes(pubA));
    assert.ok(!found.includes(junk));
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
});

test("buildRbacPayload wraps action, params, and client metadata", () => {
  const payload = buildRbacPayload("site.upsert", { site: "achroma" });
  assert.equal(payload.action, "site.upsert");
  assert.deepEqual(payload.params, { site: "achroma" });
  assert.equal(typeof payload.client.hostname, "string");
});

test("expandHome, isRbacUserName, parseSshConfigOutput, and nonRoot override work", async () => {
  assert.equal(expandHome("~/keys/id_ed25519", "/home/alice"), "/home/alice/keys/id_ed25519");
  assert.equal(expandHome("~", "/home/alice"), "/home/alice");
  assert.equal(expandHome("/abs/key", "/home/alice"), "/abs/key");

  assert.equal(isRbacUserName("holywisp"), true);
  assert.equal(isRbacUserName("deploy-carbon"), true);
  assert.equal(isRbacUserName("hw-tenant"), true);
  assert.equal(isRbacUserName("root"), false);
  assert.equal(isRbacUserName("carbon"), false);

  const parsed = parseSshConfigOutput(
    "user deploy-carbon\nhostname 172.16.5.10\nidentityfile ~/.ssh/carbon-achroma-ed25519\n",
  );
  assert.equal(parsed.user, "deploy-carbon");
  assert.equal(parsed.hostname, "172.16.5.10");
  assert.equal(parsed.identityFiles.length, 1);
  assert.ok(parsed.identityFiles[0].endsWith(".ssh/carbon-achroma-ed25519"));

  const aliasRbacArgs = buildRbacSshArgs({ host: "edge", nonRoot: true });
  assert.equal(aliasRbacArgs.at(-2), "edge");
  assert.equal(aliasRbacArgs.at(-1), "rbac-rpc");

  const missingKey = await autoDetectAuth({
    host: "deploy-carbon@172.16.5.10",
    identityFile: "/nonexistent/holywisp-missing-key-test",
  });
  assert.equal(missingKey.ok, false);
  assert.match(missingKey.error, /not found/i);
});

test("rbacSiteEdit, rbacSiteRollback, and rbacSiteRestart validate inputs and build payloads", async () => {
  await assert.rejects(() => rbacSiteEdit({ site: "../bad", edits: [{ target: "a", replacement: "b" }] }), /Invalid site name/);
  await assert.rejects(() => rbacSiteEdit({ site: "achroma", edits: [] }), /edits/);
  await assert.rejects(() => rbacSiteRollback({ site: "bad/site" }), /Invalid site name/);
  await assert.rejects(() => rbacSiteRestart({ site: "bad/site" }), /Invalid site name/);

  const editPayload = buildRbacPayload("site.edit", {
    site: "achroma",
    edits: [{ target: "8080", replacement: "8081" }],
    dryRun: true,
  });
  assert.equal(editPayload.action, "site.edit");
  assert.equal(editPayload.params.edits[0].replacement, "8081");

  const rbPayload = buildRbacPayload("site.rollback", { site: "splash", reload: true });
  assert.equal(rbPayload.action, "site.rollback");
  assert.equal(rbPayload.params.site, "splash");

  const rsPayload = buildRbacPayload("site.restart", { site: "splash" });
  assert.equal(rsPayload.action, "site.restart");
  assert.equal(rsPayload.params.site, "splash");
});
