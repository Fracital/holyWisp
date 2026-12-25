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
    const trimmedRight = rawLine.replace(/[ \t\r]+$/, '');
    const { tokens, startedInLong } = scanLineTokens(rawLine, state);

    if (startedInLong) {
      formatted.push(trimmedRight);
      continue;
    }

    const trimmed = trimmedRight.trim();
    if (trimmed.length === 0) {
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
    formatted.push(indentUnit.repeat(lineLevel) + trimmed);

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
