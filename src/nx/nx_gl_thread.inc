// T5Jool: the GL worker thread. Included by nx_d3d9_null.cpp (T5_GL_ANDROID), just before the
// generated thunks, which call into it.
//
// Why: with OpenGL ES, every draw the engine makes is translated (state, samplers, constants,
// attributes) on the engine's own render thread. A busy view is 6000-9000 draws a frame, and the
// translation alone was 4-7 ms of it while the GPU sat at ~25% (Odin 3, Adreno 830); DXVK does the
// same work on a thread of its own, which is why it did not drop there.
//
// How: (T5_GL_THREAD=0 turns it off) the device lives on one worker thread, which owns the EGL context. The
// calls the engine makes most -- state setters and draws -- are copied, arguments and any data behind
// their pointers, into a ring of commands and return at once; the worker runs them in order with the
// same code as before. Every other device call waits for the worker to run it (nxqSync), so anything
// that returns something sees all the work queued before it. Resource calls (Lock, Unlock, GetDesc...)
// touch no GL and still run on the caller, as they always did for the loading threads; the few that
// buffer locks get a copy of their own whose bytes are queued at Unlock (nxqBufferLock).
// A frame may be queued while the worker draws the one before it, never more (the present ticket).

#include <atomic>
#include <condition_variable>
#include <thread>
#include <algorithm>
#include <tuple>
#include <type_traits>

typedef void (*NxqFn)(const uint8_t *payload);
struct NxqHeader {
    NxqFn fn;        // nullptr: wrap to the start of the ring
    uint64_t size;   // the whole command, header included, a multiple of 16
    const char *tag; // what queued it, for the worker's profile
    uint64_t pad;
};
static_assert(sizeof(NxqHeader) == 32, "the command header is 32 bytes");

enum : size_t { NXQ_RING_BYTES = 32u << 20 };
static uint8_t *s_nxqRing;
static std::atomic<uint64_t> s_nxqWrite{0}, s_nxqRead{0};  // byte positions, never wrapped
static std::atomic<uint64_t> s_nxqPushed{0}, s_nxqDone{0}; // commands
static std::mutex s_nxqPushLock;
static std::mutex s_nxqWaitLock;
static std::condition_variable s_nxqWakeCv, s_nxqDoneCv;
static std::atomic<bool> s_nxqSleeping{false};
static std::atomic<int> s_nxqWaiters{0};
static std::atomic<uint64_t> s_nxqLastPresent{0};
// For the report: how often the engine had to wait, and for what.
static std::atomic<unsigned> s_nxqSyncCalls{0}, s_nxqFences{0}, s_nxqPresentWaits{0};
static std::atomic<uint64_t> s_nxqWaitTicks{0};
static bool s_nxqProfOn;              // T5_GL_PROFILE=1: time every command (two clock reads each)
static unsigned s_nxqConstSkipped;    // repeated constant writes dropped (engine's thread)
static unsigned s_nxqBindSkipped;     // repeated texture / stream / index bindings dropped

static thread_local bool t_nxqIsWorker;

static inline uint64_t nxqAlign16(uint64_t v) { return (v + 15) & ~(uint64_t)15; }

static void nxqWorkerMain(void);
#define nxqPush(...) nxqPushT(__func__, __VA_ARGS__)

// T5Jool: the worker on the phone's fast cores. Android may run a busy thread on a little core, where
// every draw costs far more: the same scene went from 8.4 to 9.7 ms a frame with every step of the
// worker's draw (the driver's included) ~1.6x slower. The cores whose top frequency is at least 3/4
// of the fastest's; T5_GL_THREAD_CORES=0 leaves the choice to Android.
#include <sched.h>
static void nxqPinToFastCores(void)
{
    const char *e = getenv("T5_GL_THREAD_CORES");
    if (e && e[0] == '0')
        return;
    long freq[32] = {};
    long top = 0;
    int n = 0;
    for (int cpu = 0; cpu < 32; ++cpu) {
        char path[96];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
        FILE *f = fopen(path, "r");
        if (!f)
            break;
        if (fscanf(f, "%ld", &freq[cpu]) != 1)
            freq[cpu] = 0;
        fclose(f);
        top = freq[cpu] > top ? freq[cpu] : top;
        n = cpu + 1;
    }
    if (!top || n < 2)
        return;
    cpu_set_t set;
    CPU_ZERO(&set);
    char list[128] = "";
    int used = 0, count = 0;
    for (int cpu = 0; cpu < n; ++cpu) {
        if (freq[cpu] * 4 < top * 3)
            continue;
        CPU_SET(cpu, &set);
        ++count;
        used += snprintf(list + used, sizeof(list) - (size_t)used, "%s%d", used ? "," : "", cpu);
    }
    if (count == 0 || count == n)
        return;   // one cluster, or nothing to choose
    const int rc = sched_setaffinity(0, sizeof(set), &set);
    printf("[t5-gl] GL worker thread on cores %s (top %ld MHz)%s\n", list, top / 1000, rc ? ": refused" : "");
}

static void nxqInit(void)
{
    static std::once_flag once;
    std::call_once(once, [] {
        // On by default since 0.20.1-test: with it the Odin 3 held 120 fps with shadows on.
        const char *e = getenv("T5_GL_THREAD");
        if (e && e[0] == '0') {
            printf("[t5-gl] GL worker thread: off (T5_GL_THREAD=0)\n");
            return;
        }
        s_nxqRing = (uint8_t *)aligned_alloc(64, NXQ_RING_BYTES);
        if (!s_nxqRing) {
            printf("[t5-gl] GL worker thread: off, no memory for its %u MB command ring\n",
                   (unsigned)(NXQ_RING_BYTES >> 20));
            return;
        }
        std::atomic<bool> started{false};
        std::thread([&started] {
            nxqPinToFastCores();
            t_nxqIsWorker = true;
            s_nxqThread = Sys_GetCurrentThreadId();
            started.store(true, std::memory_order_release);
            nxqWorkerMain();
        }).detach();
        while (!started.load(std::memory_order_acquire))
            std::this_thread::yield();
        const char *prof = getenv("T5_GL_PROFILE");
        s_nxqProfOn = prof && prof[0] == '1';
        s_nxqEnabled = true;
        printf("[t5-gl] GL worker thread: on (thread id %u), %u MB command ring\n", s_nxqThread,
               (unsigned)(NXQ_RING_BYTES >> 20));
        fflush(stdout);
    });
}

// True when this call has to go through the worker: it is on, and this is not the worker itself.
static inline bool nxqUse(void)
{
    nxqInit();
    return s_nxqEnabled && !t_nxqIsWorker;
}

// Wait until the worker has run every command up to `ticket`.
static void nxqWaitTicket(uint64_t ticket)
{
    if (s_nxqDone.load(std::memory_order_acquire) >= ticket)
        return;
    const uint64_t start = armGetSystemTick();
    for (int spin = 0; spin < 200; ++spin) {
        if (s_nxqDone.load(std::memory_order_acquire) >= ticket)
            goto done;
        std::this_thread::yield();
    }
    {
        s_nxqWaiters.fetch_add(1);
        std::unique_lock<std::mutex> lock(s_nxqWaitLock);
        while (s_nxqDone.load(std::memory_order_acquire) < ticket)
            s_nxqDoneCv.wait_for(lock, std::chrono::milliseconds(2));
        s_nxqWaiters.fetch_sub(1);
    }
done:
    s_nxqWaitTicks.fetch_add(armGetSystemTick() - start, std::memory_order_relaxed);
}

// Queue one command: fn runs on the worker with a pointer to a copy of `a` followed, 16 bytes
// aligned, by a copy of `b`. Returns its ticket.
static uint64_t nxqPushT(const char *tag, NxqFn fn, const void *a, size_t alen, const void *b, size_t blen)
{
    const uint64_t need = nxqAlign16(sizeof(NxqHeader) + nxqAlign16(alen) + blen);
    uint64_t ticket;
    {
        std::lock_guard<std::mutex> lock(s_nxqPushLock);
        uint64_t w = s_nxqWrite.load(std::memory_order_relaxed);
        uint64_t off = w % NXQ_RING_BYTES;
        const uint64_t toEnd = NXQ_RING_BYTES - off;
        auto waitSpace = [](uint64_t end) {
            while (end - s_nxqRead.load(std::memory_order_acquire) > NXQ_RING_BYTES) {
                s_nxqWakeCv.notify_one();
                std::this_thread::yield();
            }
        };
        if (toEnd < need) {
            // Not enough room before the end: a wrap marker fills it, the command starts at 0.
            waitSpace(w + toEnd);
            NxqHeader *h = (NxqHeader *)(s_nxqRing + off);
            h->fn = nullptr;
            h->size = toEnd;
            w += toEnd;
            off = 0;
        }
        waitSpace(w + need);
        NxqHeader *h = (NxqHeader *)(s_nxqRing + off);
        h->fn = fn;
        h->size = need;
        h->tag = tag;
        uint8_t *p = s_nxqRing + off + sizeof(NxqHeader);
        if (alen)
            memcpy(p, a, alen);
        if (blen)
            memcpy(p + nxqAlign16(alen), b, blen);
        ticket = s_nxqPushed.fetch_add(1, std::memory_order_relaxed) + 1;
        s_nxqWrite.store(w + need, std::memory_order_release);
    }
    if (s_nxqSleeping.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(s_nxqWaitLock);
        s_nxqWakeCv.notify_one();
    }
    return ticket;
}

// The worker's own profile, by what queued each command (the worker alone touches it).
struct NxqProf { const char *tag; uint64_t ticks; unsigned calls; };
static NxqProf s_nxqProf[48];
static uint64_t s_nxqIdleTicks, s_nxqBusyTicks;
static inline void nxqProfNote(const char *tag, uint64_t ticks)
{
    unsigned i = (unsigned)(((uintptr_t)tag >> 3) % 48);
    for (unsigned n = 0; n < 48; ++n, i = (i + 1) % 48) {
        if (s_nxqProf[i].tag == tag || !s_nxqProf[i].tag) {
            s_nxqProf[i].tag = tag;
            s_nxqProf[i].ticks += ticks;
            ++s_nxqProf[i].calls;
            return;
        }
    }
}

static void nxqWorkerMain(void)
{
    uint64_t r = 0;
    for (;;) {
        uint64_t w = s_nxqWrite.load(std::memory_order_acquire);
        if (r == w) {
            const uint64_t idleStart = nxProfNow();
            // Nothing queued: spin a moment (the next command is usually microseconds away), then sleep.
            for (int spin = 0; spin < 64 && r == w; ++spin) {
                std::this_thread::yield();
                w = s_nxqWrite.load(std::memory_order_acquire);
            }
            if (r == w) {
                std::unique_lock<std::mutex> lock(s_nxqWaitLock);
                s_nxqSleeping.store(true, std::memory_order_release);
                while (s_nxqWrite.load(std::memory_order_acquire) == r)
                    s_nxqWakeCv.wait_for(lock, std::chrono::milliseconds(5));
                s_nxqSleeping.store(false, std::memory_order_release);
            }
            s_nxqIdleTicks += nxProfNow() - idleStart;
            continue;
        }
        while (r != w) {
            const NxqHeader *h = (const NxqHeader *)(s_nxqRing + r % NXQ_RING_BYTES);
            const uint64_t size = h->size;
            if (h->fn) {
                if (s_nxqProfOn) {
                    const uint64_t t0 = nxProfNow();
                    h->fn((const uint8_t *)h + sizeof(NxqHeader));
                    const uint64_t dt = nxProfNow() - t0;
                    s_nxqBusyTicks += dt;
                    nxqProfNote(h->tag, dt);
                } else {
                    h->fn((const uint8_t *)h + sizeof(NxqHeader));
                }
                s_nxqDone.fetch_add(1, std::memory_order_release);
            }
            r += size;
            s_nxqRead.store(r, std::memory_order_release);
        }
        if (s_nxqWaiters.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lock(s_nxqWaitLock);
            s_nxqDoneCv.notify_all();
        }
    }
}

static void nxqForgetState(void);   // the producer's mirrors, below
// Run f on the worker and wait for it (and for everything queued before it).
template <class F> static auto nxqSync(F f) -> decltype(f())
{
    using R = decltype(f());
    if (!nxqUse())
        return f();
    struct Ctx {
        F *f;
        typename std::conditional<std::is_void<R>::value, char, R>::type r;
    } ctx{&f, {}};
    Ctx *pc = &ctx;
    nxqForgetState();
    const uint64_t t = nxqPush(+[](const uint8_t *p) {
        Ctx *c = *(Ctx *const *)p;
        if constexpr (std::is_void<R>::value)
            (*c->f)();
        else
            c->r = (*c->f)();
    }, &pc, sizeof pc, nullptr, 0);
    s_nxqSyncCalls.fetch_add(1, std::memory_order_relaxed);
    nxqWaitTicket(t);
    if constexpr (!std::is_void<R>::value)
        return ctx.r;
}

// Wait until the worker has run everything queued so far, the draw it may be holding back for a merge
// included (that draw still reads the buffer through its index range).
static void nxqFence(void)
{
    if (!nxqUse())
        return;
    s_nxqFences.fetch_add(1, std::memory_order_relaxed);
    nxqWaitTicket(nxqPush(+[](const uint8_t *) { nxDrawFlushPending(); }, nullptr, 0, nullptr, 0));
}

// A device call with plain arguments: queued, D3D_OK at once.
template <auto M, class... A> static HRESULT nxqAsync(const char *tag, IDirect3DDevice9 *self, A... args)
{
    struct P {
        IDirect3DDevice9 *self;
        std::tuple<A...> args;
    } p{self, std::tuple<A...>(args...)};
    nxqPushT(tag, +[](const uint8_t *b) {
        const P &q = *(const P *)b;
        std::apply([&](auto... x) { (q.self->*M)(x...); }, q.args);
    }, &p, sizeof p, nullptr, 0);
    return D3D_OK;
}

// The worker's report line, with the frame pacing (every 600 frames).
static void nxqReport(unsigned frames)
{
    if (!s_nxqEnabled || !frames)
        return;
    const unsigned syncs = s_nxqSyncCalls.exchange(0), fences = s_nxqFences.exchange(0),
                   presents = s_nxqPresentWaits.exchange(0);
    const uint64_t ticks = s_nxqWaitTicks.exchange(0);
    printf("[t5-gl] GL thread: the engine waited %.2f ms per frame (%.1f calls run on the worker, "
           "%.1f fences, %.1f frame-ahead waits per frame)\n",
           (double)armTicksToNs(ticks) / 1e6 / frames, (double)syncs / frames, (double)fences / frames,
           (double)presents / frames);
    printf("[t5-gl] GL thread: dropped per frame as repeats: %.0f shader constant writes, %.0f texture, "
           "stream and index buffer bindings\n", (double)s_nxqConstSkipped / frames, (double)s_nxqBindSkipped / frames);
    s_nxqConstSkipped = s_nxqBindSkipped = 0;
    // The worker: where its frame goes. A Present's time holds the swap and the frame's report.
    const double perFrame = 1e6 * frames;
    if (!s_nxqProfOn) {
        printf("[t5-gl] GL worker: %.2f ms per frame idle (T5_GL_PROFILE=1 for the time by command)\n",
               nxProfToNs(s_nxqIdleTicks) / perFrame);
        s_nxqIdleTicks = 0;
        return;
    }
    printf("[t5-gl] GL worker: %.2f ms per frame running commands, %.2f ms idle\n",
           nxProfToNs(s_nxqBusyTicks) / perFrame, nxProfToNs(s_nxqIdleTicks) / perFrame);
    NxqProf top[48];
    memcpy(top, s_nxqProf, sizeof top);
    std::sort(top, top + 48, [](const NxqProf &x, const NxqProf &y) { return x.ticks > y.ticks; });
    for (int i = 0; i < 12 && top[i].tag && top[i].calls; ++i)
        printf("[t5-gl]   %-44s %6.2f ms  %7.1f calls  %5.2f us each\n", top[i].tag,
               nxProfToNs(top[i].ticks) / perFrame, (double)top[i].calls / frames,
               nxProfToNs(top[i].ticks) / 1e3 / top[i].calls);
    memset(s_nxqProf, 0, sizeof s_nxqProf);
    s_nxqBusyTicks = s_nxqIdleTicks = 0;
}

// ---- the calls that are queued -------------------------------------------------------------------
#define NXQ_SIMPLE(method, ...)                                                                       \
    if (!nxqUse())                                                                                    \
        return self->method(__VA_ARGS__);                                                             \
    return nxqAsync<&IDirect3DDevice9::method>(#method, self, __VA_ARGS__)

extern "C" HRESULT t5gl_IDirect3DDevice9_SetRenderTarget(IDirect3DDevice9 *self, DWORD index, IDirect3DSurface9 *rt)
{ NXQ_SIMPLE(SetRenderTarget, index, rt); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetDepthStencilSurface(IDirect3DDevice9 *self, IDirect3DSurface9 *ds)
{ NXQ_SIMPLE(SetDepthStencilSurface, ds); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetRenderState(IDirect3DDevice9 *self, D3DRENDERSTATETYPE state, DWORD value)
{ NXQ_SIMPLE(SetRenderState, state, value); }
// The engine sets the same texture, stream or index buffer again thousands of times a frame; each
// one was a command, and issued the draw held for merging. The ones that change nothing stop here.
// Anything run on the worker synchronously (Reset among them) forgets these (nxqForgetBindings).
static IDirect3DBaseTexture9 *s_nxqTex[24];
static bool s_nxqTexKnown[24];
static struct { IDirect3DVertexBuffer9 *vb; UINT offset, stride; bool known; } s_nxqStream[16];
static IDirect3DIndexBuffer9 *s_nxqIb;
static bool s_nxqIbKnown;
static void nxqForgetBindings(void)
{
    memset(s_nxqTexKnown, 0, sizeof s_nxqTexKnown);
    for (auto &st : s_nxqStream)
        st.known = false;
    s_nxqIbKnown = false;
}
enum : DWORD { NXQ_VERTEX_SAMPLER0 = 257 };   // D3DVERTEXTEXTURESAMPLER0
static int nxqTexSlot(DWORD stage)
{
    if (stage < 16)
        return (int)stage;
    if (stage >= NXQ_VERTEX_SAMPLER0 && stage < NXQ_VERTEX_SAMPLER0 + 4)
        return 16 + (int)(stage - NXQ_VERTEX_SAMPLER0);
    return -1;
}
extern "C" HRESULT t5gl_IDirect3DDevice9_SetTexture(IDirect3DDevice9 *self, DWORD stage, IDirect3DBaseTexture9 *texture)
{
    if (nxqUse()) {
        const int slot = nxqTexSlot(stage);
        if (slot >= 0) {
            if (s_nxqTexKnown[slot] && s_nxqTex[slot] == texture) {
                ++s_nxqBindSkipped;
                return D3D_OK;
            }
            s_nxqTex[slot] = texture;
            s_nxqTexKnown[slot] = true;
        }
    }
    NXQ_SIMPLE(SetTexture, stage, texture);
}
extern "C" HRESULT t5gl_IDirect3DDevice9_SetTextureStageState(IDirect3DDevice9 *self, DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value)
{ NXQ_SIMPLE(SetTextureStageState, stage, type, value); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetSamplerState(IDirect3DDevice9 *self, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value)
{ NXQ_SIMPLE(SetSamplerState, sampler, type, value); }
extern "C" HRESULT t5gl_IDirect3DDevice9_DrawPrimitive(IDirect3DDevice9 *self, D3DPRIMITIVETYPE type, UINT startVertex, UINT primitiveCount)
{ NXQ_SIMPLE(DrawPrimitive, type, startVertex, primitiveCount); }
extern "C" HRESULT t5gl_IDirect3DDevice9_DrawIndexedPrimitive(IDirect3DDevice9 *self, D3DPRIMITIVETYPE type, INT baseVertexIndex, UINT minVertexIndex, UINT numVertices, UINT startIndex, UINT primCount)
{ NXQ_SIMPLE(DrawIndexedPrimitive, type, baseVertexIndex, minVertexIndex, numVertices, startIndex, primCount); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetVertexDeclaration(IDirect3DDevice9 *self, IDirect3DVertexDeclaration9 *decl)
{ NXQ_SIMPLE(SetVertexDeclaration, decl); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetFVF(IDirect3DDevice9 *self, DWORD fvf)
{ NXQ_SIMPLE(SetFVF, fvf); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetVertexShader(IDirect3DDevice9 *self, IDirect3DVertexShader9 *shader)
{ NXQ_SIMPLE(SetVertexShader, shader); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetPixelShader(IDirect3DDevice9 *self, IDirect3DPixelShader9 *shader)
{ NXQ_SIMPLE(SetPixelShader, shader); }
extern "C" HRESULT t5gl_IDirect3DDevice9_SetStreamSource(IDirect3DDevice9 *self, UINT stream, IDirect3DVertexBuffer9 *vb, UINT offset, UINT stride)
{
    if (nxqUse()) {
        if (vb)
            ((NxBuffer *)vb)->nxqUsed = true;
        if (stream < 16) {
            auto &st = s_nxqStream[stream];
            if (st.known && st.vb == vb && st.offset == offset && st.stride == stride) {
                ++s_nxqBindSkipped;
                return D3D_OK;
            }
            st = {vb, offset, stride, true};
        }
    }
    NXQ_SIMPLE(SetStreamSource, stream, vb, offset, stride);
}
extern "C" HRESULT t5gl_IDirect3DDevice9_SetIndices(IDirect3DDevice9 *self, IDirect3DIndexBuffer9 *ib)
{
    if (nxqUse()) {
        if (ib)
            ((NxBuffer *)ib)->nxqUsed = true;
        if (s_nxqIbKnown && s_nxqIb == ib) {
            ++s_nxqBindSkipped;
            return D3D_OK;
        }
        s_nxqIb = ib;
        s_nxqIbKnown = true;
    }
    NXQ_SIMPLE(SetIndices, ib);
}
extern "C" HRESULT t5gl_IDirect3DDevice9_BeginScene(IDirect3DDevice9 *self)
{
    if (!nxqUse())
        return self->BeginScene();
    return nxqAsync<&IDirect3DDevice9::BeginScene>("BeginScene", self);
}
extern "C" HRESULT t5gl_IDirect3DDevice9_EndScene(IDirect3DDevice9 *self)
{
    if (!nxqUse())
        return self->EndScene();
    return nxqAsync<&IDirect3DDevice9::EndScene>("EndScene", self);
}

// The calls with data behind a pointer: the data goes into the command.
static void nxqConstants(IDirect3DDevice9 *self, bool pixel, UINT start, const float *data, UINT count)
{
    struct P { IDirect3DDevice9 *self; UINT start, count; bool pixel; } p{self, start, count, pixel};
    nxqPush(+[](const uint8_t *b) {
        const P &q = *(const P *)b;
        const float *d = (const float *)(b + nxqAlign16(sizeof(P)));
        if (q.pixel)
            q.self->SetPixelShaderConstantF(q.start, d, q.count);
        else
            q.self->SetVertexShaderConstantF(q.start, d, q.count);
    }, &p, sizeof p, data, (size_t)count * 16);
}
// What the engine last sent, row by row, so a write of the same values is dropped before it is queued:
// ~9800 constant writes a frame with shadows on, and each one also issued the draw held for merging.
// A vertex write of four rows or more stays when it moves the matrix base (the built-in program and
// the 2D detection read where the last matrix went).
static float s_nxqVsMirror[NX_VS_CONST_ROWS][4], s_nxqPsMirror[NX_PS_CONST_ROWS][4];
static bool s_nxqVsKnown[NX_VS_CONST_ROWS], s_nxqPsKnown[NX_PS_CONST_ROWS];
static UINT s_nxqVsMatrixBase = ~0u;
static bool nxqConstantsSame(float (*mirror)[4], bool *known, UINT rows, UINT start, const float *data, UINT count)
{
    if (start + count > rows)
        return false;
    bool same = true;
    for (UINT i = 0; i < count; ++i) {
        if (!known[start + i] || memcmp(mirror[start + i], data + i * 4, 16)) {
            same = false;
            memcpy(mirror[start + i], data + i * 4, 16);
            known[start + i] = true;
        }
    }
    return same;
}
static void nxqForgetState(void)
{
    nxqForgetBindings();
    memset(s_nxqVsKnown, 0, sizeof s_nxqVsKnown);
    memset(s_nxqPsKnown, 0, sizeof s_nxqPsKnown);
    s_nxqVsMatrixBase = ~0u;
}
extern "C" HRESULT t5gl_IDirect3DDevice9_SetVertexShaderConstantF(IDirect3DDevice9 *self, UINT start, const float *data, UINT count)
{
    if (!nxqUse() || !data)
        return nxqSync([&] { return self->SetVertexShaderConstantF(start, data, count); });
    const bool same = nxqConstantsSame(s_nxqVsMirror, s_nxqVsKnown, NX_VS_CONST_ROWS, start, data, count);
    if (same && (count < 4 || start == s_nxqVsMatrixBase)) {
        ++s_nxqConstSkipped;
        return D3D_OK;
    }
    if (count >= 4)
        s_nxqVsMatrixBase = start;
    nxqConstants(self, false, start, data, count);
    return D3D_OK;
}
extern "C" HRESULT t5gl_IDirect3DDevice9_SetPixelShaderConstantF(IDirect3DDevice9 *self, UINT start, const float *data, UINT count)
{
    if (!nxqUse() || !data)
        return nxqSync([&] { return self->SetPixelShaderConstantF(start, data, count); });
    if (nxqConstantsSame(s_nxqPsMirror, s_nxqPsKnown, NX_PS_CONST_ROWS, start, data, count)) {
        ++s_nxqConstSkipped;
        return D3D_OK;
    }
    nxqConstants(self, true, start, data, count);
    return D3D_OK;
}

extern "C" HRESULT t5gl_IDirect3DDevice9_SetViewport(IDirect3DDevice9 *self, const D3DVIEWPORT9 *vp)
{
    if (!nxqUse() || !vp)
        return nxqSync([&] { return self->SetViewport(vp); });
    struct P { IDirect3DDevice9 *self; D3DVIEWPORT9 vp; } p{self, *vp};
    nxqPush(+[](const uint8_t *b) { const P &q = *(const P *)b; q.self->SetViewport(&q.vp); }, &p, sizeof p, nullptr, 0);
    return D3D_OK;
}

extern "C" HRESULT t5gl_IDirect3DDevice9_SetScissorRect(IDirect3DDevice9 *self, const RECT *rect)
{
    if (!nxqUse() || !rect)
        return nxqSync([&] { return self->SetScissorRect(rect); });
    struct P { IDirect3DDevice9 *self; RECT r; } p{self, *rect};
    nxqPush(+[](const uint8_t *b) { const P &q = *(const P *)b; q.self->SetScissorRect(&q.r); }, &p, sizeof p, nullptr, 0);
    return D3D_OK;
}

extern "C" HRESULT t5gl_IDirect3DDevice9_Clear(IDirect3DDevice9 *self, DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
    if (!nxqUse())
        return self->Clear(count, rects, flags, color, z, stencil);
    struct P { IDirect3DDevice9 *self; DWORD count, flags; D3DCOLOR color; float z; DWORD stencil; bool rects; }
        p{self, rects ? count : 0, flags, color, z, stencil, rects != nullptr};
    nxqPush(+[](const uint8_t *b) {
        const P &q = *(const P *)b;
        q.self->Clear(q.count, q.rects ? (const D3DRECT *)(b + nxqAlign16(sizeof(P))) : nullptr, q.flags, q.color, q.z, q.stencil);
    }, &p, sizeof p, rects, rects ? (size_t)count * sizeof(D3DRECT) : 0);
    return D3D_OK;
}

static UINT nxqVertexCount(D3DPRIMITIVETYPE type, UINT prims)
{
    switch (type) {
    case D3DPT_POINTLIST: return prims;
    case D3DPT_LINELIST: return prims * 2;
    case D3DPT_LINESTRIP: return prims + 1;
    case D3DPT_TRIANGLELIST: return prims * 3;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN: return prims + 2;
    default: return 0;
    }
}
extern "C" HRESULT t5gl_IDirect3DDevice9_DrawPrimitiveUP(IDirect3DDevice9 *self, D3DPRIMITIVETYPE type, UINT prims, const void *data, UINT stride)
{
    const UINT verts = nxqVertexCount(type, prims);
    if (!nxqUse() || !data || !verts)
        return nxqSync([&] { return self->DrawPrimitiveUP(type, prims, data, stride); });
    struct P { IDirect3DDevice9 *self; D3DPRIMITIVETYPE type; UINT prims, stride; } p{self, type, prims, stride};
    nxqPush(+[](const uint8_t *b) {
        const P &q = *(const P *)b;
        q.self->DrawPrimitiveUP(q.type, q.prims, b + nxqAlign16(sizeof(P)), q.stride);
    }, &p, sizeof p, data, (size_t)verts * stride);
    return D3D_OK;
}

struct NxqRects { bool src, dst; RECT s, d; };
static NxqRects nxqRects(const RECT *s, const RECT *d)
{
    NxqRects r{s != nullptr, d != nullptr, {}, {}};
    if (s) r.s = *s;
    if (d) r.d = *d;
    return r;
}

extern "C" HRESULT t5gl_IDirect3DDevice9_StretchRect(IDirect3DDevice9 *self, IDirect3DSurface9 *src, const RECT *srcRect, IDirect3DSurface9 *dst, const RECT *dstRect, D3DTEXTUREFILTERTYPE filter)
{
    if (!nxqUse())
        return self->StretchRect(src, srcRect, dst, dstRect, filter);
    struct P { IDirect3DDevice9 *self; IDirect3DSurface9 *src, *dst; NxqRects r; D3DTEXTUREFILTERTYPE filter; }
        p{self, src, dst, nxqRects(srcRect, dstRect), filter};
    nxqPush(+[](const uint8_t *b) {
        const P &q = *(const P *)b;
        q.self->StretchRect(q.src, q.r.src ? &q.r.s : nullptr, q.dst, q.r.dst ? &q.r.d : nullptr, q.filter);
    }, &p, sizeof p, nullptr, 0);
    return D3D_OK;
}

extern "C" HRESULT t5gl_IDirect3DDevice9_ColorFill(IDirect3DDevice9 *self, IDirect3DSurface9 *surface, const RECT *rect, D3DCOLOR color)
{
    if (!nxqUse())
        return self->ColorFill(surface, rect, color);
    struct P { IDirect3DDevice9 *self; IDirect3DSurface9 *surface; NxqRects r; D3DCOLOR color; }
        p{self, surface, nxqRects(rect, nullptr), color};
    nxqPush(+[](const uint8_t *b) {
        const P &q = *(const P *)b;
        q.self->ColorFill(q.surface, q.r.src ? &q.r.s : nullptr, q.color);
    }, &p, sizeof p, nullptr, 0);
    return D3D_OK;
}

// The renderer's dvars are registered at the first present; registering takes the engine's
// per-thread values (Sys_GetValue), which only the engine's own threads have, so with the worker on
// the engine's thread registers them before queuing it (the first frame crashed in Dvar_Register).
static void nxqRegisterDvars(void)
{
    if (!s_glReportDvar)
        s_glReportDvar = _Dvar_RegisterBool("nx_glreport", false, 0,
                                            "Full [nx-gl] report every 60 frames (causes a hitch each time)");
    if (!s_glFlushDvar) {
        s_glFlushDvar = _Dvar_RegisterInt("nx_glflush", 0, 0, 100000, 0,
                                          "glFlush every N draws so the GPU starts before the swap (0: off)");
        printf("[nx-gl] mid-frame glFlush every %d draws\n", s_glFlushDvar->current.integer);
    }
}

// Presents are queued too, but the engine may only be one frame ahead of the worker: before queuing
// this frame's present, wait until the worker has shown the last one.
static void nxqFrameAhead(uint64_t ticket)
{
    const uint64_t last = s_nxqLastPresent.exchange(ticket);
    if (last && s_nxqDone.load(std::memory_order_acquire) < last) {
        s_nxqPresentWaits.fetch_add(1, std::memory_order_relaxed);
        nxqWaitTicket(last);
    }
}

extern "C" HRESULT t5gl_IDirect3DDevice9_Present(IDirect3DDevice9 *self, const RECT *srcRect, const RECT *dstRect, HWND window, const void *dirtyRegion)
{
    if (!nxqUse())
        return self->Present(srcRect, dstRect, window, dirtyRegion);
    nxqRegisterDvars();
    struct P { IDirect3DDevice9 *self; NxqRects r; HWND window; } p{self, nxqRects(srcRect, dstRect), window};
    nxqFrameAhead(nxqPush(+[](const uint8_t *b) {
        const P &q = *(const P *)b;
        q.self->Present(q.r.src ? &q.r.s : nullptr, q.r.dst ? &q.r.d : nullptr, q.window, nullptr);
    }, &p, sizeof p, nullptr, 0));
    return D3D_OK;
}

extern "C" HRESULT t5gl_IDirect3DSwapChain9_Present(IDirect3DSwapChain9 *self, const RECT *srcRect, const RECT *dstRect, HWND window, const void *dirtyRegion, DWORD flags)
{
    if (!nxqUse())
        return self->Present(srcRect, dstRect, window, dirtyRegion, flags);
    nxqRegisterDvars();
    struct P { IDirect3DSwapChain9 *self; NxqRects r; HWND window; DWORD flags; } p{self, nxqRects(srcRect, dstRect), window, flags};
    nxqFrameAhead(nxqPush(+[](const uint8_t *b) {
        const P &q = *(const P *)b;
        q.self->Present(q.r.src ? &q.r.s : nullptr, q.r.dst ? &q.r.d : nullptr, q.window, nullptr, q.flags);
    }, &p, sizeof p, nullptr, 0));
    return D3D_OK;
}

// Release: the count drops at once; an object that reaches zero is destroyed by the worker, after
// every queued command that may still use it.
static unsigned nxqRelease(void *self)
{
    if (!nxIsOurObject(self)) {
        nxForeignRef(self, "Release");
        return 0;
    }
    NxD3DObject *o = nxRefTarget(self);
    if (o == &s_d3d9.obj || o == &s_device.obj || o == &s_device.swapChain.obj)
        return 1;
    LONG r = __atomic_sub_fetch(&o->refCount, 1, __ATOMIC_SEQ_CST);
    if (r > 0)
        return (unsigned)r;
    // Destroying it clears the worker's bindings to it: the engine's next SetTexture / stream / index
    // buffer, even to a new object at the same address, must reach the worker.
    nxqForgetBindings();
    nxqPush(+[](const uint8_t *b) {
        nxDrawFlushPending();   // a held draw may read this buffer
        nxDestroy(*(NxD3DObject *const *)b);
    }, &o, sizeof o, nullptr, 0);
    return 0;
}

// Buffer locks. An append (NOOVERWRITE) or a DISCARD gets the engine's own copy of the buffer
// (engineBits); its Unlock queues the bytes, and the worker writes them into `bits` and uploads them
// exactly where the Lock and Unlock used to run, between the same draws. So the engine never waits
// for a discard (4-5 a frame, which cost it 1.7-3 ms of waiting). Any other lock -- one that may read
// or keep what is there, or one too big for the ring -- waits for the worker and writes `bits` as
// before, once nothing queued can still use the buffer.
static void nxBufferLockRange(NxBuffer *b, UINT offset, UINT size, DWORD flags);
enum : UINT { NXQ_LOCK_MAX = 8u << 20 };
static bool nxqBufferLock(NxBuffer *b, UINT offset, UINT size, void **data, DWORD flags)
{
    if (!nxqUse())
        return false;
    if (offset > b->length)
        offset = b->length;
    const UINT len = (size == 0 || size > b->length - offset) ? b->length - offset : size;
    const bool write = (flags & (D3DLOCK_NOOVERWRITE | D3DLOCK_DISCARD)) && !(flags & D3DLOCK_READONLY);
    if (write && len <= NXQ_LOCK_MAX) {
        if (!b->engineBits)
            b->engineBits = malloc(b->length ? b->length : 1);
        if (b->engineBits) {
            b->eLockLo = offset;
            b->eLockLen = len;
            b->eLockFlags = flags;
            b->eLocked = true;
            *data = (BYTE *)b->engineBits + offset;
            return true;
        }
    }
    if (b->glName || b->nxqUsed)
        nxqFence();
    return false;
}
static bool nxqBufferUnlock(NxBuffer *b, GLenum target)
{
    if (!b->eLocked)
        return false;
    b->eLocked = false;
    struct P { NxBuffer *b; UINT lo, len; DWORD flags; GLenum target; } p{b, b->eLockLo, b->eLockLen, b->eLockFlags, target};
    nxqPush(+[](const uint8_t *d) {
        const P &q = *(const P *)d;
        if ((q.flags & D3DLOCK_DISCARD) || !(q.flags & D3DLOCK_NOOVERWRITE))
            nxDrawFlushPending();   // as the Lock did on this thread
        nxBufferLockRange(q.b, q.lo, q.len, q.flags);
        if (q.len)
            memcpy((BYTE *)q.b->bits + q.lo, d + nxqAlign16(sizeof(P)), q.len);
        nxGlBufferDirty(q.b, q.target);
    }, &p, sizeof p, (const BYTE *)b->engineBits + p.lo, p.len);
    return true;
}
