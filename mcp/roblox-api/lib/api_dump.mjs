/**
 * Roblox API-Dump.json loader, local cache, reflection index, and
 * 2006-2026 Historical/Legacy Roblox API table.
 */
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

export const DEFAULT_API_DUMP_URL =
  "https://raw.githubusercontent.com/MaximumADHD/Roblox-Client-Tracker/roblox/API-Dump.json";

export const DEFAULT_CACHE_DIR =
  process.env.HW_ROBLOX_API_CACHE_DIR || path.join(os.tmpdir(), "holywisp-roblox-api-cache");

export const DEFAULT_CACHE_TTL_MS = 24 * 60 * 60 * 1000; // 24 hours

/**
 * Curated 2006-2026 Historical / Legacy Roblox API reference table.
 * Covers removed classes, deprecated physics movers, legacy globals,
 * lowercase method aliases, and historical engine behaviors.
 */
export const LEGACY_APIS = Object.freeze([
  // ---- Legacy Globals & Libraries ----
  {
    name: "LoadLibrary",
    kind: "global",
    owner: null,
    era: "2011-2020",
    status: "removed",
    replacement: "ModuleScript / ReplicatedStorage modules",
    summary:
      "Loaded built-in Roblox utility libraries ('RbxGui', 'RbxUtility', 'RbxStamper'). Removed in February 2020.",
    notes: [
      "LoadLibrary('RbxUtility').Create was widely used to construct Instances with property tables.",
      "LoadLibrary('RbxGui') provided CreateSlider, CreateDropDownMenu, CreateHelpDialog, and CreateScrollingFrame.",
      "LoadLibrary('RbxStamper') powered Stamp Tool / Welcome to Roblox Building stamper logic.",
    ],
  },
  {
    name: "ypcall",
    kind: "global",
    owner: null,
    era: "2011-2021",
    status: "deprecated",
    replacement: "pcall",
    summary:
      "Yielding protected call. Historically required instead of pcall when calling yielding APIs; pcall has supported yielding since 2016.",
    notes: ["In Luau, pcall supports yielding natively; ypcall is a legacy alias."],
  },
  {
    name: "Game",
    kind: "global",
    owner: null,
    era: "2006-present",
    status: "legacy-alias",
    replacement: "game",
    summary: "Deprecated PascalCase alias for the DataModel global `game`.",
    notes: ["Common in 2006-2013 free models and classic scripts."],
  },
  {
    name: "Workspace",
    kind: "global",
    owner: null,
    era: "2006-present",
    status: "legacy-alias",
    replacement: "workspace",
    summary: "Deprecated PascalCase alias for the `workspace` global referencing the Workspace service.",
    notes: ["Modern Luau scripts use lowercase `workspace` or `game:GetService('Workspace')`."],
  },
  {
    name: "wait",
    kind: "global",
    owner: null,
    era: "2006-present",
    status: "deprecated",
    replacement: "task.wait",
    summary: "Legacy 30Hz throttled yield function.",
    notes: ["Replaced by task.wait() which resumes on the next Heartbeat without 30Hz throttling."],
  },
  {
    name: "spawn",
    kind: "global",
    owner: null,
    era: "2011-present",
    status: "deprecated",
    replacement: "task.spawn / task.defer",
    summary: "Legacy coroutine scheduler with an implicit ~1/30s delay before starting.",
    notes: ["task.spawn runs immediately; task.defer runs at the next resumption point."],
  },
  {
    name: "delay",
    kind: "global",
    owner: null,
    era: "2008-present",
    status: "deprecated",
    replacement: "task.delay",
    summary: "Legacy delayed callback scheduler subject to 30Hz throttling.",
    notes: ["Replaced by task.delay(duration, fn, ...)."],
  },
  {
    name: "tick",
    kind: "global",
    owner: null,
    era: "2008-present",
    status: "deprecated",
    replacement: "os.clock / workspace:GetServerTimeNow / DateTime.now",
    summary: "Returns local machine UNIX timestamp in seconds (timezone/clock-skew sensitive).",
    notes: ["Replaced by os.clock() for benchmarking and DateTime.now() / GetServerTimeNow() for wall time."],
  },
  {
    name: "elapsedTime",
    kind: "global",
    owner: null,
    era: "2008-present",
    status: "deprecated",
    replacement: "os.clock",
    summary: "Returns seconds since the Roblox instance started.",
    notes: ["Deprecated in favor of os.clock()."],
  },
  {
    name: "Version",
    kind: "global",
    owner: null,
    era: "2006-present",
    status: "legacy-alias",
    replacement: "version",
    summary: "Deprecated PascalCase alias for version() returning the client/server version string.",
    notes: [],
  },
  {
    name: "Stats",
    kind: "global",
    owner: null,
    era: "2008-present",
    status: "legacy-alias",
    replacement: "game:GetService('Stats')",
    summary: "Deprecated global function returning the Stats service.",
    notes: ["Also existed as lowercase `stats()`."],
  },

  // ---- Legacy / Removed Classes ----
  {
    name: "HopperBin",
    kind: "class",
    owner: null,
    superclass: "BackpackItem",
    era: "2006-2016",
    status: "deprecated",
    replacement: "Tool",
    summary:
      "Classic Roblox inventory item (Grab, Clone, Hammer, GameTool, Script) used before Tool replaced it.",
    notes: [
      "BinType enum selected built-in classic building tools (Script=0, GameTool=1, Grab=2, Clone=3, Hammer=4).",
      "Selected(mouse) and Deselected() events received a legacy Mouse object.",
      "Deprecated in favor of Tool with LocalScript + UserInputService.",
    ],
    members: [
      { name: "Active", kind: "Property", valueType: "bool", tags: ["Deprecated", "NotReplicated"] },
      { name: "BinType", kind: "Property", valueType: "Enum.BinType", tags: ["Deprecated"] },
      { name: "Selected", kind: "Event", parameters: [{ name: "mouse", type: "Mouse" }], tags: ["Deprecated"] },
      { name: "Deselected", kind: "Event", parameters: [], tags: ["Deprecated"] },
    ],
  },
  {
    name: "Hint",
    kind: "class",
    owner: null,
    superclass: "Message",
    era: "2006-2014",
    status: "deprecated",
    replacement: "ScreenGui + TextLabel",
    summary:
      "Classic black banner bar at the top of the screen displaying its Text property to all players (or one player when parented to PlayerGui).",
    notes: ["Widely used in 2006-2013 obbies, minigames, and admin scripts."],
    members: [{ name: "Text", kind: "Property", valueType: "string", tags: ["Deprecated"] }],
  },
  {
    name: "Message",
    kind: "class",
    owner: null,
    superclass: "Instance",
    era: "2006-2014",
    status: "deprecated",
    replacement: "ScreenGui + TextLabel",
    summary:
      "Classic full-screen translucent grey overlay displaying centered Text across the viewport.",
    notes: ["Parenting to Workspace showed it to all players; parenting to PlayerGui showed it locally."],
    members: [{ name: "Text", kind: "Property", valueType: "string", tags: ["Deprecated"] }],
  },
  {
    name: "BodyVelocity",
    kind: "class",
    owner: null,
    superclass: "BodyMover",
    era: "2006-2022",
    status: "deprecated",
    replacement: "LinearVelocity",
    summary: "Legacy BodyMover that applies a force to maintain a constant linear Velocity up to MaxForce.",
    notes: ["Properties: Velocity (Vector3), MaxForce (Vector3), P (float). Superseded by LinearVelocity constraint."],
  },
  {
    name: "BodyGyro",
    kind: "class",
    owner: null,
    superclass: "BodyMover",
    era: "2006-2022",
    status: "deprecated",
    replacement: "AlignOrientation",
    summary: "Legacy BodyMover that applies torque to match a target CFrame orientation.",
    notes: ["Properties: CFrame, MaxTorque (Vector3), P (float), D (float). Superseded by AlignOrientation."],
  },
  {
    name: "BodyPosition",
    kind: "class",
    owner: null,
    superclass: "BodyMover",
    era: "2006-2022",
    status: "deprecated",
    replacement: "AlignPosition",
    summary: "Legacy BodyMover that applies force to move a part toward a target Position.",
    notes: ["Properties: Position (Vector3), MaxForce (Vector3), P (float), D (float). Superseded by AlignPosition."],
  },
  {
    name: "BodyForce",
    kind: "class",
    owner: null,
    superclass: "BodyMover",
    era: "2006-2022",
    status: "deprecated",
    replacement: "VectorForce",
    summary: "Legacy BodyMover applying a constant world-space Force (Vector3) to its parent BasePart.",
    notes: ["Superseded by VectorForce with RelativeTo = World."],
  },
  {
    name: "BodyThrust",
    kind: "class",
    owner: null,
    superclass: "BodyMover",
    era: "2006-2022",
    status: "deprecated",
    replacement: "VectorForce",
    summary: "Legacy BodyMover applying an object-space Force at an offset Location.",
    notes: ["Superseded by VectorForce attached to an Attachment."],
  },
  {
    name: "BodyAngularVelocity",
    kind: "class",
    owner: null,
    superclass: "BodyMover",
    era: "2007-2022",
    status: "deprecated",
    replacement: "AngularVelocity",
    summary: "Legacy BodyMover maintaining constant AngularVelocity up to MaxTorque.",
    notes: ["Superseded by AngularVelocity constraint."],
  },
  {
    name: "RocketPropulsion",
    kind: "class",
    owner: null,
    superclass: "BodyMover",
    era: "2008-2022",
    status: "deprecated",
    replacement: "AlignPosition + AlignOrientation / LineForce",
    summary: "Legacy homing BodyMover that steered a part toward a Target BasePart or TargetOffset.",
    notes: ["Included Fire(), Abort(), and ReachedTarget event."],
  },
  {
    name: "Hat",
    kind: "class",
    owner: null,
    superclass: "Accoutrement",
    era: "2007-2016",
    status: "deprecated",
    replacement: "Accessory",
    summary: "Classic character headwear class superseded by Accessory (which uses Attachments instead of AttachmentPos/Forward/Right/Up).",
    notes: ["Still exists for backwards compatibility with older catalog items."],
  },
  {
    name: "GuiMain",
    kind: "class",
    owner: null,
    superclass: "ScreenGui",
    era: "2009-2012",
    status: "deprecated",
    replacement: "ScreenGui",
    summary: "Early predecessor to ScreenGui.",
    notes: ["Replaced by ScreenGui."],
  },
  {
    name: "ManualWeld",
    kind: "class",
    owner: null,
    superclass: "ManualSurfaceJointInstance",
    era: "2010-2020",
    status: "deprecated",
    replacement: "WeldConstraint",
    summary: "Legacy surface weld created by Studio dragging/Join Surfaces.",
    notes: ["Replaced by WeldConstraint."],
  },
  {
    name: "Glue",
    kind: "class",
    owner: null,
    superclass: "JointInstance",
    era: "2006-2019",
    status: "deprecated",
    replacement: "WeldConstraint",
    summary: "Classic breakable surface joint corresponding to Enum.SurfaceType.Glue.",
    notes: [],
  },
  {
    name: "Snap",
    kind: "class",
    owner: null,
    superclass: "JointInstance",
    era: "2006-2019",
    status: "deprecated",
    replacement: "WeldConstraint",
    summary: "Classic stud-to-inlet rigid surface joint created by MakeJoints.",
    notes: [],
  },
  {
    name: "Flag",
    kind: "class",
    owner: null,
    superclass: "Tool",
    era: "2007-2014",
    status: "deprecated",
    replacement: "Custom Tool + Script",
    summary: "Classic Capture-The-Flag built-in tool paired with FlagStand.",
    notes: [],
  },
  {
    name: "FlagStand",
    kind: "class",
    owner: null,
    superclass: "Part",
    era: "2007-2014",
    status: "deprecated",
    replacement: "Custom Part + Script",
    summary: "Classic Capture-The-Flag stand paired with Flag and Teams.",
    notes: [],
  },
  {
    name: "PointsService",
    kind: "class",
    owner: null,
    superclass: "Instance",
    era: "2014-2019",
    status: "deprecated",
    replacement: "DataStoreService / OrderedDataStore",
    summary: "Deprecated Player Points leaderboard service (AwardPoints, GetGamePointBalance).",
    notes: ["Player Points feature was retired in 2019."],
  },
  {
    name: "GamePassService",
    kind: "class",
    owner: null,
    superclass: "Instance",
    era: "2012-2018",
    status: "deprecated",
    replacement: "MarketplaceService:UserOwnsGamePassAsync",
    summary: "Legacy service with PlayerHasPass; replaced by MarketplaceService.",
    notes: [],
  },

  // ---- Legacy Lowercase & Deprecated Methods ----
  {
    name: "children",
    kind: "method",
    owner: "Instance",
    era: "2006-present",
    status: "legacy-alias",
    replacement: "Instance:GetChildren",
    summary: "Deprecated lowercase alias for Instance:GetChildren().",
    notes: ["Very common in 2006-2014 scripts."],
  },
  {
    name: "getChildren",
    kind: "method",
    owner: "Instance",
    era: "2006-present",
    status: "legacy-alias",
    replacement: "Instance:GetChildren",
    summary: "Deprecated camelCase alias for Instance:GetChildren().",
    notes: [],
  },
  {
    name: "remove",
    kind: "method",
    owner: "Instance",
    era: "2006-present",
    status: "deprecated",
    replacement: "Instance:Destroy",
    summary: "Deprecated alias for Instance:Remove(). Sets Parent to nil without disconnecting events or locking Parent.",
    notes: ["Unlike Destroy(), Remove() did not disconnect RBXScriptConnections, causing memory leaks."],
  },
  {
    name: "Remove",
    kind: "method",
    owner: "Instance",
    era: "2006-present",
    status: "deprecated",
    replacement: "Instance:Destroy",
    summary: "Sets Instance.Parent to nil recursively without locking Parent or disconnecting events.",
    notes: ["Use Instance:Destroy() instead."],
  },
  {
    name: "clone",
    kind: "method",
    owner: "Instance",
    era: "2006-present",
    status: "legacy-alias",
    replacement: "Instance:Clone",
    summary: "Deprecated lowercase alias for Instance:Clone().",
    notes: [],
  },
  {
    name: "findFirstChild",
    kind: "method",
    owner: "Instance",
    era: "2006-present",
    status: "legacy-alias",
    replacement: "Instance:FindFirstChild",
    summary: "Deprecated camelCase alias for Instance:FindFirstChild().",
    notes: [],
  },
  {
    name: "isA",
    kind: "method",
    owner: "Instance",
    era: "2006-present",
    status: "legacy-alias",
    replacement: "Instance:IsA",
    summary: "Deprecated camelCase alias for Instance:IsA().",
    notes: [],
  },
  {
    name: "isDescendantOf",
    kind: "method",
    owner: "Instance",
    era: "2008-present",
    status: "legacy-alias",
    replacement: "Instance:IsDescendantOf",
    summary: "Deprecated camelCase alias for Instance:IsDescendantOf().",
    notes: [],
  },
  {
    name: "connect",
    kind: "method",
    owner: "RBXScriptSignal",
    era: "2006-present",
    status: "legacy-alias",
    replacement: "RBXScriptSignal:Connect",
    summary: "Deprecated lowercase alias for RBXScriptSignal:Connect().",
    notes: ["Also `disconnect()` -> `Disconnect()` and `wait()` -> `Wait()`."],
  },
  {
    name: "disconnect",
    kind: "method",
    owner: "RBXScriptConnection",
    era: "2006-present",
    status: "legacy-alias",
    replacement: "RBXScriptConnection:Disconnect",
    summary: "Deprecated lowercase alias for RBXScriptConnection:Disconnect().",
    notes: [],
  },
  {
    name: "service",
    kind: "method",
    owner: "ServiceProvider",
    era: "2007-present",
    status: "legacy-alias",
    replacement: "ServiceProvider:GetService",
    summary: "Deprecated lowercase alias for game:GetService().",
    notes: [],
  },
  {
    name: "makeJoints",
    kind: "method",
    owner: "Model",
    era: "2006-2020",
    status: "deprecated",
    replacement: "WeldConstraint / JointInstance",
    summary: "Deprecated lowercase alias for Model:MakeJoints(). Created Snap/Weld/Glue joints on touching surfaces.",
    notes: ["Also existed on BasePart as BasePart:MakeJoints()."],
  },
  {
    name: "breakJoints",
    kind: "method",
    owner: "Model",
    era: "2006-present",
    status: "deprecated",
    replacement: "Manual joint removal",
    summary: "Deprecated lowercase alias for Model:BreakJoints(). Broke all joints connected to parts in the Model (and killed Humanoids).",
    notes: ["Classic kill-brick scripts called `character:BreakJoints()` or `hit.Parent:breakJoints()`."],
  },
  {
    name: "SetPrimaryPartCFrame",
    kind: "method",
    owner: "Model",
    era: "2014-2021",
    status: "deprecated",
    replacement: "PVInstance:PivotTo",
    summary: "Moved a Model by setting its PrimaryPart CFrame and offsetting all other parts relative to it.",
    notes: ["Accumulated floating-point drift on repeated calls; superseded by Model:PivotTo(cframe)."],
  },
  {
    name: "GetPrimaryPartCFrame",
    kind: "method",
    owner: "Model",
    era: "2014-2021",
    status: "deprecated",
    replacement: "PVInstance:GetPivot",
    summary: "Returned the CFrame of Model.PrimaryPart (errored if PrimaryPart was nil).",
    notes: ["Superseded by Model:GetPivot()."],
  },
  {
    name: "GetModelCFrame",
    kind: "method",
    owner: "Model",
    era: "2008-2016",
    status: "deprecated",
    replacement: "Model:GetBoundingBox / PVInstance:GetPivot",
    summary: "Returned the bounding-box center CFrame of a Model.",
    notes: ["Replaced by Model:GetBoundingBox()."],
  },
  {
    name: "GetModelSize",
    kind: "method",
    owner: "Model",
    era: "2008-2016",
    status: "deprecated",
    replacement: "Model:GetExtentsSize / Model:GetBoundingBox",
    summary: "Returned the Vector3 size of a Model's bounding box.",
    notes: [],
  },
  {
    name: "FindPartOnRay",
    kind: "method",
    owner: "Workspace",
    era: "2010-2020",
    status: "deprecated",
    replacement: "WorldRoot:Raycast",
    summary: "Legacy raycasting method taking a Ray object and returning (hitPart, hitPos, surfaceNormal, material).",
    notes: ["Along with FindPartOnRayWithIgnoreList and FindPartOnRayWithWhitelist; superseded by workspace:Raycast(origin, dir, RaycastParams)."],
  },
  {
    name: "LoadAnimation",
    kind: "method",
    owner: "Humanoid",
    era: "2013-2020",
    status: "deprecated",
    replacement: "Animator:LoadAnimation",
    summary: "Loaded an Animation onto a Humanoid directly.",
    notes: ["Deprecated in favor of calling LoadAnimation on the Humanoid's child Animator instance."],
  },

  // ---- Legacy Properties & Engine Behaviors ----
  {
    name: "FilteringEnabled",
    kind: "property",
    owner: "Workspace",
    era: "2014-present",
    status: "legacy-behavior",
    replacement: "Always enabled (RemoteEvent / RemoteFunction for client-server replication)",
    summary:
      "Boolean property on Workspace that historically toggled client-to-server replication filtering. Forced permanently true for all games in 2018 (Experimental Mode removed).",
    notes: [
      "Pre-2018 (FilteringEnabled = false / Experimental Mode): LocalScripts could directly mutate Workspace parts, Humanoids, and values and changes replicated to the server and other clients.",
      "Post-2018: Workspace.FilteringEnabled is always true; clients must use RemoteEvent/RemoteFunction to ask the server to mutate game state.",
    ],
  },
  {
    name: "Velocity",
    kind: "property",
    owner: "BasePart",
    era: "2006-2021",
    status: "deprecated",
    replacement: "BasePart.AssemblyLinearVelocity",
    summary: "Legacy linear velocity vector of a BasePart (also used for conveyor belts when Anchored = true).",
    notes: ["Replaced by AssemblyLinearVelocity in 2021; still widely used in classic scripts and conveyors."],
  },
  {
    name: "RotVelocity",
    kind: "property",
    owner: "BasePart",
    era: "2006-2021",
    status: "deprecated",
    replacement: "BasePart.AssemblyAngularVelocity",
    summary: "Legacy angular velocity vector of a BasePart.",
    notes: ["Replaced by AssemblyAngularVelocity."],
  },
]);

function normalizeTags(rawTags) {
  if (!Array.isArray(rawTags)) return [];
  const out = [];
  for (const t of rawTags) {
    if (typeof t === "string") {
      out.push(t);
    } else if (t && typeof t === "object") {
      if (t.PreferredDescriptorName) out.push(`PreferredDescriptor:${t.PreferredDescriptorName}`);
      if (t.ThreadSafety) out.push(`ThreadSafety:${t.ThreadSafety}`);
    }
  }
  return out;
}

function isDeprecatedTags(tags) {
  return tags.includes("Deprecated");
}

function formatType(typeObj) {
  if (!typeObj) return "void";
  if (typeof typeObj === "string") return typeObj;
  if (typeObj.Category === "Enum") return `Enum.${typeObj.Name}`;
  return typeObj.Name || "any";
}

function normalizeMember(raw, ownerName) {
  const tags = normalizeTags(raw.Tags);
  const base = {
    name: raw.Name,
    memberType: raw.MemberType,
    owner: ownerName,
    tags,
    deprecated: isDeprecatedTags(tags),
    security: raw.Security ?? "None",
    threadSafety: raw.ThreadSafety ?? null,
  };
  if (raw.MemberType === "Property") {
    return {
      ...base,
      category: raw.Category || null,
      valueType: formatType(raw.ValueType),
      valueTypeCategory: raw.ValueType?.Category || null,
      serialization: raw.Serialization || null,
      readOnly: tags.includes("ReadOnly"),
      notScriptable: tags.includes("NotScriptable"),
      hidden: tags.includes("Hidden"),
    };
  }
  if (raw.MemberType === "Function" || raw.MemberType === "Callback") {
    return {
      ...base,
      parameters: (raw.Parameters || []).map((p) => ({
        name: p.Name,
        type: formatType(p.Type),
        ...(p.Default !== undefined ? { default: p.Default } : {}),
      })),
      returnType: formatType(raw.ReturnType),
    };
  }
  if (raw.MemberType === "Event") {
    return {
      ...base,
      parameters: (raw.Parameters || []).map((p) => ({
        name: p.Name,
        type: formatType(p.Type),
      })),
    };
  }
  return base;
}

/**
 * Build fast in-memory indexes from parsed API-Dump.json.
 */
export function buildApiIndex(rawDump, meta = {}) {
  const classesByName = new Map();
  const classesByLower = new Map();
  const subclassesBySuper = new Map();
  const enumsByName = new Map();
  const enumsByLower = new Map();
  const legacyByLower = new Map();
  const legacyByOwnerLower = new Map();

  for (const entry of LEGACY_APIS) {
    const key = entry.name.toLowerCase();
    if (!legacyByLower.has(key)) legacyByLower.set(key, []);
    legacyByLower.get(key).push(entry);
    if (entry.owner) {
      const okey = entry.owner.toLowerCase();
      if (!legacyByOwnerLower.has(okey)) legacyByOwnerLower.set(okey, []);
      legacyByOwnerLower.get(okey).push(entry);
    }
  }

  const rawClasses = Array.isArray(rawDump?.Classes) ? rawDump.Classes : [];
  for (const cls of rawClasses) {
    const tags = normalizeTags(cls.Tags);
    const members = (cls.Members || []).map((m) => normalizeMember(m, cls.Name));
    const entry = {
      name: cls.Name,
      superclass: cls.Superclass && cls.Superclass !== "<<<ROOT>>>" ? cls.Superclass : null,
      memoryCategory: cls.MemoryCategory || null,
      tags,
      deprecated: isDeprecatedTags(tags),
      members,
    };
    classesByName.set(entry.name, entry);
    classesByLower.set(entry.name.toLowerCase(), entry);
    if (entry.superclass) {
      if (!subclassesBySuper.has(entry.superclass)) subclassesBySuper.set(entry.superclass, []);
      subclassesBySuper.get(entry.superclass).push(entry.name);
    }
  }

  const rawEnums = Array.isArray(rawDump?.Enums) ? rawDump.Enums : [];
  for (const en of rawEnums) {
    const tags = normalizeTags(en.Tags);
    const items = (en.Items || []).map((it) => {
      const itTags = normalizeTags(it.Tags);
      return {
        name: it.Name,
        value: it.Value,
        legacyNames: Array.isArray(it.LegacyNames) ? it.LegacyNames : [],
        tags: itTags,
        deprecated: isDeprecatedTags(itTags),
      };
    });
    const entry = {
      name: en.Name,
      tags,
      deprecated: isDeprecatedTags(tags),
      items,
    };
    enumsByName.set(entry.name, entry);
    enumsByLower.set(entry.name.toLowerCase(), entry);
  }

  return {
    version: rawDump?.Version ?? null,
    classCount: classesByName.size,
    enumCount: enumsByName.size,
    legacyCount: LEGACY_APIS.length,
    source: meta.source || "unknown",
    cachePath: meta.cachePath || null,
    fetchedAt: meta.fetchedAt || null,
    classesByName,
    classesByLower,
    subclassesBySuper,
    enumsByName,
    enumsByLower,
    legacyByLower,
    legacyByOwnerLower,
  };
}

let inMemoryIndex = null;
let inMemoryLoadedAt = 0;

/**
 * Load and cache API-Dump.json on disk (with mtime TTL refresh) and in memory.
 */
export async function loadApiDump(options = {}) {
  const {
    url = DEFAULT_API_DUMP_URL,
    cacheDir = DEFAULT_CACHE_DIR,
    ttlMs = DEFAULT_CACHE_TTL_MS,
    forceRefresh = false,
    fetchImpl = globalThis.fetch,
    useMemoryCache = true,
  } = options;

  const cachePath = path.join(cacheDir, "API-Dump.json");
  const now = Date.now();

  if (useMemoryCache && !forceRefresh && inMemoryIndex && inMemoryIndex.cachePath === cachePath && now - inMemoryLoadedAt < ttlMs) {
    return inMemoryIndex;
  }

  // Check on-disk cache freshness
  let diskStat = null;
  try {
    diskStat = fs.statSync(cachePath);
  } catch {
    diskStat = null;
  }

  if (!forceRefresh && diskStat && diskStat.size > 1000 && now - diskStat.mtimeMs < ttlMs) {
    try {
      const raw = JSON.parse(fs.readFileSync(cachePath, "utf8"));
      const idx = buildApiIndex(raw, {
        source: "disk-cache",
        cachePath,
        fetchedAt: new Date(diskStat.mtimeMs).toISOString(),
      });
      if (useMemoryCache) {
        inMemoryIndex = idx;
        inMemoryLoadedAt = now;
      }
      return idx;
    } catch {
      // Corrupt cache; fall through to re-fetch
    }
  }

  // Fetch fresh copy from upstream
  try {
    const resp = await fetchImpl(url, {
      headers: { "User-Agent": "holyWisp-roblox-api-mcp/1.0" },
    });
    if (!resp.ok) {
      throw new Error(`HTTP ${resp.status} fetching ${url}`);
    }
    const text = await resp.text();
    const raw = JSON.parse(text);
    try {
      fs.mkdirSync(cacheDir, { recursive: true });
      const tmpPath = `${cachePath}.${process.pid}.${now}.tmp`;
      fs.writeFileSync(tmpPath, text, "utf8");
      fs.renameSync(tmpPath, cachePath);
    } catch {
      // Non-fatal if cache directory is read-only
    }
    const idx = buildApiIndex(raw, {
      source: "live-fetch",
      cachePath,
      fetchedAt: new Date(now).toISOString(),
    });
    if (useMemoryCache) {
      inMemoryIndex = idx;
      inMemoryLoadedAt = now;
    }
    return idx;
  } catch (err) {
    // Fallback to stale disk cache if available
    if (diskStat && diskStat.size > 1000) {
      const raw = JSON.parse(fs.readFileSync(cachePath, "utf8"));
      const idx = buildApiIndex(raw, {
        source: "stale-disk-cache",
        cachePath,
        fetchedAt: new Date(diskStat.mtimeMs).toISOString(),
      });
      if (useMemoryCache) {
        inMemoryIndex = idx;
        inMemoryLoadedAt = now;
      }
      return idx;
    }
    throw err;
  }
}

/**
 * Resolve full class reflection (superclass chain, members grouped by kind,
 * tags, subclasses, and 2006-2026 legacy aliases/notes).
 */
export function getClassReflection(index, name, options = {}) {
  const { includeInherited = true, includeDeprecated = true } = options;
  if (!name || typeof name !== "string") {
    return { ok: false, error: "Class name must be a non-empty string." };
  }
  const query = name.trim();
  const lower = query.toLowerCase();
  const cls = index.classesByName.get(query) || index.classesByLower.get(lower);
  const legacyMatches = index.legacyByLower.get(lower) || [];
  const legacyClass = legacyMatches.find((e) => e.kind === "class");

  if (!cls && !legacyClass) {
    // Check if it's a legacy global or member to give a helpful hint
    if (legacyMatches.length > 0) {
      return {
        ok: true,
        foundInApiDump: false,
        legacyOnly: true,
        name: legacyMatches[0].name,
        legacyEntries: legacyMatches,
        note: `'${query}' is a historical/legacy Roblox ${legacyMatches[0].kind} rather than an API-Dump class.`,
      };
    }
    return {
      ok: false,
      error: `Roblox class '${query}' not found in API-Dump (${index.classCount} classes) or legacy table.`,
    };
  }

  if (!cls && legacyClass) {
    return {
      ok: true,
      foundInApiDump: false,
      legacyOnly: true,
      name: legacyClass.name,
      superclass: legacyClass.superclass || "Instance",
      superclassChain: legacyClass.superclass ? [legacyClass.superclass, "Instance", "Object"] : ["Instance", "Object"],
      tags: ["Deprecated", "Legacy"],
      deprecated: true,
      properties: (legacyClass.members || []).filter((m) => m.kind === "Property"),
      methods: (legacyClass.members || []).filter((m) => m.kind === "Function" || m.kind === "Method"),
      events: (legacyClass.members || []).filter((m) => m.kind === "Event"),
      callbacks: (legacyClass.members || []).filter((m) => m.kind === "Callback"),
      legacyNotes: [legacyClass],
    };
  }

  // Build superclass chain from cls up to root
  const chain = [];
  const visited = new Set();
  let cur = cls;
  while (cur && !visited.has(cur.name)) {
    visited.add(cur.name);
    chain.push(cur);
    cur = cur.superclass ? index.classesByName.get(cur.superclass) : null;
  }

  const classesToInspect = includeInherited ? chain : [cls];
  const properties = [];
  const methods = [];
  const events = [];
  const callbacks = [];
  const seenMembers = new Set();

  for (const c of classesToInspect) {
    for (const m of c.members) {
      if (!includeDeprecated && m.deprecated) continue;
      const mkey = `${m.memberType}:${m.name}`;
      if (seenMembers.has(mkey)) continue;
      seenMembers.add(mkey);
      const item = c.name === cls.name ? m : { ...m, inheritedFrom: c.name };
      if (m.memberType === "Property") properties.push(item);
      else if (m.memberType === "Function") methods.push(item);
      else if (m.memberType === "Event") events.push(item);
      else if (m.memberType === "Callback") callbacks.push(item);
    }
  }

  // Collect legacy aliases/notes for this class and its inheritance chain
  const legacyNotes = [];
  const seenLegacy = new Set();
  for (const c of classesToInspect) {
    for (const e of index.legacyByLower.get(c.name.toLowerCase()) || []) {
      const k = `${e.kind}:${e.owner || ""}:${e.name}`;
      if (!seenLegacy.has(k)) {
        seenLegacy.add(k);
        legacyNotes.push(e);
      }
    }
    for (const e of index.legacyByOwnerLower.get(c.name.toLowerCase()) || []) {
      const k = `${e.kind}:${e.owner || ""}:${e.name}`;
      if (!seenLegacy.has(k)) {
        seenLegacy.add(k);
        legacyNotes.push(e);
      }
    }
  }

  return {
    ok: true,
    foundInApiDump: true,
    name: cls.name,
    superclass: cls.superclass,
    superclassChain: chain.slice(1).map((c) => c.name),
    subclasses: (index.subclassesBySuper.get(cls.name) || []).slice().sort(),
    memoryCategory: cls.memoryCategory,
    tags: cls.tags,
    deprecated: cls.deprecated,
    counts: {
      properties: properties.length,
      methods: methods.length,
      events: events.length,
      callbacks: callbacks.length,
      total: properties.length + methods.length + events.length + callbacks.length,
    },
    properties,
    methods,
    events,
    callbacks,
    legacyNotes,
    meta: {
      apiDumpClasses: index.classCount,
      apiDumpEnums: index.enumCount,
      source: index.source,
    },
  };
}

/**
 * Search across all classes, members, enums, enum items, and legacy 2006-2026 APIs.
 */
export function searchApi(index, query, options = {}) {
  const { kind = "all", includeDeprecated = true, limit = 25 } = options;
  if (!query || typeof query !== "string" || !query.trim()) {
    return { ok: false, error: "Search query must be a non-empty string." };
  }
  const q = query.trim().toLowerCase();
  const maxResults = Math.max(1, Math.min(200, Number(limit) || 25));
  const want = (k) => kind === "all" || kind === k;

  const scored = [];
  const scoreMatch = (text) => {
    const l = text.toLowerCase();
    if (l === q) return 100;
    if (l.startsWith(q)) return 80;
    const idx = l.indexOf(q);
    if (idx !== -1) return 50 - Math.min(30, idx);
    return 0;
  };

  if (want("class")) {
    for (const cls of index.classesByName.values()) {
      if (!includeDeprecated && cls.deprecated) continue;
      const s = scoreMatch(cls.name);
      if (s > 0) {
        scored.push({
          score: s + 10,
          kind: "class",
          name: cls.name,
          superclass: cls.superclass,
          tags: cls.tags,
          deprecated: cls.deprecated,
          memberCount: cls.members.length,
        });
      }
    }
  }

  if (want("member") || want("property") || want("method") || want("event") || want("callback")) {
    for (const cls of index.classesByName.values()) {
      for (const m of cls.members) {
        if (!includeDeprecated && m.deprecated) continue;
        const mKind = m.memberType === "Function" ? "method" : m.memberType.toLowerCase();
        if (kind !== "all" && kind !== "member" && kind !== mKind) continue;
        const s = Math.max(scoreMatch(m.name), scoreMatch(`${cls.name}.${m.name}`) - 15);
        if (s > 0) {
          scored.push({
            score: s,
            kind: mKind,
            name: m.name,
            owner: cls.name,
            qualifiedName: `${cls.name}.${m.name}`,
            valueType: m.valueType || m.returnType || null,
            tags: m.tags,
            deprecated: m.deprecated,
          });
        }
      }
    }
  }

  if (want("enum")) {
    for (const en of index.enumsByName.values()) {
      if (!includeDeprecated && en.deprecated) continue;
      const s = scoreMatch(en.name);
      if (s > 0) {
        scored.push({
          score: s + 8,
          kind: "enum",
          name: en.name,
          itemCount: en.items.length,
          deprecated: en.deprecated,
        });
      }
      for (const it of en.items) {
        if (!includeDeprecated && it.deprecated) continue;
        const its = Math.max(scoreMatch(it.name), scoreMatch(`${en.name}.${it.name}`) - 10);
        if (its > 0) {
          scored.push({
            score: its - 5,
            kind: "enumItem",
            name: it.name,
            owner: en.name,
            qualifiedName: `Enum.${en.name}.${it.name}`,
            value: it.value,
            legacyNames: it.legacyNames,
            deprecated: it.deprecated,
          });
        }
      }
    }
  }

  if (want("legacy") || want("global")) {
    for (const leg of LEGACY_APIS) {
      if (kind === "global" && leg.kind !== "global") continue;
      const s = Math.max(
        scoreMatch(leg.name),
        leg.owner ? scoreMatch(`${leg.owner}.${leg.name}`) - 10 : 0,
        leg.summary.toLowerCase().includes(q) ? 25 : 0
      );
      if (s > 0) {
        scored.push({
          score: s + 12,
          kind: "legacy",
          legacyKind: leg.kind,
          name: leg.name,
          owner: leg.owner,
          era: leg.era,
          status: leg.status,
          replacement: leg.replacement,
          summary: leg.summary,
          deprecated: true,
        });
      }
    }
  }

  scored.sort((a, b) => b.score - a.score || a.name.localeCompare(b.name));
  const results = scored.slice(0, maxResults).map(({ score, ...rest }) => rest);

  return {
    ok: true,
    query: query.trim(),
    kind,
    totalMatches: scored.length,
    returned: results.length,
    results,
  };
}

/**
 * Look up full Enum & EnumItem values and legacy names.
 */
export function getEnumInfo(index, name) {
  if (!name || typeof name !== "string") {
    return { ok: false, error: "Enum name must be a non-empty string." };
  }
  const cleaned = name.trim().replace(/^Enum\./i, "");
  const en = index.enumsByName.get(cleaned) || index.enumsByLower.get(cleaned.toLowerCase());
  if (!en) {
    return {
      ok: false,
      error: `Roblox Enum '${cleaned}' not found in API-Dump (${index.enumCount} enums).`,
    };
  }
  return {
    ok: true,
    name: en.name,
    qualifiedName: `Enum.${en.name}`,
    tags: en.tags,
    deprecated: en.deprecated,
    itemCount: en.items.length,
    items: en.items,
  };
}
