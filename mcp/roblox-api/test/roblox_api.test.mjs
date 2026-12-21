import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { describe, it } from "node:test";
import {
  DEFAULT_CACHE_DIR,
  LEGACY_APIS,
  getClassReflection,
  getEnumInfo,
  loadApiDump,
  searchApi,
} from "../lib/api_dump.mjs";
import { parseEngineApiSurface, scanScriptCompatibility } from "../lib/compat.mjs";
import { lookupRobloxWiki, parseCreatorDocsHtml, parseMediaWikiSections } from "../lib/wiki.mjs";
import {
  ROBLOX_API_TOOLS,
  createRobloxApiRuntime,
  executeRobloxApiTool,
  handleRobloxApiRpcMessage,
} from "../server.mjs";
import { HOLYWISP_TOOLS, executeTool } from "../../server.mjs";

let sharedIndex = null;

async function getLiveIndex() {
  if (!sharedIndex) {
    sharedIndex = await loadApiDump({ cacheDir: DEFAULT_CACHE_DIR });
  }
  return sharedIndex;
}

describe("Roblox API-Dump live fetch, cache, and reflection", () => {
  it("fetches and parses real API-Dump.json with >500 classes and >300 enums", async () => {
    const idx = await getLiveIndex();
    assert.ok(idx.classCount > 500, `Expected >500 classes, got ${idx.classCount}`);
    assert.ok(idx.enumCount > 300, `Expected >300 enums, got ${idx.enumCount}`);
    assert.ok(fs.existsSync(idx.cachePath), "Expected API-Dump.json to be cached on disk");
  });

  it("reflects BasePart, Workspace, and Players with superclass chains and members", async () => {
    const idx = await getLiveIndex();

    const basePart = getClassReflection(idx, "BasePart", { includeInherited: true, includeDeprecated: true });
    assert.equal(basePart.ok, true);
    assert.equal(basePart.name, "BasePart");
    assert.ok(basePart.superclassChain.includes("PVInstance"));
    assert.ok(basePart.superclassChain.includes("Instance"));
    assert.ok(basePart.properties.some((p) => p.name === "Anchored"));
    assert.ok(basePart.properties.some((p) => p.name === "CFrame"));
    assert.ok(basePart.events.some((e) => e.name === "Touched"));
    assert.ok(basePart.methods.some((m) => m.name === "FindFirstChild" && m.inheritedFrom === "Instance"));

    const ownOnly = getClassReflection(idx, "BasePart", { includeInherited: false, includeDeprecated: false });
    assert.equal(ownOnly.ok, true);
    assert.ok(!ownOnly.methods.some((m) => m.inheritedFrom));
    assert.ok(ownOnly.properties.every((p) => !p.deprecated));

    const ws = getClassReflection(idx, "Workspace");
    assert.equal(ws.ok, true);
    assert.ok(ws.properties.some((p) => p.name === "Gravity"));
    assert.ok(ws.legacyNotes.some((n) => n.name === "FilteringEnabled"));

    const players = getClassReflection(idx, "Players");
    assert.equal(players.ok, true);
    assert.ok(players.events.some((e) => e.name === "PlayerAdded"));
    assert.ok(players.methods.some((m) => m.name === "GetPlayers"));
  });

  it("resolves 2006-2026 legacy/deprecated APIs (HopperBin, Hint, LoadLibrary, BodyVelocity, ypcall)", async () => {
    const idx = await getLiveIndex();
    assert.ok(LEGACY_APIS.length >= 30);

    const hopper = getClassReflection(idx, "HopperBin");
    assert.equal(hopper.ok, true);
    assert.equal(hopper.name, "HopperBin");
    assert.ok(hopper.legacyNotes.some((n) => n.name === "HopperBin" && n.replacement === "Tool"));

    const hint = getClassReflection(idx, "Hint");
    assert.equal(hint.ok, true);
    assert.equal(hint.name, "Hint");
    assert.ok(hint.legacyNotes.some((n) => n.name === "Hint"));

    const loadLib = getClassReflection(idx, "LoadLibrary");
    assert.equal(loadLib.ok, true);
    assert.equal(loadLib.legacyOnly, true);
    assert.equal(loadLib.name, "LoadLibrary");

    const legacySearch = searchApi(idx, "LoadLibrary", { kind: "legacy" });
    assert.equal(legacySearch.ok, true);
    assert.ok(legacySearch.results.some((r) => r.name === "LoadLibrary" && r.status === "removed"));

    const ypSearch = searchApi(idx, "ypcall", { kind: "all" });
    assert.equal(ypSearch.ok, true);
    assert.ok(ypSearch.results.some((r) => r.name === "ypcall" && r.replacement === "pcall"));
  });

  it("searches across classes, members, enums, and legacy APIs", async () => {
    const idx = await getLiveIndex();

    const res = searchApi(idx, "BodyVelocity", { kind: "all", limit: 15 });
    assert.equal(res.ok, true);
    assert.ok(res.results.some((r) => r.name === "BodyVelocity" && r.kind === "class"));
    assert.ok(res.results.some((r) => r.name === "BodyVelocity" && r.kind === "legacy"));

    const enumRes = getEnumInfo(idx, "Material");
    assert.equal(enumRes.ok, true);
    assert.equal(enumRes.qualifiedName, "Enum.Material");
    assert.ok(enumRes.itemCount > 15);
    assert.ok(enumRes.items.some((it) => it.name === "Plastic"));
    assert.ok(enumRes.items.some((it) => it.name === "Neon"));

    const prefixed = getEnumInfo(idx, "Enum.PartType");
    assert.equal(prefixed.ok, true);
    assert.equal(prefixed.name, "PartType");
  });
});

describe("Roblox Wiki & Creator Docs lookup", () => {
  it("parses Creator Docs HTML and MediaWiki sections cleanly", () => {
    const html = `
      <html>
        <head>
          <title>BasePart | Documentation - Roblox Creator Hub</title>
          <meta name="description" content="BasePart is an abstract base class for in-world objects." />
        </head>
        <body>
          <main>
            <h1>BasePart</h1>
            <p>BasePart is an abstract base class for in-world objects that render and are physically simulated.</p>
            <h2>Properties</h2>
            <p>Anchored determines whether the part is immovable by physics.</p>
          </main>
        </body>
      </html>
    `;
    const parsed = parseCreatorDocsHtml(html, "https://create.roblox.com/docs/reference/engine/classes/BasePart");
    assert.equal(parsed.source, "creator-docs");
    assert.match(parsed.title, /BasePart/);
    assert.match(parsed.summary, /abstract base class/);
    assert.ok(parsed.sections.length >= 2);

    const mw = parseMediaWikiSections(
      "HopperBin is a classic Roblox object.\n\n== History ==\nIntroduced in 2006 and deprecated in favor of Tool.\n\n== BinType ==\nSupports Grab, Clone, Hammer."
    );
    assert.equal(mw.length, 3);
    assert.equal(mw[1].heading, "History");
    assert.match(mw[1].content, /2006/);
  });

  it("combines mocked Fandom Wiki + Creator Docs + live API-Dump context with disk caching", async () => {
    const idx = await getLiveIndex();
    const tmpCache = fs.mkdtempSync(path.join(os.tmpdir(), "hw-rbx-wiki-test-"));
    let fetchCalls = 0;
    const mockFetch = async (url) => {
      fetchCalls++;
      if (url.includes("create.roblox.com")) {
        return {
          ok: true,
          text: async () =>
            "<html><head><title>HopperBin | Roblox</title><meta name='description' content='Deprecated HopperBin class.'/></head><body><main><h1>HopperBin</h1><p>HopperBin was replaced by Tool in modern Roblox experiences.</p></main></body></html>",
        };
      }
      if (url.includes("roblox.fandom.com")) {
        return {
          ok: true,
          json: async () => ({
            query: {
              pages: {
                1234: {
                  title: "HopperBin",
                  fullurl: "https://roblox.fandom.com/wiki/HopperBin",
                  extract: "HopperBin is a deprecated class from 2006.\n\n== Usage ==\nUsed in classic games.",
                },
              },
            },
          }),
        };
      }
      return { ok: false, status: 404, text: async () => "" };
    };

    try {
      const first = await lookupRobloxWiki("HopperBin", {
        source: "auto",
        index: idx,
        cacheDir: tmpCache,
        fetchImpl: mockFetch,
      });
      assert.equal(first.ok, true);
      assert.equal(first.cached, false);
      assert.ok(first.articles.some((a) => a.source === "creator-docs"));
      assert.ok(first.apiContext && first.apiContext.name === "HopperBin");
      const callsAfterFirst = fetchCalls;

      const second = await lookupRobloxWiki("HopperBin", {
        source: "auto",
        index: idx,
        cacheDir: tmpCache,
        fetchImpl: mockFetch,
      });
      assert.equal(second.ok, true);
      assert.equal(second.cached, true);
      assert.equal(fetchCalls, callsAfterFirst, "Second lookup should hit local disk cache");
    } finally {
      fs.rmSync(tmpCache, { recursive: true, force: true });
    }
  });
});

describe("Luau script compatibility diff against src/engine/luau_roblox_api.c", () => {
  it("parses src/engine/luau_roblox_api.c and flags missing & legacy APIs accurately", async () => {
    const idx = await getLiveIndex();
    const surface = parseEngineApiSurface();
    assert.equal(surface.loaded, true);
    assert.ok(surface.globals.has("Vector3"));
    assert.ok(surface.globals.has("Instance"));
    assert.ok(surface.services.has("RunService"));
    assert.ok(surface.services.has("TweenService"));
    assert.ok(surface.methods.has("FindFirstChild"));

    const sampleScript = `
      -- Classic + modern mixed Roblox script
      local Players = game:GetService("Players")
      local RunService = game:GetService("RunService")
      local DataStoreService = game:GetService("DataStoreService")
      local RbxUtility = LoadLibrary("RbxUtility")

      local part = Instance.new("Part", workspace)
      part.Position = Vector3.new(0, 10, 0)
      part.Material = Enum.Material.Neon
      part.Anchored = true

      local bin = Instance.new("HopperBin")
      local bv = Instance.new("BodyVelocity", part)
      local model = Instance.new("Model", workspace)
      model:SetPrimaryPartCFrame(CFrame.new(0, 5, 0))

      ypcall(function()
        for _, c in ipairs(workspace:children()) do
          if c:IsA("BasePart") then
            c:remove()
          end
        end
      end)

      RunService.Heartbeat:Connect(function(dt)
        task.spawn(function()
          part.CFrame = part.CFrame * CFrame.Angles(0, dt, 0)
        end)
      end)
    `;

    const diff = scanScriptCompatibility(sampleScript, { index: idx, engineSurface: surface });
    assert.equal(diff.ok, true);
    assert.equal(diff.summary.engineSourceLoaded, true);

    // Supported in luau_roblox_api.c
    assert.ok(diff.supportedInEngine.services.includes("RunService"));
    assert.ok(diff.supportedInEngine.classes.includes("Part"));
    assert.ok(diff.supportedInEngine.classes.includes("BasePart"));
    assert.ok(diff.supportedInEngine.methods.includes("Connect"));
    assert.ok(diff.supportedInEngine.methods.includes("IsA"));
    assert.ok(diff.supportedInEngine.datatypeMembers.includes("Vector3.new"));
    assert.ok(diff.supportedInEngine.datatypeMembers.includes("task.spawn"));

    // Missing in luau_roblox_api.c
    assert.ok(diff.missingInEngine.services.some((s) => s.name === "Players"));
    assert.ok(diff.missingInEngine.services.some((s) => s.name === "DataStoreService"));
    assert.ok(diff.missingInEngine.classes.some((c) => c.name === "HopperBin"));
    assert.ok(diff.missingInEngine.classes.some((c) => c.name === "BodyVelocity"));
    assert.ok(diff.missingInEngine.classes.some((c) => c.name === "Model"));
    assert.ok(diff.missingInEngine.globals.some((g) => g.name === "LoadLibrary"));
    assert.ok(diff.missingInEngine.globals.some((g) => g.name === "ypcall"));
    assert.ok(diff.missingInEngine.enums.some((e) => e.name === "Enum.Material.Neon" && e.inApiDump === true));

    // Legacy / deprecated flagged
    assert.ok(diff.deprecatedOrLegacy.some((l) => l.name === "LoadLibrary"));
    assert.ok(diff.deprecatedOrLegacy.some((l) => l.name === "HopperBin"));
    assert.ok(diff.deprecatedOrLegacy.some((l) => l.name === "ypcall"));
    assert.ok(diff.deprecatedOrLegacy.some((l) => l.name === "SetPrimaryPartCFrame"));
    assert.ok(diff.deprecatedOrLegacy.some((l) => l.name === "children"));
    assert.ok(diff.deprecatedOrLegacy.some((l) => l.name === "remove"));
  });
});

describe("MCP server JSON-RPC protocol & mcp/server.mjs routing", () => {
  it("exposes 5 roblox_api_* tools and handles initialize/tools/list/tools/call", async () => {
    assert.equal(ROBLOX_API_TOOLS.length, 5);
    const names = ROBLOX_API_TOOLS.map((t) => t.name);
    assert.deepEqual(names, [
      "roblox_api_class",
      "roblox_api_search",
      "roblox_api_enum",
      "roblox_api_wiki",
      "roblox_api_compat_diff",
    ]);

    const idx = await getLiveIndex();
    const runtime = createRobloxApiRuntime({ apiIndex: idx });

    const initResp = await handleRobloxApiRpcMessage({ jsonrpc: "2.0", id: 1, method: "initialize" }, runtime);
    assert.equal(initResp.result.serverInfo.name, "holywisp-roblox-api-mcp");

    const listResp = await handleRobloxApiRpcMessage({ jsonrpc: "2.0", id: 2, method: "tools/list" }, runtime);
    assert.equal(listResp.result.tools.length, 5);

    const callResp = await handleRobloxApiRpcMessage(
      {
        jsonrpc: "2.0",
        id: 3,
        method: "tools/call",
        params: { name: "roblox_api_enum", arguments: { name: "Material" } },
      },
      runtime
    );
    assert.equal(callResp.result.isError, false);
    const parsed = JSON.parse(callResp.result.content[0].text);
    assert.equal(parsed.name, "Material");
  });

  it("routes roblox_api_* through mcp/server.mjs while preserving HOLYWISP_TOOLS.length === 59", async () => {
    assert.equal(HOLYWISP_TOOLS.length, 59);
    const idx = await getLiveIndex();
    const out = await executeTool(
      "roblox_api_class",
      { name: "BasePart", includeInherited: false },
      { robloxApiRuntime: createRobloxApiRuntime({ apiIndex: idx }) }
    );
    assert.equal(out.data.ok, true);
    assert.equal(out.data.name, "BasePart");
  });
});
