/* Pure Luau script editor helpers for Roblox Studio 0.578 parity.
 * Used by script menu actions (Comment Selection, Format Document, Go to Line).
 */

import {
  analyzeLuau,
  findAndReplaceAll,
} from './studio-lsp.ts';
import type {
  AnalyzeLuauOptions,
  FindReplaceOptions,
  FindReplaceResult,
  LuauDiagnostic,
} from './studio-lsp.ts';

export { analyzeLuau, findAndReplaceAll };
export const analyzeScript = analyzeLuau;
export type { AnalyzeLuauOptions, FindReplaceOptions, FindReplaceResult, LuauDiagnostic };

export interface CommentToggleResult {
  text: string;
  selStart: number;
  selEnd: number;
}

export type TextEditResult = CommentToggleResult;

export interface IndentSelectionOptions {
  /** Explicit indentation unit (for example '\t' or '    '). Auto-detected when omitted. */
  indentUnit?: string;
  /** Number of spaces per indent stop when indentUnit is omitted or outdenting spaces (default 4). */
  tabSize?: number;
}

export interface GoToLineResult {
  line: number;
  startOffset: number;
  endOffset: number;
}

export interface DiagnosticJumpResult {
  line: number;
  col: number;
  startOffset: number;
  endOffset: number;
}

export interface DeclarationResult {
  symbol: string;
  line: number;
  col: number;
  startOffset: number;
  endOffset: number;
}

export interface FoldRange {
  startLine: number;
  endLine: number;
}

function clampOffset(value: number, max: number): number {
  if (!Number.isFinite(value)) return 0;
  return Math.max(0, Math.min(max, Math.trunc(value)));
}

/**
 * Expands [selStart, selEnd] to full lines and toggles leading `-- ` comments.
 * Uncomments if every non-empty line already starts with `--` (ignoring leading
 * whitespace). Otherwise prepends `-- ` at the common indentation of non-empty
 * lines.
 */
export function toggleLuauCommentSelection(
  source: string,
  selStart: number,
  selEnd: number,
): CommentToggleResult {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const start = a === 0 ? 0 : source.lastIndexOf('\n', a - 1) + 1;
  const endProbe = b > a && source[b - 1] === '\n' ? b - 1 : b;
  const nextNl = source.indexOf('\n', endProbe);
  const end = nextNl === -1 ? len : nextNl;

  const block = source.slice(start, end);
  const lines = block.split('\n');
  const nonEmptyLines = lines.filter((line) => line.trim().length > 0);
  if (nonEmptyLines.length === 0) {
    return { text: source, selStart: a, selEnd: b };
  }

  const allCommented = nonEmptyLines.every((line) => /^\s*--/.test(line));
  let updatedLines: string[];

  if (allCommented) {
    updatedLines = lines.map((line) => {
      if (line.trim().length === 0) return line;
      return line.replace(/^(\s*)-- ?/, '$1');
    });
  } else {
    let minIndent = Infinity;
    for (const line of nonEmptyLines) {
      const m = line.match(/^\s*/);
      const indentLen = m ? m[0].length : 0;
      if (indentLen < minIndent) minIndent = indentLen;
    }
    if (!Number.isFinite(minIndent)) minIndent = 0;

    updatedLines = lines.map((line) => {
      if (line.trim().length === 0) return line;
      return line.slice(0, minIndent) + '-- ' + line.slice(minIndent);
    });
  }

  const newBlock = updatedLines.join('\n');
  const text = source.slice(0, start) + newBlock + source.slice(end);
  return {
    text,
    selStart: start,
    selEnd: start + newBlock.length,
  };
}

interface LuauToken {
  kind: 'word' | 'delim';
  value: string;
  afterDot: boolean;
}

interface ScanState {
  /** Number of '=' in active long comment (--[=[ ... ]=]), or null if none. */
  longCommentEq: number | null;
  /** Number of '=' in active long string ([=[ ... ]=]), or null if none. */
  longStringEq: number | null;
}

function matchLongOpen(line: string, pos: number): number | null {
  if (line[pos] !== '[') return null;
  let i = pos + 1;
  while (i < line.length && line[i] === '=') i++;
  if (i < line.length && line[i] === '[') {
    return i - pos - 1;
  }
  return null;
}

function findLongClose(line: string, pos: number, eqCount: number): number {
  const close = ']' + '='.repeat(eqCount) + ']';
  return line.indexOf(close, pos);
}

function isIdentStart(ch: string): boolean {
  return (
    (ch >= 'a' && ch <= 'z') ||
    (ch >= 'A' && ch <= 'Z') ||
    ch === '_'
  );
}

function isIdentPart(ch: string): boolean {
  return isIdentStart(ch) || (ch >= '0' && ch <= '9');
}

function scanLineTokens(line: string, state: ScanState): { tokens: LuauToken[]; startedInLong: boolean } {
  const tokens: LuauToken[] = [];
  const startedInLong = state.longCommentEq !== null || state.longStringEq !== null;
  let i = 0;
  let prevDot = false;

  while (i < line.length) {
    if (state.longCommentEq !== null) {
      const closeIdx = findLongClose(line, i, state.longCommentEq);
      if (closeIdx === -1) {
        return { tokens, startedInLong };
      }
      i = closeIdx + state.longCommentEq + 2;
      state.longCommentEq = null;
      prevDot = false;
      continue;
    }

    if (state.longStringEq !== null) {
      const closeIdx = findLongClose(line, i, state.longStringEq);
      if (closeIdx === -1) {
        return { tokens, startedInLong };
      }
      i = closeIdx + state.longStringEq + 2;
      state.longStringEq = null;
      prevDot = false;
      continue;
    }

    const ch = line[i];

    // Whitespace
    if (ch === ' ' || ch === '\t' || ch === '\r' || ch === '\f' || ch === '\v') {
      i++;
      continue;
    }

    // Comments: -- or --[=[ ... ]=]
    if (ch === '-' && line[i + 1] === '-') {
      const eqCount = matchLongOpen(line, i + 2);
      if (eqCount !== null) {
        state.longCommentEq = eqCount;
        i = i + 2 + eqCount + 2;
        continue;
      }
      break;
    }

    // Long string: [=[ ... ]=]
    if (ch === '[') {
      const eqCount = matchLongOpen(line, i);
      if (eqCount !== null) {
        state.longStringEq = eqCount;
        i = i + eqCount + 2;
        prevDot = false;
        continue;
      }
      i++;
      prevDot = false;
      continue;
    }

    // Quoted string literals: '...' or "..."
    if (ch === '"' || ch === "'") {
      const quote = ch;
      i++;
      while (i < line.length) {
        if (line[i] === '\\') {
          i += 2;
          continue;
        }
        if (line[i] === quote) {
          i++;
          break;
        }
        i++;
      }
      prevDot = false;
      continue;
    }

    // Dot (field access)
    if (ch === '.') {
      prevDot = line[i + 1] !== '.';
      i += line[i + 1] === '.' ? 2 : 1;
      continue;
    }

    // Bracket delimiters tracked for indentation
    if (ch === '{' || ch === '}' || ch === '(' || ch === ')') {
      tokens.push({ kind: 'delim', value: ch, afterDot: false });
      prevDot = false;
      i++;
      continue;
    }

    // Identifiers and keywords
    if (isIdentStart(ch)) {
      const wordStart = i;
      i++;
      while (i < line.length && isIdentPart(line[i])) i++;
      tokens.push({
        kind: 'word',
        value: line.slice(wordStart, i),
        afterDot: prevDot,
      });
      prevDot = false;
      continue;
    }

    prevDot = false;
    i++;
  }

  return { tokens, startedInLong };
}

function detectIndentUnit(lines: string[]): string {
  let tabLines = 0;
  let spaceLines = 0;
  for (const line of lines) {
    if (line.length === 0) continue;
    if (line[0] === '\t') {
      tabLines++;
    } else if (line[0] === ' ' && line[1] === ' ') {
      spaceLines++;
    }
  }
  return tabLines > spaceLines ? '\t' : '    ';
}

const WORD_OPENERS = new Set(['function', 'then', 'do', 'repeat']);
const WORD_CLOSERS = new Set(['end', 'until']);
const WORD_MIDDLES = new Set(['else', 'elseif']);

function isCloserToken(tok: LuauToken): boolean {
  if (tok.kind === 'delim') return tok.value === '}' || tok.value === ')';
  if (tok.afterDot) return false;
  return WORD_CLOSERS.has(tok.value) || WORD_MIDDLES.has(tok.value);
}

interface StackEntry {
  kind: 'block' | '{' | '(';
  indented: boolean;
}

function stackIndent(stack: StackEntry[]): number {
  let depth = 0;
  for (const entry of stack) {
    if (entry.indented) depth++;
  }
  return depth;
}

function popMatching(stack: StackEntry[], closeKind: 'block' | '{' | ')' | '}'): void {
  if (stack.length === 0) return;
  const want = closeKind === '}' ? '{' : closeKind === ')' ? '(' : 'block';
  for (let i = stack.length - 1; i >= 0; i--) {
    if (stack[i].kind === want) {
      stack.splice(i, 1);
      return;
    }
  }
  stack.pop();
}

/**
 * Formats a Luau document with automatic block indentation.
 * Detects indent unit ('\t' if tab-indented lines dominate, else '    '),
 * trims trailing whitespace, preserves blank lines without whitespace, and
 * ignores comments and string literals while tracking block depth.
 */
export function formatLuauDocument(source: string): string {
  const lines = source.split(/\r?\n/);
  const indentUnit = detectIndentUnit(lines);
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const stack: StackEntry[] = [];

  const formatted: string[] = [];

  for (const rawLine of lines) {
    const startedInLongString = state.longStringEq !== null;
    const noCr = rawLine.replace(/\r+$/, '');
    const trimmedRight = noCr.replace(/[ \t]+$/, '');
    const { tokens, startedInLong } = scanLineTokens(rawLine, state);

    if (startedInLong) {
      formatted.push(startedInLongString ? noCr : trimmedRight);
      continue;
    }

    const lineContent = state.longStringEq !== null ? noCr.trimStart() : trimmedRight.trim();
    if (lineContent.length === 0) {
      formatted.push('');
      continue;
    }

    // Pop any leading closers before computing this line's indentation level.
    let tokenIdx = 0;
    const lineOpenEntries: StackEntry[] = [];
    while (tokenIdx < tokens.length && isCloserToken(tokens[tokenIdx])) {
      const tok = tokens[tokenIdx];
      if (tok.kind === 'delim') {
        popMatching(stack, tok.value as '}' | ')');
      } else {
        popMatching(stack, 'block');
        if (tok.value === 'else') {
          lineOpenEntries.push({ kind: 'block', indented: false });
          tokenIdx++;
          break;
        }
      }
      tokenIdx++;
    }

    const lineLevel = stackIndent(stack);
    formatted.push(indentUnit.repeat(lineLevel) + lineContent);

    // Apply remaining tokens on this line, collapsing multiple unclosed openers
    // on the same line (such as `foo({`) into a single indent step.
    for (let i = tokenIdx; i < tokens.length; i++) {
      const tok = tokens[i];
      if (tok.kind === 'delim') {
        if (tok.value === '{' || tok.value === '(') {
          lineOpenEntries.push({ kind: tok.value, indented: false });
        } else if (tok.value === '}' || tok.value === ')') {
          const want = tok.value === '}' ? '{' : '(';
          let matched = false;
          for (let j = lineOpenEntries.length - 1; j >= 0; j--) {
            if (lineOpenEntries[j].kind === want) {
              lineOpenEntries.splice(j, 1);
              matched = true;
              break;
            }
          }
          if (!matched) {
            popMatching(stack, tok.value);
          }
        }
      } else if (!tok.afterDot) {
        if (WORD_OPENERS.has(tok.value)) {
          lineOpenEntries.push({ kind: 'block', indented: false });
        } else if (WORD_CLOSERS.has(tok.value)) {
          let matched = false;
          for (let j = lineOpenEntries.length - 1; j >= 0; j--) {
            if (lineOpenEntries[j].kind === 'block') {
              lineOpenEntries.splice(j, 1);
              matched = true;
              break;
            }
          }
          if (!matched) {
            popMatching(stack, 'block');
          }
        } else if (tok.value === 'else') {
          // Inline `else` closes the preceding `then` and opens its own branch.
          let matched = false;
          for (let j = lineOpenEntries.length - 1; j >= 0; j--) {
            if (lineOpenEntries[j].kind === 'block') {
              lineOpenEntries.splice(j, 1);
              matched = true;
              break;
            }
          }
          if (!matched) {
            popMatching(stack, 'block');
          }
          lineOpenEntries.push({ kind: 'block', indented: false });
        } else if (tok.value === 'elseif') {
          let matched = false;
          for (let j = lineOpenEntries.length - 1; j >= 0; j--) {
            if (lineOpenEntries[j].kind === 'block') {
              lineOpenEntries.splice(j, 1);
              matched = true;
              break;
            }
          }
          if (!matched) {
            popMatching(stack, 'block');
          }
        }
      }
    }

    if (lineOpenEntries.length > 0) {
      lineOpenEntries[lineOpenEntries.length - 1].indented = true;
      for (const entry of lineOpenEntries) {
        stack.push(entry);
      }
    }
  }

  return formatted.join('\n');
}

/**
 * Computes the character offsets for a 1-based line number, clamped to
 * [1, lineCount]. endOffset points to the '\n' terminator or source.length.
 */
export function computeGoToLineOffset(source: string, lineNumber: number): GoToLineResult {
  const requested = Number.isFinite(lineNumber) ? Math.trunc(lineNumber) : 1;
  const target = Math.max(1, requested);

  let currentLine = 1;
  let lineStart = 0;

  while (currentLine < target) {
    const nl = source.indexOf('\n', lineStart);
    if (nl === -1) {
      return {
        line: currentLine,
        startOffset: lineStart,
        endOffset: source.length,
      };
    }
    lineStart = nl + 1;
    currentLine++;
  }

  const endNl = source.indexOf('\n', lineStart);
  return {
    line: currentLine,
    startOffset: lineStart,
    endOffset: endNl === -1 ? source.length : endNl,
  };
}

/**
 * Computes clamped character offsets for jumping to a diagnostic in the editor.
 * Prefers `diag.start`/`diag.end` when in range, falling back to the diagnostic line.
 */
export function computeDiagnosticJumpOffset(
  source: string,
  diag: Pick<LuauDiagnostic, 'line' | 'col' | 'start' | 'end'>,
): DiagnosticJumpResult {
  const len = source.length;
  if (Number.isFinite(diag.start) && Number.isFinite(diag.end) && diag.start >= 0 && diag.start <= len) {
    const startOffset = Math.trunc(diag.start);
    const endOffset = Math.max(startOffset, Math.min(len, Math.trunc(diag.end)));
    return {
      line: Math.max(1, Math.trunc(diag.line || 1)),
      col: Math.max(1, Math.trunc(diag.col || 1)),
      startOffset,
      endOffset,
    };
  }
  const lineJump = computeGoToLineOffset(source, diag.line);
  const colOffset = Math.max(0, Math.trunc((diag.col || 1) - 1));
  const startOffset = Math.min(lineJump.endOffset, lineJump.startOffset + colOffset);
  return {
    line: lineJump.line,
    col: colOffset + 1,
    startOffset,
    endOffset: startOffset,
  };
}

/**
 * Formats only the lines spanned by [selStart, selEnd] using full-document
 * block indentation context so nested selections receive accurate indentation.
 */
export function formatLuauSelection(
  source: string,
  selStart: number,
  selEnd: number,
): CommentToggleResult {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const normalized = source.replace(/\r\n/g, '\n');
  const lines = normalized.split('\n');
  const formattedLines = formatLuauDocument(normalized).split('\n');

  const startOffset = a === 0 ? 0 : normalized.lastIndexOf('\n', a - 1) + 1;
  const endProbe = b > a && normalized[b - 1] === '\n' ? b - 1 : b;
  const nextNl = normalized.indexOf('\n', endProbe);
  const endOffset = nextNl === -1 ? normalized.length : nextNl;

  let startLineIdx = 0;
  for (let i = 0; i < startOffset; i++) {
    if (normalized[i] === '\n') startLineIdx++;
  }
  let endLineIdx = startLineIdx;
  for (let i = startOffset; i < endOffset; i++) {
    if (normalized[i] === '\n') endLineIdx++;
  }

  const outLines = lines.slice();
  for (let i = startLineIdx; i <= endLineIdx && i < formattedLines.length; i++) {
    outLines[i] = formattedLines[i];
  }

  const replacedBlock = outLines.slice(startLineIdx, endLineIdx + 1).join('\n');
  const text = outLines.join('\n');
  return {
    text,
    selStart: startOffset,
    selEnd: startOffset + replacedBlock.length,
  };
}

/**
 * Strips comments and string literal bodies from a single Luau line while
 * preserving exact character offsets (replaced with spaces). Tracks multi-line
 * long comments/strings via `state` and preserves `{expr}` inside backtick
 * interpolated strings.
 */
function stripLineCommentsAndStrings(
  line: string,
  state: ScanState,
): { code: string; startedInLong: boolean } {
  const startedInLong = state.longCommentEq !== null || state.longStringEq !== null;
  const out = line.split('');
  const interpStack: number[] = [];
  let i = 0;

  const blankRange = (from: number, to: number): void => {
    for (let k = from; k < to; k++) out[k] = ' ';
  };

  while (i < line.length) {
    if (state.longCommentEq !== null) {
      const closeIdx = findLongClose(line, i, state.longCommentEq);
      if (closeIdx === -1) {
        blankRange(i, line.length);
        return { code: out.join(''), startedInLong };
      }
      const end = closeIdx + state.longCommentEq + 2;
      blankRange(i, end);
      i = end;
      state.longCommentEq = null;
      continue;
    }

    if (state.longStringEq !== null) {
      const closeIdx = findLongClose(line, i, state.longStringEq);
      if (closeIdx === -1) {
        blankRange(i, line.length);
        return { code: out.join(''), startedInLong };
      }
      const end = closeIdx + state.longStringEq + 2;
      blankRange(i, end);
      i = end;
      state.longStringEq = null;
      continue;
    }

    const ch = line[i];

    // Comments: -- or --[=[ ... ]=]
    if (ch === '-' && line[i + 1] === '-') {
      const eqCount = matchLongOpen(line, i + 2);
      if (eqCount !== null) {
        state.longCommentEq = eqCount;
        const start = i;
        i = i + 2 + eqCount + 2;
        blankRange(start, Math.min(i, line.length));
        continue;
      }
      blankRange(i, line.length);
      break;
    }

    // Long string: [=[ ... ]=]
    if (ch === '[') {
      const eqCount = matchLongOpen(line, i);
      if (eqCount !== null) {
        state.longStringEq = eqCount;
        const start = i;
        i = i + eqCount + 2;
        blankRange(start, Math.min(i, line.length));
        continue;
      }
      i++;
      continue;
    }

    // Quoted strings: '...' or "..."
    if (ch === '"' || ch === "'") {
      const start = i;
      const quote = ch;
      i++;
      while (i < line.length) {
        if (line[i] === '\\') {
          i += 2;
          continue;
        }
        if (line[i] === quote) {
          i++;
          break;
        }
        i++;
      }
      blankRange(start, Math.min(i, line.length));
      continue;
    }

    // Backtick interpolated string: `...{expr}...`
    if (ch === '`') {
      const start = i;
      i++;
      let entered = false;
      while (i < line.length) {
        if (line[i] === '\\') {
          i += 2;
          continue;
        }
        if (line[i] === '{') {
          blankRange(start, i + 1);
          interpStack.push(0);
          i++;
          entered = true;
          break;
        }
        if (line[i] === '`') {
          i++;
          break;
        }
        i++;
      }
      if (!entered) {
        blankRange(start, Math.min(i, line.length));
      }
      continue;
    }

    // Nested braces inside backtick interpolation
    if (interpStack.length > 0) {
      const top = interpStack.length - 1;
      if (ch === '{') {
        interpStack[top]++;
        i++;
        continue;
      }
      if (ch === '}') {
        if (interpStack[top] > 0) {
          interpStack[top]--;
          i++;
          continue;
        }
        interpStack.pop();
        const start = i;
        i++;
        let entered = false;
        while (i < line.length) {
          if (line[i] === '\\') {
            i += 2;
            continue;
          }
          if (line[i] === '{') {
            blankRange(start, i + 1);
            interpStack.push(0);
            i++;
            entered = true;
            break;
          }
          if (line[i] === '`') {
            i++;
            break;
          }
          i++;
        }
        if (!entered) {
          blankRange(start, Math.min(i, line.length));
        }
        continue;
      }
    }

    i++;
  }

  return { code: out.join(''), startedInLong };
}

/**
 * Extracts the Luau identifier under `cursorOffset` and locates its declaration
 * (`local function`, `function`, `local <name>`, `type <name>`, or `<name> = function`).
 */
export function findLuauDeclaration(
  source: string,
  cursorOffset: number,
): DeclarationResult | null {
  const len = source.length;
  if (len === 0) return null;
  const pos = clampOffset(cursorOffset, len);

  let start = pos;
  if (start === len || !isIdentPart(source[start])) {
    if (start > 0 && isIdentPart(source[start - 1])) {
      start--;
    } else {
      return null;
    }
  }
  while (start > 0 && isIdentPart(source[start - 1])) start--;
  let end = start;
  while (end < len && isIdentPart(source[end])) end++;
  const symbol = source.slice(start, end);
  if (!symbol || !isIdentStart(symbol[0])) return null;

  const escaped = symbol.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  const patterns = [
    new RegExp(`\\blocal\\s+function\\s+(${escaped})\\b`),
    new RegExp(`\\bfunction\\s+(?:[A-Za-z_][A-Za-z0-9_]*[.:])*(${escaped})\\s*\\(`),
    new RegExp(`\\b(?:export\\s+)?type\\s+(${escaped})\\b`),
    new RegExp(`\\blocal\\s+(${escaped})\\b`),
    new RegExp(`\\b(${escaped})\\s*=\\s*function\\b`),
  ];

  const lines = source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  let lineStartOffset = 0;

  for (let lineIdx = 0; lineIdx < lines.length; lineIdx++) {
    const rawLine = lines[lineIdx];
    const { code: codePart } = stripLineCommentsAndStrings(rawLine, state);
    for (const re of patterns) {
      const m = re.exec(codePart);
      if (m) {
        const symIdx = m.index + m[0].lastIndexOf(symbol);
        const declStart = lineStartOffset + symIdx;
        return {
          symbol,
          line: lineIdx + 1,
          col: symIdx + 1,
          startOffset: declStart,
          endOffset: declStart + symbol.length,
        };
      }
    }
    lineStartOffset += rawLine.length + 1;
  }

  return null;
}

/**
 * Computes 1-based collapsible Luau block fold ranges (`function..end`,
 * `if..end`, `for..end`, `while..end`, `repeat..until`, multi-line `{..}`).
 */
export function findLuauFoldRanges(source: string): FoldRange[] {
  const lines = source.split(/\r?\n/);
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const openStack: Array<{ kind: 'block' | '{'; startLine: number }> = [];
  const ranges: FoldRange[] = [];

  for (let i = 0; i < lines.length; i++) {
    const lineNum = i + 1;
    const { tokens, startedInLong } = scanLineTokens(lines[i], state);
    if (startedInLong) continue;

    for (const tok of tokens) {
      if (tok.kind === 'delim') {
        if (tok.value === '{') {
          openStack.push({ kind: '{', startLine: lineNum });
        } else if (tok.value === '}') {
          for (let j = openStack.length - 1; j >= 0; j--) {
            if (openStack[j].kind === '{') {
              const entry = openStack.splice(j, 1)[0];
              if (lineNum > entry.startLine) {
                ranges.push({ startLine: entry.startLine, endLine: lineNum });
              }
              break;
            }
          }
        }
      } else if (!tok.afterDot) {
        if (WORD_OPENERS.has(tok.value)) {
          openStack.push({ kind: 'block', startLine: lineNum });
        } else if (WORD_CLOSERS.has(tok.value)) {
          for (let j = openStack.length - 1; j >= 0; j--) {
            if (openStack[j].kind === 'block') {
              const entry = openStack.splice(j, 1)[0];
              if (lineNum > entry.startLine) {
                ranges.push({ startLine: entry.startLine, endLine: lineNum });
              }
              break;
            }
          }
        }
      }
    }
  }

  ranges.sort((a, b) => a.startLine - b.startLine || a.endLine - b.endLine);
  return ranges;
}

interface LineBlockSpan {
  a: number;
  b: number;
  blockStart: number;
  blockEnd: number;
  startLine: number;
  endLine: number;
  trailingNewline: boolean;
}

function resolveLineBlockSpan(source: string, selStart: number, selEnd: number): LineBlockSpan {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const blockStart = a === 0 ? 0 : source.lastIndexOf('\n', a - 1) + 1;
  const trailingNewline = b > a && source[b - 1] === '\n';
  const endProbe = trailingNewline ? b - 1 : b;
  const nextNl = source.indexOf('\n', endProbe);
  const blockEnd = nextNl === -1 ? len : nextNl;

  let startLine = 0;
  for (let i = 0; i < blockStart; i++) {
    if (source[i] === '\n') startLine++;
  }
  let endLine = startLine;
  for (let i = blockStart; i < blockEnd; i++) {
    if (source[i] === '\n') endLine++;
  }

  return { a, b, blockStart, blockEnd, startLine, endLine, trailingNewline };
}

function resolveIndentUnit(source: string, options?: IndentSelectionOptions): string {
  if (options?.indentUnit && options.indentUnit.length > 0) {
    return options.indentUnit;
  }
  if (options?.tabSize !== undefined && Number.isFinite(options.tabSize)) {
    return ' '.repeat(Math.max(1, Math.trunc(options.tabSize)));
  }
  return detectIndentUnit(source.split('\n'));
}

function resolveOutdentWidth(options?: IndentSelectionOptions): number {
  if (options?.tabSize !== undefined && Number.isFinite(options.tabSize)) {
    return Math.max(1, Math.trunc(options.tabSize));
  }
  if (options?.indentUnit && options.indentUnit.length > 0 && !options.indentUnit.startsWith('\t')) {
    return options.indentUnit.length;
  }
  return 4;
}

/**
 * Indents a Luau selection or inserts an indent unit at a collapsed caret.
 * Auto-detects tabs vs 4 spaces unless `options.indentUnit` or `options.tabSize`
 * is specified. Preserves exact caret/selection bounds across single-line and
 * multi-line edits while leaving blank lines in multi-line blocks empty.
 */
export function indentLuauSelection(
  source: string,
  selStart: number,
  selEnd: number,
  options?: IndentSelectionOptions,
): TextEditResult {
  const unit = resolveIndentUnit(source, options);
  const span = resolveLineBlockSpan(source, selStart, selEnd);

  if (span.a === span.b) {
    const text = source.slice(0, span.a) + unit + source.slice(span.a);
    const caret = span.a + unit.length;
    return { text, selStart: caret, selEnd: caret };
  }

  const block = source.slice(span.blockStart, span.blockEnd);
  const lines = block.split('\n');
  const multiLine = lines.length > 1;
  let addedFirst = 0;
  let totalAdded = 0;

  const updated = lines.map((line, idx) => {
    if (multiLine && line.length === 0) return line;
    if (idx === 0) addedFirst = unit.length;
    totalAdded += unit.length;
    return unit + line;
  });

  const newBlock = updated.join('\n');
  const text = source.slice(0, span.blockStart) + newBlock + source.slice(span.blockEnd);
  const nextStart = span.a > span.blockStart ? span.a + addedFirst : span.a;
  const nextEnd = span.b + totalAdded;
  return {
    text,
    selStart: clampOffset(nextStart, text.length),
    selEnd: clampOffset(nextEnd, text.length),
  };
}

/**
 * Outdents the current line (when caret is collapsed) or every line spanned by
 * `[selStart, selEnd]`. Removes one leading tab or up to `tabSize` leading
 * spaces per line and preserves caret/selection offsets cleanly.
 */
export function outdentLuauSelection(
  source: string,
  selStart: number,
  selEnd: number,
  options?: IndentSelectionOptions,
): TextEditResult {
  const maxSpaces = resolveOutdentWidth(options);
  const span = resolveLineBlockSpan(source, selStart, selEnd);
  const block = source.slice(span.blockStart, span.blockEnd);
  const lines = block.split('\n');

  const removedPerLine: number[] = [];
  let totalRemoved = 0;

  const updated = lines.map((line) => {
    let removeCount = 0;
    if (line.startsWith('\t')) {
      removeCount = 1;
    } else {
      while (removeCount < maxSpaces && removeCount < line.length && line[removeCount] === ' ') {
        removeCount++;
      }
    }
    removedPerLine.push(removeCount);
    totalRemoved += removeCount;
    return removeCount > 0 ? line.slice(removeCount) : line;
  });

  if (totalRemoved === 0) {
    return { text: source, selStart: span.a, selEnd: span.b };
  }

  const newBlock = updated.join('\n');
  const text = source.slice(0, span.blockStart) + newBlock + source.slice(span.blockEnd);

  const removedFirst = removedPerLine[0] || 0;
  const nextStart =
    span.a <= span.blockStart + removedFirst ? span.blockStart : span.a - removedFirst;

  if (span.a === span.b) {
    const caret = clampOffset(nextStart, text.length);
    return { text, selStart: caret, selEnd: caret };
  }

  let nextEnd: number;
  if (span.trailingNewline) {
    nextEnd = span.b - totalRemoved;
  } else {
    let lastLineStart = span.blockStart;
    for (let i = 0; i < lines.length - 1; i++) {
      lastLineStart += lines[i].length + 1;
    }
    const removedLast = removedPerLine[lines.length - 1] || 0;
    const removedBeforeLast = totalRemoved - removedLast;
    const bInLast = Math.max(0, span.b - lastLineStart);
    const nextBInLast = bInLast <= removedLast ? 0 : bInLast - removedLast;
    nextEnd = lastLineStart - removedBeforeLast + nextBInLast;
  }

  return {
    text,
    selStart: clampOffset(nextStart, text.length),
    selEnd: clampOffset(Math.max(nextStart, nextEnd), text.length),
  };
}

/**
 * Moves the current line (or all lines spanned by `[selStart, selEnd]`) up or
 * down by one line, preserving caret/selection offsets relative to the moved text.
 */
export function moveLuauLines(
  source: string,
  selStart: number,
  selEnd: number,
  direction: 'up' | 'down',
): TextEditResult {
  const span = resolveLineBlockSpan(source, selStart, selEnd);
  const lines = source.split('\n');

  if (direction === 'up') {
    if (span.startLine === 0) {
      return { text: source, selStart: span.a, selEnd: span.b };
    }
    const prevLine = lines[span.startLine - 1];
    const moving = lines.slice(span.startLine, span.endLine + 1);
    const nextLines = [
      ...lines.slice(0, span.startLine - 1),
      ...moving,
      prevLine,
      ...lines.slice(span.endLine + 1),
    ];
    const text = nextLines.join('\n');
    const delta = -(prevLine.length + 1);
    return {
      text,
      selStart: clampOffset(span.a + delta, text.length),
      selEnd: clampOffset(span.b + delta, text.length),
    };
  }

  if (span.endLine >= lines.length - 1) {
    return { text: source, selStart: span.a, selEnd: span.b };
  }
  const nextLine = lines[span.endLine + 1];
  const moving = lines.slice(span.startLine, span.endLine + 1);
  const nextLines = [
    ...lines.slice(0, span.startLine),
    nextLine,
    ...moving,
    ...lines.slice(span.endLine + 2),
  ];
  const text = nextLines.join('\n');
  const delta = nextLine.length + 1;
  return {
    text,
    selStart: clampOffset(span.a + delta, text.length),
    selEnd: clampOffset(span.b + delta, text.length),
  };
}

/**
 * Duplicates the current line (or all lines spanned by `[selStart, selEnd]`)
 * below (`direction = 'down'`, default) or above (`direction = 'up'`), keeping
 * the caret/selection on the duplicated copy.
 */
export function duplicateLuauLines(
  source: string,
  selStart: number,
  selEnd: number,
  direction: 'down' | 'up' = 'down',
): TextEditResult {
  const span = resolveLineBlockSpan(source, selStart, selEnd);
  const block = source.slice(span.blockStart, span.blockEnd);

  if (direction === 'up') {
    const text =
      source.slice(0, span.blockStart) + block + '\n' + source.slice(span.blockStart);
    return {
      text,
      selStart: clampOffset(span.a, text.length),
      selEnd: clampOffset(span.b, text.length),
    };
  }

  const text =
    source.slice(0, span.blockEnd) + '\n' + block + source.slice(span.blockEnd);
  const delta = block.length + 1;
  return {
    text,
    selStart: clampOffset(span.a + delta, text.length),
    selEnd: clampOffset(span.b + delta, text.length),
  };
}
