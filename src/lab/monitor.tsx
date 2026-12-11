import { useEffect, useRef, useState } from 'react';
import { ArrowRight, ArrowLeft, Radio, Crosshair, XOctagon, Gpu } from 'lucide-react';
import { trace, tInvoke, tListen, subscribeTrace } from './trace';
import { card, h3, dim, mono, btn, input } from './panels';
import { StormChart } from './StormChart';

/* ============ SOFTWARE vs GPU — same fractal, ~500× apart ============ */

// The exact same Mandelbulb DE + camera as the HLSL pixel shader,
// re-implemented in scalar JS. Painfully slow — that's the point.
function deBulb(x: number, y: number, z: number, power: number, iters: number): number {
  let zx = x, zy = y, zz = z, dr = 1, r = 0;
  for (let i = 0; i < iters; i++) {
    r = Math.sqrt(zx * zx + zy * zy + zz * zz);
    if (r > 2) break;
    const theta = Math.acos(Math.min(1, Math.max(-1, zz / r))) * power;
    const phi = Math.atan2(zy, zx) * power;
    dr = Math.pow(r, power - 1) * power * dr + 1;
    const zr = Math.pow(r, power);
    zx = zr * Math.sin(theta) * Math.cos(phi) + x;
    zy = zr * Math.sin(phi) * Math.sin(theta) + y;
    zz = zr * Math.cos(theta) + z;
  }
  return 0.5 * Math.log(Math.max(r, 1e-6)) * r / dr;
}

export function VsPanel() {
  const [jsRes, setJsRes] = useState('240x135');
  const [gpuRes, setGpuRes] = useState('1280x720');
  const [running, setRunning] = useState(false);
  const [jsSrc, setJsSrc] = useState<{ fps: number; pps: number } | null>(null);
  const [gpuSrc, setGpuSrc] = useState<{ fps: number; pps: number; img: string | null }>({ fps: 0, pps: 0, img: null });
  const cvRef = useRef<HTMLCanvasElement>(null);
  const abortRef = useRef<AbortController | null>(null);
  const stopRef = useRef(false);

  useEffect(() => () => { stopRef.current = true; abortRef.current?.abort(); }, []);

  async function start() {
    const [jw, jh] = jsRes.split('x').map(Number);
    const [gw, gh] = gpuRes.split('x').map(Number);
    stopRef.current = false;
    setRunning(true);
    setJsSrc(null); setGpuSrc({ fps: 0, pps: 0, img: null });

    // ---- GPU side: real D3D11 stream ----
    let gpuFrames = 0;
    const gpuT0 = performance.now();
    abortRef.current = new AbortController();
    const un = await tListen<any>('raymarch_frame', (f: any) => {
      gpuFrames++;
      const secs = (performance.now() - gpuT0) / 1000;
      setGpuSrc({ fps: gpuFrames / secs, pps: gpuFrames * f.w * f.h / secs, img: `data:${f.mime};base64,${f.b64}` });
    });
    tInvoke('gpu_raymarch', { width: gw, height: gh, frames: 0, intervalMs: 33, quality: 80 },
      { signal: abortRef.current.signal, timeout: 3600000 }).catch(() => {}).finally(un);

    // ---- JS side: software raymarch, row-chunked so the UI survives ----
    const cv = cvRef.current!;
    cv.width = jw; cv.height = jh;
    const g = cv.getContext('2d')!;
    const fb = g.createImageData(jw, jh);
    const px32 = new Uint32Array(fb.data.buffer);
    const POWER = 8, ITERS = 8, STEPS = 48, EPS = 0.002;
    const aspect = jw / jh;
    let frames = 0;
    const jsT0 = performance.now();

    while (!stopRef.current) {
      const t = (performance.now() - jsT0) / 1000;
      const a = t * 0.35;
      const ro = [1.6 * Math.sin(a), 0.7 * Math.sin(t * 0.23), 1.6 * Math.cos(a)];
      const fw = [-ro[0], -ro[1], -ro[2]];
      const fl = Math.hypot(fw[0], fw[1], fw[2]);
      fw[0] /= fl; fw[1] /= fl; fw[2] /= fl;
      const rt = [fw[2], 0, -fw[0]]; // normalize(cross(fw, up0))
      const rl = Math.hypot(rt[0], rt[1], rt[2]);
      rt[0] /= rl; rt[1] /= rl; rt[2] /= rl;
      const up = [rt[1] * fw[2] - rt[2] * fw[1], rt[2] * fw[0] - rt[0] * fw[2], rt[0] * fw[1] - rt[1] * fw[0]];

      for (let y = 0; y < jh && !stopRef.current; y += 4) {
        for (let yy = y; yy < Math.min(y + 4, jh); yy++) {
          const pyc = (2 * (yy + 0.5) / jh - 1);
          for (let x = 0; x < jw; x++) {
            const pxc = (2 * (x + 0.5) / jw - 1) * aspect;
            let rd = [fw[0] * 1.3 + pxc * rt[0] + pyc * up[0],
                      fw[1] * 1.3 + pxc * rt[1] + pyc * up[1],
                      fw[2] * 1.3 + pxc * rt[2] + pyc * up[2]];
            const dl = Math.hypot(rd[0], rd[1], rd[2]);
            rd[0] /= dl; rd[1] /= dl; rd[2] /= dl;
            let tt = 0, col = [0.015, 0.02, 0.05];
            for (let i = 0; i < STEPS; i++) {
              const d = deBulb(ro[0] + rd[0] * tt, ro[1] + rd[1] * tt, ro[2] + rd[2] * tt, POWER, ITERS);
              if (d < EPS) {
                const gg = 1 - i / STEPS;
                col = [0.15 * gg * gg + 0.85 * gg * (1 - gg) + 0.15 * Math.exp(-tt * 1.4),
                       0.55 * gg * gg + 0.35 * gg * (1 - gg) + 0.15 * Math.exp(-tt * 1.4),
                       0.95 * gg * gg + 0.95 * gg * (1 - gg) + 0.15 * Math.exp(-tt * 1.4)];
                break;
              }
              tt += d * 0.85;
              if (tt > 4.5) break;
              col[0] += 0.00035 * 0.25; col[1] += 0.00035 * 0.45; col[2] += 0.00035 * 0.85;
            }
            const vig = 1 - 0.35 * (pxc * 0.55 * pxc * 0.55 + pyc * 0.55 * pyc * 0.55);
            px32[yy * jw + x] = 255 << 24 |
              (Math.min(255, Math.pow(col[2] * vig, 1 / 2.2) * 255) | 0) << 16 |
              (Math.min(255, Math.pow(col[1] * vig, 1 / 2.2) * 255) | 0) << 8 |
              (Math.min(255, Math.pow(col[0] * vig, 1 / 2.2) * 255) | 0);
          }
        }
        g.putImageData(fb, 0, 0); // progressive rows — visibly struggles
        await new Promise(r => setTimeout(r, 0));
      }
      frames++;
      const secs = (performance.now() - jsT0) / 1000;
      setJsSrc({ fps: frames / secs, pps: frames * jw * jh / secs });
    }
    setRunning(false);
  }

  function stop() { stopRef.current = true; abortRef.current?.abort(); }

  const ratio = jsSrc && gpuSrc.pps ? gpuSrc.pps / Math.max(1, jsSrc.pps) : 0;
  const [jw, jh] = jsRes.split('x').map(Number);
  const [gw, gh] = gpuRes.split('x').map(Number);

  const stat = (label: string, v: string, c = '#dbe4f0') => (
    <div style={{ display: 'flex', flexDirection: 'column' }}>
      <span style={{ ...dim, fontSize: '0.62rem', letterSpacing: '0.12em', textTransform: 'uppercase' }}>{label}</span>
      <span style={{ ...mono, fontSize: '1.05rem', color: c }}>{v}</span>
    </div>
  );

  return (
    <div style={card}>
      <h3 style={h3}><Gpu size={13} style={{ verticalAlign: -2 }} /> Software vs GPU — same Mandelbulb, two worlds</h3>
      <p style={dim}>
        Left: the fractal raymarched <b>pixel by pixel in JS</b> (scalar, single thread — it
        visibly paints row by row). Right: the <b>exact same shader</b> on the RTX via D3D11,
        JPEG-streamed over IPC. Same algorithm, same palette, same camera.
      </p>
      <div style={{ display: 'flex', gap: '0.75rem', alignItems: 'center', flexWrap: 'wrap' }}>
        <label style={dim}>js res
          <select style={{ ...input, width: 100 }} value={jsRes} onChange={e => setJsRes(e.target.value)}>
            <option>160x90</option><option>240x135</option><option>320x180</option>
          </select></label>
        <label style={dim}>gpu res
          <select style={{ ...input, width: 110 }} value={gpuRes} onChange={e => setGpuRes(e.target.value)}>
            <option>640x360</option><option>1280x720</option><option>1920x1080</option>
          </select></label>
        {!running
          ? <button style={btn} onClick={start}>Start duel</button>
          : <button style={{ ...btn, borderColor: '#f43f5e', color: '#f43f5e', background: 'rgba(244,63,94,0.1)' }} onClick={stop}>Stop</button>}
      </div>
      <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: '0.7rem' }}>
        <div>
          <div style={{ ...dim, marginBottom: 4 }}>JS · scalar CPU · {jw}×{jh}</div>
          <div style={{ background: '#000', border: '1px solid var(--line)', borderRadius: 4, overflow: 'hidden', aspectRatio: '16/9' }}>
            <canvas ref={cvRef} style={{ width: '100%', imageRendering: 'pixelated', display: 'block' }} />
          </div>
        </div>
        <div>
          <div style={{ ...dim, marginBottom: 4 }}>C++ · D3D11 + WIC → IPC · {gw}×{gh}</div>
          <div style={{ background: '#000', border: '1px solid var(--line)', borderRadius: 4, overflow: 'hidden', aspectRatio: '16/9', display: 'flex', alignItems: 'center', justifyContent: 'center' }}>
            {gpuSrc.img
              ? <img src={gpuSrc.img} style={{ width: '100%' }} alt="gpu" />
              : <span style={dim}>—</span>}
          </div>
        </div>
      </div>
      <div style={{ display: 'flex', gap: '1.6rem', flexWrap: 'wrap' }}>
        {stat('js fps', jsSrc ? jsSrc.fps.toFixed(1) : '—', '#f59e0b')}
        {stat('gpu fps', gpuSrc.fps ? gpuSrc.fps.toFixed(1) : '—', '#22d3ee')}
        {stat('js px/s', jsSrc ? (jsSrc.pps / 1e6).toFixed(2) + 'M' : '—', '#f59e0b')}
        {stat('gpu px/s', gpuSrc.pps ? (gpuSrc.pps / 1e6).toFixed(1) + 'M' : '—', '#22d3ee')}
        {stat('ratio', ratio ? `${ratio.toFixed(0)}×` : '—', '#34d399')}
      </div>
    </div>
  );
}

/* ============== BRIDGE MONITOR — the IPC channel, made visible ============== */

const dirIcon = (d: string) =>
  d === 'out' ? <ArrowRight size={11} color="#22d3ee" /> :
  d === 'in' ? <ArrowLeft size={11} color="#34d399" /> :
  d === 'evt' ? <Radio size={11} color="#c084fc" /> :
  <XOctagon size={11} color="#f43f5e" />;

export function BridgePanel() {
  const [, force] = useState(0);
  const rateRef = useRef<{ x: number[]; y: number[] }>({ x: [], y: [] });

  // live counters — re-render at most ~8x/s via the trace notify throttle
  useEffect(() => subscribeTrace(() => force(v => v + 1)), []);

  // heartbeat: real bench_echo ping every 2s — keeps the bridge visibly pulsing
  useEffect(() => {
    const id = setInterval(() => { tInvoke('bench_echo', { ping: 1 }).catch(() => {}); }, 2000);
    return () => clearInterval(id);
  }, []);

  // events/sec sampler
  useEffect(() => {
    let last = trace.eventsIn;
    const t0 = performance.now();
    const id = setInterval(() => {
      const now2 = trace.eventsIn;
      rateRef.current.x.push((performance.now() - t0) / 1000);
      rateRef.current.y.push((now2 - last) / 0.5);
      last = now2;
      if (rateRef.current.x.length > 200) { rateRef.current.x.shift(); rateRef.current.y.shift(); }
    }, 500);
    return () => clearInterval(id);
  }, []);

  return (
    <div style={card}>
      <h3 style={h3}>Bridge Monitor — live IPC tap</h3>
      <p style={dim}>
        Every <code>invoke</code>/<code>listen</code> in this lab is tapped. The C++ backend
        answers each ping in ~0.1ms — the feed below is that traffic, in real time.
      </p>
      <div style={{ display: 'flex', gap: '1.4rem', flexWrap: 'wrap', ...mono }}>
        <span>invokes <b style={{ color: '#dbe4f0' }}>{trace.invokes}</b></span>
        <span>events in <b style={{ color: '#dbe4f0' }}>{trace.eventsIn}</b></span>
        <span>payload in <b style={{ color: '#dbe4f0' }}>{(trace.bytesIn / 1048576).toFixed(1)}MB</b></span>
        <span>last RTT <b style={{ color: '#34d399' }}>{trace.lastRtt.toFixed(2)}ms</b></span>
        <span>errors <b style={{ color: trace.errors ? '#f43f5e' : '#dbe4f0' }}>{trace.errors}</b></span>
      </div>
      <label style={dim}>events received / sec</label>
      <StormChart dataRef={rateRef} label="evt/s" />
      <div style={{
        background: 'var(--bg)', border: '1px solid var(--line)', borderRadius: 4,
        padding: '0.6rem 0.8rem', fontFamily: 'var(--mono)', fontSize: '0.72rem',
        display: 'flex', flexDirection: 'column', gap: '0.25rem', minHeight: 120,
      }}>
        {trace.feed.length === 0 && <span style={dim}>— waiting for bridge traffic —</span>}
        {trace.feed.map((e, i) => (
          <span key={i} style={{ display: 'flex', gap: '0.5rem', color: 'var(--text-dim)' }}>
            {dirIcon(e.dir)}
            <span style={{ color: 'var(--text)' }}>{e.name}</span>
            {e.ms != null && <span style={{ color: '#34d399' }}>{e.ms.toFixed(2)}ms</span>}
            {e.bytes != null && <span>{(e.bytes / 1024).toFixed(1)}KB</span>}
          </span>
        ))}
      </div>
    </div>
  );
}

/* =================== JS vs C++ DUEL — same work, two runtimes =================== */

function jsSieve(limit: number, onPct: (p: number) => void): Promise<number> {
  // identical algorithm to bench_job (chunked to keep the UI alive)
  const isPrime = new Uint8Array(limit + 1).fill(1);
  isPrime[0] = isPrime[1] = 0;
  const sqrt = Math.sqrt(limit);
  return new Promise(resolve => {
    let p = 2;
    const step = () => {
      const end = Math.min(p + 4000, sqrt + 1);
      for (; p < end; p++) {
        if (isPrime[p]) for (let i = p * p; i <= limit; i += p) isPrime[i] = 0;
      }
      onPct(Math.min(100, (p / sqrt) * 100));
      if (p <= sqrt) setTimeout(step, 0);
      else {
        let c = 0;
        for (let i = 2; i <= limit; i++) c += isPrime[i];
        resolve(c);
      }
    };
    step();
  });
}

function jsPi(terms: number, onPct: (p: number) => void): Promise<number> {
  // identical Nilakantha series as bench_pi (chunked to keep the UI alive)
  return new Promise(resolve => {
    let sum = 0, base = 1;
    const CHUNK = 2_000_000;
    const step = () => {
      const hi = Math.min(base + CHUNK - 1, terms);
      for (let k = base; k <= hi; k++) {
        const d = 4 / ((2 * k) * (2 * k + 1) * (2 * k + 2));
        sum += (k & 1) ? d : -d;
      }
      onPct(Math.min(100, (hi / terms) * 100));
      base += CHUNK;
      if (base <= terms) setTimeout(step, 0);
      else resolve(3 + sum);
    };
    step();
  });
}

export function DuelPanel() {
  const [mode, setMode] = useState<'sieve' | 'pi'>('pi');
  const [limit, setLimit] = useState(30000000);
  const [terms, setTerms] = useState(50000000);
  const [running, setRunning] = useState(false);
  const [jsPct, setJsPct] = useState(0);
  const [cppPct, setCppPct] = useState(0);
  const [result, setResult] = useState<{
    jsMs: number; cppMs: number; match: boolean;
    jsPi?: number; cppPi?: number; jsCount?: number; cppCount?: number;
  } | null>(null);

  async function run() {
    setRunning(true); setResult(null); setJsPct(0); setCppPct(0);
    const un = await tListen<{ pct: number }>('job_progress', e => setCppPct(e.pct));
    if (mode === 'sieve') {
      const [jsR, cppR] = await Promise.all([
        (async () => { const t = performance.now(); return { v: await jsSieve(limit, setJsPct), ms: performance.now() - t }; })(),
        (async () => {
          const t = performance.now();
          const r = await tInvoke<{ count: number }>('bench_job', { limit }, { timeout: 600000 });
          return { v: r.count, ms: performance.now() - t };
        })(),
      ]);
      setResult({ jsMs: jsR.ms, cppMs: cppR.ms, match: jsR.v === cppR.v, jsCount: jsR.v, cppCount: cppR.v });
    } else {
      const [jsR, cppR] = await Promise.all([
        (async () => { const t = performance.now(); return { v: await jsPi(terms, setJsPct), ms: performance.now() - t }; })(),
        (async () => {
          const t = performance.now();
          const r = await tInvoke<{ pi: number }>('bench_pi', { terms }, { timeout: 600000 });
          return { v: r.pi, ms: performance.now() - t };
        })(),
      ]);
      setResult({ jsMs: jsR.ms, cppMs: cppR.ms, match: Math.abs(jsR.v - cppR.v) < 1e-12, jsPi: jsR.v, cppPi: cppR.v });
    }
    un();
    setJsPct(100); setCppPct(100);
    setRunning(false);
  }

  const speedup = result ? result.jsMs / Math.max(1, result.cppMs) : 0;
  const bar = (pct: number, color: string, label: string, ms?: number) => (
    <div>
      <div style={{ display: 'flex', justifyContent: 'space-between', ...dim }}>
        <span>{label}</span><span>{ms != null ? `${ms.toFixed(0)}ms` : `${pct.toFixed(0)}%`}</span>
      </div>
      <div style={{ height: 14, background: 'var(--bg)', border: '1px solid var(--line)', borderRadius: 3, overflow: 'hidden' }}>
        <div style={{
          height: '100%', width: `${pct}%`, background: color,
          transition: 'width 0.15s linear',
        }} />
      </div>
    </div>
  );

  return (
    <div style={card}>
      <h3 style={h3}><Crosshair size={13} style={{ verticalAlign: -2 }} /> JS vs C++ — same work, two runtimes</h3>
      <p style={dim}>
        Identical algorithm runs in V8 and in the native thread pool simultaneously.
        Progress of the C++ side arrives via <code>job_progress</code> IPC events.
      </p>
      <div style={{ display: 'flex', gap: '0.75rem', alignItems: 'center', flexWrap: 'wrap' }}>
        <label style={dim}>workload
          <select style={{ ...input, width: 150 }} value={mode} onChange={e => setMode(e.target.value as 'sieve' | 'pi')}>
            <option value="pi">π — Nilakantha series</option>
            <option value="sieve">primes — Eratosthenes sieve</option>
          </select></label>
        {mode === 'sieve'
          ? <label style={dim}>limit <input style={input} type="number" value={limit} onChange={e => setLimit(+e.target.value)} /></label>
          : <label style={dim}>terms <input style={input} type="number" value={terms} onChange={e => setTerms(+e.target.value)} /></label>}
        <button style={btn} disabled={running} onClick={run}>{running ? 'racing…' : 'Run duel'}</button>
      </div>
      {bar(jsPct, '#f59e0b', 'JS — V8 (main thread, chunked)', result?.jsMs)}
      {bar(cppPct, '#22d3ee', 'C++ — native pool thread', result?.cppMs)}
      {result && (
        <div style={{ ...mono, display: 'flex', flexDirection: 'column', gap: '0.3rem' }}>
          {mode === 'pi' && (
            <>
              <span>π (JS)  = {result.jsPi?.toFixed(15)}</span>
              <span>π (C++) = {result.cppPi?.toFixed(15)}</span>
              <span>π (ref) = {Math.PI.toFixed(15)}</span>
            </>
          )}
          <span>
            {result.match ? (mode === 'pi' ? 'both sides agree' : 'counts match') : 'RESULT MISMATCH!'} · C++ is{' '}
            <b style={{ color: '#34d399', fontSize: '1.1rem' }}>{speedup.toFixed(1)}× faster</b>
            {' '}({result.jsMs.toFixed(0)}ms vs {result.cppMs.toFixed(0)}ms)
          </span>
        </div>
      )}
    </div>
  );
}
