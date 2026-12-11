#pragma once
namespace quantra { class App; }

// Registers the GPU raymarch + NVML telemetry handlers (Windows only —
// no-ops elsewhere).
void register_raymarch_handlers(quantra::App& app);
