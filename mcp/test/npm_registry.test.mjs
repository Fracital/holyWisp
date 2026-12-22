import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { handleRequest, parseRangeHeader, validateTarballPath } from "../../edge/pm-cdn/worker.ts";
import {
  DEFAULT_NPM_REGISTRY,
  fetchPackageInfo,
  formatNightlyVersion,
  NPMJS_REGISTRY,
  npmLogin,
  npmLogout,
  npmWhoami,
  parseNpmrc,
  parsePackageRegistrySpec,
  publishPackage,
  readNpmAuthToken,
  removeNpmrcAuth,
  renderRegistryBrowseTable,
  resolveNpmAuth,
  syncConsumers,
  writeNpmrcAuth,
} from "../lib/npm_registry.mjs";
import { executeTool, HOLYWISP_TOOLS } from "../server.mjs";

const VALID_HEX = "ab".repeat(64);
const VALID_PATH = `/sha512/ab/ab/${VALID_HEX}.tgz`;
const VALID_KEY = `sha512/ab/ab/${VALID_HEX}.tgz`;

function createMockR2(files) {
  return {
    async head(key) {
      const data = files.get(key);
      if (!data) return null;
      return { size: data.byteLength, httpEtag: `"etag-${key.slice(-8)}"` };
    },
    async get(key, options) {
      const data = files.get(key);
      if (!data) return null;
      const slice = options?.range
        ? data.subarray(options.range.offset, options.range.offset + options.range.length)
        : data;
      const body = new ReadableStream({
        start(controller) {
          controller.enqueue(slice);
          controller.close();
        },
      });
      return { size: data.byteLength, httpEtag: `"etag-${key.slice(-8)}"`, body };
    },
  };
}

function makeJsonResponse(body, status = 200) {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "Content-Type": "application/json" },
  });
}

test("worker validateTarballPath rejects private, traversal, encoded slashes, and non-sha512 paths", () => {
  const denied403 = [
    "https://pm.eli.gift/_private/secret.tgz",
    "https://pm.eli.gift/_private",
    "https://pm.eli.gift/sha512/ab/ab/../cd.tgz",
    "https://pm.eli.gift/sha512/ab%2fab/" + VALID_HEX + ".tgz",
    "https://pm.eli.gift/sha512/ab/%2e%2e/" + VALID_HEX + ".tgz",
    "https://pm.eli.gift/sha512/ab\\ab/" + VALID_HEX + ".tgz",
  ];
  for (const url of denied403) {
    const res = validateTarballPath(url);
    assert.equal(res.ok, false, `expected deny for ${url}`);
    assert.equal(res.status, 403, `expected 403 for ${url}`);
  }

  const denied404 = [
    "https://pm.eli.gift/",
    "https://pm.eli.gift/-/v1/catalog",
    "https://pm.eli.gift/holywisp",
    "https://pm.eli.gift/sha512/ab/cd/nothex.tgz",
    "https://pm.eli.gift/sha512/a/cd/" + VALID_HEX + ".tgz",
  ];
  for (const url of denied404) {
    const res = validateTarballPath(url);
    assert.equal(res.ok, false, `expected deny for ${url}`);
    assert.equal(res.status, 404, `expected 404 for ${url}`);
  }

  const ok = validateTarballPath(`https://pm.eli.gift${VALID_PATH}`);
  assert.deepEqual(ok, { ok: true, key: VALID_KEY });
});

test("worker parseRangeHeader handles byte ranges and unsatisfiable bounds", () => {
  assert.deepEqual(parseRangeHeader("bytes=0-9", 100), { start: 0, end: 9, offset: 0, length: 10 });
  assert.deepEqual(parseRangeHeader("bytes=90-", 100), { start: 90, end: 99, offset: 90, length: 10 });
  assert.deepEqual(parseRangeHeader("bytes=-16", 100), { start: 84, end: 99, offset: 84, length: 16 });
  assert.equal(parseRangeHeader("bytes=100-120", 100), "unsatisfiable");
  assert.equal(parseRangeHeader("bytes=50-10", 100), "unsatisfiable");
  assert.equal(parseRangeHeader("items=0-1", 100), null);
});

test("worker handleRequest enforces security headers and serves 200/206/403/404/405/416", async () => {
  const payload = new TextEncoder().encode("0123456789abcdefghijklmnopqrstuvwxyz");
  const env = { PM_TARBALLS: createMockR2(new Map([[VALID_KEY, payload]])) };

  const privRes = await handleRequest(new Request("https://pm.eli.gift/_private/foo.tgz"), env);
  assert.equal(privRes.status, 403);
  assert.equal(privRes.headers.get("Cache-Control"), "no-store");

  const missRes = await handleRequest(new Request("https://pm.eli.gift/other/path"), env);
  assert.equal(missRes.status, 404);
  assert.equal(missRes.headers.get("Cache-Control"), "no-store");

  const postRes = await handleRequest(new Request(`https://pm.eli.gift${VALID_PATH}`, { method: "POST" }), env);
  assert.equal(postRes.status, 405);

  const fullRes = await handleRequest(new Request(`https://pm.eli.gift${VALID_PATH}`), env);
  assert.equal(fullRes.status, 200);
  assert.equal(fullRes.headers.get("Cache-Control"), "public, max-age=31536000, immutable");
  assert.equal(fullRes.headers.get("X-Content-Type-Options"), "nosniff");
  assert.equal(fullRes.headers.get("Referrer-Policy"), "no-referrer");
  assert.equal(fullRes.headers.get("Accept-Ranges"), "bytes");
  assert.equal(await fullRes.text(), "0123456789abcdefghijklmnopqrstuvwxyz");

  const rangeRes = await handleRequest(
    new Request(`https://pm.eli.gift${VALID_PATH}`, { headers: { Range: "bytes=10-15" } }),
    env,
  );
  assert.equal(rangeRes.status, 206);
  assert.equal(rangeRes.headers.get("Content-Range"), `bytes 10-15/${payload.byteLength}`);
  assert.equal(rangeRes.headers.get("Cache-Control"), "public, max-age=31536000, immutable");
  assert.equal(await rangeRes.text(), "abcdef");

  const badRange = await handleRequest(
    new Request(`https://pm.eli.gift${VALID_PATH}`, { headers: { Range: "bytes=999-1000" } }),
    env,
  );
  assert.equal(badRange.status, 416);

  const auditRes = await handleRequest(new Request("https://pm.eli.gift/-/v1/audit"), env);
  assert.equal(auditRes.status, 403);
  assert.equal(auditRes.headers.get("Cache-Control"), "no-store");
});

test("worker proxies public metadata with URL rewriting and auto-warms R2 on tarball miss", async () => {
  const stored = new Map();
  const r2 = {
    async head(key) {
      const data = stored.get(key);
      return data ? { size: data.byteLength } : null;
    },
    async get(key) {
      const data = stored.get(key);
      if (!data) return null;
      return { size: data.byteLength, body: data };
    },
    async put(key, value) {
      if (value && typeof value.getReader === "function") {
        const reader = value.getReader();
        const chunks = [];
        while (true) {
          const { done, value: chunk } = await reader.read();
          if (done) break;
          chunks.push(chunk);
        }
        const total = chunks.reduce((acc, c) => acc + c.byteLength, 0);
        const merged = new Uint8Array(total);
        let offset = 0;
        for (const c of chunks) {
          merged.set(c, offset);
          offset += c.byteLength;
        }
        stored.set(key, merged);
      } else {
        stored.set(key, new Uint8Array(value));
      }
    },
  };

  const origFetch = globalThis.fetch;
  globalThis.fetch = async (url) => {
    const u = String(url);
    if (u === "https://pm.int.eli.gift/holywisp") {
      return new Response(
        JSON.stringify({
          name: "holywisp",
          versions: {
            "1.0.0": { dist: { tarball: `https://pm.int.eli.gift${VALID_PATH}` } },
          },
        }),
        { status: 200, headers: { "Content-Type": "application/json" } },
      );
    }
    if (u === `https://pm.int.eli.gift${VALID_PATH}`) {
      return new Response("tarball-bytes", {
        status: 200,
        headers: { "Content-Type": "application/gzip" },
      });
    }
    return new Response("nope", { status: 404 });
  };

  const waitPromises = [];
  const ctx = { waitUntil: (p) => waitPromises.push(p) };
  const env = { PM_TARBALLS: r2, ORIGIN_URL: "https://pm.int.eli.gift" };

  try {
    const pkgRes = await handleRequest(new Request("https://pm.eli.gift/holywisp"), env, ctx);
    assert.equal(pkgRes.status, 200);
    assert.equal(pkgRes.headers.get("Cache-Control"), "public, max-age=30, stale-while-revalidate=300");
    assert.equal(pkgRes.headers.get("X-Content-Type-Options"), "nosniff");
    const pkgJson = await pkgRes.json();
    assert.equal(pkgJson.versions["1.0.0"].dist.tarball, `https://pm.eli.gift${VALID_PATH}`);

    const tgzRes = await handleRequest(new Request(`https://pm.eli.gift${VALID_PATH}`), env, ctx);
    assert.equal(tgzRes.status, 200);
    assert.equal(tgzRes.headers.get("Cache-Control"), "public, max-age=31536000, immutable");
    assert.equal(await tgzRes.text(), "tarball-bytes");
    await Promise.all(waitPromises);
    assert.ok(stored.has(VALID_KEY), "R2 should be auto-warmed on first tarball miss");
    assert.equal(new TextDecoder().decode(stored.get(VALID_KEY)), "tarball-bytes");
  } finally {
    globalThis.fetch = origFetch;
  }
});

test("readNpmAuthToken reads HW_NPM_TOKEN then ~/.npmrc then ~/.hnpmrc", () => {
  assert.equal(readNpmAuthToken({ env: { HW_NPM_TOKEN: "env-tok" }, homeDir: "/nonexistent" }), "env-tok");

  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-npmrc-"));
  try {
    fs.writeFileSync(path.join(tmp, ".npmrc"), "//pm.eli.gift/:_authToken=npmrc-tok\n", "utf8");
    assert.equal(
      readNpmAuthToken({ env: {}, homeDir: tmp, registry: DEFAULT_NPM_REGISTRY }),
      "npmrc-tok",
    );

    fs.rmSync(path.join(tmp, ".npmrc"));
    fs.writeFileSync(path.join(tmp, ".hnpmrc"), "token=hnpmrc-tok\n", "utf8");
    assert.equal(
      readNpmAuthToken({ env: {}, homeDir: tmp, registry: DEFAULT_NPM_REGISTRY }),
      "hnpmrc-tok",
    );
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("renderRegistryBrowseTable formats packages, badges, sizes, and dates", () => {
  const table = renderRegistryBrowseTable(
    {
      packages: [
        {
          name: "holywisp",
          latest: "1.2.3",
          nightly: "1.2.4-nightly.20261220.g1a2b",
          verified: true,
          size: 4096,
          updated: "2026-12-20T00:00:00Z",
        },
        {
          name: "@scope/unverified",
          latest: "0.1.0",
          verified: false,
          size: 512,
          updated: "2026-12-19T12:00:00Z",
        },
      ],
    },
    { width: 100, color: false },
  );

  assert.match(table, /PACKAGE/);
  assert.match(table, /holywisp/);
  assert.match(table, /1\.2\.3/);
  assert.match(table, /\[VERIFIED\]/);
  assert.match(table, /(\d+[smhd]|2026-12-20)/);
  assert.match(table, /@scope\/unverified/);
});

test("formatNightlyVersion replaces prior nightly suffix", () => {
  const v = formatNightlyVersion("2.0.0-nightly.202601010000.gdeadbe", {
    date: new Date("2026-12-20T01:23:00Z"),
    sha: "abc1234",
  });
  assert.equal(v, "2.0.0-nightly.202612200123.gabc1234");
});

test("syncConsumers dry-run reports updates without modifying package.json", async () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-sync-"));
  try {
    const repoA = path.join(tmp, "repoA");
    fs.mkdirSync(repoA);
    const pkgPath = path.join(repoA, "package.json");
    const original = JSON.stringify({ name: "repo-a", dependencies: { holywisp: "^1.0.0", lodash: "^4.17.21" } }, null, 2);
    fs.writeFileSync(pkgPath, original, "utf8");

    const fetchImpl = async () =>
      makeJsonResponse({
        packages: [{ name: "holywisp", latest: "1.2.3", nightly: "1.2.4-nightly.1" }],
      });

    const res = await syncConsumers({
      registry: DEFAULT_NPM_REGISTRY,
      roots: [repoA, path.join(tmp, "missing")],
      dryRun: true,
      apply: false,
      fetchImpl,
    });

    assert.equal(res.ok, true);
    assert.equal(res.dryRun, true);
    assert.equal(res.totalUpdates, 1);
    assert.equal(res.projects[0].updates[0].package, "holywisp");
    assert.equal(res.projects[0].updates[0].from, "^1.0.0");
    assert.equal(res.projects[0].updates[0].to, "1.2.3");
    assert.equal(res.projects[1].exists, false);
    assert.equal(fs.readFileSync(pkgPath, "utf8"), original);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("hw_npm_* MCP tools are registered and execute cleanly with mocked fetch", async () => {
  const names = new Set(HOLYWISP_TOOLS.map((t) => t.name));
  for (const required of ["hw_npm_browse", "hw_npm_info", "hw_npm_search", "hw_npm_publish", "hw_npm_sync"]) {
    assert.ok(names.has(required), `missing tool ${required}`);
  }

  const fetchImpl = async (url) => {
    if (url.includes("/-/v1/catalog")) {
      return makeJsonResponse({
        packages: [{ name: "holywisp", latest: "1.2.3", nightly: "1.2.4-nightly.1", verified: true, size: 2048 }],
      });
    }
    if (url.includes("/-/v1/search")) {
      return makeJsonResponse({ total: 1, objects: [{ package: { name: "holywisp", version: "1.2.3" } }] });
    }
    if (url.endsWith("/holywisp")) {
      return makeJsonResponse({ name: "holywisp", "dist-tags": { latest: "1.2.3" } });
    }
    return makeJsonResponse({ error: "not found" }, 404);
  };

  const browse = await executeTool("hw_npm_browse", { width: 96 }, { fetchImpl });
  assert.equal(browse.data.ok, true);
  assert.match(browse.data.formatted, /\[VERIFIED\]/);

  const info = await executeTool("hw_npm_info", { name: "holywisp" }, { fetchImpl });
  assert.equal(info.data.ok, true);
  assert.equal(info.data.package.name, "holywisp");

  const search = await executeTool("hw_npm_search", { query: "holywisp" }, { fetchImpl });
  assert.equal(search.data.ok, true);
  assert.equal(search.data.objects.length, 1);

  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-pub-"));
  try {
    fs.writeFileSync(path.join(tmp, "package.json"), JSON.stringify({ name: "demo-pkg", version: "0.5.0" }), "utf8");
    const pub = await executeTool("hw_npm_publish", { dir: tmp, dryRun: true }, { fetchImpl });
    assert.equal(pub.data.ok, true);
    assert.equal(pub.data.dryRun, true);
    assert.match(pub.data.version, /^0\.5\.0-nightly\.\d{12}\.g/);

    const sync = await executeTool("hw_npm_sync", { roots: [tmp], dryRun: true }, { fetchImpl });
    assert.equal(sync.data.ok, true);
    assert.equal(sync.data.totalUpdates, 0);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("parseNpmrc and resolveNpmAuth isolate per-host tokens, expand env vars, and support basic/scoped registries", () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-npmrc-full-"));
  try {
    const passB64 = Buffer.from("s3cr3t!", "utf8").toString("base64");
    fs.writeFileSync(
      path.join(tmp, ".npmrc"),
      [
        "@sysce:registry=https://pm.eli.gift/",
        "//pm.eli.gift/:_authToken=pm-only-tok",
        "//registry.npmjs.org/:_authToken=${NPM_TOKEN}",
        "//custom.reg.local/:username=vida",
        `//custom.reg.local/:_password=${passB64}`,
        "//custom.reg.local/:always-auth=true",
      ].join("\n") + "\n",
      "utf8",
    );

    const parsed = parseNpmrc(fs.readFileSync(path.join(tmp, ".npmrc"), "utf8"), { NPM_TOKEN: "npmjs-env-tok" });
    assert.equal(parsed.scopedRegistries["@sysce"], "https://pm.eli.gift");

    const pmAuth = resolveNpmAuth({ env: { NPM_TOKEN: "npmjs-env-tok" }, homeDir: tmp, registry: DEFAULT_NPM_REGISTRY });
    assert.equal(pmAuth.authType, "bearer");
    assert.equal(pmAuth.token, "pm-only-tok");

    const npmjsAuth = resolveNpmAuth({ env: { NPM_TOKEN: "npmjs-env-tok" }, homeDir: tmp, registry: NPMJS_REGISTRY });
    assert.equal(npmjsAuth.authType, "bearer");
    assert.equal(npmjsAuth.token, "npmjs-env-tok");

    // Without NPM_TOKEN, pm.eli.gift's scoped token must NOT leak to registry.npmjs.org.
    const npmjsNoLeak = resolveNpmAuth({ env: { HW_NPM_TOKEN: "pm-secret" }, homeDir: tmp, registry: NPMJS_REGISTRY });
    assert.equal(npmjsNoLeak.authType, "none");
    assert.equal(npmjsNoLeak.token, null);

    // OIDC trusted publishing detection on registry.npmjs.org.
    const oidcAuth = resolveNpmAuth({
      env: { ACTIONS_ID_TOKEN_REQUEST_URL: "https://oidc.example", ACTIONS_ID_TOKEN_REQUEST_TOKEN: "oidc-jwt" },
      homeDir: tmp,
      registry: NPMJS_REGISTRY,
    });
    assert.equal(oidcAuth.authType, "oidc");

    // Username + base64 _password resolves to Basic auth.
    const customAuth = resolveNpmAuth({ env: {}, homeDir: tmp, registry: "https://custom.reg.local" });
    assert.equal(customAuth.authType, "basic");
    assert.equal(customAuth.alwaysAuth, true);
    assert.equal(customAuth.headerValue, `Basic ${Buffer.from("vida:s3cr3t!").toString("base64")}`);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("publishPackage dual-publishes to pm.eli.gift and registry.npmjs.org with per-registry auth, npm-otp, and partial failure reporting", async () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-dual-pub-"));
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "hw-dual-home-"));
  try {
    fs.writeFileSync(path.join(tmp, "package.json"), JSON.stringify({ name: "@sysce/demo", version: "1.2.3" }), "utf8");
    fs.writeFileSync(
      path.join(home, ".npmrc"),
      "//pm.eli.gift/:_authToken=pm-tok\n//registry.npmjs.org/:_authToken=npmjs-tok\n",
      "utf8",
    );

    const calls = [];
    const fetchImpl = async (url, init) => {
      calls.push({ url, method: init?.method, headers: init?.headers || {} });
      if (url.startsWith("https://pm.eli.gift/")) {
        return new Response(JSON.stringify({ ok: true, id: "@sysce/demo" }), { status: 201 });
      }
      if (url.startsWith("https://registry.npmjs.org/")) {
        return new Response(JSON.stringify({ error: "one-time password required" }), { status: 401 });
      }
      return new Response("not found", { status: 404 });
    };

    const res = await publishPackage({
      dir: tmp,
      alsoNpmjs: true,
      otp: "123456",
      nightly: false,
      tag: "latest",
      env: {},
      homeDir: home,
      fetchImpl,
    });

    assert.equal(res.ok, false);
    assert.equal(res.results.length, 2);
    assert.equal(res.results[0].registry, "https://pm.eli.gift");
    assert.equal(res.results[0].ok, true);
    assert.equal(res.results[1].registry, "https://registry.npmjs.org");
    assert.equal(res.results[1].ok, false);
    assert.equal(res.results[1].otpRequired, true);
    assert.equal(calls[0].headers.Authorization, "Bearer pm-tok");
    assert.equal(calls[1].headers.Authorization, "Bearer npmjs-tok");
    assert.equal(calls[1].headers["npm-otp"], "123456");
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
    fs.rmSync(home, { recursive: true, force: true });
  }
});

test("401 with www-authenticate: otp header sets otpRequired and NPM_CONFIG_USERCONFIG + npmLogout work", async () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-otp-hdr-"));
  const rcFile = path.join(tmp, "custom.npmrc");
  try {
    fs.writeFileSync(path.join(tmp, "package.json"), JSON.stringify({ name: "otp-demo", version: "1.0.0" }), "utf8");
    fs.writeFileSync(
      rcFile,
      "# comment ignored\n//pm.eli.gift/:_authToken=pm-keep\n//registry.npmjs.org/:_authToken=npm-otp-tok\n",
      "utf8",
    );
    const env = { NPM_CONFIG_USERCONFIG: rcFile };
    const fetchImpl = async () =>
      new Response(JSON.stringify({ error: "unauthorized" }), {
        status: 401,
        headers: { "Content-Type": "application/json", "www-authenticate": "otp" },
      });

    const pub = await publishPackage({
      dir: tmp,
      registry: NPMJS_REGISTRY,
      nightly: false,
      env,
      homeDir: "/nonexistent",
      fetchImpl,
    });
    assert.equal(pub.ok, false);
    assert.equal(pub.results[0].otpRequired, true);
    assert.equal(pub.results[0].wwwAuthenticate, "otp");

    const deleted = [];
    const logoutFetch = async (url, init) => {
      deleted.push({ url, method: init?.method });
      return new Response(JSON.stringify({ ok: true }), { status: 200 });
    };
    const out = await npmLogout({ registry: NPMJS_REGISTRY, env, homeDir: "/nonexistent", fetchImpl: logoutFetch });
    assert.equal(out.ok, true);
    assert.equal(out.remoteRevoked, true);
    assert.equal(deleted[0].method, "DELETE");
    assert.match(deleted[0].url, /\/-\/user\/token\/npm-otp-tok$/);
    const left = fs.readFileSync(rcFile, "utf8");
    assert.match(left, /\/\/pm\.eli\.gift\/:_authToken=pm-keep/);
    assert.doesNotMatch(left, /npm-otp-tok/);
    assert.equal(fs.statSync(rcFile).mode & 0o777, 0o600);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("npmLogin, writeNpmrcAuth, npmWhoami, removeNpmrcAuth, and @npmjs.org shorthand work end to end", async () => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "hw-login-home-"));
  try {
    const fetchImpl = async (url, init) => {
      if (url === "https://registry.npmjs.org/-/whoami") {
        if (init?.headers?.Authorization === "Bearer good-npmjs-tok") {
          return new Response(JSON.stringify({ username: "vida" }), { status: 200 });
        }
        return new Response(JSON.stringify({ error: "unauthorized" }), { status: 401 });
      }
      if (url === "https://registry.npmjs.org/express") {
        return new Response(JSON.stringify({ name: "express", "dist-tags": { latest: "5.0.0" } }), { status: 200 });
      }
      return new Response("not found", { status: 404 });
    };

    const login = await npmLogin({ registry: "npmjs", token: "good-npmjs-tok", homeDir: home, fetchImpl });
    assert.equal(login.ok, true);
    assert.equal(login.username, "vida");
    assert.equal(login.persisted, true);

    const mode = fs.statSync(path.join(home, ".npmrc")).mode & 0o777;
    assert.equal(mode, 0o600);

    const who = await npmWhoami({ registry: "npmjs", env: {}, homeDir: home, fetchImpl });
    assert.equal(who.ok, true);
    assert.equal(who.username, "vida");

    const spec = parsePackageRegistrySpec("express@npmjs.org");
    assert.equal(spec.name, "express");
    assert.equal(spec.registry, "https://registry.npmjs.org");

    const info = await fetchPackageInfo("express@npmjs.org", { env: {}, homeDir: home, fetchImpl });
    assert.equal(info.ok, true);
    assert.equal(info.registry, "https://registry.npmjs.org");
    assert.equal(info.package.name, "express");

    const rem = removeNpmrcAuth({ registry: "npmjs", homeDir: home });
    assert.equal(rem.ok, true);
    assert.equal(rem.removed, 1);

    const whoAfter = await npmWhoami({ registry: "npmjs", env: {}, homeDir: home, fetchImpl });
    assert.equal(whoAfter.ok, false);
  } finally {
    fs.rmSync(home, { recursive: true, force: true });
  }
});

test("publishPackage explicit token delegates to native C11 binary with isolated per-registry env", async () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-exp-tok-"));
  try {
    fs.writeFileSync(path.join(tmp, "package.json"), JSON.stringify({ name: "@sysce/demo", version: "1.0.0" }), "utf8");

    const seen = [];
    const execFn = (bin, argv, opts) => {
      if (bin !== "/fake/holywisp") return "deadbee";
      seen.push({ bin, argv, env: opts.env });
      return JSON.stringify({
        ok: true,
        name: "@sysce/demo",
        version: "1.0.0",
        results: [{ ok: true, status: 200, registry: argv[argv.indexOf("--registry") + 1] }],
      });
    };

    const resNpmjs = await publishPackage({
      dir: tmp,
      registry: NPMJS_REGISTRY,
      token: "tok-npmjs",
      nightly: false,
      tag: "latest",
      env: { HW_NPM_TOKEN: "must-not-leak" },
      nativeBin: "/fake/holywisp",
      execFn,
    });
    assert.equal(resNpmjs.ok, true);
    assert.equal(resNpmjs.engine, "c11");
    assert.equal(seen[0].env.NPM_TOKEN, "tok-npmjs");
    assert.equal(seen[0].env.HW_NPM_TOKEN, undefined);

    const resPm = await publishPackage({
      dir: tmp,
      registry: DEFAULT_NPM_REGISTRY,
      token: "tok-pm",
      nightly: false,
      tag: "latest",
      env: { NPM_TOKEN: "must-not-leak" },
      nativeBin: "/fake/holywisp",
      execFn,
    });
    assert.equal(resPm.ok, true);
    assert.equal(resPm.engine, "c11");
    assert.equal(seen[1].env.HW_NPM_TOKEN, "tok-pm");
    assert.equal(seen[1].env.NPM_TOKEN, undefined);

    const resDual = await publishPackage({
      dir: tmp,
      alsoNpmjs: true,
      token: "shared-tok",
      nightly: false,
      nativeBin: "/fake/holywisp",
      execFn,
    });
    assert.equal(resDual.ok, false);
    assert.match(resDual.error, /explicit token cannot be shared across multiple registries/);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("hw_npm_info and fetchPackageInfo handle unversioned, versioned, scoped, and missing version vs missing package", async () => {
  const seenUrls = [];
  const fetchImpl = async (url) => {
    seenUrls.push(url);
    if (url === "https://pm.eli.gift/js2wasm") {
      return makeJsonResponse({
        name: "js2wasm",
        visibility: "public",
        "dist-tags": { latest: "0.1.0" },
        versions: {
          "0.1.0": {
            name: "js2wasm",
            version: "0.1.0",
            dist: {
              integrity: "sha512-test",
              tarball: "https://pm.eli.gift/sha512/ab/cd/test.tgz",
              size: 476674,
            },
          },
        },
      });
    }
    if (url === "https://pm.eli.gift/@sysce%2Festrogen") {
      return makeJsonResponse({
        name: "@sysce/estrogen",
        visibility: "public",
        "dist-tags": { latest: "0.5.9" },
        versions: {
          "0.5.9": { name: "@sysce/estrogen", version: "0.5.9" },
        },
      });
    }
    return makeJsonResponse({ error: "not found" }, 404);
  };

  const unversioned = await executeTool("hw_npm_info", { name: "js2wasm" }, { fetchImpl });
  assert.equal(unversioned.data.ok, true);
  assert.equal(unversioned.data.name, "js2wasm");
  assert.equal(unversioned.data.package["dist-tags"].latest, "0.1.0");
  assert.equal(unversioned.data.package.versions["0.1.0"].dist.size, 476674);

  const atVersion = await executeTool("hw_npm_info", { name: "js2wasm@0.1.0" }, { fetchImpl });
  assert.equal(atVersion.data.ok, true);
  assert.equal(atVersion.data.name, "js2wasm");
  assert.equal(atVersion.data.version, "0.1.0");
  assert.equal(atVersion.data.versionInfo.dist.size, 476674);

  const optVersion = await executeTool("hw_npm_info", { name: "js2wasm", version: "latest" }, { fetchImpl });
  assert.equal(optVersion.data.ok, true);
  assert.equal(optVersion.data.version, "0.1.0");

  const scopedVersion = await fetchPackageInfo("@sysce/estrogen@0.5.9", { env: {}, fetchImpl });
  assert.equal(scopedVersion.ok, true);
  assert.equal(scopedVersion.name, "@sysce/estrogen");
  assert.equal(scopedVersion.version, "0.5.9");

  const missingVer = await executeTool("hw_npm_info", { name: "js2wasm@9.9.9" }, { fetchImpl });
  assert.equal(missingVer.data.ok, false);
  assert.equal(missingVer.data.status, 404);
  assert.equal(missingVer.data.name, "js2wasm");
  assert.equal(missingVer.data.version, "9.9.9");
  assert.match(missingVer.data.error, /Version 9\.9\.9 not found for package js2wasm/);

  const missingPkg = await executeTool("hw_npm_info", { name: "this-package-does-not-exist-xyz" }, { fetchImpl });
  assert.equal(missingPkg.data.ok, false);
  assert.equal(missingPkg.data.status, 404);
  assert.equal(missingPkg.data.name, "this-package-does-not-exist-xyz");
  assert.equal(missingPkg.data.error, "not found");

  assert.ok(!seenUrls.some((u) => u.includes("%40")), "must not send @version in packument URL path");
});
