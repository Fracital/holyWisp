import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  indentLuauSelection,
  outdentLuauSelection,
  moveLuauLines,
  duplicateLuauLines,
} from '../src/lib/studio-script-actions.ts';
import {
  REFLECTION_EXPLORER_IMAGE_INDEX,
  REFLECTION_EXPLORER_ORDER,
  EXPLORER_SERVICE_ORDER,
  getExplorerImageIndex,
  getExplorerOrder,
  compareExplorerNodes,
  sortExplorerChildren,
} from '../src/lib/studio-explorer.ts';
import {
  serializePlaceToRbxlx,
  parseRbxlxToPlace,
  eulerDegToRotationMatrix,
  rotationMatrixToEulerDeg,
  rgbToColor3uint8,
  color3uint8ToRgb,
  escapeXml,
  unescapeXml,
  wrapCdata,
} from '../src/lib/studio-rbxlx.ts';

const REFLECTION_XML_PATH = '/home/user/.cache/vibeos-roblox-studio64/stage/ReflectionMetadata.xml';

function parseReflectionMetadataXml(xmlText) {
  const classes = new Map();
  const re = /<Item class="ReflectionMetadataClass"[^>]*>\s*<Properties>([\s\S]*?)<\/Properties>/g;
  let match;
  while ((match = re.exec(xmlText)) !== null) {
    const props = match[1];
    const readProp = (name) => {
      const pm = new RegExp(`<string name="${name}">([^<]*)</string>`).exec(props);
      return pm ? pm[1] : undefined;
    };
    const name = readProp('Name');
    if (!name) continue;
    const rawImg = readProp('ExplorerImageIndex');
    const rawOrder = readProp('ExplorerOrder');
    const rawCat = readProp('ClassCategory');
    classes.set(name, {
      name,
      explorerImageIndex: rawImg !== undefined && rawImg !== '' ? Number(rawImg) : null,
      explorerOrder: rawOrder !== undefined && rawOrder !== '' ? Number(rawOrder) : null,
      classCategory: rawCat || 'Uncategorized',
    });
  }
  return classes;
}

// ============================================================================
// Script Editor Editing Actions
// ============================================================================

test('indentLuauSelection inserts spaces or tabs at a collapsed caret', () => {
  const spaceSrc = 'local a = 1\n    print(a)';
  const caret = spaceSrc.indexOf('print');
  const resSpace = indentLuauSelection(spaceSrc, caret, caret);
  assert.equal(resSpace.text, 'local a = 1\n        print(a)');
  assert.equal(resSpace.selStart, caret + 4);
  assert.equal(resSpace.selEnd, caret + 4);

  const tabSrc = 'local function f()\n\treturn 1\nend';
  const tabCaret = tabSrc.indexOf('return');
  const resTab = indentLuauSelection(tabSrc, tabCaret, tabCaret);
  assert.equal(resTab.text, 'local function f()\n\t\treturn 1\nend');
  assert.equal(resTab.selStart, tabCaret + 1);
  assert.equal(resTab.selEnd, tabCaret + 1);

  const custom = indentLuauSelection('local x = 1', 0, 0, { tabSize: 2 });
  assert.equal(custom.text, '  local x = 1');
  assert.equal(custom.selStart, 2);
  assert.equal(custom.selEnd, 2);
});

test('indentLuauSelection and outdentLuauSelection round-trip single-line and multi-line selections', () => {
  const src = [
    'local function demo()',
    'print(1)',
    '',
    'print(2)',
    'end',
  ].join('\n');

  const start = src.indexOf('print(1)');
  const end = src.indexOf('print(2)') + 'print(2)'.length;
  const indented = indentLuauSelection(src, start, end);
  assert.equal(
    indented.text,
    [
      'local function demo()',
      '    print(1)',
      '',
      '    print(2)',
      'end',
    ].join('\n'),
  );
  assert.equal(indented.selStart, start);
  assert.equal(indented.text.slice(indented.selStart, indented.selEnd), '    print(1)\n\n    print(2)');

  const outdented = outdentLuauSelection(indented.text, indented.selStart, indented.selEnd);
  assert.equal(outdented.text, src);
  assert.equal(outdented.selStart, start);
  assert.equal(outdented.selEnd, end);
});

test('indentLuauSelection preserves mid-line selection, reversed ranges, and trailing newline boundary', () => {
  const src = '  alpha\n  beta\n  gamma';
  const a = src.indexOf('alpha');
  const b = a + 'alpha'.length;
  const indMid = indentLuauSelection(src, b, a); // reversed range
  assert.equal(indMid.text, '      alpha\n  beta\n  gamma');
  assert.equal(indMid.text.slice(indMid.selStart, indMid.selEnd), 'alpha');

  // Selection ends right after first line's trailing '\n'
  const nlEnd = src.indexOf('\n') + 1;
  const indBoundary = indentLuauSelection(src, 0, nlEnd, { indentUnit: '\t' });
  assert.equal(indBoundary.text, '\t  alpha\n  beta\n  gamma');
  assert.equal(indBoundary.selStart, 0);
  assert.equal(indBoundary.selEnd, nlEnd + 1);
});

test('outdentLuauSelection handles tabs, partial space indents, collapsed caret, and zero-indent no-op', () => {
  const tabbed = '\t\tlocal x = 1';
  const caretInText = tabbed.indexOf('x');
  const resTab = outdentLuauSelection(tabbed, caretInText, caretInText);
  assert.equal(resTab.text, '\tlocal x = 1');
  assert.equal(resTab.text[resTab.selStart], 'x');
  assert.equal(resTab.selStart, resTab.selEnd);

  const partial = '  local y = 2';
  const resPartial = outdentLuauSelection(partial, 1, 1);
  assert.equal(resPartial.text, 'local y = 2');
  assert.equal(resPartial.selStart, 0);
  assert.equal(resPartial.selEnd, 0);

  const mixed = '\tline1\n  line2\n    line3\nline4';
  const resMixed = outdentLuauSelection(mixed, 0, mixed.length, { tabSize: 4 });
  assert.equal(resMixed.text, 'line1\nline2\nline3\nline4');
  assert.equal(resMixed.selStart, 0);
  assert.equal(resMixed.selEnd, resMixed.text.length);

  const zero = 'local a = 1\nlocal b = 2';
  const resZero = outdentLuauSelection(zero, 2, 10);
  assert.equal(resZero.text, zero);
  assert.equal(resZero.selStart, 2);
  assert.equal(resZero.selEnd, 10);
});

test('moveLuauLines moves single and multi-line selections up/down with exact caret preservation', () => {
  const src = 'local a = 1\nlocal b = 2\nlocal c = 3';
  const caretOnB = src.indexOf('b');

  const movedUp = moveLuauLines(src, caretOnB, caretOnB, 'up');
  assert.equal(movedUp.text, 'local b = 2\nlocal a = 1\nlocal c = 3');
  assert.equal(movedUp.text[movedUp.selStart], 'b');
  assert.equal(movedUp.selStart, movedUp.selEnd);

  const movedBack = moveLuauLines(movedUp.text, movedUp.selStart, movedUp.selEnd, 'down');
  assert.equal(movedBack.text, src);
  assert.equal(movedBack.selStart, caretOnB);
  assert.equal(movedBack.selEnd, caretOnB);

  // Multi-line block move up and down
  const blockStart = src.indexOf('local b');
  const blockEnd = src.indexOf('3') + 1;
  const blockUp = moveLuauLines(src, blockEnd, blockStart, 'up'); // reversed range
  assert.equal(blockUp.text, 'local b = 2\nlocal c = 3\nlocal a = 1');
  assert.equal(blockUp.text.slice(blockUp.selStart, blockUp.selEnd), 'local b = 2\nlocal c = 3');

  const blockDown = moveLuauLines(blockUp.text, blockUp.selStart, blockUp.selEnd, 'down');
  assert.equal(blockDown.text, src);
  assert.equal(blockDown.text.slice(blockDown.selStart, blockDown.selEnd), 'local b = 2\nlocal c = 3');
});

test('moveLuauLines respects top/bottom boundaries and trailing newline clamping', () => {
  const src = 'first\nsecond';
  const topNoOp = moveLuauLines(src, 2, 2, 'up');
  assert.deepEqual(topNoOp, { text: src, selStart: 2, selEnd: 2 });

  const botNoOp = moveLuauLines(src, 8, 12, 'down');
  assert.deepEqual(botNoOp, { text: src, selStart: 8, selEnd: 12 });

  // Trailing newline selection moved down onto the last line (no trailing '\n')
  const movedTrailing = moveLuauLines(src, 0, 6, 'down');
  assert.equal(movedTrailing.text, 'second\nfirst');
  assert.equal(movedTrailing.selStart, 7);
  assert.equal(movedTrailing.selEnd, movedTrailing.text.length);
});

test('duplicateLuauLines duplicates single and multi-line blocks down and up with caret/selection preserved', () => {
  const src = 'local a = 1\nlocal b = 2\nlocal c = 3';
  const caretOnA = src.indexOf('a');

  const dupDown = duplicateLuauLines(src, caretOnA, caretOnA, 'down');
  assert.equal(dupDown.text, 'local a = 1\nlocal a = 1\nlocal b = 2\nlocal c = 3');
  assert.equal(dupDown.selStart, caretOnA + 'local a = 1\n'.length);
  assert.equal(dupDown.selEnd, dupDown.selStart);
  assert.equal(dupDown.text[dupDown.selStart], 'a');

  const caretOnB = src.indexOf('b');
  const dupUp = duplicateLuauLines(src, caretOnB, caretOnB, 'up');
  assert.equal(dupUp.text, 'local a = 1\nlocal b = 2\nlocal b = 2\nlocal c = 3');
  assert.equal(dupUp.selStart, caretOnB);
  assert.equal(dupUp.selEnd, caretOnB);
  assert.equal(dupUp.text[dupUp.selStart], 'b');

  // Multi-line selection duplicate down
  const selStart = src.indexOf('local a');
  const selEnd = src.indexOf('local b = 2') + 'local b = 2'.length;
  const dupBlock = duplicateLuauLines(src, selStart, selEnd);
  assert.equal(
    dupBlock.text,
    'local a = 1\nlocal b = 2\nlocal a = 1\nlocal b = 2\nlocal c = 3',
  );
  assert.equal(dupBlock.text.slice(dupBlock.selStart, dupBlock.selEnd), 'local a = 1\nlocal b = 2');

  // Single-line document with no newlines
  const single = 'return true';
  const dupSingle = duplicateLuauLines(single, 7, 11);
  assert.equal(dupSingle.text, 'return true\nreturn true');
  assert.equal(dupSingle.text.slice(dupSingle.selStart, dupSingle.selEnd), 'true');
});

// ============================================================================
// Explorer Metadata & Service Order Parity
// ============================================================================

test('studio-explorer exports canonical ExplorerImageIndex, ExplorerOrder, and deterministic sorting', () => {
  assert.equal(getExplorerImageIndex('Part'), 1);
  assert.equal(getExplorerImageIndex('Model'), 2);
  assert.equal(getExplorerImageIndex('Camera'), 5);
  assert.equal(getExplorerImageIndex('Script'), 6);
  assert.equal(getExplorerImageIndex('Humanoid'), 9);
  assert.equal(getExplorerImageIndex('LocalScript'), 18);
  assert.equal(getExplorerImageIndex('Workspace'), 19);
  assert.equal(getExplorerImageIndex('ScreenGui'), 47);
  assert.equal(getExplorerImageIndex('Frame'), 48);
  assert.equal(getExplorerImageIndex('TextLabel'), 50);
  assert.equal(getExplorerImageIndex('MeshPart'), 73);
  assert.equal(getExplorerImageIndex('RemoteEvent'), 75);
  assert.equal(getExplorerImageIndex('ModuleScript'), 76);
  assert.equal(getExplorerImageIndex('Folder'), 77);
  assert.equal(getExplorerImageIndex('ProximityPrompt'), 124);
  assert.equal(getExplorerImageIndex('UnknownCustomClass'), 0);

  assert.equal(getExplorerOrder('Workspace'), 5);
  assert.equal(getExplorerOrder('Players'), 20);
  assert.equal(getExplorerOrder('Lighting'), 30);
  assert.equal(getExplorerOrder('Teams'), 140);
  assert.equal(getExplorerOrder('SoundService'), 500);
  assert.equal(getExplorerOrder('TextChatService'), 511);
  assert.equal(getExplorerOrder('LocalizationService'), 530);
  assert.equal(getExplorerOrder('TestService'), 1000);
  assert.equal(getExplorerOrder('UnknownCustomClass'), 1000);

  const unsorted = [
    { name: 'TestService', className: 'TestService' },
    { name: 'SoundService', className: 'SoundService' },
    { name: 'Lighting', className: 'Lighting' },
    { name: 'Workspace', className: 'Workspace' },
    { name: 'Players', className: 'Players' },
    { name: 'ReplicatedStorage', className: 'ReplicatedStorage' },
    { name: 'Teams', className: 'Teams' },
  ];
  const sorted = sortExplorerChildren(unsorted).map((n) => n.className);
  assert.deepEqual(sorted, [
    'Workspace',
    'Players',
    'Lighting',
    'ReplicatedStorage',
    'Teams',
    'SoundService',
    'TestService',
  ]);
  assert.ok(compareExplorerNodes({ className: 'Camera', name: 'Camera' }, { className: 'Part', name: 'Baseplate' }) < 0);
});

test('studio-explorer.ts and studio-menus.ts match staged Roblox Studio 0.751 ReflectionMetadata.xml', (t) => {
  if (!fs.existsSync(REFLECTION_XML_PATH)) {
    t.skip(`Staged ReflectionMetadata.xml not present at ${REFLECTION_XML_PATH}`);
    return;
  }

  const xmlText = fs.readFileSync(REFLECTION_XML_PATH, 'utf8');
  const xmlClasses = parseReflectionMetadataXml(xmlText);
  assert.ok(xmlClasses.size >= 400, `expected >= 400 ReflectionMetadataClass entries, got ${xmlClasses.size}`);

  // 1. Cross-check every ExplorerImageIndex entry
  let expectedImgCount = 0;
  for (const [name, meta] of xmlClasses.entries()) {
    if (meta.explorerImageIndex !== null) {
      expectedImgCount++;
      assert.equal(
        REFLECTION_EXPLORER_IMAGE_INDEX[name],
        meta.explorerImageIndex,
        `ExplorerImageIndex mismatch for ${name}`,
      );
    }
  }
  assert.equal(Object.keys(REFLECTION_EXPLORER_IMAGE_INDEX).length, expectedImgCount);

  // 2. Cross-check every ExplorerOrder entry
  let expectedOrderCount = 0;
  for (const [name, meta] of xmlClasses.entries()) {
    if (meta.explorerOrder !== null) {
      expectedOrderCount++;
      assert.equal(
        REFLECTION_EXPLORER_ORDER[name],
        meta.explorerOrder,
        `ExplorerOrder mismatch for ${name}`,
      );
    }
  }
  assert.equal(Object.keys(REFLECTION_EXPLORER_ORDER).length, expectedOrderCount);

  // 3. Verify EXPLORER_SERVICE_ORDER matches ascending (ExplorerOrder, Name) from XML
  for (let i = 1; i < EXPLORER_SERVICE_ORDER.length; i++) {
    const prev = EXPLORER_SERVICE_ORDER[i - 1];
    const curr = EXPLORER_SERVICE_ORDER[i];
    const prevOrder = xmlClasses.get(prev)?.explorerOrder ?? 1000;
    const currOrder = xmlClasses.get(curr)?.explorerOrder ?? 1000;
    assert.ok(
      prevOrder < currOrder || (prevOrder === currOrder && prev.localeCompare(curr) < 0),
      `EXPLORER_SERVICE_ORDER out of order: ${prev}(${prevOrder}) before ${curr}(${currOrder})`,
    );
  }

  // 4. Cross-check RECOVERED_CLASSES_BY_CATEGORY and re-exports in studio-menus.ts
  const here = path.dirname(fileURLToPath(import.meta.url));
  const menusPath = path.resolve(here, '../src/lib/studio-menus.ts');
  const menusSrc = fs.readFileSync(menusPath, 'utf8');
  assert.match(menusSrc, /REFLECTION_EXPLORER_IMAGE_INDEX/);
  assert.match(menusSrc, /REFLECTION_EXPLORER_ORDER/);
  assert.match(menusSrc, /EXPLORER_SERVICE_ORDER/);

  const catStart = menusSrc.indexOf('export const RECOVERED_CLASSES_BY_CATEGORY');
  const catEnd = menusSrc.indexOf('};', catStart) + 2;
  const catObjText = menusSrc.slice(menusSrc.indexOf('{', catStart), catEnd - 1);
  const menusCats = JSON.parse(catObjText.replace(/,\s*}/g, '}'));
  const menusClassToCat = new Map();
  for (const [cat, list] of Object.entries(menusCats)) {
    for (const cls of list) {
      assert.ok(!menusClassToCat.has(cls), `duplicate class ${cls} in RECOVERED_CLASSES_BY_CATEGORY`);
      menusClassToCat.set(cls, cat);
    }
  }

  for (const [name, meta] of xmlClasses.entries()) {
    assert.ok(menusClassToCat.has(name), `missing ReflectionMetadata.xml class ${name} in studio-menus.ts`);
    if (meta.classCategory !== 'Uncategorized') {
      assert.equal(
        menusClassToCat.get(name),
        meta.classCategory,
        `ClassCategory mismatch for ${name} in studio-menus.ts`,
      );
    }
  }
});

// ============================================================================
// Hierarchical .rbxlx Place Serializer
// ============================================================================

test('serializePlaceToRbxlx emits hierarchical services, nested Models/Folders, Parts, Scripts, Decals, Textures, and Joints', () => {
  const st = {
    placeTitle: 'TestPlace',
    explorer: [
      { id: 1, parentId: 0, name: 'Workspace', className: 'Workspace' },
      { id: 2, parentId: 0, name: 'Lighting', className: 'Lighting' },
      { id: 3, parentId: 0, name: 'ReplicatedStorage', className: 'ReplicatedStorage' },
      { id: 4, parentId: 0, name: 'ServerScriptService', className: 'ServerScriptService' },
      { id: 10, parentId: 1, name: 'Arena', className: 'Model' },
      { id: 11, parentId: 10, name: 'Props', className: 'Folder' },
      { id: 12, parentId: 11, name: 'Pillar', className: 'Part' },
      { id: 13, parentId: 12, name: 'Banner', className: 'Decal', Face: 'Top', Texture: 'rbxassetid://123456' },
      { id: 14, parentId: 12, name: 'BrickPattern', className: 'Texture', Face: 'Front', Texture: 'rbxassetid://789012', StudsPerTileU: 4, StudsPerTileV: 2 },
      { id: 15, parentId: 11, name: 'Cap', className: 'Part' },
      { id: 16, parentId: 12, name: 'PillarWeld', className: 'WeldConstraint', Part0: 12, Part1: 'Cap' },
      { id: 20, parentId: 4, name: 'MainServer', className: 'Script' },
      { id: 21, parentId: 3, name: 'SharedConfig', className: 'ModuleScript' },
    ],
    parts: [
      {
        id: 12,
        name: 'Pillar',
        className: 'Part',
        x: 10,
        y: 5,
        z: -4,
        sx: 4,
        sy: 12,
        sz: 4,
        rx: 0,
        ry: 90,
        rz: 0,
        r: 255,
        g: 128,
        b: 0,
        anchored: true,
        canCollide: true,
        locked: true,
        material: 'Neon',
        transparency: 0.25,
      },
      {
        id: 15,
        name: 'Cap',
        className: 'Part',
        x: 10,
        y: 12,
        z: -4,
        sx: 5,
        sy: 1,
        sz: 5,
        r: 163,
        g: 162,
        b: 165,
        anchored: true,
        canCollide: false,
        locked: false,
        material: 'SmoothPlastic',
        transparency: 0,
      },
    ],
  };

  const scriptSources = new Map([
    [20, 'print("hello world")\nlocal s = "close ]]> safely"'],
    [21, 'return { version = 1 }'],
  ]);

  const xml = serializePlaceToRbxlx(st, scriptSources);

  assert.ok(xml.startsWith('<?xml version="1.0" encoding="utf-8"?>\n<roblox '));
  assert.ok(xml.trimEnd().endsWith('</roblox>'));

  // Verify hierarchical nesting order: Workspace -> Model(Arena) -> Folder(Props) -> Part(Pillar) -> Decal/Texture/WeldConstraint
  const idxWs = xml.indexOf('<Item class="Workspace" referent="RBX1">');
  const idxModel = xml.indexOf('<Item class="Model" referent="RBX10">');
  const idxFolder = xml.indexOf('<Item class="Folder" referent="RBX11">');
  const idxPart = xml.indexOf('<Item class="Part" referent="RBX12">');
  const idxDecal = xml.indexOf('<Item class="Decal" referent="RBX13">');
  const idxTexture = xml.indexOf('<Item class="Texture" referent="RBX14">');
  const idxWeld = xml.indexOf('<Item class="WeldConstraint" referent="RBX16">');
  const idxLighting = xml.indexOf('<Item class="Lighting" referent="RBX2">');
  const idxSss = xml.indexOf('<Item class="ServerScriptService" referent="RBX4">');
  const idxScript = xml.indexOf('<Item class="Script" referent="RBX20">');

  assert.ok(idxWs > 0 && idxModel > idxWs && idxFolder > idxModel && idxPart > idxFolder);
  assert.ok(idxDecal > idxPart && idxTexture > idxDecal && idxWeld > idxTexture);
  assert.ok(idxLighting > idxWeld && idxSss > idxLighting && idxScript > idxSss);

  // Part properties: Locked, Transparency, Material (Neon = 288), Color3uint8 (0xFFFF8000 = 4294934528)
  assert.match(xml, /<bool name="Anchored">true<\/bool>/);
  assert.match(xml, /<bool name="Locked">true<\/bool>/);
  assert.match(xml, /<bool name="Locked">false<\/bool>/);
  assert.match(xml, /<float name="Transparency">0\.25<\/float>/);
  assert.match(xml, /<token name="Material">288<\/token>/);
  assert.match(xml, /<token name="Material">272<\/token>/);
  assert.match(xml, /<Color3uint8 name="Color3uint8">4294934528<\/Color3uint8>/);

  // ry = 90 deg rotation matrix: R00=0, R01=0, R02=1, R10=0, R11=1, R12=0, R20=-1, R21=0, R22=0
  assert.ok(
    xml.includes(
      '<CoordinateFrame name="CFrame"><X>10</X><Y>5</Y><Z>-4</Z><R00>0</R00><R01>0</R01><R02>1</R02><R10>0</R10><R11>1</R11><R12>0</R12><R20>-1</R20><R21>0</R21><R22>0</R22></CoordinateFrame>',
    ),
  );

  // Decal Face (Top = 1) and Texture URL
  assert.ok(xml.includes('<token name="Face">1</token>'));
  assert.ok(xml.includes('<Content name="Texture"><url>rbxassetid://123456</url></Content>'));
  assert.ok(xml.includes('<token name="Face">5</token>'));
  assert.ok(xml.includes('<float name="StudsPerTileU">4</float>'));
  assert.ok(xml.includes('<float name="StudsPerTileV">2</float>'));

  // Joint Part0/Part1 references and note
  assert.ok(xml.includes('<Ref name="Part0">RBX12</Ref>'));
  assert.ok(xml.includes('<Ref name="Part1">RBX15</Ref>'));
  assert.ok(xml.includes('<!-- Joint Part0=Pillar Part1=Cap -->'));

  // Script CDATA escaping: ']]>' split into ']]]]><![CDATA[>'
  assert.ok(
    xml.includes(
      '<ProtectedString name="Source"><![CDATA[print("hello world")\nlocal s = "close ]]]]><![CDATA[> safely"]]></ProtectedString>',
    ),
  );
  assert.ok(
    xml.includes('<ProtectedString name="Source"><![CDATA[return { version = 1 }]]></ProtectedString>'),
  );
});

test('eulerDegToRotationMatrix produces exact orthonormal matrices and rgbToColor3uint8 packs channels', () => {
  const id = eulerDegToRotationMatrix(0, 0, 0);
  assert.deepEqual(id, {
    r00: 1, r01: 0, r02: 0,
    r10: 0, r11: 1, r12: 0,
    r20: 0, r21: 0, r22: 1,
  });

  const rx90 = eulerDegToRotationMatrix(90, 0, 0);
  assert.equal(rx90.r00, 1);
  assert.equal(rx90.r11, 0);
  assert.equal(rx90.r12, -1);
  assert.equal(rx90.r21, 1);
  assert.equal(rx90.r22, 0);

  const rz90 = eulerDegToRotationMatrix(0, 0, 90);
  assert.equal(rz90.r00, 0);
  assert.equal(rz90.r01, -1);
  assert.equal(rz90.r10, 1);
  assert.equal(rz90.r11, 0);
  assert.equal(rz90.r22, 1);

  // Combined Euler angles: verify R^T * R = I and det(R) = 1
  const m = eulerDegToRotationMatrix(30, 45, 60);
  const dot00 = m.r00 * m.r00 + m.r10 * m.r10 + m.r20 * m.r20;
  const dot11 = m.r01 * m.r01 + m.r11 * m.r11 + m.r21 * m.r21;
  const dot22 = m.r02 * m.r02 + m.r12 * m.r12 + m.r22 * m.r22;
  const dot01 = m.r00 * m.r01 + m.r10 * m.r11 + m.r20 * m.r21;
  const det =
    m.r00 * (m.r11 * m.r22 - m.r12 * m.r21) -
    m.r01 * (m.r10 * m.r22 - m.r12 * m.r20) +
    m.r02 * (m.r10 * m.r21 - m.r11 * m.r20);
  assert.ok(Math.abs(dot00 - 1) < 1e-6);
  assert.ok(Math.abs(dot11 - 1) < 1e-6);
  assert.ok(Math.abs(dot22 - 1) < 1e-6);
  assert.ok(Math.abs(dot01) < 1e-6);
  assert.ok(Math.abs(det - 1) < 1e-6);

  assert.equal(rgbToColor3uint8(163, 162, 165), 0xffa3a2a5 >>> 0);
  assert.equal(rgbToColor3uint8(0, 0, 0), 0xff000000 >>> 0);
  assert.equal(rgbToColor3uint8(255, 255, 255), 0xffffffff >>> 0);
});

test('serializePlaceToRbxlx escapes XML entities, handles multiple CDATA closers, and handles empty/orphan-part states', () => {
  assert.equal(escapeXml(`A & B <C> "D" 'E'`), 'A &amp; B &lt;C&gt; &quot;D&quot; &apos;E&apos;');
  assert.equal(wrapCdata('a]]>b]]>c'), '<![CDATA[a]]]]><![CDATA[>b]]]]><![CDATA[>c]]>');

  const xml = serializePlaceToRbxlx(
    {
      explorer: [
        { id: 1, parentId: 0, name: 'Workspace', className: 'Workspace' },
        { id: 2, parentId: 1, name: `Rock & "Roll" <1> 'ok'`, className: 'Part' },
        { id: 3, parentId: 2, name: `Logo <A&B>`, className: 'Decal', Face: 'Back', Texture: 'https://example.com/img?a=1&b=2' },
        { id: 4, parentId: 1, name: 'Local', className: 'LocalScript' },
      ],
      parts: [
        { id: 2, name: `Rock & "Roll" <1> 'ok'`, className: 'Part', x: 0, y: 2, z: 0, sx: 2, sy: 2, sz: 2, r: 10, g: 20, b: 30, anchored: false, canCollide: true },
        { id: 99, name: 'OrphanPart', className: 'Part', x: 1, y: 2, z: 3, sx: 4, sy: 1, sz: 2, r: 200, g: 100, b: 50, anchored: true, canCollide: true },
      ],
    },
    { 4: 'local x = "]]>]]>"' },
  );

  assert.ok(xml.includes('<string name="Name">Rock &amp; &quot;Roll&quot; &lt;1&gt; &apos;ok&apos;</string>'));
  assert.ok(xml.includes('<string name="Name">Logo &lt;A&amp;B&gt;</string>'));
  assert.ok(xml.includes('<token name="Face">2</token>'));
  assert.ok(xml.includes('<Content name="Texture"><url>https://example.com/img?a=1&amp;b=2</url></Content>'));
  assert.ok(xml.includes('<ProtectedString name="Source"><![CDATA[local x = "]]]]><![CDATA[>]]]]><![CDATA[>"]]></ProtectedString>'));
  assert.ok(xml.includes('<Item class="Part" referent="RBX99">'));

  // Null/empty state still returns a valid minimal rbxlx document
  const emptyXml = serializePlaceToRbxlx(null);
  assert.ok(emptyXml.includes('<Item class="Workspace" referent="RBXWORKSPACE">'));
  assert.ok(emptyXml.trimEnd().endsWith('</roblox>'));
});

// ============================================================================
// Pure-TS .rbxlx Importer & Lossless Round-Trip
// ============================================================================

test('rotationMatrixToEulerDeg inverts eulerDegToRotationMatrix within 0.01 deg and color3uint8ToRgb unpacks channels', () => {
  const cases = [
    [0, 0, 0],
    [90, 0, 0],
    [0, 90, 0],
    [0, -90, 0],
    [0, 0, 90],
    [30, 45, 60],
    [-25.5, 17.25, 72.75],
    [12.34, -40.5, -88.12],
    [180, 0, 0],
  ];
  for (const [rx, ry, rz] of cases) {
    const m = eulerDegToRotationMatrix(rx, ry, rz);
    const out = rotationMatrixToEulerDeg(m);
    assert.ok(Math.abs(out.rx - rx) < 0.01, `rx mismatch for [${rx},${ry},${rz}]: got ${out.rx}`);
    assert.ok(Math.abs(out.ry - ry) < 0.01, `ry mismatch for [${rx},${ry},${rz}]: got ${out.ry}`);
    assert.ok(Math.abs(out.rz - rz) < 0.01, `rz mismatch for [${rx},${ry},${rz}]: got ${out.rz}`);
  }

  for (const [r, g, b] of [
    [0, 0, 0],
    [255, 255, 255],
    [163, 162, 165],
    [255, 128, 0],
    [13, 105, 172],
  ]) {
    assert.deepEqual(color3uint8ToRgb(rgbToColor3uint8(r, g, b)), { r, g, b });
  }

  assert.equal(unescapeXml('A &amp; B &lt;C&gt; &quot;D&quot; &apos;E&apos; &#65; &#x42;'), `A & B <C> "D" 'E' A B`);
  assert.equal(unescapeXml('&amp;lt;'), '&lt;');
});

test('serializePlaceToRbxlx -> parseRbxlxToPlace losslessly round-trips nested hierarchy, scripts with ]]>, decals, textures, joints, and properties', () => {
  const original = {
    placeTitle: 'RoundTripPlace',
    explorer: [
      { id: 1, parentId: 0, name: 'Workspace', className: 'Workspace' },
      { id: 2, parentId: 0, name: 'Lighting', className: 'Lighting' },
      { id: 3, parentId: 0, name: 'ReplicatedStorage', className: 'ReplicatedStorage' },
      { id: 4, parentId: 0, name: 'ServerScriptService', className: 'ServerScriptService' },
      { id: 10, parentId: 1, name: 'Arena & "Lobby"', className: 'Model' },
      { id: 11, parentId: 10, name: 'Props <v1>', className: 'Folder' },
      { id: 12, parentId: 11, name: 'Pillar', className: 'Part' },
      { id: 13, parentId: 12, name: 'Banner', className: 'Decal', Face: 'Top', Texture: 'rbxassetid://123456', Transparency: 0.15 },
      { id: 14, parentId: 12, name: 'BrickPattern', className: 'Texture', Face: 'Left', Texture: 'rbxassetid://789012?a=1&b=2', Transparency: 0.5, StudsPerTileU: 4.5, StudsPerTileV: 2.25 },
      { id: 15, parentId: 11, name: 'Cap', className: 'Part' },
      { id: 16, parentId: 12, name: 'PillarWeld', className: 'WeldConstraint', Part0: 12, Part1: 'Cap' },
      { id: 17, parentId: 15, name: 'EmptyDecal', className: 'Decal', Face: 'Bottom', Texture: '' },
      { id: 20, parentId: 4, name: 'MainServer', className: 'Script', Disabled: true },
      { id: 21, parentId: 3, name: 'SharedConfig', className: 'ModuleScript' },
      { id: 22, parentId: 11, name: 'ClientFX', className: 'LocalScript', Disabled: false },
    ],
    parts: [
      {
        id: 12,
        name: 'Pillar',
        className: 'Part',
        x: 10.5,
        y: 5.25,
        z: -4.75,
        sx: 4,
        sy: 12.5,
        sz: 4,
        rx: 30,
        ry: 45,
        rz: 60,
        r: 255,
        g: 128,
        b: 16,
        anchored: true,
        canCollide: false,
        locked: true,
        material: 'Neon',
        transparency: 0.25,
      },
      {
        id: 15,
        name: 'Cap',
        className: 'Part',
        x: -3,
        y: 12,
        z: 8,
        sx: 5,
        sy: 1,
        sz: 5,
        rx: 0,
        ry: 90,
        rz: 0,
        r: 13,
        g: 105,
        b: 172,
        anchored: false,
        canCollide: true,
        locked: false,
        material: 'SmoothPlastic',
        transparency: 0,
      },
    ],
  };

  const scriptSources = new Map([
    [20, 'local a = "close ]]> safely"\nlocal b = "<Item class=\\"Fake\\">]]>"\nprint(a, b)'],
    [21, 'return {\n\tversion = 2,\n\ttag = "a & b < c"\n}'],
    [22, 'print("client")'],
  ]);

  const xml = serializePlaceToRbxlx(original, scriptSources);
  const parsed = parseRbxlxToPlace(xml);

  assert.equal(parsed.items.length, original.explorer.length);
  assert.equal(parsed.roots.length, 4);
  assert.ok(parsed.serviceMap.has('Workspace'));
  assert.ok(parsed.serviceMap.has('Lighting'));
  assert.ok(parsed.serviceMap.has('ReplicatedStorage'));
  assert.ok(parsed.serviceMap.has('ServerScriptService'));

  const byName = new Map(parsed.items.map((it) => [it.name, it]));

  // Verify parent-child hierarchy
  const ws = parsed.serviceMap.get('Workspace');
  const arena = byName.get('Arena & "Lobby"');
  const props = byName.get('Props <v1>');
  const pillar = byName.get('Pillar');
  const cap = byName.get('Cap');
  const banner = byName.get('Banner');
  const brick = byName.get('BrickPattern');
  const weld = byName.get('PillarWeld');
  const emptyDecal = byName.get('EmptyDecal');
  const mainServer = byName.get('MainServer');
  const sharedConfig = byName.get('SharedConfig');
  const clientFx = byName.get('ClientFX');

  assert.ok(ws && arena && props && pillar && cap && banner && brick && weld && emptyDecal && mainServer && sharedConfig && clientFx);
  assert.equal(arena.parentId, ws.id);
  assert.equal(arena.className, 'Model');
  assert.equal(props.parentId, arena.id);
  assert.equal(props.className, 'Folder');
  assert.equal(pillar.parentId, props.id);
  assert.equal(cap.parentId, props.id);
  assert.equal(banner.parentId, pillar.id);
  assert.equal(brick.parentId, pillar.id);
  assert.equal(weld.parentId, pillar.id);
  assert.equal(emptyDecal.parentId, cap.id);
  assert.equal(mainServer.parentId, parsed.serviceMap.get('ServerScriptService').id);
  assert.equal(sharedConfig.parentId, parsed.serviceMap.get('ReplicatedStorage').id);
  assert.equal(clientFx.parentId, props.id);

  // Verify Part 1 properties (Pillar)
  assert.equal(pillar.x, 10.5);
  assert.equal(pillar.y, 5.25);
  assert.equal(pillar.z, -4.75);
  assert.equal(pillar.sx, 4);
  assert.equal(pillar.sy, 12.5);
  assert.equal(pillar.sz, 4);
  assert.ok(Math.abs(pillar.rx - 30) < 0.01);
  assert.ok(Math.abs(pillar.ry - 45) < 0.01);
  assert.ok(Math.abs(pillar.rz - 60) < 0.01);
  assert.equal(pillar.r, 255);
  assert.equal(pillar.g, 128);
  assert.equal(pillar.b, 16);
  assert.equal(pillar.material, 'Neon');
  assert.equal(pillar.transparency, 0.25);
  assert.equal(pillar.anchored, true);
  assert.equal(pillar.canCollide, false);
  assert.equal(pillar.locked, true);

  // Verify Part 2 properties (Cap, gimbal-lock ry = 90)
  assert.equal(cap.x, -3);
  assert.equal(cap.y, 12);
  assert.equal(cap.z, 8);
  assert.ok(Math.abs(cap.rx - 0) < 0.01);
  assert.ok(Math.abs(cap.ry - 90) < 0.01);
  assert.ok(Math.abs(cap.rz - 0) < 0.01);
  assert.equal(cap.r, 13);
  assert.equal(cap.g, 105);
  assert.equal(cap.b, 172);
  assert.equal(cap.material, 'SmoothPlastic');
  assert.equal(cap.transparency, 0);
  assert.equal(cap.anchored, false);
  assert.equal(cap.canCollide, true);
  assert.equal(cap.locked, false);

  // Verify Decal and Texture properties
  assert.equal(banner.face, 'Top');
  assert.equal(banner.texture, 'rbxassetid://123456');
  assert.equal(banner.transparency, 0.15);
  assert.equal(brick.face, 'Left');
  assert.equal(brick.texture, 'rbxassetid://789012?a=1&b=2');
  assert.equal(brick.transparency, 0.5);
  assert.equal(brick.studsPerTileU, 4.5);
  assert.equal(brick.studsPerTileV, 2.25);
  assert.equal(emptyDecal.face, 'Bottom');
  assert.equal(emptyDecal.texture, '');

  // Verify Joint Part0/Part1 references
  assert.equal(weld.part0Ref, pillar.referent);
  assert.equal(weld.part1Ref, cap.referent);
  assert.equal(weld.part0Id, pillar.id);
  assert.equal(weld.part1Id, cap.id);

  // Verify Script sources (including ]]> CDATA splits) and Disabled flags
  assert.equal(parsed.scriptSources.get(mainServer.id), scriptSources.get(20));
  assert.equal(mainServer.source, scriptSources.get(20));
  assert.equal(mainServer.disabled, true);
  assert.equal(parsed.scriptSources.get(sharedConfig.id), scriptSources.get(21));
  assert.equal(parsed.scriptSources.get(clientFx.id), scriptSources.get(22));
  assert.equal(clientFx.disabled, false);

  // Empty/malformed inputs return empty place safely without throwing
  const emptyParsed = parseRbxlxToPlace('');
  assert.equal(emptyParsed.items.length, 0);
  assert.equal(emptyParsed.serviceMap.size, 0);
  assert.equal(emptyParsed.scriptSources.size, 0);
});
