import { useEffect, useRef } from 'react';
import uPlot from 'uplot';
import 'uplot/dist/uPlot.min.css';

// Live line chart fed by a mutable ring buffer. The parent pushes samples
// and calls bump() (via ref) to refresh — we deliberately avoid React state
// per-sample because storm rates can hit 50k+/s.
export interface StormChartHandle {
  setData: (x: number[], y: number[]) => void;
}

export function StormChart({ dataRef, label }: {
  dataRef: React.MutableRefObject<{ x: number[]; y: number[] }>;
  label: string;
}) {
  const rootRef = useRef<HTMLDivElement>(null);
  const plotRef = useRef<uPlot | null>(null);

  useEffect(() => {
    if (!rootRef.current) return;
    const opts: uPlot.Options = {
      width: rootRef.current.clientWidth || 700,
      height: 180,
      legend: { show: false },
      cursor: { show: false },
      scales: { x: { time: false }, y: { auto: true } },
      axes: [
        { stroke: '#8b95b0', grid: { stroke: '#232a3d' }, ticks: { stroke: '#232a3d' } },
        { stroke: '#8b95b0', grid: { stroke: '#232a3d' }, ticks: { stroke: '#232a3d' } },
      ],
      series: [
        {},
        { label, stroke: '#4fd1a5', width: 1.5, points: { show: false } },
      ],
    };
    const plot = new uPlot(opts, [[], []] as uPlot.AlignedData, rootRef.current);
    plotRef.current = plot;
    const ro = new ResizeObserver(() => {
      if (rootRef.current) plot.setSize({ width: rootRef.current.clientWidth, height: 180 });
    });
    ro.observe(rootRef.current);
    return () => { ro.disconnect(); plot.destroy(); plotRef.current = null; };
  }, [label]);

  // Refresh loop — reads the mutable buffer 4x/s regardless of event rate.
  useEffect(() => {
    const id = setInterval(() => {
      const d = dataRef.current;
      plotRef.current?.setData([d.x, d.y] as uPlot.AlignedData);
    }, 250);
    return () => clearInterval(id);
  }, [dataRef]);

  return <div ref={rootRef} style={{ width: '100%' }} />;
}
