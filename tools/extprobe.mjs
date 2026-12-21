#!/usr/bin/env node
/*
 * tools/extprobe.mjs - Shared Chrome extension runtime probe harness.
 *
 * Two layers:
 *   A. Real host layer (ground truth): holyWisp's C extension runtime via
 *      build-release/bench_ext_dnr --probe with plugins/hw-v8/target/release/libhw_v8.so
 *      attached. Gives: install, derived Chrome id, manifest permissions and
 *      host_permissions, DNR rule counts, and real hw_ext_match_url_ex verdicts
 *      for every requested URL. The V8 bridge logs its webRequest listener
 *      counts and extension console output to stderr when HW_EXT_CONSOLE=1,
 *      which this tool parses.
 *   B. Trace layer: the same shims.js + ext_shims.js holyWisp ships, evaluated
 *      in a Node vm (classic script or ES module) with the host bindings
 *      instrumented, so every chrome.storage key the extension reads or writes
 *      is recorded per area. This is the storage-key trace vendor workers need.
 *
 * Invocation:
 *   node tools/extprobe.mjs --bundle <dir>
 *   node tools/extprobe.mjs --bundle <dir> --host <hostname>
 *   node tools/extprobe.mjs --bundle <dir> --seed-managed key=json --seed-local key=json
 *   node tools/extprobe.mjs --bundle <dir> --seed-schema
 *   node tools/extprobe.mjs --bundle <dir> --json
 */

import { spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import vm from "node:vm";

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const REPO_ROOT = path.resolve(__dirname, "..");

const DEFAULT_BENCH_BIN = path.join(REPO_ROOT, "build-release", "bench_ext_dnr");
const DEFAULT_V8_SO = path.join(
  REPO_ROOT,
  "plugins",
  "hw-v8",
  "target",
  "release",
  "libhw_v8.so",
);
const SHIMS_JS_PATH = path.join(REPO_ROOT, "plugins", "hw-v8", "src", "shims.js");
const EXT_SHIMS_JS_PATH = path.join(REPO_ROOT, "plugins", "hw-v8", "src", "ext_shims.js");
const DEFAULT_CATALOG = "/home/dev/.cache/holt-ext-index/catalog.json";
const DEFAULT_URLS = ["https://porn.com/", "https://casino.com/", "https://example.com/"];
const AREA_NAMES = ["local", "sync", "session", "managed"];

function usage(exitCode = 0) {
  const msg = `Usage:
  node tools/extprobe.mjs --bundle <dir> [options]

Options:
  --bundle <dir>            Path to unpacked extension directory (required)
  --host <hostname>         Extra hostname to test (repeatable; adds https://<host>/)
  --url <url>               Extra full URL to test (repeatable)
  --seed-managed <k=json>   Seed chrome.storage.managed key (repeatable)
  --seed-local <k=json>     Seed chrome.storage.local key (repeatable)
  --seed-schema             Seed every chrome.storage.managed key declared in the
                            bundle's storage.managed_schema with its default or a
                            type-appropriate zero value
  --advance-ms <ms>         Advance the virtual chrome.alarms clock by ms after install
  --catalog <path>          Catalog JSON path (default: ${DEFAULT_CATALOG})
  --v8-so <path>            Path to libhw_v8.so (default: ${DEFAULT_V8_SO})
  --bench-bin <path>        Path to the bench_ext_dnr probe binary
  --no-vm                   Skip the Node vm trace layer
  --json                    Print machine-readable JSON only
  --help                    Show this help
`;
  process.stdout.write(msg);
  process.exit(exitCode);
}

function parseSeedArg(raw) {
  const eq = raw.indexOf("=");
  if (eq <= 0) throw new Error(`Invalid seed format (expected key=value): ${raw}`);
  const key = raw.slice(0, eq);
  const valRaw = raw.slice(eq + 1);
  try {
    JSON.parse(valRaw);
    return { key, valJson: valRaw };
  } catch {
    return { key, valJson: JSON.stringify(valRaw) };
  }
}

function parseArgs(argv) {
  const opts = {
    bundle: null,
    hosts: [],
    urls: [],
    seedManaged: [],
    seedLocal: [],
    seedSchema: false,
    advanceMs: 0,
    catalog: DEFAULT_CATALOG,
    v8So: DEFAULT_V8_SO,
    benchBin: DEFAULT_BENCH_BIN,
    noVm: false,
    json: false,
  };
  for (let i = 2; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--help" || a === "-h") usage(0);
    else if (a === "--bundle" && i + 1 < argv.length) opts.bundle = argv[++i];
    else if (a === "--host" && i + 1 < argv.length) opts.hosts.push(argv[++i]);
    else if (a === "--url" && i + 1 < argv.length) opts.urls.push(argv[++i]);
    else if (a === "--seed-managed" && i + 1 < argv.length)
      opts.seedManaged.push(parseSeedArg(argv[++i]));
    else if (a === "--seed-local" && i + 1 < argv.length)
      opts.seedLocal.push(parseSeedArg(argv[++i]));
    else if (a === "--seed-schema") opts.seedSchema = true;
    else if (a === "--advance-ms" && i + 1 < argv.length) opts.advanceMs = Number(argv[++i]) || 0;
    else if (a === "--catalog" && i + 1 < argv.length) opts.catalog = argv[++i];
    else if (a === "--v8-so" && i + 1 < argv.length) opts.v8So = argv[++i];
    else if (a === "--bench-bin" && i + 1 < argv.length) opts.benchBin = argv[++i];
    else if (a === "--no-vm") opts.noVm = true;
    else if (a === "--json") opts.json = true;
    else throw new Error(`Unknown argument: ${a}`);
  }
  if (!opts.bundle) usage(2);
  return opts;
}

function loadCatalogIndex(catalogPath) {
  const byFolder = new Map();
  const byId = new Map();
  if (!catalogPath || !fs.existsSync(catalogPath)) return { byFolder, byId };
  try {
    const data = JSON.parse(fs.readFileSync(catalogPath, "utf8"));
    const entries = Array.isArray(data)
      ? data
      : Array.isArray(data.entries)
        ? data.entries
        : Object.values(data.extensions || {});
    for (const entry of entries) {
      if (!entry || typeof entry !== "object") continue;
      const id = entry.id || entry.extensionId || entry.ext_id || null;
      const folder = entry.folder || entry.slug || entry.key || entry.name || null;
      if (id) byId.set(id, entry);
      if (folder) byFolder.set(folder, entry);
    }
  } catch {
    // Ignore an unreadable catalog.
  }
  return { byFolder, byId };
}

function buildTestUrls(hosts, urls) {
  const out = [...DEFAULT_URLS];
  const seen = new Set(out);
  for (const h of hosts) {
    const t = String(h).trim();
    if (!t) continue;
    const u = /^https?:\/\//i.test(t) ? t : `https://${t}/`;
    if (!seen.has(u)) {
      seen.add(u);
      out.push(u);
    }
  }
  for (const u of urls) {
    const t = String(u).trim();
    if (!t) continue;
    if (!seen.has(t)) {
      seen.add(t);
      out.push(t);
    }
  }
  return out;
}

function readManagedSchema(bundleDir) {
  const out = { rel: null, schema: null, keys: [] };
  try {
    const manifest = JSON.parse(fs.readFileSync(path.join(bundleDir, "manifest.json"), "utf8"));
    const rel = manifest.storage && manifest.storage.managed_schema;
    if (!rel) return out;
    const full = path.resolve(bundleDir, rel.replace(/^\/+/, ""));
    if (!full.startsWith(path.resolve(bundleDir) + path.sep)) return out;
    const schema = JSON.parse(fs.readFileSync(full, "utf8"));
    out.rel = rel;
    out.schema = schema;
    if (schema && schema.properties && typeof schema.properties === "object") {
      out.keys = Object.keys(schema.properties);
    }
  } catch {
    // Ignore a missing or broken schema.
  }
  return out;
}

function schemaZeroValue(prop) {
  if (!prop || typeof prop !== "object") return "";
  if (prop.default !== undefined) return JSON.stringify(prop.default);
  switch (prop.type) {
    case "boolean":
      return "false";
    case "integer":
    case "number":
      return "0";
    case "array":
      return "[]";
    case "object":
      return "{}";
    case "null":
      return "null";
    default:
      return "";
  }
}

function runNativeProbe(opts, testUrls, extraManagedSeeds) {
  const args = ["--probe", "--bundle", opts.bundle];
  if (opts.v8So && fs.existsSync(opts.v8So)) args.push("--v8-so", opts.v8So);
  for (const u of testUrls) args.push("--url", u);
  for (const s of opts.seedManaged) args.push("--seed-managed", s.key, s.valJson);
  for (const s of extraManagedSeeds) args.push("--seed-managed", s.key, s.valJson);
  for (const s of opts.seedLocal) args.push("--seed-local", s.key, s.valJson);
  if (opts.advanceMs > 0) args.push("--advance-ms", String(opts.advanceMs));

  const res = spawnSync(opts.benchBin, args, {
    encoding: "utf8",
    maxBuffer: 32 * 1024 * 1024,
    env: { ...process.env, HW_EXT_CONSOLE: "1" },
  });
  if (res.error) throw res.error;
  const stdout = res.stdout || "";
  const stderr = res.stderr || "";
  const jsonStart = stdout.indexOf("{");
  if (jsonStart < 0) {
    throw new Error(`probe produced no JSON (exit ${res.status}): ${stderr.slice(0, 400)}`);
  }
  return { result: JSON.parse(stdout.slice(jsonStart).trim()), stderr };
}

// Parse "[hw-ext:webrequest] blocking=N total=N" lines emitted by the real V8 bridge.
function parseHostListenerCounts(stderr) {
  const re = /\[hw-ext:webrequest\]\s+blocking=(\d+)\s+total=(\d+)/g;
  let blocking = 0;
  let total = 0;
  let m;
  let seen = false;
  while ((m = re.exec(stderr)) !== null) {
    seen = true;
    blocking = Math.max(blocking, Number(m[1]));
    total = Math.max(total, Number(m[2]));
  }
  return { seen, blocking, total };
}

function parseHostLogs(stderr) {
  const lines = stderr.split("\n").filter((l) => l.trim().length > 0);
  const errors = [];
  const warns = [];
  for (const l of lines) {
    if (/^\[hw-ext:error\]/.test(l)) errors.push(l.slice("[hw-ext:error]".length).trim());
    else if (/^\[hw-ext:warn\]/.test(l)) warns.push(l.slice("[hw-ext:warn]".length).trim());
  }
  return { errors: errors.slice(0, 20), warns: warns.slice(0, 20), lineCount: lines.length };
}

function safeReadBundleFile(rootDir, relPath) {
  const cleaned = String(relPath || "").replace(/^\/+/, "");
  if (!cleaned || cleaned.includes("\\")) return null;
  if (cleaned.split("/").includes("..")) return null;
  const resolvedRoot = path.resolve(rootDir);
  const full = path.resolve(resolvedRoot, cleaned);
  if (full !== resolvedRoot && !full.startsWith(resolvedRoot + path.sep)) return null;
  try {
    return fs.readFileSync(full);
  } catch {
    return null;
  }
}

function resolveModuleSpecifier(bundleDir, extId, specifier, referrerRel) {
  const stripped = String(specifier || "").split(/[?#]/, 1)[0];
  if (!stripped) return null;
  let rel = null;
  if (/^chrome-extension:\/\//i.test(stripped)) {
    rel = stripped.replace(/^chrome-extension:\/\/[^/]+\//i, "");
  } else if (stripped.startsWith("//")) {
    return null;
  } else if (/^[A-Za-z0-9+.-]+:/.test(stripped)) {
    return null;
  } else if (stripped.startsWith("/")) {
    rel = stripped.replace(/^\/+/, "");
  } else if (stripped.startsWith("./") || stripped.startsWith("../")) {
    rel = path.posix.normalize(path.posix.join(path.posix.dirname(referrerRel), stripped));
  } else {
    const dirRel = path.posix.normalize(path.posix.join(path.posix.dirname(referrerRel), stripped));
    const dirBytes = safeReadBundleFile(bundleDir, dirRel);
    if (dirBytes) return { rel: dirRel, bytes: dirBytes };
    rel = stripped;
  }
  const bytes = safeReadBundleFile(bundleDir, rel);
  return bytes ? { rel, bytes } : null;
}

async function evalEsModule(ctx, bundleDir, extId, rootRel, timeoutMs = 15000) {
  const cache = new Map();

  async function loadModule(rel, bytes) {
    if (cache.has(rel)) return cache.get(rel);
    const identifier = `chrome-extension://${extId}/${rel}`;
    const mod = new vm.SourceTextModule(bytes.toString("utf8"), {
      identifier,
      context: ctx,
      initializeImportMeta(meta) {
        meta.url = identifier;
      },
      importModuleDynamically: async (spec, script) => {
        const ident = script.identifier || identifier;
        const referrer = ident.includes(`/${extId}/`)
          ? ident.slice(ident.indexOf(`/${extId}/`) + extId.length + 2)
          : rel;
        const resolved = resolveModuleSpecifier(bundleDir, extId, spec, referrer);
        if (!resolved) throw new Error(`cannot resolve import ${spec} from ${referrer}`);
        return loadModule(resolved.rel, resolved.bytes);
      },
    });
    cache.set(rel, mod);
    return mod;
  }

  const rootBytes = safeReadBundleFile(bundleDir, rootRel);
  if (!rootBytes) throw new Error(`failed to read extension module ${rootRel}`);
  const root = await loadModule(rootRel, rootBytes);
  const linker = async (spec, referencingModule) => {
    const ident = referencingModule.identifier || `chrome-extension://${extId}/${rootRel}`;
    const referrer = ident.includes(`/${extId}/`)
      ? ident.slice(ident.indexOf(`/${extId}/`) + extId.length + 2)
      : rootRel;
    const resolved = resolveModuleSpecifier(bundleDir, extId, spec, referrer);
    if (!resolved) throw new Error(`cannot resolve import ${spec} from ${referrer}`);
    return loadModule(resolved.rel, resolved.bytes);
  };
  await root.link(linker);
  await Promise.race([
    root.evaluate(),
    new Promise((_, reject) =>
      setTimeout(() => reject(new Error("ES module evaluation timed out")), timeoutMs).unref(),
    ),
  ]);
  return root;
}

async function runVmTraceLayer(bundleDir, nativeResult, opts, testUrls) {
  const shimsSrc = fs.readFileSync(SHIMS_JS_PATH, "utf8");
  const extShimsSrc = fs.readFileSync(EXT_SHIMS_JS_PATH, "utf8");
  const manifestRaw = JSON.parse(fs.readFileSync(path.join(bundleDir, "manifest.json"), "utf8"));

  const stores = [new Map(), new Map(), new Map(), new Map()];
  for (const s of opts.seedLocal) stores[0].set(s.key, s.valJson);
  for (const s of opts.seedManaged) stores[3].set(s.key, s.valJson);

  const storageReads = { local: new Set(), sync: new Set(), session: new Set(), managed: new Set() };
  const storageWrites = { local: new Set(), sync: new Set(), session: new Set(), managed: new Set() };
  const storageReadAll = { local: false, sync: false, session: false, managed: false };
  const logs = [];
  const dnrAdded = [];
  const alarmsCreated = [];
  let vmBlocking = 0;
  let vmTotal = 0;

  const sandbox = {
    console: undefined,
    URL,
    URLSearchParams,
    Uint8Array,
    Int16Array,
    ArrayBuffer,
    DataView,
    TextEncoder,
    TextDecoder,
    queueMicrotask,
    __hw_log(level, msg) {
      if (logs.length < 300) logs.push({ level: String(level), msg: String(msg) });
    },
    __hw_ext_get_random_values(view) {
      if (!ArrayBuffer.isView(view)) {
        throw new TypeError("getRandomValues expects an ArrayBufferView");
      }
      const len = view.byteLength;
      if (len > 65536) {
        throw new RangeError("QuotaExceededError: getRandomValues byteLength exceeds 65536");
      }
      if (len > 0) {
        const bytes = new Uint8Array(view.buffer, view.byteOffset, len);
        crypto.randomFillSync(bytes);
      }
      return view;
    },
    __hw_ext_storage_get(areaId, key) {
      const areaName = AREA_NAMES[areaId] || "local";
      if (key === null || key === undefined) {
        storageReadAll[areaName] = true;
        const obj = {};
        for (const [k, v] of stores[areaId].entries()) obj[k] = v;
        return JSON.stringify(obj);
      }
      const k = String(key);
      storageReads[areaName].add(k);
      return stores[areaId].has(k) ? stores[areaId].get(k) : null;
    },
    __hw_ext_storage_set(areaId, key, valJson) {
      if (areaId === 3) return -1;
      const areaName = AREA_NAMES[areaId] || "local";
      const k = String(key);
      storageWrites[areaName].add(k);
      stores[areaId].set(k, String(valJson));
      return 0;
    },
    __hw_ext_storage_remove(areaId, key) {
      if (areaId === 3) return -1;
      stores[areaId].delete(String(key));
      return 0;
    },
    __hw_ext_storage_clear(areaId) {
      if (areaId === 3) return -1;
      stores[areaId].clear();
      return 0;
    },
    __hw_ext_dnr_add_rule(rawJson) {
      try {
        dnrAdded.push(JSON.parse(String(rawJson)));
      } catch {
        dnrAdded.push(String(rawJson));
      }
      return 0;
    },
    __hw_ext_dnr_remove_rule() {
      return 0;
    },
    __hw_ext_alarms_create(name, delay, period) {
      alarmsCreated.push({
        name: String(name),
        delay: Number(delay) || 0,
        period: Number(period) || 0,
      });
      return 0;
    },
    __hw_ext_alarms_clear() {
      return 0;
    },
    __hw_ext_read_resource(rel) {
      const buf = safeReadBundleFile(bundleDir, rel);
      return buf ? new Uint8Array(buf.buffer, buf.byteOffset, buf.byteLength) : null;
    },
    __hw_ext_webrequest_register(blocking, total) {
      vmBlocking = Number(blocking) || 0;
      vmTotal = Number(total) || 0;
    },
  };

  const ctx = vm.createContext(sandbox);
  vm.runInContext(shimsSrc, ctx, { filename: "<hw-v8:shims.js>", timeout: 5000 });

  const bgPath =
    nativeResult.service_worker ||
    (nativeResult.bg_scripts && nativeResult.bg_scripts[0]) ||
    "background.js";
  const isModule =
    Boolean(manifestRaw.background && manifestRaw.background.type === "module") ||
    /\/service[-_]?worker\.js$/i.test(bgPath);

  sandbox.__hw_ext_init_config = {
    id: nativeResult.id,
    backgroundPath: bgPath,
    nowMs: 0,
    manifest: {
      manifest_version: nativeResult.manifest_version,
      name: nativeResult.name,
      version: nativeResult.version,
      permissions: nativeResult.permissions || [],
      host_permissions: nativeResult.host_permissions || [],
      declarative_net_request:
        manifestRaw.declarative_net_request || manifestRaw.declarativeNetRequest || undefined,
    },
  };

  vm.runInContext(extShimsSrc, ctx, { filename: "<hw-v8:ext_shims.js>", timeout: 5000 });

  const entryScripts = [];
  if (nativeResult.service_worker) entryScripts.push(nativeResult.service_worker);
  else if (nativeResult.bg_scripts && nativeResult.bg_scripts.length > 0)
    entryScripts.push(...nativeResult.bg_scripts);

  let initError = null;
  let moduleMode = false;
  for (const rel of entryScripts) {
    const bytes = safeReadBundleFile(bundleDir, rel);
    if (!bytes) {
      initError = `failed to read extension script ${rel}`;
      break;
    }
    try {
      if (isModule && typeof vm.SourceTextModule === "function") {
        moduleMode = true;
        await evalEsModule(ctx, bundleDir, nativeResult.id, rel, 15000);
      } else {
        vm.runInContext(bytes.toString("utf8"), ctx, {
          filename: `chrome-extension://${nativeResult.id}/${rel}`,
          timeout: 20000,
        });
      }
    } catch (err) {
      initError = err && err.message ? `${err.name || "Error"}: ${err.message}` : String(err);
      break;
    }
  }

  const vmMatches = [];
  if (
    !initError &&
    (vmBlocking > 0 || nativeResult.has_webRequest) &&
    typeof sandbox.__hw_ext_dispatch_before_request === "function"
  ) {
    for (const u of testUrls) {
      try {
        const r = sandbox.__hw_ext_dispatch_before_request(u, "main_frame");
        vmMatches.push({
          url: u,
          action: (r && r.action) || "none",
          redirectUrl: (r && r.redirectUrl) || "",
        });
      } catch (err) {
        vmMatches.push({ url: u, action: "error", error: String(err) });
      }
    }
  }

  return {
    entryScripts,
    isModule,
    moduleMode,
    initError,
    vmBlocking,
    vmTotal,
    storageReads: {
      managed: [...storageReads.managed].sort(),
      local: [...storageReads.local].sort(),
      sync: [...storageReads.sync].sort(),
      session: [...storageReads.session].sort(),
    },
    storageReadAll,
    storageWrites: {
      managed: [...storageWrites.managed].sort(),
      local: [...storageWrites.local].sort(),
      sync: [...storageWrites.sync].sort(),
      session: [...storageWrites.session].sort(),
    },
    alarmsCreated,
    dnrAddedCount: dnrAdded.length,
    vmMatches,
    logsCount: logs.length,
    errorLogs: logs.filter((l) => l.level === "error").slice(0, 10),
  };
}

function collectJsFiles(rootDir, maxFiles = 120, maxTotalBytes = 16 * 1024 * 1024) {
  const files = [];
  let totalBytes = 0;
  function walk(dir) {
    if (files.length >= maxFiles || totalBytes >= maxTotalBytes) return;
    let entries;
    try {
      entries = fs.readdirSync(dir, { withFileTypes: true });
    } catch {
      return;
    }
    for (const ent of entries) {
      if (files.length >= maxFiles || totalBytes >= maxTotalBytes) break;
      const full = path.join(dir, ent.name);
      if (ent.isDirectory()) {
        if (ent.name === "_metadata" || ent.name === "_locales" || ent.name === "node_modules") continue;
        walk(full);
      } else if (ent.isFile() && /\.(?:m?js|cjs)$/i.test(ent.name)) {
        try {
          const st = fs.statSync(full);
          if (st.size > 4 * 1024 * 1024) continue;
          totalBytes += st.size;
          files.push(full);
        } catch {
          // Ignore unreadable files.
        }
      }
    }
  }
  walk(rootDir);
  return files;
}

function scanStorageAndSignals(bundleDir, entryScripts) {
  const managedKeys = new Set();
  const localKeys = new Set();
  const syncKeys = new Set();
  const sessionKeys = new Set();
  const signals = {
    usesManagedStorage: false,
    usesEnterpriseDeviceAttrs: false,
    usesIdentityEmail: false,
    usesWebRequestBlockingInCode: false,
    usesWebNavigation: false,
    usesDnrDynamic: false,
  };

  const files = new Set();
  for (const rel of entryScripts || []) {
    const full = path.resolve(bundleDir, rel.replace(/^\/+/, ""));
    if (fs.existsSync(full)) files.add(full);
  }
  for (const f of collectJsFiles(bundleDir)) files.add(f);

  const areaBuckets = {
    managed: managedKeys,
    local: localKeys,
    sync: syncKeys,
    session: sessionKeys,
  };

  for (const f of files) {
    let src;
    try {
      src = fs.readFileSync(f, "utf8");
    } catch {
      continue;
    }
    if (/storage\.managed/.test(src)) signals.usesManagedStorage = true;
    if (/enterprise\.deviceAttributes/.test(src)) signals.usesEnterpriseDeviceAttrs = true;
    if (/identity\.getProfileUserInfo/.test(src)) signals.usesIdentityEmail = true;
    if (/webRequest\.onBeforeRequest\.addListener/.test(src)) signals.usesWebRequestBlockingInCode = true;
    if (/webNavigation\.on(?:BeforeNavigate|Committed|Completed)\.addListener/.test(src)) {
      signals.usesWebNavigation = true;
    }
    if (/declarativeNetRequest\.update(?:Dynamic|Session)Rules/.test(src)) {
      signals.usesDnrDynamic = true;
    }

    const reGet =
      /storage\.(managed|local|sync|session)\.get\(\s*(?:"([^"\\]{1,64})"|'([^'\\]{1,64})'|\[([^\]]{1,400})\]|\{([^}]{1,400})\})/g;
    let m;
    while ((m = reGet.exec(src)) !== null) {
      const bucket = areaBuckets[m[1]];
      if (m[2]) bucket.add(m[2]);
      else if (m[3]) bucket.add(m[3]);
      else if (m[4]) {
        const itemRe = /["']([^"'\\]{1,64})["']/g;
        let im;
        while ((im = itemRe.exec(m[4])) !== null) bucket.add(im[1]);
      } else if (m[5]) {
        const keyRe = /(?:["']([^"'\\]{1,64})["']|([A-Za-z_$][A-Za-z0-9_$]{0,63}))\s*:/g;
        let km;
        while ((km = keyRe.exec(m[5])) !== null) bucket.add(km[1] || km[2]);
      }
    }
  }

  const schema = readManagedSchema(bundleDir);
  for (const k of schema.keys) managedKeys.add(k);

  return {
    managedSchemaKeys: schema.keys.slice().sort(),
    managedSchemaRel: schema.rel,
    staticKeys: {
      managed: [...managedKeys].sort(),
      local: [...localKeys].sort(),
      sync: [...syncKeys].sort(),
      session: [...sessionKeys].sort(),
    },
    signals,
  };
}

function classifyVerdict(nativeResult, hostCounts, hostLogs, staticScan) {
  const anyBlocked = (nativeResult.matches || []).some(
    (m) => m.action === "block" || m.action === "redirect",
  );
  if (anyBlocked) {
    return {
      producesVerdictOutOfBox: true,
      needsTenantState: false,
      reason: "Produced a block/redirect verdict with no extra seeding.",
    };
  }
  if (!nativeResult.can_block_webRequest && nativeResult.static_rule_count === 0) {
    const mechanisms = [];
    if (staticScan.signals.usesWebNavigation) mechanisms.push("webNavigation/tabs");
    if (staticScan.signals.usesDnrDynamic) mechanisms.push("dynamic DNR");
    if (nativeResult.has_webRequest) mechanisms.push("non-blocking webRequest");
    return {
      producesVerdictOutOfBox: false,
      needsTenantState: true,
      reason:
        "No webRequest and no webRequestBlocking permission" +
        (mechanisms.length ? ` (uses ${mechanisms.join(", ")})` : "") +
        ", and no static DNR rule: this extension cannot block a URL through the extension runtime.",
    };
  }
  if (hostCounts.seen && hostCounts.blocking > 0) {
    return {
      producesVerdictOutOfBox: false,
      needsTenantState: true,
      reason: `Registered ${hostCounts.blocking} blocking webRequest listener(s) but returned action=none for the test URLs: the verdict depends on tenant policy or a backend rules fetch.`,
    };
  }
  if (hostLogs.errors.length > 0) {
    return {
      producesVerdictOutOfBox: false,
      needsTenantState: true,
      reason: `Background entrypoint raised an error in the V8 host (${hostLogs.errors[0].slice(0, 160)}), so no listener registered.`,
    };
  }
  if (nativeResult.v8_init_err) {
    return {
      producesVerdictOutOfBox: false,
      needsTenantState: true,
      reason: `V8 init failed: ${nativeResult.v8_init_err.slice(0, 160)}`,
    };
  }
  return {
    producesVerdictOutOfBox: false,
    needsTenantState: true,
    reason:
      "Declared webRequest and webRequestBlocking but registered 0 blocking listeners on cold start: the listener registration is gated on tenant state (managed storage policy, identity, or a backend policy fetch).",
  };
}

function formatHumanReport(report) {
  const L = [];
  L.push(`=== extprobe: ${report.bundleName} ===`);
  L.push(`Bundle dir       : ${report.bundleDir}`);
  L.push(`Extension ID     : ${report.id} (${report.idSource})`);
  if (report.catalogId) {
    L.push(`Catalog ID       : ${report.catalogId} (${report.catalogMatch ? "MATCH" : "MISMATCH"})`);
  }
  L.push(
    `Manifest         : MV${report.manifest_version}, name=${JSON.stringify(report.name)}, version=${report.version}`,
  );
  L.push(
    `Entrypoint       : ${report.entryScripts.join(", ") || "(none)"}${report.isEsModule ? " [ES module]" : ""}`,
  );
  L.push(
    `V8 host          : attached=${report.v8_attached}${report.v8_init_err ? ` init_err=${report.v8_init_err}` : ""}`,
  );
  L.push(
    `webRequest cap   : webRequest=${report.has_webRequest}, webRequestBlocking=${report.has_webRequestBlocking} => can_block=${report.can_block_webRequest}`,
  );
  L.push(`Permissions (${report.permissions.length}) : ${report.permissions.join(", ") || "(none)"}`);
  L.push(
    `Host perms (${report.host_permissions.length})  : ${report.host_permissions.join(", ") || "(none)"}`,
  );
  L.push(
    `DNR rules        : static=${report.static_rule_count}, dynamic=${report.dynamic_rule_count}, session=${report.session_rule_count}`,
  );
  L.push(
    `Blocking listeners: ${report.webrequestBlockingCount} blocking / ${report.webrequestTotalCount} total (source: ${report.listenerCountSource})`,
  );
  L.push(`URL verdicts (hw_ext_match_url_ex):`);
  for (const m of report.matches) {
    const extra = m.redirect_url ? ` -> ${m.redirect_url}` : "";
    const rule = m.rule_id ? ` [rule=${m.rule_id} prio=${m.priority}]` : "";
    L.push(`  ${m.url.padEnd(30)} => ${m.action}${extra}${rule}`);
  }
  if (report.hostErrors.length > 0) {
    L.push(`Host errors (${report.hostErrors.length}):`);
    for (const e of report.hostErrors.slice(0, 6)) L.push(`  ${e.slice(0, 180)}`);
  }
  L.push(`Storage keys read at runtime (Node vm trace):`);
  let anyRead = false;
  for (const area of AREA_NAMES) {
    const keys = report.storageReads[area];
    const readAll = report.storageReadAll[area];
    if (keys.length > 0 || readAll) {
      anyRead = true;
      L.push(`  ${area.padEnd(8)}: ${readAll ? "[get(all)] " : ""}${keys.join(", ") || "(all)"}`);
    }
  }
  if (!anyRead) L.push("  (none observed)");
  if (report.managedSchemaKeys.length > 0) {
    L.push(
      `Managed schema   : ${report.managedSchemaRel} -> ${report.managedSchemaKeys.join(", ")}`,
    );
  }
  L.push(`Storage keys from a static scan of the bundle:`);
  let anyStatic = false;
  for (const area of AREA_NAMES) {
    const keys = report.staticStorageKeys[area];
    if (keys.length > 0) {
      anyStatic = true;
      const shown = keys.slice(0, 25).join(", ");
      L.push(`  ${area.padEnd(8)}: ${shown}${keys.length > 25 ? ` (+${keys.length - 25} more)` : ""}`);
    }
  }
  if (!anyStatic) L.push("  (none observed)");
  L.push(`Tenant verdict   : needs_tenant_state=${report.verdict.needsTenantState}`);
  L.push(`                   ${report.verdict.reason}`);
  return L.join("\n") + "\n";
}

async function main() {
  const opts = parseArgs(process.argv);
  const bundleDir = path.resolve(opts.bundle);
  const manifestPath = path.join(bundleDir, "manifest.json");
  if (!fs.existsSync(manifestPath)) {
    throw new Error(`manifest.json not found in ${bundleDir}`);
  }
  const manifestRaw = JSON.parse(fs.readFileSync(manifestPath, "utf8"));
  const isEsModule = Boolean(manifestRaw.background && manifestRaw.background.type === "module");
  if (
    !opts.noVm &&
    isEsModule &&
    typeof vm.SourceTextModule !== "function" &&
    !process.env.EXTPROBE_NO_VM_MODULES_REEXEC
  ) {
    const reexecEnv = { ...process.env, EXTPROBE_NO_VM_MODULES_REEXEC: "1" };
    const baseArgs = [...process.execArgv, __filename, ...process.argv.slice(2)];
    let r = spawnSync(
      process.execPath,
      ["--experimental-vm-modules", "--disable-warning=ExperimentalWarning", ...baseArgs],
      { stdio: "inherit", env: reexecEnv },
    );
    if (r.status === 9) {
      r = spawnSync(process.execPath, ["--experimental-vm-modules", ...baseArgs], {
        stdio: "inherit",
        env: reexecEnv,
      });
    }
    if (!r.error && r.status !== null && r.status !== 9) {
      process.exit(r.status);
    }
  }

  const schemaInfo = readManagedSchema(bundleDir);

  const extraManagedSeeds = [];
  if (opts.seedSchema && schemaInfo.schema && schemaInfo.schema.properties) {
    for (const [k, prop] of Object.entries(schemaInfo.schema.properties)) {
      if (opts.seedManaged.some((s) => s.key === k)) continue;
      extraManagedSeeds.push({ key: k, valJson: schemaZeroValue(prop) });
    }
  }

  const testUrls = buildTestUrls(opts.hosts, opts.urls);
  const { result: nativeResult, stderr } = runNativeProbe(opts, testUrls, extraManagedSeeds);
  if (!nativeResult.ok) {
    throw new Error(`native install failed: ${nativeResult.error}`);
  }

  const hostCounts = parseHostListenerCounts(stderr);
  const hostLogs = parseHostLogs(stderr);

  let vmResult = {
    entryScripts: nativeResult.service_worker ? [nativeResult.service_worker] : [],
    isModule: false,
    moduleMode: false,
    initError: null,
    vmBlocking: 0,
    vmTotal: 0,
    storageReads: { managed: [], local: [], sync: [], session: [] },
    storageReadAll: { managed: false, local: false, sync: false, session: false },
    storageWrites: { managed: [], local: [], sync: [], session: [] },
    alarmsCreated: [],
    dnrAddedCount: 0,
    vmMatches: [],
    logsCount: 0,
    errorLogs: [],
  };
  if (!opts.noVm) {
    try {
      vmResult = await runVmTraceLayer(bundleDir, nativeResult, opts, testUrls);
    } catch (err) {
      vmResult.initError = err && err.message ? String(err.message) : String(err);
    }
  }

  const staticScan = scanStorageAndSignals(bundleDir, vmResult.entryScripts);
  const catalog = loadCatalogIndex(opts.catalog);
  const bundleName = path.basename(bundleDir);
  const catEntry = catalog.byFolder.get(bundleName) || catalog.byId.get(nativeResult.id) || null;
  const catalogId = catEntry ? catEntry.id || catEntry.extensionId || null : null;

  const useHostCounts = hostCounts.seen;
  const listenerCountSource = useHostCounts
    ? "libhw_v8.so"
    : vmResult.vmBlocking > 0 || vmResult.vmTotal > 0
      ? "node-vm"
      : "none";

  const verdict = classifyVerdict(nativeResult, hostCounts, hostLogs, staticScan);

  const report = {
    bundleName,
    bundleDir,
    id: nativeResult.id,
    idSource: manifestRaw.key ? "manifest.key" : "path-fallback",
    catalogId,
    catalogMatch: catalogId ? catalogId === nativeResult.id : null,
    name: nativeResult.name,
    version: nativeResult.version,
    manifest_version: nativeResult.manifest_version,
    entryScripts: vmResult.entryScripts,
    isEsModule: vmResult.isModule,
    v8_attached: nativeResult.v8_attached,
    v8_init_err: nativeResult.v8_init_err || "",
    shimInitError: vmResult.initError,
    has_webRequest: nativeResult.has_webRequest,
    has_webRequestBlocking: nativeResult.has_webRequestBlocking,
    can_block_webRequest: nativeResult.can_block_webRequest,
    permissions: nativeResult.permissions,
    host_permissions: nativeResult.host_permissions,
    static_rule_count: nativeResult.static_rule_count,
    dynamic_rule_count: nativeResult.dynamic_rule_count,
    session_rule_count: nativeResult.session_rule_count,
    alarms_fired: nativeResult.alarms_fired,
    webrequestBlockingCount: useHostCounts ? hostCounts.blocking : vmResult.vmBlocking,
    webrequestTotalCount: useHostCounts ? hostCounts.total : vmResult.vmTotal,
    listenerCountSource,
    hostErrors: hostLogs.errors,
    hostWarnings: hostLogs.warns,
    matches: nativeResult.matches,
    storageReads: vmResult.storageReads,
    storageReadAll: vmResult.storageReadAll,
    storageWrites: vmResult.storageWrites,
    managedSchemaKeys: staticScan.managedSchemaKeys,
    managedSchemaRel: staticScan.managedSchemaRel,
    staticStorageKeys: staticScan.staticKeys,
    signals: staticScan.signals,
    seededManagedKeys: [
      ...opts.seedManaged.map((s) => s.key),
      ...extraManagedSeeds.map((s) => s.key),
    ],
    verdict,
  };

  if (opts.json) {
    process.stdout.write(JSON.stringify(report, null, 2) + "\n");
  } else {
    process.stdout.write(formatHumanReport(report));
  }
}

// Extension background code evaluated in the Node vm can throw async errors.
process.on("unhandledRejection", () => {});
process.on("uncaughtException", (err) => {
  process.stderr.write(`extprobe error: ${err && err.message ? err.message : String(err)}\n`);
  process.exit(1);
});

main().catch((err) => {
  process.stderr.write(`extprobe error: ${err && err.message ? err.message : String(err)}\n`);
  process.exit(1);
});