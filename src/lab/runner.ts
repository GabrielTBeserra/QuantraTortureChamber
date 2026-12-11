// Programmatic benchmark runners — used both by the UI panels and by the
// headless autorun mode (#autorun) that writes torture-results.json to disk.

import * as q from 'quantra-api';
import { tInvoke, tListen } from './trace';
import { stats, now, Stats } from './stats';

export interface StepResult { name: string; status: 'pass' | 'fail'; detail: string; ms: number; }

async function step(name: string, fn: () => Promise<string>): Promise<StepResult> {
  const t = now();
  try { return { name, status: 'pass', detail: await fn(), ms: now() - t }; }
  catch (e: any) { return { name, status: 'fail', detail: `${e?.code ?? ''} ${e?.message ?? e}`.slice(0, 120), ms: now() - t }; }
}

/* ---------- latency ---------- */

export interface LatencyResult {
  sequential: Stats;
  asyncPool: Stats;
  burst: { n: number; wallMs: number; perSec: number };
  stalledAt?: string; // which call hung (diagnosing IPC stalls)
}

export async function runLatency(): Promise<LatencyResult> {
  const timed = async (cmd: string, payload: any, tag: string, samples: number[]) => {
    const t = now();
    try {
      await tInvoke(cmd, payload, { timeout: 8000 });
      samples.push(now() - t);
      return true;
    } catch (e: any) {
      throw new Error(`${tag}: ${e?.message ?? e}`);
    }
  };

  for (let i = 0; i < 200; i++) {
    await timed('bench_echo', { v: i }, `warmup#${i}`, []); // warmup
  }
  const seq: number[] = [];
  for (let i = 0; i < 5000; i++) {
    try {
      await timed('bench_echo', { v: i }, `seq#${i}`, seq);
    } catch (e: any) {
      const partial = stats(seq);
      return { sequential: partial, asyncPool: stats([]), burst: { n: 0, wallMs: 0, perSec: 0 }, stalledAt: String(e) };
    }
  }
  const asy: number[] = [];
  for (let i = 0; i < 2000; i++) {
    try {
      await timed('bench_echo_async', { v: i }, `async#${i}`, asy);
    } catch (e: any) {
      return { sequential: stats(seq), asyncPool: stats(asy), burst: { n: 0, wallMs: 0, perSec: 0 }, stalledAt: String(e) };
    }
  }
  const N = 3000;
  const t = now();
  const results = await Promise.allSettled(Array.from({ length: N }, (_, i) =>
    tInvoke('bench_echo', { v: i }, { timeout: 15000 })));
  const wallMs = now() - t;
  const failed = results.filter(r => r.status === 'rejected').length;
  const res: LatencyResult = {
    sequential: stats(seq), asyncPool: stats(asy),
    burst: { n: N - failed, wallMs, perSec: (N - failed) / (wallMs / 1000) },
  };
  if (failed > 0) res.stalledAt = `burst: ${failed}/${N} rejected`;
  return res;
}

/* ---------- throughput ---------- */

export interface ThroughputRow { kb: number; avgMs: number; mbps: number; error?: string; }

export async function runThroughput(sizesKb = [1, 16, 64, 256, 1024, 4096, 16384, 32768]): Promise<ThroughputRow[]> {
  const out: ThroughputRow[] = [];
  for (const kb of sizesKb) {
    try {
      const payload = 'A'.repeat(kb * 1024);
      const reps = kb >= 16384 ? 2 : 3;
      const t = now();
      for (let i = 0; i < reps; i++) {
        await tInvoke('bench_echo', { data: payload }, { timeout: 120000 });
      }
      const avgMs = (now() - t) / reps;
      out.push({ kb, avgMs, mbps: ((kb / 1024) * 2) / (avgMs / 1000) });
    } catch (e: any) {
      out.push({ kb, avgMs: 0, mbps: 0, error: String(e?.message ?? e).slice(0, 100) });
    }
  }
  return out;
}

/* ---------- event storm ---------- */

export interface StormResult {
  sent: number; received: number; missing: number; lossPct: number;
  rateActual: number; secs: number; aborted: boolean; error?: string;
  peakRecvPerSec: number;
}

export async function runStorm(opts: { rate: number; total: number },
  onSample?: (t: number, evPerSec: number) => void): Promise<StormResult> {
  const ac = new AbortController();
  const st = { received: 0, missing: 0, expected: 0 };
  let lastCount = 0;
  let peak = 0;
  const t0 = now();
  const sampler = setInterval(() => {
    const perSec = (st.received - lastCount) / 0.5;
    lastCount = st.received;
    peak = Math.max(peak, perSec);
    onSample?.((now() - t0) / 1000, perSec);
  }, 500);

  const unlisten = await tListen<{ seq: number }>('storm_tick', (p) => {
    if (p.seq !== st.expected) st.missing += Math.max(0, p.seq - st.expected);
    st.expected = p.seq + 1;
    st.received++;
  });

  try {
    const r = await tInvoke<{ sent: number; secs: number; rateActual: number; cancelled: boolean }>(
      'bench_storm', opts, { signal: ac.signal, timeout: 600000 });
    return {
      sent: r.sent, received: st.received, missing: st.missing,
      lossPct: 100 * Math.max(0, r.sent - st.received - st.missing) / Math.max(1, r.sent),
      rateActual: r.rateActual, secs: r.secs, aborted: r.cancelled,
      peakRecvPerSec: peak,
    };
  } catch (e: any) {
    return {
      sent: 0, received: st.received, missing: st.missing, lossPct: 0,
      rateActual: 0, secs: (now() - t0) / 1000, aborted: e?.name === 'AbortError',
      error: String(e?.message ?? e), peakRecvPerSec: peak,
    };
  } finally {
    clearInterval(sampler);
    unlisten();
  }
}

/* ---------- fs gauntlet ---------- */

export async function runFsGauntlet(): Promise<StepResult[]> {
  const out: StepResult[] = [];
  const base = '$CWD/data/torture';
  const push = (r: StepResult) => out.push(r);

  push(await step('mkdir tree', async () => { await q.fs.mkdir(`${base}/sub/deep`); return 'created'; }));
  const N = 200;
  push(await step(`write ${N} files (parallel)`, async () => {
    const t = now();
    await Promise.all(Array.from({ length: N }, (_, i) =>
      q.fs.writeTextFile(`${base}/f${i}.txt`, `file-${i}-` + 'x'.repeat(4096))));
    return `${(N / ((now() - t) / 1000)).toFixed(0)} files/s`;
  }));
  push(await step('readDir → 200+ entries', async () => {
    const d = await q.fs.readDir(base);
    if (d.length < N) throw new Error(`got ${d.length}`);
    return `${d.length} entries`;
  }));
  push(await step('rename + copy + stat', async () => {
    await q.fs.rename(`${base}/f0.txt`, `${base}/renamed.txt`);
    await q.fs.copy(`${base}/f1.txt`, `${base}/sub/copy.txt`);
    const s = await q.fs.stat(`${base}/renamed.txt`);
    return `size=${s.size}`;
  }));
  push(await step('read + verify content', async () => {
    const c = await q.fs.readTextFile(`${base}/f2.txt`);
    if (!c.startsWith('file-2-')) throw new Error('content mismatch');
    return `${c.length} bytes verified`;
  }));
  push(await step('fs.watch captures writes', async () => {
    const w = await q.fs.watch(base);
    let events = 0;
    const un = await tListen('fs:watch', () => events++);
    await Promise.all(Array.from({ length: 20 }, (_, i) => q.fs.writeTextFile(`${base}/w${i}.txt`, 'w')));
    await new Promise(r => setTimeout(r, 700));
    un(); await q.fs.unwatch(w.watchId);
    if (events === 0) throw new Error('0 watch events');
    return `${events} watch events`;
  }));
  push(await step('cleanup (remove tree)', async () => { await q.fs.remove(base); return 'removed'; }));
  push(await step('DENY: read outside allowlist', async () => {
    try { await q.fs.readTextFile('C:/Windows/System32/drivers/etc/hosts'); }
    catch { return 'blocked'; }
    throw new Error('ALLOWED — security failure!');
  }));
  push(await step('DENY: ../ traversal escape', async () => {
    try { await q.fs.readTextFile('$CWD/data/../../../Windows/System32/drivers/etc/hosts'); }
    catch { return 'blocked'; }
    throw new Error('ALLOWED — traversal bypass!');
  }));
  push(await step('typed error {code} on bad invoke', async () => {
    try { await tInvoke('no_such_command_xyz'); }
    catch (e: any) { return e?.code ? `code=${e.code}` : `rejected (no code): ${String(e).slice(0, 50)}`; }
    throw new Error('invoke succeeded?!');
  }));
  return out;
}

/* ---------- cancellation ---------- */

export interface CancelResult { aborted: boolean; abortLatencyMs: number; pctAtAbort: number; detail: string; }

export async function runCancelJob(limit = 490000000, abortAfterMs = 700): Promise<CancelResult> {
  const ac = new AbortController();
  let pct = 0;
  const un = await tListen<{ pct: number }>('job_progress', p => { pct = Math.min(100, p.pct); });
  const tAbort = new Promise<number>(r => setTimeout(() => { ac.abort(); r(now()); }, abortAfterMs));
  const t0 = now();
  try {
    await tInvoke('bench_job', { limit }, { signal: ac.signal, timeout: 600000 });
    return { aborted: false, abortLatencyMs: -1, pctAtAbort: pct, detail: 'job completed without abort' };
  } catch (e: any) {
    const tAbortAt = await tAbort;
    return {
      aborted: e?.name === 'AbortError',
      abortLatencyMs: now() - tAbortAt,
      pctAtAbort: pct,
      detail: e?.name === 'AbortError' ? 'AbortError' : `${e?.name ?? 'err'}: ${String(e?.message ?? e).slice(0, 80)}`,
    };
  } finally {
    un();
    void t0;
  }
}

/* ---------- API battery ---------- */

export async function runBattery(): Promise<StepResult[]> {
  const out: StepResult[] = [];
  const push = (r: StepResult) => out.push(r);

  push(await step('app.version', async () => JSON.stringify(await q.app.version())));
  push(await step('os.info', async () => {
    const i = await q.os.info();
    return `${i.platform}/${i.arch} ${i.cpuCount}c ${i.totalMemoryMB}MB`;
  }));
  push(await step('os.paths', async () => `exeDir=${(await q.os.paths()).exeDir.slice(0, 50)}`));
  push(await step('clipboard roundtrip', async () => {
    const s = `torture-${Date.now()}`;
    await q.clipboard.writeText(s);
    const r = await q.clipboard.readText();
    if (r !== s) throw new Error(`mismatch: ${r.slice(0, 30)}`);
    return 'verified';
  }));
  push(await step('appWindow.getState', async () => JSON.stringify(await q.appWindow.getState())));
  push(await step('appWindow.setTitle', async () => {
    await q.appWindow.setTitle('TORTURE');
    await q.appWindow.setTitle('my-app');
    return 'set+restored';
  }));
  push(await step('appWindow.resize roundtrip', async () => {
    await q.appWindow.setSize(800, 600);
    const s = await q.appWindow.getSize();
    await q.appWindow.setSize(1024, 720);
    return `got ${s.width}x${s.height}`;
  }));
  push(await step('appWindow.eval 1+1', async () => {
    const r = await q.appWindow.eval<number>('1+1');
    if (r !== 2) throw new Error(`got ${r}`);
    return '=2';
  }));
  push(await step('notify', async () => { await q.notify('Torture Chamber', 'battery running'); return 'sent'; }));
  push(await step('menu.set native', async () => {
    await q.menu.set([{ label: 'Torture', submenu: [{ id: 't.x', label: 'Item', accelerator: 'Ctrl+T' }] }]);
    return 'applied';
  }));
  push(await step('shortcuts register/unregister', async () => {
    const id = await q.shortcuts.register('Ctrl+Shift+T');
    await q.shortcuts.unregister(id);
    return `id=${id}`;
  }));
  push(await step('tray set/remove', async () => {
    await q.tray.set({ tooltip: 'torture' });
    await q.tray.remove();
    return 'ok';
  }));
  push(await step('http.request (network)', async () => {
    const r = await q.http.request('https://httpbin.org/get', { timeoutMs: 8000 });
    if (r.status !== 200) throw new Error(`status ${r.status}`);
    return `HTTP ${r.status}, ${r.body.length}b`;
  }));
  push(await step('multi-window create+emitTo+selfclose', async () => {
    const id = await q.appWindow.create({ title: 'torture-child', width: 400, height: 300 });
    await new Promise(r => setTimeout(r, 1500));
    await q.emitTo(id, 'torture_ping', {});
    await new Promise(r => setTimeout(r, 800));
    return `child id=${id} pinged (should have self-closed)`;
  }));
  push(await step('app.launchUrl', async () => `"${await q.app.launchUrl()}"`));
  push(await step('sysmon_info (native APIs)', async () => {
    const i = await tInvoke<any>('sysmon_info');
    if (!i.cpuName && !i.gpuName) throw new Error('empty native info');
    return `${i.cpuName?.slice(0, 40)} | ${i.gpuName?.slice(0, 30)} ${((i.gpuVramMB ?? 0) / 1024).toFixed(1)}GB`;
  }));
  return out;
}

/* ---------- full autorun ---------- */

export interface TortureReport {
  startedAt: string; finishedAt?: string;
  latency?: LatencyResult;
  throughput?: ThroughputRow[];
  storm?: StormResult;
  fs?: StepResult[];
  cancel?: CancelResult;
  battery?: StepResult[];
  fatal?: string;
  phaseErrors?: Record<string, string>;
}

export async function runEverything(onPhase?: (name: string) => void): Promise<TortureReport> {
  const report: TortureReport = { startedAt: new Date().toISOString(), phaseErrors: {} };
  const phase = async (name: string, fn: () => Promise<void>) => {
    onPhase?.(name);
    try { await fn(); }
    catch (e: any) { report.phaseErrors![name] = String(e?.message ?? e).slice(0, 200); }
  };
  await phase('latency', async () => { report.latency = await runLatency(); });
  await phase('throughput', async () => { report.throughput = await runThroughput([1, 64, 1024, 8192, 32768]); });
  await phase('storm', async () => { report.storm = await runStorm({ rate: 20000, total: 60000 }); });
  await phase('fs', async () => { report.fs = await runFsGauntlet(); });
  await phase('cancel', async () => { report.cancel = await runCancelJob(); });
  await phase('battery', async () => { report.battery = await runBattery(); });
  await phase('sysmon', async () => {
    const ac = new AbortController();
    let ticks = 0; let lastCpu = -1; let coreCount = 0; let memUsed = 0;
    const un = await tListen<any>('sysmon_tick', (t) => {
      ticks++;
      if (t.cpu != null) lastCpu = t.cpu;
      if (t.cores) coreCount = t.cores.length;
      if (t.memUsedMB) memUsed = t.memUsedMB;
    });
    setTimeout(() => ac.abort(), 3000);
    await tInvoke('sysmon_stream', { intervalMs: 250 }, { signal: ac.signal, timeout: 10000 }).catch(() => {});
    un();
    (report as any).sysmon = { ticks, lastCpu, coreCount, memUsedMB: memUsed };
  });
  await phase('raymarch', async () => {
    const run = async (w: number, h: number, frames: number) => {
      let recv = 0, expected = 0, lost = 0, bytes = 0;
      let last: any = null;
      const un = await tListen<any>('raymarch_frame', (f) => {
        lost += Math.max(0, f.seq - expected);
        expected = f.seq + 1;
        recv++;
        bytes += f.imgBytes ?? 0;
        last = f;
      });
      const r = await tInvoke<any>('gpu_raymarch',
        { width: w, height: h, frames, intervalMs: 0, power: 8, quality: 85 },
        { timeout: 120000 });
      un();
      return {
        res: `${w}x${h}`, codec: r.codec, emitted: r.frames, received: recv,
        droppedInQueue: lost, fpsNative: +r.fpsNative.toFixed(1),
        avgRenderMs: +r.avgRenderMs.toFixed(1), avgEncodeMs: +r.avgEncodeMs?.toFixed(1),
        mbStreamed: +(bytes / 1048576).toFixed(1),
        lastFrameNvml: last ? {
          gpuTempC: last.gpuTempC, gpuPowerW: last.gpuPowerW,
          gpuClockMHz: last.gpuClockMHz, gpuUtil: last.gpuUtil,
        } : null,
        error: r.error ?? null,
      };
    };
    (report as any).raymarch = {
      hd720: await run(1280, 720, 60),
      uhd4k: await run(3840, 2160, 3),
    };
  });
  report.finishedAt = new Date().toISOString();
  try {
    await q.fs.mkdir('$CWD/data');
    await q.fs.writeTextFile('$CWD/data/torture-results.json', JSON.stringify(report, null, 2));
  } catch { /* best effort */ }
  return report;
}
