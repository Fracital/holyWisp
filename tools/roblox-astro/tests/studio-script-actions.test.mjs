import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  toggleLuauCommentSelection,
  formatLuauDocument,
  computeGoToLineOffset,
  findLuauDeclaration,
  analyzeLuau,
} from '../src/lib/studio-script-actions.ts';
import {
  ROBLOX_SERVICES as HIGHLIGHT_SERVICES,
  luauTokens,
  toLuauDiagnosticSpans,
} from '../src/lib/studio-syntax-highlight.ts';
import {
  ROBLOX_SERVICES as LSP_SERVICES,
  LUAU_WARNING_CODES,
} from '../src/lib/studio-lsp.ts';

test('toggleLuauCommentSelection comments a single line with collapsed caret', () => {
  const src = 'local a = 1\nprint(a)\nlocal b = 2';
  const caret = src.indexOf('print') + 2;
  const res = toggleLuauCommentSelection(src, caret, caret);
  assert.equal(res.text, 'local a = 1\n-- print(a)\nlocal b = 2');
  assert.equal(res.text.slice(res.selStart, res.selEnd), '-- print(a)');
});

test('toggleLuauCommentSelection uncomments a commented line (with and without space)', () => {
  const withSpace = '    -- print(a)';
  const res1 = toggleLuauCommentSelection(withSpace, 6, 10);
  assert.equal(res1.text, '    print(a)');

  const noSpace = '    --print(a)';
  const res2 = toggleLuauCommentSelection(noSpace, 0, noSpace.length);
  assert.equal(res2.text, '    print(a)');
});

test('toggleLuauCommentSelection handles multi-line selection preserving common indent', () => {
  const src = [
    'local function f()',
    '    if true then',
    '        print(1)',
    '    end',
    'end',
  ].join('\n');

  const start = src.indexOf('if true');
  const end = src.indexOf('    end') + 7;
  const commented = toggleLuauCommentSelection(src, start, end);
  assert.equal(
    commented.text,
    [
      'local function f()',
      '    -- if true then',
      '    --     print(1)',
      '    -- end',
      'end',
    ].join('\n'),
  );

  // Toggling back restores exact original source.
  const uncommented = toggleLuauCommentSelection(
    commented.text,
    commented.selStart,
    commented.selEnd,
  );
  assert.equal(uncommented.text, src);
});

test('toggleLuauCommentSelection comments all when selection is mixed', () => {
  const src = '  -- already\n  local x = 1\n\n  local y = 2';
  const res = toggleLuauCommentSelection(src, 0, src.length);
  assert.equal(res.text, '  -- -- already\n  -- local x = 1\n\n  -- local y = 2');
});

test('toggleLuauCommentSelection respects trailing newline boundary', () => {
  const src = 'line1\nline2\nline3';
  const res = toggleLuauCommentSelection(src, 0, 6);
  assert.equal(res.text, '-- line1\nline2\nline3');
  assert.equal(res.selStart, 0);
  assert.equal(res.selEnd, 8);
});

test('toggleLuauCommentSelection handles empty and reversed ranges', () => {
  const blank = '   \n  \n';
  const resBlank = toggleLuauCommentSelection(blank, 0, blank.length);
  assert.equal(resBlank.text, blank);

  const src = 'a\nb\nc';
  const resRev = toggleLuauCommentSelection(src, 3, 0);
  assert.equal(resRev.text, '-- a\n-- b\nc');
});

test('formatLuauDocument indents nested functions, if/elseif/else, for, repeat/until, tables', () => {
  const messy = [
    'local function demo(x)   ',
    'if x > 0 then',
    'for i = 1, x do   ',
    'print("end then do") -- function if',
    'end',
    'elseif x == 0 then',
    'repeat',
    'x = x + 1',
    'until x >= 1',
    'else   ',
    'local cfg = {',
    'a = 1,',
    'b = {',
    'c = 2,',
    '},',
    '}',
    'foo({',
    'k = "v",',
    '})',
    'end',
    '   ',
    'end',
  ].join('\n');

  const expected = [
    'local function demo(x)',
    '    if x > 0 then',
    '        for i = 1, x do',
    '            print("end then do") -- function if',
    '        end',
    '    elseif x == 0 then',
    '        repeat',
    '            x = x + 1',
    '        until x >= 1',
    '    else',
    '        local cfg = {',
    '            a = 1,',
    '            b = {',
    '                c = 2,',
    '            },',
    '        }',
    '        foo({',
    '            k = "v",',
    '        })',
    '    end',
    '',
    'end',
  ].join('\n');

  assert.equal(formatLuauDocument(messy), expected);
});

test('formatLuauDocument detects tab indentation when tabs dominate', () => {
  const src = [
    'local function t()',
    '\tif true then',
    '\t\treturn 1',
    '\tend',
    'end',
  ].join('\n');

  assert.equal(formatLuauDocument(src), src);
});

test('formatLuauDocument ignores block comments and long strings', () => {
  const src = [
    'local function keep()',
    '--[[',
    'function fake()',
    'if broken then',
    ']]',
    'local s = [[',
    'repeat',
    'do',
    ']]',
    "local q = 'end \\' then do'",
    'return s .. q',
    'end',
  ].join('\n');

  const expected = [
    'local function keep()',
    '    --[[',
    'function fake()',
    'if broken then',
    ']]',
    '    local s = [[',
    'repeat',
    'do',
    ']]',
    "    local q = 'end \\' then do'",
    '    return s .. q',
    'end',
  ].join('\n');

  assert.equal(formatLuauDocument(src), expected);
});

test('formatLuauDocument handles single-line blocks without extra indent', () => {
  const src = [
    'local f = function() return 1 end',
    'if true then return f() end',
    'local x = 2',
  ].join('\n');

  assert.equal(formatLuauDocument(src), src);
});

test('formatLuauDocument preserves trailing whitespace inside [[ ... ]] long strings', () => {
  const src = [
    'local function demo()   ',
    'local s = [[  \t',
    'line with spaces   ',
    '   \t',
    'tabbed\t\t',
    ']]  ',
    'local closed = [[ok]]   ',
    '-- comment   ',
    'return s .. closed   ',
    'end   ',
  ].join('\n');

  const expected = [
    'local function demo()',
    '    local s = [[  \t',
    'line with spaces   ',
    '   \t',
    'tabbed\t\t',
    ']]  ',
    '    local closed = [[ok]]',
    '    -- comment',
    '    return s .. closed',
    'end',
  ].join('\n');

  assert.equal(formatLuauDocument(src), expected);
});

test('formatLuauDocument preserves trailing whitespace inside [=[ ... ]=] long strings and trims CR', () => {
  const src = [
    'local function raw()   ',
    'local text = [=[   \r',
    'inner ]] text\t  \r',
    '    \r',
    ']=]\t ',
    'local after = 1   ',
    'end   ',
  ].join('\n');

  const expected = [
    'local function raw()',
    '    local text = [=[   ',
    'inner ]] text\t  ',
    '    ',
    ']=]\t ',
    '    local after = 1',
    'end',
  ].join('\n');

  assert.equal(formatLuauDocument(src), expected);
});

test('computeGoToLineOffset computes exact offsets and clamps out-of-range lines', () => {
  const src = 'first\nsecond\nthird';
  assert.deepEqual(computeGoToLineOffset(src, 1), { line: 1, startOffset: 0, endOffset: 5 });
  assert.deepEqual(computeGoToLineOffset(src, 2), { line: 2, startOffset: 6, endOffset: 12 });
  assert.deepEqual(computeGoToLineOffset(src, 3), { line: 3, startOffset: 13, endOffset: 18 });

  assert.deepEqual(computeGoToLineOffset(src, 0), { line: 1, startOffset: 0, endOffset: 5 });
  assert.deepEqual(computeGoToLineOffset(src, -5), { line: 1, startOffset: 0, endOffset: 5 });
  assert.deepEqual(computeGoToLineOffset(src, 99), { line: 3, startOffset: 13, endOffset: 18 });
  assert.deepEqual(computeGoToLineOffset(src, Number.NaN), { line: 1, startOffset: 0, endOffset: 5 });

  assert.deepEqual(computeGoToLineOffset('', 1), { line: 1, startOffset: 0, endOffset: 0 });
  assert.deepEqual(computeGoToLineOffset('a\n', 2), { line: 2, startOffset: 2, endOffset: 2 });
});

test('ROBLOX_SERVICES is deduplicated to one canonical exported reference', () => {
  assert.strictEqual(HIGHLIGHT_SERVICES, LSP_SERVICES);
  assert.ok(LSP_SERVICES.length > 17);
  assert.equal(new Set(LSP_SERVICES).size, LSP_SERVICES.length);
});

test('findLuauDeclaration ignores -- inside quoted and long strings', () => {
  const src = [
    'local s = "a--b"; local target = 1',
    'local m = [[ -- not a comment ]] local afterLong = 2',
    'local x = 1 -- local ignored = 3',
    'local fake = "local ghost = 4"',
    'return target + afterLong + x',
  ].join('\n');

  const dTarget = findLuauDeclaration(src, src.lastIndexOf('target'));
  assert.ok(dTarget);
  assert.equal(dTarget.line, 1);
  assert.equal(dTarget.col, src.split('\n')[0].indexOf('target') + 1);

  const dAfter = findLuauDeclaration(src, src.lastIndexOf('afterLong'));
  assert.ok(dAfter);
  assert.equal(dAfter.line, 2);

  const dIgnored = findLuauDeclaration(src, src.indexOf('ignored'));
  assert.equal(dIgnored, null);

  const dGhost = findLuauDeclaration(src, src.indexOf('ghost'));
  assert.equal(dGhost, null);
});

test('luauTokens highlights backtick interpolated strings and nested braces', () => {
  const src = 'local msg = `hi {name}, val={({a = 1}).a}` -- trailing';
  const tokens = luauTokens(src);
  assert.equal(tokens.map((t) => t.text).join(''), src);
  assert.ok(tokens.some((t) => t.cls === 'tok-str' && t.text === '`hi '));
  assert.ok(tokens.some((t) => t.cls === 'tok-ident' && t.text === 'name'));
  assert.ok(tokens.some((t) => t.cls === 'tok-num' && t.text === '1'));
  assert.ok(tokens.some((t) => t.cls === 'tok-com' && t.text === '-- trailing'));

  const nested = 'local s = `outer {`inner {x}`} end`';
  const nestedTokens = luauTokens(nested);
  assert.equal(nestedTokens.map((t) => t.text).join(''), nested);
  assert.ok(nestedTokens.some((t) => t.cls === 'tok-str' && t.text === '`outer '));
  assert.ok(nestedTokens.some((t) => t.cls === 'tok-str' && t.text === '`inner '));
  assert.ok(nestedTokens.some((t) => t.cls === 'tok-ident' && t.text === 'x'));
  assert.ok(nestedTokens.some((t) => t.cls === 'tok-str' && t.text === ' end`'));
});

test('analyzeLuau emits W001-W004 warning codes and diagnostic spans', () => {
  const src = [
    'local outer = 1',
    'local unusedVar = 2',
    'local _ignored = 3',
    'local function demo()',
    '    local outer = 4',
    '    wait(0.1)',
    '    print(outer, unknownGlobal)',
    'end',
    'demo()',
    'print(outer)',
  ].join('\n');

  const diags = analyzeLuau(src);
  const codes = new Set(diags.map((d) => d.code));
  assert.ok(codes.has(LUAU_WARNING_CODES.IMPLICIT_GLOBAL)); // W001
  assert.ok(codes.has(LUAU_WARNING_CODES.DEPRECATED_API)); // W002
  assert.ok(codes.has(LUAU_WARNING_CODES.UNUSED_LOCAL)); // W003
  assert.ok(codes.has(LUAU_WARNING_CODES.SHADOWED_LOCAL)); // W004
  assert.ok(!diags.some((d) => d.code === 'W003' && d.message.includes('_ignored')));

  const spans = toLuauDiagnosticSpans(diags);
  assert.equal(spans.length, diags.length);
  for (const s of spans) {
    assert.ok(s.start >= 0 && s.end >= s.start);
    assert.match(s.code, /^W\d{3}$/);
  }
});

test('analyzeLuau emits W003 for unused local replaced by same-scope redeclaration', () => {
  const src = [
    'local x = 1',
    'local x = 2',
    'print(x)',
  ].join('\n');

  const diags = analyzeLuau(src);
  const unused = diags.filter((d) => d.code === LUAU_WARNING_CODES.UNUSED_LOCAL);
  assert.equal(unused.length, 1);
  assert.equal(unused[0].line, 1);
  assert.match(unused[0].message, /Unused local 'x'/);
});

test('analyzeLuau defers local binding until after RHS initializer', () => {
  const withOuter = [
    'local x = 1',
    'do',
    '    local x = x',
    '    print(x)',
    'end',
  ].join('\n');

  const outerDiags = analyzeLuau(withOuter);
  assert.equal(
    outerDiags.filter((d) => d.code === LUAU_WARNING_CODES.UNUSED_LOCAL).length,
    0,
  );
  assert.equal(
    outerDiags.filter((d) => d.code === LUAU_WARNING_CODES.IMPLICIT_GLOBAL).length,
    0,
  );

  const withoutOuter = [
    'local y = y',
    'print(y)',
  ].join('\n');

  const noOuterDiags = analyzeLuau(withoutOuter);
  const implicit = noOuterDiags.filter((d) => d.code === LUAU_WARNING_CODES.IMPLICIT_GLOBAL);
  assert.equal(implicit.length, 1);
  assert.equal(implicit[0].line, 1);
  assert.match(implicit[0].message, /Unknown global 'y'/);
  assert.equal(
    noOuterDiags.filter((d) => d.code === LUAU_WARNING_CODES.UNUSED_LOCAL).length,
    0,
  );

  const swapSameScope = [
    'local a = 1',
    'local b = 2',
    'local a, b = b, a',
    'print(a, b)',
  ].join('\n');

  const swapDiags = analyzeLuau(swapSameScope);
  assert.equal(
    swapDiags.filter((d) => d.code === LUAU_WARNING_CODES.UNUSED_LOCAL).length,
    0,
  );
});

test('studio_decomp.wasm accepts ribbon UI, constraint, rig, and accessory insert classes', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readCString = (ptr) => {
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return dec.decode(buf.subarray(ptr, end));
  };

  exp.rbx_studio_wasm_init();
  exp.rbx_studio_wasm_ui_event(5, 0, 0); // Open Baseplate template

  const classes = [
    'Frame',
    'TextLabel',
    'TextButton',
    'UICorner',
    'UIListLayout',
    'UIAspectRatioConstraint',
    'Attachment',
    'WeldConstraint',
    'Accessory',
    'Humanoid',
    'Motor6D',
    'ModuleScript',
  ];

  for (const cls of classes) {
    exp.rbx_wasm_reset_arena();
    const rc = exp.rbx_studio_wasm_ui_event(24, 0, writeStr(cls));
    assert.equal(rc, 1, `expected event 24 to accept class ${cls}`);
  }

  const state = JSON.parse(readCString(exp.rbx_studio_wasm_render_ui_json()));
  const insertedClasses = new Set(state.explorer.map((n) => n.className));
  for (const cls of classes) {
    assert.ok(insertedClasses.has(cls), `expected explorer to contain inserted ${cls}`);
  }

  // Selecting an inserted Script via event 10 updates selectedId and selectedIds.
  exp.rbx_wasm_reset_arena();
  assert.equal(exp.rbx_studio_wasm_ui_event(24, 9, writeStr('Script')), 1);
  const afterScript = JSON.parse(readCString(exp.rbx_studio_wasm_render_ui_json()));
  const scriptNode = afterScript.explorer.find((n) => n.className === 'Script');
  assert.ok(scriptNode);
  assert.equal(exp.rbx_studio_wasm_ui_event(10, scriptNode.id, 0), 1);
  const afterSelect = JSON.parse(readCString(exp.rbx_studio_wasm_render_ui_json()));
  assert.equal(afterSelect.selectedId, scriptNode.id);
  assert.deepEqual(afterSelect.selectedIds, [scriptNode.id]);
});

test('studio_decomp.wasm Studio 0.578 parity: Orientation/Locked/Face/Part0-Part1, modals, expanded insert classes, Duplicate & hierarchical Delete', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. case 14u modals
  for (const modal of [
    'insert_service',
    'rig_builder',
    'collision_groups',
    'align_tool',
    'asset_importer',
    'manage_collaborators',
    'toolbox_category_menu',
  ]) {
    assert.equal(ev(14, 0, modal), 1, `expected modal ${modal} accepted`);
    assert.equal(readState().activeModal, modal);
  }
  assert.equal(ev(14, 0, ''), 1);
  assert.equal(readState().activeModal, '');

  // 2. case 24u expanded Studio 0.578 insert classes
  for (const cls of [
    'MeshPart',
    'ImageLabel',
    'ScrollingFrame',
    'UIStroke',
    'UIGridLayout',
    'HingeConstraint',
    'RopeConstraint',
    'AlignPosition',
    'Weld',
    'SpotLight',
    'ParticleEmitter',
    'Fire',
    'Sky',
    'Highlight',
    'ProximityPrompt',
    'RemoteEvent',
    'BoolValue',
    'Texture',
  ]) {
    assert.equal(ev(24, 0, cls), 1, `expected class ${cls} accepted`);
  }

  // 3. case 19u Orientation / Locked / Face / Part0 / Part1 serialization
  assert.equal(ev(24, 1, 'Part'), 1);
  const partId = readState().selectedId;
  assert.equal(ev(19, partId, 'orientation=15.00, 90.00, -30.00'), 1);
  assert.equal(ev(19, partId, 'locked=1'), 1);
  let st = readState();
  const p = st.parts.find((x) => x.id === partId);
  assert.ok(p);
  assert.equal(p.rx, 15);
  assert.equal(p.ry, 90);
  assert.equal(p.rz, -30);
  assert.equal(p.locked, true);
  const propMap = new Map(st.properties.map((pr) => [pr.name, pr.value]));
  assert.equal(propMap.get('Orientation'), '15.00, 90.00, -30.00');
  assert.equal(propMap.get('Locked'), 'true');

  // Decal Face + Texture
  assert.equal(ev(24, partId, 'Decal'), 1);
  const decalId = readState().selectedId;
  assert.equal(ev(19, decalId, 'texture=rbxassetid://12345'), 1);
  assert.equal(ev(19, decalId, 'face=Top'), 1);
  const decalProps = new Map(readState().properties.map((pr) => [pr.name, pr.value]));
  assert.equal(decalProps.get('Texture'), 'rbxassetid://12345');
  assert.equal(decalProps.get('Face'), 'Top');

  // Motor6D Part0 / Part1
  assert.equal(ev(24, partId, 'Motor6D'), 1);
  const jointId = readState().selectedId;
  assert.equal(ev(19, jointId, 'Part0=HumanoidRootPart'), 1);
  assert.equal(ev(19, jointId, 'Part1=LowerTorso'), 1);
  const jointProps = new Map(readState().properties.map((pr) => [pr.name, pr.value]));
  assert.equal(jointProps.get('Part0'), 'HumanoidRootPart');
  assert.equal(jointProps.get('Part1'), 'LowerTorso');

  // 4. case 9u verb 27 (Duplicate) preserves parentId, locked, transparency, orientation
  assert.equal(ev(24, 9, 'Script'), 1); // parentId = 9 (ServerScriptService)
  const scrId = readState().selectedId;
  assert.equal(ev(9, 27), 1);
  const dupState = readState();
  const dupNode = dupState.explorer.find((n) => n.id === dupState.selectedId);
  assert.ok(dupNode);
  assert.notEqual(dupNode.id, scrId);
  assert.equal(dupNode.parentId, 9);

  // 5. case 9u verb 26 (Delete) deletes Model + descendants and Undo restores all
  assert.equal(ev(24, 1, 'Model'), 1);
  const modelId = readState().selectedId;
  assert.equal(ev(24, modelId, 'Part'), 1);
  const childId = readState().selectedId;
  assert.equal(ev(24, childId, 'Decal'), 1);
  const grandChildId = readState().selectedId;
  assert.equal(ev(10, modelId), 1);
  assert.equal(ev(9, 26), 1);
  st = readState();
  assert.ok(!st.explorer.some((n) => n.id === modelId));
  assert.ok(!st.explorer.some((n) => n.id === childId));
  assert.ok(!st.explorer.some((n) => n.id === grandChildId));

  // Undo restores Model + child + grandchild
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(st.explorer.some((n) => n.id === modelId));
  assert.ok(st.explorer.some((n) => n.id === childId));
  assert.ok(st.explorer.some((n) => n.id === grandChildId));

  // Multi-select Delete removes all selected IDs in one step
  assert.equal(ev(10, 0, `${scrId},${dupNode.id}`), 1);
  assert.equal(ev(9, 26), 1);
  st = readState();
  assert.ok(!st.explorer.some((n) => n.id === scrId));
  assert.ok(!st.explorer.some((n) => n.id === dupNode.id));
});

test('studio_decomp.wasm: Game Settings (11 keys), customShortcuts, plugin perms/uninstall, and Copy/Cut/Paste + Undo', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. All 11 new Game Settings keys round-trip in render_ui_json().gameSettings
  const gsUpdates = [
    ['jumpHeight=11.4', 'jumpHeight', 11.4],
    ['maxSlopeAngle=60', 'maxSlopeAngle', 60],
    ['useJumpPower=0', 'useJumpPower', false],
    ['playability=Public', 'playability', 'Public'],
    ['allowCopying=1', 'allowCopying', true],
    ['apiAccess=0', 'apiAccess', false],
    ['thirdPartySales=1', 'thirdPartySales', true],
    ['thirdPartyTeleports=1', 'thirdPartyTeleports', true],
    ['httpEnabled=1', 'httpEnabled', true],
    ['avatarCollision=InnerBox', 'avatarCollision', 'InnerBox'],
    ['avatarAnimation=PlayerChoice', 'avatarAnimation', 'PlayerChoice'],
  ];
  for (const [arg] of gsUpdates) {
    assert.equal(ev(23, 0, arg), 1, `expected case 23u to accept ${arg}`);
  }
  let st = readState();
  for (const [, field, expected] of gsUpdates) {
    if (typeof expected === 'number') {
      assert.ok(
        Math.abs(st.gameSettings[field] - expected) < 0.01,
        `expected gameSettings.${field} ~= ${expected}, got ${st.gameSettings[field]}`,
      );
    } else {
      assert.equal(st.gameSettings[field], expected, `expected gameSettings.${field} === ${expected}`);
    }
  }

  // 2. shortcut:* overrides + shortcut:reset_all=1 round-trip
  assert.equal(ev(22, 0, 'shortcut:Copy=Ctrl+Shift+C'), 1);
  assert.equal(ev(22, 0, 'shortcut:New Place / Start Page=Ctrl+Alt+N'), 1);
  st = readState();
  assert.equal(st.customShortcuts['Copy'], 'Ctrl+Shift+C');
  assert.equal(st.customShortcuts['New Place / Start Page'], 'Ctrl+Alt+N');

  // Update existing override in place
  assert.equal(ev(22, 0, 'shortcut:Copy=Alt+C'), 1);
  st = readState();
  assert.equal(st.customShortcuts['Copy'], 'Alt+C');

  // Reset all clears customShortcuts
  assert.equal(ev(22, 0, 'shortcut:reset_all=1'), 1);
  st = readState();
  assert.deepEqual(st.customShortcuts, {});

  // 3. Plugin permission toggles + uninstall round-trip
  assert.equal(ev(22, 200, 'builtin_rig:scriptInjection=0'), 1);
  assert.equal(ev(22, 200, 'builtin_rig:httpRequests=1'), 1);
  st = readState();
  let rigPlugin = st.plugins.find((p) => p.id === 'builtin_rig');
  assert.ok(rigPlugin);
  assert.equal(rigPlugin.permissions.scriptInjection, false);
  assert.equal(rigPlugin.permissions.httpRequests, true);
  assert.equal(rigPlugin.uninstalled, false);

  assert.equal(ev(22, 200, 'builtin_rig:uninstall=1'), 1);
  st = readState();
  rigPlugin = st.plugins.find((p) => p.id === 'builtin_rig');
  assert.ok(rigPlugin);
  assert.equal(rigPlugin.uninstalled, true);
  assert.equal(rigPlugin.enabled, false);

  // 4. Copy (9, 1), Cut (9, 2), Paste (9, 30) + Undo end-to-end
  // Create a Folder container and a customized Part
  assert.equal(ev(24, 1, 'Folder'), 1);
  const folderId = readState().selectedId;
  assert.equal(ev(24, 1, 'Part'), 1);
  const srcPartId = readState().selectedId;
  assert.equal(ev(19, srcPartId, 'pos=10, 20, 30'), 1);
  assert.equal(ev(19, srcPartId, 'orientation=15, 45, 90'), 1);
  assert.equal(ev(19, srcPartId, 'transparency=0.5'), 1);
  assert.equal(ev(19, srcPartId, 'locked=1'), 1);
  assert.equal(ev(18, srcPartId, 'Neon'), 1);

  // Copy selected part, select Folder, Paste into Folder
  assert.equal(ev(10, srcPartId), 1);
  assert.equal(ev(9, 1), 1); // Copy
  assert.equal(ev(10, folderId), 1);
  assert.equal(ev(9, 30), 1); // Paste into Folder
  st = readState();
  const pastedId = st.selectedId;
  assert.notEqual(pastedId, srcPartId);
  assert.notEqual(pastedId, folderId);
  const pastedPart = st.parts.find((p) => p.id === pastedId);
  assert.ok(pastedPart);
  assert.equal(pastedPart.parentId, folderId);
  assert.equal(pastedPart.x, 10);
  assert.equal(pastedPart.y, 20);
  assert.equal(pastedPart.z, 30);
  assert.equal(pastedPart.rx, 15);
  assert.equal(pastedPart.ry, 45);
  assert.equal(pastedPart.rz, 90);
  assert.ok(Math.abs(pastedPart.transparency - 0.5) < 0.01);
  assert.equal(pastedPart.locked, true);
  assert.equal(pastedPart.material, 'Neon');

  // Paste while a non-container Part is selected falls back to Workspace (ID_WORKSPACE = 1)
  assert.equal(ev(9, 30), 1);
  st = readState();
  const wsPastedPart = st.parts.find((p) => p.id === st.selectedId);
  assert.ok(wsPastedPart);
  assert.equal(wsPastedPart.parentId, 1);

  // Undo removes the Workspace-pasted part in 1 step
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === wsPastedPart.id));
  assert.ok(st.parts.some((p) => p.id === pastedId));

  // Cut Folder (with pastedPart child inside) deletes both in 1 undo snapshot
  assert.equal(ev(10, folderId), 1);
  assert.equal(ev(9, 2), 1); // Cut
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === folderId));
  assert.ok(!st.parts.some((p) => p.id === pastedId));

  // Undo restores both Folder and child in 1 step
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(st.parts.some((p) => p.id === folderId));
  assert.ok(st.parts.some((p) => p.id === pastedId));

  // Paste the cut Folder + child into ReplicatedStorage (id = 8)
  assert.equal(ev(10, 8), 1);
  assert.equal(ev(9, 30), 1);
  st = readState();
  const pastedFolderId = st.selectedId;
  const pastedFolder = st.parts.find((p) => p.id === pastedFolderId);
  assert.ok(pastedFolder);
  assert.equal(pastedFolder.className, 'Folder');
  assert.equal(pastedFolder.parentId, 8);
  const pastedChild = st.parts.find((p) => p.parentId === pastedFolderId);
  assert.ok(pastedChild);
  assert.equal(pastedChild.material, 'Neon');
  assert.equal(pastedChild.locked, true);

  // Undo removes the pasted Folder + child in 1 step
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === pastedFolderId));
  assert.ok(!st.parts.some((p) => p.id === pastedChild.id));
});

test('studio_decomp.wasm: Group (9,5), Ungroup (9,6), Paste Into (9,31), Select Children (9,33), Toggle Lock (9,34), Toggle Anchor (9,35), Select All (9,36)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // Create two parts in Workspace and a child Decal under part1
  assert.equal(ev(24, 1, 'Part'), 1);
  const part1Id = readState().selectedId;
  assert.equal(ev(24, 1, 'Part'), 1);
  const part2Id = readState().selectedId;
  assert.equal(ev(24, part1Id, 'Decal'), 1);
  const decalId = readState().selectedId;

  // 1. Group (9,5) + Undo: skips descendant whose ancestor is also selected
  assert.equal(ev(10, 0, `${part1Id},${part2Id},${decalId}`), 1);
  assert.equal(ev(9, 5), 1);
  let st = readState();
  const groupModelId = st.selectedId;
  assert.deepEqual(st.selectedIds, [groupModelId]);
  const groupModel = st.parts.find((p) => p.id === groupModelId);
  assert.ok(groupModel);
  assert.equal(groupModel.className, 'Model');
  assert.equal(groupModel.parentId, 1);
  assert.equal(st.parts.find((p) => p.id === part1Id)?.parentId, groupModelId);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.parentId, groupModelId);
  assert.equal(st.parts.find((p) => p.id === decalId)?.parentId, part1Id);

  // Undo restores original parents and removes the Model in 1 snapshot
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === groupModelId));
  assert.equal(st.parts.find((p) => p.id === part1Id)?.parentId, 1);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.parentId, 1);
  assert.equal(st.parts.find((p) => p.id === decalId)?.parentId, part1Id);

  // Re-group part1 + part2 into a Model, then test Ungroup (9,6) + Undo
  assert.equal(ev(10, 0, `${part1Id},${part2Id}`), 1);
  assert.equal(ev(9, 5), 1);
  const model2Id = readState().selectedId;

  // 2. Ungroup (9,6) + Undo
  assert.equal(ev(10, model2Id), 1);
  assert.equal(ev(9, 6), 1);
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === model2Id));
  assert.equal(st.parts.find((p) => p.id === part1Id)?.parentId, 1);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.parentId, 1);
  assert.equal(st.selectedId, part1Id);
  assert.deepEqual(st.selectedIds, [part1Id, part2Id]);

  // Undo restores Model and reparents children back inside it in 1 snapshot
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(st.parts.some((p) => p.id === model2Id));
  assert.equal(st.parts.find((p) => p.id === part1Id)?.parentId, model2Id);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.parentId, model2Id);

  // Also verify Ungroup works on a Folder
  assert.equal(ev(24, 1, 'Folder'), 1);
  const folderId = readState().selectedId;
  assert.equal(ev(24, folderId, 'Part'), 1);
  const folderChildId = readState().selectedId;
  assert.equal(ev(10, folderId), 1);
  assert.equal(ev(9, 6), 1);
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === folderId));
  assert.equal(st.parts.find((p) => p.id === folderChildId)?.parentId, 1);
  assert.deepEqual(st.selectedIds, [folderChildId]);

  // 3. Select Children (9,33): selects only direct children of model2Id (not decalId grandchild)
  assert.equal(ev(10, model2Id), 1);
  assert.equal(ev(9, 33), 1);
  st = readState();
  assert.equal(st.selectedId, part1Id);
  assert.deepEqual(st.selectedIds, [part1Id, part2Id]);

  // 4. Paste Into (9,31): clones clipboard directly into a non-container Part AND into a service
  assert.equal(ev(19, part1Id, 'locked=1'), 1);
  assert.equal(ev(18, part1Id, 'Metal'), 1);
  assert.equal(ev(10, model2Id), 1);
  assert.equal(ev(9, 1), 1); // Copy model2Id + its children (part1Id, part2Id, decalId)

  // Paste Into a non-container Part (folderChildId >= ID_PART_BASE)
  assert.equal(ev(10, folderChildId), 1);
  assert.equal(ev(9, 31), 1);
  st = readState();
  const pastedIntoPartRootId = st.selectedId;
  assert.deepEqual(st.selectedIds, [pastedIntoPartRootId]);
  const pastedIntoPartRoot = st.parts.find((p) => p.id === pastedIntoPartRootId);
  assert.ok(pastedIntoPartRoot);
  assert.equal(pastedIntoPartRoot.className, 'Model');
  assert.equal(pastedIntoPartRoot.parentId, folderChildId);
  const pastedKids = st.parts.filter((p) => p.parentId === pastedIntoPartRootId);
  assert.equal(pastedKids.length, 2);
  const pastedMetalChild = pastedKids.find((p) => p.material === 'Metal');
  assert.ok(pastedMetalChild);
  assert.equal(pastedMetalChild.locked, true);
  assert.ok(st.parts.some((p) => p.parentId === pastedMetalChild.id && p.className === 'Decal'));

  // Undo removes the Paste Into hierarchy in 1 snapshot
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === pastedIntoPartRootId));

  // Paste Into a service (< ID_PART_BASE, ServerStorage = 10)
  assert.equal(ev(10, 10), 1);
  assert.equal(ev(9, 31), 1);
  st = readState();
  const pastedIntoSvcRootId = st.selectedId;
  assert.equal(st.parts.find((p) => p.id === pastedIntoSvcRootId)?.parentId, 10);

  // 5. Toggle Lock (9,34): mixed -> all locked -> all unlocked, with 1 undo snapshot per toggle
  assert.equal(ev(19, part1Id, 'locked=1'), 1);
  assert.equal(ev(19, part2Id, 'locked=0'), 1);
  assert.equal(ev(10, 0, `${part1Id},${part2Id}`), 1);
  assert.equal(ev(9, 34), 1); // mixed -> lock all
  st = readState();
  assert.equal(st.parts.find((p) => p.id === part1Id)?.locked, true);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.locked, true);

  assert.equal(ev(9, 34), 1); // all locked -> unlock all
  st = readState();
  assert.equal(st.parts.find((p) => p.id === part1Id)?.locked, false);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.locked, false);

  assert.equal(ev(20, 0), 1); // undo unlock -> all locked
  st = readState();
  assert.equal(st.parts.find((p) => p.id === part1Id)?.locked, true);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.locked, true);

  // 6. Toggle Anchor (9,35): all anchored -> all unanchored; mixed -> all anchored
  assert.equal(ev(19, part1Id, 'anchored=1'), 1);
  assert.equal(ev(19, part2Id, 'anchored=1'), 1);
  assert.equal(ev(10, 0, `${part1Id},${part2Id}`), 1);
  assert.equal(ev(9, 35), 1); // all anchored -> unanchor all
  st = readState();
  assert.equal(st.parts.find((p) => p.id === part1Id)?.anchored, false);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.anchored, false);

  assert.equal(ev(19, part1Id, 'anchored=1'), 1); // mixed
  assert.equal(ev(10, 0, `${part1Id},${part2Id}`), 1);
  assert.equal(ev(9, 35), 1); // mixed -> anchor all
  st = readState();
  assert.equal(st.parts.find((p) => p.id === part1Id)?.anchored, true);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.anchored, true);

  assert.equal(ev(20, 0), 1); // undo restores mixed state
  st = readState();
  assert.equal(st.parts.find((p) => p.id === part1Id)?.anchored, true);
  assert.equal(st.parts.find((p) => p.id === part2Id)?.anchored, false);

  // 7. Select All (9,36): selects all direct children of ID_WORKSPACE (1) only
  assert.equal(ev(9, 36), 1);
  st = readState();
  const expectedWsChildren = st.parts.filter((p) => p.parentId === 1).map((p) => p.id);
  assert.ok(expectedWsChildren.length >= 2);
  assert.equal(st.selectedId, expectedWsChildren[0]);
  assert.deepEqual(st.selectedIds, expectedWsChildren);
  assert.ok(!st.selectedIds.includes(part1Id)); // nested inside model2Id
  assert.ok(!st.selectedIds.includes(pastedIntoSvcRootId)); // under ServerStorage (10)
});

test('studio_decomp.wasm: BasePart/Instance properties (Reflectance, CastShadow, Massless, Shape, CollisionGroup, Archivable, CanTouch, CanQuery)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Defaults on newly inserted Part
  assert.equal(ev(24, 1, 'Part'), 1);
  let st = readState();
  const partId = st.selectedId;
  let part = st.parts.find((p) => p.id === partId);
  assert.ok(part);
  assert.equal(part.reflectance, 0);
  assert.equal(part.castShadow, true);
  assert.equal(part.massless, false);
  assert.equal(part.shape, 'Block');
  assert.equal(part.collisionGroup, 'Default');
  assert.equal(part.archivable, true);
  assert.equal(part.canTouch, true);
  assert.equal(part.canQuery, true);

  // Class-derived default shapes (Sphere -> Ball, Cylinder -> Cylinder, WedgePart -> Wedge, CornerWedgePart -> CornerWedge)
  for (const [cls, expectedShape] of [
    ['Sphere', 'Ball'],
    ['Cylinder', 'Cylinder'],
    ['WedgePart', 'Wedge'],
    ['CornerWedgePart', 'CornerWedge'],
  ]) {
    assert.equal(ev(24, 1, cls), 1);
    st = readState();
    const created = st.parts.find((p) => p.id === st.selectedId);
    assert.equal(created?.shape, expectedShape, `expected ${cls} to default to shape ${expectedShape}`);
  }

  // 2. Mutate all 8 properties via case 19u (both camelCase and PascalCase keys)
  assert.equal(ev(10, partId), 1);
  assert.equal(ev(19, partId, 'reflectance=0.75'), 1);
  assert.equal(ev(19, partId, 'CastShadow=0'), 1);
  assert.equal(ev(19, partId, 'massless=true'), 1);
  assert.equal(ev(19, partId, 'Shape=Cylinder'), 1);
  assert.equal(ev(19, partId, 'collisionGroup=Players'), 1);
  assert.equal(ev(19, partId, 'Archivable=false'), 1);
  assert.equal(ev(19, partId, 'canTouch=0'), 1);
  assert.equal(ev(19, partId, 'CanQuery=false'), 1);

  // Reject invalid Shape enum; clamp Reflectance to [0, 1]
  assert.equal(ev(19, partId, 'shape=Octahedron'), 0);
  assert.equal(ev(19, partId, 'Reflectance=1.8'), 1);

  st = readState();
  part = st.parts.find((p) => p.id === partId);
  assert.ok(part);
  assert.equal(part.reflectance, 1);
  assert.equal(part.castShadow, false);
  assert.equal(part.massless, true);
  assert.equal(part.shape, 'Cylinder');
  assert.equal(part.collisionGroup, 'Players');
  assert.equal(part.archivable, false);
  assert.equal(part.canTouch, false);
  assert.equal(part.canQuery, false);

  const props = new Map(st.properties.map((pr) => [pr.name, pr.value]));
  assert.equal(props.get('Reflectance'), '1.00');
  assert.equal(props.get('CastShadow'), 'false');
  assert.equal(props.get('Massless'), 'true');
  assert.equal(props.get('Shape'), 'Cylinder');
  assert.equal(props.get('CollisionGroup'), 'Players');
  assert.equal(props.get('Archivable'), 'false');
  assert.equal(props.get('CanTouch'), 'false');
  assert.equal(props.get('CanQuery'), 'false');

  // 3. Undo restores Reflectance from 1.00 back to 0.75
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(Math.abs(st.parts.find((p) => p.id === partId).reflectance - 0.75) < 0.01);

  // 4. Duplicate (9,27) preserves all 8 properties
  assert.equal(ev(10, partId), 1);
  assert.equal(ev(9, 27), 1);
  st = readState();
  const dup = st.parts.find((p) => p.id === st.selectedId);
  assert.ok(dup);
  assert.notEqual(dup.id, partId);
  assert.ok(Math.abs(dup.reflectance - 0.75) < 0.01);
  assert.equal(dup.castShadow, false);
  assert.equal(dup.massless, true);
  assert.equal(dup.shape, 'Cylinder');
  assert.equal(dup.collisionGroup, 'Players');
  assert.equal(dup.archivable, false);
  assert.equal(dup.canTouch, false);
  assert.equal(dup.canQuery, false);

  // 5. Empty collisionGroup resets back to Default
  assert.equal(ev(19, dup.id, 'CollisionGroup='), 1);
  st = readState();
  assert.equal(st.parts.find((p) => p.id === dup.id)?.collisionGroup, 'Default');
});

test('studio_decomp.wasm: hierarchical & multi-select Duplicate, multi-select Color/SelectChildren, and Undo/Redo multi-selection preservation', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // Build Model1 -> PartA -> DecalA, and Model2 -> PartB
  assert.equal(ev(24, 1, 'Model'), 1);
  const model1Id = readState().selectedId;
  assert.equal(ev(24, model1Id, 'Part'), 1);
  const partAId = readState().selectedId;
  assert.equal(ev(19, partAId, 'Reflectance=0.5'), 1);
  assert.equal(ev(24, partAId, 'Decal'), 1);
  const decalAId = readState().selectedId;

  assert.equal(ev(24, 1, 'Model'), 1);
  const model2Id = readState().selectedId;
  assert.equal(ev(24, model2Id, 'Part'), 1);
  const partBId = readState().selectedId;

  // 1. Hierarchical Duplicate (9,27) of Model1 clones Model1 + PartA + DecalA with remapped parents
  assert.equal(ev(10, model1Id), 1);
  assert.equal(ev(9, 27), 1);
  let st = readState();
  const dupModelId = st.selectedId;
  assert.notEqual(dupModelId, model1Id);
  assert.deepEqual(st.selectedIds, [dupModelId]);
  const dupPartA = st.parts.find((p) => p.parentId === dupModelId);
  assert.ok(dupPartA);
  assert.notEqual(dupPartA.id, partAId);
  assert.ok(Math.abs(dupPartA.reflectance - 0.5) < 0.01);
  const dupDecalA = st.parts.find((p) => p.parentId === dupPartA.id && p.className === 'Decal');
  assert.ok(dupDecalA);
  assert.notEqual(dupDecalA.id, decalAId);

  // Undo removes entire duplicated hierarchy in 1 step
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(!st.parts.some((p) => p.id === dupModelId));
  assert.ok(!st.parts.some((p) => p.id === dupPartA.id));
  assert.ok(!st.parts.some((p) => p.id === dupDecalA.id));
  assert.deepEqual(st.selectedIds, [model1Id]);

  // 2. Multi-select Duplicate (9,27) of [partAId, partBId] duplicates both + decalAId in 1 step
  assert.equal(ev(10, 0, `${partAId},${partBId}`), 1);
  assert.equal(ev(9, 27), 1);
  st = readState();
  assert.equal(st.selectedIds.length, 2);
  const [dupAId, dupBId] = st.selectedIds;
  assert.equal(st.parts.find((p) => p.id === dupAId)?.parentId, model1Id);
  assert.equal(st.parts.find((p) => p.id === dupBId)?.parentId, model2Id);
  assert.ok(st.parts.some((p) => p.parentId === dupAId && p.className === 'Decal'));

  // Undo restores exact multi-selection [partAId, partBId]
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.deepEqual(st.selectedIds, [partAId, partBId]);
  assert.equal(st.selectedId, partAId);

  // Redo restores duplicated roots [dupAId, dupBId]
  assert.equal(ev(21, 0), 1);
  st = readState();
  assert.deepEqual(st.selectedIds, [dupAId, dupBId]);

  // Undo again so model1/model2 have only original children
  assert.equal(ev(20, 0), 1);

  // 3. Multi-select Color (9,4) updates both selected parts in 1 undo snapshot
  assert.equal(ev(10, 0, `${partAId},${partBId}`), 1);
  const beforeA = readState().parts.find((p) => p.id === partAId);
  assert.equal(ev(9, 4), 1);
  st = readState();
  const afterA = st.parts.find((p) => p.id === partAId);
  const afterB = st.parts.find((p) => p.id === partBId);
  assert.equal(afterA.r, afterB.r);
  assert.equal(afterA.g, afterB.g);
  assert.equal(afterA.b, afterB.b);
  assert.notEqual(afterA.r, beforeA.r);

  // Undo restores original colors and preserves [partAId, partBId]
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.equal(st.parts.find((p) => p.id === partAId).r, beforeA.r);
  assert.deepEqual(st.selectedIds, [partAId, partBId]);

  // 4. Multi-select Select Children (9,33) across [model1Id, model2Id] selects [partAId, partBId]
  assert.equal(ev(10, 0, `${model1Id},${model2Id}`), 1);
  assert.equal(ev(9, 33), 1);
  st = readState();
  assert.deepEqual(st.selectedIds, [partAId, partBId]);
});

test('studio_decomp.wasm: teamCreateEnabled, GameSettings aliases, Capsule shape, Group as Folder (9,32), Paste at Original (9,37/38), Unlock All (9,39), Pause/Resume (9,40/41)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. teamCreateEnabled + GameSettings aliases
  let st = readState();
  assert.equal(st.gameSettings.teamCreateEnabled, false);
  assert.equal(ev(23, 0, 'teamCreateEnabled=true'), 1);
  assert.equal(ev(23, 0, 'allowHttpRequests=1'), 1);
  assert.equal(ev(23, 0, 'enableStudioAccessToApiServices=0'), 1);
  assert.equal(ev(23, 0, 'allowThirdPartySales=1'), 1);
  assert.equal(ev(23, 0, 'allowThirdPartyTeleports=1'), 1);
  assert.equal(ev(23, 0, 'privateServersEnabled=0'), 1);
  st = readState();
  assert.equal(st.gameSettings.teamCreateEnabled, true);
  assert.equal(st.gameSettings.httpEnabled, true);
  assert.equal(st.gameSettings.apiAccess, false);
  assert.equal(st.gameSettings.thirdPartySales, true);
  assert.equal(st.gameSettings.thirdPartyTeleports, true);
  assert.equal(st.gameSettings.allowPrivateServers, false);

  // 2. Capsule shape (0.751 PartType parity)
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(19, p1, 'Shape=Capsule'), 1);
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.shape, 'Capsule');

  // 3. Group as Folder (9,32) + Undo
  assert.equal(ev(24, 1, 'Part'), 1);
  const p2 = readState().selectedId;
  assert.equal(ev(10, 0, `${p1},${p2}`), 1);
  assert.equal(ev(9, 32), 1);
  st = readState();
  const folderId = st.selectedId;
  assert.equal(st.parts.find((p) => p.id === folderId)?.className, 'Folder');
  assert.equal(st.parts.find((p) => p.id === p1)?.parentId, folderId);
  assert.equal(st.parts.find((p) => p.id === p2)?.parentId, folderId);

  // 4. Paste at Original Location (9,37) keeps original parent (folderId) even when Workspace is selected
  assert.equal(ev(10, p1), 1);
  assert.equal(ev(9, 1), 1); // Copy p1 (parent = folderId)
  assert.equal(ev(10, 1), 1); // Select Workspace
  assert.equal(ev(9, 37), 1); // Paste at Original Location
  st = readState();
  const origPastedId = st.selectedId;
  assert.equal(st.parts.find((p) => p.id === origPastedId)?.parentId, folderId);

  // Paste Into at Original Location (9,38) pastes into selected_id (ServerStorage = 10)
  assert.equal(ev(10, 10), 1);
  assert.equal(ev(9, 38), 1);
  st = readState();
  assert.equal(st.parts.find((p) => p.id === st.selectedId)?.parentId, 10);

  // 5. Unlock All (9,39) unlocks all locked parts in 1 undo snapshot
  assert.equal(ev(19, p1, 'locked=1'), 1);
  assert.equal(ev(19, p2, 'locked=1'), 1);
  assert.equal(ev(9, 39), 1);
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.locked, false);
  assert.equal(st.parts.find((p) => p.id === p2)?.locked, false);
  assert.equal(ev(9, 39), 0); // none locked -> no-op
  assert.equal(ev(20, 0), 1); // undo restores both locked
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.locked, true);
  assert.equal(st.parts.find((p) => p.id === p2)?.locked, true);

  // 6. Pause (9,40) / Resume (9,41) / Play (9,24) / Stop (9,25) simulation transitions
  assert.equal(ev(9, 40), 0); // cannot pause while stopped
  assert.equal(ev(9, 24), 1); // Play -> running (1)
  assert.equal(readState().stats.runState, 1);
  assert.equal(ev(9, 40), 1); // Pause -> paused (2)
  assert.equal(readState().stats.runState, 2);
  assert.equal(ev(9, 41), 1); // Resume -> running (1)
  assert.equal(readState().stats.runState, 1);
  assert.equal(ev(9, 40), 1); // Pause -> paused (2)
  assert.equal(ev(9, 24), 1); // Play while paused -> resumes to running (1)
  assert.equal(readState().stats.runState, 1);
  assert.equal(ev(9, 25), 1); // Stop -> stopped (0)
  assert.equal(readState().stats.runState, 0);
});

test('studio_decomp.wasm: Insert Service singletons, undoCount/redoCount, PascalCase properties, and Explorer icons', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Static service Insert Service selects existing service (Lighting = 5) without duplicating
  let st = readState();
  const beforeCount = st.parts.length;
  assert.equal(ev(24, 0, 'Lighting'), 1);
  st = readState();
  assert.equal(st.selectedId, 5);
  assert.equal(st.parts.length, beforeCount);

  // 2. Dynamic service Insert Service (TweenService) inserts singleton at parentId=0, name="TweenService"
  assert.equal(ev(24, 0, 'TweenService'), 1);
  st = readState();
  const tweenId = st.selectedId;
  const tweenNode = st.explorer.find((n) => n.id === tweenId);
  assert.ok(tweenNode);
  assert.equal(tweenNode.parentId, 0);
  assert.equal(tweenNode.name, 'TweenService');
  assert.equal(tweenNode.className, 'TweenService');
  assert.equal(tweenNode.icon, 'service');
  const tweenProps = new Map(st.properties.map((pr) => [pr.name, pr.value]));
  assert.equal(tweenProps.get('Parent'), 'DataModel');

  // Re-inserting TweenService selects the existing singleton instead of creating a duplicate
  const countAfterTween = st.parts.length;
  assert.equal(ev(10, 1), 1);
  assert.equal(ev(24, 0, 'TweenService'), 1);
  st = readState();
  assert.equal(st.selectedId, tweenId);
  assert.equal(st.parts.length, countAfterTween);

  // Dynamic root services cannot be reparented under Workspace
  assert.equal(ev(19, tweenId, 'Parent=1'), 0);

  // 3. undoCount / redoCount track exact stack depth
  assert.equal(st.undoCount, 1);
  assert.equal(st.redoCount, 0);
  assert.equal(ev(24, 1, 'Part'), 1);
  const pId = readState().selectedId;
  assert.equal(readState().undoCount, 2);
  assert.equal(ev(20, 0), 1); // Undo Part insert
  assert.equal(readState().undoCount, 1);
  assert.equal(readState().redoCount, 1);
  assert.equal(ev(21, 0), 1); // Redo Part insert
  assert.equal(readState().undoCount, 2);
  assert.equal(readState().redoCount, 0);

  // 4. PascalCase property keys in case 19u
  assert.equal(ev(19, pId, 'Name=HeroBlock'), 1);
  assert.equal(ev(19, pId, 'Position=1, 2, 3'), 1);
  assert.equal(ev(19, pId, 'Size=6, 7, 8'), 1);
  assert.equal(ev(19, pId, 'Orientation=10, 20, 30'), 1);
  assert.equal(ev(19, pId, 'Color=12, 34, 56'), 1);
  assert.equal(ev(19, pId, 'Material=Glass'), 1);
  assert.equal(ev(19, pId, 'Anchored=0'), 1);
  assert.equal(ev(19, pId, 'CanCollide=0'), 1);
  assert.equal(ev(19, pId, 'Locked=1'), 1);
  st = readState();
  const p = st.parts.find((x) => x.id === pId);
  assert.equal(p.name, 'HeroBlock');
  assert.equal(p.x, 1);
  assert.equal(p.y, 2);
  assert.equal(p.z, 3);
  assert.equal(p.sx, 6);
  assert.equal(p.sy, 7);
  assert.equal(p.sz, 8);
  assert.equal(p.rx, 10);
  assert.equal(p.ry, 20);
  assert.equal(p.rz, 30);
  assert.equal(p.r, 12);
  assert.equal(p.g, 34);
  assert.equal(p.b, 56);
  assert.equal(p.material, 'Glass');
  assert.equal(p.anchored, false);
  assert.equal(p.canCollide, false);
  assert.equal(p.locked, true);

  // 5. Semantic Explorer icons for Constraint, Attachment, Effect, Remote, Value
  for (const [cls, expectedIcon] of [
    ['HingeConstraint', 'constraint'],
    ['Attachment', 'attachment'],
    ['ParticleEmitter', 'effect'],
    ['RemoteEvent', 'remote'],
    ['IntValue', 'value'],
  ]) {
    assert.equal(ev(24, 1, cls), 1);
    const node = readState().explorer.find((n) => n.id === readState().selectedId);
    assert.equal(node?.icon, expectedIcon, `expected ${cls} icon === ${expectedIcon}`);
  }
});

test('studio_decomp.wasm: scientific notation floats, strict trailing-garbage rejection, size<=2048 & maxPlayers<=700 clamps, and root service guards', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Scientific notation floats + strict trailing-garbage rejection
  assert.equal(ev(24, 1, 'Part'), 1);
  const pId = readState().selectedId;
  assert.equal(ev(19, pId, 'pos=1.5e2, -2.5e1, 5e-2'), 1);
  assert.equal(ev(19, pId, 'transparency=5e-1'), 1);
  assert.equal(ev(19, pId, 'size=5000, 0.01, 2048'), 1); // clamps to [0.05, 2048]
  assert.equal(ev(19, pId, 'pos=1, 2, 3abc'), 0);
  assert.equal(ev(19, pId, 'color=10, 20, 30xyz'), 0);
  assert.equal(ev(19, pId, 'transparency=0.5bad'), 0);
  assert.equal(ev(19, pId, 'reflectance=0.25bad'), 0);

  let st = readState();
  const p = st.parts.find((x) => x.id === pId);
  assert.equal(p.x, 150);
  assert.equal(p.y, -25);
  assert.ok(Math.abs(p.z - 0.05) < 0.01);
  assert.ok(Math.abs(p.transparency - 0.5) < 0.01);
  assert.equal(p.sx, 2048);
  assert.ok(Math.abs(p.sy - 0.05) < 0.01);
  assert.equal(p.sz, 2048);

  // 2. maxPlayers allows up to 700 (clamps > 700 to 700)
  assert.equal(ev(23, 0, 'maxPlayers=500'), 1);
  assert.equal(readState().gameSettings.maxPlayers, 500);
  assert.equal(ev(23, 0, 'maxPlayers=999'), 1);
  assert.equal(readState().gameSettings.maxPlayers, 700);

  // 3. Dynamic DataModel root services cannot be Deleted/Cut/Copied/Duplicated/Grouped, but CAN receive Paste
  assert.equal(ev(24, 0, 'CollectionService'), 1);
  const svcId = readState().selectedId;
  assert.equal(ev(9, 26), 0); // Delete rejected
  assert.equal(ev(9, 2), 0); // Cut rejected
  assert.equal(ev(9, 1), 0); // Copy rejected
  assert.equal(ev(9, 27), 0); // Duplicate rejected
  assert.equal(ev(9, 5), 0); // Group rejected
  assert.equal(ev(9, 32), 0); // Group as Folder rejected
  assert.ok(readState().parts.some((x) => x.id === svcId));

  // Copy Part, select CollectionService, Paste (9,30) into CollectionService
  assert.equal(ev(10, pId), 1);
  assert.equal(ev(9, 1), 1);
  assert.equal(ev(10, svcId), 1);
  assert.equal(ev(9, 30), 1);
  st = readState();
  assert.equal(st.parts.find((x) => x.id === st.selectedId)?.parentId, svcId);
});

test('studio_decomp.wasm: Gizmo Transform (25,4), Invert Selection (9,42), Deselect (9,43), strict studioSettings validation, root-service rename guard, and 0.751 insert classes', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Gizmo tool 4 = Transform accepted; 5 rejected
  assert.equal(ev(25, 4), 1);
  assert.equal(readState().gizmoTool, 4);
  assert.equal(ev(25, 5), 0);
  assert.equal(readState().gizmoTool, 4);

  // 2. Invert Selection (9,42) and Deselect (9,43)
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  const wsAll = readState().parts.filter((p) => p.parentId === 1).map((p) => p.id);
  assert.equal(ev(10, p1), 1);
  assert.equal(ev(9, 42), 1);
  let st = readState();
  assert.deepEqual(st.selectedIds, wsAll.filter((id) => id !== p1));
  assert.equal(ev(9, 43), 1); // Deselect
  st = readState();
  assert.equal(st.selectedId, 0);
  assert.deepEqual(st.selectedIds, []);

  // 3. Strict studioSettings bool & number validation
  assert.equal(ev(22, 0, 'moveIncrement=0.25'), 1);
  assert.equal(ev(22, 0, 'moveIncrement=abc'), 0);
  assert.equal(ev(22, 0, 'cameraSpeed=-1'), 0);
  assert.equal(ev(22, 0, 'showGrid=invalid'), 0);
  assert.equal(ev(22, 0, 'showGrid=0'), 1);
  st = readState();
  const sMap = new Map(st.studioSettings.map((s) => [s.key, s.value]));
  assert.equal(sMap.get('moveIncrement'), 0.25);
  assert.equal(sMap.get('showGrid'), false);

  // 4. Root service rename guard (both case 16u and case 19u Name=)
  assert.equal(ev(24, 0, 'HttpService'), 1);
  const httpId = readState().selectedId;
  assert.equal(ev(16, httpId, 'NotHttp'), 0);
  assert.equal(ev(19, httpId, 'Name=NotHttp'), 0);
  assert.equal(readState().parts.find((p) => p.id === httpId)?.name, 'HttpService');

  // 5. Studio 0.751 expanded insert classes
  for (const cls of [
    'PartOperation',
    'IntersectOperation',
    'SpecialMesh',
    'Color3Value',
    'Configuration',
    'Actor',
    'StyleSheet',
    'StyleRule',
    'UIBlur',
    'MaterialVariant',
  ]) {
    assert.equal(ev(24, 1, cls), 1, `expected 0.751 class ${cls} accepted`);
  }
});

test('studio_decomp.wasm: TestService singleton, TopSurface/BottomSurface BasePart properties, and showConstraintDetails/showWelds settings', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. TestService singleton
  assert.equal(ev(24, 0, 'TestService'), 1);
  let st = readState();
  const tsId = st.selectedId;
  const tsNode = st.explorer.find((n) => n.id === tsId);
  assert.equal(tsNode?.parentId, 0);
  assert.equal(tsNode?.name, 'TestService');
  assert.equal(tsNode?.icon, 'service');

  // 2. TopSurface & BottomSurface defaults, mutation, invalid rejection, Duplicate & Undo
  assert.equal(ev(24, 1, 'Part'), 1);
  const pId = readState().selectedId;
  st = readState();
  let part = st.parts.find((p) => p.id === pId);
  assert.equal(part.topSurface, 'Smooth');
  assert.equal(part.bottomSurface, 'Smooth');

  assert.equal(ev(19, pId, 'TopSurface=Studs'), 1);
  assert.equal(ev(19, pId, 'bottomSurface=Inlet'), 1);
  assert.equal(ev(19, pId, 'TopSurface=BogusSurface'), 0);
  st = readState();
  part = st.parts.find((p) => p.id === pId);
  assert.equal(part.topSurface, 'Studs');
  assert.equal(part.bottomSurface, 'Inlet');
  const props = new Map(st.properties.map((pr) => [pr.name, pr.value]));
  assert.equal(props.get('TopSurface'), 'Studs');
  assert.equal(props.get('BottomSurface'), 'Inlet');

  // Duplicate preserves TopSurface/BottomSurface
  assert.equal(ev(9, 27), 1);
  st = readState();
  const dup = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(dup.topSurface, 'Studs');
  assert.equal(dup.bottomSurface, 'Inlet');

  // 3. showConstraintDetails & showWelds studioSettings
  assert.equal(ev(22, 0, 'showConstraintDetails=1'), 1);
  assert.equal(ev(22, 0, 'showWelds=true'), 1);
  st = readState();
  const sMap = new Map(st.studioSettings.map((s) => [s.key, s.value]));
  assert.equal(sMap.get('showConstraintDetails'), true);
  assert.equal(sMap.get('showWelds'), true);
});

test('studio_decomp.wasm: ribbon toggle verbs (44..47), Command Bar warn/error, and overflow-safe int parsing', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Ribbon toggle verbs 44 (showWelds), 45 (showConstraintDetails), 46 (showGrid), 47 (snapToGrid)
  assert.equal(ev(9, 44), 1);
  assert.equal(ev(9, 45), 1);
  assert.equal(ev(9, 46), 1); // default true -> false
  assert.equal(ev(9, 47), 1); // default true -> false
  let st = readState();
  const sMap = new Map(st.studioSettings.map((s) => [s.key, s.value]));
  assert.equal(sMap.get('showWelds'), true);
  assert.equal(sMap.get('showConstraintDetails'), true);
  assert.equal(sMap.get('showGrid'), false);
  assert.equal(sMap.get('snapToGrid'), false);

  // Verify ribbon button active state reflects studioSettings
  const modelButtons = st.ribbonGroups[1].flatMap((g) => g.buttons);
  assert.equal(modelButtons.find((b) => b.id === 'showWeldsAction')?.active, true);
  assert.equal(modelButtons.find((b) => b.id === 'showConstraintDetailsAction')?.active, true);
  assert.equal(modelButtons.find((b) => b.id === 'toggleDragGridAction')?.active, false);
  const viewButtons = st.ribbonGroups[4].flatMap((g) => g.buttons);
  assert.equal(viewButtons.find((b) => b.id === 'toggle3DGridAction')?.active, false);

  // 2. Command Bar warn() and error()
  assert.equal(ev(11, 0, 'warn("low fps")'), 1);
  assert.equal(ev(11, 0, 'error("boom")'), 1);
  st = readState();
  assert.ok(st.output.includes('[WARN] low fps'));
  assert.ok(st.output.includes('[ERROR] boom'));

  // 3. Overflow-safe int parsing rejects > INT32_MAX cleanly
  assert.equal(ev(23, 0, 'maxPlayers=999999999999'), 0);
});

test('studio_decomp.wasm: 0.751 Audio graph classes, grid preset verbs (48..50), rendering toggle verbs (51..53), and 16-slot undo/redo ring-buffer wraparound', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. 0.751 Audio graph classes + sound icon
  for (const cls of ['AudioPlayer', 'AudioEmitter', 'AudioDeviceOutput', 'AudioFader']) {
    assert.equal(ev(24, 15, cls), 1, `expected ${cls} accepted`);
    const st = readState();
    const node = st.explorer.find((n) => n.id === st.selectedId);
    assert.equal(node?.icon, 'sound');
    assert.equal(node?.parentId, 15);
  }
  assert.equal(ev(24, 15, 'Wire'), 1);

  // 2. Grid preset verbs 48 (2 studs), 49 (4 studs), 50 (16 studs)
  const getSetting = (k) => new Map(readState().studioSettings.map((s) => [s.key, s.value])).get(k);
  assert.equal(ev(9, 48), 1);
  assert.equal(getSetting('moveIncrement'), 2);
  assert.equal(ev(9, 49), 1);
  assert.equal(getSetting('moveIncrement'), 4);
  assert.equal(ev(9, 50), 1);
  assert.equal(getSetting('moveIncrement'), 16);

  // 3. View rendering toggle verbs 51 (wireframeRendering), 52 (uiVisibility), 53 (gridMaterial)
  assert.equal(ev(9, 51), 1);
  assert.equal(ev(9, 52), 1); // default true -> false
  assert.equal(ev(9, 53), 1);
  let st = readState();
  const sMap = new Map(st.studioSettings.map((s) => [s.key, s.value]));
  assert.equal(sMap.get('wireframeRendering'), true);
  assert.equal(sMap.get('uiVisibility'), false);
  assert.equal(sMap.get('gridMaterial'), true);
  const viewButtons = st.ribbonGroups[4].flatMap((g) => g.buttons);
  assert.equal(viewButtons.find((b) => b.id === 'toggleWireframeRenderingAction')?.active, true);
  assert.equal(viewButtons.find((b) => b.id === 'toggleUIVisibilityAction')?.active, false);
  assert.equal(viewButtons.find((b) => b.id === 'toggleGridMaterialAction')?.active, true);

  // 4. 16-slot undo/redo ring-buffer wraparound stress test (20 pushes -> 16 undos -> 16 redos)
  assert.equal(ev(5, 0), 1); // Fresh Baseplate resets undo stack
  const baseCount = readState().parts.length;
  for (let i = 0; i < 20; i++) {
    assert.equal(ev(24, 1, 'Part'), 1);
  }
  assert.equal(readState().parts.length, baseCount + 20);
  assert.equal(readState().undoCount, 16);
  for (let i = 0; i < 16; i++) {
    assert.equal(ev(20, 0), 1);
  }
  assert.equal(ev(20, 0), 0); // stack exhausted
  assert.equal(readState().parts.length, baseCount + 4);
  assert.equal(readState().undoCount, 0);
  assert.equal(readState().redoCount, 16);
  for (let i = 0; i < 16; i++) {
    assert.equal(ev(21, 0), 1);
  }
  assert.equal(ev(21, 0), 0); // redo stack exhausted
  assert.equal(readState().parts.length, baseCount + 20);
  assert.equal(readState().undoCount, 16);
  assert.equal(readState().redoCount, 0);
});

test('studio_decomp.wasm: BasePart.MaterialVariant, full 0.751 Audio effect/input + Selection classes, and showBoundingBoxes (54) / snapRotate (55)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. BasePart.MaterialVariant round-trip, Duplicate, Undo, and clear
  assert.equal(ev(24, 1, 'Part'), 1);
  const pId = readState().selectedId;
  assert.equal(readState().parts.find((p) => p.id === pId)?.materialVariant, '');
  assert.equal(ev(19, pId, 'MaterialVariant=BrushedSteel'), 1);
  let st = readState();
  assert.equal(st.parts.find((p) => p.id === pId)?.materialVariant, 'BrushedSteel');
  assert.equal(new Map(st.properties.map((pr) => [pr.name, pr.value])).get('MaterialVariant'), 'BrushedSteel');

  assert.equal(ev(9, 27), 1); // Duplicate preserves MaterialVariant
  st = readState();
  const dupId = st.selectedId;
  assert.equal(st.parts.find((p) => p.id === dupId)?.materialVariant, 'BrushedSteel');
  assert.equal(ev(19, dupId, 'materialVariant='), 1); // Clear MaterialVariant
  assert.equal(readState().parts.find((p) => p.id === dupId)?.materialVariant, '');

  // 2. Full 0.751 Audio effect/input + Selection classes
  for (const cls of [
    'AudioDeviceInput',
    'AudioEqualizer',
    'AudioCompressor',
    'AudioReverb',
    'AudioChorus',
    'AudioDistortion',
    'AudioEcho',
    'AudioFlanger',
    'AudioPitchShifter',
    'AudioAnalyzer',
  ]) {
    assert.equal(ev(24, 15, cls), 1, `expected ${cls} accepted`);
    const node = readState().explorer.find((n) => n.id === readState().selectedId);
    assert.equal(node?.icon, 'sound');
  }
  assert.equal(ev(24, 1, 'SelectionBox'), 1);
  assert.equal(ev(24, 1, 'SelectionSphere'), 1);

  // 3. Verbs 54 (showBoundingBoxes) and 55 (snapRotate) + ribbon active state
  assert.equal(ev(9, 54), 1);
  assert.equal(ev(9, 55), 1); // default true -> false
  st = readState();
  const sMap = new Map(st.studioSettings.map((s) => [s.key, s.value]));
  assert.equal(sMap.get('showBoundingBoxes'), true);
  assert.equal(sMap.get('snapRotate'), false);
  const viewButtons = st.ribbonGroups[4].flatMap((g) => g.buttons);
  assert.equal(viewButtons.find((b) => b.id === 'DEPRECATED_toggleBoundingBoxVisibilityAction')?.active, true);
  const modelButtons = st.ribbonGroups[1].flatMap((g) => g.buttons);
  assert.equal(modelButtons.find((b) => b.id === 'toggleRotateGridAction')?.active, false);
});

test('studio_decomp.wasm: Group centroid pivot, AudioFilter/AudioLimiter + Joint classes, batch-reset on Undo, and strict gameSettings floats', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Group centroid pivot calculation
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(19, p1, 'pos=10, 20, 30'), 1);
  assert.equal(ev(24, 1, 'Part'), 1);
  const p2 = readState().selectedId;
  assert.equal(ev(19, p2, 'pos=30, 40, 50'), 1);
  assert.equal(ev(10, 0, `${p1},${p2}`), 1);
  assert.equal(ev(9, 5), 1); // Group into Model
  let st = readState();
  const model = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(model.className, 'Model');
  assert.equal(model.x, 20);
  assert.equal(model.y, 30);
  assert.equal(model.z, 40);

  // 2. AudioFilter, AudioLimiter, and legacy JointInstance classes (Snap/Glue/Motor/ManualWeld/ManualGlue)
  for (const cls of ['AudioFilter', 'AudioLimiter']) {
    assert.equal(ev(24, 15, cls), 1);
    assert.equal(readState().explorer.find((n) => n.id === readState().selectedId)?.icon, 'sound');
  }
  for (const cls of ['Snap', 'Glue', 'Motor', 'ManualWeld', 'ManualGlue']) {
    assert.equal(ev(24, p1, cls), 1);
    const jId = readState().selectedId;
    assert.equal(readState().explorer.find((n) => n.id === jId)?.icon, 'constraint');
    assert.equal(ev(19, jId, 'Part0=PartA'), 1);
    assert.equal(ev(19, jId, 'Part1=PartB'), 1);
    const jProps = new Map(readState().properties.map((pr) => [pr.name, pr.value]));
    assert.equal(jProps.get('Part0'), 'PartA');
    assert.equal(jProps.get('Part1'), 'PartB');
  }

  // 3. Unclosed undo batch is reset cleanly on Undo so subsequent edits still push undo snapshots
  assert.equal(ev(28, 1), 1); // begin batch (intentionally unclosed)
  assert.equal(ev(19, p1, 'locked=1'), 1);
  assert.equal(ev(20, 0), 1); // undo resets batch depth
  const beforeUndoCount = readState().undoCount;
  assert.equal(ev(19, p1, 'locked=1'), 1);
  assert.equal(ev(19, p1, 'anchored=0'), 1);
  assert.equal(readState().undoCount, Math.min(16, beforeUndoCount + 2));

  // 4. Strict gameSettings float validation & maxSlopeAngle clamp [0, 89]
  assert.equal(ev(23, 0, 'gravity=196.2bad'), 0);
  assert.equal(ev(23, 0, 'walkSpeed=16xyz'), 0);
  assert.equal(ev(23, 0, 'maxSlopeAngle=120'), 1);
  assert.equal(readState().gameSettings.maxSlopeAngle, 89);
});

test('studio_decomp.wasm: popup mutual exclusion (file/account/context menus), True/False bools, PartOperation 4x1x2 default size, and 0.751 classes', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Popup mutual exclusion: file menu <-> context menu <-> account menu
  assert.equal(ev(1, 0, '1'), 1); // file_menu_open = true
  assert.equal(readState().fileMenuOpen, true);
  assert.equal(ev(15, 1, 'explorer:120,240'), 1); // context menu closes file menu
  let st = readState();
  assert.equal(st.contextMenu.open, true);
  assert.equal(st.fileMenuOpen, false);
  assert.equal(ev(2, 0, '1'), 1); // account menu closes context menu
  st = readState();
  assert.equal(st.accountMenuOpen, true);
  assert.equal(st.contextMenu.open, false);

  // 2. PartOperation default BasePart size (4, 1, 2) + True/False bool parsing
  assert.equal(ev(24, 1, 'PartOperation'), 1);
  st = readState();
  const op = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(op.sx, 4);
  assert.equal(op.sy, 1);
  assert.equal(op.sz, 2);
  assert.equal(ev(19, op.id, 'Anchored=False'), 1);
  assert.equal(ev(19, op.id, 'Locked=True'), 1);
  st = readState();
  const op2 = st.parts.find((p) => p.id === op.id);
  assert.equal(op2.anchored, false);
  assert.equal(op2.locked, true);

  // 3. New 0.751 classes accepted
  for (const cls of [
    'ForceField',
    'Explosion',
    'DragDetector',
    'Dialog',
    'DialogChoice',
    'Animation',
    'Animator',
    'AnimationController',
    'KeyframeSequence',
    'HumanoidDescription',
    'Path2D',
    'ParticleEmitter2D',
  ]) {
    assert.equal(ev(24, 1, cls), 1, `expected ${cls} accepted`);
  }
});

test('studio_decomp.wasm: multi-select id=0 for Color/Material (17/18), runState reset on place open, uninstalled plugin guard, and new modals', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Multi-select id=0 for case 17u (Color) and case 18u (Material) in 1 undo snapshot each
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(24, 1, 'Part'), 1);
  const p2 = readState().selectedId;
  assert.equal(ev(10, 0, `${p1},${p2}`), 1);
  assert.equal(ev(17, 0, '11, 22, 33'), 1);
  assert.equal(ev(18, 0, 'DiamondPlate'), 1);
  let st = readState();
  for (const id of [p1, p2]) {
    const part = st.parts.find((x) => x.id === id);
    assert.equal(part.r, 11);
    assert.equal(part.g, 22);
    assert.equal(part.b, 33);
    assert.equal(part.material, 'DiamondPlate');
  }
  assert.equal(ev(20, 0), 1); // 1 undo restores both materials
  st = readState();
  assert.equal(st.parts.find((x) => x.id === p1)?.material, 'Plastic');
  assert.equal(st.parts.find((x) => x.id === p2)?.material, 'Plastic');

  // 2. runState resets to 0 when opening a new template
  assert.equal(ev(9, 24), 1);
  assert.equal(readState().stats.runState, 1);
  assert.equal(ev(5, 1), 1); // Classic Baseplate
  assert.equal(readState().stats.runState, 0);

  // 3. Uninstalled plugin cannot be re-enabled until reinstalled
  assert.equal(ev(22, 200, 'builtin_rig:uninstall=1'), 1);
  assert.equal(ev(22, 200, 'builtin_rig=1'), 0);
  assert.equal(ev(22, 200, 'builtin_rig'), 0);
  assert.equal(ev(22, 200), 0);
  assert.equal(readState().plugins.find((p) => p.id === 'builtin_rig')?.enabled, false);

  // 4. New SystemMenu modals accepted
  for (const m of ['beta_features', 'fast_flags', 'save_to_roblox', 'export_place']) {
    assert.equal(ev(14, 0, m), 1, `expected modal ${m} accepted`);
    assert.equal(readState().activeModal, m);
  }
});

test('studio_decomp.wasm: multi-select id=0 for case 19u properties & reparenting (1 undo snapshot) and UnionOperation/UnreliableRemoteEvent/FileMesh', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Multi-select id=0 for case 19u (Reflectance, CastShadow, Shape, Parent) in 1 undo snapshot each
  assert.equal(ev(24, 1, 'Folder'), 1);
  const folderId = readState().selectedId;
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(24, 1, 'Part'), 1);
  const p2 = readState().selectedId;

  assert.equal(ev(10, 0, `${p1},${p2}`), 1);
  assert.equal(ev(19, 0, 'Reflectance=0.4'), 1);
  assert.equal(ev(19, 0, 'CastShadow=false'), 1);
  assert.equal(ev(19, 0, 'Shape=Ball'), 1);
  assert.equal(ev(19, 0, `Parent=${folderId}`), 1);

  let st = readState();
  for (const id of [p1, p2]) {
    const p = st.parts.find((x) => x.id === id);
    assert.ok(Math.abs(p.reflectance - 0.4) < 0.01);
    assert.equal(p.castShadow, false);
    assert.equal(p.shape, 'Ball');
    assert.equal(p.parentId, folderId);
  }

  // 1 undo restores both parts' parent back to Workspace (1)
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.equal(st.parts.find((x) => x.id === p1)?.parentId, 1);
  assert.equal(st.parts.find((x) => x.id === p2)?.parentId, 1);

  // 2. UnionOperation (4x1x2), UnreliableRemoteEvent (remote icon), FileMesh
  assert.equal(ev(24, 1, 'UnionOperation'), 1);
  st = readState();
  const uo = st.parts.find((x) => x.id === st.selectedId);
  assert.equal(uo.sx, 4);
  assert.equal(uo.sy, 1);
  assert.equal(uo.sz, 2);

  assert.equal(ev(24, 8, 'UnreliableRemoteEvent'), 1);
  st = readState();
  assert.equal(st.explorer.find((n) => n.id === st.selectedId)?.icon, 'remote');
  assert.equal(ev(24, p1, 'FileMesh'), 1);
});

test('studio_decomp.wasm: game-list upsert dedup, multi-select rename (16u), single shortcut removal, and complete 0.751 Audio* classes', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();

  // 1. Game-list upsert dedup by place_id_str
  exp.rbx_wasm_reset_arena();
  exp.rbx_studio_wasm_add_game_str(writeStr('1818'), writeStr('Crossroads'), writeStr('v1'));
  exp.rbx_wasm_reset_arena();
  exp.rbx_studio_wasm_add_game_str(writeStr('1818'), writeStr('Crossroads Updated'), writeStr('v2'));
  let st = readState();
  assert.equal(st.games.length, 1);
  assert.equal(st.games[0].name, 'Crossroads Updated');
  assert.equal(st.games[0].desc, 'v2');

  // 2. Multi-select rename (case 16u, id=0) in 1 undo snapshot
  assert.equal(ev(5, 0), 1); // Baseplate
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(24, 1, 'Part'), 1);
  const p2 = readState().selectedId;
  assert.equal(ev(10, 0, `${p1},${p2}`), 1);
  assert.equal(ev(16, 0, 'BatchNamed'), 1);
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.name, 'BatchNamed');
  assert.equal(st.parts.find((p) => p.id === p2)?.name, 'BatchNamed');
  assert.equal(ev(20, 0), 1); // 1 undo restores both names
  st = readState();
  assert.notEqual(st.parts.find((p) => p.id === p1)?.name, 'BatchNamed');
  assert.notEqual(st.parts.find((p) => p.id === p2)?.name, 'BatchNamed');

  // 3. Single custom shortcut removal (shortcut:<action>=)
  assert.equal(ev(22, 0, 'shortcut:Copy=Ctrl+Shift+C'), 1);
  assert.equal(ev(22, 0, 'shortcut:Paste=Ctrl+Shift+V'), 1);
  assert.equal(ev(22, 0, 'shortcut:Copy='), 1);
  st = readState();
  assert.equal(st.customShortcuts['Copy'], undefined);
  assert.equal(st.customShortcuts['Paste'], 'Ctrl+Shift+V');

  // 4. Complete 0.751 Audio* classes
  for (const cls of [
    'AudioChannelSplitter',
    'AudioChannelMixer',
    'AudioWindSynthesizer',
    'AudioGate',
    'AudioRecorder',
    'AudioTextToSpeech',
    'AudioSpeechToText',
  ]) {
    assert.equal(ev(24, 15, cls), 1, `expected ${cls} accepted`);
    assert.equal(readState().explorer.find((n) => n.id === readState().selectedId)?.icon, 'sound');
  }
});

test('studio_decomp.wasm: StarterCharacterScripts/StarterPlayerScripts services, accurate service Parent property, and expanded container Paste', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. StarterCharacterScripts (17) and StarterPlayerScripts (18) under StarterPlayer (13)
  let st = readState();
  const scs = st.explorer.find((n) => n.className === 'StarterCharacterScripts');
  const sps = st.explorer.find((n) => n.className === 'StarterPlayerScripts');
  assert.ok(scs);
  assert.ok(sps);
  assert.equal(scs.id, 17);
  assert.equal(scs.parentId, 13);
  assert.equal(sps.id, 18);
  assert.equal(sps.parentId, 13);

  // Selecting StarterPlayerScripts reports Parent="StarterPlayer" (not "Workspace")
  assert.equal(ev(10, 18), 1);
  st = readState();
  const spsProps = new Map(st.properties.map((pr) => [pr.name, pr.value]));
  assert.equal(spsProps.get('Name'), 'StarterPlayerScripts');
  assert.equal(spsProps.get('Parent'), 'StarterPlayer');

  // Insert Service for StarterPlayerScripts selects existing singleton (18) without duplicating
  const partsBefore = st.parts.length;
  assert.equal(ev(24, 0, 'StarterPlayerScripts'), 1);
  assert.equal(readState().selectedId, 18);
  assert.equal(readState().parts.length, partsBefore);

  // 2. Expanded container classes (CanvasGroup, SoundGroup, StyleSheet) accept Paste (9,30) directly
  assert.equal(ev(24, 15, 'SoundGroup'), 1);
  const sgId = readState().selectedId;
  assert.equal(ev(24, 15, 'Sound'), 1);
  const sndId = readState().selectedId;
  assert.equal(ev(10, sndId), 1);
  assert.equal(ev(9, 1), 1); // Copy Sound
  assert.equal(ev(10, sgId), 1); // Select SoundGroup container
  assert.equal(ev(9, 30), 1); // Paste into SoundGroup
  st = readState();
  assert.equal(st.parts.find((p) => p.id === st.selectedId)?.parentId, sgId);
});

test('studio_decomp.wasm: RFC 8259 JSON safety for numeric studioSettings (.5/+2/05/1e2), leading-zero placeId, and Command Bar whitespace trimming', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();

  // 1. Numeric studioSettings with leading dot, plus sign, leading zero, or scientific notation always serialize as valid JSON
  assert.equal(ev(22, 0, 'moveIncrement=.5'), 1);
  assert.equal(ev(22, 0, 'rotateIncrement=+15'), 1);
  assert.equal(ev(22, 0, 'autoSaveInterval=05'), 1);
  assert.equal(ev(22, 0, 'cameraSpeed=1e1'), 1);
  let st = readState();
  const sMap = new Map(st.studioSettings.map((s) => [s.key, s.value]));
  assert.equal(sMap.get('moveIncrement'), 0.5);
  assert.equal(sMap.get('rotateIncrement'), 15);
  assert.equal(sMap.get('autoSaveInterval'), 5);
  assert.equal(sMap.get('cameraSpeed'), 10);

  // 2. Leading-zero placeId string is normalized so render_ui_json never emits invalid JSON like 001818
  exp.rbx_wasm_reset_arena();
  exp.rbx_studio_wasm_add_game_str(writeStr('001818'), writeStr('ZeroPad'), writeStr(''));
  exp.rbx_wasm_reset_arena();
  exp.rbx_studio_wasm_add_game_str(writeStr('000'), writeStr('ZeroOnly'), writeStr(''));
  st = readState();
  assert.equal(st.games.length, 2);
  assert.equal(st.games[0].placeId, 1818);
  assert.equal(st.games[1].placeId, 0);

  // 3. Command Bar trims leading/trailing whitespace before dispatch
  assert.equal(ev(11, 0, '   \t  '), 0); // whitespace-only rejected
  assert.equal(ev(11, 0, '  print("hello trim")  '), 1);
  assert.equal(ev(11, 0, '\twarn("w")\n'), 1);
  st = readState();
  assert.ok(st.output.includes('hello trim'));
  assert.ok(st.output.includes('[WARN] w'));
  assert.equal(ev(11, 0, '  clear  '), 1);
  assert.equal(readState().output.length, 0);
});

test('studio_decomp.wasm: float overflow rejection, strict maxPlayers/contextMenu parsing, and 0.751 Clouds/ColorGrading/UI/Wrap/TextChat classes', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Float overflow rejection (1e40 rejected, 1e-45 underflows cleanly to 0)
  assert.equal(ev(24, 1, 'Part'), 1);
  const pId = readState().selectedId;
  assert.equal(ev(19, pId, 'pos=1e40, 0, 0'), 0);
  assert.equal(ev(19, pId, 'pos=1e-45, 2, 3'), 1);
  assert.equal(readState().parts.find((p) => p.id === pId)?.x, 0);

  // 2. Strict trailing-garbage rejection on maxPlayers and context menu
  assert.equal(ev(23, 0, 'maxPlayers=50bad'), 0);
  assert.equal(ev(15, 1, 'explorer:10,20garbage'), 0);
  assert.equal(ev(15, 1, 'explorer:10,20'), 1);

  // 3. 0.751 Clouds/ColorGradingEffect (lighting icon), UIFlexItem/UIDragDetector, Wrap*, TextChat*, LineForce
  for (const cls of ['Clouds', 'ColorGradingEffect']) {
    assert.equal(ev(24, 5, cls), 1, `expected ${cls} accepted`);
    assert.equal(readState().explorer.find((n) => n.id === readState().selectedId)?.icon, 'lighting');
  }
  for (const cls of [
    'LineForce',
    'UIFlexItem',
    'UIDragDetector',
    'WrapLayer',
    'WrapTarget',
    'WrapDeformer',
    'TextChatCommand',
    'TextChannel',
  ]) {
    assert.equal(ev(24, 1, cls), 1, `expected ${cls} accepted`);
  }
});

test('studio_decomp.wasm: Rotate/Tilt verbs (56..59) with multi-select & Undo, and root-service guards on Lock/Anchor/Rotate', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Multi-select Rotate +90Y (56), -90Y (57), Tilt +90Z (58), -90Z (59) in 1 undo snapshot
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(24, 1, 'Part'), 1);
  const p2 = readState().selectedId;
  assert.equal(ev(10, 0, `${p1},${p2}`), 1);

  assert.equal(ev(9, 56), 1); // +90 Y -> 90
  let st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.ry, 90);
  assert.equal(st.parts.find((p) => p.id === p2)?.ry, 90);

  assert.equal(ev(9, 57), 1); // -90 Y -> 0
  assert.equal(ev(9, 57), 1); // -90 Y -> 270
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.ry, 270);
  assert.equal(st.parts.find((p) => p.id === p2)?.ry, 270);

  assert.equal(ev(9, 58), 1); // +90 Z -> 90
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.rz, 90);
  assert.equal(st.parts.find((p) => p.id === p2)?.rz, 90);

  assert.equal(ev(9, 59), 1); // -90 Z -> 0
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.rz, 0);
  assert.equal(st.parts.find((p) => p.id === p2)?.rz, 0);

  assert.equal(ev(20, 0), 1); // Undo restores rz=90 on both in 1 step
  st = readState();
  assert.equal(st.parts.find((p) => p.id === p1)?.rz, 90);
  assert.equal(st.parts.find((p) => p.id === p2)?.rz, 90);

  // 2. Dynamic root services reject Rotate/Tilt/Lock/Anchor
  assert.equal(ev(24, 0, 'TweenService'), 1);
  assert.equal(ev(9, 56), 0);
  assert.equal(ev(9, 58), 0);
  assert.equal(ev(9, 34), 0);
  assert.equal(ev(9, 35), 0);
});

test('studio_decomp.wasm: ribbon insert/modal verbs (60..68) and cleanupTeamTest/cleanupServers stop simulation', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Verb 60 inserts SpawnLocation (6x1x6) into Workspace and selects it
  assert.equal(ev(9, 60), 1);
  let st = readState();
  const sp = st.parts.find((p) => p.id === st.selectedId);
  assert.ok(sp);
  assert.equal(sp.className, 'SpawnLocation');
  assert.equal(sp.sx, 6);
  assert.equal(sp.sy, 1);
  assert.equal(sp.sz, 6);
  assert.equal(sp.parentId, 1);

  // 2. Verb 61 inserts Model into Workspace and selects it
  assert.equal(ev(9, 61), 1);
  st = readState();
  const mdl = st.parts.find((p) => p.id === st.selectedId);
  assert.ok(mdl);
  assert.equal(mdl.className, 'Model');
  assert.equal(mdl.parentId, 1);

  // Undo restores before Model insert
  assert.equal(ev(20, 0), 1);
  assert.ok(!readState().parts.some((p) => p.id === mdl.id));

  // 3. Verbs 62..68 open expected modals
  for (const [verb, expectedModal] of [
    [62, 'game_settings'],
    [63, 'manage_plugins'],
    [64, 'insert_service'],
    [65, 'rig_builder'],
    [66, 'collision_groups'],
    [67, 'align_tool'],
    [68, 'asset_importer'],
  ]) {
    assert.equal(ev(9, verb), 1, `expected verb ${verb} to succeed`);
    assert.equal(readState().activeModal, expectedModal, `expected verb ${verb} -> modal ${expectedModal}`);
  }

  // 4. Ribbon definitions carry the wired verbs
  st = readState();
  const homeBtns = st.ribbonGroups[0].flatMap((g) => g.buttons);
  assert.equal(homeBtns.find((b) => b.id === 'luaGameSettingsAction')?.verb, 62);
  assert.equal(homeBtns.find((b) => b.id === 'meshImporterAction')?.verb, 68);
  assert.equal(homeBtns.find((b) => b.id === 'cleanupTeamTestAction')?.verb, 25);
  const testBtns = st.ribbonGroups[3].flatMap((g) => g.buttons);
  assert.equal(testBtns.find((b) => b.id === 'cleanupServersAndPlayersAction')?.verb, 25);
});

test('studio_decomp.wasm: Clear Output (9,69), Select Parent (9,70), Material/Terrain modals (9,71/72)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. Verb 69 clears Output log
  assert.equal(ev(11, 0, 'print("hello")'), 1);
  assert.ok(readState().output.length > 0);
  assert.equal(ev(9, 69), 1);
  assert.equal(readState().output.length, 0);

  // 2. Verb 70 selects parent (child -> Folder -> Workspace -> rejected for root service)
  assert.equal(ev(24, 1, 'Folder'), 1);
  const folderId = readState().selectedId;
  assert.equal(ev(24, folderId, 'Part'), 1);
  assert.equal(ev(9, 70), 1);
  assert.equal(readState().selectedId, folderId);
  assert.equal(ev(9, 70), 1);
  assert.equal(readState().selectedId, 1); // Workspace
  assert.equal(ev(9, 70), 0); // Workspace has parent_id=0

  // Built-in child service StarterPlayerScripts (18) -> StarterPlayer (13)
  assert.equal(ev(10, 18), 1);
  assert.equal(ev(9, 70), 1);
  assert.equal(readState().selectedId, 13);

  // 3. Verbs 71/72 and terrain_editor modal
  assert.equal(ev(9, 71), 1);
  assert.equal(readState().activeModal, 'material_manager');
  assert.equal(ev(9, 72), 1);
  assert.equal(readState().activeModal, 'material_generator');
  assert.equal(ev(14, 0, 'terrain_editor'), 1);
  assert.equal(readState().activeModal, 'terrain_editor');

  // Verify ribbon wiring
  const st = readState();
  const homeBtns = st.ribbonGroups[0].flatMap((g) => g.buttons);
  assert.equal(homeBtns.find((b) => b.id === 'materialManagerAction')?.verb, 71);
  assert.equal(homeBtns.find((b) => b.id === 'materialGeneratorAction')?.verb, 72);
  const viewBtns = st.ribbonGroups[4].flatMap((g) => g.buttons);
  assert.equal(viewBtns.find((b) => b.id === 'testClearStatsAction')?.verb, 69);
});

test('studio_decomp.wasm: 0.751 HandleAdornment/SurfaceSelection classes and Terrain Editor (73) / Run Script (74) verbs', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. All 10 adornment classes accepted
  for (const cls of [
    'SurfaceSelection',
    'Handles',
    'ArcHandles',
    'BoxHandleAdornment',
    'SphereHandleAdornment',
    'CylinderHandleAdornment',
    'ConeHandleAdornment',
    'LineHandleAdornment',
    'ImageHandleAdornment',
    'WireframeHandleAdornment',
  ]) {
    assert.equal(ev(24, 1, cls), 1, `expected ${cls} accepted`);
  }

  // 2. Verb 73 opens terrain_editor modal; verb 74 logs RunScript
  assert.equal(ev(9, 73), 1);
  assert.equal(readState().activeModal, 'terrain_editor');
  assert.equal(ev(9, 74), 1);
  const st = readState();
  assert.ok(st.output.some((line) => line.includes('[RunScript]')));

  // Verify ribbon wiring
  const homeBtns = st.ribbonGroups[0].flatMap((g) => g.buttons);
  assert.equal(homeBtns.find((b) => b.id === 'toggleTerrainToolsDockAction')?.verb, 73);
  const modelBtns = st.ribbonGroups[1].flatMap((g) => g.buttons);
  assert.equal(modelBtns.find((b) => b.id === 'executeScriptAction')?.verb, 74);
  const viewBtns = st.ribbonGroups[4].flatMap((g) => g.buttons);
  assert.equal(viewBtns.find((b) => b.id === 'toggleTerrainToolsDockAliasAction')?.verb, 73);
});

test('studio_decomp.wasm: Focus Camera on Selection (9,75) and Reset Camera (9,76)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // Focus on empty / Workspace selection returns 0
  assert.equal(ev(10, 1), 1);
  assert.equal(ev(9, 75), 0);

  // Move two parts far away and Focus (9,75) moves camera toward their centroid
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(19, p1, 'pos=100, 20, -50'), 1);
  assert.equal(ev(24, 1, 'Part'), 1);
  const p2 = readState().selectedId;
  assert.equal(ev(19, p2, 'pos=120, 20, -50'), 1);
  assert.equal(ev(10, 0, `${p1},${p2}`), 1);
  assert.equal(ev(9, 75), 1);
  let cam = readState().camera;
  assert.ok(cam.x > 80 && cam.z < -20, `expected camera near (110,20,-50), got (${cam.x},${cam.y},${cam.z})`);

  // Orbit + Reset Camera (9,76) restores exact defaults
  exp.rbx_studio_wasm_camera_orbit(1.0, 0.3);
  assert.equal(ev(9, 76), 1);
  cam = readState().camera;
  assert.ok(Math.abs(cam.yaw - 0.55) < 0.01);
  assert.ok(Math.abs(cam.pitch - 0.42) < 0.01);
});

test('studio_decomp.wasm: BasePart.PivotOffset, showPivotIndicator (77), Clear Pivot (78), GetBoundingBox (79), and ScaleTo', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // 1. BasePart.PivotOffset default, set, Duplicate, and Clear Pivot (78)
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.deepEqual(readState().parts.find((p) => p.id === p1)?.pivotOffset, [0, 0, 0]);
  assert.equal(ev(19, p1, 'PivotOffset=1, 2, 3'), 1);
  let st = readState();
  assert.deepEqual(st.parts.find((p) => p.id === p1)?.pivotOffset, [1, 2, 3]);
  assert.equal(new Map(st.properties.map((pr) => [pr.name, pr.value])).get('PivotOffset'), '1.00, 2.00, 3.00');

  // Clear Pivot (78) resets to [0, 0, 0] with undo support
  assert.equal(ev(9, 78), 1);
  assert.deepEqual(readState().parts.find((p) => p.id === p1)?.pivotOffset, [0, 0, 0]);
  assert.equal(ev(20, 0), 1);
  assert.deepEqual(readState().parts.find((p) => p.id === p1)?.pivotOffset, [1, 2, 3]);

  // 2. showPivotIndicator setting + verb 77
  assert.equal(ev(9, 77), 1);
  st = readState();
  assert.equal(new Map(st.studioSettings.map((s) => [s.key, s.value])).get('showPivotIndicator'), true);
  const modelBtns = st.ribbonGroups[1].flatMap((g) => g.buttons);
  assert.equal(modelBtns.find((b) => b.id === 'togglePivotSnapAction')?.active, true);

  // 3. Model:GetBoundingBox (79) and ScaleTo via case 19u
  assert.equal(ev(24, 1, 'Model'), 1);
  const mdlId = readState().selectedId;
  assert.equal(ev(19, mdlId, 'pos=0, 0, 0'), 1);
  assert.equal(ev(24, mdlId, 'Part'), 1);
  const c1 = readState().selectedId;
  assert.equal(ev(19, c1, 'pos=4, 0, 0'), 1);
  assert.equal(ev(19, c1, 'size=2, 2, 2'), 1);
  assert.equal(ev(24, mdlId, 'Part'), 1);
  const c2 = readState().selectedId;
  assert.equal(ev(19, c2, 'pos=-4, 0, 0'), 1);
  assert.equal(ev(19, c2, 'size=2, 2, 2'), 1);

  assert.equal(ev(10, mdlId), 1);
  assert.equal(ev(9, 79), 1);
  st = readState();
  assert.ok(st.output.some((l) => l.includes('[BoundingBox]') && l.includes('10.00, 2.00, 2.00')));

  assert.equal(ev(19, mdlId, 'ScaleTo=2'), 1);
  st = readState();
  const c1After = st.parts.find((p) => p.id === c1);
  const c2After = st.parts.find((p) => p.id === c2);
  assert.equal(c1After.x, 8);
  assert.equal(c2After.x, -8);
  assert.equal(c1After.sx, 4);
  assert.equal(c2After.sx, 4);
  assert.equal(ev(19, mdlId, 'ScaleTo=-1'), 0);
});

test('studio_decomp.wasm: constraintDrawOnTop (80), audioMuted (81), showViewSelector (82), and Edit Pivot (83)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  let st = readState();
  const settingsMap = () => new Map(st.studioSettings.map((s) => [s.key, s.value]));
  assert.equal(settingsMap().get('constraintDrawOnTop'), false);
  assert.equal(settingsMap().get('audioMuted'), false);
  assert.equal(settingsMap().get('showViewSelector'), true);

  // Verb 80: constraintDrawOnTopAction
  assert.equal(ev(9, 80), 1);
  st = readState();
  assert.equal(settingsMap().get('constraintDrawOnTop'), true);
  const modelBtns = st.ribbonGroups[1].flatMap((g) => g.buttons);
  assert.equal(modelBtns.find((b) => b.id === 'constraintDrawOnTopAction')?.active, true);

  // Verb 81: audioToggleAction
  assert.equal(ev(9, 81), 1);
  st = readState();
  assert.equal(settingsMap().get('audioMuted'), true);
  const testBtns = st.ribbonGroups[3].flatMap((g) => g.buttons);
  assert.equal(testBtns.find((b) => b.id === 'audioToggleAction')?.active, true);

  // Verb 82: viewSelectorAction
  assert.equal(ev(9, 82), 1);
  st = readState();
  assert.equal(settingsMap().get('showViewSelector'), false);
  const viewBtns = st.ribbonGroups[4].flatMap((g) => g.buttons);
  assert.equal(viewBtns.find((b) => b.id === 'viewSelectorAction')?.active, false);

  // Verb 83: editPivotAction toggles showPivotIndicator and activates Transform tool (4)
  assert.equal(ev(25, 1), 1); // Move tool
  assert.equal(ev(9, 83), 1);
  st = readState();
  assert.equal(settingsMap().get('showPivotIndicator'), true);
  assert.equal(st.gizmoTool, 4);
  assert.equal(ev(9, 83), 1);
  st = readState();
  assert.equal(settingsMap().get('showPivotIndicator'), false);
});

test('studio_decomp.wasm: all 6 BasePart surfaces and ScaleTo proportional PivotOffset scaling', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate
  assert.equal(ev(24, 1, 'Part'), 1);
  const p = readState().selectedId;

  // All 6 BasePart surfaces via case 19u
  assert.equal(ev(19, p, 'FrontSurface=Studs'), 1);
  assert.equal(ev(19, p, 'backSurface=Inlet'), 1);
  assert.equal(ev(19, p, 'LeftSurface=Weld'), 1);
  assert.equal(ev(19, p, 'rightSurface=Universal'), 1);
  assert.equal(ev(19, p, 'FrontSurface=InvalidSurface'), 0);

  // PivotOffset scales proportionally with ScaleTo
  assert.equal(ev(19, p, 'PivotOffset=1, 2, -1'), 1);
  assert.equal(ev(19, p, 'ScaleTo=2'), 1);

  const st = readState();
  const part = st.parts.find((x) => x.id === p);
  assert.equal(part.frontSurface, 'Studs');
  assert.equal(part.backSurface, 'Inlet');
  assert.equal(part.leftSurface, 'Weld');
  assert.equal(part.rightSurface, 'Universal');
  assert.deepEqual(part.pivotOffset, [2, 4, -2]);

  const props = new Map(st.properties.map((pr) => [pr.name, pr.value]));
  assert.equal(props.get('FrontSurface'), 'Studs');
  assert.equal(props.get('BackSurface'), 'Inlet');
  assert.equal(props.get('LeftSurface'), 'Weld');
  assert.equal(props.get('RightSurface'), 'Universal');
});

test('studio_decomp.wasm: Solid Modeling verbs Union (84), Intersect (85), Negate (86), and Separate (87)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1); // Baseplate

  // Two overlapping parts
  assert.equal(ev(24, 1, 'Part'), 1);
  const a = readState().selectedId;
  assert.equal(ev(19, a, 'pos=0, 0, 0'), 1);
  assert.equal(ev(19, a, 'size=4, 4, 4'), 1);

  assert.equal(ev(24, 1, 'Part'), 1);
  const b = readState().selectedId;
  assert.equal(ev(19, b, 'pos=2, 0, 0'), 1);
  assert.equal(ev(19, b, 'size=4, 4, 4'), 1);

  // Multi-select a + b -> Union (84)
  assert.equal(ev(10, 0, `${a},${b}`), 1);
  assert.equal(ev(9, 84), 1);
  let st = readState();
  const unionPart = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(unionPart?.className, 'UnionOperation');
  assert.equal(unionPart.sx, 6);
  assert.equal(unionPart.x, 1);

  // Undo Union restores both parts
  assert.equal(ev(20, 0), 1);
  st = readState();
  assert.ok(st.parts.some((p) => p.id === a));
  assert.ok(st.parts.some((p) => p.id === b));

  // Multi-select a + b -> Intersect (85) -> overlap [0,2]x[-2,2]x[-2,2]
  assert.equal(ev(10, 0, `${a},${b}`), 1);
  assert.equal(ev(9, 85), 1);
  st = readState();
  const interPart = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(interPart?.className, 'IntersectOperation');
  assert.equal(interPart.sx, 2);
  assert.equal(interPart.x, 1);

  // Negate (86) -> NegateOperation with transparency 0.5
  assert.equal(ev(9, 86), 1);
  st = readState();
  const negPart = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(negPart?.className, 'NegateOperation');
  assert.equal(negPart.transparency, 0.5);

  // Separate (87) -> Part with transparency 0
  assert.equal(ev(9, 87), 1);
  st = readState();
  const sepPart = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(sepPart?.className, 'Part');
  assert.equal(sepPart.transparency, 0);

  // Disjoint Intersect rejected
  assert.equal(ev(24, 1, 'Part'), 1);
  const c = readState().selectedId;
  assert.equal(ev(19, c, 'pos=100, 0, 0'), 1);
  assert.equal(ev(10, 0, `${sepPart.id},${c}`), 1);
  assert.equal(ev(9, 85), 0);
});

test('studio_decomp.wasm: rotate/move increment cyclers (88/89), createConstraintAction (90), and actionParticleEffects (91)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1);

  const getSetting = (st, k) => new Map(st.studioSettings.map((s) => [s.key, s.value])).get(k);

  // Rotate increment cycler (88): 45 -> 90 -> 15 -> 30 -> 45
  assert.equal(getSetting(readState(), 'rotateIncrement'), 45);
  assert.equal(ev(9, 88), 1);
  assert.equal(getSetting(readState(), 'rotateIncrement'), 90);
  assert.equal(ev(9, 88), 1);
  assert.equal(getSetting(readState(), 'rotateIncrement'), 15);

  // Move increment cycler (89): 1 -> 2 -> 4 -> 0.25 -> 0.5 -> 1
  assert.equal(getSetting(readState(), 'moveIncrement'), 1);
  assert.equal(ev(9, 89), 1);
  assert.equal(getSetting(readState(), 'moveIncrement'), 2);
  assert.equal(ev(9, 89), 1);
  assert.equal(getSetting(readState(), 'moveIncrement'), 4);
  assert.equal(ev(9, 89), 1);
  assert.equal(getSetting(readState(), 'moveIncrement'), 0.25);

  // createConstraintAction (90) links Part0 & Part1 when 2 parts selected
  assert.equal(ev(24, 1, 'Part'), 1);
  const p0 = readState().selectedId;
  assert.equal(ev(16, p0, 'AnchorA'), 1);
  assert.equal(ev(24, 1, 'Part'), 1);
  const p1 = readState().selectedId;
  assert.equal(ev(16, p1, 'AnchorB'), 1);
  assert.equal(ev(10, 0, `${p0},${p1}`), 1);
  assert.equal(ev(9, 90), 1);
  let st = readState();
  const weld = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(weld?.className, 'WeldConstraint');
  assert.equal(weld?.parentId, p0);
  const wProps = new Map(st.properties.map((pr) => [pr.name, pr.value]));
  assert.equal(wProps.get('Part0'), 'AnchorA');
  assert.equal(wProps.get('Part1'), 'AnchorB');

  // actionParticleEffects (91) inserts ParticleEmitter under selected part
  assert.equal(ev(10, p1), 1);
  assert.equal(ev(9, 91), 1);
  st = readState();
  const pe = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(pe?.className, 'ParticleEmitter');
  assert.equal(pe?.parentId, p1);
});

test('studio_decomp.wasm: constraintGizmoScale (92), createAccessoryAction (93), and toggleUIMenuAction (94)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1);

  const getSetting = (st, k) => new Map(st.studioSettings.map((s) => [s.key, s.value])).get(k);

  // constraintGizmoScale (92): 1 -> 2 -> 0.5 -> 1
  assert.equal(getSetting(readState(), 'constraintGizmoScale'), 1);
  assert.equal(ev(9, 92), 1);
  assert.equal(getSetting(readState(), 'constraintGizmoScale'), 2);
  assert.equal(ev(9, 92), 1);
  assert.equal(getSetting(readState(), 'constraintGizmoScale'), 0.5);
  assert.equal(ev(9, 92), 1);
  assert.equal(getSetting(readState(), 'constraintGizmoScale'), 1);

  // createAccessoryAction (93)
  assert.equal(ev(9, 93), 1);
  let st = readState();
  const acc = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(acc?.className, 'Accessory');

  // toggleUIMenuAction (94): inserts ScreenGui under StarterGui (11), then Frame under ScreenGui
  assert.equal(ev(9, 94), 1);
  st = readState();
  const sg = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(sg?.className, 'ScreenGui');
  assert.equal(sg?.parentId, 11);

  assert.equal(ev(9, 94), 1);
  st = readState();
  const fr = st.parts.find((p) => p.id === st.selectedId);
  assert.equal(fr?.className, 'Frame');
  assert.equal(fr?.parentId, sg.id);
});

test('studio_decomp.wasm: BasePart.Mass computed from Shape, Material density, and Massless', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1);
  assert.equal(ev(24, 1, 'Part'), 1);
  const p = readState().selectedId;
  assert.equal(ev(19, p, 'size=2, 2, 2'), 1);

  // Default Plastic Block 2x2x2 => 8 * 0.70 = 5.60
  let st = readState();
  assert.ok(Math.abs(st.parts.find((x) => x.id === p).mass - 5.6) < 0.01);
  assert.equal(new Map(st.properties.map((pr) => [pr.name, pr.value])).get('Mass'), '5.60');

  // Metal 2x2x2 Block => 8 * 7.85 = 62.80
  assert.equal(ev(18, p, 'Metal'), 1);
  st = readState();
  assert.ok(Math.abs(st.parts.find((x) => x.id === p).mass - 62.8) < 0.01);

  // Ball shape multiplies volume by pi/6
  assert.equal(ev(19, p, 'Shape=Ball'), 1);
  st = readState();
  assert.ok(Math.abs(st.parts.find((x) => x.id === p).mass - 62.8 * (Math.PI / 6)) < 0.05);

  // CornerWedge shape multiplies volume by 1/3
  assert.equal(ev(19, p, 'Shape=CornerWedge'), 1);
  st = readState();
  assert.ok(Math.abs(st.parts.find((x) => x.id === p).mass - 62.8 / 3) < 0.05);

  // Massless => 0.00
  assert.equal(ev(19, p, 'Massless=true'), 1);
  st = readState();
  assert.equal(st.parts.find((x) => x.id === p).mass, 0);
  assert.equal(new Map(st.properties.map((pr) => [pr.name, pr.value])).get('Mass'), '0.00');

  // Pass 31 insert classes
  for (const cls of ['PathfindingModifier', 'PathfindingLink', 'HopperBin', 'Backpack', 'StarterGear']) {
    assert.equal(ev(24, 1, cls), 1, `expected ${cls} to be insertable`);
  }
});

test('studio_decomp.wasm: deviceEmulator (95), playerEmulator (96), and showGlobalWind (97)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  const getSetting = (st, k) => new Map(st.studioSettings.map((s) => [s.key, s.value])).get(k);

  let st = readState();
  assert.equal(getSetting(st, 'deviceEmulator'), false);
  assert.equal(getSetting(st, 'playerEmulator'), false);
  assert.equal(getSetting(st, 'showGlobalWind'), false);

  assert.equal(ev(9, 95), 1);
  assert.equal(ev(9, 96), 1);
  assert.equal(ev(9, 97), 1);
  st = readState();
  assert.equal(getSetting(st, 'deviceEmulator'), true);
  assert.equal(getSetting(st, 'playerEmulator'), true);
  assert.equal(getSetting(st, 'showGlobalWind'), true);
  const testBtns = st.ribbonGroups[3].flatMap((g) => g.buttons);
  const viewBtns = st.ribbonGroups[4].flatMap((g) => g.buttons);
  assert.equal(testBtns.find((b) => b.id === 'deviceEmulatorToggleAction')?.active, true);
  assert.equal(testBtns.find((b) => b.id === 'playerEmulatorToggleAction')?.active, true);
  assert.equal(viewBtns.find((b) => b.id === 'toggleGlobalWindControlDockAction')?.active, true);
});

test('studio_decomp.wasm: Toolbox (98), Asset Manager (99), Server/Players (100/101), FullScreen (102), ScreenShot (103)', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(9, 98), 1);
  assert.equal(readState().activeModal, 'toolbox_category_menu');
  assert.equal(ev(9, 99), 1);
  assert.equal(readState().activeModal, 'asset_importer');

  assert.equal(ev(9, 100), 1);
  assert.equal(readState().stats.runState, 1);
  assert.equal(ev(9, 25), 1); // Stop
  assert.equal(readState().stats.runState, 0);

  assert.equal(ev(9, 101), 1);
  assert.equal(readState().stats.runState, 1);
  assert.equal(ev(9, 25), 1);

  assert.equal(ev(9, 102), 1);
  assert.equal(ev(9, 103), 1);
  const out = readState().output;
  assert.ok(out.some((l) => l.includes('Full screen toggled')));
  assert.ok(out.some((l) => l.includes('Screenshot requested')));
});

test('studio_decomp.wasm: CollectionService Tags (Tags, AddTag, RemoveTag) with dedup, Duplicate, and Undo', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1);
  assert.equal(ev(24, 1, 'Part'), 1);
  const p = readState().selectedId;
  assert.deepEqual(readState().parts.find((x) => x.id === p)?.tags, []);

  assert.equal(ev(19, p, 'AddTag=KillBrick'), 1);
  assert.equal(ev(19, p, 'addTag=Hazard'), 1);
  assert.equal(ev(19, p, 'AddTag=KillBrick'), 1); // dedup
  let st = readState();
  assert.deepEqual(st.parts.find((x) => x.id === p)?.tags, ['KillBrick', 'Hazard']);
  assert.equal(new Map(st.properties.map((pr) => [pr.name, pr.value])).get('Tags'), 'KillBrick,Hazard');

  assert.equal(ev(19, p, 'RemoveTag=KillBrick'), 1);
  assert.deepEqual(readState().parts.find((x) => x.id === p)?.tags, ['Hazard']);

  // Undo restores KillBrick
  assert.equal(ev(20, 0), 1);
  assert.deepEqual(readState().parts.find((x) => x.id === p)?.tags, ['KillBrick', 'Hazard']);

  // Duplicate preserves tags
  assert.equal(ev(10, p), 1);
  assert.equal(ev(9, 27), 1);
  st = readState();
  const dup = st.parts.find((x) => x.id === st.selectedId);
  assert.notEqual(dup.id, p);
  assert.deepEqual(dup.tags, ['KillBrick', 'Hazard']);

  // Replace via Tags=
  assert.equal(ev(19, dup.id, 'Tags=Checkpoint,Safe'), 1);
  assert.deepEqual(readState().parts.find((x) => x.id === dup.id)?.tags, ['Checkpoint', 'Safe']);

  // ClearTags=
  assert.equal(ev(19, dup.id, 'ClearTags=1'), 1);
  assert.deepEqual(readState().parts.find((x) => x.id === dup.id)?.tags, []);
});

test('studio_decomp.wasm: BrickColor setter and Capsule Mass volume formula', async () => {
  const here = path.dirname(fileURLToPath(import.meta.url));
  const wasmPath = path.resolve(here, '../../../src/studio_decomp/studio_decomp.wasm');
  const wasmBytes = fs.readFileSync(wasmPath);
  const { instance } = await WebAssembly.instantiate(wasmBytes, {});
  const exp = instance.exports;
  const mem = exp.memory;
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  const writeStr = (str) => {
    const encoded = enc.encode(str);
    const ptr = exp.rbx_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(mem.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  };

  const readState = () => {
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const buf = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < buf.length && buf[end] !== 0) end++;
    return JSON.parse(dec.decode(buf.subarray(ptr, end)));
  };

  const ev = (kind, id = 0, arg = '') => {
    exp.rbx_wasm_reset_arena();
    return exp.rbx_studio_wasm_ui_event(kind, id, arg ? writeStr(arg) : 0);
  };

  exp.rbx_studio_wasm_init();
  assert.equal(ev(5, 0), 1);
  assert.equal(ev(24, 1, 'Part'), 1);
  const p = readState().selectedId;

  assert.equal(ev(19, p, 'BrickColor=Bright blue'), 1);
  let part = readState().parts.find((x) => x.id === p);
  assert.equal(part.r, 13);
  assert.equal(part.g, 105);
  assert.equal(part.b, 172);
  assert.equal(ev(19, p, 'BrickColor=NotARealColor'), 0);

  // Capsule 2x4x2 with Plastic density 0.70 => (pi/4*4*2 + pi/6*8) * 0.70 = (10*pi/3) * 0.70
  assert.equal(ev(19, p, 'size=2, 4, 2'), 1);
  assert.equal(ev(19, p, 'Shape=Capsule'), 1);
  part = readState().parts.find((x) => x.id === p);
  const expectedMass = ((Math.PI / 4) * 4 * 2 + (Math.PI / 6) * 8) * 0.7;
  assert.ok(Math.abs(part.mass - expectedMass) < 0.05);

  // Pass 37 IK / Character Controller / UIStyleSheet insert classes
  for (const cls of [
    'IKControl',
    'ControllerManager',
    'GroundController',
    'AirController',
    'SwimController',
    'ClimbController',
    'BuoyancySensor',
    'ControllerPartSensor',
    'UIStyleSheet',
  ]) {
    assert.equal(ev(24, 1, cls), 1, `expected ${cls} to be insertable`);
  }
});
