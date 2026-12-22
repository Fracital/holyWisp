// Full ANSI SGR escape code to HTML renderer.
// Handles reset, bold, dim, italic, underline, 16 standard/bright colors, 256-color, and 24-bit RGB.

export function escapeHtml(str: string): string {
  return str
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

const FG_STD = [
  'ansi-fg-black',
  'ansi-fg-red',
  'ansi-fg-green',
  'ansi-fg-yellow',
  'ansi-fg-blue',
  'ansi-fg-magenta',
  'ansi-fg-cyan',
  'ansi-fg-white',
];
const FG_BRIGHT = [
  'ansi-fg-bright-black',
  'ansi-fg-bright-red',
  'ansi-fg-bright-green',
  'ansi-fg-bright-yellow',
  'ansi-fg-bright-blue',
  'ansi-fg-bright-magenta',
  'ansi-fg-bright-cyan',
  'ansi-fg-bright-white',
];
const BG_STD = [
  'ansi-bg-black',
  'ansi-bg-red',
  'ansi-bg-green',
  'ansi-bg-yellow',
  'ansi-bg-blue',
  'ansi-bg-magenta',
  'ansi-bg-cyan',
  'ansi-bg-white',
];
const BG_BRIGHT = [
  'ansi-bg-bright-black',
  'ansi-bg-bright-red',
  'ansi-bg-bright-green',
  'ansi-bg-bright-yellow',
  'ansi-bg-bright-blue',
  'ansi-bg-bright-magenta',
  'ansi-bg-bright-cyan',
  'ansi-bg-bright-white',
];

function ansi256ToHex(n: number): string {
  if (n < 0 || n > 255) return '';
  if (n < 16) {
    const basic = [
      '#000000', '#cd3131', '#0dbc79', '#e5e510',
      '#2472c8', '#bc3fbc', '#11a8cd', '#e5e5e5',
      '#666666', '#f14c4c', '#23d18b', '#f5f543',
      '#3b8eea', '#d670d6', '#29b8db', '#ffffff',
    ];
    return basic[n];
  }
  if (n < 232) {
    const idx = n - 16;
    const r = Math.floor(idx / 36);
    const g = Math.floor((idx % 36) / 6);
    const b = idx % 6;
    const toHex = (v: number) => (v === 0 ? 0 : 55 + v * 40).toString(16).padStart(2, '0');
    return `#${toHex(r)}${toHex(g)}${toHex(b)}`;
  }
  const gray = (8 + (n - 232) * 10).toString(16).padStart(2, '0');
  return `#${gray}${gray}${gray}`;
}

// Strip non-SGR terminal control sequences (OSC, CSI cursor moves, etc.)
const NON_SGR_RE = /\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b\[[0-9;?]*[A-LN-Za-ln-z]/g;
const ALL_ANSI_RE = /\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b\[[0-9;?]*[A-Za-z]/g;
const SGR_RE = /\x1b\[([0-9;]*)m/g;

export function stripAnsi(text: string): string {
  return text.replace(ALL_ANSI_RE, '');
}

interface AnsiState {
  bold: boolean;
  dim: boolean;
  italic: boolean;
  underline: boolean;
  fgClass: string;
  bgClass: string;
  fgStyle: string;
  bgStyle: string;
}

function emptyState(): AnsiState {
  return {
    bold: false,
    dim: false,
    italic: false,
    underline: false,
    fgClass: '',
    bgClass: '',
    fgStyle: '',
    bgStyle: '',
  };
}

function applyCodes(state: AnsiState, codes: number[]): void {
  let i = 0;
  while (i < codes.length) {
    const c = codes[i];
    if (c === 0) {
      Object.assign(state, emptyState());
    } else if (c === 1) {
      state.bold = true;
    } else if (c === 2) {
      state.dim = true;
    } else if (c === 3) {
      state.italic = true;
    } else if (c === 4) {
      state.underline = true;
    } else if (c === 22) {
      state.bold = false;
      state.dim = false;
    } else if (c === 23) {
      state.italic = false;
    } else if (c === 24) {
      state.underline = false;
    } else if (c >= 30 && c <= 37) {
      state.fgClass = FG_STD[c - 30];
      state.fgStyle = '';
    } else if (c === 39) {
      state.fgClass = '';
      state.fgStyle = '';
    } else if (c >= 40 && c <= 47) {
      state.bgClass = BG_STD[c - 40];
      state.bgStyle = '';
    } else if (c === 49) {
      state.bgClass = '';
      state.bgStyle = '';
    } else if (c >= 90 && c <= 97) {
      state.fgClass = FG_BRIGHT[c - 90];
      state.fgStyle = '';
    } else if (c >= 100 && c <= 107) {
      state.bgClass = BG_BRIGHT[c - 100];
      state.bgStyle = '';
    } else if (c === 38 || c === 48) {
      const isFg = c === 38;
      const mode = codes[i + 1];
      if (mode === 5 && i + 2 < codes.length) {
        const hex = ansi256ToHex(codes[i + 2]);
        if (hex) {
          if (isFg) {
            state.fgClass = '';
            state.fgStyle = `color:${hex}`;
          } else {
            state.bgClass = '';
            state.bgStyle = `background-color:${hex}`;
          }
        }
        i += 2;
      } else if (mode === 2 && i + 4 < codes.length) {
        const r = Math.max(0, Math.min(255, codes[i + 2]));
        const g = Math.max(0, Math.min(255, codes[i + 3]));
        const b = Math.max(0, Math.min(255, codes[i + 4]));
        const rgb = `rgb(${r},${g},${b})`;
        if (isFg) {
          state.fgClass = '';
          state.fgStyle = `color:${rgb}`;
        } else {
          state.bgClass = '';
          state.bgStyle = `background-color:${rgb}`;
        }
        i += 4;
      }
    }
    i++;
  }
}

function renderChunk(text: string, state: AnsiState, queryLower: string): string {
  if (!text) return '';
  let inner = '';
  if (queryLower) {
    const lower = text.toLowerCase();
    let pos = 0;
    let idx = lower.indexOf(queryLower, pos);
    while (idx !== -1) {
      if (idx > pos) inner += escapeHtml(text.slice(pos, idx));
      inner += `<mark class="ci-search-hit">${escapeHtml(text.slice(idx, idx + queryLower.length))}</mark>`;
      pos = idx + queryLower.length;
      idx = lower.indexOf(queryLower, pos);
    }
    if (pos < text.length) inner += escapeHtml(text.slice(pos));
  } else {
    inner = escapeHtml(text);
  }

  const classes: string[] = [];
  if (state.bold) classes.push('ansi-bold');
  if (state.dim) classes.push('ansi-dim');
  if (state.italic) classes.push('ansi-italic');
  if (state.underline) classes.push('ansi-underline');
  if (state.fgClass) classes.push(state.fgClass);
  if (state.bgClass) classes.push(state.bgClass);

  const styles: string[] = [];
  if (state.fgStyle) styles.push(state.fgStyle);
  if (state.bgStyle) styles.push(state.bgStyle);

  if (classes.length === 0 && styles.length === 0) return inner;
  const clsAttr = classes.length ? ` class="${classes.join(' ')}"` : '';
  const styleAttr = styles.length ? ` style="${styles.join(';')}"` : '';
  return `<span${clsAttr}${styleAttr}>${inner}</span>`;
}

export function renderAnsiLine(line: string, query = ''): string {
  const cleaned = line.replace(NON_SGR_RE, '');
  const queryLower = query.trim().toLowerCase();
  const state = emptyState();
  let out = '';
  let lastIndex = 0;
  SGR_RE.lastIndex = 0;
  let match: RegExpExecArray | null;

  while ((match = SGR_RE.exec(cleaned)) !== null) {
    if (match.index > lastIndex) {
      out += renderChunk(cleaned.slice(lastIndex, match.index), state, queryLower);
    }
    const raw = match[1];
    const codes = raw === '' ? [0] : raw.split(';').map((n) => (n === '' ? 0 : parseInt(n, 10)));
    applyCodes(state, codes);
    lastIndex = SGR_RE.lastIndex;
  }

  if (lastIndex < cleaned.length) {
    out += renderChunk(cleaned.slice(lastIndex), state, queryLower);
  }
  return out || '&nbsp;';
}
