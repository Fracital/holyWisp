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
