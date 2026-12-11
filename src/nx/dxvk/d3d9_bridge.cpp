#include <switch.h>
#include <d3d9.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <new>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include "nx_renderer_build.h"
#include "../nx_install.h"
#include "horizon_threads.h"
#include "../nx_d3d9_shader.h"
char *NX_TranslateD3D9ShaderVk(const DWORD *tokens, NxShaderInfo *info) __attribute__((weak));
#include "d3d9_macro_capture.inc"

// Preserve the engine's Win32 tag names for C++ linkage.
struct HWND__;
struct HMONITOR__;
struct tagRECT { LONG left, top, right, bottom; };
struct tagPOINT { LONG x, y; };
namespace kisak_d3d9 {
using HWND = ::HWND__*;
using HMONITOR = ::HMONITOR__*;
using RECT = ::tagRECT;
using POINT = ::tagPOINT;
}
#define NX_DXVK_BRIDGE
#include "../compat/d3d9.h"

volatile bool g_nxLoadingHint = false;
// T5Jool: the OpenGL ES renderer's entry points (nx_d3d9_null.cpp), absent from builds without it
extern "C" __attribute__((weak)) void *T5GL_Direct3DCreate9(unsigned sdkVersion);
extern "C" __attribute__((weak)) unsigned int t5gl_AddRef(void *self);
extern "C" __attribute__((weak)) unsigned int t5gl_Release(void *self);
extern "C" __attribute__((weak)) void t5gl_HoldDeviceLock(bool hold);
extern "C" __attribute__((weak)) bool t5gl_IsTexture(const void *pointer);
// T5Jool: the native Vulkan renderer's entry points (nx_d3d9_vk.cpp, T5_RENDERER=vk)
extern "C" __attribute__((weak)) void *T5VK_Direct3DCreate9(unsigned sdkVersion);
extern "C" __attribute__((weak)) unsigned int t5vk_AddRef(void *self);
extern "C" __attribute__((weak)) unsigned int t5vk_Release(void *self);
extern "C" __attribute__((weak)) void t5vk_HoldDeviceLock(bool hold);
extern "C" __attribute__((weak)) bool t5vk_IsTexture(const void *pointer);
bool NxProf_Enabled();
int NxProf_GpuScopeCount();
const char* NxProf_GpuScopeName(int scope);
extern "C" void NX_DxvkReportCounters(void* nativeDevice);

namespace kisak_d3d9 {
static_assert(sizeof(RECT)==sizeof(::RECT) && alignof(RECT)==alignof(::RECT));
static_assert(sizeof(POINT)==sizeof(::POINT) && alignof(POINT)==alignof(::POINT));
namespace {
std::mutex registryMutex;
std::unordered_map<void*, IUnknown9Like*> registry;
std::unordered_set<const void*> textures;
::IDirect3DDevice9* profileDevice = nullptr; // Owns an independent native ref.
std::atomic<unsigned> errorCount {0};
std::atomic<bool> stopping {false};
thread_local bool collectDrawCalls = false;
thread_local uint64_t drawCalls = 0;

// T5Jool: T5_RENDERER=gl selects the OpenGL ES renderer (nx_d3d9_null.cpp), when the build has it: every
// facade call then goes to its thunks instead of DXVK.
inline bool t5glActive() {
    static const bool active = [] {
        const char *renderer = std::getenv("T5_RENDERER");
        return renderer && !std::strcmp(renderer, "gl") && T5GL_Direct3DCreate9 != nullptr;
    }();
    return active;
}
// T5_RENDERER=vk: the native Vulkan renderer (nx_d3d9_vk.cpp), when the build has it.
inline bool t5vkActive() {
    static const bool active = [] {
        const char *renderer = std::getenv("T5_RENDERER");
        return renderer && !std::strcmp(renderer, "vk") && T5VK_Direct3DCreate9 != nullptr;
    }();
    return active;
}
// Either of this port's own renderers: no DXVK behind the facade.
inline bool t5ownActive() { return t5vkActive() || t5glActive(); }
template<typename T> T* unwrap(const IUnknown9Like* handle) {
    return handle ? static_cast<T*>(handle->nxNative) : nullptr;
}

void reportFailure(const char* operation, HRESULT result) {
    if (FAILED(result) && errorCount.fetch_add(1, std::memory_order_relaxed) < 128)
        std::fprintf(stderr, "[nx-dxvk] %s failed: 0x%08x\n", operation, unsigned(result));
}

template<typename Native, typename Handle>
HRESULT wrap(Native* native, Handle** output) {
    // Adopt the reference returned by the native call.
    std::lock_guard<std::mutex> lock(registryMutex);
    auto found = registry.find(native);
    if (found != registry.end()) {
        ++found->second->nxReferences;
        *output = static_cast<Handle*>(found->second);
        return S_OK;
    }
    Handle* handle = new(std::nothrow) Handle;
    if (!handle) { native->Release(); return E_OUTOFMEMORY; }
    handle->nxNative = native;
    handle->nxDestroy = [](IUnknown9Like* p) { delete static_cast<Handle*>(p); };
    if constexpr (std::is_same_v<Handle, IDirect3D9>) handle->nxKind = 2;
    else if constexpr (std::is_same_v<Handle, IDirect3DDevice9>) handle->nxKind = 1;
    try {
        registry.emplace(native, handle);
        if constexpr (std::is_base_of_v<IDirect3DBaseTexture9, Handle>) textures.emplace(handle);
    } catch (const std::bad_alloc&) {
        registry.erase(native); delete handle; native->Release(); return E_OUTOFMEMORY;
    }
    *output = handle;
    return S_OK;
}

// Keep pending queries until their results are available.
constexpr unsigned ProfileFrames = 4, ProfilePairs = 48, ProfileScopes = 16;
struct GpuPair { ::IDirect3DQuery9 *begin=nullptr, *end=nullptr; int scope=-1; bool ended=false; };
struct GpuFrame {
    GpuPair pairs[ProfilePairs];
    ::IDirect3DQuery9 *frequency=nullptr;
    unsigned count=0;
    bool pending=false;
};
GpuFrame gpuFrames[ProfileFrames];
int gpuCurrent=0;
bool gpuUnsupported=false;
double gpuMs[ProfileScopes] {};
unsigned gpuFramesRead=0, gpuFramesSkipped=0;

void releaseGpuQueries() {
    for (auto& frame : gpuFrames) {
        for (auto& pair : frame.pairs) {
            if (pair.begin) pair.begin->Release();
            if (pair.end) pair.end->Release();
            pair = {};
        }
        if (frame.frequency) frame.frequency->Release();
        frame = {};
    }
    gpuCurrent = 0;
}

void endGpuFrame() {
    if (!profileDevice || gpuUnsupported) return;
    if (gpuCurrent >= 0) {
        auto& frame = gpuFrames[gpuCurrent];
        if (frame.count) {
            if (!frame.frequency)
                profileDevice->CreateQuery(::D3DQUERYTYPE_TIMESTAMPFREQ, &frame.frequency);
            if (frame.frequency && SUCCEEDED(frame.frequency->Issue(D3DISSUE_END))) frame.pending = true;
            else { gpuUnsupported = true; return; }
        }
    }
    gpuCurrent = -1;
    for (unsigned i=0; i<ProfileFrames; ++i) {
        auto& frame = gpuFrames[i];
        if (frame.pending) {
            UINT64 frequency=0;
            bool ready = frame.frequency->GetData(&frequency, sizeof(frequency), 0) == S_OK && frequency;
            UINT64 starts[ProfilePairs] {}, ends[ProfilePairs] {};
            for (unsigned j=0; ready && j<frame.count; ++j) {
                auto& pair = frame.pairs[j];
                if (!pair.ended) continue;
                ready = pair.begin->GetData(&starts[j], sizeof(UINT64), 0) == S_OK
                     && pair.end->GetData(&ends[j], sizeof(UINT64), 0) == S_OK;
            }
            if (ready) {
                for (unsigned j=0; j<frame.count; ++j)
                    if (frame.pairs[j].ended && ends[j] >= starts[j])
                        gpuMs[frame.pairs[j].scope] += double(ends[j]-starts[j]) * 1000.0 / frequency;
                ++gpuFramesRead;
                frame.pending=false;
                frame.count=0;
            }
        }
        if (!frame.pending && gpuCurrent < 0) gpuCurrent=int(i);
    }
    if (gpuCurrent < 0) ++gpuFramesSkipped;
}

void onPresent(HRESULT result, uint64_t start) {
    collectDrawCalls = start != 0;
    if (!collectDrawCalls) {
        drawCalls=0;
        return;
    }
    endGpuFrame();
    static uint64_t frames=0, last=0, presentTicks=0, totalDraws=0, windowFrames=0;
    static unsigned failedReports=0;
    const uint64_t now=armGetSystemTick();
    if (!last) last=start;
    presentTicks += now-start;
    totalDraws += drawCalls; drawCalls=0;
    ++windowFrames;
    if (++frames % 600 == 0 || (FAILED(result) && failedReports++ < 8)) {
        const double tickMs=1000.0/armGetSystemTickFreq();
        std::printf("[nx-dxvk] present %llu: interval %.2f ms, present CPU %.2f ms, draws %.1f, hr=%08x, loading=%d\n",
            (unsigned long long)frames, (now-last)*tickMs/windowFrames, presentTicks*tickMs/windowFrames,
            double(totalDraws)/windowFrames, unsigned(result), int(g_nxLoadingHint));
        if (gpuFramesRead) {
            std::printf("[nx-dxvk] GPU ms (%u completed frames, %u skipped):", gpuFramesRead, gpuFramesSkipped);
            for (int scope=0; scope<NxProf_GpuScopeCount() && scope<int(ProfileScopes); ++scope)
                if (gpuMs[scope]) std::printf(" | %s %.2f", NxProf_GpuScopeName(scope), gpuMs[scope]/gpuFramesRead);
            std::printf("\n");
        }
        std::memset(gpuMs, 0, sizeof(gpuMs)); gpuFramesRead=gpuFramesSkipped=0;
        if (profileDevice) NX_DxvkReportCounters(profileDevice);
        last=now; presentTicks=totalDraws=windowFrames=0;
    }
}

void onDeviceCreated(::IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* pp) {
    releaseGpuQueries();
    if (profileDevice) profileDevice->Release();
    profileDevice=device; profileDevice->AddRef();
    std::printf("[nx-dxvk] native D3D9 device ready: %ux%u, format %u, interval %08x\n",
        pp->BackBufferWidth, pp->BackBufferHeight, unsigned(pp->BackBufferFormat), pp->PresentationInterval);
}
} // namespace

ULONG IUnknown9Like::AddRef() {
    if (t5vkActive()) return (ULONG)t5vk_AddRef(this);
    if (t5glActive()) return (ULONG)t5gl_AddRef(this);
    std::lock_guard<std::mutex> lock(registryMutex);
    unwrap<::IUnknown>(this)->AddRef();
    return ++nxReferences;
}
ULONG IUnknown9Like::Release() {
    if (t5vkActive()) return (ULONG)t5vk_Release(this);
    if (t5glActive()) return (ULONG)t5gl_Release(this);
    std::lock_guard<std::mutex> lock(registryMutex);
    auto* native=unwrap<::IUnknown>(this);
    const unsigned refs=--nxReferences;
    if (!refs) { registry.erase(nxNative); textures.erase(this); nxDestroy(this); }
    native->Release();
    return refs;
}

IDirect3D9* Direct3DCreate9(UINT sdkVersion) {
    if (t5vkActive()) {
        std::printf("[t5-vk] renderer: native Vulkan (T5_RENDERER=vk)\n");
        return static_cast<IDirect3D9*>(T5VK_Direct3DCreate9(sdkVersion));
    }
    if (t5glActive()) {
        std::printf("[t5-gl] renderer: OpenGL ES (T5_RENDERER=gl)\n");
        return static_cast<IDirect3D9*>(T5GL_Direct3DCreate9(sdkVersion));
    }
    std::printf("[nx-dxvk] %s, native ARM64, NVK " NX_MESA_VERSION ", VK_NN_vi_surface\n", NX_RENDERER_LABEL);
    ::IDirect3D9* native=nullptr;
    try { native=::Direct3DCreate9(sdkVersion); }
    catch (const std::exception& error) {
        std::fprintf(stderr, "[nx-dxvk] initialization exception: %s\n", error.what());
        return nullptr;
    }
    IDirect3D9* handle=nullptr;
    if (!native) { std::fprintf(stderr, "[nx-dxvk] Direct3DCreate9 failed; see Vulkan feature/initialization errors above\n"); return nullptr; }
    reportFailure("wrap Direct3D9", wrap(native, &handle));
    return handle;
}
int D3DPERF_BeginEvent(D3DCOLOR color, const wchar_t* name) { return t5ownActive() ? 0 : ::D3DPERF_BeginEvent(color,name); }
int D3DPERF_EndEvent() { return t5ownActive() ? 0 : ::D3DPERF_EndEvent(); }
void D3DPERF_SetMarker(D3DCOLOR color, const wchar_t* name) { if (!t5ownActive()) ::D3DPERF_SetMarker(color,name); }


// T5Jool: the DXVK draw list. With T5_VK_CAPTURE=<seconds> the native Vulkan renderer writes cap-draws.txt, one
// line per draw of a frame; under DXVK the same variable writes cap-draws-dxvk.txt from here, for the frame that
// many seconds after the first present, in the same terms: every shader named by the hash of its native-Vulkan
// translation (so the two lists match line for line where the game drew the same thing), the texture in each
// sampler, the vertex declaration. Off (one check of a bool) without the variable.
extern "C" const char *T5_LogsDir(void) __attribute__((weak));

struct DxCap {
    bool armed = false;
    int state = 0;                  // 0 waiting, 1 recording this frame, 2 done
    uint64_t startTick = 0, waitTicks = 0;
    std::mutex lock;
    std::unordered_map<const void *, std::vector<DWORD>> code;   // facade shader -> its tokens
    std::unordered_map<const void *, uint64_t> hash;             // facade shader -> translation hash
    std::unordered_map<const void *, NxShaderInfo> info;         // facade shader -> what it reads
    float vsc[256][4] = {}, psc[256][4] = {};
    const void *shader[2] = { nullptr, nullptr };
    ::IDirect3DBaseTexture9 *tex[20] = {};
    ::IDirect3DVertexDeclaration9 *decl = nullptr;
    ::IDirect3DSurface9 *target = nullptr;
    unsigned pass = 0, draw = 0;
    std::string out;
};
DxCap &dxcap() { static DxCap *c = new DxCap; return *c; }

bool dxcapArmed() {
    static const int armed = [] {
        const char *e = std::getenv("T5_VK_CAPTURE");
        if (!e || t5ownActive()) return 0;
        DxCap &c = dxcap();
        c.armed = true;
        c.waitTicks = (uint64_t)(atof(e) * (double)armGetSystemTickFreq());
        return 1;
    }();
    return armed != 0;
}
inline bool dxcapOn() { return dxcapArmed() && dxcap().state == 1; }

uint64_t dxcapFnv(const char *p) {
    uint64_t h = 1469598103934665603ull;
    for (; *p; ++p) h = (h ^ (unsigned char)*p) * 1099511628211ull;
    return h;
}

void dxcapShaderCreated(const void *shader, const DWORD *tokens) {
    if (!dxcapArmed() || !tokens) return;
    size_t n = 1;
    while (n < 65536 && tokens[n] != 0x0000FFFFu) {
        const DWORD t = tokens[n];
        if ((t & 0xFFFF) == 0xFFFE) n += 1 + ((t >> 16) & 0x7FFF);   // comment block
        else ++n;
    }
    std::lock_guard<std::mutex> g(dxcap().lock);
    dxcap().code[shader].assign(tokens, tokens + n + 1);
}

uint64_t dxcapHash(const void *shader) {
    DxCap &c = dxcap();
    if (!shader) return 0;
    auto h = c.hash.find(shader);
    if (h != c.hash.end()) return h->second;
    uint64_t v = 0;
    auto it = c.code.find(shader);
    if (it != c.code.end() && NX_TranslateD3D9ShaderVk) {
        NxShaderInfo info;
        if (char *glsl = NX_TranslateD3D9ShaderVk(it->second.data(), &info)) {
            v = dxcapFnv(glsl);
            free(glsl);
            c.info[shader] = info;
        }
    }
    c.hash[shader] = v;
    return v;
}

void dxcapSetShader(int stage, const void *shader) { dxcap().shader[stage] = shader; }
void dxcapSetTexture(DWORD stage, ::IDirect3DBaseTexture9 *t) {
    unsigned slot = stage < 16 ? stage : stage >= 257 && stage < 261
                  ? 16 + (stage - 257) : 99;   // D3DVERTEXTEXTURESAMPLER0 = 257
    if (slot < 20) dxcap().tex[slot] = t;
}
void dxcapSetDecl(::IDirect3DVertexDeclaration9 *d) { dxcap().decl = d; }
void dxcapSetTarget(::IDirect3DSurface9 *s) {
    DxCap &c = dxcap();
    if (s != c.target) {
        c.target = s;
        ++c.pass;
        c.draw = 0;
        if (s) {
            ::D3DSURFACE_DESC d;
            if (SUCCEEDED(s->GetDesc(&d))) {
                char b[96];
                std::snprintf(b, sizeof(b), "-- target %ux%u format %u\n", d.Width, d.Height, (unsigned)d.Format);
                c.out += b;
            }
        }
    }
}

void dxcapDraw() {
    DxCap &c = dxcap();
    if (c.out.size() > (4u << 20)) return;
    std::lock_guard<std::mutex> g(c.lock);
    char b[256];
    std::snprintf(b, sizeof(b), "pass %u draw %u: %016llx/%016llx", c.pass, ++c.draw,
                  (unsigned long long)dxcapHash(c.shader[0]), (unsigned long long)dxcapHash(c.shader[1]));
    std::string o = b;
    for (unsigned slot = 0; slot < 20; ++slot) {
        ::IDirect3DBaseTexture9 *t = c.tex[slot];
        if (!t) continue;
        const ::D3DRESOURCETYPE type = t->GetType();
        unsigned w = 0, h = 0, d = 1, fmt = 0;
        if (type == ::D3DRTYPE_TEXTURE) {
            ::D3DSURFACE_DESC s;
            if (SUCCEEDED(static_cast<::IDirect3DTexture9 *>(t)->GetLevelDesc(0, &s))) { w = s.Width; h = s.Height; fmt = s.Format; }
        } else if (type == ::D3DRTYPE_CUBETEXTURE) {
            ::D3DSURFACE_DESC s;
            if (SUCCEEDED(static_cast<::IDirect3DCubeTexture9 *>(t)->GetLevelDesc(0, &s))) { w = s.Width; h = s.Height; fmt = s.Format; }
        } else if (type == ::D3DRTYPE_VOLUMETEXTURE) {
            ::D3DVOLUME_DESC s;
            if (SUCCEEDED(static_cast<::IDirect3DVolumeTexture9 *>(t)->GetLevelDesc(0, &s))) { w = s.Width; h = s.Height; d = s.Depth; fmt = s.Format; }
        }
        std::snprintf(b, sizeof(b), " | s%u %ux%ux%u d3dfmt%u%s", slot, w, h, d, fmt,
                      type == ::D3DRTYPE_VOLUMETEXTURE ? " vol" : type == ::D3DRTYPE_CUBETEXTURE ? " cube" : "");
        o += b;
    }
    o += "\n   decl:";
    if (c.decl) {
        ::D3DVERTEXELEMENT9 el[64];
        UINT n = 64;
        if (SUCCEEDED(c.decl->GetDeclaration(el, &n)))
            for (UINT i = 0; i < n && el[i].Stream != 0xFF; ++i) {
                std::snprintf(b, sizeof(b), " [st%u+%u t%u u%u.%u]", el[i].Stream, el[i].Offset, el[i].Type,
                              el[i].Usage, el[i].UsageIndex);
                o += b;
            }
    }
    // T5_CAP_CONSTS=<hash prefixes>: the constants those pixel shaders' draws read (as the native capture).
    static const std::string want = [] { const char *e = std::getenv("T5_CAP_CONSTS"); return std::string(e ? e : ""); }();
    if (!want.empty()) {
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)dxcapHash(c.shader[1]));
        bool match = false;
        for (size_t at = 0; at < want.size() && !match;) {
            size_t end = want.find(',', at);
            if (end == std::string::npos) end = want.size();
            if (end > at && !std::strncmp(hex, want.c_str() + at, end - at)) match = true;
            at = end + 1;
        }
        for (int stage = 0; match && stage < 2; ++stage) {
            auto it = c.info.find(c.shader[stage]);
            if (it == c.info.end()) continue;
            const float (*k)[4] = stage ? c.psc : c.vsc;
            for (int r = 0; r < 256; ++r)
                if (it->second.constMask[r >> 5] & (1u << (r & 31))) {
                    std::snprintf(b, sizeof(b), "\n   %s[%d] = %g %g %g %g", stage ? "psc" : "vsc", r, k[r][0], k[r][1], k[r][2], k[r][3]);
                    o += b;
                }
        }
    }
    c.out += o + "\n";
}

void dxcapConst(int stage, UINT start, const float *data, UINT count) {
    if (!data) return;
    DxCap &c = dxcap();
    float (*k)[4] = stage ? c.psc : c.vsc;
    for (UINT i = 0; i < count && start + i < 256; ++i)
        std::memcpy(k[start + i], data + 4 * i, 16);
}

void dxcapPresent() {
    if (!dxcapArmed()) return;
    DxCap &c = dxcap();
    const uint64_t now = armGetSystemTick();
    if (c.state == 0) {
        if (!c.startTick) c.startTick = now;
        if (now - c.startTick >= c.waitTicks) { c.state = 1; c.pass = 0; c.draw = 0; c.target = nullptr; }
        return;
    }
    if (c.state == 1) {
        c.state = 2;
        char path[700];
        std::snprintf(path, sizeof(path), "%s/cap-draws-dxvk.txt", T5_LogsDir ? T5_LogsDir() : ".");
        if (FILE *f = std::fopen(path, "w")) {
            std::fwrite(c.out.data(), 1, c.out.size(), f);
            std::fclose(f);
        }
        std::fprintf(stderr, "[nx-dxvk] draw list of one frame written to %s\n", path);
        c.out.clear();
    }
}

#include "d3d9_forwarders.inc"
} // namespace kisak_d3d9

extern "C" void NX_DxvkHoldDeviceLock(void* nativeDevice, bool hold);
extern "C" void NX_D3D_HoldDeviceLock(bool hold) {
    if (kisak_d3d9::t5vkActive()) { if (::t5vk_HoldDeviceLock) ::t5vk_HoldDeviceLock(hold); return; }
    if (kisak_d3d9::t5glActive()) { if (::t5gl_HoldDeviceLock) ::t5gl_HoldDeviceLock(hold); return; }
    NX_DxvkHoldDeviceLock(kisak_d3d9::profileDevice, hold);
}

extern "C" bool NX_D3D_IsTexture(const void* pointer) {
    if (kisak_d3d9::t5vkActive()) return ::t5vk_IsTexture && ::t5vk_IsTexture(pointer);
    if (kisak_d3d9::t5glActive()) return ::t5gl_IsTexture && ::t5gl_IsTexture(pointer);
    std::lock_guard<std::mutex> lock(kisak_d3d9::registryMutex);
    return kisak_d3d9::textures.count(pointer) != 0;
}

extern "C" void NX_DxvkConfigure(const char* executable) {
    NX_DxvkInitThreadAffinity();
    mkdir(NX_GAME_DIR "/shadercache", 0777);
    mkdir(NX_GAME_DIR "/shadercache/" NX_RENDERER_CACHE, 0777);
    mkdir(NX_GAME_DIR "/shadercache/nvk-" NX_MESA_VERSION, 0777);
    setenv("NX_DXVK_EXE_PATH", executable, 1);
    // stderr uses the game's asynchronous SD log.
    setenv("DXVK_LOG_PATH", "none", 1);
    setenv("DXVK_SHADER_CACHE_PATH", NX_GAME_DIR "/shadercache/" NX_RENDERER_CACHE, 1);
    setenv("DXVK_STATE_CACHE_PATH", NX_GAME_DIR "/shadercache/" NX_RENDERER_CACHE, 1);
    setenv("MESA_SHADER_CACHE_DIR", NX_GAME_DIR "/shadercache/nvk-" NX_MESA_VERSION, 1);
    setenv("MESA_SHADER_CACHE_MAX_SIZE", "256M", 0);
    setenv("DXVK_CONFIG_FILE", NX_GAME_DIR "/" NX_RENDERER_CONFIG, 1);
    // Defaults for installations without a config file.
    struct stat configStat {};
    if (stat(NX_GAME_DIR "/" NX_RENDERER_CONFIG, &configStat) != 0)
        setenv("DXVK_CONFIG", "dxvk.numCompilerThreads=2;d3d9.maxFrameLatency=1;d3d9.textureMemory=128"
            ";dxvk.numShaderCompilerThreads=2;dxvk.shaderCompilationMethod=async;d3d9.deviceLocalConstantBuffers=False"
            ";d3d9.floatEmulation=False;d3d9.strictPow=False"
            , 0);
    std::printf("[nx-dxvk] SD logging active; config %s; persistent shader caches enabled\n",
        NX_GAME_DIR "/" NX_RENDERER_CONFIG);
}

void NxProf_GpuBegin(int scope) {
    if (!NxProf_Enabled()) return;
    using namespace kisak_d3d9;
    if (!profileDevice || gpuUnsupported || gpuCurrent < 0 || scope<0 || scope>=int(ProfileScopes)) return;
    auto& frame=gpuFrames[gpuCurrent];
    if (frame.count == ProfilePairs) return;
    auto& pair=frame.pairs[frame.count];
    if (!pair.begin) profileDevice->CreateQuery(::D3DQUERYTYPE_TIMESTAMP, &pair.begin);
    if (!pair.end) profileDevice->CreateQuery(::D3DQUERYTYPE_TIMESTAMP, &pair.end);
    if (!pair.begin || !pair.end) { gpuUnsupported=true; std::printf("[nx-dxvk] GPU timestamps unavailable\n"); return; }
    pair.scope=scope; pair.ended=false;
    if (SUCCEEDED(pair.begin->Issue(D3DISSUE_END))) ++frame.count;
}
void NxProf_GpuEnd(int scope) {
    if (!NxProf_Enabled()) return;
    using namespace kisak_d3d9;
    if (!profileDevice || gpuUnsupported || gpuCurrent<0) return;
    auto& frame=gpuFrames[gpuCurrent];
    for (int i=int(frame.count)-1; i>=0; --i) {
        auto& pair=frame.pairs[i];
        if (pair.scope==scope && !pair.ended) { pair.ended=SUCCEEDED(pair.end->Issue(D3DISSUE_END)); break; }
    }
}

extern "C" void NX_DxvkServiceRenderThread() {
    if (kisak_d3d9::stopping.load(std::memory_order_acquire)) threadExit();
}
extern "C" void NX_DxvkRequestStop() { kisak_d3d9::stopping.store(true, std::memory_order_release); }
extern "C" bool NX_DxvkShutdown() {
    using namespace kisak_d3d9;
    if (t5ownActive()) return true;
    // Engine threads must exit before the final device release.
    std::printf("[nx-dxvk] releasing queries and native resources\n");
    releaseGpuQueries();
    std::printf("[nx-dxvk] profiling queries released; collecting engine handles\n");
    std::vector<IUnknown9Like*> handles;
    {
        std::lock_guard<std::mutex> lock(registryMutex);
        for (auto& entry : registry) handles.push_back(entry.second);
        registry.clear(); textures.clear();
    }
    for (unsigned kind=0; kind<=2; ++kind) {
        std::printf("[nx-dxvk] shutdown: releasing %s\n", kind==0 ? "resources" : kind==1 ? "device handles" : "factory handles");
        for (auto* handle : handles) if (handle->nxKind==kind) {
            auto* native=unwrap<::IUnknown>(handle);
            for (unsigned ref=0; ref<handle->nxReferences; ++ref) native->Release();
        }
    }
    for (auto* handle : handles) handle->nxDestroy(handle);
    std::printf("[nx-dxvk] shutdown: final device reference (GPU drain and worker joins)\n");
    if (profileDevice) { profileDevice->Release(); profileDevice=nullptr; }
    std::printf("[nx-dxvk] device and worker threads released (%zu engine handles)\n", handles.size());
    return true;
}
