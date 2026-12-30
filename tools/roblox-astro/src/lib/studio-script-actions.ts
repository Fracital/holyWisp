/* Pure Luau script editor helpers for Roblox Studio 0.751 parity.
 * Used by script menu actions (Comment Selection, Format Document/Selection,
 * Indent/Outdent, Fold Ranges, Go to Line/Declaration, Move/Duplicate Lines,
 * Enter Auto-Indent, and Bracket Matching).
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
  /** When true in `computeLuauEnterIndent`, auto-inserts matching `end`/`until ` for unclosed blocks. */
  autoCloseBlocks?: boolean;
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
  kind: 'word' | 'delim' | 'block-open';
  value: string;
  afterDot: boolean;
}

interface ScanState {
  /** Number of '=' in active long comment (--[=[ ... ]=]), or null if none. */
  longCommentEq: number | null;
  /** Number of '=' in active long string ([=[ ... ]=]), or null if none. */
  longStringEq: number | null;
  /** Active Luau block kinds across lines to distinguish expression `if`, `repeat`, and `declare` blocks. */
  blockKinds?: Array<'stmt-if' | 'stmt-block' | 'expr-if' | 'decl-block' | 'repeat-block'>;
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

function isIdentStartCode(code: number): boolean {
  return (code >= 97 && code <= 122) || (code >= 65 && code <= 90) || code === 95;
}

function isIdentPartCode(code: number): boolean {
  return isIdentStartCode(code) || (code >= 48 && code <= 57);
}

function isIdentStart(ch: string): boolean {
  return ch.length > 0 && isIdentStartCode(ch.charCodeAt(0));
}

function isIdentPart(ch: string): boolean {
  return ch.length > 0 && isIdentPartCode(ch.charCodeAt(0));
}

const LUAU_RESERVED_KEYWORDS = new Set([
  'and',
  'break',
  'do',
  'else',
  'elseif',
  'end',
  'false',
  'for',
  'function',
  'if',
  'in',
  'local',
  'nil',
  'not',
  'or',
  'repeat',
  'return',
  'then',
  'true',
  'until',
  'while',
]);

const EXPR_PREFIX_WORDS = new Set(['return', 'and', 'or', 'not']);

/**
 * Advances past a backslash escape inside a Luau backtick interpolated string.
 * Recognizes valid `\u{HEX}` Unicode scalar escapes so `{HEX}` is not misread
 * as an interpolation `{expr}`, while stopping before stray `{` in malformed
 * `\u{1F {x}` sequences.
 */
function skipLuauBacktickEscape(text: string, pos: number): number {
  if (pos + 2 < text.length && text[pos + 1] === 'u' && text[pos + 2] === '{') {
    let k = pos + 3;
    while (k < text.length) {
      const c = text.charCodeAt(k);
      const isHex =
        (c >= 48 && c <= 57) || (c >= 65 && c <= 70) || (c >= 97 && c <= 102);
      if (!isHex) break;
      k++;
    }
    if (k > pos + 3 && k < text.length && text[k] === '}') {
      return k + 1;
    }
  }
  return pos + 2;
}

function scanLineTokens(line: string, state: ScanState): { tokens: LuauToken[]; startedInLong: boolean } {
  const tokens: LuauToken[] = [];
  const startedInLong = state.longCommentEq !== null || state.longStringEq !== null;
  let interpStack: number[] | null = null;
  const blockKinds = (state.blockKinds ??= []);
  let i = 0;
  let prevDot = false;
  let expectExpr = false;
  let seenDeclare = false;

  const scanBacktickSegment = (): void => {
    while (i < line.length) {
      if (line[i] === '\\') {
        i = skipLuauBacktickEscape(line, i);
        continue;
      }
      if (line[i] === '{') {
        if (interpStack === null) interpStack = [];
        interpStack.push(0);
        i++;
        prevDot = false;
        expectExpr = true;
        return;
      }
      if (line[i] === '`') {
        i++;
        prevDot = false;
        expectExpr = false;
        return;
      }
      i++;
    }
    prevDot = false;
    expectExpr = false;
  };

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
      expectExpr = false;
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
        expectExpr = false;
        continue;
      }
      i++;
      prevDot = false;
      expectExpr = true;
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
      expectExpr = false;
      continue;
    }

    // Backtick interpolated string literals: `...{expr}...`
    if (ch === '`') {
      i++;
      scanBacktickSegment();
      continue;
    }

    // Braces inside backtick interpolation
    if (interpStack !== null && interpStack.length > 0 && (ch === '{' || ch === '}')) {
      const top = interpStack.length - 1;
      if (ch === '{') {
        interpStack[top]++;
        tokens.push({ kind: 'delim', value: '{', afterDot: false });
        prevDot = false;
        expectExpr = true;
        i++;
        continue;
      }
      if (interpStack[top] > 0) {
        interpStack[top]--;
        tokens.push({ kind: 'delim', value: '}', afterDot: false });
        prevDot = false;
        expectExpr = false;
        i++;
        continue;
      }
      interpStack.pop();
      i++;
      scanBacktickSegment();
      continue;
    }

    // Dot (field access), '..' (concat), or '...' (varargs)
    if (ch === '.') {
      if (line[i + 1] === '.') {
        if (line[i + 2] === '.') {
          i += 3;
          prevDot = false;
          expectExpr = false;
        } else {
          i += 2;
          prevDot = false;
          expectExpr = true;
        }
      } else {
        i++;
        prevDot = true;
        expectExpr = false;
      }
      continue;
    }

    // Bracket delimiters tracked for indentation
    if (ch === '{' || ch === '}' || ch === '(' || ch === ')') {
      tokens.push({ kind: 'delim', value: ch, afterDot: false });
      prevDot = false;
      seenDeclare = false;
      expectExpr = ch === '{' || ch === '(';
      i++;
      continue;
    }

    // Identifiers and keywords
    if (isIdentStartCode(line.charCodeAt(i))) {
      const wordStart = i;
      i++;
      while (i < line.length && isIdentPartCode(line.charCodeAt(i))) i++;
      const word = line.slice(wordStart, i);
      const afterDot = prevDot;
      prevDot = false;

      if (!afterDot) {
        const topKind = blockKinds.length > 0 ? blockKinds[blockKinds.length - 1] : null;
        if (word === 'declare' && tokens.length === 0 && !expectExpr) {
          seenDeclare = true;
          expectExpr = false;
          tokens.push({ kind: 'word', value: word, afterDot: false });
          continue;
        }
        if (seenDeclare) {
          if (word === 'function') {
            seenDeclare = false;
            expectExpr = false;
            continue;
          }
          if (word === 'class' || word === 'with') {
            seenDeclare = false;
            blockKinds.push('decl-block');
            expectExpr = false;
            tokens.push({ kind: 'block-open', value: word, afterDot: false });
            continue;
          }
        }
        if (topKind === 'decl-block') {
          if (word === 'function') {
            expectExpr = false;
            continue;
          }
          if (word === 'end') {
            blockKinds.pop();
            expectExpr = false;
            tokens.push({ kind: 'word', value: word, afterDot: false });
            continue;
          }
        }
        if (word === 'if') {
          if (expectExpr) {
            blockKinds.push('expr-if');
            expectExpr = true;
            continue;
          }
          blockKinds.push('stmt-if');
          expectExpr = true;
          tokens.push({ kind: 'word', value: word, afterDot: false });
          continue;
        }
        if (topKind === 'expr-if' && (word === 'then' || word === 'elseif' || word === 'else')) {
          if (word === 'else') {
            blockKinds.pop();
          }
          expectExpr = true;
          continue;
        }
        if (word === 'function' || word === 'do') {
          blockKinds.push('stmt-block');
        } else if (word === 'repeat') {
          blockKinds.push('repeat-block');
        } else if (word === 'until' && topKind === 'repeat-block') {
          blockKinds.pop();
        } else if (word === 'end' && (topKind === 'stmt-if' || topKind === 'stmt-block')) {
          blockKinds.pop();
        }
        expectExpr = EXPR_PREFIX_WORDS.has(word);
      } else {
        seenDeclare = false;
        expectExpr = false;
      }

      tokens.push({
        kind: 'word',
        value: word,
        afterDot,
      });
      continue;
    }

    // Operators and punctuation affecting expression position
    seenDeclare = false;
    if (
      ch === '=' ||
      ch === ',' ||
      ch === '+' ||
      ch === '-' ||
      ch === '*' ||
      ch === '/' ||
      ch === '%' ||
      ch === '^' ||
      ch === '#' ||
      ch === '<' ||
      ch === '>' ||
      ch === '~'
    ) {
      expectExpr = true;
    } else if (ch === ';' || ch === ']') {
      expectExpr = false;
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
  lineId: number;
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
 * Ensures every distinct opening line still represented on `stack` contributes
 * exactly one indent level (so closing `)` of a multi-line `function foo(\n...\n)`
 * promotes the still-open `function` block for the function body that follows).
 */
function reconcileStackIndent(stack: StackEntry[]): void {
  const indentedLines = new Set<number>();
  for (const entry of stack) {
    if (entry.indented) indentedLines.add(entry.lineId);
  }
  for (let i = stack.length - 1; i >= 0; i--) {
    const entry = stack[i];
    if (!indentedLines.has(entry.lineId)) {
      entry.indented = true;
      indentedLines.add(entry.lineId);
    }
  }
}

/**
 * Formats a Luau document with automatic block indentation.
 * Detects indent unit ('\t' if tab-indented lines dominate, else '    '),
 * trims trailing whitespace, preserves blank lines without whitespace, and
 * ignores comments and string literals while tracking block depth.
 */
export function formatLuauDocument(source: string, options?: IndentSelectionOptions): string {
  const lines = source.split(/\r?\n/);
  const indentUnit = options ? resolveIndentUnit(source, options) : detectIndentUnit(lines);
  const state: ScanState = { longCommentEq: null, longStringEq: null, blockKinds: [] };
  const stack: StackEntry[] = [];

  const formatted: string[] = [];

  for (let lineIdx = 0; lineIdx < lines.length; lineIdx++) {
    const rawLine = lines[lineIdx];
    const startedInLongString = state.longStringEq !== null;
    const noCr = rawLine.replace(/\r+$/, '');
    const trimmedRight = noCr.replace(/[ \t]+$/, '');
    if (lineIdx === 0 && noCr.startsWith('#!')) {
      formatted.push(trimmedRight);
      continue;
    }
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
          lineOpenEntries.push({ kind: 'block', indented: false, lineId: lineIdx });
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
      if (tok.kind === 'block-open') {
        lineOpenEntries.push({ kind: 'block', indented: false, lineId: lineIdx });
      } else if (tok.kind === 'delim') {
        if (tok.value === '{' || tok.value === '(') {
          lineOpenEntries.push({ kind: tok.value, indented: false, lineId: lineIdx });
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
          lineOpenEntries.push({ kind: 'block', indented: false, lineId: lineIdx });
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
          lineOpenEntries.push({ kind: 'block', indented: false, lineId: lineIdx });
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

    reconcileStackIndent(stack);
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
  let endOffset = endNl === -1 ? source.length : endNl;
  if (endOffset > lineStart && source[endOffset - 1] === '\r') {
    endOffset--;
  }
  return {
    line: currentLine,
    startOffset: lineStart,
    endOffset,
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
  if (Number.isFinite(diag.start) && diag.start >= 0 && diag.start <= len) {
    const startOffset = Math.trunc(diag.start);
    const rawEnd = Number.isFinite(diag.end) ? Math.trunc(diag.end) : startOffset;
    const endOffset = Math.max(startOffset, Math.min(len, rawEnd));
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
    col: startOffset - lineJump.startOffset + 1,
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
  options?: IndentSelectionOptions,
): CommentToggleResult {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const normalized = source.replace(/\r\n/g, '\n');
  const normA = source.slice(0, a).replace(/\r\n/g, '\n').length;
  const normB = source.slice(0, b).replace(/\r\n/g, '\n').length;
  const lines = normalized.split('\n');
  const formattedLines = formatLuauDocument(normalized, options).split('\n');

  const startOffset = normA === 0 ? 0 : normalized.lastIndexOf('\n', normA - 1) + 1;
  const endProbe = normB > normA && normalized[normB - 1] === '\n' ? normB - 1 : normB;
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
  if (!startedInLong) {
    let mayHaveCommentOrString = false;
    for (let k = 0; k < line.length; k++) {
      const c = line.charCodeAt(k);
      // '-' (45), '"' (34), "'" (39), '`' (96), '[' (91)
      if (c === 45 || c === 34 || c === 39 || c === 96 || c === 91) {
        mayHaveCommentOrString = true;
        break;
      }
    }
    if (!mayHaveCommentOrString) {
      return { code: line, startedInLong: false };
    }
  }

  let out: string[] | null = null;
  const interpStack: number[] = [];
  let i = 0;

  const blankRange = (from: number, to: number): void => {
    if (from >= to) return;
    if (out === null) out = line.split('');
    for (let k = from; k < to; k++) out[k] = ' ';
  };

  while (i < line.length) {
    if (state.longCommentEq !== null) {
      const closeIdx = findLongClose(line, i, state.longCommentEq);
      if (closeIdx === -1) {
        blankRange(i, line.length);
        return { code: out ? out.join('') : line, startedInLong };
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
        return { code: out ? out.join('') : line, startedInLong };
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
          i = skipLuauBacktickEscape(line, i);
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
            i = skipLuauBacktickEscape(line, i);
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

  return { code: out ? out.join('') : line, startedInLong };
}

function findIdentInBindingList(segment: string, baseOffset: number, symbol: string): number | null {
  let i = 0;
  const len = segment.length;
  while (i < len) {
    while (i < len && (segment[i] === ' ' || segment[i] === '\t')) i++;
    if (i >= len) break;
    if (isIdentStart(segment[i])) {
      const identStart = i;
      i++;
      while (i < len && isIdentPart(segment[i])) i++;
      if (segment.slice(identStart, i) === symbol) {
        return baseOffset + identStart;
      }
    }
    let paren = 0;
    let brace = 0;
    let bracket = 0;
    let angle = 0;
    while (i < len) {
      const ch = segment[i];
      if (ch === '(') paren++;
      else if (ch === ')' && paren > 0) paren--;
      else if (ch === '{') brace++;
      else if (ch === '}' && brace > 0) brace--;
      else if (ch === '[') bracket++;
      else if (ch === ']' && bracket > 0) bracket--;
      else if (ch === '<') angle++;
      else if (ch === '>' && angle > 0) angle--;
      else if (ch === ',' && paren === 0 && brace === 0 && bracket === 0 && angle === 0) {
        i++;
        break;
      }
      i++;
    }
  }
  return null;
}

function findMatchingParen(text: string, openIdx: number): number {
  let depth = 0;
  for (let i = openIdx; i < text.length; i++) {
    if (text[i] === '(') depth++;
    else if (text[i] === ')') {
      depth--;
      if (depth === 0) return i;
    }
  }
  return text.length;
}

function findTopLevelDelimiter(text: string, startIdx: number, stopChars: string): number {
  let paren = 0;
  let brace = 0;
  let bracket = 0;
  let angle = 0;
  for (let i = startIdx; i < text.length; i++) {
    const ch = text[i];
    if (ch === '(') paren++;
    else if (ch === ')' && paren > 0) paren--;
    else if (ch === '{') brace++;
    else if (ch === '}' && brace > 0) brace--;
    else if (ch === '[') bracket++;
    else if (ch === ']' && bracket > 0) bracket--;
    else if (ch === '<') angle++;
    else if (ch === '>' && angle > 0) angle--;
    else if (paren === 0 && brace === 0 && bracket === 0 && angle === 0 && stopChars.includes(ch)) {
      return i;
    }
  }
  return text.length;
}

/**
 * Extracts the Luau identifier under `cursorOffset` and locates its declaration
 * (`local function`, `function`, `type`/`export type`, `local <names>`,
 * `<name> = function`, `for` loop bindings, or function parameters).
 * Prefers the nearest declaration at or before the cursor line, falling back
 * to the first declaration in the document for forward references.
 */
export function findLuauDeclaration(
  source: string,
  cursorOffset: number,
): DeclarationResult | null {
  const len = source.length;
  if (len === 0) return null;
  const pos = clampOffset(cursorOffset, len);

  const word = selectLuauWordAtOffset(source, pos);
  if (!word || !isIdentStart(word.text[0]) || LUAU_RESERVED_KEYWORDS.has(word.text)) return null;
  const start = word.startOffset;
  const symbol = word.text;

  let cursorLineIdx = 0;
  for (let i = 0; i < pos; i++) {
    if (source[i] === '\n') cursorLineIdx++;
  }

  const escaped = symbol.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  const primaryPatterns: Array<{ re: RegExp; prefixGroup: number }> = [
    { re: new RegExp(`(\\blocal\\s+function\\s+)(${escaped})\\b`, 'g'), prefixGroup: 1 },
    {
      re: new RegExp(
        `(\\bfunction\\s+(?:[A-Za-z_][A-Za-z0-9_]*[.:])*)(${escaped})\\s*(?:<[^()]*>\\s*)?\\(`,
        'g',
      ),
      prefixGroup: 1,
    },
    {
      re: new RegExp(`(\\b(?:export\\s+)?type\\s+)(${escaped})\\b(?:\\s*<[^>]*>)?\\s*=`, 'g'),
      prefixGroup: 1,
    },
    {
      re: new RegExp(`(\\bdeclare\\s+(?:extern\\s+type|class)\\s+)(${escaped})\\b`, 'g'),
      prefixGroup: 1,
    },
    {
      re: new RegExp(`(\\bdeclare\\s+function\\s+)(${escaped})\\s*(?:<[^()]*>\\s*)?\\(`, 'g'),
      prefixGroup: 1,
    },
    { re: new RegExp(`(\\bdeclare\\s+)(${escaped})\\s*:`, 'g'), prefixGroup: 1 },
    { re: new RegExp(`()\\b(${escaped})\\s*=\\s*function\\b`, 'g'), prefixGroup: 1 },
  ];

  const localStmtRe = /\blocal\s+(?!function\b)/g;
  const forStmtRe = /\bfor\s+/g;
  const funcParamRe = /\bfunction\b[^(]*\(/g;

  const lines = source.split('\n');
  const stripState: ScanState = { longCommentEq: null, longStringEq: null };
  const tokState: ScanState = { longCommentEq: null, longStringEq: null, blockKinds: [] };
  let lineStartOffset = 0;
  let scopeDepth = 0;
  let inFuncParams: { parenDepth: number; bodyDepth: number } | null = null;

  const activeDecls: Array<{ cand: DeclarationResult; depth: number }> = [];
  let firstOverall: DeclarationResult | null = null;

  const pruneScopes = (depth: number): void => {
    while (activeDecls.length > 0 && activeDecls[activeDecls.length - 1].depth > depth) {
      activeDecls.pop();
    }
  };

  const recordCandidate = (lineIdx: number, symIdx: number, declDepth: number): void => {
    const declStart = lineStartOffset + symIdx;
    const cand: DeclarationResult = {
      symbol,
      line: lineIdx + 1,
      col: symIdx + 1,
      startOffset: declStart,
      endOffset: declStart + symbol.length,
    };
    if (!firstOverall) firstOverall = cand;
    if (lineIdx <= cursorLineIdx) {
      activeDecls.push({ cand, depth: declDepth });
    }
  };

  for (let lineIdx = 0; lineIdx < lines.length; lineIdx++) {
    const rawLine = lines[lineIdx];
    if (lineIdx === 0 && rawLine.startsWith('#!')) {
      lineStartOffset += rawLine.length + 1;
      continue;
    }
    const { code: codePart } = stripLineCommentsAndStrings(rawLine, stripState);
    const { tokens } = scanLineTokens(rawLine, tokState);

    // Apply leading block closers (`end`, `until`, `else`, `elseif`) before
    // recording declarations on this line so closed branches pop their locals.
    let tokIdx = 0;
    let openedByLeadingElse = false;
    while (tokIdx < tokens.length) {
      const tok = tokens[tokIdx];
      if (tok.kind === 'word' && !tok.afterDot) {
        if (WORD_CLOSERS.has(tok.value)) {
          scopeDepth = Math.max(0, scopeDepth - 1);
          // In Luau, locals declared inside `repeat ... until <cond>` remain in
          // scope throughout `<cond>` on the `until` line itself.
          if (tok.value === 'until' ? lineIdx < cursorLineIdx : lineIdx <= cursorLineIdx) {
            pruneScopes(scopeDepth);
          }
          tokIdx++;
          continue;
        }
        if (tok.value === 'else' || tok.value === 'elseif') {
          scopeDepth = Math.max(0, scopeDepth - 1);
          if (lineIdx <= cursorLineIdx) pruneScopes(scopeDepth);
          if (tok.value === 'else') {
            openedByLeadingElse = true;
            tokIdx++;
            break;
          }
          tokIdx++;
          continue;
        }
      }
      break;
    }

    const declDepth = scopeDepth;
    let foundOnLine = false;
    const mayContainSymbol = codePart.includes(symbol);

    // Continue multi-line function parameter list opened on an earlier line.
    if (inFuncParams !== null) {
      let depth = inFuncParams.parenDepth;
      let closeIdx = codePart.length;
      for (let k = 0; k < codePart.length; k++) {
        if (codePart[k] === '(') depth++;
        else if (codePart[k] === ')') {
          depth--;
          if (depth === 0) {
            closeIdx = k;
            break;
          }
        }
      }
      if (mayContainSymbol) {
        const hit = findIdentInBindingList(codePart.slice(0, closeIdx), 0, symbol);
        if (hit !== null) {
          recordCandidate(lineIdx, hit, inFuncParams.bodyDepth);
          foundOnLine = true;
        }
      }
      if (depth <= 0) {
        inFuncParams = null;
      } else {
        inFuncParams.parenDepth = depth;
      }
    }

    if (mayContainSymbol && !foundOnLine) {
      for (const { re, prefixGroup } of primaryPatterns) {
        re.lastIndex = 0;
        const m = re.exec(codePart);
        if (m) {
          const symIdx = m.index + m[prefixGroup].length;
          recordCandidate(lineIdx, symIdx, declDepth);
          foundOnLine = true;
          break;
        }
      }
    }

    if (mayContainSymbol && !foundOnLine && codePart.includes('local')) {
      localStmtRe.lastIndex = 0;
      let lm: RegExpExecArray | null;
      while ((lm = localStmtRe.exec(codePart)) !== null) {
        const listStart = lm.index + lm[0].length;
        const listEnd = findTopLevelDelimiter(codePart, listStart, '=;');
        const hit = findIdentInBindingList(codePart.slice(listStart, listEnd), listStart, symbol);
        if (hit !== null) {
          // Luau defers a `local` binding until after its `=` RHS initializer:
          // if the cursor is on the RHS of `local x = x`, keep the outer binding.
          const isRhsOfSameLine =
            lineIdx === cursorLineIdx &&
            listEnd < codePart.length &&
            codePart[listEnd] === '=' &&
            start > lineStartOffset + listEnd;
          if (!isRhsOfSameLine) {
            recordCandidate(lineIdx, hit, declDepth);
            foundOnLine = true;
            break;
          }
        }
      }
    }

    if (mayContainSymbol && !foundOnLine && codePart.includes('for')) {
      forStmtRe.lastIndex = 0;
      let fm: RegExpExecArray | null;
      while ((fm = forStmtRe.exec(codePart)) !== null) {
        const listStart = fm.index + fm[0].length;
        const eqIdx = findTopLevelDelimiter(codePart, listStart, '=;');
        const inMatch = /\bin\b/.exec(codePart.slice(listStart, eqIdx));
        const listEnd = inMatch ? listStart + inMatch.index : eqIdx;
        const hit = findIdentInBindingList(codePart.slice(listStart, listEnd), listStart, symbol);
        if (hit !== null) {
          recordCandidate(lineIdx, hit, declDepth + 1);
          foundOnLine = true;
          break;
        }
      }
    }

    if (codePart.includes('function')) {
      funcParamRe.lastIndex = 0;
      let pm: RegExpExecArray | null;
      while ((pm = funcParamRe.exec(codePart)) !== null) {
        const openIdx = pm.index + pm[0].length - 1;
        const closeIdx = findMatchingParen(codePart, openIdx);
        const paramStart = openIdx + 1;
        if (mayContainSymbol && !foundOnLine) {
          const hit = findIdentInBindingList(
            codePart.slice(paramStart, closeIdx),
            paramStart,
            symbol,
          );
          if (hit !== null) {
            recordCandidate(lineIdx, hit, declDepth + 1);
            foundOnLine = true;
          }
        }
        if (closeIdx === codePart.length) {
          let depth = 0;
          for (let k = openIdx; k < codePart.length; k++) {
            if (codePart[k] === '(') depth++;
            else if (codePart[k] === ')') depth--;
          }
          if (depth > 0) {
            inFuncParams = { parenDepth: depth, bodyDepth: declDepth + 1 };
          }
        }
      }
    }

    if (openedByLeadingElse) {
      scopeDepth++;
    }
    for (let i = tokIdx; i < tokens.length; i++) {
      const tok = tokens[i];
      if (tok.kind === 'block-open') {
        scopeDepth++;
      } else if (tok.kind === 'word' && !tok.afterDot) {
        if (WORD_OPENERS.has(tok.value)) {
          scopeDepth++;
        } else if (WORD_CLOSERS.has(tok.value)) {
          scopeDepth = Math.max(0, scopeDepth - 1);
          if (lineIdx < cursorLineIdx) pruneScopes(scopeDepth);
        } else if (tok.value === 'else') {
          scopeDepth = Math.max(0, scopeDepth - 1);
          if (lineIdx < cursorLineIdx) pruneScopes(scopeDepth);
          scopeDepth++;
        } else if (tok.value === 'elseif') {
          scopeDepth = Math.max(0, scopeDepth - 1);
          if (lineIdx < cursorLineIdx) pruneScopes(scopeDepth);
        }
      }
    }

    lineStartOffset += rawLine.length + 1;
  }

  return activeDecls.length > 0 ? activeDecls[activeDecls.length - 1].cand : firstOverall;
}

/**
 * Computes 1-based collapsible Luau block fold ranges (`function..end`,
 * `if..end`, `for..end`, `while..end`, `repeat..until`, multi-line `{..}`,
 * multi-line `--[[..]]` block comments, multi-line `[[..]]` long strings,
 * and `--#region` / `--#endregion` custom regions).
 */
export function findLuauFoldRanges(source: string): FoldRange[] {
  const lines = source.split(/\r?\n/);
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const openStack: Array<{ kind: 'block' | '{'; startLine: number }> = [];
  const regionStack: number[] = [];
  const ranges: FoldRange[] = [];
  let longCommentStart: number | null = null;
  let longStringStart: number | null = null;

  for (let i = 0; i < lines.length; i++) {
    const lineNum = i + 1;
    const rawLine = lines[i];
    if (i === 0 && rawLine.startsWith('#!')) continue;
    const wasInComment = state.longCommentEq !== null;
    const wasInString = state.longStringEq !== null;

    if (!wasInComment && !wasInString) {
      if (/^\s*--\s*#region(?:\b|$)/i.test(rawLine)) {
        regionStack.push(lineNum);
      } else if (/^\s*--\s*#endregion(?:\b|$)/i.test(rawLine) && regionStack.length > 0) {
        const startLine = regionStack.pop()!;
        if (lineNum > startLine) {
          ranges.push({ startLine, endLine: lineNum });
        }
      }
    }

    const { tokens } = scanLineTokens(rawLine, state);

    if (!wasInComment && state.longCommentEq !== null) {
      longCommentStart = lineNum;
    } else if (wasInComment && state.longCommentEq === null && longCommentStart !== null) {
      if (lineNum > longCommentStart) {
        ranges.push({ startLine: longCommentStart, endLine: lineNum });
      }
      longCommentStart = null;
    }

    if (!wasInString && state.longStringEq !== null) {
      longStringStart = lineNum;
    } else if (wasInString && state.longStringEq === null && longStringStart !== null) {
      if (lineNum > longStringStart) {
        ranges.push({ startLine: longStringStart, endLine: lineNum });
      }
      longStringStart = null;
    }

    for (const tok of tokens) {
      if (tok.kind === 'block-open') {
        openStack.push({ kind: 'block', startLine: lineNum });
      } else if (tok.kind === 'delim') {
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
    if (multiLine && (line.length === 0 || line === '\r')) return line;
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
    let cols = 0;
    while (removeCount < line.length && cols < maxSpaces) {
      const ch = line[removeCount];
      if (ch === '\t') {
        removeCount++;
        cols += maxSpaces - (cols % maxSpaces);
        break;
      }
      if (ch === ' ') {
        removeCount++;
        cols++;
        continue;
      }
      break;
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
  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const lines = eol === '\r\n' ? source.split('\r\n') : source.split('\n');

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
    const text = nextLines.join(eol);
    const delta = -(prevLine.length + eol.length);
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
  const text = nextLines.join(eol);
  const delta = nextLine.length + eol.length;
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
  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const rawBlock = source.slice(span.blockStart, span.blockEnd);
  const cleanBlock = eol === '\r\n' && rawBlock.endsWith('\r') ? rawBlock.slice(0, -1) : rawBlock;

  if (direction === 'up') {
    const text =
      source.slice(0, span.blockStart) + cleanBlock + eol + source.slice(span.blockStart);
    return {
      text,
      selStart: clampOffset(span.a, text.length),
      selEnd: clampOffset(span.b, text.length),
    };
  }

  let text: string;
  if (eol === '\r\n' && span.blockEnd < source.length && source[span.blockEnd] === '\n') {
    text =
      source.slice(0, span.blockEnd + 1) +
      cleanBlock +
      eol +
      source.slice(span.blockEnd + 1);
  } else {
    text = source.slice(0, span.blockEnd) + eol + cleanBlock + source.slice(span.blockEnd);
  }
  const delta = cleanBlock.length + eol.length;
  return {
    text,
    selStart: clampOffset(span.a + delta, text.length),
    selEnd: clampOffset(span.b + delta, text.length),
  };
}

export const duplicateLine = duplicateLuauLines;

function findEnclosingLuauBlockComment(
  source: string,
  pos: number,
): { start: number; openLen: number; closeIdx: number; closeLen: number } | null {
  let i = 0;
  const len = source.length;
  while (i < len) {
    const ch = source[i];
    // Single-line or long comment
    if (ch === '-' && source[i + 1] === '-') {
      const eqCount = matchLongOpen(source, i + 2);
      if (eqCount !== null) {
        const openLen = 4 + eqCount;
        const closeLen = 2 + eqCount;
        const closeIdx = findLongClose(source, i + openLen, eqCount);
        if (closeIdx === -1) return null;
        if (pos >= i && pos <= closeIdx + closeLen) {
          return { start: i, openLen, closeIdx, closeLen };
        }
        i = closeIdx + closeLen;
        continue;
      }
      const nl = source.indexOf('\n', i + 2);
      if (nl === -1) break;
      i = nl + 1;
      continue;
    }
    // Long string
    if (ch === '[') {
      const eqCount = matchLongOpen(source, i);
      if (eqCount !== null) {
        const closeIdx = findLongClose(source, i + 2 + eqCount, eqCount);
        if (closeIdx === -1) break;
        i = closeIdx + 2 + eqCount;
        continue;
      }
      i++;
      continue;
    }
    // Quoted string
    if (ch === '"' || ch === "'") {
      const quote = ch;
      i++;
      while (i < len && source[i] !== '\n') {
        if (source[i] === '\\') {
          i = interpDepth === 0 ? skipLuauBacktickEscape(source, i) : i + 2;
          continue;
        }
        if (source[i] === quote) {
          i++;
          break;
        }
        i++;
      }
      continue;
    }
    // Backtick interpolated string (skip literal text)
    if (ch === '`') {
      i++;
      let interpDepth = 0;
      while (i < len && source[i] !== '\n') {
        if (source[i] === '\\') {
          i = interpDepth === 0 ? skipLuauBacktickEscape(source, i) : i + 2;
          continue;
        }
        if (interpDepth === 0) {
          if (source[i] === '{') {
            interpDepth = 1;
            i++;
            continue;
          }
          if (source[i] === '`') {
            i++;
            break;
          }
        } else {
          if (source[i] === '{') interpDepth++;
          else if (source[i] === '}') interpDepth--;
        }
        i++;
      }
      continue;
    }
    i++;
  }
  return null;
}

/**
 * Toggles a Luau multi-line block comment (`--[[ ... ]]` / `--[=[ ... ]=]`)
 * around `[selStart, selEnd]`. When the selection (or enclosing block comment
 * around a collapsed caret) is already wrapped in `--[=*[ ... ]=*]`, removes
 * the matching delimiters. When wrapping text that contains `]]`, automatically
 * selects the shortest safe `=` level (`--[=[ ... ]=]`, `--[==[ ... ]==]`, ...).
 */
export function toggleLuauBlockComment(
  source: string,
  selStart: number,
  selEnd: number,
): CommentToggleResult {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  // Check if the selection itself is wrapped in `--[=*[ ... ]=*]`.
  if (b > a) {
    const selected = source.slice(a, b);
    const openMatch = /^(\s*)--\[(=*)\[/.exec(selected);
    if (openMatch) {
      const leadWs = openMatch[1];
      const eq = openMatch[2];
      const openDelim = `--[${eq}[`;
      const closeDelim = `]${eq}]`;
      const tailMatch = new RegExp(`\\]${eq}\\](\\s*)$`).exec(selected);
      if (tailMatch && leadWs.length + openDelim.length + closeDelim.length + tailMatch[1].length <= selected.length) {
        const innerStart = leadWs.length + openDelim.length;
        const innerEnd = selected.length - closeDelim.length - tailMatch[1].length;
        const inner = selected.slice(innerStart, innerEnd);
        const unwrapped = leadWs + inner + tailMatch[1];
        const text = source.slice(0, a) + unwrapped + source.slice(b);
        return {
          text,
          selStart: a + leadWs.length,
          selEnd: a + leadWs.length + inner.length,
        };
      }
    }
  } else {
    // Collapsed caret: check if caret is inside a real (non-string) `--[=*[ ... ]=*]`.
    const enclosing = findEnclosingLuauBlockComment(source, a);
    if (enclosing) {
      const innerStart = enclosing.start + enclosing.openLen;
      const inner = source.slice(innerStart, enclosing.closeIdx);
      const text =
        source.slice(0, enclosing.start) +
        inner +
        source.slice(enclosing.closeIdx + enclosing.closeLen);
      const nextCaret = clampOffset(a - enclosing.openLen, enclosing.start + inner.length);
      return {
        text,
        selStart: Math.max(enclosing.start, nextCaret),
        selEnd: Math.max(enclosing.start, nextCaret),
      };
    }
    // Not inside a block comment: insert empty `--[[  ]]` with caret in the middle.
    const inserted = '--[[  ]]';
    const text = source.slice(0, a) + inserted + source.slice(a);
    const caret = a + 5;
    return { text, selStart: caret, selEnd: caret };
  }

  // Wrap selection with the shortest safe `--[=*[ ... ]=*]` delimiter.
  const inner = source.slice(a, b);
  let eqCount = 0;
  while (
    inner.includes(']' + '='.repeat(eqCount) + ']') ||
    inner.endsWith(']' + '='.repeat(eqCount))
  ) {
    eqCount++;
  }
  const eq = '='.repeat(eqCount);
  const openDelim = `--[${eq}[`;
  const closeDelim = `]${eq}]`;
  const wrapped = openDelim + inner + closeDelim;
  const text = source.slice(0, a) + wrapped + source.slice(b);
  return {
    text,
    selStart: a,
    selEnd: a + wrapped.length,
  };
}

export interface SortLinesOptions {
  /** Case-insensitive alphabetical comparison (default true, matching Studio/VS Code). */
  caseInsensitive?: boolean;
}

/**
 * Sorts the lines spanned by `[selStart, selEnd]` in ascending (`'asc'`) or
 * descending (`'desc'`) order, preserving `\r\n` vs `\n` line endings.
 */
export function sortLuauSelectedLines(
  source: string,
  selStart: number,
  selEnd: number,
  direction: 'asc' | 'desc' = 'asc',
  options?: SortLinesOptions,
): TextEditResult {
  const span = resolveLineBlockSpan(source, selStart, selEnd);
  if (span.startLine === span.endLine) {
    return { text: source, selStart: span.a, selEnd: span.b };
  }

  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const rawBlock = source.slice(span.blockStart, span.blockEnd);
  const trailingCr = eol === '\r\n' && rawBlock.endsWith('\r');
  const cleanBlock = trailingCr ? rawBlock.slice(0, -1) : rawBlock;
  const lines = eol === '\r\n' ? cleanBlock.split('\r\n') : cleanBlock.split('\n');

  const caseInsensitive = options?.caseInsensitive !== false;
  const dir = direction === 'desc' ? -1 : 1;

  const sorted = lines
    .map((line, idx) => ({
      line,
      key: caseInsensitive ? line.toLowerCase() : line,
      idx,
    }))
    .sort((a, b) => {
      if (a.key < b.key) return -1 * dir;
      if (a.key > b.key) return 1 * dir;
      if (a.line < b.line) return -1 * dir;
      if (a.line > b.line) return 1 * dir;
      return a.idx - b.idx;
    })
    .map((item) => item.line);

  const newBlock = sorted.join(eol) + (trailingCr ? '\r' : '');
  const text = source.slice(0, span.blockStart) + newBlock + source.slice(span.blockEnd);
  const nextEnd = span.blockStart + newBlock.length - (trailingCr ? 1 : 0);
  return {
    text,
    selStart: span.blockStart,
    selEnd: clampOffset(nextEnd, text.length),
  };
}

export const sortSelectedLines = sortLuauSelectedLines;

/**
 * Joins the current line with the next line (when collapsed/single-line) or
 * joins all lines spanned by `[selStart, selEnd]` into a single line,
 * collapsing intervening line breaks + leading whitespace into a single space.
 */
export function joinLuauLines(
  source: string,
  selStart: number,
  selEnd: number,
): TextEditResult {
  const span = resolveLineBlockSpan(source, selStart, selEnd);
  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const lines = eol === '\r\n' ? source.split('\r\n') : source.split('\n');

  const startLine = span.startLine;
  const endLine =
    span.startLine === span.endLine
      ? Math.min(lines.length - 1, span.endLine + 1)
      : span.endLine;

  if (startLine >= endLine) {
    return { text: source, selStart: span.a, selEnd: span.b };
  }

  let joined = lines[startLine].replace(/[ \t]+$/, '');
  const isLineComment = /^\s*--(?!\[=*\[)/.test(joined);
  for (let i = startLine + 1; i <= endLine; i++) {
    let nextTrimmed = lines[i].trim();
    if (nextTrimmed.length === 0) continue;
    if (isLineComment) {
      nextTrimmed = nextTrimmed.replace(/^--(?!\[=*\[)[ \t]*/, '');
      if (nextTrimmed.length === 0) continue;
    }
    if (joined.length === 0) {
      joined = lines[i].replace(/[ \t]+$/, '');
    } else {
      joined += ' ' + nextTrimmed;
    }
  }

  const nextLines = [
    ...lines.slice(0, startLine),
    joined,
    ...lines.slice(endLine + 1),
  ];
  const text = nextLines.join(eol);
  const joinEnd = span.blockStart + joined.length;
  return {
    text,
    selStart: clampOffset(span.blockStart, text.length),
    selEnd: clampOffset(joinEnd, text.length),
  };
}

/**
 * Trims trailing spaces and tabs from every line outside multi-line Luau
 * long strings (`[[ ... ]]` / `[=[ ... ]=]`), preserving line endings.
 */
export function trimLuauTrailingWhitespace(source: string): string {
  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const lines = eol === '\r\n' ? source.split('\r\n') : source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null, blockKinds: [] };
  const out: string[] = [];

  for (const line of lines) {
    const startedInLongString = state.longStringEq !== null;
    scanLineTokens(line, state);
    const endsInLongString = state.longStringEq !== null;
    if (startedInLongString || endsInLongString) {
      out.push(line);
    } else {
      out.push(line.replace(/[ \t]+$/, ''));
    }
  }

  return out.join(eol);
}

/**
 * Converts leading indentation across a Luau document between `'spaces'` and
 * `'tabs'` (using `tabSize`, default 4), leaving lines inside multi-line
 * `[[ ... ]]` long strings untouched and preserving `\r\n` vs `\n`.
 */
export function convertLuauIndentation(
  source: string,
  to: 'spaces' | 'tabs',
  tabSize = 4,
): string {
  const width = Number.isFinite(tabSize) ? Math.max(1, Math.trunc(tabSize)) : 4;
  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const lines = eol === '\r\n' ? source.split('\r\n') : source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null, blockKinds: [] };
  const out: string[] = [];

  for (const line of lines) {
    const startedInLongString = state.longStringEq !== null;
    scanLineTokens(line, state);
    if (startedInLongString) {
      out.push(line);
      continue;
    }
    const m = line.match(/^[ \t]+/);
    if (!m) {
      out.push(line);
      continue;
    }
    const lead = m[0];
    const rest = line.slice(lead.length);
    let cols = 0;
    for (let i = 0; i < lead.length; i++) {
      if (lead[i] === '\t') {
        cols += width - (cols % width);
      } else {
        cols += 1;
      }
    }
    const converted =
      to === 'spaces'
        ? ' '.repeat(cols)
        : '\t'.repeat(Math.floor(cols / width)) + ' '.repeat(cols % width);
    out.push(converted + rest);
  }

  return out.join(eol);
}

export interface LuauLineCol {
  line: number;
  col: number;
}

/**
 * Converts a 0-based character offset into 1-based `{ line, col }` coordinates,
 * clamped to `[0, source.length]`.
 */
export function offsetToLuauLineCol(source: string, offset: number): LuauLineCol {
  const pos = clampOffset(offset, source.length);
  let line = 1;
  let lineStart = 0;
  for (let i = 0; i < pos; i++) {
    if (source.charCodeAt(i) === 10) {
      line++;
      lineStart = i + 1;
    }
  }
  return { line, col: pos - lineStart + 1 };
}

/**
 * Converts 1-based `{ line, col }` coordinates into a clamped 0-based character
 * offset, respecting `\r\n` line endings (never landing after `\r`).
 */
export function luauLineColToOffset(source: string, line: number, col: number): number {
  const lineInfo = computeGoToLineOffset(source, line);
  const colOffset = Number.isFinite(col) ? Math.max(0, Math.trunc(col) - 1) : 0;
  return Math.min(lineInfo.endOffset, lineInfo.startOffset + colOffset);
}

export interface SymbolOccurrence {
  symbol: string;
  line: number;
  col: number;
  startOffset: number;
  endOffset: number;
}

export interface SymbolOccurrenceOptions {
  /** When true, skips `.prop` field accesses and `:method()` calls when searching for a plain identifier. */
  skipMemberAccess?: boolean;
}

function isMemberAccessAt(
  code: string,
  hit: number,
  afterIdx: number,
  prevSigChar: string,
  insideTableLiteral: boolean,
): boolean {
  let prev = hit - 1;
  let prevCh = prevSigChar;
  let isSameLinePrev = false;
  while (prev >= 0 && (code[prev] === ' ' || code[prev] === '\t')) prev--;
  if (prev >= 0) {
    prevCh = code[prev];
    isSameLinePrev = true;
  }

  if (prevCh === '.') {
    // Single dot `.` is field access; `..` (concat) and `...` (varargs) are not.
    if (!isSameLinePrev) return true;
    return prev === 0 || code[prev - 1] !== '.';
  }
  if (prevCh === ':') {
    // `::` is Luau type cast; `: ident(` is method call; `: Type` is type annotation.
    if (isSameLinePrev && prev > 0 && code[prev - 1] === ':') return false;
    let next = afterIdx;
    while (next < code.length && (code[next] === ' ' || code[next] === '\t')) next++;
    return next < code.length && code[next] === '(';
  }
  if (
    prevCh === '{' ||
    (insideTableLiteral && (prevCh === ',' || prevCh === ';'))
  ) {
    let next = afterIdx;
    while (next < code.length && (code[next] === ' ' || code[next] === '\t')) next++;
    // `{ key = value, key2 = value2 }` table literal key (single `=`, not `==`).
    if (next < code.length && code[next] === '=' && code[next + 1] !== '=') {
      return true;
    }
    // `{ field: Type }` table type property (single `:`, not `::`, and not `obj:method()`).
    if (next < code.length && code[next] === ':' && code[next + 1] !== ':') {
      let afterColon = next + 1;
      while (afterColon < code.length && (code[afterColon] === ' ' || code[afterColon] === '\t')) {
        afterColon++;
      }
      if (afterColon < code.length && isIdentStartCode(code.charCodeAt(afterColon))) {
        let identEnd = afterColon + 1;
        while (identEnd < code.length && isIdentPartCode(code.charCodeAt(identEnd))) {
          identEnd++;
        }
        let afterIdent = identEnd;
        while (afterIdent < code.length && (code[afterIdent] === ' ' || code[afterIdent] === '\t')) {
          afterIdent++;
        }
        // `obj:method(...)` inside a table literal is a variable reference, not a type field.
        if (afterIdent < code.length && code[afterIdent] === '(') {
          return false;
        }
      }
      return true;
    }
  }
  return false;
}

/**
 * Finds all whole-word code occurrences of the Luau identifier under
 * `cursorOffset`, ignoring comments, quoted strings, long strings, and
 * backtick literal segments (while including `{expr}` interpolations).
 */
export function findLuauSymbolOccurrences(
  source: string,
  cursorOffset: number,
  options?: SymbolOccurrenceOptions,
): SymbolOccurrence[] {
  const len = source.length;
  if (len === 0) return [];
  const pos = clampOffset(cursorOffset, len);

  const word = selectLuauWordAtOffset(source, pos);
  if (!word || !isIdentStart(word.text[0]) || LUAU_RESERVED_KEYWORDS.has(word.text)) {
    return [];
  }
  const start = word.startOffset;
  const end = word.endOffset;
  const symbol = word.text;

  const lines = source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const rawResults: Array<SymbolOccurrence & { isMember: boolean }> = [];
  const containerStack: Array<'{' | '(' | '['> = [];
  let prevSigChar = '';
  let lineStartOffset = 0;
  let cursorIsMember = false;

  for (let lineIdx = 0; lineIdx < lines.length; lineIdx++) {
    const rawLine = lines[lineIdx];
    if (lineIdx === 0 && rawLine.startsWith('#!')) {
      lineStartOffset += rawLine.length + 1;
      continue;
    }
    const { code } = stripLineCommentsAndStrings(rawLine, state);
    const hasSymbol = code.includes(symbol);
    for (let k = 0; k < code.length; k++) {
      const ch = code[k];
      if (isIdentPartCode(code.charCodeAt(k))) {
        const startsIdent = isIdentStartCode(code.charCodeAt(k));
        let wordEnd = k + 1;
        while (wordEnd < code.length && isIdentPartCode(code.charCodeAt(wordEnd))) {
          wordEnd++;
        }
        if (startsIdent && hasSymbol && wordEnd - k === symbol.length && code.slice(k, wordEnd) === symbol) {
          const insideTableLiteral =
            containerStack.length > 0 && containerStack[containerStack.length - 1] === '{';
          const isMember = isMemberAccessAt(code, k, wordEnd, prevSigChar, insideTableLiteral);
          const absStart = lineStartOffset + k;
          const absEnd = lineStartOffset + wordEnd;
          if (absStart === start && absEnd === end) {
            cursorIsMember = isMember;
          }
          rawResults.push({
            symbol,
            line: lineIdx + 1,
            col: k + 1,
            startOffset: absStart,
            endOffset: absEnd,
            isMember,
          });
        }
        prevSigChar = code[wordEnd - 1];
        k = wordEnd - 1;
        continue;
      }

      if (ch === '{' || ch === '(' || ch === '[') {
        containerStack.push(ch);
      } else if (ch === '}' || ch === ')' || ch === ']') {
        const want = ch === '}' ? '{' : ch === ')' ? '(' : '[';
        for (let j = containerStack.length - 1; j >= 0; j--) {
          if (containerStack[j] === want) {
            containerStack.splice(j, 1);
            break;
          }
        }
      }

      if (ch !== ' ' && ch !== '\t' && ch !== '\r') {
        prevSigChar = ch;
      }
    }

    lineStartOffset += rawLine.length + 1;
  }

  const skipMemberAccess = Boolean(options?.skipMemberAccess) && !cursorIsMember;
  const results: SymbolOccurrence[] = [];
  for (const r of rawResults) {
    if (!skipMemberAccess || !r.isMember) {
      results.push({
        symbol: r.symbol,
        line: r.line,
        col: r.col,
        startOffset: r.startOffset,
        endOffset: r.endOffset,
      });
    }
  }
  return results;
}

export type LuauDocumentSymbolKind = 'function' | 'method' | 'type' | 'class' | 'region';

export interface LuauDocumentSymbol {
  name: string;
  kind: LuauDocumentSymbolKind;
  line: number;
  col: number;
  startOffset: number;
  endOffset: number;
}

/**
 * Extracts document symbols (`local function`, `function M.f` / `M:m`,
 * `name = function`, `type`/`export type`, `declare extern type`/`class`/`function`,
 * and `--#region` labels) for Roblox Studio Go to Symbol (`Ctrl+Shift+O`) / Outline.
 */
export function extractLuauDocumentSymbols(source: string): LuauDocumentSymbol[] {
  if (source.length === 0) return [];
  const lines = source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const symbols: LuauDocumentSymbol[] = [];
  let lineStartOffset = 0;

  const regionRe = /^\s*--\s*#region(?:\s+(.*))?$/i;
  const localFnRe = /(\blocal\s+function\s+)([A-Za-z_][A-Za-z0-9_]*)\s*(?:<[^()]*>\s*)?\(/;
  const fnRe = /(\bfunction\s+)((?:[A-Za-z_][A-Za-z0-9_]*[.:])*[A-Za-z_][A-Za-z0-9_]*)\s*(?:<[^()]*>\s*)?\(/;
  const assignFnRe = /()\b((?:[A-Za-z_][A-Za-z0-9_]*\.)*[A-Za-z_][A-Za-z0-9_]*)\s*=\s*function\s*(?:<[^()]*>\s*)?\(/;
  const typeRe = /(\b(?:export\s+)?type\s+)([A-Za-z_][A-Za-z0-9_]*)\s*(?:<[^>]*>)?\s*=/;
  const declClassRe = /(\bdeclare\s+(?:extern\s+type|class)\s+)([A-Za-z_][A-Za-z0-9_]*)\b/;
  const declFnRe = /(\bdeclare\s+function\s+)([A-Za-z_][A-Za-z0-9_]*)\s*(?:<[^()]*>\s*)?\(/;

  for (let lineIdx = 0; lineIdx < lines.length; lineIdx++) {
    const rawLine = lines[lineIdx];
    if (lineIdx === 0 && rawLine.startsWith('#!')) {
      lineStartOffset += rawLine.length + 1;
      continue;
    }
    const wasInLong = state.longCommentEq !== null || state.longStringEq !== null;

    if (!wasInLong) {
      const rm = regionRe.exec(rawLine);
      if (rm) {
        const label = (rm[1] || 'region').trim() || 'region';
        const colIdx = rawLine.indexOf('#region');
        const startOffset = lineStartOffset + Math.max(0, colIdx);
        symbols.push({
          name: label,
          kind: 'region',
          line: lineIdx + 1,
          col: Math.max(0, colIdx) + 1,
          startOffset,
          endOffset: startOffset + label.length,
        });
      }
    }

    const { code } = stripLineCommentsAndStrings(rawLine, state);
    const trimmed = code.trim();
    if (trimmed.length > 0) {
      let m: RegExpExecArray | null;
      if ((m = declClassRe.exec(code)) !== null) {
        const name = m[2];
        const idx = m.index + m[1].length;
        symbols.push({
          name,
          kind: 'class',
          line: lineIdx + 1,
          col: idx + 1,
          startOffset: lineStartOffset + idx,
          endOffset: lineStartOffset + idx + name.length,
        });
      } else if ((m = declFnRe.exec(code)) !== null) {
        const name = m[2];
        const idx = m.index + m[1].length;
        symbols.push({
          name,
          kind: 'function',
          line: lineIdx + 1,
          col: idx + 1,
          startOffset: lineStartOffset + idx,
          endOffset: lineStartOffset + idx + name.length,
        });
      } else if ((m = typeRe.exec(code)) !== null) {
        const name = m[2];
        const idx = m.index + m[1].length;
        symbols.push({
          name,
          kind: 'type',
          line: lineIdx + 1,
          col: idx + 1,
          startOffset: lineStartOffset + idx,
          endOffset: lineStartOffset + idx + name.length,
        });
      } else if ((m = localFnRe.exec(code)) !== null) {
        const name = m[2];
        const idx = m.index + m[1].length;
        symbols.push({
          name,
          kind: 'function',
          line: lineIdx + 1,
          col: idx + 1,
          startOffset: lineStartOffset + idx,
          endOffset: lineStartOffset + idx + name.length,
        });
      } else if ((m = fnRe.exec(code)) !== null) {
        const name = m[2];
        const idx = m.index + m[1].length;
        symbols.push({
          name,
          kind: name.includes(':') || name.includes('.') ? 'method' : 'function',
          line: lineIdx + 1,
          col: idx + 1,
          startOffset: lineStartOffset + idx,
          endOffset: lineStartOffset + idx + name.length,
        });
      } else if ((m = assignFnRe.exec(code)) !== null) {
        const name = m[2];
        const idx = m.index + m[1].length;
        symbols.push({
          name,
          kind: name.includes('.') ? 'method' : 'function',
          line: lineIdx + 1,
          col: idx + 1,
          startOffset: lineStartOffset + idx,
          endOffset: lineStartOffset + idx + name.length,
        });
      }
    }

    lineStartOffset += rawLine.length + 1;
  }

  return symbols;
}

/**
 * Filters and ranks `extractLuauDocumentSymbols` results for Studio's
 * Go to Symbol (`Ctrl+Shift+O`) popup (exact > prefix > substring > fuzzy subsequence).
 */
export function filterLuauDocumentSymbols(
  symbols: readonly LuauDocumentSymbol[],
  query: string,
): LuauDocumentSymbol[] {
  const q = query.trim().toLowerCase();
  if (!q) return symbols.slice();

  const scored: Array<{ sym: LuauDocumentSymbol; score: number }> = [];
  for (const sym of symbols) {
    const lower = sym.name.toLowerCase();
    if (lower === q) {
      scored.push({ sym, score: 0 });
    } else if (lower.startsWith(q)) {
      scored.push({ sym, score: 1 });
    } else {
      const subIdx = lower.indexOf(q);
      if (subIdx !== -1) {
        scored.push({ sym, score: 2 + subIdx * 0.001 });
      } else {
        // Fuzzy subsequence match
        let qi = 0;
        for (let i = 0; i < lower.length && qi < q.length; i++) {
          if (lower[i] === q[qi]) qi++;
        }
        if (qi === q.length) {
          scored.push({ sym, score: 3 + lower.length * 0.001 });
        }
      }
    }
  }

  scored.sort((a, b) => a.score - b.score || a.sym.line - b.sym.line);
  return scored.map((s) => s.sym);
}

/**
 * Returns true if `name` is a valid, non-reserved Luau identifier.
 */
export function isValidLuauIdentifier(name: string): boolean {
  if (!name || !isIdentStartCode(name.charCodeAt(0))) return false;
  for (let i = 1; i < name.length; i++) {
    if (!isIdentPartCode(name.charCodeAt(i))) return false;
  }
  return !LUAU_RESERVED_KEYWORDS.has(name);
}

export interface RenameSymbolResult extends TextEditResult {
  oldName: string;
  newName: string;
  replacedCount: number;
}

/**
 * Renames all whole-word code occurrences of the Luau identifier under
 * `cursorOffset` to `newName` (matching Roblox Studio's `F2` Rename Symbol),
 * skipping comments, strings, long strings, and backtick literal text.
 * Returns unchanged source with `replacedCount: 0` if `newName` is invalid
 * or identical to the current symbol.
 */
export function renameLuauSymbol(
  source: string,
  cursorOffset: number,
  newName: string,
): RenameSymbolResult {
  const pos = clampOffset(cursorOffset, source.length);
  const occurrences = findLuauSymbolOccurrences(source, pos, { skipMemberAccess: true });
  if (occurrences.length === 0) {
    return { text: source, selStart: pos, selEnd: pos, oldName: '', newName, replacedCount: 0 };
  }
  const oldName = occurrences[0].symbol;
  if (!isValidLuauIdentifier(newName) || newName === oldName) {
    return { text: source, selStart: pos, selEnd: pos, oldName, newName, replacedCount: 0 };
  }

  let text = source;
  let caretShift = 0;
  const deltaPerHit = newName.length - oldName.length;
  let activeHitIdx = -1;

  for (let i = 0; i < occurrences.length; i++) {
    const occ = occurrences[i];
    if (pos >= occ.startOffset && pos <= occ.endOffset) {
      activeHitIdx = i;
      break;
    }
    if (occ.endOffset <= pos) {
      caretShift += deltaPerHit;
    }
  }

  for (let i = occurrences.length - 1; i >= 0; i--) {
    const occ = occurrences[i];
    text = text.slice(0, occ.startOffset) + newName + text.slice(occ.endOffset);
  }

  if (activeHitIdx !== -1) {
    const startOff = occurrences[activeHitIdx].startOffset + activeHitIdx * deltaPerHit;
    return {
      text,
      selStart: clampOffset(startOff, text.length),
      selEnd: clampOffset(startOff + newName.length, text.length),
      oldName,
      newName,
      replacedCount: occurrences.length,
    };
  }

  const nextPos = clampOffset(pos + caretShift, text.length);
  return {
    text,
    selStart: nextPos,
    selEnd: nextPos,
    oldName,
    newName,
    replacedCount: occurrences.length,
  };
}

/**
 * Returns the innermost collapsible `FoldRange` enclosing 1-based `lineNumber`
 * (or `null` if none encloses it), matching Studio's Fold/Unfold at Cursor.
 */
export function findEnclosingFoldRange(
  ranges: readonly FoldRange[],
  lineNumber: number,
): FoldRange | null {
  const target = Number.isFinite(lineNumber) ? Math.trunc(lineNumber) : 1;
  let best: FoldRange | null = null;
  for (const r of ranges) {
    if (target >= r.startLine && target <= r.endLine) {
      if (
        !best ||
        r.endLine - r.startLine < best.endLine - best.startLine ||
        (r.endLine - r.startLine === best.endLine - best.startLine && r.startLine > best.startLine)
      ) {
        best = r;
      }
    }
  }
  return best;
}

/**
 * Computes the set of 1-based line numbers hidden when the fold ranges whose
 * `startLine` is in `foldedStartLines` are collapsed (`startLine + 1 .. endLine`).
 * Supports `FOLDALL_ScriptingCmd` (`ranges.map(r => r.startLine)`) and
 * `UNFOLDALL_ScriptingCmd` (`[]`).
 */
export function computeFoldedHiddenLines(
  ranges: readonly FoldRange[],
  foldedStartLines: Iterable<number>,
): Set<number> {
  const foldedStarts = new Set<number>(foldedStartLines);
  const hidden = new Set<number>();
  if (foldedStarts.size === 0) return hidden;
  for (const r of ranges) {
    if (foldedStarts.has(r.startLine)) {
      for (let ln = r.startLine + 1; ln <= r.endLine; ln++) {
        hidden.add(ln);
      }
    }
  }
  return hidden;
}

const AUTO_CLOSE_OPEN_TO_CLOSE: Record<string, string> = {
  '(': ')',
  '{': '}',
  '[': ']',
  '"': '"',
  "'": "'",
  '`': '`',
};

const AUTO_CLOSE_CLOSERS = new Set([')', '}', ']', '"', "'", '`']);

/**
 * Handles Roblox Studio Script Editor auto-closing brackets and quotes
 * (`()`, `{}`, `[]`, `""`, `''`, `` `` ``) on single-character input `typedChar`:
 * - Non-empty selection: wraps selection in the matching pair.
 * - Collapsed caret before an identical closing char: overtypes (skips past).
 * - Collapsed caret in code (not inside comment/string): auto-inserts pair
 *   when adjacent context allows (e.g., never auto-closes `'` in `don't`).
 * Returns `null` when default plain-text insertion should occur.
 */
export function applyLuauAutoClosePair(
  source: string,
  selStart: number,
  selEnd: number,
  typedChar: string,
): TextEditResult | null {
  if (typedChar.length !== 1) return null;
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const matchingClose = AUTO_CLOSE_OPEN_TO_CLOSE[typedChar];

  // Wrap non-empty selection in the typed opening pair.
  if (b > a && matchingClose) {
    const inner = source.slice(a, b);
    const text = source.slice(0, a) + typedChar + inner + matchingClose + source.slice(b);
    return {
      text,
      selStart: a + 1,
      selEnd: a + 1 + inner.length,
    };
  }

  if (a !== b) return null;

  // Overtype matching closing character already immediately after caret.
  if (AUTO_CLOSE_CLOSERS.has(typedChar) && a < len && source[a] === typedChar) {
    // For quotes, skip overtype only when an odd number of backslashes escape the quote.
    const isQuote = typedChar === '"' || typedChar === "'" || typedChar === '`';
    let backslashes = 0;
    if (isQuote) {
      for (let k = a - 1; k >= 0 && source[k] === '\\'; k--) backslashes++;
    }
    if (!isQuote || backslashes % 2 === 0) {
      return { text: source, selStart: a + 1, selEnd: a + 1 };
    }
  }

  if (!matchingClose) return null;

  // Determine whether caret is inside a comment or string literal.
  const lineStart = a === 0 ? 0 : source.lastIndexOf('\n', a - 1) + 1;
  const stripState: ScanState = { longCommentEq: null, longStringEq: null };
  if (lineStart > 0) {
    const priorLines = source.slice(0, lineStart - 1).split('\n');
    for (const prior of priorLines) {
      stripLineCommentsAndStrings(prior, stripState);
    }
  }
  const lineEndNl = source.indexOf('\n', a);
  const fullLine = source.slice(lineStart, lineEndNl === -1 ? len : lineEndNl);
  const col = a - lineStart;
  const probeLine = fullLine.slice(0, col) + 'X' + fullLine.slice(col);
  const { code: strippedProbe, startedInLong } = stripLineCommentsAndStrings(probeLine, stripState);
  if (startedInLong || strippedProbe[col] !== 'X') return null;

  const nextChar = a < len ? source[a] : '';
  const prevChar = a > 0 ? source[a - 1] : '';
  const isQuote = typedChar === '"' || typedChar === "'" || typedChar === '`';

  if (isQuote && prevChar && isIdentPart(prevChar)) {
    return null;
  }
  if (nextChar && (isIdentPart(nextChar) || (isQuote && nextChar === typedChar))) {
    return null;
  }

  const text = source.slice(0, a) + typedChar + matchingClose + source.slice(a);
  return { text, selStart: a + 1, selEnd: a + 1 };
}

/**
 * Handles Roblox Studio smart backspace: when the collapsed caret sits between
 * an empty auto-closed pair (`(|)`, `{|}`, `[|]`, `"|"`, `'|'`, `` `|` ``),
 * deletes both delimiters in one step. Returns `null` otherwise.
 */
export function applyLuauSmartBackspace(
  source: string,
  selStart: number,
  selEnd: number,
): TextEditResult | null {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  if (rawA !== rawB || rawA <= 0 || rawA >= len) return null;

  const prev = source[rawA - 1];
  const next = source[rawA];
  if (AUTO_CLOSE_OPEN_TO_CLOSE[prev] !== next) return null;

  const text = source.slice(0, rawA - 1) + source.slice(rawA + 1);
  return { text, selStart: rawA - 1, selEnd: rawA - 1 };
}

/**
 * Selects the Luau identifier (or numeric token) under `cursorOffset`,
 * returning `{ startOffset, endOffset, text }` or `null` if none is adjacent.
 */
export function selectLuauWordAtOffset(
  source: string,
  cursorOffset: number,
): { startOffset: number; endOffset: number; text: string } | null {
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
  if (end <= start) return null;
  return {
    startOffset: start,
    endOffset: end,
    text: source.slice(start, end),
  };
}

/**
 * Handles Roblox Studio Script Editor automatic outdent when the user finishes
 * typing a block closer (`end`, `else`, `elseif`, `until`, `}`, `)`) on a line
 * whose leading indentation exceeds the matching opener's indent level.
 * Returns `null` when the line does not start with a closer or already matches.
 */
export function computeLuauAutoOutdent(
  source: string,
  cursorOffset: number,
  options?: IndentSelectionOptions,
): TextEditResult | null {
  const len = source.length;
  if (len === 0) return null;
  const pos = clampOffset(cursorOffset, len);

  const lineStart = pos === 0 ? 0 : source.lastIndexOf('\n', pos - 1) + 1;
  const lineEndNl = source.indexOf('\n', pos);
  const lineEnd = lineEndNl === -1 ? len : lineEndNl;
  const rawLine = source.slice(lineStart, lineEnd);
  const noCr = rawLine.endsWith('\r') ? rawLine.slice(0, -1) : rawLine;
  const trimmed = noCr.trim();

  if (!/^(?:end|else|elseif|until|[})])(?:\b|$)/.test(trimmed)) {
    return null;
  }

  let lineIdx = 0;
  for (let i = 0; i < lineStart; i++) {
    if (source.charCodeAt(i) === 10) lineIdx++;
  }

  const formattedLines = formatLuauDocument(source, options).split('\n');
  if (lineIdx >= formattedLines.length) return null;

  const targetLine = formattedLines[lineIdx];
  const curLeadMatch = noCr.match(/^[ \t]*/);
  const targetLeadMatch = targetLine.match(/^[ \t]*/);
  const curLead = curLeadMatch ? curLeadMatch[0] : '';
  const targetLead = targetLeadMatch ? targetLeadMatch[0] : '';

  // Only auto-outdent (never unexpectedly indent further on closer keystrokes).
  if (targetLead.length >= curLead.length) return null;

  const newLine = targetLead + noCr.slice(curLead.length) + (rawLine.endsWith('\r') ? '\r' : '');
  const text = source.slice(0, lineStart) + newLine + source.slice(lineEnd);
  const delta = targetLead.length - curLead.length;
  const nextCaret = clampOffset(Math.max(lineStart, pos + delta), text.length);
  return { text, selStart: nextCaret, selEnd: nextCaret };
}

/**
 * Expands `[selStart, selEnd]` to cover full line(s) including the trailing
 * newline (matching `Ctrl+L` Select Line). Repeated calls when a full-line
 * selection already ends at a line boundary extend the selection by one more
 * line.
 */
export function selectLuauLines(
  source: string,
  selStart: number,
  selEnd: number,
): { selStart: number; selEnd: number } {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const lineStart = a === 0 ? 0 : source.lastIndexOf('\n', a - 1) + 1;
  // If selection already spans full line(s) ending right after '\n', extend by one more line.
  const probe = b > a && a === lineStart && source[b - 1] === '\n' ? b : b;
  if (probe >= len) {
    return { selStart: lineStart, selEnd: len };
  }
  const nextNl = source.indexOf('\n', probe);
  const lineEnd = nextNl === -1 ? len : nextNl + 1;
  return { selStart: lineStart, selEnd: lineEnd };
}

export interface LuauBlockMatchResult {
  openLine: number;
  openCol: number;
  openOffset: number;
  openKeyword: string;
  closeLine: number;
  closeCol: number;
  closeOffset: number;
  closeKeyword: string;
}

/**
 * Finds the matching Luau block keyword pair (`if`/`for`/`while`/`function`/`do`/
 * `repeat`/`declare` <-> `end`/`until`) for the keyword under `cursorOffset`
 * (including `then`/`elseif`/`else` belonging to an `if ... end` block).
 * Ignores comments, strings, long strings, `.field` accesses, and Luau
 * expression-position `if ... then ... else ...` expressions.
 */
export function findMatchingLuauBlock(
  source: string,
  cursorOffset: number,
): LuauBlockMatchResult | null {
  const len = source.length;
  if (len === 0) return null;
  const pos = clampOffset(cursorOffset, len);
  const word = selectLuauWordAtOffset(source, pos);
  if (!word) return null;

  const lines = source.split('\n');
  const tokState: ScanState = { longCommentEq: null, longStringEq: null, blockKinds: [] };
  const stripState: ScanState = { longCommentEq: null, longStringEq: null };

  interface BlockHeaderPos {
    keyword: string;
    line: number;
    col: number;
    offset: number;
    auxOffsets: number[];
  }

  const stack: BlockHeaderPos[] = [];
  const pairs: Array<{ result: LuauBlockMatchResult; auxOffsets: number[] }> = [];
  const pendingIfStack: Array<{ line: number; col: number; offset: number }> = [];
  const pendingLoopStack: Array<{ keyword: 'for' | 'while'; line: number; col: number; offset: number }> = [];
  let lineStartOffset = 0;

  for (let lineIdx = 0; lineIdx < lines.length; lineIdx++) {
    const rawLine = lines[lineIdx];
    if (lineIdx === 0 && rawLine.startsWith('#!')) {
      lineStartOffset += rawLine.length + 1;
      continue;
    }
    const { tokens } = scanLineTokens(rawLine, tokState);
    const { code } = stripLineCommentsAndStrings(rawLine, stripState);

    let searchFrom = 0;
    for (const tok of tokens) {
      if (tok.kind === 'delim') continue;
      const isTrackedWord =
        tok.kind === 'block-open' ||
        (!tok.afterDot &&
          (WORD_OPENERS.has(tok.value) ||
            WORD_CLOSERS.has(tok.value) ||
            WORD_MIDDLES.has(tok.value) ||
            tok.value === 'if' ||
            tok.value === 'for' ||
            tok.value === 'while'));
      if (!isTrackedWord) continue;

      let hit = -1;
      while (searchFrom < code.length) {
        const idx = code.indexOf(tok.value, searchFrom);
        if (idx === -1) break;
        const beforeOk = idx === 0 || !isIdentPartCode(code.charCodeAt(idx - 1));
        const afterIdx = idx + tok.value.length;
        const afterOk = afterIdx === code.length || !isIdentPartCode(code.charCodeAt(afterIdx));
        searchFrom = afterIdx;
        if (beforeOk && afterOk) {
          hit = idx;
          break;
        }
      }
      if (hit === -1) continue;

      const absOffset = lineStartOffset + hit;

      if (tok.kind === 'word' && tok.value === 'if') {
        pendingIfStack.push({ line: lineIdx + 1, col: hit + 1, offset: absOffset });
        continue;
      }
      if (tok.kind === 'word' && (tok.value === 'for' || tok.value === 'while')) {
        pendingLoopStack.push({ keyword: tok.value, line: lineIdx + 1, col: hit + 1, offset: absOffset });
        continue;
      }
      if (tok.kind === 'word' && (tok.value === 'elseif' || tok.value === 'else')) {
        if (stack.length > 0 && stack[stack.length - 1].keyword === 'if') {
          stack[stack.length - 1].auxOffsets.push(absOffset);
        }
        continue;
      }

      if (tok.kind === 'block-open') {
        stack.push({
          keyword: tok.value,
          line: lineIdx + 1,
          col: hit + 1,
          offset: absOffset,
          auxOffsets: [],
        });
      } else if (WORD_OPENERS.has(tok.value)) {
        if (tok.value === 'then') {
          const pendingIf = pendingIfStack.pop();
          if (pendingIf) {
            stack.push({
              keyword: 'if',
              line: pendingIf.line,
              col: pendingIf.col,
              offset: pendingIf.offset,
              auxOffsets: [absOffset],
            });
          } else if (stack.length > 0 && stack[stack.length - 1].keyword === 'if') {
            // `elseif <cond> then`: attach `then` to the active `if` block.
            stack[stack.length - 1].auxOffsets.push(absOffset);
          } else {
            stack.push({
              keyword: 'then',
              line: lineIdx + 1,
              col: hit + 1,
              offset: absOffset,
              auxOffsets: [],
            });
          }
        } else if (tok.value === 'do' && pendingLoopStack.length > 0) {
          const pendingLoop = pendingLoopStack.pop()!;
          stack.push({
            keyword: pendingLoop.keyword,
            line: pendingLoop.line,
            col: pendingLoop.col,
            offset: pendingLoop.offset,
            auxOffsets: [absOffset],
          });
        } else {
          stack.push({
            keyword: tok.value,
            line: lineIdx + 1,
            col: hit + 1,
            offset: absOffset,
            auxOffsets: [],
          });
        }
      } else if (WORD_CLOSERS.has(tok.value) && stack.length > 0) {
        const opener = stack.pop()!;
        pairs.push({
          result: {
            openLine: opener.line,
            openCol: opener.col,
            openOffset: opener.offset,
            openKeyword: opener.keyword,
            closeLine: lineIdx + 1,
            closeCol: hit + 1,
            closeOffset: absOffset,
            closeKeyword: tok.value,
          },
          auxOffsets: opener.auxOffsets,
        });
      }
    }

    lineStartOffset += rawLine.length + 1;
  }

  for (const entry of pairs) {
    const p = entry.result;
    if (
      word.startOffset === p.openOffset ||
      word.startOffset === p.closeOffset ||
      entry.auxOffsets.includes(word.startOffset)
    ) {
      return p;
    }
  }
  return null;
}

/**
 * Computes Roblox Studio's Smart Home offset for `cursorOffset`: moves to the
 * first non-whitespace character on the current line, or to column 0 if the
 * caret is already at the first non-whitespace character (toggling back and forth).
 */
export function computeLuauSmartHome(source: string, cursorOffset: number): number {
  const len = source.length;
  const pos = clampOffset(cursorOffset, len);
  const lineStart = pos === 0 ? 0 : source.lastIndexOf('\n', pos - 1) + 1;
  const lineEndNl = source.indexOf('\n', lineStart);
  const lineEnd = lineEndNl === -1 ? len : lineEndNl;

  let firstNonWs = lineStart;
  while (
    firstNonWs < lineEnd &&
    (source[firstNonWs] === ' ' || source[firstNonWs] === '\t')
  ) {
    firstNonWs++;
  }

  return pos === firstNonWs ? lineStart : firstNonWs;
}

/**
 * Inserts a new indented line below the current line (`Ctrl+Enter` parity)
 * without splitting the current line's text, placing the caret on the new line.
 */
export function insertLuauLineBelow(
  source: string,
  cursorOffset: number,
  options?: IndentSelectionOptions,
): TextEditResult {
  const len = source.length;
  const pos = clampOffset(cursorOffset, len);
  const lineEndNl = source.indexOf('\n', pos);
  let lineEnd = lineEndNl === -1 ? len : lineEndNl;
  if (lineEnd > 0 && source[lineEnd - 1] === '\r') {
    lineEnd--;
  }
  return computeLuauEnterIndent(source, lineEnd, lineEnd, options);
}

/**
 * Inserts a new line above the current line (`Ctrl+Shift+Enter` parity) with
 * matching leading indentation, placing the caret at the end of the new indent.
 */
export function insertLuauLineAbove(source: string, cursorOffset: number): TextEditResult {
  const len = source.length;
  const pos = clampOffset(cursorOffset, len);
  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const lineStart = pos === 0 ? 0 : source.lastIndexOf('\n', pos - 1) + 1;
  const lineEndNl = source.indexOf('\n', lineStart);
  const lineEnd = lineEndNl === -1 ? len : lineEndNl;
  const indentMatch = source.slice(lineStart, lineEnd).match(/^[ \t]*/);
  const indent = indentMatch ? indentMatch[0] : '';

  const text = source.slice(0, lineStart) + indent + eol + source.slice(lineStart);
  const caret = lineStart + indent.length;
  return { text, selStart: caret, selEnd: caret };
}

/**
 * Transforms the selected text `[selStart, selEnd]` to `'upper'`, `'lower'`, or
 * `'title'` case while preserving selection bounds. Returns unchanged source
 * when the selection is collapsed.
 */
export function transformLuauSelectionCase(
  source: string,
  selStart: number,
  selEnd: number,
  mode: 'upper' | 'lower' | 'title',
): TextEditResult {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);
  if (a === b) {
    return { text: source, selStart: a, selEnd: b };
  }

  const selected = source.slice(a, b);
  let transformed: string;
  if (mode === 'upper') {
    transformed = selected.toUpperCase();
  } else if (mode === 'lower') {
    transformed = selected.toLowerCase();
  } else {
    transformed = selected.replace(/\b([A-Za-z])([A-Za-z]*)/g, (_, first: string, rest: string) => {
      return first.toUpperCase() + rest.toLowerCase();
    });
  }

  const text = source.slice(0, a) + transformed + source.slice(b);
  return {
    text,
    selStart: a,
    selEnd: a + transformed.length,
  };
}

/**
 * Expands `[selStart, selEnd]` outward to the innermost enclosing Luau bracket
 * pair (`()`, `{}`, `[]`), ignoring brackets inside comments and strings.
 * First expands to the interior of the enclosing pair; if the selection already
 * equals the interior, expands to include the enclosing brackets themselves.
 * Returns `null` when no enclosing bracket pair exists.
 */
export function expandLuauBracketSelection(
  source: string,
  selStart: number,
  selEnd: number,
): { selStart: number; selEnd: number } | null {
  const len = source.length;
  if (len === 0) return null;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const lines = source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const code = lines.map((line) => stripLineCommentsAndStrings(line, state).code).join('\n');

  const stack: Array<{ ch: string; offset: number }> = [];
  const pairs: Array<{ open: number; close: number }> = [];
  const matchOpen: Record<string, string> = { ')': '(', '}': '{', ']': '[' };

  for (let i = 0; i < code.length; i++) {
    const ch = code[i];
    if (ch === '(' || ch === '{' || ch === '[') {
      stack.push({ ch, offset: i });
    } else if (ch === ')' || ch === '}' || ch === ']') {
      const want = matchOpen[ch];
      for (let j = stack.length - 1; j >= 0; j--) {
        if (stack[j].ch === want) {
          const entry = stack.splice(j, 1)[0];
          pairs.push({ open: entry.offset, close: i });
          break;
        }
      }
    }
  }

  let best: { open: number; close: number } | null = null;
  for (const p of pairs) {
    const encloses =
      (p.open < a && b <= p.close) ||
      (p.open <= a && b < p.close) ||
      (p.open + 1 === a && p.close === b);
    if (!encloses) continue;
    // Skip if already selecting the outer brackets themselves (keep expanding outward).
    if (p.open === a && p.close + 1 === b) continue;
    if (!best || p.close - p.open < best.close - best.open) {
      best = p;
    }
  }

  if (!best) return null;
  if (a === best.open + 1 && b === best.close) {
    return { selStart: best.open, selEnd: best.close + 1 };
  }
  return { selStart: best.open + 1, selEnd: best.close };
}

export interface LuauSelectionStats {
  line: number;
  col: number;
  totalLines: number;
  selectedChars: number;
  selectedLines: number;
  indentUnit: string;
  eol: '\n' | '\r\n';
}

/**
 * Computes Roblox Studio Script Editor status-bar metrics for `[selStart, selEnd]`
 * (`Ln`, `Col`, total lines, selected character/line counts, detected indent unit,
 * and detected line ending).
 */
export function computeLuauSelectionStats(
  source: string,
  selStart: number,
  selEnd: number,
): LuauSelectionStats {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);
  const activePos = rawB;

  const { line, col } = offsetToLuauLineCol(source, activePos);
  const eol: '\n' | '\r\n' = source.includes('\r\n') ? '\r\n' : '\n';
  const lines = source.split('\n');
  const indentUnit = detectIndentUnit(lines);

  let selectedLines = 0;
  if (b > a) {
    const span = resolveLineBlockSpan(source, a, b);
    selectedLines = span.endLine - span.startLine + 1;
  }

  return {
    line,
    col,
    totalLines: lines.length,
    selectedChars: b - a,
    selectedLines,
    indentUnit,
    eol,
  };
}

/**
 * Removes duplicate lines within the lines spanned by `[selStart, selEnd]`
 * (preserving first-occurrence order and `\r\n` vs `\n` line endings).
 */
export function removeDuplicateLuauLines(
  source: string,
  selStart: number,
  selEnd: number,
  options?: SortLinesOptions,
): TextEditResult {
  const span = resolveLineBlockSpan(source, selStart, selEnd);
  if (span.startLine === span.endLine) {
    return { text: source, selStart: span.a, selEnd: span.b };
  }

  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const rawBlock = source.slice(span.blockStart, span.blockEnd);
  const trailingCr = eol === '\r\n' && rawBlock.endsWith('\r');
  const cleanBlock = trailingCr ? rawBlock.slice(0, -1) : rawBlock;
  const lines = eol === '\r\n' ? cleanBlock.split('\r\n') : cleanBlock.split('\n');

  const caseInsensitive = Boolean(options?.caseInsensitive);
  const seen = new Set<string>();
  const unique: string[] = [];
  for (const line of lines) {
    const key = caseInsensitive ? line.toLowerCase() : line;
    if (!seen.has(key)) {
      seen.add(key);
      unique.push(line);
    }
  }

  if (unique.length === lines.length) {
    return { text: source, selStart: span.a, selEnd: span.b };
  }

  const newBlock = unique.join(eol) + (trailingCr ? '\r' : '');
  const text = source.slice(0, span.blockStart) + newBlock + source.slice(span.blockEnd);
  const nextEnd = span.blockStart + newBlock.length - (trailingCr ? 1 : 0);
  return {
    text,
    selStart: span.blockStart,
    selEnd: clampOffset(nextEnd, text.length),
  };
}

/**
 * Deletes the current line (or all lines spanned by `[selStart, selEnd]`),
 * matching Roblox Studio's `Ctrl+Shift+K` Delete Line action. Preserves
 * `\r\n` vs `\n` line endings and places the caret at the same column on
 * the replacement line (clamped to that line's length).
 */
export function deleteLuauLines(
  source: string,
  selStart: number,
  selEnd: number,
): TextEditResult {
  if (source.length === 0) {
    return { text: '', selStart: 0, selEnd: 0 };
  }
  const span = resolveLineBlockSpan(source, selStart, selEnd);
  const col = Math.max(0, span.a - span.blockStart);

  // Remove the block plus its trailing newline, or its preceding newline if at EOF.
  let cutStart = span.blockStart;
  let cutEnd = span.blockEnd;
  if (cutEnd < source.length && source[cutEnd] === '\n') {
    cutEnd += 1;
  } else if (cutStart > 0 && source[cutStart - 1] === '\n') {
    cutStart -= 1;
    if (cutStart > 0 && source[cutStart - 1] === '\r') {
      cutStart -= 1;
    }
  }

  const text = source.slice(0, cutStart) + source.slice(cutEnd);
  if (text.length === 0) {
    return { text: '', selStart: 0, selEnd: 0 };
  }

  const targetLine = Math.max(1, span.startLine + 1);
  const lineInfo = computeGoToLineOffset(text, targetLine);
  const caret = Math.min(lineInfo.endOffset, lineInfo.startOffset + col);
  return { text, selStart: caret, selEnd: caret };
}

export interface BracketMatchResult {
  openOffset: number;
  closeOffset: number;
  openChar: '(' | '{' | '[';
  closeChar: ')' | '}' | ']';
}

/**
 * Computes Roblox Studio Script Editor auto-indentation when pressing Enter
 * at `[selStart, selEnd]`. Preserves the current line's leading whitespace,
 * adds one indent unit after an unclosed Luau opener (`then`, `do`, `function`,
 * `repeat`, `else`, `{`, `(`), and splits empty `{|}` / `(|)` pairs across
 * three lines with the caret on the indented middle line.
 */
export function computeLuauEnterIndent(
  source: string,
  selStart: number,
  selEnd: number,
  options?: IndentSelectionOptions,
): TextEditResult {
  const len = source.length;
  const rawA = clampOffset(selStart, len);
  const rawB = clampOffset(selEnd, len);
  const a = Math.min(rawA, rawB);
  const b = Math.max(rawA, rawB);

  const eol = source.includes('\r\n') ? '\r\n' : '\n';
  const unit = resolveIndentUnit(source, options);
  const lineStart = a === 0 ? 0 : source.lastIndexOf('\n', a - 1) + 1;
  const lineEndNl = source.indexOf('\n', a);
  const fullLine = source.slice(lineStart, lineEndNl === -1 ? len : lineEndNl);
  const beforeCaret = source.slice(lineStart, a);
  const indentMatch = beforeCaret.match(/^[ \t]*/);
  const baseIndent = indentMatch ? indentMatch[0] : '';

  // Scan preceding lines so multi-line block comments / long strings / declare blocks are tracked.
  const scanState: ScanState = { longCommentEq: null, longStringEq: null, blockKinds: [] };
  const stripState: ScanState = { longCommentEq: null, longStringEq: null };
  if (lineStart > 0) {
    const priorLines = source.slice(0, lineStart - 1).split('\n');
    for (const prior of priorLines) {
      scanLineTokens(prior, scanState);
      stripLineCommentsAndStrings(prior, stripState);
    }
  }

  const { tokens, startedInLong } = scanLineTokens(beforeCaret, scanState);
  const strippedFullLine = stripLineCommentsAndStrings(fullLine, stripState).code;
  const caretCol = a - lineStart;
  const afterSelCol = b - lineStart;

  let netOpen = 0;
  let lastWordOpener: string | null = null;
  if (!startedInLong && scanState.longCommentEq === null && scanState.longStringEq === null) {
    for (const tok of tokens) {
      if (tok.kind === 'block-open') {
        netOpen++;
        lastWordOpener = tok.value;
      } else if (tok.kind === 'delim') {
        if (tok.value === '{' || tok.value === '(') netOpen++;
        else if (tok.value === '}' || tok.value === ')') netOpen = Math.max(0, netOpen - 1);
      } else if (!tok.afterDot) {
        if (WORD_OPENERS.has(tok.value) || tok.value === 'else') {
          netOpen++;
          if (WORD_OPENERS.has(tok.value)) lastWordOpener = tok.value;
        } else if (WORD_CLOSERS.has(tok.value)) {
          netOpen = Math.max(0, netOpen - 1);
          lastWordOpener = null;
        }
      }
    }
  }

  const nextIndent = netOpen > 0 ? baseIndent + unit : baseIndent;
  const strippedBefore = strippedFullLine.slice(0, caretCol).trimEnd();
  const prevChar = strippedBefore.length > 0 ? strippedBefore[strippedBefore.length - 1] : '';
  const nextChar =
    afterSelCol >= 0 && afterSelCol < strippedFullLine.length ? strippedFullLine[afterSelCol] : '';
  const splitPair =
    (prevChar === '{' && nextChar === '}') ||
    (prevChar === '(' && nextChar === ')') ||
    (prevChar === '[' && nextChar === ']');

  if (splitPair) {
    const inserted = eol + baseIndent + unit + eol + baseIndent;
    const text = source.slice(0, a) + inserted + source.slice(b);
    const caret = a + eol.length + baseIndent.length + unit.length;
    return { text, selStart: caret, selEnd: caret };
  }

  if (options?.autoCloseBlocks && netOpen > 0 && lastWordOpener !== null) {
    // Only auto-insert `end` / `until ` when the document has an unclosed block.
    const docState: ScanState = { longCommentEq: null, longStringEq: null, blockKinds: [] };
    let docBlocks = 0;
    for (const line of source.split('\n')) {
      const { tokens: lineToks } = scanLineTokens(line, docState);
      for (const tok of lineToks) {
        if (tok.kind === 'block-open') {
          docBlocks++;
        } else if (tok.kind === 'word' && !tok.afterDot) {
          if (WORD_OPENERS.has(tok.value)) docBlocks++;
          else if (WORD_CLOSERS.has(tok.value)) docBlocks--;
        }
      }
    }
    if (docBlocks > 0) {
      const closer = lastWordOpener === 'repeat' ? 'until ' : 'end';
      const inserted = eol + baseIndent + unit + eol + baseIndent + closer;
      const text = source.slice(0, a) + inserted + source.slice(b);
      const caret = a + eol.length + baseIndent.length + unit.length;
      return { text, selStart: caret, selEnd: caret };
    }
  }

  const inserted = eol + nextIndent;
  const text = source.slice(0, a) + inserted + source.slice(b);
  const caret = a + inserted.length;
  return { text, selStart: caret, selEnd: caret };
}

/**
 * Finds the matching Luau bracket (`()`, `{}`, `[]`) at or immediately before
 * `cursorOffset`, ignoring brackets inside comments, quoted strings, long
 * strings, and backtick interpolated string literals.
 */
export function findMatchingLuauBracket(
  source: string,
  cursorOffset: number,
): BracketMatchResult | null {
  const len = source.length;
  if (len === 0) return null;
  const pos = clampOffset(cursorOffset, len);

  const lines = source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const strippedLines: string[] = [];
  for (const line of lines) {
    strippedLines.push(stripLineCommentsAndStrings(line, state).code);
  }
  const code = strippedLines.join('\n');

  const isBracket = (ch: string): boolean =>
    ch === '(' || ch === ')' || ch === '{' || ch === '}' || ch === '[' || ch === ']';

  let targetIdx = -1;
  if (pos < len && isBracket(code[pos])) {
    targetIdx = pos;
  } else if (pos > 0 && isBracket(code[pos - 1])) {
    targetIdx = pos - 1;
  } else {
    return null;
  }

  const ch = code[targetIdx];
  const pairs: Record<string, { mate: string; dir: 1 | -1; open: '(' | '{' | '['; close: ')' | '}' | ']' }> = {
    '(': { mate: ')', dir: 1, open: '(', close: ')' },
    ')': { mate: '(', dir: -1, open: '(', close: ')' },
    '{': { mate: '}', dir: 1, open: '{', close: '}' },
    '}': { mate: '{', dir: -1, open: '{', close: '}' },
    '[': { mate: ']', dir: 1, open: '[', close: ']' },
    ']': { mate: '[', dir: -1, open: '[', close: ']' },
  };
  const info = pairs[ch];
  if (!info) return null;

  let depth = 0;
  for (let i = targetIdx; i >= 0 && i < len; i += info.dir) {
    const cur = code[i];
    if (cur === ch) {
      depth++;
    } else if (cur === info.mate) {
      depth--;
      if (depth === 0) {
        const openOffset = info.dir === 1 ? targetIdx : i;
        const closeOffset = info.dir === 1 ? i : targetIdx;
        return {
          openOffset,
          closeOffset,
          openChar: info.open,
          closeChar: info.close,
        };
      }
    }
  }
  return null;
}

export const toggleCommentSelection = toggleLuauCommentSelection;

export interface LuauCursorRange {
  start: number;
  end: number;
  /** Optional 0-based column preserved across vertical cursor additions. */
  preferredCol?: number;
}

/**
 * Clamps, sorts, and merges overlapping or duplicate cursor ranges.
 */
export function normalizeLuauCursors(
  source: string,
  cursors: readonly LuauCursorRange[],
): LuauCursorRange[] {
  const len = source.length;
  if (cursors.length === 0) return [];
  const sorted = cursors
    .map((c) => {
      const rawA = clampOffset(c.start, len);
      const rawB = clampOffset(c.end, len);
      const start = Math.min(rawA, rawB);
      const end = Math.max(rawA, rawB);
      const out: LuauCursorRange = { start, end };
      if (c.preferredCol !== undefined && Number.isFinite(c.preferredCol)) {
        out.preferredCol = Math.max(0, Math.trunc(c.preferredCol));
      }
      return out;
    })
    .sort((a, b) => a.start - b.start || a.end - b.end);

  const merged: LuauCursorRange[] = [sorted[0]];
  for (let i = 1; i < sorted.length; i++) {
    const prev = merged[merged.length - 1];
    const cur = sorted[i];
    if (cur.start <= prev.end && (prev.start !== prev.end || cur.start !== cur.end ? cur.start < prev.end : true)) {
      prev.end = Math.max(prev.end, cur.end);
      if (prev.preferredCol === undefined && cur.preferredCol !== undefined) {
        prev.preferredCol = cur.preferredCol;
      }
    } else {
      merged.push(cur);
    }
  }
  return merged;
}

/**
 * Adds a cursor on the line immediately above the topmost active cursor
 * (Roblox Studio `Ctrl+Alt+Up` parity), preserving `preferredCol`.
 */
export function addCursorAbove(
  source: string,
  cursors: readonly LuauCursorRange[],
): LuauCursorRange[] {
  const normalized = normalizeLuauCursors(source, cursors);
  if (normalized.length === 0) return [];
  const top = normalized[0];
  const lc = offsetToLuauLineCol(source, top.end);
  if (lc.line <= 1) return normalized;

  const prefCol = top.preferredCol ?? (lc.col - 1);
  const targetOffset = luauLineColToOffset(source, lc.line - 1, prefCol + 1);
  return normalizeLuauCursors(source, [
    ...normalized,
    { start: targetOffset, end: targetOffset, preferredCol: prefCol },
  ]);
}

/**
 * Adds a cursor on the line immediately below the bottommost active cursor
 * (Roblox Studio `Ctrl+Alt+Down` parity), preserving `preferredCol`.
 */
export function addCursorBelow(
  source: string,
  cursors: readonly LuauCursorRange[],
): LuauCursorRange[] {
  const normalized = normalizeLuauCursors(source, cursors);
  if (normalized.length === 0) return [];
  const bottom = normalized[normalized.length - 1];
  const lc = offsetToLuauLineCol(source, bottom.end);
  const nextLineInfo = computeGoToLineOffset(source, lc.line + 1);
  if (nextLineInfo.line <= lc.line) return normalized;

  const prefCol = bottom.preferredCol ?? (lc.col - 1);
  const targetOffset = Math.min(nextLineInfo.endOffset, nextLineInfo.startOffset + prefCol);
  return normalizeLuauCursors(source, [
    ...normalized,
    { start: targetOffset, end: targetOffset, preferredCol: prefCol },
  ]);
}

export interface LuauMultiCursorEditResult {
  text: string;
  cursors: LuauCursorRange[];
}

/**
 * Applies a per-cursor replacement function across all active cursors from
 * bottom to top, keeping every resulting cursor range exact.
 */
export function applyEditToLuauCursors(
  source: string,
  cursors: readonly LuauCursorRange[],
  transform: (selectedText: string, cursor: LuauCursorRange, index: number) => {
    replacement: string;
    selStartOffset?: number;
    selEndOffset?: number;
  },
): LuauMultiCursorEditResult {
  const normalized = normalizeLuauCursors(source, cursors);
  if (normalized.length === 0) {
    return { text: source, cursors: [] };
  }

  const edits = normalized.map((c, idx) => {
    const selected = source.slice(c.start, c.end);
    const out = transform(selected, c, idx);
    return {
      start: c.start,
      end: c.end,
      replacement: out.replacement,
      relStart: out.selStartOffset ?? out.replacement.length,
      relEnd: out.selEndOffset ?? out.replacement.length,
    };
  });

  let text = source;
  for (let i = edits.length - 1; i >= 0; i--) {
    const e = edits[i];
    text = text.slice(0, e.start) + e.replacement + text.slice(e.end);
  }

  let shift = 0;
  const nextCursors: LuauCursorRange[] = [];
  for (const e of edits) {
    const base = e.start + shift;
    const rawA = clampOffset(base + e.relStart, text.length);
    const rawB = clampOffset(base + e.relEnd, text.length);
    nextCursors.push({ start: Math.min(rawA, rawB), end: Math.max(rawA, rawB) });
    shift += e.replacement.length - (e.end - e.start);
  }

  return { text, cursors: nextCursors };
}

export interface LuauRequireRef {
  raw: string;
  kind: 'string' | 'instance' | 'dynamic';
  line: number;
  col: number;
  startOffset: number;
  endOffset: number;
}

/**
 * Extracts all `require(...)` calls from a Luau script, ignoring comments and
 * string literals. Classifies string-literal requires (`"./mod"`, `"@self/sub"`,
 * `"@game/..."`), static instance-path requires (`script.Parent.Mod`,
 * `game:GetService("ReplicatedStorage").Mod`), and dynamic requires.
 */
export function extractLuauRequireRefs(source: string): LuauRequireRef[] {
  if (!source.includes('require')) return [];
  const lines = source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const stripped = lines.map((line) => stripLineCommentsAndStrings(line, state).code).join('\n');
  const refs: LuauRequireRef[] = [];
  const reqRe = /\brequire\s*\(/g;
  let m: RegExpExecArray | null;

  while ((m = reqRe.exec(stripped)) !== null) {
    const openParen = m.index + m[0].length - 1;
    // Skip `obj.require(...)` and `obj:require(...)` method calls.
    let prev = m.index - 1;
    while (prev >= 0 && (stripped[prev] === ' ' || stripped[prev] === '\t')) prev--;
    if (prev >= 0 && (stripped[prev] === '.' || stripped[prev] === ':')) continue;

    let depth = 1;
    let closeParen = -1;
    for (let k = openParen + 1; k < stripped.length; k++) {
      if (stripped[k] === '(') depth++;
      else if (stripped[k] === ')') {
        depth--;
        if (depth === 0) {
          closeParen = k;
          break;
        }
      }
    }
    if (closeParen === -1) continue;

    const rawArg = source.slice(openParen + 1, closeParen).trim();
    const lc = offsetToLuauLineCol(source, m.index);
    let kind: 'string' | 'instance' | 'dynamic' = 'dynamic';
    if (
      (rawArg.startsWith('"') && rawArg.endsWith('"')) ||
      (rawArg.startsWith("'") && rawArg.endsWith("'"))
    ) {
      kind = 'string';
    } else if (/^(?:script|game)\b/.test(rawArg)) {
      kind = 'instance';
    }

    refs.push({
      raw: rawArg,
      kind,
      line: lc.line,
      col: lc.col,
      startOffset: m.index,
      endOffset: closeParen + 1,
    });
  }

  return refs;
}

function splitScriptPathSegments(pathStr: string): string[] {
  const cleaned = pathStr.trim().replace(/^\/+|\/+$/g, '');
  if (!cleaned) return [];
  const raw = cleaned.includes('/') ? cleaned.split('/') : cleaned.split('.');
  return raw.map((s) => s.trim()).filter((s) => s.length > 0 && s !== 'game' && s !== 'DataModel');
}

/**
 * Resolves a Luau `require(...)` target expression relative to `currentScriptPath`.
 * Supports:
 * - String paths (Luau Require-by-String): `"./foo"`, `"../shared/bar"`,
 *   `"@self/child"`, `"@game/ReplicatedStorage/Shared"`
 * - Instance paths: `script.Parent.Module`, `script.Child`,
 *   `script.Parent:WaitForChild("Module")`, `game:GetService("ReplicatedStorage").Mod`,
 *   `game.ServerStorage.Lib`
 * Returns a normalized `"Service/Folder/Module"` path, or `null` if invalid,
 * dynamic, or escaping above the DataModel root.
 */
export function resolveLuauRequirePath(
  currentScriptPath: string,
  requireArg: string,
): string | null {
  const arg = requireArg.trim();
  if (!arg) return null;

  const baseSegs = splitScriptPathSegments(currentScriptPath);

  // 1. String literal require (Luau Require-by-String).
  if (
    (arg.startsWith('"') && arg.endsWith('"')) ||
    (arg.startsWith("'") && arg.endsWith("'"))
  ) {
    const inner = arg.slice(1, -1).trim();
    if (!inner) return null;

    if (inner.startsWith('@game/')) {
      const targetSegs = splitScriptPathSegments(inner.slice(6));
      return targetSegs.length > 0 ? targetSegs.join('/') : null;
    }
    if (inner === '@self') {
      return baseSegs.length > 0 ? baseSegs.join('/') : null;
    }
    if (inner.startsWith('@self/')) {
      const rest = splitScriptPathSegments(inner.slice(6));
      return rest.length > 0 ? [...baseSegs, ...rest].join('/') : null;
    }
    if (inner.startsWith('./') || inner.startsWith('../')) {
      // Relative to the directory (Parent) containing `currentScriptPath`.
      if (baseSegs.length === 0) return null;
      const cursor = baseSegs.slice(0, -1);
      const parts = inner.split('/');
      for (const part of parts) {
        if (!part || part === '.') continue;
        if (part === '..') {
          if (cursor.length === 0) return null;
          cursor.pop();
        } else {
          cursor.push(part);
        }
      }
      return cursor.length > 0 ? cursor.join('/') : null;
    }
    return null;
  }

  // 2. Static Roblox Instance path (`script...` or `game...`).
  // Strip any leading/inline line comments that appear inside multi-line `require(...)`.
  const cleanedArg = arg.replace(/--[^\n]*/g, '').trim();
  let cursor: string[];
  let rest: string;
  if (cleanedArg === 'script') {
    return baseSegs.length > 0 ? baseSegs.join('/') : null;
  }
  const rootMatch = /^(script|game)(?=\s*[.:])/.exec(cleanedArg);
  if (rootMatch) {
    cursor = rootMatch[1] === 'script' ? baseSegs.slice() : [];
    rest = cleanedArg.slice(rootMatch[1].length).trimStart();
  } else {
    return null;
  }

  const stepRe = /^(?:\.([A-Za-z_][A-Za-z0-9_]*)|:(?:GetService|WaitForChild|FindFirstChild)\(\s*(["'])([^"']+)\2\s*(?:,\s*[^)]*)?\))/;
  while (rest.length > 0) {
    const m = stepRe.exec(rest);
    if (!m) return null;
    const seg = m[1] ?? m[3];
    if (seg === 'Parent') {
      if (cursor.length === 0) return null;
      cursor.pop();
    } else {
      cursor.push(seg);
    }
    rest = rest.slice(m[0].length).trimStart();
  }

  return cursor.length > 0 ? cursor.join('/') : null;
}

/**
 * Selects all occurrences of the Luau identifier under `cursorOffset` as
 * multi-cursors (Roblox Studio / VS Code `Ctrl+Shift+L` parity).
 */
export function findAllSymbolCursors(
  source: string,
  cursorOffset: number,
  options?: SymbolOccurrenceOptions,
): LuauCursorRange[] {
  const occs = findLuauSymbolOccurrences(source, cursorOffset, options);
  return occs.map((o) => ({ start: o.startOffset, end: o.endOffset }));
}

/**
 * Adds the next occurrence of the selected text (or selects the word under a
 * collapsed caret first), matching Roblox Studio / VS Code `Ctrl+D` parity.
 * Wraps around from the bottom of the document to the top.
 */
export function addNextOccurrenceCursor(
  source: string,
  cursors: readonly LuauCursorRange[],
): LuauCursorRange[] {
  const normalized = normalizeLuauCursors(source, cursors);
  if (normalized.length === 0) return [];

  // If the only cursor is collapsed, first select the word under it.
  if (normalized.length === 1 && normalized[0].start === normalized[0].end) {
    const word = selectLuauWordAtOffset(source, normalized[0].start);
    if (!word) return normalized;
    return [{ start: word.startOffset, end: word.endOffset }];
  }

  const anchor = normalized[normalized.length - 1];
  const needle = source.slice(anchor.start, anchor.end);
  if (!needle) return normalized;

  const occupied = new Set(normalized.map((c) => `${c.start}:${c.end}`));
  const searchFrom = anchor.end;

  let nextIdx = source.indexOf(needle, searchFrom);
  while (nextIdx !== -1) {
    const key = `${nextIdx}:${nextIdx + needle.length}`;
    if (!occupied.has(key)) {
      return normalizeLuauCursors(source, [
        ...normalized,
        { start: nextIdx, end: nextIdx + needle.length },
      ]);
    }
    nextIdx = source.indexOf(needle, nextIdx + 1);
  }

  // Wrap around from offset 0.
  nextIdx = source.indexOf(needle, 0);
  while (nextIdx !== -1 && nextIdx < anchor.start) {
    const key = `${nextIdx}:${nextIdx + needle.length}`;
    if (!occupied.has(key)) {
      return normalizeLuauCursors(source, [
        ...normalized,
        { start: nextIdx, end: nextIdx + needle.length },
      ]);
    }
    nextIdx = source.indexOf(needle, nextIdx + 1);
  }

  return normalized;
}

export interface LuauDeprecatedCall {
  api: string;
  replacement: string;
  line: number;
  col: number;
  startOffset: number;
  endOffset: number;
}

const DEPRECATED_GLOBAL_CALLS: Record<string, string> = {
  wait: 'task.wait',
  spawn: 'task.spawn',
  delay: 'task.delay',
  elapsedTime: 'os.clock',
  LoadLibrary: 'require',
};

/**
 * Finds bare calls to deprecated Roblox Luau globals (`wait`, `spawn`, `delay`,
 * `elapsedTime`, `LoadLibrary`), ignoring comments, strings, `.field` accesses,
 * `:method()` calls, and `function wait(` declarations.
 */
export function findLuauDeprecatedCalls(source: string): LuauDeprecatedCall[] {
  if (source.length === 0) return [];
  const lines = source.split('\n');
  const state: ScanState = { longCommentEq: null, longStringEq: null };
  const calls: LuauDeprecatedCall[] = [];
  const callRe = /\b(wait|spawn|delay|elapsedTime|LoadLibrary)\s*\(/g;
  let lineStartOffset = 0;

  for (let lineIdx = 0; lineIdx < lines.length; lineIdx++) {
    const rawLine = lines[lineIdx];
    if (lineIdx === 0 && rawLine.startsWith('#!')) {
      lineStartOffset += rawLine.length + 1;
      continue;
    }
    const { code } = stripLineCommentsAndStrings(rawLine, state);
    callRe.lastIndex = 0;
    let m: RegExpExecArray | null;
    while ((m = callRe.exec(code)) !== null) {
      let prev = m.index - 1;
      while (prev >= 0 && (code[prev] === ' ' || code[prev] === '\t')) prev--;
      if (prev >= 0 && (code[prev] === '.' || code[prev] === ':')) continue;
      // Skip `function wait(...)` declarations.
      const before = code.slice(0, m.index).trimEnd();
      if (/\bfunction$/.test(before)) continue;

      const api = m[1];
      calls.push({
        api,
        replacement: DEPRECATED_GLOBAL_CALLS[api],
        line: lineIdx + 1,
        col: m.index + 1,
        startOffset: lineStartOffset + m.index,
        endOffset: lineStartOffset + m.index + api.length,
      });
    }
    lineStartOffset += rawLine.length + 1;
  }

  return calls;
}

export interface LuauScriptCapabilities {
  services: string[];
  usesRemotes: boolean;
  usesDataStore: boolean;
  usesTweens: boolean;
  usesTags: boolean;
  usesAttributes: boolean;
  usesHumanoid: boolean;
  usesTouched: boolean;
  usesPrompts: boolean;
  usesInput: boolean;
  requireCount: number;
  deprecatedCallCount: number;
}

/**
 * Summarizes the Roblox Play-Test services and runtime APIs referenced by a
 * Luau script, ignoring comments and literal strings (except `GetService("...")`).
 */
export function extractLuauScriptCapabilities(source: string): LuauScriptCapabilities {
  const services = new Set<string>();
  const serviceRe = /:GetService\(\s*["']([A-Za-z_][A-Za-z0-9_]*)["']\s*\)/g;
  const lines = source.split('\n');
  const stripState: ScanState = { longCommentEq: null, longStringEq: null };
  const codeLines: string[] = [];

  for (let i = 0; i < lines.length; i++) {
    const rawLine = lines[i];
    if (i === 0 && rawLine.startsWith('#!')) continue;
    const { code, startedInLong } = stripLineCommentsAndStrings(rawLine, stripState);
    codeLines.push(code);
    if (!startedInLong && rawLine.includes('GetService')) {
      serviceRe.lastIndex = 0;
      let m: RegExpExecArray | null;
      while ((m = serviceRe.exec(rawLine)) !== null) {
        if (m.index < code.length && code[m.index] === ':') {
          services.add(m[1]);
        }
      }
    }
  }

  const code = codeLines.join('\n');
  const requireCount = extractLuauRequireRefs(source).length;
  const deprecatedCallCount = findLuauDeprecatedCalls(source).length;

  return {
    services: Array.from(services).sort(),
    usesRemotes:
      /\b(?:RemoteEvent|RemoteFunction|UnreliableRemoteEvent|FireServer|FireClient|FireAllClients|OnServerEvent|OnClientEvent|InvokeServer|OnServerInvoke)\b/.test(
        code,
      ),
    usesDataStore:
      services.has('DataStoreService') ||
      /\b(?:GetDataStore|GetOrderedDataStore|GetGlobalDataStore)\b/.test(code),
    usesTweens: services.has('TweenService') || /\bTweenInfo\b/.test(code),
    usesTags:
      services.has('CollectionService') ||
      /\b(?:AddTag|RemoveTag|HasTag|GetTags|GetTagged)\b/.test(code),
    usesAttributes:
      /\b(?:GetAttribute|SetAttribute|GetAttributes|GetAttributeChangedSignal)\b/.test(code),
    usesHumanoid: /\b(?:Humanoid|TakeDamage|MoveTo|LoadAnimation)\b/.test(code),
    usesTouched: /\b(?:Touched|TouchEnded|GetTouchingParts)\b/.test(code),
    usesPrompts: /\b(?:ProximityPrompt|ClickDetector|MouseClick|Triggered)\b/.test(code),
    usesInput:
      services.has('UserInputService') ||
      services.has('ContextActionService') ||
      /\b(?:InputBegan|InputEnded|BindAction)\b/.test(code),
    requireCount,
    deprecatedCallCount,
  };
}
