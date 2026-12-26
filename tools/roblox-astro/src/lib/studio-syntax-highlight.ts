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
  continue: 'tok-kw',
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
  then: 'tok-kw',
  true: 'tok-kw',
  until: 'tok-kw',
  while: 'tok-kw',

  // Luau builtins
  assert: 'tok-builtin',
  collectgarbage: 'tok-builtin',
  delay: 'tok-builtin',
  error: 'tok-builtin',
  gcinfo: 'tok-builtin',
  getmetatable: 'tok-builtin',
  ipairs: 'tok-builtin',
  loadstring: 'tok-builtin',
  newproxy: 'tok-builtin',
  next: 'tok-builtin',
  pairs: 'tok-builtin',
  pcall: 'tok-builtin',
  print: 'tok-builtin',
  rawequal: 'tok-builtin',
  rawget: 'tok-builtin',
  rawlen: 'tok-builtin',
  rawset: 'tok-builtin',
  require: 'tok-builtin',
  select: 'tok-builtin',
  setmetatable: 'tok-builtin',
  spawn: 'tok-builtin',
  tick: 'tok-builtin',
  tonumber: 'tok-builtin',
  tostring: 'tok-builtin',
  type: 'tok-builtin',
  typeof: 'tok-builtin',
  unpack: 'tok-builtin',
  wait: 'tok-builtin',
  warn: 'tok-builtin',
  xpcall: 'tok-builtin',

  // Roblox globals, services & standard libraries
  _G: 'tok-global',
  _VERSION: 'tok-global',
  Axes: 'tok-global',
  BrickColor: 'tok-global',
  CFrame: 'tok-global',
  Color3: 'tok-global',
  ColorSequence: 'tok-global',
  ColorSequenceKeypoint: 'tok-global',
  DateTime: 'tok-global',
  Enum: 'tok-global',
  Faces: 'tok-global',
  Font: 'tok-global',
  Instance: 'tok-global',
  NumberRange: 'tok-global',
  NumberSequence: 'tok-global',
  NumberSequenceKeypoint: 'tok-global',
  OverlapParams: 'tok-global',
  PathWaypoint: 'tok-global',
  PhysicalProperties: 'tok-global',
  Random: 'tok-global',
  Ray: 'tok-global',
  RaycastParams: 'tok-global',
  Rect: 'tok-global',
  Region3: 'tok-global',
  Region3int16: 'tok-global',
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
  utf8: 'tok-global',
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
  utf8: true,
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
        if (code.charCodeAt(i + 1) === 13 && i + 2 < len && code.charCodeAt(i + 2) === 10) {
          i += 3;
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
 * Tokenizes Luau source code in a single linear pass.
 * The concatenation of all returned token `text` fields equals `code` exactly.
 */
export function luauTokens(code: string): LuauToken[] {
  const tokens: LuauToken[] = [];
  const interpStack: number[] = [];
  const len = code.length;
  let i = 0;
  let prevIdent = '';
  let prevSep = '';

  while (i < len) {
    const ch = code.charCodeAt(i);
    const cc = ch < 128 ? CHAR_CLASS[ch] : 0;

    // 1. Whitespace (rendered as plain text nodes, preserves exact formatting)
    if (cc & CC_WS) {
      const start = i;
      i++;
      while (i < len) {
        const c = code.charCodeAt(i);
        if (c >= 128 || !(CHAR_CLASS[c] & CC_WS)) break;
        i++;
      }
      tokens.push({ text: code.slice(start, i), cls: '' });
      continue;
    }

    // 2. Identifiers, keywords, builtins, globals (most frequent token class)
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

      if (prevSep === '.') {
        cls = LIBRARY_NAMES[prevIdent] ? 'tok-builtin' : 'tok-ident';
      } else if (prevSep === ':') {
        cls = prevIdent === 'game' && GAME_METHODS[word] ? 'tok-global' : 'tok-ident';
      } else {
        cls = IDENT_CLS[word] ?? 'tok-ident';
      }

      tokens.push({ text: word, cls });
      prevIdent = word;
      prevSep = '';
      continue;
    }

    // 3. Comments: single-line `--...` and block `--[=*[...]=*]`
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

    // 4. Long bracket strings: `[[...]]`, `[=[...]=]`
    if (ch === 91) {
      const eqCount = matchLongBracketOpen(code, i);
      if (eqCount >= 0) {
        const start = i;
        i = scanLongBracketClose(code, i + 2 + eqCount, eqCount);
        tokens.push({ text: code.slice(start, i), cls: 'tok-str' });
        prevIdent = '';
        prevSep = '';
        continue;
      }
    }

    // 5. Quoted strings (`"..."`, `'...'`) and interpolated strings (`` `...{expr}...` ``)
    if (ch === 96) {
      const seg = scanInterpStringSegment(code, i, true, tokens);
      i = seg.nextPos;
      if (seg.enteredInterp) {
        interpStack.push(0);
      }
      prevIdent = '';
      prevSep = '';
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
            if (code.charCodeAt(i + 1) === 13 && i + 2 < len && code.charCodeAt(i + 2) === 10) {
              i += 3;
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
      prevIdent = '';
      prevSep = '';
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
      prevIdent = '';
      prevSep = '';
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
            interpStack.pop();
            const resumed = scanInterpStringSegment(code, i, false, tokens);
            i = resumed.nextPos;
            if (resumed.enteredInterp) {
              interpStack.push(0);
            }
            prevIdent = '';
            prevSep = '';
            continue;
          }
        }
      }
      if (op === '.' || op === ':') {
        prevSep = op;
      } else {
        prevIdent = '';
        prevSep = '';
      }
      continue;
    }

    // 8. Everything else (e.g. non-ASCII characters or stray symbols)
    const start = i;
    i++;
    while (i < len) {
      const c = code.charCodeAt(i);
      if (c < 128 && (CHAR_CLASS[c] !== 0 || c === 34 || c === 39 || c === 96)) {
        break;
      }
      i++;
    }
    tokens.push({ text: code.slice(start, i), cls: 'tok-ident' });
    prevIdent = '';
    prevSep = '';
  }

  return tokens;
}

function diagnosticClassForSeverity(severity: LuauDiagnostic['severity']): string {
  if (severity === 'error') return 'st-luau-diag-error';
  if (severity === 'warning') return 'st-luau-diag-warn';
  return 'st-luau-diag-info';
}

function escapeDiagHtml(text: string): string {
  return text
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function findOverlappingDiagnostic(
  start: number,
  end: number,
  diagnostics: readonly LuauDiagnostic[],
): LuauDiagnostic | null {
  let best: LuauDiagnostic | null = null;
  for (let i = 0; i < diagnostics.length; i++) {
    const d = diagnostics[i];
    if (d.end <= start || d.start >= end) continue;
    if (!best) {
      best = d;
    } else if (d.severity === 'error' && best.severity !== 'error') {
      best = d;
    } else if (d.severity === 'warning' && best.severity === 'info') {
      best = d;
    }
  }
  return best;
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

  const len = code.length;
  const severityArr = new Uint8Array(len); // 0 none, 1 info, 2 warn, 3 error
  const msgArr: (string | null)[] = new Array(len).fill(null);

  for (let i = 0; i < diagnostics.length; i++) {
    const d = diagnostics[i];
    const rank = d.severity === 'error' ? 3 : d.severity === 'warning' ? 2 : 1;
    const s = Math.max(0, Math.min(len, d.start));
    const e = Math.max(s + 1, Math.min(len, d.end));
    for (let p = s; p < e; p++) {
      if (rank > severityArr[p]) {
        severityArr[p] = rank;
        msgArr[p] = d.message;
      }
    }
  }

  let html = '';
  let i = 0;
  while (i < len) {
    const rank = severityArr[i];
    const msg = msgArr[i];
    let j = i + 1;
    while (j < len && severityArr[j] === rank && msgArr[j] === msg) j++;
    const chunk = escapeDiagHtml(code.slice(i, j));
    if (rank === 0) {
      html += chunk;
    } else {
      const cls = rank === 3 ? 'st-luau-diag-error' : rank === 2 ? 'st-luau-diag-warn' : 'st-luau-diag-info';
      const titleAttr = msg ? ` title="${escapeDiagHtml(msg)}"` : '';
      html += `<span class="${cls}"${titleAttr}>${chunk}</span>`;
    }
    i = j;
  }
  return html;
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

  const len = code.length;
  const severityArr = new Uint8Array(len);
  const msgArr: (string | null)[] = new Array(len).fill(null);

  for (let i = 0; i < diagnostics.length; i++) {
    const d = diagnostics[i];
    const rank = d.severity === 'error' ? 3 : d.severity === 'warning' ? 2 : 1;
    const s = Math.max(0, Math.min(len, d.start));
    const e = Math.max(s + 1, Math.min(len, d.end));
    for (let p = s; p < e; p++) {
      if (rank > severityArr[p]) {
        severityArr[p] = rank;
        msgArr[p] = d.message;
      }
    }
  }

  let i = 0;
  while (i < len) {
    const rank = severityArr[i];
    const msg = msgArr[i];
    let j = i + 1;
    while (j < len && severityArr[j] === rank && msgArr[j] === msg) j++;
    const slice = code.slice(i, j);
    if (rank === 0) {
      frag.appendChild(doc.createTextNode(slice));
    } else {
      const span = doc.createElement('span');
      span.className = rank === 3 ? 'st-luau-diag-error' : rank === 2 ? 'st-luau-diag-warn' : 'st-luau-diag-info';
      if (msg) span.title = msg;
      span.textContent = slice;
      frag.appendChild(span);
    }
    i = j;
  }

  container.textContent = '';
  container.appendChild(frag);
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
  const tokens = luauTokens(code);
  const hasDiags = diagnostics !== undefined && diagnostics.length > 0;
  let offset = 0;

  for (let i = 0; i < tokens.length; i++) {
    const tok = tokens[i];
    const start = offset;
    const end = offset + tok.text.length;
    offset = end;
    const diag = hasDiags ? findOverlappingDiagnostic(start, end, diagnostics) : null;

    if (tok.cls === '' && !diag) {
      frag.appendChild(doc.createTextNode(tok.text));
    } else {
      const span = doc.createElement('span');
      let cls = tok.cls === '' ? '' : 'tok ' + tok.cls;
      if (diag) {
        cls = cls ? cls + ' ' + diagnosticClassForSeverity(diag.severity) : diagnosticClassForSeverity(diag.severity);
        span.title = diag.message;
      }
      span.className = cls;
      span.textContent = tok.text;
      frag.appendChild(span);
    }
  }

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

  return items;
}

const BASE_COMPLETIONS: readonly LuauCompletionItem[] = buildBaseCompletions();
const BASE_COMPLETION_LABELS: ReadonlySet<string> = new Set(
  BASE_COMPLETIONS.map((item) => item.label),
);

function compareLabels(a: string, b: string): number {
  const al = a.toLowerCase();
  const bl = b.toLowerCase();
  if (al < bl) return -1;
  if (al > bl) return 1;
  if (a < b) return -1;
  if (a > b) return 1;
  return 0;
}

/**
 * Returns ranked, deduplicated Luau autocomplete suggestions matching `prefix`.
 * Reuses the lexer's keyword/builtin/global tables, core Roblox Studio 0.578
 * services, and unique identifier tokens extracted from `docText` when provided.
 */
export function getLuauCompletions(
  prefix: string,
  docText?: string,
  limit = 20,
): LuauCompletionItem[] {
  const maxItems = Math.max(0, Math.floor(limit));
  if (maxItems === 0) return [];

  const q = prefix.toLowerCase();
  const seen = new Set<string>();
  const scored: { item: LuauCompletionItem; matchRank: number; kindRank: number }[] = [];

  const consider = (item: LuauCompletionItem): void => {
    if (seen.has(item.label)) return;
    let matchRank = 0;
    if (q.length > 0) {
      const lower = item.label.toLowerCase();
      if (item.label.startsWith(prefix)) {
        matchRank = 0;
      } else if (lower.startsWith(q)) {
        matchRank = 1;
      } else if (lower.includes(q)) {
        matchRank = 2;
      } else {
        return;
      }
    }
    seen.add(item.label);
    scored.push({
      item,
      matchRank,
      kindRank: COMPLETION_KIND_RANK[item.kind],
    });
  };

  for (let i = 0; i < BASE_COMPLETIONS.length; i++) {
    consider(BASE_COMPLETIONS[i]);
  }

  if (docText && docText.length > 0) {
    const tokens = luauTokens(docText);
    for (let i = 0; i < tokens.length; i++) {
      const tok = tokens[i];
      if (tok.cls !== 'tok-ident') continue;
      const c0 = tok.text.charCodeAt(0);
      if (c0 >= 128 || !(CHAR_CLASS[c0] & CC_IDENT_START)) continue;
      if (BASE_COMPLETION_LABELS.has(tok.text)) continue;
      consider({ label: tok.text, kind: 'ident', detail: 'document' });
    }
  }

  scored.sort((a, b) => {
    if (a.matchRank !== b.matchRank) return a.matchRank - b.matchRank;
    if (a.kindRank !== b.kindRank) return a.kindRank - b.kindRank;
    return compareLabels(a.item.label, b.item.label);
  });

  if (scored.length > maxItems) {
    scored.length = maxItems;
  }

  return scored.map((entry) => entry.item);
}
