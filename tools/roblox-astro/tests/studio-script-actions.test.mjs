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
