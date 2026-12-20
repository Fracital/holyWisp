/**
 * Zero-dependency deterministic 1200x630 PNG poster generator for Open Graph / Twitter cards.
 * Uses node:zlib deflateSync + CRC-32 and an embedded 5x7 monospace bitmap font.
 */
import zlib from "node:zlib";

const CRC_TABLE = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
  let c = i;
  for (let k = 0; k < 8; k++) c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
  CRC_TABLE[i] = c >>> 0;
}

function crc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function pngChunk(type, data) {
  const typeBuf = Buffer.from(type, "ascii");
  const lenBuf = Buffer.alloc(4);
  lenBuf.writeUInt32BE(data.length, 0);
  const crcBuf = Buffer.alloc(4);
  crcBuf.writeUInt32BE(crc32(Buffer.concat([typeBuf, data])), 0);
  return Buffer.concat([lenBuf, typeBuf, data, crcBuf]);
}

// Compact 5x7 uppercase/symbol bitmap glyphs.
const FONT = {
  " ": [0, 0, 0, 0, 0, 0, 0],
  A: [14, 17, 17, 31, 17, 17, 17],
  B: [30, 17, 17, 30, 17, 17, 30],
  C: [14, 17, 16, 16, 16, 17, 14],
  D: [30, 17, 17, 17, 17, 17, 30],
  E: [31, 16, 16, 30, 16, 16, 31],
  F: [31, 16, 16, 30, 16, 16, 16],
  G: [14, 17, 16, 23, 17, 17, 15],
  H: [17, 17, 17, 31, 17, 17, 17],
  I: [14, 4, 4, 4, 4, 4, 14],
  J: [7, 2, 2, 2, 18, 18, 12],
  K: [17, 18, 20, 24, 20, 18, 17],
  L: [16, 16, 16, 16, 16, 16, 31],
  M: [17, 27, 21, 21, 17, 17, 17],
  N: [17, 25, 21, 19, 17, 17, 17],
  O: [14, 17, 17, 17, 17, 17, 14],
  P: [30, 17, 17, 30, 16, 16, 16],
  Q: [14, 17, 17, 17, 21, 18, 13],
  R: [30, 17, 17, 30, 20, 18, 17],
  S: [15, 16, 16, 14, 1, 1, 30],
  T: [31, 4, 4, 4, 4, 4, 4],
  U: [17, 17, 17, 17, 17, 17, 14],
  V: [17, 17, 17, 17, 17, 10, 4],
  W: [17, 17, 17, 21, 21, 27, 17],
  X: [17, 17, 10, 4, 10, 17, 17],
  Y: [17, 17, 10, 4, 4, 4, 4],
  Z: [31, 1, 2, 4, 8, 16, 31],
  "0": [14, 17, 19, 21, 25, 17, 14],
  "1": [4, 12, 4, 4, 4, 4, 14],
  "2": [14, 17, 1, 6, 8, 16, 31],
  "3": [30, 1, 1, 14, 1, 1, 30],
  "4": [2, 6, 10, 18, 31, 2, 2],
  "5": [31, 16, 16, 30, 1, 1, 30],
  "6": [14, 16, 16, 30, 17, 17, 14],
  "7": [31, 1, 2, 4, 8, 8, 8],
  "8": [14, 17, 17, 14, 17, 17, 14],
  "9": [14, 17, 17, 15, 1, 1, 14],
  "-": [0, 0, 0, 31, 0, 0, 0],
  "_": [0, 0, 0, 0, 0, 0, 31],
  ".": [0, 0, 0, 0, 0, 12, 12],
  "/": [1, 2, 2, 4, 8, 8, 16],
  ":": [0, 12, 12, 0, 12, 12, 0],
  "@": [14, 17, 23, 21, 23, 16, 14],
  "+": [0, 4, 4, 31, 4, 4, 0],
};

function drawRect(raw, stride, w, h, x0, y0, rw, rh, rgb) {
  const xStart = Math.max(0, x0 | 0);
  const yStart = Math.max(0, y0 | 0);
  const xEnd = Math.min(w, (x0 + rw) | 0);
  const yEnd = Math.min(h, (y0 + rh) | 0);
  for (let y = yStart; y < yEnd; y++) {
    let idx = y * stride + 1 + xStart * 3;
    for (let x = xStart; x < xEnd; x++) {
      raw[idx++] = rgb[0];
      raw[idx++] = rgb[1];
      raw[idx++] = rgb[2];
    }
  }
}

function drawText(raw, stride, w, h, text, x0, y0, scale, rgb) {
  const up = String(text || "").toUpperCase();
  let x = x0;
  for (let i = 0; i < up.length; i++) {
    const ch = up[i];
    const glyph = FONT[ch] || FONT[" "];
    for (let row = 0; row < 7; row++) {
      const bits = glyph[row];
      for (let col = 0; col < 5; col++) {
        if ((bits >> (4 - col)) & 1) {
          drawRect(raw, stride, w, h, x + col * scale, y0 + row * scale, scale, scale, rgb);
        }
      }
    }
    x += 6 * scale;
    if (x >= w - 40) break;
  }
}

export function renderPosterPng({ title, subtitle = "PM.ELI.GIFT", version = "", accent = [17, 17, 17] }) {
  const w = 1200;
  const h = 630;
  const stride = 1 + w * 3;
  const raw = Buffer.alloc(stride * h);
  const bg = [250, 250, 250];
  const fg = [17, 17, 17];
  const muted = [102, 102, 102];
  const line = [218, 218, 218];

  for (let y = 0; y < h; y++) {
    const rowOff = y * stride;
    raw[rowOff] = 0;
    for (let x = 0; x < w; x++) {
      const idx = rowOff + 1 + x * 3;
      raw[idx] = bg[0];
      raw[idx + 1] = bg[1];
      raw[idx + 2] = bg[2];
    }
  }

  // Minimal frame matching pm.eli.gift monospace design.
  drawRect(raw, stride, w, h, 48, 48, w - 96, 3, fg);
  drawRect(raw, stride, w, h, 48, h - 51, w - 96, 3, line);
  drawRect(raw, stride, w, h, 48, 48, 12, 120, accent);

  // Subtle horizontal rule.
  drawRect(raw, stride, w, h, 84, 340, w - 168, 2, line);

  const safeTitle = String(title || "PM.ELI.GIFT").slice(0, 22);
  const titleScale = safeTitle.length > 15 ? 7 : 9;
  drawText(raw, stride, w, h, "PM.ELI.GIFT", 84, 86, 4, muted);
  drawText(raw, stride, w, h, safeTitle, 84, 185, titleScale, fg);
  drawText(raw, stride, w, h, String(subtitle).slice(0, 38), 84, 385, 4, muted);
  if (version) {
    drawText(raw, stride, w, h, `V${version}`, 84, 470, 5, fg);
  }
  drawText(raw, stride, w, h, "HOLYWISP INSTALL", 84, 535, 3, muted);

  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8; // bit depth
  ihdr[9] = 2; // RGB
  ihdr[10] = 0;
  ihdr[11] = 0;
  ihdr[12] = 0;

  const sig = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);
  const idat = zlib.deflateSync(raw, { level: 6 });
  return Buffer.concat([
    sig,
    pngChunk("IHDR", ihdr),
    pngChunk("IDAT", idat),
    pngChunk("IEND", Buffer.alloc(0)),
  ]);
}
