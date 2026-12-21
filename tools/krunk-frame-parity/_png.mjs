/**
 * Pure Node.js PNG decoder (zero dependencies, uses node:zlib).
 * Decodes 8-bit PNG images (Grayscale, RGB, Indexed, Grayscale+Alpha, RGBA)
 * into an RGBA Uint8Array for exact pixel diffing and SSIM calculation.
 */

import fs from "node:fs";
import zlib from "node:zlib";

const PNG_SIG = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);

function paethPredictor(a, b, c) {
  const p = a + b - c;
  const pa = Math.abs(p - a);
  const pb = Math.abs(p - b);
  const pc = Math.abs(p - c);
  if (pa <= pb && pa <= pc) return a;
  if (pb <= pc) return b;
  return c;
}

export function decodePngFile(filePath) {
  return decodePngBuffer(fs.readFileSync(filePath));
}

export function decodePngBuffer(buf) {
  if (buf.length < 33 || !buf.subarray(0, 8).equals(PNG_SIG)) {
    throw new Error("Invalid PNG signature");
  }

  let offset = 8;
  let width = 0;
  let height = 0;
  let bitDepth = 0;
  let colorType = 0;
  let interlace = 0;
  let palette = null;
  const idatChunks = [];

  while (offset + 12 <= buf.length) {
    const length = buf.readUInt32BE(offset);
    const type = buf.subarray(offset + 4, offset + 8).toString("ascii");
    const dataStart = offset + 8;
    const dataEnd = dataStart + length;
    if (dataEnd + 4 > buf.length) break;

    if (type === "IHDR") {
      width = buf.readUInt32BE(dataStart);
      height = buf.readUInt32BE(dataStart + 4);
      bitDepth = buf[dataStart + 8];
      colorType = buf[dataStart + 9];
      interlace = buf[dataStart + 12];
    } else if (type === "PLTE") {
      palette = buf.subarray(dataStart, dataEnd);
    } else if (type === "IDAT") {
      idatChunks.push(buf.subarray(dataStart, dataEnd));
    } else if (type === "IEND") {
      break;
    }
    offset = dataEnd + 4;
  }

  if (width <= 0 || height <= 0) {
    throw new Error("PNG missing valid IHDR");
  }
  if (bitDepth !== 8) {
    throw new Error(`Unsupported PNG bitDepth=${bitDepth} (expected 8)`);
  }
  if (interlace !== 0) {
    throw new Error(`Unsupported interlaced PNG (interlace=${interlace})`);
  }

  const channelsByType = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 };
  const bpp = channelsByType[colorType];
  if (!bpp) {
    throw new Error(`Unsupported PNG colorType=${colorType}`);
  }

  const raw = zlib.inflateSync(Buffer.concat(idatChunks));
  const stride = width * bpp;
  const expected = height * (stride + 1);
  if (raw.length < expected) {
    throw new Error(`Truncated PNG IDAT: got ${raw.length}, expected ${expected}`);
  }

  const recon = new Uint8Array(height * stride);
  for (let y = 0; y < height; y++) {
    const rowIn = y * (stride + 1);
    const filter = raw[rowIn];
    const rowOut = y * stride;
    const prevOut = (y - 1) * stride;

    for (let x = 0; x < stride; x++) {
      const xVal = raw[rowIn + 1 + x];
      const a = x >= bpp ? recon[rowOut + x - bpp] : 0;
      const b = y > 0 ? recon[prevOut + x] : 0;
      const c = x >= bpp && y > 0 ? recon[prevOut + x - bpp] : 0;

      let v;
      if (filter === 0) v = xVal;
      else if (filter === 1) v = (xVal + a) & 0xff;
      else if (filter === 2) v = (xVal + b) & 0xff;
      else if (filter === 3) v = (xVal + ((a + b) >> 1)) & 0xff;
      else if (filter === 4) v = (xVal + paethPredictor(a, b, c)) & 0xff;
      else throw new Error(`Unknown PNG filter type ${filter}`);

      recon[rowOut + x] = v;
    }
  }

  const rgba = new Uint8Array(width * height * 4);
  if (colorType === 6) {
    rgba.set(recon);
  } else if (colorType === 2) {
    for (let i = 0, j = 0; i < recon.length; i += 3, j += 4) {
      rgba[j] = recon[i];
      rgba[j + 1] = recon[i + 1];
      rgba[j + 2] = recon[i + 2];
      rgba[j + 3] = 255;
    }
  } else if (colorType === 0) {
    for (let i = 0, j = 0; i < recon.length; i += 1, j += 4) {
      const g = recon[i];
      rgba[j] = g;
      rgba[j + 1] = g;
      rgba[j + 2] = g;
      rgba[j + 3] = 255;
    }
  } else if (colorType === 4) {
    for (let i = 0, j = 0; i < recon.length; i += 2, j += 4) {
      const g = recon[i];
      rgba[j] = g;
      rgba[j + 1] = g;
      rgba[j + 2] = g;
      rgba[j + 3] = recon[i + 1];
    }
  } else if (colorType === 3) {
    if (!palette) throw new Error("Indexed PNG missing PLTE chunk");
    for (let i = 0, j = 0; i < recon.length; i += 1, j += 4) {
      const idx = recon[i] * 3;
      rgba[j] = palette[idx] ?? 0;
      rgba[j + 1] = palette[idx + 1] ?? 0;
      rgba[j + 2] = palette[idx + 2] ?? 0;
      rgba[j + 3] = 255;
    }
  }

  return { width, height, data: rgba };
}
