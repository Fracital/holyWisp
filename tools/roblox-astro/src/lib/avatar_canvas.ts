/**
 * 2D Layered <canvas> Avatar / Try-On Renderer (strict TypeScript).
 * Draws R6/R15 rig body parts, head/torso/limb colors, height/width scales,
 * and equipped hat/shirt/pants/gear layers live on a 2D canvas.
 */

export interface AvatarRenderSpec {
  rigType: 'R6' | 'R15';
  headColor?: string;
  torsoColor?: string;
  leftArmColor?: string;
  rightArmColor?: string;
  leftLegColor?: string;
  rightLegColor?: string;
  heightScale?: number;
  widthScale?: number;
  wearing?: string[];
}

function hashColor(key: string): string {
  let h = 2166136261;
  for (let i = 0; i < key.length; i++) {
    h ^= key.charCodeAt(i);
    h = Math.imul(h, 16777619);
  }
  const hue = Math.abs(h) % 360;
  return `hsl(${hue}, 68%, 46%)`;
}

function roundRect(
  ctx: CanvasRenderingContext2D,
  x: number,
  y: number,
  w: number,
  h: number,
  r: number,
): void {
  const rad = Math.min(r, w / 2, h / 2);
  ctx.beginPath();
  ctx.moveTo(x + rad, y);
  ctx.arcTo(x + w, y, x + w, y + h, rad);
  ctx.arcTo(x + w, y + h, x, y + h, rad);
  ctx.arcTo(x, y + h, x, y, rad);
  ctx.arcTo(x, y, x + w, y, rad);
  ctx.closePath();
}

export function renderAvatarCanvas(
  canvas: HTMLCanvasElement,
  spec: AvatarRenderSpec,
): void {
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  const W = canvas.width;
  const H = canvas.height;
  ctx.clearRect(0, 0, W, H);

  // Subtle studio backdrop gradient + ground shadow
  const bg = ctx.createLinearGradient(0, 0, 0, H);
  bg.addColorStop(0, '#eef1f6');
  bg.addColorStop(1, '#d8dde6');
  ctx.fillStyle = bg;
  ctx.fillRect(0, 0, W, H);

  const cx = W / 2;
  const hScale = Math.max(0.85, Math.min(1.15, spec.heightScale ?? 1.0));
  const wScale = Math.max(0.85, Math.min(1.15, spec.widthScale ?? 1.0));
  const isR15 = spec.rigType === 'R15';
  const r = isR15 ? 8 : 3;

  const headColor = spec.headColor || '#f5cd30';
  const torsoColor = spec.torsoColor || '#0d69ac';
  const armL = spec.leftArmColor || '#f5cd30';
  const armR = spec.rightArmColor || '#f5cd30';
  const legL = spec.leftLegColor || '#4b974b';
  const legR = spec.rightLegColor || '#4b974b';
  const items = spec.wearing || [];

  // Ground shadow
  ctx.fillStyle = 'rgba(25, 27, 29, 0.14)';
  ctx.beginPath();
  ctx.ellipse(cx, H - 30, 56 * wScale, 11, 0, 0, Math.PI * 2);
  ctx.fill();

  const unit = Math.min(W / 240, H / 320);
  const headW = 46 * unit * wScale;
  const headH = 44 * unit * hScale;
  const torsoW = 72 * unit * wScale;
  const torsoH = 82 * unit * hScale;
  const armW = 30 * unit * wScale;
  const armH = 80 * unit * hScale;
  const legW = 33 * unit * wScale;
  const legH = 86 * unit * hScale;

  const baseBottom = H - 34;
  const legY = baseBottom - legH;
  const torsoY = legY - torsoH - (isR15 ? 3 : 1);
  const headY = torsoY - headH - (isR15 ? 4 : 2);
  const gap = isR15 ? 4 : 2;

  ctx.strokeStyle = 'rgba(25, 27, 29, 0.22)';
  ctx.lineWidth = 1.5;

  // Legs (with pants layer if equipped)
  const hasPants = items.find((k) => /pant|jean|short|trouser/i.test(k));
  const legFillL = hasPants ? hashColor(hasPants) : legL;
  const legFillR = hasPants ? hashColor(hasPants) : legR;

  roundRect(ctx, cx - legW - gap / 2, legY, legW, legH, r);
  ctx.fillStyle = legFillL;
  ctx.fill();
  ctx.stroke();

  roundRect(ctx, cx + gap / 2, legY, legW, legH, r);
  ctx.fillStyle = legFillR;
  ctx.fill();
  ctx.stroke();

  if (isR15) {
    // R15 knee joints
    ctx.strokeStyle = 'rgba(25, 27, 29, 0.14)';
    ctx.beginPath();
    ctx.moveTo(cx - legW - gap / 2 + 2, legY + legH * 0.5);
    ctx.lineTo(cx - gap / 2 - 2, legY + legH * 0.5);
    ctx.moveTo(cx + gap / 2 + 2, legY + legH * 0.5);
    ctx.lineTo(cx + legW + gap / 2 - 2, legY + legH * 0.5);
    ctx.stroke();
    ctx.strokeStyle = 'rgba(25, 27, 29, 0.22)';
  }

  // Torso (with shirt layer if equipped)
  const hasShirt = items.find((k) => /shirt|hoodie|jacket|coat|armor|vest|cape/i.test(k));
  roundRect(ctx, cx - torsoW / 2, torsoY, torsoW, torsoH, r);
  ctx.fillStyle = hasShirt ? hashColor(hasShirt) : torsoColor;
  ctx.fill();
  ctx.stroke();

  // Arms
  roundRect(ctx, cx - torsoW / 2 - armW - gap, torsoY, armW, armH, r);
  ctx.fillStyle = armL;
  ctx.fill();
  ctx.stroke();

  roundRect(ctx, cx + torsoW / 2 + gap, torsoY, armW, armH, r);
  ctx.fillStyle = armR;
  ctx.fill();
  ctx.stroke();

  // Head
  roundRect(ctx, cx - headW / 2, headY, headW, headH, Math.min(14, headW * 0.32));
  ctx.fillStyle = headColor;
  ctx.fill();
  ctx.stroke();

  // Classic face (eyes + smile)
  ctx.fillStyle = '#191b1d';
  const eyeY = headY + headH * 0.42;
  ctx.beginPath();
  ctx.arc(cx - headW * 0.18, eyeY, 2.8 * unit, 0, Math.PI * 2);
  ctx.arc(cx + headW * 0.18, eyeY, 2.8 * unit, 0, Math.PI * 2);
  ctx.fill();
  ctx.beginPath();
  ctx.strokeStyle = '#191b1d';
  ctx.lineWidth = 2 * unit;
  ctx.arc(cx, headY + headH * 0.55, headW * 0.18, 0.15 * Math.PI, 0.85 * Math.PI);
  ctx.stroke();

  // Hat / crown / helmet / valkyrie accessory layer
  const hatItem = items.find((k) => /hat|cap|crown|helm|valk|fedora|hood|hair/i.test(k)) || items[0];
  if (hatItem) {
    const hatColor = hashColor(hatItem);
    ctx.fillStyle = hatColor;
    ctx.strokeStyle = 'rgba(25, 27, 29, 0.35)';
    ctx.lineWidth = 1.5;
    roundRect(ctx, cx - headW * 0.65, headY - 8 * unit, headW * 1.3, 10 * unit, 4);
    ctx.fill();
    ctx.stroke();
    roundRect(ctx, cx - headW * 0.46, headY - 24 * unit, headW * 0.92, 18 * unit, 5);
    ctx.fill();
    ctx.stroke();
  }

  // Gear layer (sword / staff / tool in right hand)
  const gearItem = items.find((k) => /sword|blade|gear|staff|wand|blaster|tool/i.test(k));
  if (gearItem) {
    const gx = cx + torsoW / 2 + gap + armW * 0.5;
    const gy = torsoY + armH - 8 * unit;
    ctx.save();
    ctx.translate(gx, gy);
    ctx.rotate(-0.45);
    ctx.fillStyle = '#494d5a';
    ctx.fillRect(-3 * unit, 0, 6 * unit, 14 * unit);
    ctx.fillStyle = hashColor(gearItem);
    ctx.fillRect(-10 * unit, -3 * unit, 20 * unit, 5 * unit);
    ctx.fillStyle = '#cfd5df';
    ctx.fillRect(-3 * unit, -44 * unit, 6 * unit, 41 * unit);
    ctx.restore();
  }

  // Rig pill tag
  ctx.fillStyle = 'rgba(25, 27, 29, 0.72)';
  roundRect(ctx, 10, 10, 44, 20, 10);
  ctx.fill();
  ctx.fillStyle = '#ffffff';
  ctx.font = '700 11px "Builder Sans", sans-serif';
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  ctx.fillText(spec.rigType, 32, 20);
}
