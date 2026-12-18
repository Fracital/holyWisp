import assert from "node:assert/strict";
import test from "node:test";
import { buildRbacPayload, buildRbacSshArgs, isRbacClientMode } from "../lib/rbac.mjs";

test("isRbacClientMode detects non-root hosts and env overrides", () => {
  const prevMode = process.env.HOLYWISP_RBAC_MODE;
  const prevUser = process.env.HOLYWISP_RBAC_USER;
  delete process.env.HOLYWISP_RBAC_MODE;
  delete process.env.HOLYWISP_RBAC_USER;

  try {
    assert.equal(isRbacClientMode("edge"), false);
    assert.equal(isRbacClientMode("root@172.16.5.10"), false);
    assert.equal(isRbacClientMode("deploy-rhw@172.16.5.10"), true);
    assert.equal(isRbacClientMode("deploy-carbon@edge"), true);

    process.env.HOLYWISP_RBAC_MODE = "1";
    assert.equal(isRbacClientMode("edge"), true);
  } finally {
    if (prevMode === undefined) delete process.env.HOLYWISP_RBAC_MODE;
    else process.env.HOLYWISP_RBAC_MODE = prevMode;
    if (prevUser === undefined) delete process.env.HOLYWISP_RBAC_USER;
    else process.env.HOLYWISP_RBAC_USER = prevUser;
  }
});

test("buildRbacSshArgs targets root gate vs forced-command principal", () => {
  const rootArgs = buildRbacSshArgs({ host: "edge" });
  assert.equal(rootArgs.at(-2), "edge");
  assert.equal(rootArgs.at(-1), "/usr/local/sbin/holywisp-rbac-exec --principal root");

  const tenantArgs = buildRbacSshArgs({
    host: "deploy-carbon@172.16.5.10",
    identityFile: "/tmp/carbon_key",
  });
  assert.ok(tenantArgs.includes("-i"));
  assert.ok(tenantArgs.includes("/tmp/carbon_key"));
  assert.equal(tenantArgs.at(-2), "deploy-carbon@172.16.5.10");
  assert.equal(tenantArgs.at(-1), "rbac-rpc");

  const deployArgs = buildRbacSshArgs({
    host: "deploy-rhw@172.16.5.10",
    command: "deploy-tarball splash-docs",
  });
  assert.equal(deployArgs.at(-1), "deploy-tarball splash-docs");
});

test("buildRbacPayload wraps action, params, and client metadata", () => {
  const payload = buildRbacPayload("site.upsert", { site: "achroma" });
  assert.equal(payload.action, "site.upsert");
  assert.deepEqual(payload.params, { site: "achroma" });
  assert.equal(typeof payload.client.hostname, "string");
});
