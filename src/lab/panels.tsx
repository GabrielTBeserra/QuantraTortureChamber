import { useEffect, useRef, useState } from 'react';
import { useVirtualizer } from '@tanstack/react-virtual';
import { tInvoke, tListen } from './trace';
import { fmtMs, fmtNum, fmtMBs, BatteryRow } from './stats';
import { runLatency, runThroughput, runFsGauntlet, runBattery, StormResult } from './runner';
import { StormChart } from './StormChart';
import { Thermometer, Zap, Gauge } from 'lucide-react';

/* ---------- shared UI bits ---------- */

export const card: React.CSSProperties = {
  background: 'var(--surface)', border: '1px solid var(--line)', borderRadius: 6,
  padding: '1.1rem 1.25rem', display: 'flex', flexDirection: 'column', gap: '0.85rem',
};
export const h3: React.CSSProperties = {
  fontSize: '0.82rem', color: 'var(--text)', fontFamily: 'var(--mono)',
  letterSpacing: '0.14em', textTransform: 'uppercase',
};
export const dim: React.CSSProperties = { color: 'var(--text-dim)', fontSize: '0.78rem', lineHeight: 1.5 };
export const mono: React.CSSProperties = {
  fontFamily: 'var(--mono)', fontSize: '0.82rem', color: 'var(--cyan)',
};
export const btn: React.CSSProperties = {
  padding: '0.5rem 1.1rem', borderRadius: 4, border: '1px solid var(--cyan)', fontWeight: 500,
  fontSize: '0.72rem', cursor: 'pointer', color: 'var(--cyan)', background: 'var(--cyan-dim)',
  fontFamily: 'var(--mono)', letterSpacing: '0.12em', textTransform: 'uppercase',
};
export const btnDanger: React.CSSProperties = { ...btn, borderColor: 'var(--red)', color: 'var(--red)', background: 'rgba(244,63,94,0.1)' };
export const input: React.CSSProperties = {
  background: 'var(--bg)', border: '1px solid var(--line)', borderRadius: 4,
  padding: '0.4rem 0.6rem', color: 'var(--text)', fontSize: '0.78rem', width: 110,
  fontFamily: 'var(--mono)',
};

function Table({ head, rows }: { head: string[]; rows: (string | number)[][] }) {
  return (
    <table style={{ width: '100%', borderCollapse: 'collapse', ...mono }}>
      <thead>
        <tr>{head.map(h => (
          <th key={h} style={{ textAlign: 'left', padding: '0.3rem 0.5rem', color: '#94a3b8', borderBottom: '1px solid #23314f', fontWeight: 600 }}>{h}</th>
        ))}</tr>
      </thead>
      <tbody>
        {rows.map((r, i) => (
          <tr key={i}>{r.map((c, j) => (
            <td key={j} style={{ padding: '0.3rem 0.5rem', borderBottom: '1px solid #1b263f' }}>{c}</td>
          ))}</tr>
        ))}
      </tbody>
    </table>
  );
}

export function Badge({ ok, text }: { ok: boolean | null; text: string }) {
  const color = ok === null ? '#94a3b8' : ok ? '#10b981' : '#f43f5e';
  return (
    <span style={{
      fontSize: '0.7rem', fontWeight: 700, padding: '0.15rem 0.55rem',
      borderRadius: 999, border: `1px solid ${color}`, color, textTransform: 'uppercase',
    }}>{text}</span>
  );
}

export function StepTable({ rows }: { rows: BatteryRow[] }) {
  return (
    <table style={{ width: '100%', borderCollapse: 'collapse' }}>
      <tbody>
        {rows.map(r => (
          <tr key={r.name}>
            <td style={{ ...mono, color: '#f1f5f9', padding: '0.3rem 0.5rem', width: '45%' }}>{r.name}</td>
            <td style={{ padding: '0.3rem 0.5rem' }}>
              <Badge ok={r.result.status === 'pending' ? null : r.result.status === 'pass'} text={r.result.status} />
            </td>
            <td style={{ ...mono, padding: '0.3rem 0.5rem', fontSize: '0.75rem' }}>
              {r.result.status !== 'pending' && `${r.result.detail}${r.result.ms != null ? ` (${r.result.ms.toFixed(0)}ms)` : ''}`}
            </td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

function useSteps() {
  const [rows, setRows] = useState<BatteryRow[]>([]);
  const add = (r: { name: string; status: 'pass' | 'fail'; detail: string; ms: number }) =>
    setRows(prev => [...prev, { name: r.name, result: { status: r.status, detail: r.detail, ms: r.ms } }]);
  return { rows, setRows, add };
}

/* ================= 1. LATENCY ================= */

export function LatencyPanel() {
  const [running, setRunning] = useState(false);
  const [rows, setRows] = useState<(string | number)[][]>([]);

  async function run() {
    setRunning(true);
    try {
      const r = await runLatency();
      const s = r.sequential, a = r.asyncPool, b = r.burst;
      setRows([
        ['sync sequential (5k)', fmtNum(s.n), fmtMs(s.min), fmtMs(s.p50), fmtMs(s.p95), fmtMs(s.p99), fmtMs(s.max), `${(1000 / s.mean).toFixed(0)}/s`],
        ['async pool (2k)', fmtNum(a.n), fmtMs(a.min), fmtMs(a.p50), fmtMs(a.p95), fmtMs(a.p99), fmtMs(a.max), `${(1000 / a.mean).toFixed(0)}/s`],
        ['burst 3k parallel', fmtNum(b.n), '-', '-', '-', '-', fmtMs(b.wallMs), `${b.perSec.toFixed(0)}/s`],
      ]);
    } catch (e) {
      setRows([['ERROR', String(e), '', '', '', '', '', '']]);
    }
    setRunning(false);
  }

  return (
    <div style={card}>
      <h3 style={h3}>IPC Latency — invoke round-trip</h3>
      <p style={dim}>Sequential & parallel <code>bench_echo</code> calls. Sync handler runs on the UI thread path; async goes through the worker pool.</p>
      <div><button style={btn} disabled={running} onClick={run}>{running ? 'Running…' : 'Run latency suite'}</button></div>
      {rows.length > 0 && <Table head={['case', 'n', 'min', 'p50', 'p95', 'p99', 'max', 'throughput']} rows={rows} />}
    </div>
  );
}

/* ================= 2. THROUGHPUT ================= */

export function ThroughputPanel() {
  const [running, setRunning] = useState(false);
  const [rows, setRows] = useState<(string | number)[][]>([]);

  async function run() {
    setRunning(true);
    const res = await runThroughput();
    setRows(res.map(r => r.error
      ? [`${r.kb} KB`, '-', '-', `FAIL: ${r.error}`]
      : [`${r.kb} KB`, `${r.avgMs.toFixed(1)} ms`, fmtMBs(r.mbps), 'ok']));
    setRunning(false);
  }

  return (
    <div style={card}>
      <h3 style={h3}>IPC Throughput — payload sweep</h3>
      <p style={dim}>Round-trip MB/s for JSON payloads 1KB → 32MB. Finds the practical ceiling of the string channel.</p>
      <div><button style={btn} disabled={running} onClick={run}>{running ? 'Running…' : 'Run sweep'}</button></div>
      {rows.length > 0 && <Table head={['payload', 'avg round-trip', 'throughput', 'status']} rows={rows} />}
    </div>
  );
}

/* ================= 3. EVENT STORM ================= */

export function StormPanel() {
  const [rate, setRate] = useState(5000);
  const [total, setTotal] = useState(20000);
  const [running, setRunning] = useState(false);
  const [result, setResult] = useState<StormResult | null>(null);
  const [, setLogVer] = useState(0);

  const dataRef = useRef<{ x: number[]; y: number[] }>({ x: [], y: [] });
  const logRef = useRef<string[]>([]);
  const abortRef = useRef<AbortController | null>(null);
  const scrollRef = useRef<HTMLDivElement>(null);

  const virtualizer = useVirtualizer({
    count: logRef.current.length,
    getScrollElement: () => scrollRef.current,
    estimateSize: () => 20,
    overscan: 10,
  });

  async function start() {
    setRunning(true); setResult(null);
    dataRef.current = { x: [], y: [] };
    logRef.current = [];
    abortRef.current = new AbortController();

    // wire our own abort into runStorm via a signal-patched call
    let expected = 0, missing = 0, received = 0;
    let lastCount = 0;
    const t0 = performance.now();
    const sampler = setInterval(() => {
      const perSec = (received - lastCount) / 0.5;
      lastCount = received;
      dataRef.current.x.push((performance.now() - t0) / 1000);
      dataRef.current.y.push(perSec);
      if (dataRef.current.x.length > 240) { dataRef.current.x.shift(); dataRef.current.y.shift(); }
      setLogVer(v => v + 1);
    }, 500);

    const unlisten = await tListen<{ seq: number }>('storm_tick', (p) => {
      if (p.seq !== expected) missing += Math.max(0, p.seq - expected);
      expected = p.seq + 1;
      received++;
      if (logRef.current.length < 5000 && p.seq % Math.max(1, Math.floor(rate / 200)) === 0) {
        logRef.current.push(`tick seq=${p.seq}`);
      }
    });

    try {
      const r = await tInvoke<{ sent: number; secs: number; rateActual: number; cancelled: boolean }>(
        'bench_storm', { rate, total }, { signal: abortRef.current.signal, timeout: 600000 });
      setResult({
        sent: r.sent, received, missing,
        lossPct: 100 * Math.max(0, r.sent - received - missing) / Math.max(1, r.sent),
        rateActual: r.rateActual, secs: r.secs, aborted: r.cancelled,
        peakRecvPerSec: Math.max(...dataRef.current.y, 0),
      });
    } catch (e: any) {
      setResult({
        sent: 0, received, missing, lossPct: 0, rateActual: 0,
        secs: (performance.now() - t0) / 1000, aborted: e?.name === 'AbortError',
        error: e?.name === 'AbortError' ? 'ABORTED via AbortSignal — OK (AbortError)' : String(e),
        peakRecvPerSec: Math.max(...dataRef.current.y, 0),
      });
    }
    unlisten();
    clearInterval(sampler);
    setLogVer(v => v + 1);
    setRunning(false);
  }

  return (
    <div style={card}>
      <h3 style={h3}>Event Storm — C++ → JS broadcast pressure</h3>
      <p style={dim}>Worker thread emits <code>storm_tick</code> at the target rate — stresses the UI marshal queue + postMessage path. Sequence numbers detect drops/reordering.</p>
      <div style={{ display: 'flex', gap: '0.75rem', alignItems: 'center', flexWrap: 'wrap' }}>
        <label style={dim}>rate/s <input style={input} type="number" value={rate} onChange={e => setRate(+e.target.value)} /></label>
        <label style={dim}>total <input style={input} type="number" value={total} onChange={e => setTotal(+e.target.value)} /></label>
        <button style={btn} disabled={running} onClick={start}>{running ? 'Storming…' : 'Start storm'}</button>
        {running && <button style={btnDanger} onClick={() => abortRef.current?.abort()}>Abort</button>}
      </div>
      <StormChart dataRef={dataRef} label="events/s" />
      {result && (
        <div style={mono}>
          {result.error ?? `sent=${fmtNum(result.sent)} recv=${fmtNum(result.received)} missing=${fmtNum(result.missing)} ` +
            `loss=${result.lossPct.toFixed(2)}% nativeRate=${fmtNum(Math.round(result.rateActual))}/s peakJs=${fmtNum(Math.round(result.peakRecvPerSec))}/s` +
            (result.aborted ? ' (cancelled)' : '')}
        </div>
      )}
      <div ref={scrollRef} style={{ height: 140, overflow: 'auto', background: '#060911', borderRadius: 8, border: '1px solid #23314f' }}>
        <div style={{ height: virtualizer.getTotalSize(), position: 'relative' }}>
          {virtualizer.getVirtualItems().map(vi => (
            <div key={vi.key} style={{
              position: 'absolute', top: 0, left: 0, transform: `translateY(${vi.start}px)`,
              ...mono, color: '#34d399', fontSize: '0.75rem', padding: '0 0.6rem', height: 20,
            }}>{logRef.current[vi.index]}</div>
          ))}
        </div>
      </div>
    </div>
  );
}

/* ================= 4. FS GAUNTLET ================= */

export function FsPanel() {
  const [running, setRunning] = useState(false);
  const { rows, setRows } = useSteps();

  async function run() {
    setRunning(true); setRows([]);
    const res = await runFsGauntlet();
    // stream-in for UX
    for (const r of res) {
      setRows(prev => [...prev, { name: r.name, result: { status: r.status, detail: r.detail, ms: r.ms } }]);
    }
    setRunning(false);
  }

  return (
    <div style={card}>
      <h3 style={h3}>fs Gauntlet + security probes</h3>
      <p style={dim}>Real file I/O inside <code>$CWD/data</code> (the allowlist) + denial tests outside it.</p>
      <div><button style={btn} disabled={running} onClick={run}>{running ? 'Running…' : 'Run gauntlet'}</button></div>
      {rows.length > 0 && <StepTable rows={rows} />}
    </div>
  );
}

/* ================= 5. CANCELLATION ================= */

export function CancelPanel() {
  const [running, setRunning] = useState(false);
  const [pct, setPct] = useState(0);
  const [result, setResult] = useState('');

  async function run() {
    setRunning(true); setPct(0); setResult('');
    const ac = new AbortController();
    const un = await tListen<{ pct: number }>('job_progress', p => setPct(Math.min(100, p.pct)));
    const t0 = performance.now();
    let tAbortAt = 0;
    setTimeout(() => { ac.abort(); tAbortAt = performance.now(); }, 1200);
    try {
      await tInvoke('bench_job', { limit: 490000000 }, { signal: ac.signal, timeout: 600000 });
      setResult('job completed without cancel — unexpected');
    } catch (e: any) {
      const lat = tAbortAt ? performance.now() - tAbortAt : performance.now() - t0;
      setResult(e?.name === 'AbortError'
        ? `AbortError — stop_token honoured, rejected ${lat.toFixed(0)}ms after abort() at ~${pct.toFixed(0)}%`
        : `rejected with ${e?.name ?? 'error'}: ${String(e?.message ?? e).slice(0, 80)}`);
    }
    un();
    setRunning(false);
  }

  return (
    <div style={card}>
      <h3 style={h3}>Kill switch — AbortSignal → std::stop_token</h3>
      <p style={dim}>Starts a ~200M sieve on the pool, aborts at 1.2s. Progress events must freeze and the invoke must reject with <code>AbortError</code>.</p>
      <div style={{ display: 'flex', gap: '0.75rem', alignItems: 'center' }}>
        <button style={btn} disabled={running} onClick={run}>{running ? 'Job running…' : 'Start & abort job'}</button>
        {running && <span style={mono}>{pct.toFixed(0)}%</span>}
      </div>
      <div style={{ height: 8, background: '#060911', borderRadius: 4, overflow: 'hidden' }}>
        <div style={{ height: '100%', width: `${pct}%`, background: '#a855f7', transition: 'width 0.3s' }} />
      </div>
      {result && <div style={mono}>{result}</div>}
    </div>
  );
}

/* ================= 5.5 SYSMON (native API) ================= */

interface SysInfo {
  cpuName?: string; logicalCores?: number; totalMemMB?: number;
  gpuName?: string; gpuVramMB?: number;
}
interface SysTick {
  cpu?: number; cores?: number[]; memUsedMB?: number; memTotalMB?: number;
  acOnline?: boolean; batteryPct?: number; uptimeS?: number;
}

export function SysmonPanel() {
  const [info, setInfo] = useState<SysInfo | null>(null);
  const [tick, setTick] = useState<SysTick | null>(null);
  const [running, setRunning] = useState(false);
  const cpuRef = useRef<{ x: number[]; y: number[] }>({ x: [], y: [] });
  const memRef = useRef<{ x: number[]; y: number[] }>({ x: [], y: [] });
  const abortRef = useRef<AbortController | null>(null);
  const unRef = useRef<(() => void) | null>(null);
  const t0Ref = useRef(0);

  useEffect(() => {
    tInvoke<SysInfo>('sysmon_info').then(setInfo).catch(() => {});
    return () => { abortRef.current?.abort(); unRef.current?.(); };
  }, []);

  async function start() {
    cpuRef.current = { x: [], y: [] };
    memRef.current = { x: [], y: [] };
    t0Ref.current = performance.now();
    abortRef.current = new AbortController();
    unRef.current = await tListen<SysTick>('sysmon_tick', (t) => {
      setTick(t);
      const sec = (performance.now() - t0Ref.current) / 1000;
      if (t.cpu != null) {
        cpuRef.current.x.push(sec); cpuRef.current.y.push(t.cpu);
      }
      if (t.memUsedMB != null && t.memTotalMB) {
        memRef.current.x.push(sec); memRef.current.y.push(100 * t.memUsedMB / t.memTotalMB);
      }
      for (const r of [cpuRef, memRef]) {
        if (r.current.x.length > 240) { r.current.x.shift(); r.current.y.shift(); }
      }
    });
    setRunning(true);
    tInvoke('sysmon_stream', { intervalMs: 500 }, { signal: abortRef.current.signal, timeout: 3600000 })
      .catch(() => {})
      .finally(() => { setRunning(false); unRef.current?.(); });
  }

  function stop() { abortRef.current?.abort(); }

  const cores = tick?.cores ?? [];
  const fmtUptime = (s?: number) => {
    if (s == null) return '—';
    const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
    return `${h}h ${m}m`;
  };

  return (
    <div style={card}>
      <h3 style={h3}>System Monitor — Win32/PDH/DXGI (native-only territory)</h3>
      <p style={dim}>PDH performance counters per logical core, RAM via <code>GlobalMemoryStatusEx</code>, battery via <code>GetSystemPowerStatus</code>, GPU via <code>DXGI</code>, CPU name from the registry. None of this is reachable from JS alone.</p>

      {info && (
        <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: '0.5rem', ...mono }}>
          <div>CPU: <span style={{ color: '#f1f5f9' }}>{info.cpuName ?? '?'} ({info.logicalCores}t)</span></div>
          <div>GPU: <span style={{ color: '#f1f5f9' }}>{info.gpuName ?? '?'} ({((info.gpuVramMB ?? 0) / 1024).toFixed(1)} GB)</span></div>
          <div>RAM: <span style={{ color: '#f1f5f9' }}>{((info.totalMemMB ?? 0) / 1024).toFixed(1)} GB</span></div>
          <div>Uptime: <span style={{ color: '#f1f5f9' }}>{fmtUptime(tick?.uptimeS)}</span>
            {tick?.batteryPct != null && (
              <> · Battery {tick.batteryPct}% {tick.acOnline && <Zap size={11} style={{ verticalAlign: -1, color: '#f59e0b' }} />}</>
            )}
          </div>
        </div>
      )}

      <div style={{ display: 'flex', gap: '0.75rem', alignItems: 'center' }}>
        {!running
          ? <button style={btn} onClick={start}>Start monitor</button>
          : <button style={btnDanger} onClick={stop}>Stop</button>}
        {running && <span style={{ ...mono, fontSize: '2rem', color: '#4fd1a5' }}>{tick?.cpu?.toFixed(1) ?? '—'}%</span>}
      </div>

      <label style={dim}>CPU total %</label>
      <StormChart dataRef={cpuRef} label="cpu%" />
      <label style={dim}>RAM used %</label>
      <StormChart dataRef={memRef} label="ram%" />

      {cores.length > 0 && (
        <div style={{ display: 'flex', gap: 3, alignItems: 'flex-end', height: 60 }}>
          {cores.map((c, i) => (
            <div key={i} title={`core ${i}: ${c.toFixed(0)}%`} style={{
              flex: 1, background: c > 80 ? '#f43f5e' : c > 50 ? '#f59e0b' : '#4fd1a5',
              height: `${Math.max(2, Math.min(100, c))}%`, borderRadius: 2, transition: 'height 0.4s',
            }} />
          ))}
        </div>
      )}
    </div>
  );
}

/* ================= 5.9 GPU RAYMARCH (D3D11 + NVML) ================= */

interface RaymarchFrame {
  seq: number; w: number; h: number; renderMs: number; encodeMs?: number;
  imgBytes?: number; mime?: string; b64: string;
  gpuTempC?: number; gpuUtil?: number; vramUtil?: number;
  gpuPowerW?: number; gpuClockMHz?: number; vramUsedMB?: number;
}

export function GpuPanel() {
  const [res, setRes] = useState('1280x720');
  const [fps, setFps] = useState(30);
  const [power, setPower] = useState(8);
  const [deIters, setDeIters] = useState(14);
  const [maxSteps, setMaxSteps] = useState(100);
  const [quality, setQuality] = useState(85);
  const [running, setRunning] = useState(false);
  const [fly, setFly] = useState(false);
  const [camRtt, setCamRtt] = useState(0);
  const [src, setSrc] = useState<string | null>(null);
  const [statsLine, setStatsLine] = useState('');
  const [nvml, setNvml] = useState<RaymarchFrame | null>(null);
  const powerRef = useRef<{ x: number[]; y: number[] }>({ x: [], y: [] });
  const abortRef = useRef<AbortController | null>(null);
  const unRef = useRef<(() => void) | null>(null);
  const framesRef = useRef({ recv: 0, expected: 0, lost: 0, lastMs: 0 });
  const camRef = useRef({ x: 0, y: 0.4, z: 2.4, yaw: Math.PI, pitch: 0 });
  const viewRef = useRef<HTMLDivElement>(null);

  useEffect(() => () => { abortRef.current?.abort(); unRef.current?.(); }, []);

  // Fly mode: drag on the frame to look, WASD/QE to fly, Shift = boost.
  // Camera state is pushed to C++ via `gpu_cam` invokes at ~30Hz — the RTT
  // of those invokes is a live IPC-latency probe under GPU+stream load.
  useEffect(() => {
    if (!running || !fly) return;
    const keys = new Set<string>();
    const cam = camRef.current;
    const kd = (e: KeyboardEvent) => keys.add(e.key.toLowerCase());
    const ku = (e: KeyboardEvent) => keys.delete(e.key.toLowerCase());
    let dragging = false, lx = 0, ly = 0;
    const pd = (e: PointerEvent) => { dragging = true; lx = e.clientX; ly = e.clientY; };
    const pu = () => { dragging = false; };
    const pm = (e: PointerEvent) => {
      if (!dragging) return;
      cam.yaw -= (e.clientX - lx) * 0.006;
      cam.pitch = Math.max(-1.5, Math.min(1.5, cam.pitch - (e.clientY - ly) * 0.006));
      lx = e.clientX; ly = e.clientY;
    };
    const el = viewRef.current!;
    el.addEventListener('pointerdown', pd);
    window.addEventListener('pointerup', pu);
    window.addEventListener('pointermove', pm);
    window.addEventListener('keydown', kd);
    window.addEventListener('keyup', ku);

    let raf = 0, last = performance.now(), lastSent = 0;
    const tick = (now: number) => {
      const dt = Math.min((now - last) / 1000, 0.05);
      last = now;
      const cy = Math.cos(cam.yaw), sy = Math.sin(cam.yaw);
      const cp = Math.cos(cam.pitch), sp = Math.sin(cam.pitch);
      const f = [cp * sy, sp, cp * cy];
      const r = [-cy, 0, sy]; // normalize(cross(fwd, up)) — same as the shader
      const v = keys.has('shift') ? 3.0 : 1.1;
      if (keys.has('w')) { cam.x += f[0] * v * dt; cam.y += f[1] * v * dt; cam.z += f[2] * v * dt; }
      if (keys.has('s')) { cam.x -= f[0] * v * dt; cam.y -= f[1] * v * dt; cam.z -= f[2] * v * dt; }
      if (keys.has('d')) { cam.x += r[0] * v * dt; cam.z += r[2] * v * dt; }
      if (keys.has('a')) { cam.x -= r[0] * v * dt; cam.z -= r[2] * v * dt; }
      if (keys.has('q')) cam.y -= v * dt;
      if (keys.has('e')) cam.y += v * dt;
      if (now - lastSent > 33) {
        lastSent = now;
        const t0 = performance.now();
        tInvoke('gpu_cam', { ...cam, fly: 1 })
          .then(() => setCamRtt(+(performance.now() - t0).toFixed(2)))
          .catch(() => {});
      }
      raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => {
      cancelAnimationFrame(raf);
      el.removeEventListener('pointerdown', pd);
      window.removeEventListener('pointerup', pu);
      window.removeEventListener('pointermove', pm);
      window.removeEventListener('keydown', kd);
      window.removeEventListener('keyup', ku);
    };
  }, [running, fly]);

  const toggleFly = () => {
    const next = !fly;
    setFly(next);
    if (running) tInvoke('gpu_cam', { ...camRef.current, fly: next ? 1 : 0 }).catch(() => {});
  };

  async function start() {
    const [w, h] = res.split('x').map(Number);
    framesRef.current = { recv: 0, expected: 0, lost: 0, lastMs: 0 };
    powerRef.current = { x: [], y: [] };
    abortRef.current = new AbortController();
    setRunning(true); setSrc(null);

    const t0 = performance.now();
    unRef.current = await tListen<RaymarchFrame>('raymarch_frame', (f) => {
      const fr = framesRef.current;
      fr.lost += Math.max(0, f.seq - fr.expected);
      fr.expected = f.seq + 1;
      fr.recv++;
      fr.lastMs = f.renderMs;
      setSrc(`data:${f.mime ?? 'image/bmp'};base64,${f.b64}`);
      setNvml(f);
      const sec = (performance.now() - t0) / 1000;
      if (f.gpuPowerW != null) {
        powerRef.current.x.push(sec);
        powerRef.current.y.push(f.gpuPowerW);
        if (powerRef.current.x.length > 240) { powerRef.current.x.shift(); powerRef.current.y.shift(); }
      }
    });

    try {
      const r = await tInvoke<{ frames: number; fpsNative: number; avgRenderMs: number; avgEncodeMs?: number; codec?: string; cancelled: boolean; error?: string }>(
        'gpu_raymarch', { width: w, height: h, frames: 0, intervalMs: Math.round(1000 / fps), power, deIters, maxSteps, quality },
        { signal: abortRef.current.signal, timeout: 3600000 });
      if (r.error) setStatsLine(`ERROR: ${r.error}`);
      else setStatsLine(`stopped — ${r.frames} frames [${r.codec}], native ${r.fpsNative.toFixed(1)}fps, render ${r.avgRenderMs.toFixed(1)}ms, encode ${r.avgEncodeMs?.toFixed(1)}ms`);
    } catch (e: any) {
      const fr = framesRef.current;
      setStatsLine(e?.name === 'AbortError'
        ? `stopped via AbortSignal — OK — recv=${fr.recv} droppedInQueue=${fr.lost}`
        : `ERROR: ${String(e?.message ?? e)}`);
    }
    unRef.current?.(); unRef.current = null;
    setRunning(false);
  }

  return (
    <div style={card}>
      <h3 style={h3}>GPU Raymarch — D3D11 Mandelbulb + NVML telemetry</h3>
      <p style={dim}>C++ renders a 3D fractal on the real GPU every frame, reads pixels back, streams BMP-over-IPC into this <code>&lt;img&gt;</code>. NVIDIA driver API (<code>nvml.dll</code>) reports temp/power/clocks while the card works.</p>
      <div style={{ display: 'flex', gap: '0.75rem', alignItems: 'center', flexWrap: 'wrap' }}>
        <label style={dim}>res
          <select style={input} value={res} onChange={e => setRes(e.target.value)}>
            <option>480x270</option><option>640x360</option><option>960x540</option>
            <option>1280x720</option><option>1920x1080</option><option>3840x2160</option>
          </select></label>
        <label style={dim}>fps <input style={input} type="number" value={fps} onChange={e => setFps(+e.target.value)} /></label>
        <label style={dim}>power <input style={input} type="number" value={power} onChange={e => setPower(+e.target.value)} /></label>
        <label style={dim}>fractal iters <input style={input} type="number" value={deIters} onChange={e => setDeIters(+e.target.value)} /></label>
        <label style={dim}>march steps <input style={input} type="number" value={maxSteps} onChange={e => setMaxSteps(+e.target.value)} /></label>
        <label style={dim}>jpeg q <input style={input} type="number" value={quality} onChange={e => setQuality(+e.target.value)} /></label>
        {!running
          ? <button style={btn} onClick={start}>Render stream</button>
          : <button style={btnDanger} onClick={() => abortRef.current?.abort()}>Stop</button>}
        <button style={fly ? { ...btn, borderColor: '#c084fc', color: '#c084fc' } : btn} onClick={toggleFly}>
          {fly ? 'FLY MODE ON' : 'Free fly'}</button>
        {fly && <span style={dim}>drag=look · WASD/QE=fly · Shift=boost · cam IPC RTT {camRtt}ms</span>}
      </div>
      <div ref={viewRef} style={{
        background: '#060911', border: `1px solid ${fly ? '#c084fc' : '#23314f'}`, borderRadius: 8,
        display: 'flex', alignItems: 'center', justifyContent: 'center', minHeight: 200, overflow: 'hidden',
        cursor: fly ? 'grab' : 'default', touchAction: 'none',
      }}>
        {src
          ? <img src={src} style={{ width: '100%', imageRendering: 'pixelated' }} alt="GPU frame" />
          : <span style={dim}>no frames yet</span>}
      </div>
      {nvml && (
        <div style={{ display: 'flex', gap: '0.6rem', flexWrap: 'wrap', alignItems: 'center', ...mono }}>
          <span><Thermometer size={12} style={{ verticalAlign: -1, color: '#f43f5e' }} /> {nvml.gpuTempC ?? '?'}°C</span>
          <span><Zap size={12} style={{ verticalAlign: -1, color: '#f59e0b' }} /> {nvml.gpuPowerW?.toFixed(0) ?? '?'}W</span>
          <span><Gauge size={12} style={{ verticalAlign: -1, color: '#22d3ee' }} /> {nvml.gpuClockMHz ?? '?'}MHz</span>
          <span>util {nvml.gpuUtil ?? '?'}%</span>
          <span>vram {nvml.vramUsedMB?.toFixed(0) ?? '?'}MB</span>
          <span>render {nvml.renderMs?.toFixed(1)}ms</span>
        </div>
      )}
      <label style={dim}>GPU power (W)</label>
      <StormChart dataRef={powerRef} label="power W" />
      {statsLine && <div style={mono}>{statsLine}</div>}
    </div>
  );
}

/* ================= 6. API BATTERY ================= */

export function BatteryPanel() {
  const [running, setRunning] = useState(false);
  const { rows, setRows } = useSteps();

  async function run() {
    setRunning(true); setRows([]);
    const res = await runBattery();
    for (const r of res) {
      setRows(prev => [...prev, { name: r.name, result: { status: r.status, detail: r.detail, ms: r.ms } }]);
    }
    setRunning(false);
  }

  return (
    <div style={card}>
      <h3 style={h3}>API Battery — every capability, pass/fail</h3>
      <p style={dim}>One real call per surface. http needs network; multi-window opens (and self-closes) a real child window.</p>
      <div><button style={btn} disabled={running} onClick={run}>{running ? 'Running…' : 'Run battery'}</button></div>
      {rows.length > 0 && <StepTable rows={rows} />}
      <p style={dim}>Manual-only (native UI side effects): dialog.open/save/pickFolder, shell.open, menu.showContext.</p>
    </div>
  );
}
