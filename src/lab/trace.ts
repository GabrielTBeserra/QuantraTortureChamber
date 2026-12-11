import * as q from 'quantra-api';

// Bridge tap — wraps invoke/listen so every call is counted, timed and fed
// into a live feed. Makes the JS↔C++ channel visible as data.

export interface TraceEntry {
  dir: 'out' | 'in' | 'err' | 'evt';
  name: string;
  ms?: number;
  bytes?: number;
  at: number;
}

export const trace = {
  invokes: 0,
  eventsIn: 0,
  bytesIn: 0,
  lastRtt: 0,
  errors: 0,
  feed: [] as TraceEntry[],
};

const subs = new Set<() => void>();
let flushT: ReturnType<typeof setTimeout> | null = null;
function notify() {
  if (flushT) return;
  flushT = setTimeout(() => { flushT = null; subs.forEach(f => f()); }, 120);
}
export function subscribeTrace(fn: () => void) { subs.add(fn); return () => { subs.delete(fn); }; }

const FEED_MAX = 14;
function push(e: TraceEntry) {
  trace.feed.push(e);
  if (trace.feed.length > FEED_MAX) trace.feed.shift();
  notify();
}
let evtSample = 0;

export async function tInvoke<T = any>(cmd: string, args?: unknown, opts?: { signal?: AbortSignal; timeout?: number }): Promise<T> {
  trace.invokes++;
  push({ dir: 'out', name: cmd, at: Date.now() });
  const t0 = performance.now();
  try {
    const r = await q.invoke<T>(cmd as never, args as never, opts as never);
    const ms = performance.now() - t0;
    trace.lastRtt = ms;
    const bytes = JSON.stringify(r).length;
    trace.bytesIn += bytes;
    push({ dir: 'in', name: cmd, ms, bytes, at: Date.now() });
    return r;
  } catch (err) {
    trace.errors++;
    push({ dir: 'err', name: cmd, ms: performance.now() - t0, at: Date.now() });
    throw err;
  }
}

export function tListen<T = any>(event: string, cb: (e: T) => void): Promise<() => void> {
  return q.listen<T>(event, (e) => {
    trace.eventsIn++;
    // sample the feed — a storm would flood it
    if (++evtSample % 137 === 0) {
      push({ dir: 'evt', name: `${event} ×${trace.eventsIn}`, at: Date.now() });
    }
    cb(e);
  });
}
