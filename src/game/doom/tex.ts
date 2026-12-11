// Procedural textures & sprites for the raycaster — zero assets.
// Everything is generated into 64x64 Uint32Array pixel buffers (RGBA,
// little-endian: A<<24|B<<16|G<<8|R) so the engine can sample directly.

export const TEX = 64;

type U32 = Uint32Array;

const px = (buf: U32, x: number, y: number, r: number, g: number, b: number, a = 255) => {
  buf[(y & 63) * TEX + (x & 63)] = (a << 24) | (b << 16) | (g << 8) | r;
};

function rng(seed: number) {
  let s = seed >>> 0;
  return () => ((s = (s * 1664525 + 1013904223) >>> 0) / 4294967296);
}

// ---- wall textures -------------------------------------------------

export function makeBrick(seed = 7): U32 {
  const buf = new Uint32Array(TEX * TEX);
  const rand = rng(seed);
  for (let y = 0; y < TEX; y++) {
    for (let x = 0; x < TEX; x++) {
      const row = Math.floor(y / 8);
      const off = (row % 2) * 8;
      const mortar = (y % 8 === 0) || ((x + off) % 16 === 0);
      const v = mortar ? 40 : 90 + rand() * 50;
      px(buf, x, y, v + 30, v * 0.45, v * 0.35);
    }
  }
  return buf;
}

export function makeTech(seed = 13): U32 {
  const buf = new Uint32Array(TEX * TEX);
  const rand = rng(seed);
  for (let y = 0; y < TEX; y++)
    for (let x = 0; x < TEX; x++) {
      const panel = (x % 32 < 2) || (y % 32 < 2);
      const v = panel ? 30 : 55 + rand() * 40;
      const light = (y % 16 >= 6 && y % 16 <= 8) && (x % 32 > 8 && x % 32 < 24);
      px(buf, x, y, light ? 40 : v, light ? 220 : v, light ? 90 : v * 1.15);
    }
  return buf;
}

export function makeSkull(seed = 29): U32 {
  const buf = new Uint32Array(TEX * TEX);
  const rand = rng(seed);
  for (let y = 0; y < TEX; y++)
    for (let x = 0; x < TEX; x++) {
      const v = 45 + rand() * 30;
      px(buf, x, y, v, v * 0.9, v * 0.8);
    }
  // carved skull glyph in the middle
  for (let y = 16; y < 48; y++)
    for (let x = 18; x < 46; x++) {
      const dx = (x - 32) / 14, dy = (y - 32) / 16;
      const inHead = dx * dx + dy * dy < 1;
      const eye = ((x - 26) ** 2 + (y - 28) ** 2 < 9) || ((x - 38) ** 2 + (y - 28) ** 2 < 9);
      const nose = Math.abs(x - 32) < 2 && y > 32 && y < 40;
      const teeth = y >= 42 && y < 46 && x % 4 < 2;
      if (inHead) px(buf, x, y, 200, 190, 160);
      if (eye || nose) px(buf, x, y, 20, 10, 10);
      if (teeth && inHead) px(buf, x, y, 30, 25, 20);
    }
  return buf;
}

// ---- sprites (with transparency, alpha=0 = transparent) ------------

export function makeDemon(pain: boolean): U32 {
  const buf = new Uint32Array(TEX * TEX); // all zero = fully transparent
  const flash = pain ? 200 : 0;
  // horns
  for (let y = 8; y < 22; y++) {
    px(buf, 16 + (y - 8) / 2, y, 230, 200, 140);
    px(buf, 48 - (y - 8) / 2, y, 230, 200, 140);
  }
  // head/body mass
  for (let y = 10; y < 58; y++) {
    const t = (y - 10) / 48;
    const halfW = 8 + Math.sin(t * Math.PI) * 18 + t * 6;
    for (let x = 32 - halfW; x < 32 + halfW; x++) {
      const edge = Math.abs(x - 32) > halfW - 3;
      px(buf, x, y, Math.min(255, (edge ? 110 : 150) + flash), 30 + flash * 0.7, 25 + flash * 0.5);
    }
  }
  // eyes
  for (let y = 20; y < 26; y++)
    for (const cx of [24, 40])
      for (let x = cx; x < cx + 6; x++)
        px(buf, x, y, 255, 230, 40);
  // mouth + teeth
  for (let x = 24; x < 40; x++) px(buf, x, 44, 15, 5, 5);
  for (let x = 26; x < 39; x += 4) {
    px(buf, x, 45, 240, 240, 220); px(buf, x, 46, 240, 240, 220);
  }
  // claws
  for (let i = 0; i < 8; i++) {
    px(buf, 8 + i, 52 + i, 230, 200, 140);
    px(buf, 55 - i, 52 + i, 230, 200, 140);
  }
  return buf;
}

export function makeBarrel(): U32 {
  const buf = new Uint32Array(TEX * TEX);
  for (let y = 20; y < 62; y++)
    for (let x = 20; x < 44; x++) {
      const edge = x < 22 || x > 41;
      const stripe = y % 12 < 2;
      const r = stripe ? 200 : edge ? 60 : 100;
      const g = stripe ? 40 : edge ? 60 : 110;
      px(buf, x, y, r, g, 30);
    }
  // warning sign
  for (let y = 30; y < 40; y++) for (let x = 26; x < 38; x++) px(buf, x, y, 240, 220, 40);
  for (let x = 31; x < 33; x++) for (let y = 31; y < 38; y++) px(buf, x, y, 20, 20, 20);
  return buf;
}

// ---- weapon viewmodel (128x64, drawn at screen bottom) --------------

export const GUN_W = 128, GUN_H = 64;

export function makeGun(muzzle: boolean): U32 {
  const buf = new Uint32Array(GUN_W * GUN_H);
  const cx = GUN_W / 2;
  // twin barrels
  for (let y = 10; y < GUN_H; y++) {
    const t = y / GUN_H;
    const w = 8 + t * 14;
    for (let x = cx - w; x < cx + w; x++) {
      const edge = Math.abs(x - cx) > w - 4;
      px(buf, x, y, edge ? 60 : 90, edge ? 60 : 95, edge ? 65 : 100);
    }
  }
  // sight
  for (let y = 8; y < 16; y++) for (let x = cx - 2; x < cx + 2; x++) px(buf, x, y, 120, 120, 130);
  if (muzzle) {
    // muzzle flash — radial orange burst
    for (let y = 0; y < 22; y++)
      for (let x = cx - 16; x < cx + 16; x++) {
        const d = Math.hypot(x - cx, y - 8) / 18;
        if (d < 1) {
          const h = 1 - d;
          px(buf, x, y, 255, 140 + h * 115, 20 + h * 60, 200);
        }
      }
  }
  return buf;
}
