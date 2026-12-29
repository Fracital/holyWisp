/* Hierarchical Roblox XML place (.rbxlx) serializer for Roblox Studio Web Shell. */

export interface RbxlxExplorerNode {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon?: string;
  source?: string;
  Source?: string;
  face?: string | number;
  Face?: string | number;
  texture?: string;
  Texture?: string;
  transparency?: number;
  Transparency?: number;
  locked?: boolean;
  Locked?: boolean;
  disabled?: boolean;
  Disabled?: boolean;
  part0?: string | number;
  Part0?: string | number;
  part0Id?: number;
  part1?: string | number;
  Part1?: string | number;
  part1Id?: number;
  studsPerTileU?: number;
  StudsPerTileU?: number;
  studsPerTileV?: number;
  StudsPerTileV?: number;
}

export interface RbxlxPart {
  id: number;
  name: string;
  className?: string;
  x?: number;
  y?: number;
  z?: number;
  sx?: number;
  sy?: number;
  sz?: number;
  rx?: number;
  ry?: number;
  rz?: number;
  r?: number;
  g?: number;
  b?: number;
  anchored?: boolean;
  canCollide?: boolean;
  locked?: boolean;
  material?: string | number;
  transparency?: number;
  parentId?: number;
}

export interface RbxlxPlaceState {
  placeTitle?: string;
  explorer?: readonly RbxlxExplorerNode[];
  parts?: readonly RbxlxPart[];
}

export interface RotationMatrix3x3 {
  r00: number;
  r01: number;
  r02: number;
  r10: number;
  r11: number;
  r12: number;
  r20: number;
  r21: number;
  r22: number;
}

export type ScriptSourceMap =
  | ReadonlyMap<number, string>
  | Readonly<Record<number, string>>
  | Readonly<Record<string, string>>;

export type PropOverrideMap =
  | ReadonlyMap<number, Record<string, unknown>>
  | Readonly<Record<number, Record<string, unknown>>>;

export const MATERIAL_ENUM_TOKENS: Readonly<Record<string, number>> = {
  Plastic: 256,
  SmoothPlastic: 272,
  Neon: 288,
  Wood: 512,
  WoodPlanks: 528,
  Marble: 784,
  Basalt: 788,
  Slate: 800,
  CrackedLava: 804,
  Concrete: 816,
  Limestone: 820,
  Granite: 832,
  Pavement: 836,
  Brick: 848,
  Pebble: 864,
  Cobblestone: 880,
  Rock: 896,
  Sandstone: 912,
  CorrodedMetal: 1040,
  DiamondPlate: 1056,
  Foil: 1072,
  Metal: 1088,
  Grass: 1280,
  LeafyGrass: 1284,
  Sand: 1296,
  Fabric: 1312,
  Snow: 1328,
  Mud: 1344,
  Ground: 1360,
  Asphalt: 1376,
  Salt: 1392,
  Ice: 1536,
  Glacier: 1552,
  Glass: 1568,
  ForceField: 1584,
  Air: 1792,
  Water: 2048,
  Cardboard: 2304,
  Carpet: 2305,
  CeramicTiles: 2306,
  ClayRoofTiles: 2307,
  RoofShingles: 2308,
  Leather: 2309,
  Plaster: 2310,
  Rubber: 2311,
};

export const NORMAL_ID_TOKENS: Readonly<Record<string, number>> = {
  Right: 0,
  Top: 1,
  Back: 2,
  Left: 3,
  Bottom: 4,
  Front: 5,
};

const PART_CLASSES = new Set<string>([
  'Part',
  'MeshPart',
  'WedgePart',
  'CornerWedgePart',
  'TrussPart',
  'SpawnLocation',
  'Seat',
  'VehicleSeat',
  'UnionOperation',
  'NegateOperation',
  'FlagStand',
  'SkateboardPlatform',
]);

const SCRIPT_CLASSES = new Set<string>(['Script', 'LocalScript', 'ModuleScript']);

const JOINT_CLASSES = new Set<string>([
  'WeldConstraint',
  'Weld',
  'Motor6D',
  'Motor',
  'Snap',
  'Glue',
  'ManualWeld',
  'ManualGlue',
  'Rotate',
  'RotateP',
  'RotateV',
  'RigidConstraint',
  'HingeConstraint',
  'BallSocketConstraint',
  'PrismaticConstraint',
  'CylindricalConstraint',
  'RopeConstraint',
  'RodConstraint',
  'SpringConstraint',
  'TorsionSpringConstraint',
  'UniversalConstraint',
  'PlaneConstraint',
  'NoCollisionConstraint',
  'AlignPosition',
  'AlignOrientation',
  'LinearVelocity',
  'AngularVelocity',
  'LineForce',
  'VectorForce',
  'Torque',
]);

export function escapeXml(value: string): string {
  return String(value)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&apos;');
}

export function wrapCdata(value: string): string {
  return `<![CDATA[${String(value).replace(/\]\]>/g, ']]]]><![CDATA[>')}]]>`;
}

function sanitizeXmlComment(value: string): string {
  return String(value).replace(/--+/g, '-').replace(/-$/, '');
}

function cleanZero(n: number): number {
  if (!Number.isFinite(n) || Math.abs(n) < 1e-7) return 0;
  return n;
}

function fmtFloat(n: number, decimals = 6): string {
  const v = cleanZero(n);
  if (v === 0) return '0';
  if (Math.abs(v - 1) < 1e-7) return '1';
  if (Math.abs(v + 1) < 1e-7) return '-1';
  return Number(v.toFixed(decimals)).toString();
}

/**
 * Converts Euler XYZ angles in degrees to a 3x3 row-major rotation matrix
 * matching Roblox CFrame.fromEulerAnglesXYZ(rad(rx), rad(ry), rad(rz)).
 */
export function eulerDegToRotationMatrix(
  rxDeg = 0,
  ryDeg = 0,
  rzDeg = 0,
): RotationMatrix3x3 {
  const degToRad = Math.PI / 180;
  const rx = (Number.isFinite(rxDeg) ? rxDeg : 0) * degToRad;
  const ry = (Number.isFinite(ryDeg) ? ryDeg : 0) * degToRad;
  const rz = (Number.isFinite(rzDeg) ? rzDeg : 0) * degToRad;

  const cx = Math.cos(rx);
  const sx = Math.sin(rx);
  const cy = Math.cos(ry);
  const sy = Math.sin(ry);
  const cz = Math.cos(rz);
  const sz = Math.sin(rz);

  return {
    r00: cleanZero(cy * cz),
    r01: cleanZero(-cy * sz),
    r02: cleanZero(sy),
    r10: cleanZero(cx * sz + sx * sy * cz),
    r11: cleanZero(cx * cz - sx * sy * sz),
    r12: cleanZero(-sx * cy),
    r20: cleanZero(sx * sz - cx * sy * cz),
    r21: cleanZero(sx * cz + cx * sy * sz),
    r22: cleanZero(cx * cy),
  };
}

/**
 * Packs 0..255 RGB channels into Roblox's Color3uint8 unsigned 32-bit integer
 * format (0xFF000000 | (R << 16) | (G << 8) | B).
 */
export function rgbToColor3uint8(r = 163, g = 162, b = 165): number {
  const cr = Math.max(0, Math.min(255, Math.round(Number.isFinite(r) ? r : 163)));
  const cg = Math.max(0, Math.min(255, Math.round(Number.isFinite(g) ? g : 162)));
  const cb = Math.max(0, Math.min(255, Math.round(Number.isFinite(b) ? b : 165)));
  return ((0xff << 24) | (cr << 16) | (cg << 8) | cb) >>> 0;
}

function resolveMaterialToken(material: unknown): number {
  if (typeof material === 'number' && Number.isFinite(material)) {
    return Math.trunc(material);
  }
  if (typeof material === 'string') {
    const trimmed = material.trim();
    if (trimmed in MATERIAL_ENUM_TOKENS) {
      return MATERIAL_ENUM_TOKENS[trimmed];
    }
    const lower = trimmed.toLowerCase();
    for (const [k, v] of Object.entries(MATERIAL_ENUM_TOKENS)) {
      if (k.toLowerCase() === lower) return v;
    }
    const asNum = Number(trimmed);
    if (Number.isFinite(asNum) && trimmed.length > 0) return Math.trunc(asNum);
  }
  return MATERIAL_ENUM_TOKENS.Plastic;
}

function resolveNormalIdToken(face: unknown): number {
  if (typeof face === 'number' && Number.isFinite(face)) {
    const n = Math.trunc(face);
    return n >= 0 && n <= 5 ? n : NORMAL_ID_TOKENS.Front;
  }
  if (typeof face === 'string') {
    const trimmed = face.trim();
    if (trimmed in NORMAL_ID_TOKENS) {
      return NORMAL_ID_TOKENS[trimmed];
    }
    const lower = trimmed.toLowerCase();
    for (const [k, v] of Object.entries(NORMAL_ID_TOKENS)) {
      if (k.toLowerCase() === lower) return v;
    }
    const asNum = Number(trimmed);
    if (Number.isFinite(asNum) && trimmed.length > 0) {
      const n = Math.trunc(asNum);
      if (n >= 0 && n <= 5) return n;
    }
  }
  return NORMAL_ID_TOKENS.Front;
}

function lookupScriptSource(
  id: number,
  scriptSources?: ScriptSourceMap | null,
): string | undefined {
  if (!scriptSources) return undefined;
  if (typeof (scriptSources as ReadonlyMap<number, string>).get === 'function') {
    return (scriptSources as ReadonlyMap<number, string>).get(id);
  }
  const rec = scriptSources as Record<string, string>;
  if (Object.prototype.hasOwnProperty.call(rec, String(id))) {
    return rec[String(id)];
  }
  return undefined;
}

function lookupPropOverride(
  id: number,
  propOverrides?: PropOverrideMap | null,
): Record<string, unknown> | undefined {
  if (!propOverrides) return undefined;
  if (typeof (propOverrides as ReadonlyMap<number, Record<string, unknown>>).get === 'function') {
    return (propOverrides as ReadonlyMap<number, Record<string, unknown>>).get(id);
  }
  const rec = propOverrides as Record<string, Record<string, unknown>>;
  if (Object.prototype.hasOwnProperty.call(rec, String(id))) {
    return rec[String(id)];
  }
  return undefined;
}

function isJointClass(className: string): boolean {
  return JOINT_CLASSES.has(className) || className.endsWith('Constraint');
}

function nodeReferent(node: RbxlxExplorerNode): string {
  if (node.parentId <= 0 && node.className === 'Workspace' && node.id <= 0) {
    return 'RBXWORKSPACE';
  }
  return `RBX${node.id}`;
}

/**
 * Serializes a Roblox Studio place state into a hierarchical Roblox XML (.rbxlx)
 * document preserving services, nested containers, parts, scripts, decals,
 * textures, and joint/constraint references.
 */
export function serializePlaceToRbxlx(
  st: RbxlxPlaceState | null | undefined,
  scriptSources?: ScriptSourceMap | null,
  propOverrides?: PropOverrideMap | null,
): string {
  const explorerList = Array.isArray(st?.explorer) ? st!.explorer : [];
  const partsList = Array.isArray(st?.parts) ? st!.parts : [];

  const nodeById = new Map<number, RbxlxExplorerNode>();
  const childrenByParent = new Map<number, RbxlxExplorerNode[]>();
  const partById = new Map<number, RbxlxPart>();
  const nodeByName = new Map<string, RbxlxExplorerNode>();

  for (const p of partsList) {
    partById.set(p.id, p);
  }

  for (const n of explorerList) {
    nodeById.set(n.id, n);
    if (n.name && !nodeByName.has(n.name)) {
      nodeByName.set(n.name, n);
    }
  }

  // Ensure a Workspace root exists if there are orphan parts or an empty place.
  let workspaceNode: RbxlxExplorerNode | undefined;
  for (const n of explorerList) {
    if (n.parentId === 0 && n.className === 'Workspace') {
      workspaceNode = n;
      break;
    }
  }

  let nextSyntheticId = 1;
  for (const id of nodeById.keys()) {
    if (id >= nextSyntheticId) nextSyntheticId = id + 1;
  }
  for (const id of partById.keys()) {
    if (id >= nextSyntheticId) nextSyntheticId = id + 1;
  }

  const allNodes: RbxlxExplorerNode[] = explorerList.slice();
  if (!workspaceNode && (allNodes.length === 0 || partsList.some((p) => !nodeById.has(p.id)))) {
    workspaceNode = {
      id: 0,
      parentId: -1,
      name: 'Workspace',
      className: 'Workspace',
    };
    allNodes.unshift(workspaceNode);
    nodeById.set(workspaceNode.id, workspaceNode);
  }

  // Merge any parts that were not already represented in explorerList.
  for (const p of partsList) {
    if (nodeById.has(p.id)) continue;
    const targetParent =
      p.parentId !== undefined && nodeById.has(p.parentId)
        ? p.parentId
        : workspaceNode
          ? workspaceNode.id
          : 0;
    const partId = Number.isFinite(p.id) && p.id > 0 ? p.id : nextSyntheticId++;
    const syntheticNode: RbxlxExplorerNode = {
      id: partId,
      parentId: targetParent,
      name: p.name || 'Part',
      className: p.className || 'Part',
    };
    allNodes.push(syntheticNode);
    nodeById.set(partId, syntheticNode);
    partById.set(partId, p);
    if (syntheticNode.name && !nodeByName.has(syntheticNode.name)) {
      nodeByName.set(syntheticNode.name, syntheticNode);
    }
  }

  const roots: RbxlxExplorerNode[] = [];
  for (const n of allNodes) {
    if (n.parentId <= 0 || n.parentId === n.id || !nodeById.has(n.parentId)) {
      if (n.parentId === -1 || n.parentId === 0 || !nodeById.has(n.parentId)) {
        roots.push(n);
        continue;
      }
    }
    let list = childrenByParent.get(n.parentId);
    if (!list) {
      list = [];
      childrenByParent.set(n.parentId, list);
    }
    list.push(n);
  }

  const resolvePartRef = (raw: unknown): { ref: string; label: string } | null => {
    if (raw === undefined || raw === null || raw === '') return null;
    if (typeof raw === 'number' && Number.isFinite(raw)) {
      const target = nodeById.get(raw);
      if (target) return { ref: nodeReferent(target), label: target.name || `RBX${raw}` };
      return { ref: `RBX${raw}`, label: `RBX${raw}` };
    }
    if (typeof raw === 'string') {
      const trimmed = raw.trim();
      if (!trimmed) return null;
      const asNum = Number(trimmed);
      if (Number.isFinite(asNum) && nodeById.has(asNum)) {
        const target = nodeById.get(asNum)!;
        return { ref: nodeReferent(target), label: target.name || trimmed };
      }
      const byName = nodeByName.get(trimmed);
      if (byName) {
        return { ref: nodeReferent(byName), label: byName.name };
      }
      return { ref: 'null', label: trimmed };
    }
    return null;
  };

  const visited = new Set<number>();

  const renderNode = (node: RbxlxExplorerNode, depth: number): string => {
    if (visited.has(node.id)) return '';
    visited.add(node.id);

    const indent = '  '.repeat(depth);
    const propIndent = '  '.repeat(depth + 1);
    const fieldIndent = '  '.repeat(depth + 2);
    const cls = node.className || 'Instance';
    const ref = nodeReferent(node);
    const override = lookupPropOverride(node.id, propOverrides);
    const part = partById.get(node.id);

    const propLines: string[] = [];
    propLines.push(`${fieldIndent}<string name="Name">${escapeXml(node.name || cls)}</string>`);

    if (part || PART_CLASSES.has(cls)) {
      const anchored =
        override?.Anchored !== undefined ? Boolean(override.Anchored) : Boolean(part?.anchored);
      const canCollide =
        override?.CanCollide !== undefined
          ? Boolean(override.CanCollide)
          : part?.canCollide !== undefined
            ? Boolean(part.canCollide)
            : true;
      const locked =
        override?.Locked !== undefined
          ? Boolean(override.Locked)
          : part?.locked !== undefined
            ? Boolean(part.locked)
            : Boolean(node.Locked ?? node.locked ?? false);
      const transparencyRaw =
        override?.Transparency ?? part?.transparency ?? node.Transparency ?? node.transparency ?? 0;
      const transparency = Number.isFinite(Number(transparencyRaw))
        ? Math.max(0, Math.min(1, Number(transparencyRaw)))
        : 0;
      const materialToken = resolveMaterialToken(override?.Material ?? part?.material ?? 'Plastic');
      const color3u8 = rgbToColor3uint8(part?.r, part?.g, part?.b);

      const sx = Number.isFinite(Number(part?.sx)) ? Number(part!.sx) : 4;
      const sy = Number.isFinite(Number(part?.sy)) ? Number(part!.sy) : 1;
      const sz = Number.isFinite(Number(part?.sz)) ? Number(part!.sz) : 2;
      const x = Number.isFinite(Number(part?.x)) ? Number(part!.x) : 0;
      const y = Number.isFinite(Number(part?.y)) ? Number(part!.y) : 0;
      const z = Number.isFinite(Number(part?.z)) ? Number(part!.z) : 0;
      const rot = eulerDegToRotationMatrix(part?.rx ?? 0, part?.ry ?? 0, part?.rz ?? 0);

      propLines.push(`${fieldIndent}<bool name="Anchored">${anchored ? 'true' : 'false'}</bool>`);
      propLines.push(
        `${fieldIndent}<bool name="CanCollide">${canCollide ? 'true' : 'false'}</bool>`,
      );
      propLines.push(`${fieldIndent}<bool name="Locked">${locked ? 'true' : 'false'}</bool>`);
      propLines.push(
        `${fieldIndent}<float name="Transparency">${fmtFloat(transparency, 4)}</float>`,
      );
      propLines.push(`${fieldIndent}<token name="Material">${materialToken}</token>`);
      propLines.push(`${fieldIndent}<Color3uint8 name="Color3uint8">${color3u8}</Color3uint8>`);
      propLines.push(
        `${fieldIndent}<Vector3 name="size"><X>${fmtFloat(sx, 4)}</X><Y>${fmtFloat(sy, 4)}</Y><Z>${fmtFloat(sz, 4)}</Z></Vector3>`,
      );
      propLines.push(
        `${fieldIndent}<CoordinateFrame name="CFrame">` +
          `<X>${fmtFloat(x, 4)}</X><Y>${fmtFloat(y, 4)}</Y><Z>${fmtFloat(z, 4)}</Z>` +
          `<R00>${fmtFloat(rot.r00)}</R00><R01>${fmtFloat(rot.r01)}</R01><R02>${fmtFloat(rot.r02)}</R02>` +
          `<R10>${fmtFloat(rot.r10)}</R10><R11>${fmtFloat(rot.r11)}</R11><R12>${fmtFloat(rot.r12)}</R12>` +
          `<R20>${fmtFloat(rot.r20)}</R20><R21>${fmtFloat(rot.r21)}</R21><R22>${fmtFloat(rot.r22)}</R22>` +
          `</CoordinateFrame>`,
      );
    } else if (SCRIPT_CLASSES.has(cls)) {
      const source =
        lookupScriptSource(node.id, scriptSources) ??
        (typeof override?.Source === 'string' ? override.Source : undefined) ??
        node.Source ??
        node.source ??
        '';
      propLines.push(`${fieldIndent}<ProtectedString name="Source">${wrapCdata(source)}</ProtectedString>`);
      if (cls !== 'ModuleScript') {
        const disabled =
          override?.Disabled !== undefined
            ? Boolean(override.Disabled)
            : Boolean(node.Disabled ?? node.disabled ?? false);
        propLines.push(`${fieldIndent}<bool name="Disabled">${disabled ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'Decal' || cls === 'Texture') {
      const faceToken = resolveNormalIdToken(override?.Face ?? override?.face ?? node.Face ?? node.face);
      const rawTex = override?.Texture ?? override?.texture ?? node.Texture ?? node.texture ?? '';
      const texStr = typeof rawTex === 'string' ? rawTex.trim() : '';
      const transRaw =
        override?.Transparency ?? override?.transparency ?? node.Transparency ?? node.transparency ?? 0;
      const trans = Number.isFinite(Number(transRaw))
        ? Math.max(0, Math.min(1, Number(transRaw)))
        : 0;

      propLines.push(`${fieldIndent}<token name="Face">${faceToken}</token>`);
      if (texStr) {
        propLines.push(
          `${fieldIndent}<Content name="Texture"><url>${escapeXml(texStr)}</url></Content>`,
        );
      } else {
        propLines.push(`${fieldIndent}<Content name="Texture"><null></null></Content>`);
      }
      propLines.push(`${fieldIndent}<float name="Transparency">${fmtFloat(trans, 4)}</float>`);
      if (cls === 'Texture') {
        const tileU = Number(override?.StudsPerTileU ?? node.StudsPerTileU ?? node.studsPerTileU ?? 2);
        const tileV = Number(override?.StudsPerTileV ?? node.StudsPerTileV ?? node.studsPerTileV ?? 2);
        propLines.push(
          `${fieldIndent}<float name="StudsPerTileU">${fmtFloat(Number.isFinite(tileU) && tileU > 0 ? tileU : 2, 4)}</float>`,
        );
        propLines.push(
          `${fieldIndent}<float name="StudsPerTileV">${fmtFloat(Number.isFinite(tileV) && tileV > 0 ? tileV : 2, 4)}</float>`,
        );
      }
    } else if (isJointClass(cls)) {
      const rawPart0 =
        override?.Part0 ??
        node.Part0 ??
        node.part0 ??
        node.part0Id ??
        (partById.has(node.parentId) ? node.parentId : undefined);
      const rawPart1 = override?.Part1 ?? node.Part1 ?? node.part1 ?? node.part1Id;
      const resolved0 = resolvePartRef(rawPart0);
      const resolved1 = resolvePartRef(rawPart1);

      propLines.push(
        `${fieldIndent}<Ref name="Part0">${escapeXml(resolved0 ? resolved0.ref : 'null')}</Ref>`,
      );
      propLines.push(
        `${fieldIndent}<Ref name="Part1">${escapeXml(resolved1 ? resolved1.ref : 'null')}</Ref>`,
      );
      if (resolved0 || resolved1) {
        const note0 = sanitizeXmlComment(resolved0 ? resolved0.label : 'nil');
        const note1 = sanitizeXmlComment(resolved1 ? resolved1.label : 'nil');
        propLines.push(`${fieldIndent}<!-- Joint Part0=${note0} Part1=${note1} -->`);
      }
    }

    const lines: string[] = [];
    lines.push(`${indent}<Item class="${escapeXml(cls)}" referent="${escapeXml(ref)}">`);
    lines.push(`${propIndent}<Properties>`);
    lines.push(...propLines);
    lines.push(`${propIndent}</Properties>`);

    const kids = childrenByParent.get(node.id) || [];
    for (const child of kids) {
      const rendered = renderNode(child, depth + 1);
      if (rendered) lines.push(rendered);
    }

    lines.push(`${indent}</Item>`);
    return lines.join('\n');
  };

  const renderedRoots = roots
    .map((root) => renderNode(root, 1))
    .filter((block) => block.length > 0);

  return [
    '<?xml version="1.0" encoding="utf-8"?>',
    '<roblox xmlns:xmime="http://www.w3.org/2005/05/xmlmime" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:noNamespaceSchemaLocation="http://www.roblox.com/roblox.xsd" version="4">',
    '  <External>null</External>',
    '  <External>nil</External>',
    ...renderedRoots,
    '</roblox>',
    '',
  ].join('\n');
}
