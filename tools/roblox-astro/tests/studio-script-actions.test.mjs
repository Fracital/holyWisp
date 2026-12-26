import test from 'node:test';
import assert from 'node:assert/strict';
import {
  toggleLuauCommentSelection,
  formatLuauDocument,
  computeGoToLineOffset,
} from '../src/lib/studio-script-actions.ts';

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
