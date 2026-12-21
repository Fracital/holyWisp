/**
 * Static Lua/Luau Roblox API compatibility scanner.
 * Scans a script for Roblox services, classes, methods, properties, globals,
 * enums, datatypes, and legacy 2006-2026 APIs, and cross-references them against
 * API-Dump.json and holyWisp's src/engine/luau_roblox_api.c.
 */
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { LEGACY_APIS } from "./api_dump.mjs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
export const DEFAULT_ENGINE_API_C_PATH = path.resolve(__dirname, "../../../src/engine/luau_roblox_api.c");

const KNOWN_ROBLOX_GLOBALS = new Set([
  "game",
  "Game",
  "workspace",
  "Workspace",
  "script",
  "shared",
  "_G",
  "Instance",
  "Vector3",
  "Vector2",
  "Vector3int16",
  "Vector2int16",
  "CFrame",
  "Color3",
  "BrickColor",
  "UDim2",
  "UDim",
  "Rect",
  "Ray",
  "Region3",
  "Region3int16",
  "RaycastParams",
  "OverlapParams",
  "TweenInfo",
  "NumberSequence",
  "NumberSequenceKeypoint",
  "ColorSequence",
  "ColorSequenceKeypoint",
  "NumberRange",
  "PhysicalProperties",
  "Faces",
  "Axes",
  "Random",
  "DateTime",
  "Font",
  "PathWaypoint",
  "Enum",
  "task",
  "wait",
  "spawn",
  "delay",
  "tick",
  "time",
  "elapsedTime",
  "typeof",
  "warn",
  "ypcall",
  "LoadLibrary",
  "settings",
  "UserSettings",
  "version",
  "Version",
  "stats",
  "Stats",
  "PluginManager",
  "printidentity",
  "DebuggerManager",
]);

const KNOWN_ROBLOX_DATATYPES = new Set([
  "Vector3",
  "Vector2",
  "Vector3int16",
  "Vector2int16",
  "CFrame",
  "Color3",
  "BrickColor",
  "UDim2",
  "UDim",
  "Rect",
  "Ray",
  "Region3",
  "Region3int16",
  "RaycastParams",
  "OverlapParams",
  "TweenInfo",
  "NumberSequence",
  "NumberSequenceKeypoint",
  "ColorSequence",
  "ColorSequenceKeypoint",
  "NumberRange",
  "PhysicalProperties",
  "Faces",
  "Axes",
  "Random",
  "DateTime",
  "Font",
  "PathWaypoint",
  "Instance",
]);

const KNOWN_ROBLOX_SERVICES = new Set([
  "Workspace",
  "Players",
  "Lighting",
  "ReplicatedFirst",
  "ReplicatedStorage",
  "ServerScriptService",
  "ServerStorage",
  "StarterGui",
  "StarterPack",
  "StarterPlayer",
  "Teams",
  "SoundService",
  "Chat",
  "TextChatService",
  "RunService",
  "TweenService",
  "UserInputService",
  "ContextActionService",
  "GuiService",
  "HttpService",
  "DataStoreService",
  "MemoryStoreService",
  "MessagingService",
  "MarketplaceService",
  "BadgeService",
  "GamePassService",
  "PointsService",
  "TeleportService",
  "CollectionService",
  "PhysicsService",
  "PathfindingService",
  "ProximityPromptService",
  "Debris",
  "InsertService",
  "ContentProvider",
  "LocalizationService",
  "PolicyService",
  "SocialService",
  "GroupService",
  "VoiceChatService",
  "AvatarEditorService",
  "VRService",
  "HapticService",
  "Stats",
  "LogService",
  "TestService",
  "ChangeHistoryService",
  "Selection",
  "StudioService",
  "AssetService",
  "KeyframeSequenceProvider",
  "AnimationClipProvider",
]);

/**
 * Dynamically parse src/engine/luau_roblox_api.c to extract every Roblox global,
 * service, class, method, property, signal, and datatype member currently implemented.
 */
export function parseEngineApiSurface(cSourcePath = DEFAULT_ENGINE_API_C_PATH) {
  const surface = {
    sourcePath: cSourcePath,
    loaded: false,
    globals: new Set(),
    services: new Set(),
    classes: new Set(),
    methods: new Set(),
    properties: new Set(),
    signals: new Set(),
    datatypeMembers: new Map(), // e.g. "Vector3" -> Set(["new", "zero", "one", "X", ...])
  };

  let src;
  try {
    src = fs.readFileSync(cSourcePath, "utf8");
    surface.loaded = true;
  } catch {
    return surface;
  }

  const addDtMember = (dt, mem) => {
    if (!surface.datatypeMembers.has(dt)) surface.datatypeMembers.set(dt, new Set());
    surface.datatypeMembers.get(dt).add(mem);
  };

  // 1. Globals: hw_luau_vm_set_global(vm, "Name", ...)
  for (const m of src.matchAll(/hw_luau_vm_set_global\s*\(\s*vm\s*,\s*"([^"]+)"/g)) {
    surface.globals.add(m[1]);
  }

  // 2. Services: hw_luau_table_set_str(vm, rc->services, "ServiceName", ...)
  for (const m of src.matchAll(/hw_luau_table_set_str\s*\(\s*vm\s*,\s*rc->services\s*,\s*"([^"]+)"/g)) {
    surface.services.add(m[1]);
    surface.classes.add(m[1]);
  }

  // 3. Classes recognized in make_instance / inst_isa_fn / make_instance calls
  for (const m of src.matchAll(/strcmp\s*\(\s*(?:cls_name|want|have)\s*,\s*"([A-Z][A-Za-z0-9]+)"\s*\)\s*==\s*0/g)) {
    surface.classes.add(m[1]);
  }
  for (const m of src.matchAll(/make_instance\s*\(\s*vm\s*,\s*"([A-Z][A-Za-z0-9]+)"/g)) {
    surface.classes.add(m[1]);
  }

  // 4. Instance, Signal, Connection, Tween methods
  const methodTableRegexes = [
    /hw_luau_table_set_str\s*\(\s*vm\s*,\s*rc->inst_methods\s*,\s*"([^"]+)"/g,
    /hw_luau_table_set_str\s*\(\s*vm\s*,\s*sig_methods\s*,\s*"([^"]+)"/g,
    /hw_luau_table_set_str\s*\(\s*vm\s*,\s*conn_methods\s*,\s*"([^"]+)"/g,
    /hw_luau_table_set_str\s*\(\s*vm\s*,\s*tw_methods\s*,\s*"([^"]+)"/g,
    /hw_luau_table_set_str\s*\(\s*vm\s*,\s*rc->tween_service\s*,\s*"([^"]+)"/g,
  ];
  for (const rx of methodTableRegexes) {
    for (const m of src.matchAll(rx)) {
      surface.methods.add(m[1]);
    }
  }

  // 5. Instance properties & signals populated on inst / run_service / tw_obj / inst_index_fn
  for (const m of src.matchAll(/hw_luau_table_set_str\s*\(\s*vm\s*,\s*(?:inst|rc->run_service|tw_obj|conn)\s*,\s*"([A-Z][A-Za-z0-9]+)"\s*,\s*([^)]+)\)/g)) {
    const prop = m[1];
    const rhs = m[2];
    if (rhs.includes("make_signal")) {
      surface.signals.add(prop);
    }
    surface.properties.add(prop);
  }
  for (const m of src.matchAll(/strcmp\s*\(\s*k\s*,\s*"([A-Z][A-Za-z0-9]+)"\s*\)\s*==\s*0/g)) {
    surface.properties.add(m[1]);
  }
  surface.properties.add("Parent");

  // 6. Datatype library members (Vector3, CFrame, Color3, UDim2, TweenInfo, task, Instance)
  const libMap = [
    ["vec3_lib", "Vector3"],
    ["cf_lib", "CFrame"],
    ["c3_lib", "Color3"],
    ["c3_methods", "Color3"],
    ["u2_lib", "UDim2"],
    ["ti_lib", "TweenInfo"],
    ["task_lib", "task"],
    ["inst_lib", "Instance"],
  ];
  for (const [varName, dtName] of libMap) {
    const rx = new RegExp(`hw_luau_table_set_str\\s*\\(\\s*vm\\s*,\\s*${varName}\\s*,\\s*"([^"]+)"`, "g");
    for (const m of src.matchAll(rx)) {
      addDtMember(dtName, m[1]);
    }
  }

  return surface;
}

/**
 * Strip Lua/Luau comments while keeping string literals intact.
 */
function stripLuaComments(source) {
  let out = "";
  let i = 0;
  const n = source.length;
  while (i < n) {
    const ch = source[i];
    // Long comment --[[ ... ]] or --[=[ ... ]=]
    if (ch === "-" && source[i + 1] === "-") {
      const longStart = source.slice(i + 2).match(/^\[(=*)\[/);
      if (longStart) {
        const eq = longStart[1];
        const closeToken = `]${eq}]`;
        const endIdx = source.indexOf(closeToken, i + 2 + longStart[0].length);
        if (endIdx === -1) break;
        out += " ";
        i = endIdx + closeToken.length;
        continue;
      }
      // Single-line comment
      const nl = source.indexOf("\n", i + 2);
      if (nl === -1) break;
      out += "\n";
      i = nl + 1;
      continue;
    }
    // Preserve quoted strings
    if (ch === '"' || ch === "'") {
      const quote = ch;
      let j = i + 1;
      while (j < n) {
        if (source[j] === "\\") {
          j += 2;
          continue;
        }
        if (source[j] === quote) {
          j++;
          break;
        }
        j++;
      }
      out += source.slice(i, j);
      i = j;
      continue;
    }
    out += ch;
    i++;
  }
  return out;
}

/**
 * Scan Lua/Luau source code and cross-reference against API-Dump.json and luau_roblox_api.c.
 */
export function scanScriptCompatibility(scriptSource, options = {}) {
  if (typeof scriptSource !== "string" || !scriptSource.trim()) {
    return { ok: false, error: "scriptSource must be a non-empty string." };
  }

  const {
    index = null,
    engineSourcePath = DEFAULT_ENGINE_API_C_PATH,
    engineSurface = parseEngineApiSurface(engineSourcePath),
  } = options;

  const code = stripLuaComments(scriptSource);

  const usedServices = new Set();
  const usedClasses = new Set();
  const usedMethods = new Set();
  const usedProperties = new Set();
  const usedGlobals = new Set();
  const usedEnums = new Set();
  const usedDatatypes = new Set();
  const usedDatatypeMembers = new Set();

  // 1. Services: game:GetService("X"), game:service("X"), game.ServiceName
  for (const m of code.matchAll(/\b(?:game|Game)\s*:\s*(?:GetService|FindService|service)\s*\(\s*["']([A-Za-z0-9_]+)["']\s*\)/g)) {
    usedServices.add(m[1]);
  }
  for (const m of code.matchAll(/\b(?:game|Game)\s*\.\s*([A-Z][A-Za-z0-9_]*)/g)) {
    if (KNOWN_ROBLOX_SERVICES.has(m[1]) || index?.classesByName?.has(m[1])) {
      usedServices.add(m[1]);
    }
  }

  // 2. Classes: Instance.new("X"), :IsA("X"), :FindFirstChildOfClass("X"), :FindFirstChildWhichIsA("X")
  for (const m of code.matchAll(/\bInstance\s*\.\s*new\s*\(\s*["']([A-Za-z0-9_]+)["']/g)) {
    usedClasses.add(m[1]);
  }
  for (const m of code.matchAll(/:\s*(?:IsA|isA|FindFirstChildOfClass|FindFirstChildWhichIsA|FindFirstAncestorOfClass|FindFirstAncestorWhichIsA)\s*\(\s*["']([A-Za-z0-9_]+)["']/g)) {
    usedClasses.add(m[1]);
  }

  // 3. Enums: Enum.EnumName or Enum.EnumName.ItemName
  for (const m of code.matchAll(/\bEnum\s*\.\s*([A-Za-z0-9_]+)(?:\s*\.\s*([A-Za-z0-9_]+))?/g)) {
    usedEnums.add(m[2] ? `${m[1]}.${m[2]}` : m[1]);
  }

  // 4. Methods: :MethodName(
  for (const m of code.matchAll(/:\s*([A-Za-z_][A-Za-z0-9_]*)\s*\(/g)) {
    usedMethods.add(m[1]);
  }

  // 5. Datatype / task library member accesses: Vector3.new, CFrame.lookAt, task.spawn, etc.
  for (const m of code.matchAll(/\b([A-Za-z_][A-Za-z0-9_]*)\s*\.\s*([A-Za-z_][A-Za-z0-9_]*)/g)) {
    const lhs = m[1];
    const rhs = m[2];
    if (lhs === "Enum") continue;
    if (KNOWN_ROBLOX_DATATYPES.has(lhs) || lhs === "task") {
      if (KNOWN_ROBLOX_DATATYPES.has(lhs)) usedDatatypes.add(lhs);
      usedDatatypeMembers.add(`${lhs}.${rhs}`);
    } else if (/^[A-Z]/.test(rhs)) {
      // PascalCase member access is strongly indicative of Roblox property/event/service
      if (!(lhs === "game" || lhs === "Game") || !usedServices.has(rhs)) {
        usedProperties.add(rhs);
      }
    }
  }

  // 6. Globals (mask out string literals so words inside quotes don't false-positive)
  const codeNoStrings = code.replace(/"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'/g, '""');
  for (const m of codeNoStrings.matchAll(/(?<![.:])\b([A-Za-z_][A-Za-z0-9_]*)\b/g)) {
    const id = m[1];
    if (KNOWN_ROBLOX_GLOBALS.has(id)) {
      usedGlobals.add(id);
      if (KNOWN_ROBLOX_DATATYPES.has(id)) usedDatatypes.add(id);
    }
  }

  // Build lookup of all API-Dump members (by name) to classify properties/methods
  const apiDumpMembersByName = new Map();
  if (index?.classesByName) {
    for (const cls of index.classesByName.values()) {
      for (const mem of cls.members) {
        if (!apiDumpMembersByName.has(mem.name)) apiDumpMembersByName.set(mem.name, []);
        apiDumpMembersByName.get(mem.name).push({ owner: cls.name, memberType: mem.memberType, deprecated: mem.deprecated, tags: mem.tags });
      }
    }
  }

  const legacyByExact = new Map();
  for (const leg of LEGACY_APIS) {
    if (!legacyByExact.has(leg.name)) legacyByExact.set(leg.name, []);
    legacyByExact.get(leg.name).push(leg);
  }

  // Cross-reference against API-Dump + luau_roblox_api.c
  const missingInEngine = {
    services: [],
    classes: [],
    methods: [],
    properties: [],
    globals: [],
    enums: [],
    datatypeMembers: [],
  };

  const supportedInEngine = {
    services: [],
    classes: [],
    methods: [],
    properties: [],
    globals: [],
    datatypeMembers: [],
  };

  const deprecatedOrLegacy = [];
  const seenLegacyKey = new Set();
  const recordLegacy = (name, entry, context) => {
    const k = `${entry.kind}:${entry.owner || ""}:${entry.name}`;
    if (seenLegacyKey.has(k)) return;
    seenLegacyKey.add(k);
    deprecatedOrLegacy.push({
      name,
      kind: entry.kind,
      owner: entry.owner,
      era: entry.era,
      status: entry.status,
      replacement: entry.replacement,
      summary: entry.summary,
      context,
    });
  };

  // Services
  for (const svc of [...usedServices].sort()) {
    const inDump = Boolean(index?.classesByName?.has(svc));
    const cls = index?.classesByName?.get(svc);
    if (cls?.deprecated) {
      deprecatedOrLegacy.push({ name: svc, kind: "service", status: "deprecated", source: "api-dump" });
    }
    for (const leg of legacyByExact.get(svc) || []) recordLegacy(svc, leg, "service");

    if (engineSurface.services.has(svc)) {
      supportedInEngine.services.push(svc);
    } else {
      missingInEngine.services.push({
        name: svc,
        inApiDump: inDump,
        note: "luau_roblox_api.c creates a stub Instance on GetService() but has no native service methods/events for this service.",
      });
    }
  }

  // Classes
  for (const clsName of [...usedClasses].sort()) {
    const cls = index?.classesByName?.get(clsName);
    const inDump = Boolean(cls);
    if (cls?.deprecated) {
      deprecatedOrLegacy.push({ name: clsName, kind: "class", status: "deprecated", source: "api-dump" });
    }
    for (const leg of legacyByExact.get(clsName) || []) recordLegacy(clsName, leg, "class");

    if (engineSurface.classes.has(clsName)) {
      supportedInEngine.classes.push(clsName);
    } else {
      missingInEngine.classes.push({
        name: clsName,
        inApiDump: inDump,
        superclass: cls?.superclass || null,
        deprecated: Boolean(cls?.deprecated),
      });
    }
  }

  // Methods
  for (const meth of [...usedMethods].sort()) {
    const dumpRefs = apiDumpMembersByName.get(meth) || [];
    const inDump = dumpRefs.length > 0;
    const allDep = inDump && dumpRefs.every((r) => r.deprecated);
    if (allDep) {
      deprecatedOrLegacy.push({
        name: meth,
        kind: "method",
        owners: [...new Set(dumpRefs.map((r) => r.owner))].slice(0, 5),
        status: "deprecated",
        source: "api-dump",
      });
    }
    for (const leg of legacyByExact.get(meth) || []) {
      if (leg.kind === "method") recordLegacy(meth, leg, "method");
    }

    if (engineSurface.methods.has(meth)) {
      supportedInEngine.methods.push(meth);
    } else if (inDump || legacyByExact.has(meth)) {
      missingInEngine.methods.push({
        name: meth,
        inApiDump: inDump,
        owners: [...new Set(dumpRefs.map((r) => r.owner))].slice(0, 5),
      });
    }
  }

  // Properties / Events
  for (const prop of [...usedProperties].sort()) {
    const dumpRefs = apiDumpMembersByName.get(prop) || [];
    const inDump = dumpRefs.length > 0;
    const allDep = inDump && dumpRefs.every((r) => r.deprecated);
    if (allDep) {
      deprecatedOrLegacy.push({
        name: prop,
        kind: "property",
        owners: [...new Set(dumpRefs.map((r) => r.owner))].slice(0, 5),
        status: "deprecated",
        source: "api-dump",
      });
    }
    for (const leg of legacyByExact.get(prop) || []) {
      if (leg.kind === "property") recordLegacy(prop, leg, "property");
    }

    if (engineSurface.properties.has(prop) || engineSurface.signals.has(prop)) {
      supportedInEngine.properties.push(prop);
    } else if (inDump) {
      missingInEngine.properties.push({
        name: prop,
        inApiDump: true,
        owners: [...new Set(dumpRefs.map((r) => r.owner))].slice(0, 5),
      });
    }
  }

  // Globals
  for (const g of [...usedGlobals].sort()) {
    for (const leg of legacyByExact.get(g) || []) {
      if (leg.kind === "global") recordLegacy(g, leg, "global");
    }
    if (engineSurface.globals.has(g)) {
      supportedInEngine.globals.push(g);
    } else {
      missingInEngine.globals.push({
        name: g,
        legacy: Boolean((legacyByExact.get(g) || []).find((l) => l.kind === "global")),
      });
    }
  }

  // Enums (luau_roblox_api.c does not currently bind global Enum table)
  for (const e of [...usedEnums].sort()) {
    const [enumName, itemName] = e.split(".");
    const en = index?.enumsByName?.get(enumName);
    const validEnum = Boolean(en);
    const validItem = itemName ? Boolean(en?.items?.some((it) => it.name === itemName)) : true;
    missingInEngine.enums.push({
      name: `Enum.${e}`,
      inApiDump: validEnum && validItem,
    });
  }

  // Datatype / task library members
  for (const dtm of [...usedDatatypeMembers].sort()) {
    const [dt, mem] = dtm.split(".");
    const members = engineSurface.datatypeMembers.get(dt);
    if (members && members.has(mem)) {
      supportedInEngine.datatypeMembers.push(dtm);
    } else {
      missingInEngine.datatypeMembers.push({ name: dtm, datatype: dt, member: mem });
    }
  }

  const supportedCount =
    supportedInEngine.services.length +
    supportedInEngine.classes.length +
    supportedInEngine.methods.length +
    supportedInEngine.properties.length +
    supportedInEngine.globals.length +
    supportedInEngine.datatypeMembers.length;

  const missingCount =
    missingInEngine.services.length +
    missingInEngine.classes.length +
    missingInEngine.methods.length +
    missingInEngine.properties.length +
    missingInEngine.globals.length +
    missingInEngine.enums.length +
    missingInEngine.datatypeMembers.length;

  const totalChecked = supportedCount + missingCount;
  const compatibilityPct = totalChecked > 0 ? Math.round((supportedCount / totalChecked) * 100) : 100;

  return {
    ok: true,
    summary: {
      totalChecked,
      supportedCount,
      missingCount,
      deprecatedOrLegacyCount: deprecatedOrLegacy.length,
      compatibilityPct,
      engineSourceLoaded: engineSurface.loaded,
    },
    used: {
      services: [...usedServices].sort(),
      classes: [...usedClasses].sort(),
      methods: [...usedMethods].sort(),
      properties: [...usedProperties].sort(),
      globals: [...usedGlobals].sort(),
      enums: [...usedEnums].sort().map((e) => `Enum.${e}`),
      datatypes: [...usedDatatypes].sort(),
      datatypeMembers: [...usedDatatypeMembers].sort(),
    },
    supportedInEngine,
    missingInEngine,
    deprecatedOrLegacy,
    engineSurface: {
      sourcePath: engineSurface.sourcePath,
      globals: [...engineSurface.globals].sort(),
      services: [...engineSurface.services].sort(),
      classes: [...engineSurface.classes].sort(),
      methods: [...engineSurface.methods].sort(),
      signals: [...engineSurface.signals].sort(),
    },
  };
}
