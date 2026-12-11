import { useEffect, useRef, useState } from 'react';
import * as THREE from 'three';
import { fs } from 'quantra-api';

// ASTEROID RUN — WebGL inside WebView2, high score persisted via the
// native quantra fs API ($CWD/data/scores.json). Controls: WASD/arrows
// to dodge, collect cyan orbs, survive. Difficulty ramps with distance.

const SCORES_FILE = '$CWD/data/scores.json';
const FIELD_X = 9;    // playable half-width
const FIELD_Y = 5.5;  // playable half-height
const SPAWN_Z = -90;  // asteroid spawn depth
const KILL_Z = 8;     // asteroid despawn depth

interface Rock { mesh: THREE.Object3D; vx: number; vy: number; vz: number; rx: number; ry: number; r: number; }

async function loadBest(): Promise<number> {
  try {
    const txt = await fs.readTextFile(SCORES_FILE);
    return (JSON.parse(txt).best as number) || 0;
  } catch { return 0; }
}
async function saveBest(best: number) {
  try { await fs.writeTextFile(SCORES_FILE, JSON.stringify({ best }), false); } catch { /* no bridge */ }
}

export default function AsteroidRun() {
  const mountRef = useRef<HTMLDivElement>(null);
  const [hud, setHud] = useState({ score: 0, best: 0, fps: 0, speed: 0 });
  const [state, setState] = useState<'ready' | 'playing' | 'dead'>('ready');
  const stateRef = useRef(state);
  stateRef.current = state;
  const scoreRef = useRef(0);
  const bestRef = useRef(0);
  const resetRef = useRef<() => void>(() => {});

  useEffect(() => {
    const mount = mountRef.current!;
    const W = mount.clientWidth, H = mount.clientHeight;

    const renderer = new THREE.WebGLRenderer({ antialias: true });
    renderer.setSize(W, H);
    renderer.setPixelRatio(Math.min(devicePixelRatio, 2));
    mount.appendChild(renderer.domElement);

    const scene = new THREE.Scene();
    scene.background = new THREE.Color(0x05070f);
    scene.fog = new THREE.Fog(0x05070f, 20, 110);
    const camera = new THREE.PerspectiveCamera(72, W / H, 0.1, 200);
    camera.position.set(0, 0, 6);

    scene.add(new THREE.AmbientLight(0x334466, 1.4));
    const sun = new THREE.DirectionalLight(0xaaccff, 2.2);
    sun.position.set(4, 6, 8);
    scene.add(sun);
    const rim = new THREE.PointLight(0x38bdf8, 30, 40);
    rim.position.set(0, 0, 4);
    scene.add(rim);

    // starfield
    const starGeo = new THREE.BufferGeometry();
    const starPos = new Float32Array(2200 * 3);
    for (let i = 0; i < 2200; i++) {
      starPos[i * 3] = (Math.random() - 0.5) * 160;
      starPos[i * 3 + 1] = (Math.random() - 0.5) * 100;
      starPos[i * 3 + 2] = -Math.random() * 140;
    }
    starGeo.setAttribute('position', new THREE.BufferAttribute(starPos, 3));
    const stars = new THREE.Points(starGeo,
      new THREE.PointsMaterial({ color: 0x9db8ff, size: 0.16, sizeAttenuation: true }));
    scene.add(stars);

    // ship — cone + engine glow
    const ship = new THREE.Group();
    const hull = new THREE.Mesh(
      new THREE.ConeGeometry(0.42, 1.3, 5),
      new THREE.MeshStandardMaterial({ color: 0x7dd3fc, metalness: 0.7, roughness: 0.25, emissive: 0x0c4a6e }));
    hull.rotation.x = -Math.PI / 2;
    ship.add(hull);
    const engine = new THREE.Mesh(
      new THREE.SphereGeometry(0.16, 8, 8),
      new THREE.MeshBasicMaterial({ color: 0xfb923c }));
    engine.position.z = 0.75;
    ship.add(engine);
    scene.add(ship);

    const rockGeo = new THREE.IcosahedronGeometry(1, 0);
    const rockMat = new THREE.MeshStandardMaterial({ color: 0x8a7f6a, metalness: 0.15, roughness: 0.9, flatShading: true });
    const orbGeo = new THREE.SphereGeometry(0.28, 12, 12);
    const orbMat = new THREE.MeshBasicMaterial({ color: 0x22d3ee });

    let rocks: Rock[] = [];
    let orbs: { mesh: THREE.Mesh }[] = [];
    let speed = 14, spawnT = 0, orbT = 0, t = 0;
    const keys = new Set<string>();
    const kd = (e: KeyboardEvent) => keys.add(e.key.toLowerCase());
    const ku = (e: KeyboardEvent) => keys.delete(e.key.toLowerCase());
    window.addEventListener('keydown', kd);
    window.addEventListener('keyup', ku);

    const onResize = () => {
      const w2 = mount.clientWidth, h2 = mount.clientHeight;
      camera.aspect = w2 / h2; camera.updateProjectionMatrix();
      renderer.setSize(w2, h2);
    };
    const ro = new ResizeObserver(onResize);
    ro.observe(mount);

    let raf = 0, last = performance.now(), fpsAcc = 0, fpsN = 0, fpsShown = 0;
    let disposed = false;

    const clearField = () => {
      for (const r of rocks) scene.remove(r.mesh);
      for (const o of orbs) scene.remove(o.mesh);
      rocks = []; orbs = [];
      ship.position.set(0, 0, 0);
      speed = 14; scoreRef.current = 0;
    };
    resetRef.current = clearField;

    const spawnRock = () => {
      const r = 0.5 + Math.random() * 1.3;
      const m = new THREE.Mesh(rockGeo, rockMat);
      m.scale.setScalar(r);
      m.position.set((Math.random() - 0.5) * 2 * (FIELD_X + 4),
                     (Math.random() - 0.5) * 2 * (FIELD_Y + 3), SPAWN_Z);
      scene.add(m);
      rocks.push({ mesh: m, r,
        vx: (Math.random() - 0.5) * 3, vy: (Math.random() - 0.5) * 2,
        vz: speed * (0.85 + Math.random() * 0.3),
        rx: (Math.random() - 0.5) * 2.4, ry: (Math.random() - 0.5) * 2.4 });
    };
    const spawnOrb = () => {
      const m = new THREE.Mesh(orbGeo, orbMat);
      m.position.set((Math.random() - 0.5) * 2 * FIELD_X,
                     (Math.random() - 0.5) * 2 * FIELD_Y, SPAWN_Z - 10);
      scene.add(m);
      orbs.push({ mesh: m });
    };

    loadBest().then(b => { bestRef.current = b; });

    const frame = (now: number) => {
      if (disposed) return;
      raf = requestAnimationFrame(frame);
      const dt = Math.min((now - last) / 1000, 0.05);
      last = now;
      fpsAcc += 1 / Math.max(dt, 1e-4); fpsN++;
      if (fpsN >= 30) { fpsShown = Math.round(fpsAcc / fpsN); fpsAcc = 0; fpsN = 0; }
      t += dt;

      // starfield drifts for depth cue
      stars.position.z = (t * 4) % 20;

      if (stateRef.current === 'playing') {
        speed += dt * 0.55;              // difficulty ramp
        scoreRef.current += dt * speed;  // distance score

        const ax = (keys.has('d') || keys.has('arrowright') ? 1 : 0) - (keys.has('a') || keys.has('arrowleft') ? 1 : 0);
        const ay = (keys.has('w') || keys.has('arrowup') ? 1 : 0) - (keys.has('s') || keys.has('arrowdown') ? 1 : 0);
        ship.position.x = THREE.MathUtils.clamp(ship.position.x + ax * 12 * dt, -FIELD_X, FIELD_X);
        ship.position.y = THREE.MathUtils.clamp(ship.position.y + ay * 9 * dt, -FIELD_Y, FIELD_Y);
        ship.rotation.z = -ax * 0.5;
        ship.rotation.x = ay * 0.3;
        engine.scale.setScalar(1 + Math.sin(t * 30) * 0.25);

        spawnT -= dt; orbT -= dt;
        if (spawnT <= 0) { spawnRock(); spawnT = Math.max(0.12, 0.55 - speed * 0.008); }
        if (orbT <= 0) { spawnOrb(); orbT = 1.6 + Math.random() * 2; }

        for (let i = rocks.length - 1; i >= 0; i--) {
          const rk = rocks[i];
          rk.mesh.position.z += rk.vz * dt;
          rk.mesh.position.x += rk.vx * dt;
          rk.mesh.position.y += rk.vy * dt;
          rk.mesh.rotation.x += rk.rx * dt;
          rk.mesh.rotation.y += rk.ry * dt;
          if (rk.mesh.position.z > KILL_Z) { scene.remove(rk.mesh); rocks.splice(i, 1); continue; }
          const d = rk.mesh.position.distanceTo(ship.position);
          if (d < rk.r + 0.45) {           // collision → dead
            setState('dead');
            const s = Math.floor(scoreRef.current);
            if (s > bestRef.current) { bestRef.current = s; saveBest(s); }
          }
        }
        for (let i = orbs.length - 1; i >= 0; i--) {
          const o = orbs[i];
          o.mesh.position.z += speed * dt;
          o.mesh.rotation.y += 3 * dt;
          if (o.mesh.position.z > KILL_Z) { scene.remove(o.mesh); orbs.splice(i, 1); continue; }
          if (o.mesh.position.distanceTo(ship.position) < 0.8) {
            scoreRef.current += 75; scene.remove(o.mesh); orbs.splice(i, 1);
          }
        }
        setHud({ score: Math.floor(scoreRef.current), best: bestRef.current, fps: fpsShown, speed: Math.round(speed * 3.6) });
      }
      renderer.render(scene, camera);
    };
    raf = requestAnimationFrame(frame);

    return () => {
      disposed = true;
      cancelAnimationFrame(raf);
      ro.disconnect();
      window.removeEventListener('keydown', kd);
      window.removeEventListener('keyup', ku);
      renderer.dispose();
      mount.removeChild(renderer.domElement);
    };
  }, []);

  const start = () => { resetRef.current(); setState('playing'); };
  useEffect(() => {
    const h = (e: KeyboardEvent) => { if (e.key === ' ' && stateRef.current !== 'playing') start(); };
    window.addEventListener('keydown', h);
    return () => window.removeEventListener('keydown', h);
  }, []);

  return (
    <div style={{ position: 'relative', border: '1px solid #23314f', borderRadius: 12, overflow: 'hidden', height: 520 }}>
      <div ref={mountRef} style={{ width: '100%', height: '100%' }} />
      <div style={{
        position: 'absolute', top: 10, left: 14, fontFamily: 'ui-monospace,monospace',
        color: '#e2e8f0', fontSize: '0.85rem', textShadow: '0 1px 4px #000', pointerEvents: 'none',
      }}>
        <div>SCORE <b style={{ color: '#38bdf8' }}>{hud.score}</b></div>
        <div style={{ color: '#94a3b8', fontSize: '0.75rem' }}>
          BEST {hud.best} · {hud.fps} FPS · {hud.speed} km/h
        </div>
      </div>
      {state !== 'playing' && (
        <div style={{
          position: 'absolute', inset: 0, display: 'flex', flexDirection: 'column',
          alignItems: 'center', justifyContent: 'center', gap: '0.7rem',
          background: 'rgba(5,7,15,0.72)', backdropFilter: 'blur(3px)',
        }}>
          <div style={{ fontSize: '1.6rem', fontWeight: 800, color: '#38bdf8' }}>
            {state === 'dead' ? `SHIP DESTROYED — ${hud.score}` : 'ASTEROID RUN'}
          </div>
          <div style={{ color: '#94a3b8', fontSize: '0.85rem' }}>WASD / arrows to dodge · cyan orbs = +75 · SPACE to launch</div>
          <button onClick={start} style={{
            padding: '0.6rem 1.6rem', borderRadius: 8, border: '1px solid #38bdf8',
            background: 'rgba(56,189,248,0.15)', color: '#38bdf8', fontWeight: 700, cursor: 'pointer',
          }}>{state === 'dead' ? 'RETRY' : 'LAUNCH'}</button>
          {state === 'dead' && <div style={{ color: '#34d399', fontSize: '0.75rem' }}>best saved via quantra fs → data/scores.json</div>}
        </div>
      )}
    </div>
  );
}
