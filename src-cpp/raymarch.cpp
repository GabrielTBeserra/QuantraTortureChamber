// GPU Raymarch — renders a Mandelbulb fractal on the real GPU (D3D11 pixel
// shader), reads frames back, base64-BMP encodes them and streams them over
// IPC as `raymarch_frame` events. While rendering, NVML (nvidia-ml, loaded
// dynamically from the driver) reports temperature/power/clocks/utilization.
//
// This is deliberately heavy: ~0.5-1.6 MB per frame pushed through the
// marshal queue is a real stress test of the whole IPC path.

#include <quantra/app.hpp>
#include <quantra/logger.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wincodec.h>
#include <propvarutil.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace {

// ---------------- NVML (nvidia-ml API — dynamic load, no SDK needed) ----------

struct Nvml {
    HMODULE lib = nullptr;
    void* dev = nullptr;

    using InitFn = int(__stdcall*)();
    using ShutdownFn = int(__stdcall*)();
    using HandleFn = int(__stdcall*)(unsigned int, void**);
    using TempFn = int(__stdcall*)(void*, int, unsigned int*);
    using UtilFn = int(__stdcall*)(void*, void*);
    using PowerFn = int(__stdcall*)(void*, unsigned int*);
    using ClockFn = int(__stdcall*)(void*, int, unsigned int*);
    using MemFn = int(__stdcall*)(void*, void*);

    InitFn init = nullptr;
    ShutdownFn shutdown = nullptr;
    TempFn getTemp = nullptr;
    UtilFn getUtil = nullptr;
    PowerFn getPower = nullptr;
    ClockFn getClock = nullptr;
    MemFn getMem = nullptr;

    struct Util { unsigned int gpu, memory; };
    struct Mem { unsigned long long total, free, used; };

    bool load() {
        lib = LoadLibraryW(L"nvml.dll");
        if (!lib) return false;
        init = (InitFn)GetProcAddress(lib, "nvmlInit_v2");
        shutdown = (ShutdownFn)GetProcAddress(lib, "nvmlShutdown");
        auto getHandle = (HandleFn)GetProcAddress(lib, "nvmlDeviceGetHandleByIndex_v2");
        getTemp = (TempFn)GetProcAddress(lib, "nvmlDeviceGetTemperature");
        getUtil = (UtilFn)GetProcAddress(lib, "nvmlDeviceGetUtilizationRates");
        getPower = (PowerFn)GetProcAddress(lib, "nvmlDeviceGetPowerUsage");
        getClock = (ClockFn)GetProcAddress(lib, "nvmlDeviceGetClockInfo");
        getMem = (MemFn)GetProcAddress(lib, "nvmlDeviceGetMemoryInfo");
        if (!init || !getHandle || init() != 0 || getHandle(0, &dev) != 0) {
            FreeLibrary(lib); lib = nullptr; dev = nullptr;
            return false;
        }
        return true;
    }
    ~Nvml() {
        if (lib) { if (shutdown) shutdown(); FreeLibrary(lib); }
    }

    quantra::json stats() const {
        quantra::json j;
        if (!dev) return j;
        unsigned int u = 0;
        if (getTemp && getTemp(dev, 0 /*NVML_TEMPERATURE_GPU*/, &u) == 0) j["gpuTempC"] = u;
        if (getUtil) {
            Util ut{};
            if (getUtil(dev, &ut) == 0) { j["gpuUtil"] = ut.gpu; j["vramUtil"] = ut.memory; }
        }
        if (getPower && getPower(dev, &u) == 0) j["gpuPowerW"] = u / 1000.0;
        if (getClock && getClock(dev, 1 /*NVML_CLOCK_GRAPHICS*/, &u) == 0) j["gpuClockMHz"] = u;
        if (getClock && getClock(dev, 3 /*NVML_CLOCK_MEM*/, &u) == 0) j["memClockMHz"] = u;
        if (getMem) {
            Mem m{};
            if (getMem(dev, &m) == 0) j["vramUsedMB"] = m.used / 1048576.0;
        }
        return j;
    }
};

// ---------------- base64 (no deps) ----------------

std::string base64_encode(const uint8_t* data, size_t len) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = data[i] << 16;
        if (i + 1 < len) v |= data[i + 1] << 8;
        if (i + 2 < len) v |= data[i + 2];
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += (i + 1 < len) ? tbl[(v >> 6) & 63] : '=';
        out += (i + 2 < len) ? tbl[v & 63] : '=';
    }
    return out;
}

// ---------------- JPEG encode via WIC (Windows Imaging Component) ----------
// Real JPEG compression (~10-40x smaller than raw BMP) makes 1080p/4K frame
// streaming over IPC actually viable.

class JpegEncoder {
    IWICImagingFactory* factory_ = nullptr;
    bool com_init_ = false;
public:
    bool init() {
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) com_init_ = true;
        return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory_)));
    }
    ~JpegEncoder() {
        if (factory_) factory_->Release();
        if (com_init_) CoUninitialize();
    }
    bool ok() const { return factory_ != nullptr; }

    // Encodes BGRA pixels to JPEG bytes. Returns {} on failure.
    std::vector<uint8_t> encode(const uint8_t* bgra, int w, int h, float quality) {
        std::vector<uint8_t> out;
        IWICStream* stream = nullptr;
        if (FAILED(factory_->CreateStream(&stream))) return out;
        // Worst-case JPEG << w*h*4; cap buffer generously.
        std::vector<uint8_t> cap((size_t)w * h + (64 * 1024));
        if (FAILED(stream->InitializeFromMemory(cap.data(), (DWORD)cap.size()))) { stream->Release(); return out; }

        IWICBitmapEncoder* enc = nullptr;
        if (FAILED(factory_->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc))) { stream->Release(); return out; }
        if (FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache))) { enc->Release(); stream->Release(); return out; }

        IWICBitmapFrameEncode* frame = nullptr;
        IPropertyBag2* bag = nullptr;
        if (FAILED(enc->CreateNewFrame(&frame, &bag))) { enc->Release(); stream->Release(); return out; }
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPWSTR>(L"ImageQuality");
        VARIANT v; VariantInit(&v);
        v.vt = VT_R4; v.fltVal = quality;
        bag->Write(1, &opt, &v);
        VariantClear(&v);
        if (FAILED(frame->Initialize(bag))) goto done;
        if (FAILED(frame->SetSize((UINT)w, (UINT)h))) goto done;
        {
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            if (FAILED(frame->SetPixelFormat(&pf))) goto done;
            if (!IsEqualGUID(pf, GUID_WICPixelFormat32bppBGRA)) goto done;
            if (FAILED(frame->WritePixels((UINT)h, (UINT)(w * 4), (UINT)((size_t)w * h * 4), const_cast<BYTE*>(bgra)))) goto done;
            if (FAILED(frame->Commit())) goto done;
            if (FAILED(enc->Commit())) goto done;
        }
        {
            ULARGE_INTEGER pos{};
            LARGE_INTEGER zero{};
            if (SUCCEEDED(stream->Seek(zero, STREAM_SEEK_CUR, &pos))) {
                out.assign(cap.begin(), cap.begin() + pos.QuadPart);
            }
        }
    done:
        bag->Release(); frame->Release(); enc->Release(); stream->Release();
        return out;
    }
};

// ---------------- BMP encode (BGRA bytes → .bmp buffer) ----------------

std::vector<uint8_t> bmp_encode(const uint8_t* bgra, int w, int h) {
    const uint32_t imgSize = (uint32_t)(w * h * 4);
    const uint32_t fileSize = 54 + imgSize;
    std::vector<uint8_t> buf(fileSize);
    uint8_t* p = buf.data();
    // BITMAPFILEHEADER
    p[0] = 'B'; p[1] = 'M';
    std::memcpy(p + 2, &fileSize, 4);
    uint32_t off = 54;
    std::memcpy(p + 10, &off, 4);
    // BITMAPINFOHEADER (negative height = top-down rows)
    uint32_t hdrSize = 40;
    int32_t iw = w, ih = -h;
    uint16_t planes = 1, bpp = 32;
    uint32_t comp = 0, xppm = 2835, yppm = 2835, clrUsed = 0, clrImp = 0;
    std::memcpy(p + 14, &hdrSize, 4);
    std::memcpy(p + 18, &iw, 4);
    std::memcpy(p + 22, &ih, 4);
    std::memcpy(p + 26, &planes, 2);
    std::memcpy(p + 28, &bpp, 2);
    std::memcpy(p + 30, &comp, 4);
    std::memcpy(p + 34, &imgSize, 4);
    std::memcpy(p + 38, &xppm, 4);
    std::memcpy(p + 42, &yppm, 4);
    std::memcpy(p + 46, &clrUsed, 4);
    std::memcpy(p + 50, &clrImp, 4);
    std::memcpy(p + 54, bgra, imgSize);
    return buf;
}

// ---------------- shaders ----------------

const char* VS_SRC = R"(
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv.x * 2.0 - 1.0, 1.0 - o.uv.y * 2.0, 0.0, 1.0);
    return o;
}
)";

const char* PS_SRC = R"(
cbuffer Params : register(b0) {
    float iTime; float aspect; float power; float maxSteps;
    float deIters; float eps; float fly; float pad0;
    float3 camPos; float pad1;
    float camYaw; float camPitch; float2 pad2;
};

float DE(float3 pos) {
    float3 z = pos;
    float dr = 1.0;
    float r = 0.0;
    for (int i = 0; i < (int)deIters; i++) {
        r = length(z);
        if (r > 2.0) break;
        float theta = acos(clamp(z.z / r, -1.0, 1.0)) * power;
        float phi = atan2(z.y, z.x) * power;
        dr = pow(r, power - 1.0) * power * dr + 1.0;
        float zr = pow(r, power);
        z = zr * float3(sin(theta) * cos(phi), sin(phi) * sin(theta), cos(theta)) + pos;
    }
    return 0.5 * log(max(r, 1e-6)) * r / dr;
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 p = (uv * 2.0 - 1.0) * float2(aspect, 1.0);

    float3 ro, fw;
    if (fly > 0.5) {
        ro = camPos;
        fw = float3(cos(camPitch) * sin(camYaw), sin(camPitch), cos(camPitch) * cos(camYaw));
    } else {
        float a = iTime * 0.35;
        ro = float3(1.6 * sin(a), 0.7 * sin(iTime * 0.23), 1.6 * cos(a));
        fw = normalize(-ro);
    }
    float3 rt = normalize(cross(fw, float3(0.0, 1.0, 0.0)));
    float3 up = cross(rt, fw);
    float3 rd = normalize(fw * 1.3 + p.x * rt + p.y * up);

    float t = 0.0;
    float3 col = float3(0.015, 0.02, 0.05);
    int steps = (int)maxSteps;
    for (int i = 0; i < steps; i++) {
        float d = DE(ro + rd * t);
        if (d < eps) {
            float g = 1.0 - (float)i / (float)steps;
            col = float3(0.15, 0.55, 0.95) * g * g
                + float3(0.85, 0.35, 0.95) * g * (1.0 - g)
                + 0.15 * exp(-t * 1.4);
            break;
        }
        t += d * 0.85;
        if (t > 4.5) break;
        col += 0.00035 * float3(0.25, 0.45, 0.85);
    }
    // vignette + gamma
    col *= 1.0 - 0.35 * dot(p * 0.55, p * 0.55);
    return float4(pow(max(col, 0.0), 1.0 / 2.2), 1.0);
}
)";

struct Gpu {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11Texture2D* rt = nullptr;
    ID3D11Texture2D* staging = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    int w = 0, h = 0;
    bool ok = false;

    bool init(int width, int height) {
        w = width; h = height;
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_0 };
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   fls, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
            quantra::log().warn("D3D11 hardware device failed — trying WARP");
            if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                                       fls, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
                return false;
        }
        ID3DBlob* blob = nullptr; ID3DBlob* err = nullptr;
        if (FAILED(D3DCompile(VS_SRC, strlen(VS_SRC), "vs", nullptr, nullptr,
                              "main", "vs_5_0", 0, 0, &blob, &err))) {
            if (err) { quantra::log().warn((char*)err->GetBufferPointer()); err->Release(); }
            return false;
        }
        if (FAILED(dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &vs))) return false;
        blob->Release();
        if (FAILED(D3DCompile(PS_SRC, strlen(PS_SRC), "ps", nullptr, nullptr,
                              "main", "ps_5_0", 0, 0, &blob, &err))) {
            if (err) { quantra::log().warn((char*)err->GetBufferPointer()); err->Release(); }
            return false;
        }
        if (FAILED(dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &ps))) return false;
        blob->Release();

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = 64; cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateBuffer(&cbd, nullptr, &cb))) return false;

        D3D11_TEXTURE2D_DESC td{};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; // BMP-native byte order
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &rt))) return false;
        if (FAILED(dev->CreateRenderTargetView(rt, nullptr, &rtv))) return false;

        td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return false;
        ok = true;
        return true;
    }

    // Renders one frame; fills `pixels` (BGRA). `cam` = {x,y,z,yaw,pitch,fly}.
    void render(float time, float power, float maxSteps, float deIters, float eps,
                const float cam[6], std::vector<uint8_t>& pixels) {
        float params[16] = { time, (float)w / (float)h, power, maxSteps,
                             deIters, eps, cam[5], 0.0f,
                             cam[0], cam[1], cam[2], 0.0f,
                             cam[3], cam[4], 0.0f, 0.0f };
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        std::memcpy(m.pData, params, sizeof(params));
        ctx->Unmap(cb, 0);

        D3D11_VIEWPORT vp{ 0, 0, (float)w, (float)h, 0, 1 };
        ctx->RSSetViewports(1, &vp);
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &cb);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->Draw(3, 0);
        ctx->CopyResource(staging, rt);

        if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return;
        pixels.resize((size_t)w * h * 4);
        const uint8_t* src = (const uint8_t*)m.pData;
        for (int y = 0; y < h; y++) {
            std::memcpy(pixels.data() + (size_t)y * w * 4, src + (size_t)y * m.RowPitch, (size_t)w * 4);
        }
        ctx->Unmap(staging, 0);
    }

    ~Gpu() {
        for (auto* p : { (IUnknown*)rtv, (IUnknown*)staging, (IUnknown*)rt, (IUnknown*)cb,
                         (IUnknown*)ps, (IUnknown*)vs, (IUnknown*)ctx, (IUnknown*)dev }) {
            if (p) p->Release();
        }
    }
};

// Fly-camera state shared between the `gpu_cam` command (UI thread) and the
// render loop (pool worker). JS sends absolute pos/orientation ~30x/sec.
struct CamState { float x = 0, y = 0.4f, z = 2.4f, yaw = 3.14159f, pitch = 0; int fly = 0; };
CamState g_cam;
std::mutex g_camMu;

} // namespace
#endif // _WIN32

void register_raymarch_handlers(quantra::App& app) {
#if defined(_WIN32)

    // gpu_cam {x,y,z,yaw,pitch,fly} — updates the fly camera consumed by the
    // gpu_raymarch render loop each frame. Also returns current state.
    app.handle("gpu_cam", [](const quantra::json& a) -> quantra::json {
        std::lock_guard<std::mutex> lk(g_camMu);
        if (a.contains("x"))     g_cam.x     = a["x"].get<float>();
        if (a.contains("y"))     g_cam.y     = a["y"].get<float>();
        if (a.contains("z"))     g_cam.z     = a["z"].get<float>();
        if (a.contains("yaw"))   g_cam.yaw   = a["yaw"].get<float>();
        if (a.contains("pitch")) g_cam.pitch = a["pitch"].get<float>();
        if (a.contains("fly"))   g_cam.fly   = a["fly"].get<int>();
        return {{"x", g_cam.x}, {"y", g_cam.y}, {"z", g_cam.z},
                {"yaw", g_cam.yaw}, {"pitch", g_cam.pitch}, {"fly", g_cam.fly}};
    });

    // Snapshot of NVIDIA driver telemetry (NVML — loaded from nvml.dll).
    app.handle("nvml_info", [](const quantra::json&) -> quantra::json {
        Nvml n;
        if (!n.load()) return {{"error", "nvml.dll not available"}};
        return n.stats();
    });

    // gpu_raymarch — cancellable: streams rendered frames as `raymarch_frame`
    // events {seq, b64, w, h, renderMs, encodeMs, mime, ...nvml}. Args:
    //   {width, height, frames (0=infinite), intervalMs, power,
    //    deIters, maxSteps, eps, quality}
    app.handle_async_cancellable("gpu_raymarch",
        [&app](const quantra::json& args, auto resolve, auto /*reject*/, std::stop_token st) {
            int w = std::clamp(args.value("width", 640), 64, 3840);
            int h = std::clamp(args.value("height", 360), 64, 2160);
            int frames = args.value("frames", 0);          // 0 = until aborted
            int interval = std::clamp(args.value("intervalMs", 33), 0, 2000);
            float power = (float)std::clamp(args.value("power", 8.0), 1.0, 16.0);
            float deIters = (float)std::clamp(args.value("deIters", 14.0), 2.0, 32.0);
            float maxSteps = (float)std::clamp(args.value("maxSteps", 100.0), 20.0, 400.0);
            float eps = (float)std::clamp(args.value("eps", 0.0006), 0.00001, 0.01);
            float quality = (float)std::clamp(args.value("quality", 85.0), 10.0, 100.0);

            Gpu gpu;
            if (!gpu.init(w, h)) {
                resolve({{"error", "D3D11 device/shader init failed"}});
                return;
            }
            Nvml nvml;
            bool hasNvml = nvml.load();
            JpegEncoder jpeg;
            bool hasJpeg = jpeg.init() && jpeg.ok();

            auto t0 = std::chrono::steady_clock::now();
            std::vector<uint8_t> pixels;
            int seq = 0;
            double sumRender = 0.0, sumEncode = 0.0;
            while (!st.stop_requested() && (frames == 0 || seq < frames)) {
                auto ft = std::chrono::steady_clock::now();
                float time = std::chrono::duration<float>(ft - t0).count();

                float cam[6];
                { std::lock_guard<std::mutex> lk(g_camMu);
                  cam[0] = g_cam.x; cam[1] = g_cam.y; cam[2] = g_cam.z;
                  cam[3] = g_cam.yaw; cam[4] = g_cam.pitch; cam[5] = (float)g_cam.fly; }
                gpu.render(time, power, maxSteps, deIters, eps, cam, pixels);
                double renderMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - ft).count();
                sumRender += renderMs;

                auto et = std::chrono::steady_clock::now();
                std::vector<uint8_t> img;
                std::string mime;
                if (hasJpeg) {
                    img = jpeg.encode(pixels.data(), w, h, quality);
                    mime = "image/jpeg";
                }
                if (img.empty()) {
                    img = bmp_encode(pixels.data(), w, h);
                    mime = "image/bmp";
                }
                double encodeMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - et).count();
                sumEncode += encodeMs;
                auto b64 = base64_encode(img.data(), img.size());

                quantra::json ev = {
                    {"seq", seq}, {"w", w}, {"h", h}, {"mime", mime},
                    {"renderMs", renderMs}, {"encodeMs", encodeMs},
                    {"imgBytes", img.size()}, {"b64", std::move(b64)},
                };
                if (hasNvml) ev.update(nvml.stats());
                app.emit("raymarch_frame", ev);
                ++seq;

                if (interval > 0) {
                    std::this_thread::sleep_until(
                        ft + std::chrono::milliseconds(interval));
                }
            }
            double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            resolve({{"frames", seq}, {"secs", secs}, {"codec", hasJpeg ? "jpeg" : "bmp"},
                     {"fpsNative", secs > 0 ? seq / secs : 0.0},
                     {"avgRenderMs", seq ? sumRender / seq : 0.0},
                     {"avgEncodeMs", seq ? sumEncode / seq : 0.0},
                     {"cancelled", st.stop_requested()}});
        });

#else
    (void)app;
#endif
}
