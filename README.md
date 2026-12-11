# QUANTRA TORTURE CHAMBER

A stress-test **showcase application** for [Quantra](https://github.com/GabrielTBeserra/Quantra) — a C++20 + OS-native-WebView desktop framework (Electron/Tauri alternative).

This app exists to answer one question with numbers, not vibes: **how good is the framework, really?** It measures IPC latency and throughput under real load, proves the native backend does things pure JS can't (GPU shaders, PDH counters, NVML, registry), races V8 against native threads on identical algorithms — and renders the whole thing in a mission-control console UI.

![stack](https://img.shields.io/badge/C%2B%2B-20-00599C) ![webview](https://img.shields.io/badge/WebView2-native-22d3ee) ![gpu](https://img.shields.io/badge/D3D11-raymarching-blueviolet) ![license](https://img.shields.io/badge/framework-0.3.0-orange)

---

## The Panels

| # | Panel | What it proves | Native APIs exercised |
|---|-------|----------------|------------------------|
| 01 | **Bridge Monitor** | The IPC channel made visible — every `invoke`/`listen` tapped, live feed + RTT + evt/s sparkline | `postMessage` marshal queue |
| 02 | **JS vs C++ Duel** | Identical algorithm (π via Nilakantha, primes via Eratosthenes) running in V8 and the native pool *simultaneously* | `std::jthread` pool, `job_progress` events |
| 03 | **Software vs GPU** | The **same Mandelbulb shader** — scalar JS raymarcher painting row-by-row vs D3D11 Full-HD stream. ~500× pixels/s ratio | D3D11, WIC JPEG, NVML |
| 04 | **Latency** | p50/p95/p99 invoke round-trips (~0.10ms p50, ~7,300 invokes/s measured) | invoke dispatch |
| 05 | **Throughput** | Payload sweep 1KB→32MB echo, integrity-checked (~70MB/s round-trip) | JSON codec |
| 06 | **Event Storm** | C++ worker broadcasting `storm_tick` at target rate — 60k events @ 20k/s with **zero loss** | thread pool → marshal queue |
| 07 | **fs Gauntlet** | Real tempdir: 4,000 files/s writes, watch events, and **denial probes** (outside-allowlist + `../` traversal both blocked) | `std::filesystem`, allowlist+canonicalization |
| 08 | **Kill Switch** | `AbortSignal` → `std::stop_token` — a 490M-sieve job cancelled mid-flight | cancellation bridge |
| 09 | **Sys Monitor** | CPU% per core, RAM, battery, GPU + VRAM — streamed live | **PDH**, `GlobalMemoryStatusEx`, `GetSystemPowerStatus`, **DXGI**, registry |
| 10 | **GPU Raymarch** | Interactive Mandelbulb — **free-fly camera** (drag + WASD) where `gpu_cam` invokes ride *back* into the render loop 30×/s | D3D11 pixel shader, NVML temp/power/clocks |
| 11 | **Asteroid Run 3D** | Three.js game — WebGL + pointer input + high score persisted via `fs` | WebGL, `fs.writeTextFile` |
| 12 | **HELLFORGE** | A full Doom-style FPS — software raycaster, procedural textures, synthesized WebAudio, wave AI | Canvas2D, WebAudio, pointer lock |
| 13 | **API Battery** | One real call per capability: clipboard, tray, menus, shortcuts, notifications, `eval`, `http`, `eval`, multi-window `emitTo`… | 30+ `quantra:*` commands |

---

## Measured numbers (real hardware: Ryzen 5 5600XT + RTX 4060 Ti)

```
invoke latency      p50 0.10ms · p99 0.30ms · ~7,300 invokes/s
throughput          ~70 MB/s round-trip · 32MB payload intact
event storm         60,000 events @ 20k/s · 0 lost · 0 reordered
fs                  ~4,000 file writes/s · fs.watch verified
security            outside-allowlist read BLOCKED · ../ traversal BLOCKED
GPU raymarch        720p @ ~30fps JPEG-streamed · NVML telemetry live
```

Raw data lands in `build/Release/data/torture-results.json`.

---

## Native backend (`src-cpp/`)

| Handler | Type | What it does |
|---------|------|--------------|
| `bench_echo` | sync | Instant echo — latency floor probe |
| `bench_echo_async` | async | Same, via pool |
| `bench_storm` | cancellable | Worker thread emitting `storm_tick` at a target rate |
| `bench_job` | cancellable | Prime sieve with `job_progress` events (Kill Switch + Duel) |
| `bench_pi` | cancellable | Nilakantha π series — JS implements the identical algorithm |
| `sysmon_info` | sync | Registry CPU name, DXGI adapter + VRAM, battery, uptime |
| `sysmon_stream` | cancellable | PDH per-core CPU% + memory → `sysmon_tick` events |
| `gpu_raymarch` | cancellable | D3D11 Mandelbulb render → WIC JPEG → base64 → `raymarch_frame` + NVML stats |
| `gpu_cam` | sync | Free-fly camera state consumed by the render loop via mutex |
| `nvml_info` | sync | NVIDIA driver telemetry snapshot (`nvml.dll` dynamic load) |

`raymarch.cpp` (~500 lines) is self-contained: D3D11 device, fullscreen-triangle VS + Mandelbulb PS compiled via `D3DCompile`, 64-byte constant buffer (params + free-fly camera), staging-texture readback, **WIC JPEG encoder**, and **NVML** loaded at runtime — no NVIDIA SDK needed.

---

## Architecture tricks used

- **Headless autorun**: `touch data/.autorun` before launching → the app runs the *entire suite* via the framework's own `fs` API and writes `torture-results.json`. No UI automation needed.
- **Bridge tap** (`src/lab/trace.ts`): `tInvoke`/`tListen` wrappers count, time and feed every bridge crossing — that's what powers the Bridge Monitor and the header's live `bridge rtt` LED.
- **All panels stay mounted** — charts and results survive tab switches; the Dock is just `display` toggling.

## UI stack

`React 19` + `quantra-api` typed wrappers · `uplot` charts · `@tanstack/react-virtual` logs · **React Bits** (Dock, SplitText, ClickSpark, StarBorder) · **GSAP** · `lucide-react` icons · **JetBrains Mono + Space Grotesk** via `@fontsource` (fully offline).

---

## Commands

```bash
npm run dev       # Vite dev server + native window with HMR
npm run build     # Compile C++ backend (Release) + bundle frontend
npm run package   # Distributable bundle in out/
```

## Structure

```
├── src/
│   ├── lab/          # Torture suite: panels, runners, trace tap, charts
│   ├── game/         # AsteroidRun (Three.js) + doom/ (raycaster FPS)
│   ├── bits/         # React Bits components (Dock, SplitText, …)
│   └── App.tsx       # Console shell — dock nav, section tags, LEDs
├── src-cpp/
│   ├── main.cpp      # bench_* / sysmon_* handlers
│   ├── raymarch.cpp  # D3D11 + WIC + NVML pipeline
│   └── quantra/      # Vendored framework core
└── *.txt             # Audit trail: GAPS, FIXES-RODADA2/3, TORTURE-REPORT
```

## Bugs this app found in the framework

Real ones, documented in `TORTURE-REPORT.txt` / `FIXES-RODADA3.txt`:

- **T1** — 3,000 parallel invokes overflow the marshal queue and *drop invoke responses* (not just events): ~1,700 hung. Fix: never drop responses, or fail-fast with `QUEUE_OVERFLOW`.
- **T2** — `http.request` contract mismatch: C++ returns `bodyText`/`bodyBase64`, `.d.ts` promises `body`.
- **T3** — `setSize`/`getSize` outer-vs-client rect inconsistency.
- **N1** — scaffold `res/app.ico` shipped UTF-8-corrupted → `RC2176` breaks every new project build (fixed locally).
- **Crash-on-close** — `0xC0000005` when a window closes while async jobs stream: teardown must cancel jobs and block `emit` after webview destruction.
