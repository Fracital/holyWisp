import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import {
  cutoverTunnelToDirectEdge,
  DEFAULT_CF_CLIENT_ID,
  DEFAULT_EDGE_IP,
  deployWorker,
  parseSimpleToml,
  parseWranglerToml,
  resolveCloudflareCreds,
  upsertDnsRecord,
} from "../lib/cloudflare.mjs";
import { executeTool, HOLYWISP_TOOLS } from "../server.mjs";

function makeJsonResponse(body, status = 200) {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "Content-Type": "application/json" },
  });
}

test("parseWranglerToml parses pm-cdn wrangler.toml including routes, r2_buckets, and vars", () => {
  const cfgPath = path.resolve("edge/pm-cdn/wrangler.toml");
  const cfg = parseWranglerToml(cfgPath);
  assert.equal(cfg.name, "pm-cdn");
  assert.equal(cfg.main, "worker.ts");
  assert.equal(cfg.compatibility_date, "2025-12-01");
  assert.deepEqual(cfg.routes, [{ pattern: "pm.eli.gift", custom_domain: true }]);
  assert.deepEqual(cfg.r2_buckets, [{ binding: "PM_TARBALLS", bucket_name: "pm-tarballs" }]);
  assert.equal(cfg.vars.ORIGIN_URL, "https://pm.int.eli.gift");
});

test("resolveCloudflareCreds prefers env token and auto-refreshes expiring OAuth tokens atomically", async () => {
  const envCreds = await resolveCloudflareCreds({
    env: { CLOUDFLARE_API_TOKEN: "env-api-tok", CLOUDFLARE_ACCOUNT_ID: "acct-env" },
    configPaths: ["/nonexistent/cf.toml"],
  });
  assert.equal(envCreds.authType, "api_token");
  assert.equal(envCreds.token, "env-api-tok");
  assert.equal(envCreds.account_id, "acct-env");

  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-cf-oauth-"));
  const tomlPath = path.join(tmp, "default.toml");
  try {
    const soonIso = new Date(Date.now() + 60_000).toISOString();
    fs.writeFileSync(
      tomlPath,
      [
        'oauth_token = "old-access"',
        'refresh_token = "old-refresh"',
        `expiration_time = "${soonIso}"`,
      ].join("\n") + "\n",
      { mode: 0o600 },
    );

    let capturedBody = "";
    const fetchImpl = async (url, init) => {
      assert.equal(url, "https://dash.cloudflare.com/oauth2/token");
      assert.equal(init.method, "POST");
      capturedBody = String(init.body);
      return makeJsonResponse({
        access_token: "new-access",
        refresh_token: "new-refresh",
        expires_in: 3600,
      });
    };

    const refreshed = await resolveCloudflareCreds({
      env: {},
      configPaths: [tomlPath],
      fetchImpl,
    });
    assert.equal(refreshed.authType, "oauth");
    assert.equal(refreshed.refreshed, true);
    assert.equal(refreshed.token, "new-access");
    assert.match(capturedBody, /grant_type=refresh_token/);
    assert.match(capturedBody, /refresh_token=old-refresh/);
    assert.match(capturedBody, new RegExp(`client_id=${DEFAULT_CF_CLIENT_ID}`));

    const persisted = parseSimpleToml(fs.readFileSync(tomlPath, "utf8"));
    assert.equal(persisted.oauth_token, "new-access");
    assert.equal(persisted.refresh_token, "new-refresh");
    const mode = fs.statSync(tomlPath).mode & 0o777;
    assert.equal(mode, 0o600);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("deployWorker strips TS, creates R2 bucket (ignoring 10004), uploads multipart script, and binds custom domain", async () => {
  const calls = [];
  const fetchImpl = async (url, init = {}) => {
    calls.push({ url, method: init.method || "GET", body: init.body });
    if (url.endsWith("/r2/buckets") && init.method === "POST") {
      return makeJsonResponse({ success: false, errors: [{ code: 10004, message: "bucket already exists" }] }, 409);
    }
    if (url.includes("/workers/scripts/pm-cdn") && init.method === "PUT") {
      assert.ok(init.body instanceof FormData, "expected multipart FormData body");
      const metaFile = init.body.get("metadata");
      const metaJson = JSON.parse(await metaFile.text());
      assert.equal(metaJson.main_module, "worker.mjs");
      assert.equal(metaJson.compatibility_date, "2025-12-01");
      assert.ok(metaJson.bindings.some((b) => b.type === "r2_bucket" && b.name === "PM_TARBALLS" && b.bucket_name === "pm-tarballs"));
      assert.ok(metaJson.bindings.some((b) => b.type === "plain_text" && b.name === "ORIGIN_URL" && b.text === "https://pm.int.eli.gift"));
      const scriptFile = init.body.get("worker.mjs");
      const scriptText = await scriptFile.text();
      assert.ok(!scriptText.includes("export interface "), "TypeScript interfaces must be stripped");
      assert.ok(scriptText.includes("export function validateTarballPath"));
      return makeJsonResponse({ success: true, result: { id: "pm-cdn" } });
    }
    if (url.includes("/zones?per_page=50")) {
      return makeJsonResponse({ success: true, result: [{ id: "zone-eli", name: "eli.gift", status: "active" }] });
    }
    if (url.endsWith("/workers/domains") && init.method === "PUT") {
      const domBody = JSON.parse(init.body);
      assert.equal(domBody.hostname, "pm.eli.gift");
      assert.equal(domBody.service, "pm-cdn");
      assert.equal(domBody.zone_id, "zone-eli");
      return makeJsonResponse({ success: true, result: domBody });
    }
    return makeJsonResponse({ success: false, errors: [{ message: `unexpected ${init.method} ${url}` }] }, 404);
  };

  const res = await deployWorker({
    configPath: path.resolve("edge/pm-cdn/wrangler.toml"),
    accountId: "acct-123",
    creds: { authType: "api_token", token: "tok", account_id: "acct-123" },
    fetchImpl,
  });

  assert.equal(res.ok, true);
  assert.equal(res.name, "pm-cdn");
  assert.equal(res.r2Buckets[0].existed, true);
  assert.equal(res.domains[0].ok, true);
  assert.equal(res.liveAt, "https://pm.eli.gift/");
  assert.ok(calls.some((c) => c.url.endsWith("/accounts/acct-123/r2/buckets")));
  assert.ok(calls.some((c) => c.url.endsWith("/accounts/acct-123/workers/scripts/pm-cdn")));
  assert.ok(calls.some((c) => c.url.endsWith("/accounts/acct-123/workers/domains")));
});

test("upsertDnsRecord creates missing record and patches existing record", async () => {
  let exists = false;
  const methods = [];
  const fetchImpl = async (url, init = {}) => {
    methods.push(`${init.method || "GET"} ${new URL(url).pathname}`);
    if (init.method === "GET" || !init.method) {
      return makeJsonResponse({
        success: true,
        result: exists ? [{ id: "rec-1", type: "A", name: "app.eli.gift", content: "1.2.3.4", proxied: true }] : [],
      });
    }
    if (init.method === "POST") {
      exists = true;
      return makeJsonResponse({ success: true, result: { id: "rec-1", ...JSON.parse(init.body) } });
    }
    if (init.method === "PATCH") {
      return makeJsonResponse({ success: true, result: { id: "rec-1", ...JSON.parse(init.body) } });
    }
    return makeJsonResponse({ success: false }, 500);
  };

  const creds = { authType: "api_token", token: "tok" };
  const created = await upsertDnsRecord("zone-eli", { type: "A", name: "app.eli.gift", content: DEFAULT_EDGE_IP }, { fetchImpl, creds });
  assert.equal(created.ok, true);
  assert.equal(created.action, "created");

  const updated = await upsertDnsRecord("zone-eli", { type: "A", name: "app.eli.gift", content: "91.199.82.175" }, { fetchImpl, creds });
  assert.equal(updated.ok, true);
  assert.equal(updated.action, "updated");
  assert.ok(methods.some((m) => m.startsWith("PATCH ")));
});

test("cutoverTunnelToDirectEdge creates A record before deleting .cfargotunnel.com CNAME", async () => {
  const ops = [];
  const fetchImpl = async (url, init = {}) => {
    const u = new URL(url);
    const m = init.method || "GET";
    ops.push(`${m} ${u.pathname}`);
    if (u.pathname === "/client/v4/zones") {
      return makeJsonResponse({ success: true, result: [{ id: "zone-eli", name: "eli.gift", status: "active" }] });
    }
    if (u.pathname === "/client/v4/zones/zone-eli/dns_records" && m === "GET") {
      const qType = u.searchParams.get("type");
      if (qType === "A") {
        return makeJsonResponse({ success: true, result: [] });
      }
      return makeJsonResponse({
        success: true,
        result: [{ id: "cname-1", type: "CNAME", name: "pm.eli.gift", content: "abc123.cfargotunnel.com", proxied: true }],
      });
    }
    if (u.pathname === "/client/v4/zones/zone-eli/dns_records" && m === "POST") {
      const body = JSON.parse(init.body);
      assert.equal(body.type, "A");
      assert.equal(body.content, DEFAULT_EDGE_IP);
      return makeJsonResponse({ success: true, result: { id: "a-1", ...body } });
    }
    if (u.pathname === "/client/v4/zones/zone-eli/dns_records/cname-1" && m === "DELETE") {
      return makeJsonResponse({ success: true, result: { id: "cname-1" } });
    }
    return makeJsonResponse({ success: false }, 404);
  };

  const creds = { authType: "api_token", token: "tok" };
  const res = await cutoverTunnelToDirectEdge({ hostname: "pm.eli.gift", fetchImpl, creds });
  assert.equal(res.ok, true);
  assert.equal(res.aRecordAction, "created");
  assert.equal(res.deletedCnames.length, 1);
  assert.equal(res.deletedCnames[0].ok, true);

  const postIdx = ops.findIndex((o) => o === "POST /client/v4/zones/zone-eli/dns_records");
  const delIdx = ops.findIndex((o) => o === "DELETE /client/v4/zones/zone-eli/dns_records/cname-1");
  assert.ok(postIdx !== -1 && delIdx !== -1 && postIdx < delIdx, "A record must be created before CNAME is deleted");
});

test("hw_cf_* MCP tools are registered and dry-run deploy executes cleanly", async () => {
  const names = new Set(HOLYWISP_TOOLS.map((t) => t.name));
  for (const required of ["hw_cf_deploy", "hw_cf_dns", "hw_cf_sync_creds", "hw_cf_cutover"]) {
    assert.ok(names.has(required), `missing tool ${required}`);
  }

  const res = await executeTool("hw_cf_deploy", {
    configPath: path.resolve("edge/pm-cdn/wrangler.toml"),
    dryRun: true,
  });
  assert.equal(res.data.ok, true);
  assert.equal(res.data.dryRun, true);
  assert.equal(res.data.name, "pm-cdn");
  assert.equal(res.data.liveAt, "https://pm.eli.gift/");
});
