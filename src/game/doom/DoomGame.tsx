import { useEffect, useRef, useState } from 'react';
import { fs } from 'quantra-api';
import { TEX, GUN_W, GUN_H, makeBrick, makeTech, makeSkull, makeDemon, makeBarrel, makeGun } from './tex';
import { Sfx } from './sfx';

// HELLFORGE — a complete Doom-style raycasting FPS inside WebView2.
// Software renderer into a 480x270 framebuffer (CSS-scaled), DDA raycast
// walls, z-buffered sprites, synthesized audio, wave progression, and a
// persistent best score via the native quantra fs bridge.

const SW = 480, SH = 270;
const SCORES = '$CWD/data/hellforge-scores.json';

// #=brick  %=tech  +=skull  .=floor  E=demon spawn  B=barrel  P=player
const MAP_STR = [
  '################',
  '#......#.......#',
  '#..E...#..E....#',
  '#......#.......#',
  '#..##..+..##...#',
  '#..#...%..#....#',
  '#..#...%..#.B..#',
  '#..#...%..#....#',
  '##.####.###.####',
  '#....E.......E.#',
  '#.B.....##.....#',
  '#......#..#....#',
  '###.####..#..###',
  '#...E.........E#',
  '#.....P....B...#',
  '################',
];
const MW = MAP_STR[0].length, MH = MAP_STR.length;
const MAP: string[] = [];
for (let y = 0; y < MH; y++) for (let x = 0; x < MW; x++) MAP.push(MAP_STR[y][x]);
const cell = (x: number, y: number) =>
  (x < 0 || y < 0 || x >= MW || y >= MH) ? '#' : MAP[y * MW + x];
const solid = (c: string) => c === '#' || c === '%' || c === '+';

interface Demon { x: number; y: number; hp: number; pain: number; die: number; atk: number; growlT: number; }
interface Pickup { x: number; y: number; }

const FOV = Math.PI / 3;

export default function DoomGame() {
  const mountRef = useRef<HTMLDivElement>(null);
  const [hud, setHud] = useState({ hp: 100, ammo: 50, score: 0, best: 0, wave: 1, fps: 0 });
  const [state, setState] = useState<'ready' | 'playing' | 'dead'>('ready');
  const stateRef = useRef(state);
  stateRef.current = state;
  const startRef = useRef<() => void>(() => {});

  useEffect(() => {
    const mount = mountRef.current!;
    const cv = document.createElement('canvas');
    cv.width = SW; cv.height = SH;
    cv.style.cssText = 'width:100%;height:100%;image-rendering:pixelated;cursor:crosshair;display:block;';
    mount.appendChild(cv);
    const g = cv.getContext('2d')!;
    const fb = g.createImageData(SW, SH);
    const px32 = new Uint32Array(fb.data.buffer);
    const zbuf = new Float32Array(SW);
    const sfx = new Sfx();

    const walls: Record<string, Uint32Array> = {
      '#': makeBrick(), '%': makeTech(), '+': makeSkull(),
    };
    const texDemon = makeDemon(false), texDemonPain = makeDemon(true);
    const texBarrel = makeBarrel();
    const texGun = makeGun(false), texGunFire = makeGun(true);

    // pre-bake ceiling/floor rows (simple gradient)
    const ceilRow = new Uint32Array(SH / 2), floorRow = new Uint32Array(SH - SH / 2);
    for (let y = 0; y < SH / 2; y++) {
      const v = 8 + (y / (SH / 2)) * 26;
      ceilRow[y] = 255 << 24 | (v * 0.9) << 16 | v * 0.8 << 8 | v;
    }
    for (let y = 0; y < SH - SH / 2; y++) {
      const v = 14 + (y / (SH - SH / 2)) * 40;
      floorRow[y] = 255 << 24 | v * 0.55 << 16 | v * 0.55 << 8 | v * 0.5;
    }

    let px = 0, py = 0, ang = 0, hp = 100, ammo = 50, score = 0, best = 0, wave = 1;
    let demons: Demon[] = [], pickups: Pickup[] = [];
    let hurtFlash = 0, muzzle = 0, bobT = 0, shotCd = 0;
    let fpsAcc = 0, fpsN = 0, fpsShown = 0;
    const keys = new Set<string>();
    let disposed = false, raf = 0, last = performance.now();

    for (let y = 0; y < MH; y++) for (let x = 0; x < MW; x++) {
      const c = cell(x, y);
      if (c === 'P') { px = x + 0.5; py = y + 0.5; MAP[y * MW + x] = '.'; }
      if (c === 'E') MAP[y * MW + x] = '.';
      if (c === 'B') { pickups.push({ x: x + 0.5, y: y + 0.5 }); MAP[y * MW + x] = '.'; }
    }

    const spawnWave = (n: number) => {
      const spots: [number, number][] = [];
      for (let y = 0; y < MH; y++) for (let x = 0; x < MW; x++)
        if (cell(x, y) === '.' && Math.hypot(x + 0.5 - px, y + 0.5 - py) > 5)
          spots.push([x + 0.5, y + 0.5]);
      demons = [];
      const count = Math.min(3 + n * 2, spots.length);
      for (let i = 0; i < count; i++) {
        const idx = Math.floor(Math.random() * spots.length);
        const [x, y] = spots.splice(idx, 1)[0];
        demons.push({ x, y, hp: 3, pain: 0, die: 0, atk: 0, growlT: 1 + Math.random() * 3 });
      }
      pickups = pickups.filter(p => Math.hypot(p.x - px, p.y - py) > 2);
      if (wave > 1) sfx.startMusic();
    };

    const los = (x0: number, y0: number, x1: number, y1: number) => {
      const dx = x1 - x0, dy = y1 - y0, dist = Math.hypot(dx, dy);
      const steps = Math.ceil(dist * 4);
      for (let i = 1; i < steps; i++) {
        const t = i / steps;
        if (solid(cell(Math.floor(x0 + dx * t), Math.floor(y0 + dy * t)))) return false;
      }
      return true;
    };

    const tryMove = (nx: number, ny: number) => {
      const r = 0.22;
      if (!solid(cell(Math.floor(nx + (nx > px ? r : -r)), Math.floor(py)))) px = nx;
      if (!solid(cell(Math.floor(px), Math.floor(ny + (ny > py ? r : -r))))) py = ny;
    };

    // ---- input ----
    const kd = (e: KeyboardEvent) => {
      keys.add(e.key.toLowerCase());
      if (e.key === ' ' && stateRef.current === 'playing') shoot();
      if (e.key === ' ' && stateRef.current !== 'playing') startRef.current();
    };
    const ku = (e: KeyboardEvent) => keys.delete(e.key.toLowerCase());
    const md = (e: MouseEvent) => { if (e.button === 0 && stateRef.current === 'playing') shoot(); };
    const mm = (e: MouseEvent) => {
      if (document.pointerLockElement === cv && stateRef.current === 'playing')
        ang += e.movementX * 0.0026;
    };
    const click = () => { if (stateRef.current === 'playing') cv.requestPointerLock(); };
    window.addEventListener('keydown', kd);
    window.addEventListener('keyup', ku);
    cv.addEventListener('mousedown', md);
    cv.addEventListener('click', click);
    window.addEventListener('mousemove', mm);

    const shoot = () => {
      if (shotCd > 0 || ammo <= 0) return;
      shotCd = 0.22; muzzle = 0.09; ammo--;
      sfx.shot();
      // hitscan: nearest demon within a small cone
      let bestD = Infinity, hit: Demon | null = null;
      for (const d of demons) {
        if (d.die > 0) continue;
        const dx = d.x - px, dy = d.y - py;
        const dist = Math.hypot(dx, dy);
        const da = Math.abs(Math.atan2(Math.sin(Math.atan2(dy, dx) - ang), Math.cos(Math.atan2(dy, dx) - ang)));
        if (da < 0.09 && dist < bestD && los(px, py, d.x, d.y)) { bestD = dist; hit = d; }
      }
      if (hit) {
        hit.hp--; hit.pain = 0.25;
        sfx.hit();
        if (hit.hp <= 0) { hit.die = 0.5; score += 100; sfx.demonDie(); }
      }
    };

    try { fs.readTextFile(SCORES).then(t => { best = JSON.parse(t).best || 0; }); } catch { }

    // ---- per-frame ----
    const frame = (now: number) => {
      if (disposed) return;
      raf = requestAnimationFrame(frame);
      const dt = Math.min((now - last) / 1000, 0.05);
      last = now;
      fpsAcc += 1 / Math.max(dt, 1e-4); fpsN++;
      if (fpsN >= 30) { fpsShown = Math.round(fpsAcc / fpsN); fpsAcc = 0; fpsN = 0; }

      // ceiling + floor
      for (let y = 0; y < SH / 2; y++) px32.fill(ceilRow[y], y * SW, y * SW + SW);
      for (let y = 0; y < SH - SH / 2; y++) px32.fill(floorRow[y], (SH / 2 + y) * SW, (SH / 2 + y) * SW + SW);

      const dirX = Math.cos(ang), dirY = Math.sin(ang);
      const plX = -dirY * Math.tan(FOV / 2), plY = dirX * Math.tan(FOV / 2);

      // wall columns
      for (let x = 0; x < SW; x++) {
        const camX = 2 * x / SW - 1;
        const rdx = dirX + plX * camX, rdy = dirY + plY * camX;
        let mx = Math.floor(px), my = Math.floor(py);
        const ddx = Math.abs(1 / rdx), ddy = Math.abs(1 / rdy);
        let sx: number, sy: number, sdx: number, sdy: number;
        if (rdx < 0) { sx = -1; sdx = (px - mx) * ddx; } else { sx = 1; sdx = (mx + 1 - px) * ddx; }
        if (rdy < 0) { sy = -1; sdy = (py - my) * ddy; } else { sy = 1; sdy = (my + 1 - py) * ddy; }
        let side = 0, c = '#', guard = 0;
        while (guard++ < 64) {
          if (sdx < sdy) { sdx += ddx; mx += sx; side = 0; } else { sdy += ddy; my += sy; side = 1; }
          c = cell(mx, my);
          if (solid(c)) break;
        }
        const dist = Math.max(0.01, side === 0 ? sdx - ddx : sdy - ddy);
        zbuf[x] = dist;
        const lineH = Math.min(SH * 4, SH / dist);
        const wallX = side === 0 ? py + dist * rdy : px + dist * rdx;
        const tex = walls[c] || walls['#'];
        const texX = Math.min(TEX - 1, Math.floor((wallX - Math.floor(wallX)) * TEX));
        const shade = Math.max(0.25, 1 - dist / 16) * (side === 1 ? 0.7 : 1);
        const y0 = Math.floor(SH / 2 - lineH / 2), y1 = Math.floor(SH / 2 + lineH / 2);
        for (let y = Math.max(0, y0); y < Math.min(SH, y1); y++) {
          const texY = Math.min(TEX - 1, Math.floor(((y - y0) / (y1 - y0)) * TEX));
          const c0 = tex[texY * TEX + texX];
          const r = (c0 & 255) * shade, g0 = ((c0 >> 8) & 255) * shade, b = ((c0 >> 16) & 255) * shade;
          px32[y * SW + x] = 255 << 24 | b << 16 | g0 << 8 | r;
        }
      }

      if (stateRef.current === 'playing') {
        // movement
        const run = keys.has('shift') ? 1.7 : 1;
        let mx = 0, my = 0;
        if (keys.has('w') || keys.has('arrowup')) { mx += dirX; my += dirY; }
        if (keys.has('s') || keys.has('arrowdown')) { mx -= dirX; my -= dirY; }
        if (keys.has('a')) { mx += plX * -1.6; my += plY * -1.6; }
        if (keys.has('d')) { mx += plX * 1.6; my += plY * 1.6; }
        if (keys.has('arrowleft')) ang -= 2.2 * dt;
        if (keys.has('arrowright')) ang += 2.2 * dt;
        const ml = Math.hypot(mx, my);
        if (ml > 0) {
          const sp = 3.2 * run * dt;
          tryMove(px + mx / ml * sp, py + my / ml * sp);
          bobT += dt * 9;
        }
        shotCd -= dt; muzzle -= dt; hurtFlash -= dt;

        // demon AI
        for (const d of demons) {
          if (d.die > 0) { d.die -= dt; continue; }
          d.pain -= dt; d.atk -= dt; d.growlT -= dt;
          const dx = px - d.x, dy = py - d.y, dist = Math.hypot(dx, dy);
          if (d.growlT <= 0 && dist < 12) { sfx.growl(); d.growlT = 3 + Math.random() * 4; }
          if (dist < 10 && los(d.x, d.y, px, py)) {
            if (dist > 1.1 && d.pain <= 0) {
              const nx = d.x + dx / dist * 1.4 * dt, ny = d.y + dy / dist * 1.4 * dt;
              if (!solid(cell(Math.floor(nx), Math.floor(d.y)))) d.x = nx;
              if (!solid(cell(Math.floor(d.x), Math.floor(ny)))) d.y = ny;
            }
            if (dist < 1.4 && d.atk <= 0) {
              d.atk = 0.9; hp -= 9 + Math.random() * 8 | 0;
              hurtFlash = 0.35; sfx.hurt();
              if (hp <= 0) { hp = 0; die(); }
            }
          }
        }
        demons = demons.filter(d => d.die > -0.5 || d.die > 0);
        demons = demons.filter(d => !(d.die < 0));
        if (demons.length === 0) { wave++; score += 250; spawnWave(wave); sfx.pickup(); }

        // pickups (barrels → ammo+hp bonus on touch)
        for (let i = pickups.length - 1; i >= 0; i--) {
          if (Math.hypot(pickups[i].x - px, pickups[i].y - py) < 0.6) {
            pickups.splice(i, 1);
            ammo = Math.min(99, ammo + 12); hp = Math.min(100, hp + 10);
            score += 25; sfx.pickup();
          }
        }
      }

      // sprites (painters sort far→near)
      interface Spr { x: number; y: number; tex: Uint32Array; scale: number; sink: number; }
      const sprs: Spr[] = [
        ...pickups.map(p => ({ x: p.x, y: p.y, tex: texBarrel, scale: 0.7, sink: 0 })),
        ...demons.map(d => ({ x: d.x, y: d.y, tex: d.pain > 0 ? texDemonPain : texDemon, scale: 1, sink: d.die > 0 ? 1 - d.die / 0.5 : 0 })),
      ];
      for (const s of sprs) {
        const relX = s.x - px, relY = s.y - py;
        const invDet = 1 / (plX * dirY - dirX * plY);
        const tx = invDet * (dirY * relX - dirX * relY);
        const ty = invDet * (-plY * relX + plX * relY); // depth
        if (ty <= 0.1) continue;
        const scrX = Math.floor((SW / 2) * (1 + tx / ty));
        const h = Math.abs(SH / ty) * s.scale * (1 - s.sink * 0.9);
        const w = h;
        const y0 = Math.floor(SH / 2 - h / 2 + h * s.sink), y1 = y0 + h;
        const x0 = Math.floor(scrX - w / 2), x1 = x0 + w;
        for (let x = Math.max(0, x0); x < Math.min(SW, x1); x++) {
          if (ty >= zbuf[x]) continue;
          const texX = Math.min(TEX - 1, ((x - x0) / w * TEX) | 0);
          for (let y = Math.max(0, y0); y < Math.min(SH, y1); y++) {
            const texY = Math.min(TEX - 1, ((y - y0) / h * TEX) | 0);
            const c0 = s.tex[texY * TEX + texX];
            if ((c0 >>> 24) < 128) continue;
            const sh = Math.max(0.25, 1 - ty / 18);
            px32[y * SW + x] = 255 << 24 |
              (((c0 >> 16) & 255) * sh) << 16 | (((c0 >> 8) & 255) * sh) << 8 | ((c0 & 255) * sh);
          }
        }
      }

      // gun viewmodel
      const gunTex = muzzle > 0 ? texGunFire : texGun;
      const bobY = Math.sin(bobT) * 3, bobX = Math.cos(bobT * 0.5) * 4;
      const gscale = 2.2;
      const gx = Math.floor(SW / 2 - (GUN_W * gscale) / 2 + bobX), gy = Math.floor(SH - GUN_H * gscale + bobY);
      for (let y = 0; y < GUN_H * gscale; y++) {
        const sy = gy + y;
        if (sy < 0 || sy >= SH) continue;
        for (let x = 0; x < GUN_W * gscale; x++) {
          const sx2 = gx + x;
          if (sx2 < 0 || sx2 >= SW) continue;
          const c0 = gunTex[Math.min(GUN_H - 1, (y / gscale) | 0) * GUN_W + Math.min(GUN_W - 1, (x / gscale) | 0)];
          if ((c0 >>> 24) < 128) continue;
          px32[sy * SW + sx2] = c0;
        }
      }

      // crosshair
      for (const [cx, cy] of [[SW / 2 - 4, SH / 2], [SW / 2 + 4, SH / 2], [SW / 2, SH / 2 - 4], [SW / 2, SH / 2 + 4]])
        px32[cy * SW + cx] = 255 << 24 | 255 << 16;

      // hurt flash
      if (hurtFlash > 0) {
        const a = Math.min(120, hurtFlash * 400) | 0;
        for (let i = 0; i < px32.length; i++) {
          const p = px32[i];
          px32[i] = (Math.min(255, ((p >>> 24) || 255)) << 24) |
            ((((p >> 16) & 255) * (1 - a / 255) + 0) | 0) << 16 |
            ((((p >> 8) & 255) * (1 - a / 255)) | 0) << 8 |
            Math.min(255, ((p & 255) * (1 - a / 255) + a) | 0);
        }
      }

      g.putImageData(fb, 0, 0);
      if (stateRef.current === 'playing')
        setHud({ hp, ammo, score, best, wave, fps: fpsShown });
    };

    const die = () => {
      setState('dead');
      sfx.stopMusic();
      document.exitPointerLock?.();
      if (score > best) {
        best = score;
        fs.writeTextFile(SCORES, JSON.stringify({ best: score }), false).catch(() => {});
      }
    };

    startRef.current = () => {
      hp = 100; ammo = 50; score = 0; wave = 1;
      px = 8.5; py = 14.5; ang = -Math.PI / 2;
      spawnWave(1);
      sfx.ensure(); sfx.startMusic();
      cv.requestPointerLock?.();
      setState('playing');
    };

    raf = requestAnimationFrame(frame);
    return () => {
      disposed = true;
      cancelAnimationFrame(raf);
      sfx.stopMusic();
      window.removeEventListener('keydown', kd);
      window.removeEventListener('keyup', ku);
      window.removeEventListener('mousemove', mm);
      mount.removeChild(cv);
    };
  }, []);

  return (
    <div style={{ position: 'relative', border: '1px solid #23314f', borderRadius: 12, overflow: 'hidden', height: 560, background: '#000' }}>
      <div ref={mountRef} style={{ width: '100%', height: '100%' }} />
      {/* doom-style status bar */}
      <div style={{
        position: 'absolute', bottom: 0, left: 0, right: 0, display: 'flex', gap: '1.4rem',
        justifyContent: 'center', padding: '0.5rem 0', background: 'rgba(10,10,14,0.85)',
        borderTop: '2px solid #3a3a3a', fontFamily: 'ui-monospace,monospace', fontSize: '0.9rem',
        pointerEvents: 'none',
      }}>
        <span style={{ color: hud.hp > 40 ? '#34d399' : '#ef4444' }}>HP {hud.hp}%</span>
        <span style={{ color: '#fbbf24' }}>AMMO {hud.ammo}</span>
        <span style={{ color: '#38bdf8' }}>SCORE {hud.score}</span>
        <span style={{ color: '#c084fc' }}>WAVE {hud.wave}</span>
        <span style={{ color: '#64748b' }}>{hud.fps} FPS</span>
      </div>
      {state !== 'playing' && (
        <div style={{
          position: 'absolute', inset: 0, display: 'flex', flexDirection: 'column',
          alignItems: 'center', justifyContent: 'center', gap: '0.8rem',
          background: 'rgba(5,5,10,0.78)', backdropFilter: 'blur(3px)',
        }}>
          <div style={{
            fontSize: '2.4rem', fontWeight: 900, letterSpacing: '0.15em',
            background: 'linear-gradient(180deg,#f87171,#7f1d1d)',
            WebkitBackgroundClip: 'text', WebkitTextFillColor: 'transparent',
          }}>{state === 'dead' ? 'YOU DIED' : 'HELLFORGE'}</div>
          {state === 'dead' && (
            <div style={{ color: '#94a3b8', fontFamily: 'ui-monospace,monospace' }}>
              score {hud.score} · best {Math.max(hud.best, hud.score)} · wave {hud.wave}
            </div>
          )}
          <div style={{ color: '#94a3b8', fontSize: '0.8rem', textAlign: 'center', lineHeight: 1.6 }}>
            WASD move · mouse to aim (pointer lock) · click/SPACE to shoot<br />
            barrels restore ammo+hp · clear waves for +250
          </div>
          <button onClick={() => startRef.current()} style={{
            padding: '0.7rem 2rem', borderRadius: 8, border: '1px solid #f87171',
            background: 'rgba(248,113,113,0.15)', color: '#fca5a5',
            fontWeight: 800, fontSize: '1rem', cursor: 'pointer', letterSpacing: '0.1em',
          }}>{state === 'dead' ? 'RESPAWN' : 'ENTER THE FORGE'}</button>
          {state === 'dead' && <div style={{ color: '#34d399', fontSize: '0.72rem' }}>score persisted via quantra fs → data/hellforge-scores.json</div>}
        </div>
      )}
    </div>
  );
}
