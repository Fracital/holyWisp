import {
  ROBLOX_SERVICES,
  analyzeLuau,
  getHoverDoc,
  getLspCompletions,
  getSignatureHelp,
  toLuauDiagnosticSpans,
} from './studio-lsp.ts';
import type { LuauDiagnostic, LuauDiagnosticSpan } from './studio-lsp.ts';

export {
  ROBLOX_SERVICES,
  analyzeLuau,
  getHoverDoc,
  getLspCompletions,
  getSignatureHelp,
  toLuauDiagnosticSpans,
};
export type { LuauDiagnostic, LuauDiagnosticSpan };

export interface LuauToken {
  text: string;
  cls: string;
}

const IDENT_CLS: Record<string, string> = Object.assign(Object.create(null), {
  // Keywords
  and: 'tok-kw',
  break: 'tok-kw',
  do: 'tok-kw',
  else: 'tok-kw',
  elseif: 'tok-kw',
  end: 'tok-kw',
  false: 'tok-kw',
  for: 'tok-kw',
  function: 'tok-kw',
  if: 'tok-kw',
  in: 'tok-kw',
  local: 'tok-kw',
  nil: 'tok-kw',
  not: 'tok-kw',
  or: 'tok-kw',
  repeat: 'tok-kw',
  return: 'tok-kw',
  self: 'tok-kw',
  then: 'tok-kw',
  true: 'tok-kw',
  until: 'tok-kw',
  while: 'tok-kw',

  // Luau builtins
  assert: 'tok-builtin',
  collectgarbage: 'tok-builtin',
  delay: 'tok-builtin',
  elapsedTime: 'tok-builtin',
  error: 'tok-builtin',
  gcinfo: 'tok-builtin',
  getfenv: 'tok-builtin',
  getmetatable: 'tok-builtin',
  ipairs: 'tok-builtin',
  LoadLibrary: 'tok-builtin',
  loadstring: 'tok-builtin',
  newproxy: 'tok-builtin',
  next: 'tok-builtin',
  pairs: 'tok-builtin',
  pcall: 'tok-builtin',
  print: 'tok-builtin',
  printidentity: 'tok-builtin',
  rawequal: 'tok-builtin',
  rawget: 'tok-builtin',
  rawlen: 'tok-builtin',
  rawset: 'tok-builtin',
  require: 'tok-builtin',
  select: 'tok-builtin',
  setfenv: 'tok-builtin',
  setmetatable: 'tok-builtin',
  settings: 'tok-builtin',
  spawn: 'tok-builtin',
  stats: 'tok-builtin',
  Stats: 'tok-builtin',
  tick: 'tok-builtin',
  time: 'tok-builtin',
  tonumber: 'tok-builtin',
  tostring: 'tok-builtin',
  type: 'tok-builtin',
  typeof: 'tok-builtin',
  unpack: 'tok-builtin',
  UserSettings: 'tok-builtin',
  version: 'tok-builtin',
  wait: 'tok-builtin',
  warn: 'tok-builtin',
  xpcall: 'tok-builtin',
  ypcall: 'tok-builtin',

  // Roblox globals, datatypes & standard libraries (Studio 0.751)
  _G: 'tok-global',
  _VERSION: 'tok-global',
  Axes: 'tok-global',
  BrickColor: 'tok-global',
  CatalogSearchParams: 'tok-global',
  CFrame: 'tok-global',
  Color3: 'tok-global',
  ColorSequence: 'tok-global',
  ColorSequenceKeypoint: 'tok-global',
  Content: 'tok-global',
  DateTime: 'tok-global',
  DockWidgetPluginGuiInfo: 'tok-global',
  Enum: 'tok-global',
  Faces: 'tok-global',
  FloatCurveKey: 'tok-global',
  Font: 'tok-global',
  Instance: 'tok-global',
  NumberRange: 'tok-global',
  NumberSequence: 'tok-global',
  NumberSequenceKeypoint: 'tok-global',
  OverlapParams: 'tok-global',
  Path2DControlPoint: 'tok-global',
  PathWaypoint: 'tok-global',
  PhysicalProperties: 'tok-global',
  Random: 'tok-global',
  Ray: 'tok-global',
  RaycastParams: 'tok-global',
  RaycastResult: 'tok-global',
  RBXScriptConnection: 'tok-global',
  RBXScriptSignal: 'tok-global',
  Rect: 'tok-global',
  Region3: 'tok-global',
  Region3int16: 'tok-global',
  RotationCurveKey: 'tok-global',
  Secret: 'tok-global',
  SecurityCapabilities: 'tok-global',
  SharedTable: 'tok-global',
  TweenInfo: 'tok-global',
  UDim: 'tok-global',
  UDim2: 'tok-global',
  Vector2: 'tok-global',
  Vector2int16: 'tok-global',
  Vector3: 'tok-global',
  Vector3int16: 'tok-global',
  Workspace: 'tok-global',
  bit32: 'tok-global',
  buffer: 'tok-global',
  coroutine: 'tok-global',
  debug: 'tok-global',
  game: 'tok-global',
  math: 'tok-global',
  os: 'tok-global',
  plugin: 'tok-global',
  script: 'tok-global',
  shared: 'tok-global',
  string: 'tok-global',
  table: 'tok-global',
  task: 'tok-global',
  types: 'tok-global',
  utf8: 'tok-global',
  vector: 'tok-global',
  workspace: 'tok-global',
});

const LIBRARY_NAMES: Record<string, true> = Object.assign(Object.create(null), {
  bit32: true,
  buffer: true,
  coroutine: true,
  debug: true,
  math: true,
  os: true,
  string: true,
  table: true,
  task: true,
  types: true,
  utf8: true,
  vector: true,
});

const GAME_METHODS: Record<string, true> = Object.assign(Object.create(null), {
  BindToClose: true,
  FindService: true,
  GetService: true,
  IsLoaded: true,
});

// ASCII character class bitmasks for single-lookup dispatch
const CC_WS = 1;
const CC_DIGIT = 2;
const CC_HEX = 4;
const CC_IDENT_START = 8;
const CC_IDENT_PART = 16;
const CC_OP = 32;

const CHAR_CLASS = new Uint8Array(128);
CHAR_CLASS[9] = CC_WS; // \t
CHAR_CLASS[10] = CC_WS; // \n
CHAR_CLASS[11] = CC_WS; // \v
CHAR_CLASS[12] = CC_WS; // \f
CHAR_CLASS[13] = CC_WS; // \r
CHAR_CLASS[32] = CC_WS; // space
for (let c = 48; c <= 57; c++) CHAR_CLASS[c] = CC_DIGIT | CC_HEX | CC_IDENT_PART;
for (let c = 65; c <= 70; c++) CHAR_CLASS[c] = CC_HEX | CC_IDENT_START | CC_IDENT_PART;
for (let c = 71; c <= 90; c++) CHAR_CLASS[c] = CC_IDENT_START | CC_IDENT_PART;
for (let c = 97; c <= 102; c++) CHAR_CLASS[c] = CC_HEX | CC_IDENT_START | CC_IDENT_PART;
for (let c = 103; c <= 122; c++) CHAR_CLASS[c] = CC_IDENT_START | CC_IDENT_PART;
CHAR_CLASS[95] = CC_IDENT_START | CC_IDENT_PART; // _
for (const op of '+-*/%^#=<>(){}[];:,.?|&~') {
  CHAR_CLASS[op.charCodeAt(0)] = CC_OP;
}

/**
 * Checks if `code` at `pos` starts a Luau long bracket `[=*[`.
 * Returns the number of `=` characters (>= 0), or -1 if not a long bracket opener.
 */
function matchLongBracketOpen(code: string, pos: number): number {
  const len = code.length;
  if (pos >= len || code.charCodeAt(pos) !== 91) return -1; // '['
  let i = pos + 1;
  while (i < len && code.charCodeAt(i) === 61) {
    i++; // '='
  }
  if (i < len && code.charCodeAt(i) === 91) {
    return i - (pos + 1);
  }
  return -1;
}

/**
 * Scans forward from `pos` (just after `[=*[`) to find the matching `]=*]`
 * with `eqCount` equals signs. Returns the index immediately after the closing `]`,
 * or `code.length` if unclosed at EOF.
 */
function scanLongBracketClose(code: string, pos: number, eqCount: number): number {
  const len = code.length;
  let i = pos;
  while (i < len) {
    const closeIdx = code.indexOf(']', i);
    if (closeIdx === -1) return len;
    let j = closeIdx + 1;
    let eq = 0;
    while (j < len && eq < eqCount && code.charCodeAt(j) === 61) {
      j++;
      eq++;
    }
    if (eq === eqCount && j < len && code.charCodeAt(j) === 93) {
      return j + 1;
    }
    i = closeIdx + 1;
  }
  return len;
}

/**
 * Scans a Luau backtick interpolated string segment.
 * When `isOpening` is true, `start` points to the opening `` ` `` which is
 * consumed as part of the string literal rather than closing it.
 * Emits a `tok-str` token for the string text. If an unescaped `{` is hit,
 * emits `{` as `tok-op` and returns `{ nextPos, enteredInterp: true }`.
 */
function scanInterpStringSegment(
  code: string,
  start: number,
  isOpening: boolean,
  tokens: LuauToken[],
): { nextPos: number; enteredInterp: boolean } {
  const len = code.length;
  let i = isOpening ? start + 1 : start;
  while (i < len) {
    const c = code.charCodeAt(i);
    if (c === 92) {
      if (i + 1 < len) {
        const esc = code.charCodeAt(i + 1);
        if (esc === 13 && i + 2 < len && code.charCodeAt(i + 2) === 10) {
          i += 3;
        } else if (esc === 117 && i + 2 < len && code.charCodeAt(i + 2) === 123) {
          // Luau \u{XXXX} Unicode escape: consume hex digits and optional closing `}`
          // so `{` is never mistaken for a backtick interpolation opener, while
          // malformed `\u{1F {x}` stops before `{x}` instead of swallowing it.
          i += 3;
          while (i < len) {
            const uc = code.charCodeAt(i);
            if (uc === 125) {
              i++;
              break;
            }
            if (uc < 128 && (CHAR_CLASS[uc] & CC_HEX)) {
              i++;
            } else {
              break;
            }
          }
        } else if (esc === 122) {
          // Luau \z skips following whitespace including newlines
          i += 2;
          while (i < len) {
            const wc = code.charCodeAt(i);
            if (wc < 128 && (CHAR_CLASS[wc] & CC_WS)) i++;
            else break;
          }
        } else {
          i += 2;
        }
      } else {
        i++;
      }
    } else if (c === 123) {
      if (i > start) {
        tokens.push({ text: code.slice(start, i), cls: 'tok-str' });
      }
      tokens.push({ text: '{', cls: 'tok-op' });
      return { nextPos: i + 1, enteredInterp: true };
    } else if (c === 96) {
      i++;
      tokens.push({ text: code.slice(start, i), cls: 'tok-str' });
      return { nextPos: i, enteredInterp: false };
    } else if (c === 10 || c === 13) {
      break;
    } else {
      i++;
    }
  }
  if (i > start) {
    tokens.push({ text: code.slice(start, i), cls: 'tok-str' });
  }
  return { nextPos: i, enteredInterp: false };
}

/**
 * Skips ASCII horizontal whitespace (space, tab) from `pos` and returns the
 * index of the first non-horizontal-whitespace character.
 */
function skipHorizWs(code: string, pos: number): number {
  const len = code.length;
  let j = pos;
  while (j < len) {
    const c = code.charCodeAt(j);
    if (c === 32 || c === 9) j++;
    else break;
  }
  return j;
}

/**
 * Peeks the next identifier after horizontal whitespace at `pos`, returning
 * `{ word, end }` or `null` if no identifier starts there.
 */
function peekNextIdent(code: string, pos: number): { word: string; end: number } | null {
  const len = code.length;
  const start = skipHorizWs(code, pos);
  if (start >= len) return null;
  const c0 = code.charCodeAt(start);
  if (c0 >= 128 || !(CHAR_CLASS[c0] & CC_IDENT_START)) return null;
  let end = start + 1;
  while (end < len) {
    const c = code.charCodeAt(end);
    if (c >= 128 || !(CHAR_CLASS[c] & CC_IDENT_PART)) break;
    end++;
  }
  return { word: code.slice(start, end), end };
}

/**
 * Returns true if `pos` (right after `type <Ident>`) is followed on the same
 * line by `=` or `<...>=` (inline `type Name = ...` / `type Name<T> = ...`).
 */
function isInlineTypeAliasAssign(code: string, pos: number): boolean {
  const len = code.length;
  const limit = Math.min(len, pos + 256);
  let j = skipHorizWs(code, pos);
  if (j >= limit) return false;
  if (code.charCodeAt(j) === 60) {
    // Skip generic parameter list `<...>` on the same line (bounded for O(N) worst-case)
    let depth = 1;
    j++;
    while (j < limit && depth > 0) {
      const c = code.charCodeAt(j);
      if (c === 10 || c === 13) return false;
      if (c === 60) depth++;
      else if (c === 62) depth--;
      j++;
    }
    if (depth !== 0) return false;
    j = skipHorizWs(code, j);
  }
  return (
    j < len &&
    code.charCodeAt(j) === 61 &&
    !(j + 1 < len && code.charCodeAt(j + 1) === 61)
  );
}

/**
 * Returns true if `pos` starts a table indexer `[...]:` on the same line
 * (used to disambiguate Luau `read [K]: V` / `write [K]: V` modifiers from
 * `read[i]` table indexing expressions).
 */
function isIndexerTypeModifierFollow(code: string, pos: number): boolean {
  const len = code.length;
  const start = skipHorizWs(code, pos);
  if (start >= len || code.charCodeAt(start) !== 91) return false; // '['
  const limit = Math.min(len, start + 256);
  let depth = 1;
  let j = start + 1;
  while (j < limit && depth > 0) {
    const c = code.charCodeAt(j);
    if (c === 10 || c === 13) return false;
    if (c === 91) depth++;
    else if (c === 93) depth--;
    j++;
  }
  if (depth !== 0) return false;
  const after = skipHorizWs(code, j);
  return (
    after < len &&
    code.charCodeAt(after) === 58 &&
    !(after + 1 < len && code.charCodeAt(after + 1) === 58)
  );
}

/**
 * Returns true if the next non-whitespace token at `pos` can begin a Luau
 * method call argument list: `(`, `{`, `"`, `'`, `` ` ``, or `[=*[`.
 */
function isMethodCallFollow(code: string, pos: number): boolean {
  const len = code.length;
  let j = pos;
  while (j < len) {
    const c = code.charCodeAt(j);
    if (c < 128 && (CHAR_CLASS[c] & CC_WS)) j++;
    else break;
  }
  if (j >= len) return false;
  const c = code.charCodeAt(j);
  if (c === 40 || c === 123 || c === 34 || c === 39 || c === 96) return true;
  if (c === 91) return matchLongBracketOpen(code, j) >= 0;
  return false;
}

/**
 * Tokenizes Luau source code in a single linear pass.
 * The concatenation of all returned token `text` fields equals `code` exactly.
 */
export function luauTokens(code: string): LuauToken[] {
  const tokens: LuauToken[] = [];
  const interpStack: number[] = [];
  const len = code.length;
  let i = 0;
  let prevGlobal = '';
  let prevWasReceiver = false;
  let prevSep = '';
  let prevKw = '';
  let atStmtStart = true;
  let inTypeDeclHeader = false;
  // Generalized attribute syntax `@[attr1, attr2 { ... }]`:
  // attrBracketDepth > 0 while inside `@[...]`, attrInnerDepth tracks nested
  // `(...)` / `{...}` / `[...]` inside `@[...]`.
  let attrBracketDepth = 0;
  let attrInnerDepth = 0;
  let attrExpectName = false;

  while (i < len) {
    const ch = code.charCodeAt(i);
    const cc = ch < 128 ? CHAR_CLASS[ch] : 0;

    // 0a. Optional UTF-8 BOM at index 0 (preserve exact text without breaking statement start)
    if (i === 0 && ch === 0xfeff) {
      tokens.push({ text: '\uFEFF', cls: '' });
      i = 1;
      continue;
    }

    // 0b. Optional Unix shebang on line 1 (`#!/usr/bin/env luau`), including after UTF-8 BOM
    if (
      (i === 0 || (i === 1 && code.charCodeAt(0) === 0xfeff)) &&
      ch === 35 &&
      i + 1 < len &&
      code.charCodeAt(i + 1) === 33
    ) {
      const start = i;
      let end = i + 2;
      while (end < len) {
        const c = code.charCodeAt(end);
        if (c === 10 || c === 13) break;
        end++;
      }
      tokens.push({ text: code.slice(start, end), cls: 'tok-com' });
      i = end;
      continue;
    }

    // 1. Whitespace (rendered as plain text nodes, preserves exact formatting)
    if (cc & CC_WS) {
      const start = i;
      let sawNewline = ch === 10 || ch === 13;
      i++;
      while (i < len) {
        const c = code.charCodeAt(i);
        if (c >= 128 || !(CHAR_CLASS[c] & CC_WS)) break;
        if (c === 10 || c === 13) sawNewline = true;
        i++;
      }
      if (sawNewline) {
        atStmtStart = true;
        inTypeDeclHeader = false;
      }
      tokens.push({ text: code.slice(start, i), cls: '' });
      continue;
    }

    // 2. Luau attributes: `@native`, `@checked`, `@deprecated`, `@<ident>`, `@[...]`
    if (ch === 64) {
      const next = i + 1 < len ? code.charCodeAt(i + 1) : 0;
      if (next > 0 && next < 128 && (CHAR_CLASS[next] & CC_IDENT_START)) {
        const start = i;
        i += 2;
        while (i < len) {
          const c = code.charCodeAt(i);
          if (c >= 128 || !(CHAR_CLASS[c] & CC_IDENT_PART)) break;
          i++;
        }
        tokens.push({ text: code.slice(start, i), cls: 'tok-kw' });
        prevGlobal = '';
        prevWasReceiver = false;
        prevSep = '';
        prevKw = '';
        atStmtStart = true;
        continue;
      }
      if (next === 91) {
        tokens.push({ text: '@', cls: 'tok-kw' });
        tokens.push({ text: '[', cls: 'tok-op' });
        i += 2;
        attrBracketDepth = 1;
        attrInnerDepth = 0;
        attrExpectName = true;
        prevGlobal = '';
        prevWasReceiver = false;
        prevSep = '';
        prevKw = '';
        continue;
      }
      tokens.push({ text: '@', cls: 'tok-op' });
      i++;
      prevGlobal = '';
      prevWasReceiver = false;
      prevSep = '';
      prevKw = '';
      atStmtStart = false;
      continue;
    }

    // 3. Identifiers, keywords, builtins, globals (most frequent token class)
    if (cc & CC_IDENT_START) {
      const start = i;
      i++;
      while (i < len) {
        const c = code.charCodeAt(i);
        if (c >= 128 || !(CHAR_CLASS[c] & CC_IDENT_PART)) break;
        i++;
      }
      const word = code.slice(start, i);
      let cls: string;

      if (
        attrBracketDepth > 0 &&
        attrInnerDepth === 0 &&
        word !== 'self' &&
        IDENT_CLS[word] === 'tok-kw'
      ) {
        // Reserved Luau keyword at top level of `@[...]` means `@[` was unclosed;
        // recover so subsequent lines are not corrupted.
        attrBracketDepth = 0;
        attrExpectName = false;
      }

      if (attrBracketDepth > 0 && attrInnerDepth === 0 && attrExpectName) {
        cls = 'tok-kw';
        attrExpectName = false;
      } else if (prevSep === '.') {
        cls = LIBRARY_NAMES[prevGlobal] ? 'tok-builtin' : 'tok-ident';
      } else if (prevSep === ':') {
        if (prevGlobal === 'game' && GAME_METHODS[word]) {
          cls = 'tok-global';
        } else if (word === 'typeof') {
          // Luau `typeof(...)` type operator in annotations (`local a: typeof(x)`, `): typeof(y)`)
          cls = 'tok-builtin';
        } else if (
          prevWasReceiver &&
          (word === 'self' || IDENT_CLS[word] !== 'tok-kw') &&
          isMethodCallFollow(code, i)
        ) {
          cls = 'tok-ident';
        } else {
          // Type annotation after `:` (e.g. `x: Enum.AssetType`, `): Instance`, `): nil`)
          cls = IDENT_CLS[word] ?? 'tok-ident';
        }
      } else if (word === 'continue') {
        if (atStmtStart) {
          const afterWs = skipHorizWs(code, i);
          const afterCh = afterWs < len ? code.charCodeAt(afterWs) : 0;
          const isCommentFollow =
            afterCh === 45 && afterWs + 1 < len && code.charCodeAt(afterWs + 1) === 45;
          let isIdentUse =
            afterCh === 61 || // =
            afterCh === 40 || // (
            afterCh === 46 || // .
            afterCh === 58 || // :
            afterCh === 91 || // [
            afterCh === 123 || // {
            afterCh === 34 || // "
            afterCh === 39 || // '
            afterCh === 96 || // `
            afterCh === 44 || // ,
            afterCh === 43 || // +
            afterCh === 42 || // *
            afterCh === 47 || // /
            afterCh === 37 || // %
            afterCh === 94 || // ^
            afterCh === 41 || // )
            afterCh === 93 || // ]
            afterCh === 125 || // }
            (afterCh === 45 && !isCommentFollow); // - (not -- comment)
          if (!isIdentUse && (afterCh === 10 || afterCh === 13)) {
            let j = afterWs + 1;
            while (j < len) {
              const c = code.charCodeAt(j);
              if (c < 128 && (CHAR_CLASS[c] & CC_WS)) j++;
              else break;
            }
            if (j < len) {
              const nc = code.charCodeAt(j);
              if (nc === 41 || nc === 93 || nc === 125) isIdentUse = true;
            }
          }
          cls = isIdentUse ? 'tok-ident' : 'tok-kw';
        } else {
          cls = 'tok-ident';
        }
      } else if (word === 'export') {
        const nxt = peekNextIdent(code, i);
        cls = nxt && (nxt.word === 'type' || nxt.word === 'extern') ? 'tok-kw' : 'tok-ident';
      } else if (word === 'declare' && atStmtStart) {
        const nxt = peekNextIdent(code, i);
        if (
          nxt &&
          (nxt.word === 'extern' ||
            nxt.word === 'class' ||
            nxt.word === 'function' ||
            nxt.word === 'type')
        ) {
          cls = 'tok-kw';
          if (nxt.word === 'class' || nxt.word === 'extern') {
            inTypeDeclHeader = true;
          }
        } else if (nxt && IDENT_CLS[nxt.word] !== 'tok-kw') {
          const afterNxt = skipHorizWs(code, nxt.end);
          cls =
            afterNxt < len &&
            code.charCodeAt(afterNxt) === 58 &&
            !(afterNxt + 1 < len && code.charCodeAt(afterNxt + 1) === 58)
              ? 'tok-kw'
              : 'tok-ident';
        } else {
          cls = 'tok-ident';
        }
      } else if (word === 'class' && prevKw === 'declare') {
        cls = 'tok-kw';
        inTypeDeclHeader = true;
      } else if (word === 'extern' && (prevKw === 'declare' || prevKw === 'export')) {
        const nxt = peekNextIdent(code, i);
        cls = nxt && nxt.word === 'type' ? 'tok-kw' : 'tok-ident';
        if (cls === 'tok-kw') inTypeDeclHeader = true;
      } else if (word === 'type') {
        const afterWs = skipHorizWs(code, i);
        const afterCh = afterWs < len ? code.charCodeAt(afterWs) : 0;
        if (prevKw === 'export' || prevKw === 'extern') {
          cls = 'tok-kw';
        } else if (
          afterCh === 58 &&
          !(afterWs + 1 < len && code.charCodeAt(afterWs + 1) === 58)
        ) {
          // Table/type field named `type: ...` (but not `type::any` cast)
          cls = 'tok-ident';
        } else {
          const nxt = peekNextIdent(code, i);
          if (
            nxt &&
            (nxt.word === 'function' ||
              (IDENT_CLS[nxt.word] !== 'tok-kw' &&
                (atStmtStart || isInlineTypeAliasAssign(code, nxt.end))))
          ) {
            cls = 'tok-kw';
          } else {
            cls = 'tok-builtin';
          }
        }
      } else if ((word === 'with' || word === 'extends') && inTypeDeclHeader) {
        cls = 'tok-kw';
        if (word === 'with') inTypeDeclHeader = false;
      } else if (word === 'read' || word === 'write') {
        const nxt = peekNextIdent(code, i);
        if (nxt) {
          const afterNxt = skipHorizWs(code, nxt.end);
          const isFieldDecl =
            afterNxt < len &&
            code.charCodeAt(afterNxt) === 58 &&
            !(afterNxt + 1 < len && code.charCodeAt(afterNxt + 1) === 58);
          cls = isFieldDecl ? 'tok-kw' : 'tok-ident';
        } else if (isIndexerTypeModifierFollow(code, i)) {
          cls = 'tok-kw';
        } else {
          cls = 'tok-ident';
        }
      } else {
        const mapped = IDENT_CLS[word];
        if (mapped === 'tok-builtin') {
          // A builtin name immediately followed by a single `:` (not `::`) is a
          // typed parameter or table field (e.g. `settings: {}`, `time: number`),
          // never a builtin function call.
          const afterWs = skipHorizWs(code, i);
          const isTypedName =
            afterWs < len &&
            code.charCodeAt(afterWs) === 58 &&
            !(afterWs + 1 < len && code.charCodeAt(afterWs + 1) === 58);
          cls = isTypedName ? 'tok-ident' : 'tok-builtin';
        } else if (mapped === 'tok-global') {
          // A global/library name immediately followed by a single `:` that is NOT
          // a method call (e.g. `os: Enum.Platform`, `buffer: buffer`, `os: typeof(x)`)
          // is a typed parameter or table field name rather than a global reference.
          const afterWs = skipHorizWs(code, i);
          if (
            afterWs < len &&
            code.charCodeAt(afterWs) === 58 &&
            !(afterWs + 1 < len && code.charCodeAt(afterWs + 1) === 58)
          ) {
            const methodIdent = peekNextIdent(code, afterWs + 1);
            const isMethodCall =
              methodIdent !== null &&
              methodIdent.word !== 'typeof' &&
              isMethodCallFollow(code, methodIdent.end);
            cls = isMethodCall ? 'tok-global' : 'tok-ident';
          } else {
            cls = 'tok-global';
          }
        } else {
          cls = mapped ?? 'tok-ident';
        }
      }

      tokens.push({ text: word, cls });
      prevGlobal = prevSep === '' ? word : '';
      prevWasReceiver = cls !== 'tok-kw' || word === 'self';
      prevSep = '';
      prevKw = cls === 'tok-kw' ? word : '';
      atStmtStart =
        cls === 'tok-kw' &&
        (word === 'do' || word === 'then' || word === 'else' || word === 'repeat' || word === 'end');
      continue;
    }

    // 4. Comments: single-line `--...` and block `--[=*[...]=*]`
    if (ch === 45 && i + 1 < len && code.charCodeAt(i + 1) === 45) {
      const start = i;
      const eqCount = matchLongBracketOpen(code, i + 2);
      if (eqCount >= 0) {
        i = scanLongBracketClose(code, i + 4 + eqCount, eqCount);
      } else {
        i += 2;
        while (i < len) {
          const c = code.charCodeAt(i);
          if (c === 10 || c === 13) break;
          i++;
        }
      }
      tokens.push({ text: code.slice(start, i), cls: 'tok-com' });
      continue;
    }

    // 5. Long bracket strings: `[[...]]`, `[=[...]=]`
    if (ch === 91) {
      const eqCount = matchLongBracketOpen(code, i);
      if (eqCount >= 0) {
        const start = i;
        i = scanLongBracketClose(code, i + 2 + eqCount, eqCount);
        tokens.push({ text: code.slice(start, i), cls: 'tok-str' });
        prevGlobal = '';
        prevWasReceiver = false;
        prevSep = '';
        prevKw = '';
        atStmtStart = false;
        continue;
      }
    }

    // 6. Quoted strings (`"..."`, `'...'`) and interpolated strings (`` `...{expr}...` ``)
    if (ch === 96) {
      const seg = scanInterpStringSegment(code, i, true, tokens);
      i = seg.nextPos;
      if (seg.enteredInterp) {
        interpStack.push(0);
      }
      prevGlobal = '';
      prevWasReceiver = false;
      prevSep = '';
      prevKw = '';
      atStmtStart = false;
      continue;
    }

    if (ch === 34 || ch === 39) {
      const start = i;
      const quote = ch;
      i++;
      while (i < len) {
        const c = code.charCodeAt(i);
        if (c === 92) {
          if (i + 1 < len) {
            const esc = code.charCodeAt(i + 1);
            if (esc === 13 && i + 2 < len && code.charCodeAt(i + 2) === 10) {
              i += 3;
            } else if (esc === 122) {
              // Luau \z skips following whitespace including newlines
              i += 2;
              while (i < len) {
                const wc = code.charCodeAt(i);
                if (wc < 128 && (CHAR_CLASS[wc] & CC_WS)) i++;
                else break;
              }
            } else {
              i += 2;
            }
          } else {
            i++;
          }
        } else if (c === quote) {
          i++;
          break;
        } else if (c === 10 || c === 13) {
          break;
        } else {
          i++;
        }
      }
      tokens.push({ text: code.slice(start, i), cls: 'tok-str' });
      prevGlobal = '';
      prevWasReceiver = false;
      prevSep = '';
      prevKw = '';
      atStmtStart = false;
      continue;
    }

    // 6. Numbers: decimal, float, hex, binary, exponents, underscores, trailing type suffixes
    if (
      (cc & CC_DIGIT) ||
      (ch === 46 && i + 1 < len && code.charCodeAt(i + 1) < 128 && (CHAR_CLASS[code.charCodeAt(i + 1)] & CC_DIGIT))
    ) {
      const start = i;
      const next = ch === 48 && i + 1 < len ? code.charCodeAt(i + 1) : 0;

      if (next === 120 || next === 88) {
        // Hexadecimal: 0x...
        i += 2;
        while (i < len) {
          const c = code.charCodeAt(i);
          if (c < 128 && ((CHAR_CLASS[c] & CC_HEX) || c === 95)) i++;
          else break;
        }
        if (i < len && code.charCodeAt(i) === 46 && !(i + 1 < len && code.charCodeAt(i + 1) === 46)) {
          i++;
          while (i < len) {
            const c = code.charCodeAt(i);
            if (c < 128 && ((CHAR_CLASS[c] & CC_HEX) || c === 95)) i++;
            else break;
          }
        }
        if (i < len && (code.charCodeAt(i) === 112 || code.charCodeAt(i) === 80)) {
          let expPos = i + 1;
          if (expPos < len && (code.charCodeAt(expPos) === 43 || code.charCodeAt(expPos) === 45)) {
            expPos++;
          }
          if (expPos < len && code.charCodeAt(expPos) < 128 && (CHAR_CLASS[code.charCodeAt(expPos)] & CC_DIGIT)) {
            i = expPos + 1;
            while (i < len) {
              const c = code.charCodeAt(i);
              if (c < 128 && ((CHAR_CLASS[c] & CC_DIGIT) || c === 95)) i++;
              else break;
            }
          }
        }
      } else if (next === 98 || next === 66) {
        // Binary: 0b...
        i += 2;
        while (i < len) {
          const c = code.charCodeAt(i);
          if (c === 48 || c === 49 || c === 95) i++;
          else break;
        }
      } else {
        // Decimal integer / float (including leading `.5`)
        if (ch !== 46) {
          i++;
          while (i < len) {
            const c = code.charCodeAt(i);
            if (c < 128 && ((CHAR_CLASS[c] & CC_DIGIT) || c === 95)) i++;
            else break;
          }
        }
        if (i < len && code.charCodeAt(i) === 46 && !(i + 1 < len && code.charCodeAt(i + 1) === 46)) {
          i++;
          while (i < len) {
            const c = code.charCodeAt(i);
            if (c < 128 && ((CHAR_CLASS[c] & CC_DIGIT) || c === 95)) i++;
            else break;
          }
        }
        if (i < len && (code.charCodeAt(i) === 101 || code.charCodeAt(i) === 69)) {
          let expPos = i + 1;
          if (expPos < len && (code.charCodeAt(expPos) === 43 || code.charCodeAt(expPos) === 45)) {
            expPos++;
          }
          if (expPos < len && code.charCodeAt(expPos) < 128 && (CHAR_CLASS[code.charCodeAt(expPos)] & CC_DIGIT)) {
            i = expPos + 1;
            while (i < len) {
              const c = code.charCodeAt(i);
              if (c < 128 && ((CHAR_CLASS[c] & CC_DIGIT) || c === 95)) i++;
              else break;
            }
          }
        }
      }

      // Trailing type suffixes (e.g. 10u, 3.14f, 100i64, 0xffu32)
      while (i < len) {
        const c = code.charCodeAt(i);
        if (c < 128 && (CHAR_CLASS[c] & CC_IDENT_PART)) i++;
        else break;
      }

      tokens.push({ text: code.slice(start, i), cls: 'tok-num' });
      prevGlobal = '';
      prevWasReceiver = false;
      prevSep = '';
      prevKw = '';
      atStmtStart = false;
      continue;
    }

    // 7. Operators and punctuation
    if (cc & CC_OP) {
      const start = i;
      const next = i + 1 < len ? code.charCodeAt(i + 1) : 0;
      const next2 = i + 2 < len ? code.charCodeAt(i + 2) : 0;

      if (
        (ch === 46 && next === 46 && (next2 === 46 || next2 === 61)) ||
        (ch === 47 && next === 47 && next2 === 61)
      ) {
        i += 3;
      } else if (
        (ch === 46 && next === 46) ||
        (ch === 47 && (next === 47 || next === 61)) ||
        (ch === 61 && next === 61) ||
        (ch === 126 && next === 61) ||
        (ch === 60 && next === 61) ||
        (ch === 62 && next === 61) ||
        (ch === 43 && next === 61) ||
        (ch === 45 && (next === 61 || next === 62)) ||
        (ch === 42 && next === 61) ||
        (ch === 37 && next === 61) ||
        (ch === 94 && next === 61) ||
        (ch === 58 && next === 58)
      ) {
        i += 2;
      } else {
        i++;
      }

      const op = code.slice(start, i);
      tokens.push({ text: op, cls: 'tok-op' });
      if (interpStack.length > 0) {
        const topIdx = interpStack.length - 1;
        if (op === '{') {
          interpStack[topIdx]++;
        } else if (op === '}') {
          if (interpStack[topIdx] > 0) {
            interpStack[topIdx]--;
          } else {
            // Closing `{` of a backtick interpolation (which did not increment
            // attrInnerDepth), so resume the string without altering attr state.
            interpStack.pop();
            const resumed = scanInterpStringSegment(code, i, false, tokens);
            i = resumed.nextPos;
            if (resumed.enteredInterp) {
              interpStack.push(0);
            }
            prevGlobal = '';
            prevWasReceiver = false;
            prevSep = '';
            prevKw = '';
            atStmtStart = false;
            continue;
          }
        }
      }
      if (attrBracketDepth > 0) {
        if (op === '(' || op === '{' || op === '[') {
          attrInnerDepth++;
        } else if (op === ')' || op === '}') {
          if (attrInnerDepth > 0) attrInnerDepth--;
        } else if (op === ']') {
          if (attrInnerDepth > 0) {
            attrInnerDepth--;
          } else {
            attrBracketDepth = 0;
            attrExpectName = false;
            atStmtStart = true;
          }
        } else if (op === ',' && attrInnerDepth === 0) {
          attrExpectName = true;
        }
      }
      if (op === '.' || op === ':') {
        prevSep = op;
        prevKw = '';
        atStmtStart = false;
      } else {
        prevGlobal = '';
        prevWasReceiver = op === ')' || op === ']';
        prevSep = '';
        prevKw = '';
        if (op === ';') {
          atStmtStart = true;
          inTypeDeclHeader = false;
        } else if (op !== ']' || attrBracketDepth > 0) {
          atStmtStart = false;
        }
      }
      continue;
    }

    // 8. Everything else (e.g. non-ASCII characters or stray symbols)
    const start = i;
    i++;
    while (i < len) {
      const c = code.charCodeAt(i);
      if (c < 128 && (CHAR_CLASS[c] !== 0 || c === 34 || c === 39 || c === 96 || c === 64)) {
        break;
      }
      i++;
    }
    tokens.push({ text: code.slice(start, i), cls: 'tok-ident' });
    prevGlobal = '';
    prevWasReceiver = false;
    prevSep = '';
    prevKw = '';
    atStmtStart = false;
  }

  return tokens;
}

function diagnosticClassForSeverity(severity: LuauDiagnostic['severity']): string {
  if (severity === 'error') return 'st-luau-diag-error';
  if (severity === 'warning') return 'st-luau-diag-warn';
  return 'st-luau-diag-info';
}

const HTML_ESCAPE_MAP: Record<string, string> = {
  '&': '&amp;',
  '<': '&lt;',
  '>': '&gt;',
  '"': '&quot;',
  "'": '&#39;',
};

function escapeDiagHtml(text: string): string {
  if (!/[&<>"']/.test(text)) return text;
  return text.replace(/[&<>"']/g, (ch) => HTML_ESCAPE_MAP[ch]);
}

function severityRank(severity: LuauDiagnostic['severity']): number {
  if (severity === 'error') return 3;
  if (severity === 'warning') return 2;
  return 1;
}

interface NormalizedDiag {
  start: number;
  end: number;
  rank: number;
  severity: LuauDiagnostic['severity'];
  message: string;
}

function normalizeDiagnostics(
  len: number,
  diagnostics: readonly LuauDiagnostic[],
): NormalizedDiag[] {
  const out: NormalizedDiag[] = [];
  for (let i = 0; i < diagnostics.length; i++) {
    const d = diagnostics[i];
    const rawStart = Number.isFinite(d.start) ? Math.floor(d.start) : 0;
    const rawEnd = Number.isFinite(d.end) ? Math.floor(d.end) : rawStart;
    if (rawStart < 0 && rawEnd <= 0) continue;
    const s = Math.max(0, Math.min(len, rawStart));
    if (s >= len) continue;
    const e = Math.min(len, Math.max(s + 1, rawEnd));
    out.push({
      start: s,
      end: e,
      rank: severityRank(d.severity),
      severity: d.severity,
      message: d.message ?? '',
    });
  }
  out.sort((a, b) => a.start - b.start || b.rank - a.rank);
  return out;
}

interface DiagSegment {
  start: number;
  end: number;
  rank: number;
  message: string | null;
}

/**
 * Computes non-overlapping, coalesced diagnostic segments over `[0, len)` in
 * O(D log D) time and O(D) memory (no O(code.length) allocations).
 */
function buildDiagnosticSegments(
  len: number,
  diagnostics: readonly LuauDiagnostic[],
): DiagSegment[] {
  const norm = normalizeDiagnostics(len, diagnostics);
  if (norm.length === 0) return [];

  const boundsSet = new Set<number>();
  boundsSet.add(0);
  boundsSet.add(len);
  for (let i = 0; i < norm.length; i++) {
    boundsSet.add(norm[i].start);
    boundsSet.add(norm[i].end);
  }
  const bounds = Array.from(boundsSet).sort((a, b) => a - b);

  const segments: DiagSegment[] = [];
  let scanIdx = 0;
  const active: NormalizedDiag[] = [];

  for (let b = 0; b + 1 < bounds.length; b++) {
    const segStart = bounds[b];
    const segEnd = bounds[b + 1];
    if (segStart >= segEnd) continue;

    while (scanIdx < norm.length && norm[scanIdx].start <= segStart) {
      if (norm[scanIdx].end > segStart) {
        active.push(norm[scanIdx]);
      }
      scanIdx++;
    }

    let bestRank = 0;
    let bestMsg: string | null = null;
    let write = 0;
    for (let k = 0; k < active.length; k++) {
      const d = active[k];
      if (d.end <= segStart) continue;
      active[write++] = d;
      if (d.rank > bestRank || (d.rank === bestRank && !bestMsg && d.message)) {
        bestRank = d.rank;
        bestMsg = d.message;
      }
    }
    active.length = write;

    const prev = segments.length > 0 ? segments[segments.length - 1] : null;
    if (prev && prev.rank === bestRank && prev.message === bestMsg) {
      prev.end = segEnd;
    } else {
      segments.push({ start: segStart, end: segEnd, rank: bestRank, message: bestMsg });
    }
  }

  return segments;
}

/**
 * Builds an HTML-escaped squiggle overlay aligned character-for-character with `code`.
 * Overlapping diagnostics are prioritized error > warning > info.
 */
export function luauDiagnosticOverlayHtml(
  code: string,
  diagnostics: readonly LuauDiagnostic[],
): string {
  if (diagnostics.length === 0 || code.length === 0) {
    return escapeDiagHtml(code);
  }

  const segments = buildDiagnosticSegments(code.length, diagnostics);
  if (segments.length === 0) {
    return escapeDiagHtml(code);
  }

  const parts: string[] = [];
  for (let i = 0; i < segments.length; i++) {
    const seg = segments[i];
    const chunk = escapeDiagHtml(code.slice(seg.start, seg.end));
    if (seg.rank === 0) {
      parts.push(chunk);
    } else {
      const cls =
        seg.rank === 3
          ? 'st-luau-diag-error'
          : seg.rank === 2
            ? 'st-luau-diag-warn'
            : 'st-luau-diag-info';
      const titleAttr = seg.message ? ` title="${escapeDiagHtml(seg.message)}"` : '';
      parts.push(`<span class="${cls}"${titleAttr}>${chunk}</span>`);
    }
  }
  return parts.join('');
}

/**
 * Renders a diagnostic squiggle overlay into `container` using only text nodes
 * and `<span>` elements (no innerHTML).
 */
export function applyLuauDiagnostics(
  container: HTMLElement,
  code: string,
  diagnostics: readonly LuauDiagnostic[],
): void {
  const doc = container.ownerDocument ?? document;
  const frag = doc.createDocumentFragment();
  if (diagnostics.length === 0 || code.length === 0) {
    if (code.length > 0) frag.appendChild(doc.createTextNode(code));
    container.textContent = '';
    container.appendChild(frag);
    return;
  }

  const segments = buildDiagnosticSegments(code.length, diagnostics);
  if (segments.length === 0) {
    frag.appendChild(doc.createTextNode(code));
    container.textContent = '';
    container.appendChild(frag);
    return;
  }

  for (let i = 0; i < segments.length; i++) {
    const seg = segments[i];
    const slice = code.slice(seg.start, seg.end);
    if (seg.rank === 0) {
      frag.appendChild(doc.createTextNode(slice));
    } else {
      const span = doc.createElement('span');
      span.className =
        seg.rank === 3
          ? 'st-luau-diag-error'
          : seg.rank === 2
            ? 'st-luau-diag-warn'
            : 'st-luau-diag-info';
      if (seg.message) span.title = seg.message;
      span.textContent = slice;
      frag.appendChild(span);
    }
  }

  container.textContent = '';
  container.appendChild(frag);
}

const TOK_CLASS_ATTR: Record<string, string> = Object.assign(Object.create(null), {
  'tok-kw': 'tok tok-kw',
  'tok-str': 'tok tok-str',
  'tok-num': 'tok tok-num',
  'tok-com': 'tok tok-com',
  'tok-builtin': 'tok tok-builtin',
  'tok-global': 'tok tok-global',
  'tok-op': 'tok tok-op',
  'tok-ident': 'tok tok-ident',
});

const MAX_CACHED_HL_LEN = 512 * 1024;
let lastHlCode = '';
let lastHlTokens: readonly LuauToken[] = [];

function getCachedHighlightTokens(code: string): readonly LuauToken[] {
  if (code === lastHlCode) {
    return lastHlTokens;
  }
  const tokens = luauTokens(code);
  if (code.length <= MAX_CACHED_HL_LEN) {
    lastHlCode = code;
    lastHlTokens = tokens;
  }
  return tokens;
}

/**
 * Renders syntax-highlighted Luau tokens into `container` using only text nodes
 * and `<span>` elements (no innerHTML), preserving exact source text.
 * When `diagnostics` is supplied, overlapping tokens receive squiggle classes.
 */
export function applyLuauHighlight(
  container: HTMLElement,
  code: string,
  diagnostics?: readonly LuauDiagnostic[],
): void {
  const doc = container.ownerDocument ?? document;
  const frag = doc.createDocumentFragment();
  const tokens = getCachedHighlightTokens(code);
  const normDiags =
    diagnostics !== undefined && diagnostics.length > 0
      ? normalizeDiagnostics(code.length, diagnostics)
      : null;
  const active: NormalizedDiag[] = [];
  let diagIdx = 0;
  let offset = 0;

  let runCls = '';
  let runTitle = '';
  let runText = '';
  let hasRun = false;

  const flushRun = (): void => {
    if (!hasRun) return;
    if (runCls === '') {
      frag.appendChild(doc.createTextNode(runText));
    } else {
      const span = doc.createElement('span');
      span.className = runCls;
      if (runTitle !== '') span.title = runTitle;
      span.textContent = runText;
      frag.appendChild(span);
    }
    hasRun = false;
    runText = '';
  };

  for (let i = 0; i < tokens.length; i++) {
    const tok = tokens[i];
    const start = offset;
    const end = offset + tok.text.length;
    offset = end;

    let diag: NormalizedDiag | null = null;
    if (normDiags !== null) {
      while (diagIdx < normDiags.length && normDiags[diagIdx].start < end) {
        if (normDiags[diagIdx].end > start) {
          active.push(normDiags[diagIdx]);
        }
        diagIdx++;
      }
      let write = 0;
      for (let k = 0; k < active.length; k++) {
        const d = active[k];
        if (d.end <= start) continue;
        active[write++] = d;
        if (
          d.start < end &&
          (!diag || d.rank > diag.rank || (d.rank === diag.rank && !diag.message && d.message))
        ) {
          diag = d;
        }
      }
      active.length = write;
    }

    let cls = tok.cls === '' ? '' : (TOK_CLASS_ATTR[tok.cls] ?? 'tok ' + tok.cls);
    let title = '';
    if (diag) {
      const diagCls = diagnosticClassForSeverity(diag.severity);
      cls = cls ? cls + ' ' + diagCls : diagCls;
      title = diag.message;
    }

    if (hasRun && cls === runCls && title === runTitle) {
      runText += tok.text;
    } else {
      flushRun();
      runCls = cls;
      runTitle = title;
      runText = tok.text;
      hasRun = true;
    }
  }
  flushRun();

  container.textContent = '';
  container.appendChild(frag);
}

export interface LuauCompletionItem {
  label: string;
  kind: 'keyword' | 'global' | 'service' | 'snippet' | 'ident';
  detail?: string;
}

const COMPLETION_KIND_RANK: Record<LuauCompletionItem['kind'], number> = {
  service: 0,
  keyword: 1,
  global: 2,
  snippet: 3,
  ident: 4,
};

function buildBaseCompletions(): readonly LuauCompletionItem[] {
  const items: LuauCompletionItem[] = [];
  const seen = new Set<string>();

  for (const name of ROBLOX_SERVICES) {
    if (!seen.has(name)) {
      seen.add(name);
      items.push({ label: name, kind: 'service', detail: 'service' });
    }
  }

  for (const name of Object.keys(IDENT_CLS)) {
    if (seen.has(name)) continue;
    seen.add(name);
    const cls = IDENT_CLS[name];
    if (cls === 'tok-kw') {
      items.push({ label: name, kind: 'keyword', detail: 'keyword' });
    } else if (cls === 'tok-builtin') {
      items.push({ label: name, kind: 'global', detail: 'builtin' });
    } else if (cls === 'tok-global') {
      items.push({ label: name, kind: 'global', detail: 'global' });
    }
  }

  for (const name of [
    'continue',
    'export',
    'declare',
    'extern',
    '@native',
    '@checked',
    '@deprecated',
  ]) {
    if (!seen.has(name)) {
      seen.add(name);
      items.push({ label: name, kind: 'keyword', detail: 'keyword' });
    }
  }

  return items;
}

const BASE_COMPLETIONS: readonly LuauCompletionItem[] = buildBaseCompletions();
const BASE_COMPLETION_LOWER: readonly string[] = BASE_COMPLETIONS.map((item) =>
  item.label.toLowerCase(),
);
const BASE_COMPLETION_LABELS: ReadonlySet<string> = new Set(
  BASE_COMPLETIONS.map((item) => item.label),
);

interface CachedDocIdent {
  readonly label: string;
  readonly lower: string;
}

const MAX_CACHED_DOC_LEN = 512 * 1024;
let lastCompDocText = '';
let lastCompDocIdents: readonly CachedDocIdent[] = [];

function extractDocIdentifiers(docText: string): readonly CachedDocIdent[] {
  if (docText === lastCompDocText) {
    return lastCompDocIdents;
  }
  const seenDoc = new Set<string>();
  const out: CachedDocIdent[] = [];
  const tokens = luauTokens(docText);
  for (let i = 0; i < tokens.length; i++) {
    const tok = tokens[i];
    if (tok.cls !== 'tok-ident') continue;
    const label = tok.text;
    if (seenDoc.has(label)) continue;
    seenDoc.add(label);
    const c0 = label.charCodeAt(0);
    if (c0 >= 128 || !(CHAR_CLASS[c0] & CC_IDENT_START)) continue;
    if (BASE_COMPLETION_LABELS.has(label)) continue;
    out.push({ label, lower: label.toLowerCase() });
  }
  if (docText.length <= MAX_CACHED_DOC_LEN) {
    lastCompDocText = docText;
    lastCompDocIdents = out;
  }
  return out;
}

/**
 * Returns ranked, deduplicated Luau autocomplete suggestions matching `prefix`.
 * Reuses the lexer's keyword/builtin/global tables, core Roblox Studio 0.751
 * services, and unique identifier tokens extracted from `docText` when provided.
 */
export function getLuauCompletions(
  prefix: string,
  docText?: string,
  limit = 20,
): LuauCompletionItem[] {
  const maxItems = Number.isFinite(limit)
    ? Math.max(0, Math.floor(limit))
    : limit === Infinity
      ? Infinity
      : 0;
  if (maxItems === 0) return [];

  const q = prefix.toLowerCase();
  const hasQuery = q.length > 0;
  const scored: {
    item: LuauCompletionItem;
    lower: string;
    matchRank: number;
    kindRank: number;
  }[] = [];

  for (let i = 0; i < BASE_COMPLETIONS.length; i++) {
    const item = BASE_COMPLETIONS[i];
    const lower = BASE_COMPLETION_LOWER[i];
    let matchRank = 0;
    if (hasQuery) {
      if (item.label.startsWith(prefix)) {
        matchRank = 0;
      } else if (lower.startsWith(q)) {
        matchRank = 1;
      } else if (lower.includes(q)) {
        matchRank = 2;
      } else {
        continue;
      }
    }
    scored.push({
      item,
      lower,
      matchRank,
      kindRank: COMPLETION_KIND_RANK[item.kind],
    });
  }

  if (docText && docText.length > 0) {
    const docIdents = extractDocIdentifiers(docText);
    for (let i = 0; i < docIdents.length; i++) {
      const { label, lower } = docIdents[i];
      let matchRank = 0;
      if (hasQuery) {
        if (label.startsWith(prefix)) {
          matchRank = 0;
        } else if (lower.startsWith(q)) {
          matchRank = 1;
        } else if (lower.includes(q)) {
          matchRank = 2;
        } else {
          continue;
        }
      }
      scored.push({
        item: { label, kind: 'ident', detail: 'document' },
        lower,
        matchRank,
        kindRank: COMPLETION_KIND_RANK.ident,
      });
    }
  }

  scored.sort((a, b) => {
    if (a.matchRank !== b.matchRank) return a.matchRank - b.matchRank;
    if (a.kindRank !== b.kindRank) return a.kindRank - b.kindRank;
    if (a.lower < b.lower) return -1;
    if (a.lower > b.lower) return 1;
    if (a.item.label < b.item.label) return -1;
    if (a.item.label > b.item.label) return 1;
    return 0;
  });

  if (scored.length > maxItems) {
    scored.length = maxItems;
  }

  return scored.map((entry) => ({
    label: entry.item.label,
    kind: entry.item.kind,
    detail: entry.item.detail,
  }));
}
