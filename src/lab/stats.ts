// Stats + formatting helpers for the Torture Chamber.

export interface Stats {
  n: number;
  min: number;
  p50: number;
  p95: number;
  p99: number;
  max: number;
  mean: number;
}

export function stats(samples: number[]): Stats {
  if (samples.length === 0) {
    return { n: 0, min: 0, p50: 0, p95: 0, p99: 0, max: 0, mean: 0 };
  }
  const s = [...samples].sort((a, b) => a - b);
  const pick = (p: number) => s[Math.min(s.length - 1, Math.floor((p / 100) * s.length))];
  const mean = s.reduce((a, b) => a + b, 0) / s.length;
  return {
    n: s.length,
    min: s[0],
    p50: pick(50),
    p95: pick(95),
    p99: pick(99),
    max: s[s.length - 1],
    mean,
  };
}

export const fmtMs = (n: number) => `${n.toFixed(2)} ms`;
export const fmtNum = (n: number) =>
  n >= 1_000_000 ? `${(n / 1_000_000).toFixed(2)}M` : n >= 1_000 ? `${(n / 1_000).toFixed(1)}k` : `${n}`;
export const fmtMBs = (n: number) => `${n.toFixed(2)} MB/s`;

export const now = () => performance.now();

export type RowResult =
  | { status: 'pending' }
  | { status: 'pass'; detail: string; ms?: number }
  | { status: 'fail'; detail: string; ms?: number };

export interface BatteryRow {
  name: string;
  result: RowResult;
}
