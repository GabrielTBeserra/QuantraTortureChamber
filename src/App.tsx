import { useEffect, useState } from 'react';
import { listen, appWindow, fs } from 'quantra-api';
import { runEverything } from './lab/runner';
import { LatencyPanel, ThroughputPanel, StormPanel, FsPanel, CancelPanel, SysmonPanel, GpuPanel, BatteryPanel } from './lab/panels';
import AsteroidRun from './game/AsteroidRun';
import DoomGame from './game/doom/DoomGame';
import { BridgePanel, DuelPanel, VsPanel } from './lab/monitor';
import { trace, subscribeTrace } from './lab/trace';
import { Zap, ArrowLeftRight, CloudLightning, FolderSearch, OctagonX,
         Activity, Gem, Rocket, Skull, BatteryCharging } from 'lucide-react';
import Dock from './bits/Dock';
import SplitText from './bits/SplitText/SplitText';
import ClickSpark from './bits/ClickSpark/ClickSpark';
import StarBorder from './bits/StarBorder';

// Autorun trigger: the launcher creates $CWD/data/.autorun before starting
// the app — no URL overrides needed, production navigation stays untouched.
const AUTORUN_MARKER = '$CWD/data/.autorun';

const ico = (C: typeof Zap) => <C size={20} strokeWidth={1.8} />;

const TABS = [
  { id: 'bridge', label: 'Bridge Monitor', apis: 'postMessage · marshal', icon: ico(Activity), el: <BridgePanel /> },
  { id: 'duel', label: 'JS vs C++ Duel', apis: 'thread pool', icon: ico(Zap), el: <DuelPanel /> },
  { id: 'vs', label: 'Software vs GPU', apis: 'D3D11 vs V8 scalar', icon: ico(Gem), el: <VsPanel /> },
  { id: 'latency', label: 'Latency', apis: 'invoke dispatch', icon: ico(ArrowLeftRight), el: <LatencyPanel /> },
  { id: 'throughput', label: 'Throughput', apis: 'JSON codec', icon: ico(ArrowLeftRight), el: <ThroughputPanel /> },
  { id: 'storm', label: 'Event Storm', icon: ico(CloudLightning), apis: 'pool → queue', el: <StormPanel /> },
  { id: 'fs', label: 'fs Gauntlet', icon: ico(FolderSearch), apis: 'std::filesystem', el: <FsPanel /> },
  { id: 'cancel', label: 'Kill Switch', icon: ico(OctagonX), apis: 'std::stop_token', el: <CancelPanel /> },
  { id: 'sysmon', label: 'Sys Monitor', icon: ico(Activity), apis: 'PDH · DXGI · Registry', el: <SysmonPanel /> },
  { id: 'gpu', label: 'GPU Raymarch', icon: ico(Gem), apis: 'D3D11 · WIC · NVML', el: <GpuPanel /> },
  { id: 'game', label: 'Asteroid Run 3D', icon: ico(Rocket), apis: 'WebGL · fs persist', el: <AsteroidRun /> },
  { id: 'doom', label: 'HELLFORGE FPS', icon: ico(Skull), apis: 'Canvas2D · WebAudio', el: <DoomGame /> },
  { id: 'battery', label: 'API Battery', icon: ico(BatteryCharging), apis: '30+ commands', el: <BatteryPanel /> },
];

export default function App() {
  const [tab, setTab] = useState('bridge');
  const [phase, setPhase] = useState<string | null>(null);
  const [done, setDone] = useState(false);
  const [rtt, setRtt] = useState(0);

  useEffect(() => subscribeTrace(() => setRtt(trace.lastRtt)), []);

  // Any window that receives 'torture_ping' self-closes — used by the
  // multi-window battery test (create → emitTo → child self-closes).
  useEffect(() => {
    let un: (() => void) | undefined;
    listen('torture_ping', () => {
      setTimeout(() => { appWindow.close(); }, 200);
    }).then(u => { un = u; });
    return () => un?.();
  }, []);

  // Autorun: if $CWD/data/.autorun exists, run the full suite and write
  // $CWD/data/torture-results.json via the quantra fs API. Boot decisions are
  // logged to boot-log.txt for headless diagnosis.
  useEffect(() => {
    let cancelled = false;
    const blog = (line: string) =>
      fs.writeTextFile('$CWD/data/boot-log.txt', `${Date.now()} ${line}\n`, true).catch(() => {});
    (async () => {
      try {
        const ex = await fs.exists(AUTORUN_MARKER);
        await blog(`exists=${ex}`);
        if (!ex) return;
        // require successful delete — also prevents a child window from
        // double-firing autorun (marker is gone by the time it mounts)
        await fs.remove(AUTORUN_MARKER);
        await blog('removed');
      } catch (e) {
        await blog(`err=${String(e)}`);
        return;
      }
      await new Promise(r => setTimeout(r, 400));
      const report = await runEverything(p => { if (!cancelled) setPhase(p); });
      await blog(`done fatal=${report.fatal ?? 'none'}`);
      if (!cancelled) { setPhase(null); setDone(true); }
    })();
    return () => { cancelled = true; };
  }, []);

  return (
    <ClickSpark sparkColor="#38bdf8" sparkCount={10} sparkRadius={22}>
      <div style={{
        width: '100%', maxWidth: 980, margin: '0 auto', padding: '1.5rem 1rem 8rem',
        display: 'flex', flexDirection: 'column', gap: '1.1rem', position: 'relative',
      }}>
        <header className="console-header">
          <div>
            <SplitText
              text="QUANTRA TORTURE CHAMBER"
              tag="h1"
              splitType="chars"
              staggerFrom="center"
              duration={0.8}
              delay={28}
              className="console-title"
            />
            <p className="console-sub">absolute ipc · api · gpu stress suite</p>
          </div>
          <div className="sys-tags">
            <span className="led cyan">framework 0.3.0</span>
            <span className="led">webview2 · d3d11 · win32</span>
            <span className="led warn">bridge rtt {rtt.toFixed(2)}ms</span>
          </div>
        </header>

        {(phase || done) && (
          <StarBorder color={done ? '#10b981' : '#38bdf8'} duration={4}>
            <div style={{
              padding: '0.7rem 1rem', textAlign: 'center',
              color: done ? '#34d399' : '#38bdf8', fontFamily: 'ui-monospace,monospace', fontSize: '0.85rem',
            }}>
              {done ? 'AUTORUN COMPLETE — results written to data/torture-results.json' : `AUTORUN: phase=${phase}…`}
            </div>
          </StarBorder>
        )}

        {/* keep all panels mounted so results/charts survive tab switches */}
        {TABS.map((t, i) => (
          <div key={t.id} style={{ display: tab === t.id ? 'block' : 'none' }}>
            <div className="section-tag">{String(i + 1).padStart(2, '0')} // {t.label} · {t.apis}</div>
            {t.el}
          </div>
        ))}

        {/* macOS-style dock navigation — fixed to viewport bottom */}
        <div className="dock-scope">
          <Dock
            theme="dark"
            position="bottom"
            magnification={64}
            distance={140}
            baseItemSize={42}
            panelHeight={62}
            accentColor="#22d3ee"
            showLabels
            showIndicators
            style={{ position: 'fixed' }}
            items={TABS.map(t => ({
              icon: t.icon,
              label: t.label,
              active: tab === t.id,
              onClick: () => setTab(t.id),
            }))}
          />
        </div>
      </div>
    </ClickSpark>
  );
}
