#include <quantra/app.hpp>
#include "raymarch.hpp"
#include <algorithm>
#include <iostream>
#include <chrono>
#include <stop_token>
#include <thread>
#include <vector>
#include <cmath>

#if defined(_WIN32)
#define NOMINMAX // windows.h min/max macros break std::min/std::max
#include <windows.h>
#include <pdh.h>
#include <dxgi.h>
#endif

int main(int argc, char* argv[]) {
    quantra::App app;

    // 1. Synchronous command
    app.handle("greet", [](const quantra::json& args) -> quantra::json {
        std::string name = args.value("name", "Developer");
        auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

        return {
            {"greeting", "Hello " + name + "! Greetings from native C++20."},
            {"timestamp", now}
        };
    });

    // 2. Asynchronous command (runs in worker thread pool)
    app.handle_async("compute_primes", [](const quantra::json& args, auto resolve, auto reject) {
        int limit = args.value("limit", 50000);
        if (limit < 2 || limit > 5000000) {
            reject("Limit must be between 2 and 5,000,000");
            return;
        }

        // Sieve of Eratosthenes
        std::vector<bool> is_prime(limit + 1, true);
        is_prime[0] = is_prime[1] = false;
        int count = 0;
        int max_prime = 2;

        for (int p = 2; p * p <= limit; p++) {
            if (is_prime[p]) {
                for (int i = p * p; i <= limit; i += p) {
                    is_prime[i] = false;
                }
            }
        }

        for (int p = 2; p <= limit; p++) {
            if (is_prime[p]) {
                count++;
                max_prime = p;
            }
        }

        resolve({
            {"limit", limit},
            {"count", count},
            {"maxPrime", max_prime}
        });
    });

    // 3. Event broadcaster
    app.handle("broadcast_event", [&app](const quantra::json& args) -> quantra::json {
        std::string msg = args.value("message", "System notification");
        auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

        app.emit("system_event", {
            {"message", msg},
            {"timestamp", now}
        });

        return { {"success", true} };
    });

    // ---------- Torture Chamber bench handlers ----------

    // Round-trip echo: returns the payload verbatim. Used by the frontend to
    // measure IPC latency (sequential & burst) and throughput (payload sweep).
    app.handle("bench_echo", [](const quantra::json& args) -> quantra::json {
        return args;
    });

    // Same echo routed through the worker pool — isolates pool dispatch cost.
    app.handle_async("bench_echo_async", [](const quantra::json& args, auto resolve, auto /*reject*/) {
        resolve(args);
    });

    // Event storm: emits `storm_tick` {seq} at `rate` Hz until `total` events,
    // or until the JS side aborts (AbortSignal -> stop_token). Emitted from a
    // worker thread, so it stresses the UI-thread marshal queue + webview
    // postMessage path at full pressure.
    app.handle_async_cancellable("bench_storm",
        [&app](const quantra::json& args, auto resolve, auto /*reject*/, std::stop_token st) {
            int rate = std::clamp(args.value("rate", 1000), 1, 500000);
            int total = std::clamp(args.value("total", 10000), 1, 10000000);
            auto interval = std::chrono::duration<double>(1.0 / rate);
            auto t0 = std::chrono::steady_clock::now();
            auto next = t0;
            int sent = 0;
            while (sent < total && !st.stop_requested()) {
                app.emit("storm_tick", {{"seq", sent}});
                ++sent;
                next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(interval);
                std::this_thread::sleep_until(next);
            }
            double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            resolve({{"sent", sent}, {"secs", secs},
                     {"rateActual", secs > 0 ? sent / secs : 0.0},
                     {"cancelled", st.stop_requested()}});
        });

    // Cancellable long job: chunked sieve emitting `job_progress` {pct}.
    // AbortSignal mid-run must produce AbortError JS-side and stop the worker.
    app.handle_async_cancellable("bench_job",
        [&app](const quantra::json& args, auto resolve, auto /*reject*/, std::stop_token st) {
            int limit = std::clamp(args.value("limit", 5000000), 1000, 500000000);
            std::vector<bool> is_prime(limit + 1, true);
            is_prime[0] = is_prime[1] = false;
            const int CHUNK = 500000;
            for (int base = 2; base * (int64_t)base <= limit; base += CHUNK) {
                if (st.stop_requested()) {
                    resolve({{"cancelled", true}, {"limit", limit}});
                    return;
                }
                int hi = (int)std::min<int64_t>((int64_t)base + CHUNK,
                                                (int64_t)std::sqrt(limit) + 1);
                for (int p = base; p <= hi && p * (int64_t)p <= limit; p++) {
                    if (is_prime[p]) {
                        for (int64_t i = (int64_t)p * p; i <= limit; i += p) is_prime[i] = false;
                    }
                }
                double pct = 100.0 * hi / (std::sqrt(limit) + 1.0);
                app.emit("job_progress", {{"pct", std::min(pct, 100.0)}});
            }
            int count = 0;
            for (int p = 2; p <= limit && !st.stop_requested(); p++) count += is_prime[p];
            resolve({{"cancelled", st.stop_requested()}, {"limit", limit}, {"count", count}});
        });

    // bench_pi — Nilakantha series π = 3 + Σ (-1)^k 4/((2k)(2k+1)(2k+2)).
    // Identical algorithm is implemented in JS for the duel panel.
    app.handle_async_cancellable("bench_pi",
        [&app](const quantra::json& args, auto resolve, auto /*reject*/, std::stop_token st) {
            long long terms = std::clamp<long long>(args.value("terms", 10000000LL), 1000, 500000000LL);
            double sum = 0.0;
            const long long CHUNK = 4000000;
            for (long long base = 1; base <= terms; base += CHUNK) {
                if (st.stop_requested()) {
                    resolve({{"cancelled", true}, {"terms", terms}});
                    return;
                }
                long long hi = std::min(base + CHUNK - 1, terms);
                for (long long k = base; k <= hi; k++) {
                    double d = 4.0 / ((2.0 * k) * (2.0 * k + 1) * (2.0 * k + 2));
                    sum += (k & 1) ? d : -d;
                }
                app.emit("job_progress", {{"pct", 100.0 * hi / terms}});
            }
            resolve({{"cancelled", false}, {"pi", 3.0 + sum}, {"terms", terms}});
        });

    // ---------- Native system monitor (impossible from pure JS) ----------

    // sysmon_info — static hardware inventory via Win32/PDH/DXGI/registry.
    app.handle("sysmon_info", [](const quantra::json&) -> quantra::json {
        quantra::json info;
        info["logicalCores"] = std::thread::hardware_concurrency();
#if defined(_WIN32)
        char cpu_name[256] = {};
        DWORD sz = sizeof(cpu_name);
        if (RegGetValueA(HKEY_LOCAL_MACHINE,
                "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                "ProcessorNameString", RRF_RT_REG_SZ, nullptr, cpu_name, &sz) == ERROR_SUCCESS) {
            info["cpuName"] = cpu_name;
        }
        MEMORYSTATUSEX mem{ sizeof(mem) };
        if (GlobalMemoryStatusEx(&mem)) {
            info["totalMemMB"] = mem.ullTotalPhys / 1048576.0;
        }
        IDXGIFactory1* factory = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            IDXGIAdapter1* adapter = nullptr;
            for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)); i++) {
                DXGI_ADAPTER_DESC1 d{};
                if (SUCCEEDED(adapter->GetDesc1(&d)) && d.DedicatedVideoMemory > 0) {
                    char gpu[128] = {};
                    WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, gpu, sizeof(gpu), nullptr, nullptr);
                    info["gpuName"] = gpu;
                    info["gpuVramMB"] = d.DedicatedVideoMemory / 1048576.0;
                    adapter->Release();
                    break; // first real GPU wins
                }
                adapter->Release();
            }
            factory->Release();
        }
#endif
        return info;
    });

    // sysmon_stream — cancellable telemetry stream: PDH CPU counters (total +
    // per-core), RAM, battery, uptime — emitted as `sysmon_tick` events until
    // the JS side aborts.
    app.handle_async_cancellable("sysmon_stream",
        [&app](const quantra::json& args, auto resolve, auto /*reject*/, std::stop_token st) {
            int interval = std::clamp(args.value("intervalMs", 500), 100, 5000);
#if defined(_WIN32)
            PDH_HQUERY query = nullptr;
            PDH_HCOUNTER cpu_total = nullptr;
            std::vector<PDH_HCOUNTER> cores;
            int ncores = static_cast<int>(std::thread::hardware_concurrency());
            if (PdhOpenQueryW(nullptr, 0, &query) == ERROR_SUCCESS) {
                PdhAddEnglishCounterW(query, L"\\Processor(_Total)\\% Processor Time", 0, &cpu_total);
                for (int i = 0; i < ncores; i++) {
                    PDH_HCOUNTER c = nullptr;
                    std::wstring path = L"\\Processor(" + std::to_wstring(i) + L")\\% Processor Time";
                    if (PdhAddEnglishCounterW(query, path.c_str(), 0, &c) == ERROR_SUCCESS) {
                        cores.push_back(c);
                    }
                }
                PdhCollectQueryData(query); // prime — rate counters need two samples
            }

            while (!st.stop_requested()) {
                quantra::json tick;
                if (query) {
                    PdhCollectQueryData(query);
                    PDH_FMT_COUNTERVALUE v{};
                    if (cpu_total &&
                        PdhGetFormattedCounterValue(cpu_total, PDH_FMT_DOUBLE, nullptr, &v) == ERROR_SUCCESS) {
                        tick["cpu"] = v.doubleValue;
                    }
                    quantra::json arr = quantra::json::array();
                    for (auto c : cores) {
                        PDH_FMT_COUNTERVALUE cv{};
                        arr.push_back(PdhGetFormattedCounterValue(c, PDH_FMT_DOUBLE, nullptr, &cv) == ERROR_SUCCESS
                                          ? cv.doubleValue : -1.0);
                    }
                    tick["cores"] = arr;
                }
                MEMORYSTATUSEX mem{ sizeof(mem) };
                if (GlobalMemoryStatusEx(&mem)) {
                    tick["memUsedMB"] = (mem.ullTotalPhys - mem.ullAvailPhys) / 1048576.0;
                    tick["memTotalMB"] = mem.ullTotalPhys / 1048576.0;
                }
                SYSTEM_POWER_STATUS ps{};
                if (GetSystemPowerStatus(&ps)) {
                    tick["acOnline"] = (ps.ACLineStatus == 1);
                    if (ps.BatteryLifePercent <= 100) tick["batteryPct"] = ps.BatteryLifePercent;
                }
                tick["uptimeS"] = static_cast<double>(GetTickCount64()) / 1000.0;
                app.emit("sysmon_tick", tick);
                std::this_thread::sleep_for(std::chrono::milliseconds(interval));
            }
            if (query) PdhCloseQuery(query);
#endif
            resolve({{"stopped", true}});
        });

    // GPU raymarch + NVML telemetry (D3D11 — renders Mandelbulb on the real GPU)
    register_raymarch_handlers(app);

    // Create window using config; the dev server URL (passed by `quantra dev`
    // as argv[1]) overrides dist/url so the first navigation is correct.
    std::string dev_url;
    if (argc > 1) {
        std::string arg1 = argv[1];
        if (arg1.rfind("http://", 0) == 0 || arg1.rfind("https://", 0) == 0) {
            dev_url = arg1;
        }
    }
    auto window = app.create_window_from_config("quantra.config.json", dev_url);

    std::cout << "[Quantra] Application running.\n";
    return app.run();
}
