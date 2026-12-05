#include "replay.h"
#include "gte_view.h"
#include "body_model.h"
#include "head_camera.h"
#include "depth_recover.h"
#include "vr_submit.h"
#include "vr_session.h"
#include "../common/safety.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/watchdog.h"
#include "../re/game_image.h"

#include <windows.h>
#include <intrin.h>
#include <cstdio>
#include <cstring>
#include <utility>

namespace dcvr
{
    namespace
    {
        struct TlV
        {
            float x, y, z, rhw;
            DWORD diffuse, specular;
            float u, v;
        };
        static_assert(sizeof(TlV) == 32, "the game's TL vertex");

        // ---- The device state a draw into the eye target depends on ----
        const D3DRENDERSTATETYPE kRs[] = {
            D3DRS_ZENABLE,         D3DRS_ZWRITEENABLE,      D3DRS_ZFUNC,         D3DRS_ALPHABLENDENABLE,
            D3DRS_SRCBLEND,        D3DRS_DESTBLEND,         D3DRS_BLENDOP,       D3DRS_ALPHATESTENABLE,
            D3DRS_ALPHAREF,        D3DRS_ALPHAFUNC,         D3DRS_CULLMODE,      D3DRS_COLORWRITEENABLE,
            D3DRS_FOGENABLE,       D3DRS_LIGHTING,          D3DRS_SRGBWRITEENABLE, D3DRS_SEPARATEALPHABLENDENABLE,
            D3DRS_SRCBLENDALPHA,   D3DRS_DESTBLENDALPHA,    D3DRS_BLENDOPALPHA,  D3DRS_STENCILENABLE,
            D3DRS_SHADEMODE,       D3DRS_DITHERENABLE,      D3DRS_TEXTUREFACTOR, D3DRS_SPECULARENABLE,
            D3DRS_FILLMODE,        D3DRS_DEPTHBIAS,         D3DRS_SLOPESCALEDEPTHBIAS, D3DRS_CLIPPING,
            D3DRS_COLORVERTEX,     D3DRS_SCISSORTESTENABLE,
        };
        const D3DSAMPLERSTATETYPE kSs[] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER,  D3DSAMP_MIPFILTER,
                                           D3DSAMP_ADDRESSU,  D3DSAMP_ADDRESSV,   D3DSAMP_ADDRESSW,
                                           D3DSAMP_SRGBTEXTURE, D3DSAMP_MAXANISOTROPY, D3DSAMP_MIPMAPLODBIAS,
                                           D3DSAMP_BORDERCOLOR};
        const D3DTEXTURESTAGESTATETYPE kTs0[] = {D3DTSS_COLOROP,  D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                                 D3DTSS_ALPHAOP,  D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2,
                                                 D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS};
        const D3DTEXTURESTAGESTATETYPE kTs1[] = {D3DTSS_COLOROP, D3DTSS_ALPHAOP};
        const int kNRs = (int)(sizeof(kRs) / sizeof(kRs[0])), kNSs = (int)(sizeof(kSs) / sizeof(kSs[0]));
        const int kNTs0 = (int)(sizeof(kTs0) / sizeof(kTs0[0])), kNTs1 = (int)(sizeof(kTs1) / sizeof(kTs1[0]));
        const int kConsts = 8;  // GOG's pixel shader constants (the deferred draws keep 8)

        struct DrawState
        {
            DWORD rs[sizeof(kRs) / sizeof(kRs[0])];
            DWORD ss[sizeof(kSs) / sizeof(kSs[0])];
            DWORD ts0[sizeof(kTs0) / sizeof(kTs0[0])];
            DWORD ts1[sizeof(kTs1) / sizeof(kTs1[0])];
            IDirect3DBaseTexture9* tex;
            IDirect3DPixelShader9* ps;
            IDirect3DVertexShader9* vs;
            IDirect3DVertexDeclaration9* decl;
            DWORD fvf;
            float psc[kConsts * 4];
            bool depth;  // a depth surface was bound
        };

        void Capture(IDirect3DDevice9* d, DrawState& s)
        {
            for (int i = 0; i < kNRs; ++i)
                d->GetRenderState(kRs[i], &s.rs[i]);
            for (int i = 0; i < kNSs; ++i)
                d->GetSamplerState(0, kSs[i], &s.ss[i]);
            for (int i = 0; i < kNTs0; ++i)
                d->GetTextureStageState(0, kTs0[i], &s.ts0[i]);
            for (int i = 0; i < kNTs1; ++i)
                d->GetTextureStageState(1, kTs1[i], &s.ts1[i]);
            s.tex = nullptr;
            s.ps = nullptr;
            s.vs = nullptr;
            s.decl = nullptr;
            s.fvf = 0;
            d->GetTexture(0, &s.tex);  // referenced, as the getters do
            d->GetPixelShader(&s.ps);
            d->GetVertexShader(&s.vs);
            d->GetVertexDeclaration(&s.decl);
            d->GetFVF(&s.fvf);
            d->GetPixelShaderConstantF(0, s.psc, kConsts);
            IDirect3DSurface9* z = nullptr;
            d->GetDepthStencilSurface(&z);
            s.depth = z != nullptr;
            if (z)
                z->Release();
        }

        void Drop(DrawState& s)
        {
            if (s.tex)
                s.tex->Release();
            if (s.ps)
                s.ps->Release();
            if (s.vs)
                s.vs->Release();
            if (s.decl)
                s.decl->Release();
            s.tex = nullptr;
            s.ps = nullptr;
            s.vs = nullptr;
            s.decl = nullptr;
        }

        void Apply(IDirect3DDevice9* d, const DrawState& s)
        {
            for (int i = 0; i < kNRs; ++i)
                d->SetRenderState(kRs[i], s.rs[i]);
            for (int i = 0; i < kNSs; ++i)
                d->SetSamplerState(0, kSs[i], s.ss[i]);
            for (int i = 0; i < kNTs0; ++i)
                d->SetTextureStageState(0, kTs0[i], s.ts0[i]);
            for (int i = 0; i < kNTs1; ++i)
                d->SetTextureStageState(1, kTs1[i], s.ts1[i]);
            d->SetTexture(0, s.tex);
            d->SetPixelShader(s.ps);
            d->SetVertexShader(s.vs);
            if (s.fvf)
                d->SetFVF(s.fvf);
            else if (s.decl)
                d->SetVertexDeclaration(s.decl);
            d->SetPixelShaderConstantF(0, s.psc, kConsts);
        }

        // ---- The check: much more of the device state, to find what a replay misses ----
        struct Broad
        {
            DWORD rs[256];
            DWORD ss[2][14];
            DWORD ts[2][33];
            void* tex[4];
            void* ps;
            void* vs;
            void* decl;
            void* depth;
            DWORD fvf;
            float psc[16 * 4];
        };

        void Snap(IDirect3DDevice9* d, Broad& b)
        {
            for (int i = 0; i < 256; ++i)
            {
                b.rs[i] = 0xDEADBEEF;
                d->GetRenderState((D3DRENDERSTATETYPE)i, &b.rs[i]);
            }
            for (int s = 0; s < 2; ++s)
            {
                for (int i = 0; i < 14; ++i)
                {
                    b.ss[s][i] = 0xDEADBEEF;
                    if (i)
                        d->GetSamplerState(s, (D3DSAMPLERSTATETYPE)i, &b.ss[s][i]);
                }
                for (int i = 0; i < 33; ++i)
                {
                    b.ts[s][i] = 0xDEADBEEF;
                    if (i)
                        d->GetTextureStageState(s, (D3DTEXTURESTAGESTATETYPE)i, &b.ts[s][i]);
                }
            }
            for (int i = 0; i < 4; ++i)
            {
                IDirect3DBaseTexture9* t = nullptr;
                d->GetTexture(i, &t);
                b.tex[i] = t;
                if (t)
                    t->Release();
            }
            IDirect3DPixelShader9* ps = nullptr;
            IDirect3DVertexShader9* vs = nullptr;
            IDirect3DVertexDeclaration9* decl = nullptr;
            IDirect3DSurface9* z = nullptr;
            d->GetPixelShader(&ps);
            d->GetVertexShader(&vs);
            d->GetVertexDeclaration(&decl);
            d->GetDepthStencilSurface(&z);
            b.ps = ps;
            b.vs = vs;
            b.decl = decl;
            b.depth = z;
            if (ps)
                ps->Release();
            if (vs)
                vs->Release();
            if (decl)
                decl->Release();
            if (z)
                z->Release();
            b.fvf = 0;
            d->GetFVF(&b.fvf);
            d->GetPixelShaderConstantF(0, b.psc, 16);
        }

        // Differences, counted by name.
        struct Tally
        {
            char key[24][16];
            unsigned n[24];
            int used = 0;
            unsigned total = 0;

            void Add(const char* k)
            {
                ++total;
                for (int i = 0; i < used; ++i)
                    if (!strcmp(key[i], k))
                    {
                        ++n[i];
                        return;
                    }
                if (used < 24)
                {
                    snprintf(key[used], sizeof(key[used]), "%s", k);
                    n[used++] = 1;
                }
            }

            void Print(char* out, size_t size) const
            {
                size_t at = 0;
                out[0] = 0;
                for (int i = 0; i < used && at + 24 < size; ++i)
                    at += snprintf(out + at, size - at, "%s%s x%u", i ? ", " : "", key[i], n[i]);
            }
        };

        void Diff(const Broad& a, const Broad& b, Tally& t)
        {
            char k[16];
            for (int i = 0; i < 256; ++i)
                if (a.rs[i] != b.rs[i])
                {
                    snprintf(k, sizeof(k), "rs%d", i);
                    t.Add(k);
                }
            for (int s = 0; s < 2; ++s)
            {
                for (int i = 1; i < 14; ++i)
                    if (a.ss[s][i] != b.ss[s][i])
                    {
                        snprintf(k, sizeof(k), "ss%d.%d", s, i);
                        t.Add(k);
                    }
                for (int i = 1; i < 33; ++i)
                    if (a.ts[s][i] != b.ts[s][i])
                    {
                        snprintf(k, sizeof(k), "tss%d.%d", s, i);
                        t.Add(k);
                    }
            }
            for (int i = 0; i < 4; ++i)
                if (a.tex[i] != b.tex[i])
                {
                    snprintf(k, sizeof(k), "tex%d", i);
                    t.Add(k);
                }
            if (a.ps != b.ps)
                t.Add("ps");
            if (a.vs != b.vs)
                t.Add("vs");
            if (a.depth != b.depth)
                t.Add("depth");
            if (a.fvf != b.fvf || (!a.fvf && a.decl != b.decl))
                t.Add("fvf");
            for (int i = 0; i < 16; ++i)
                if (memcmp(&a.psc[i * 4], &b.psc[i * 4], 16))
                {
                    snprintf(k, sizeof(k), "psc%d", i);
                    t.Add(k);
                }
        }

        // ---- The recordings ----
        struct Rec
        {
            int kind;  // 0 DrawBothEyes, 1 DrawModelEyes
            GteView view;
            D3DPRIMITIVETYPE type;
            UINT prims, first, count;
            ReplayCtx ctx;
            IDirect3DTexture9* modelTex;  // referenced
            int filter;
            bool alpha;
            bool depth;  // the eye depth surface bound
            DrawState st;
            int check;  // its Broad in the recording's checks, or -1
        };
        const size_t kMaxRecs = 8192, kMaxVerts = 1u << 21, kMaxModelVerts = 1u << 21;
        const int kMaxChecks = 128;
        const unsigned kCheckEvery = 300;  // frames: one check frame every 10 s at 30 fps

        struct Recording
        {
            std::vector<Rec> recs;
            std::vector<TlV> verts;
            std::vector<ModelVertex> modelVerts;
            std::vector<Broad> checks;
            bool overflow = false, video = false, scene = false, checked = false;
            unsigned serial = 0;  // 0 = never published
            VrHeadSnapshot head = {};
            double recordMs = 0;

            void Clear()
            {
                for (Rec& r : recs)
                {
                    Drop(r.st);
                    if (r.modelTex)
                        r.modelTex->Release();
                }
                recs.clear();
                verts.clear();
                modelVerts.clear();
                checks.clear();
                overflow = video = scene = checked = false;
                recordMs = 0;
            }
        };
        // Three, passed round: the game thread records into one, the newest complete one waits in
        // the middle, the eye thread replays the third. Swapped under g_bufLock, never copied.
        Recording g_buf[3];
        Recording* g_w = &g_buf[0];
        Recording* g_c = &g_buf[1];
        Recording* g_r = &g_buf[2];
        unsigned g_serial = 0;
        CRITICAL_SECTION g_bufLock;
        INIT_ONCE g_bufOnce = INIT_ONCE_STATIC_INIT;

        BOOL CALLBACK InitBufLock(PINIT_ONCE, PVOID, PVOID*)
        {
            InitializeCriticalSection(&g_bufLock);
            return TRUE;
        }

        struct BufLock
        {
            BufLock()
            {
                InitOnceExecuteOnce(&g_bufOnce, InitBufLock, nullptr, nullptr);
                EnterCriticalSection(&g_bufLock);
            }
            ~BufLock() { LeaveCriticalSection(&g_bufLock); }
        };

        __declspec(thread) bool t_replaying = false;
        DWORD g_drawThread = 0;
        unsigned g_frameNo = 0, g_otherThread = 0;
        ReplayEyesFn g_drawEyes = nullptr;
        ReplayModelFn g_drawModel = nullptr;
        ReplayOverlayFn g_drawOverlays = nullptr;

        // ---- Who draws the eyes ----
        const LONG kLive = 0, kThreaded = 1;
        volatile LONG g_mode = kLive;
        volatile LONG g_parked = 1;    // the eye thread is between eye frames, not drawing
        volatile LONG g_wantLive = 0;  // the eye thread asks for the eyes to go back
        volatile LONG g_needWait = 0;  // the live path waits for the poses before its next submit
        volatile LONG g_stop = 0;
        volatile LONG g_stuck = 0;     // the eye thread did not stop in time: no live drawing yet
        HANDLE g_thread = nullptr, g_wake = nullptr;
        IDirect3DDevice9* g_device = nullptr;
        unsigned g_fit = 0;            // frames in a row the eye thread could draw
        unsigned g_threadedFrames = 0; // game frames since the eye thread took over
        int g_videoCooldown = 0;       // game frames after a video
        bool g_fused = false;
        const unsigned kFitToStart = 15;  // half a second of live 3D play

        // ---- The spare target (stage 1) ----
        IDirect3DSurface9* g_spare = nullptr;
        IDirect3DDevice9* g_spareDevice = nullptr;
        UINT g_spareW = 0, g_spareH = 0;
        D3DFORMAT g_spareFormat = D3DFMT_UNKNOWN;
        bool g_spareFailed = false;

        // ---- Stats, logged every 10 s ----
        LARGE_INTEGER g_freq = {}, g_statsStart = {};
        unsigned g_sFrames = 0, g_sReplayed = 0, g_sSkipVideo = 0, g_sSkipEmpty = 0, g_sSkipOverflow = 0;
        double g_sDraws = 0, g_sModelDraws = 0, g_sVerts = 0, g_sRecordMs = 0, g_sReplayMs = 0, g_sReplayMax = 0;

        // The eye thread's (logged by it).
        LARGE_INTEGER g_eStart = {};
        unsigned g_eFrames = 0, g_eFresh = 0, g_eNoFrame = 0;
        double g_eWait = 0, g_eDraw = 0, g_eDrawMax = 0, g_eSubmit = 0;

        // ---- The idle probe: the first frame-limiter call after each Present ----
        typedef DWORD(WINAPI* TimeGetTimeFn)();
        TimeGetTimeFn g_realTimeGetTime = nullptr;
        const uintptr_t kTimeGetTimeIat = 0x6E3608;  // DINO.exe import slot
        const uintptr_t kIdleCallSite = 0x40324D;    // call [0x6E3608] in the frame limiter
        const uintptr_t kIdleReturn = kIdleCallSite + 6;
        const uintptr_t kNextTick = 0x672A9C;        // the limiter's next tick (timeGetTime ms)
        volatile bool g_waitOpen = false;
        LARGE_INTEGER g_presentAt = {};
        DWORD g_presentThread = 0;
        unsigned g_iWaits = 0, g_iSameThread = 0;
        double g_iUntilSum = 0, g_iUntilMin = 1e9, g_iUntilMax = -1e9, g_iAfterPresentSum = 0;

        void StartClock()
        {
            if (!g_freq.QuadPart)
            {
                QueryPerformanceFrequency(&g_freq);
                QueryPerformanceCounter(&g_statsStart);
            }
        }

        double Ms(const LARGE_INTEGER& a, const LARGE_INTEGER& b)
        {
            StartClock();
            return (b.QuadPart - a.QuadPart) * 1000.0 / g_freq.QuadPart;
        }

        // A new entry in the recording with the device's state now; null when it cannot be kept.
        Rec* Begin(IDirect3DDevice9* device)
        {
            if (!g_drawThread)
                g_drawThread = GetCurrentThreadId();
            if (GetCurrentThreadId() != g_drawThread)
            {
                ++g_otherThread;
                return nullptr;
            }
            Recording& w = *g_w;
            if (w.overflow || w.recs.size() >= kMaxRecs)
            {
                w.overflow = true;
                return nullptr;
            }
            w.recs.emplace_back();
            Rec& r = w.recs.back();
            memset(&r, 0, sizeof(r));
            Capture(device, r.st);
            r.check = -1;
            // The check frame: every 4th draw's whole state, up to kMaxChecks.
            if (w.checked && (w.recs.size() - 1) % 4 == 0 && (int)w.checks.size() < kMaxChecks)
            {
                w.checks.emplace_back();
                Snap(device, w.checks.back());
                r.check = (int)w.checks.size() - 1;
            }
            r.ctx.frameActive = HeadCameraFrameActive();
            r.ctx.sceneLive = DepthRecoverLive();
            r.ctx.pullBack = HeadCameraPullBack();
            return &r;
        }

        // A recording drawn into target from this thread's poses; the device's state is put back.
        // state / restore: the check's tallies (null: no check).
        void DrawRecording(IDirect3DDevice9* device, Recording& rec, IDirect3DSurface9* target, unsigned w, unsigned h,
                           unsigned flags, Tally* state, Tally* restore)
        {
            IDirect3DSurface9* depth = VrEyeDepth();
            static Broad s_before, s_after, s_now;  // one drawing thread at a time (stage 1 or 2)
            if (restore)
                Snap(device, s_before);
            // Save what is touched (and what DrawPrimitiveUP clears: stream 0, the indices).
            DrawState saved;
            Capture(device, saved);
            IDirect3DSurface9* oldRt = nullptr;
            IDirect3DSurface9* oldDepth = nullptr;
            IDirect3DVertexBuffer9* oldVb = nullptr;
            IDirect3DIndexBuffer9* oldIb = nullptr;
            UINT oldVbOffset = 0, oldVbStride = 0;
            D3DVIEWPORT9 oldVp;
            RECT oldScissor = {};
            device->GetRenderTarget(0, &oldRt);
            device->GetDepthStencilSurface(&oldDepth);
            device->GetStreamSource(0, &oldVb, &oldVbOffset, &oldVbStride);
            device->GetIndices(&oldIb);
            device->GetViewport(&oldVp);
            device->GetScissorRect(&oldScissor);

            device->SetRenderTarget(0, target);  // the viewport becomes the whole target
            device->SetDepthStencilSurface(depth);
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
            device->Clear(0, nullptr, D3DCLEAR_TARGET | (depth ? D3DCLEAR_ZBUFFER : 0), D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
            VrUseHeadSnapshot(&rec.head);
            t_replaying = true;
            for (const Rec& r : rec.recs)
            {
                Apply(device, r.st);
                device->SetDepthStencilSurface(r.depth ? depth : nullptr);
                if (state && r.check >= 0)
                {
                    // The eye depth is bound at the replay only: the game thread records without it.
                    Broad& want = rec.checks[r.check];
                    want.depth = r.depth ? depth : nullptr;
                    Snap(device, s_now);
                    Diff(want, s_now, *state);
                }
                if (r.kind == 0)
                    g_drawEyes(device, r.ctx, r.view, r.type, r.prims, &rec.verts[r.first], w, h);
                else
                {
                    static std::vector<ModelVertex> s_model;
                    s_model.assign(rec.modelVerts.begin() + r.first, rec.modelVerts.begin() + r.first + r.count);
                    g_drawModel(device, r.ctx, r.modelTex, s_model, r.filter, r.alpha);
                }
            }
            g_drawOverlays(device, target, w, h, flags);
            t_replaying = false;
            VrUseHeadSnapshot(nullptr);

            // Restore.
            Apply(device, saved);
            Drop(saved);
            device->SetRenderTarget(0, oldRt);
            device->SetDepthStencilSurface(oldDepth);
            device->SetStreamSource(0, oldVb, oldVbOffset, oldVbStride);
            device->SetIndices(oldIb);
            device->SetViewport(&oldVp);
            device->SetScissorRect(&oldScissor);
            if (oldRt)
                oldRt->Release();
            if (oldDepth)
                oldDepth->Release();
            if (oldVb)
                oldVb->Release();
            if (oldIb)
                oldIb->Release();
            if (restore)
            {
                Snap(device, s_after);
                Diff(s_before, s_after, *restore);
            }
        }

        void LogCheck(const char* who, const Recording& rec, const Tally& state, const Tally& restore)
        {
            char a[640], b[640];
            state.Print(a, sizeof(a));
            restore.Print(b, sizeof(b));
            Log("hz90 check (%s, %u draws, %u checked): replay state %s%s; game state after the replay %s%s", who,
                (unsigned)rec.recs.size(), (unsigned)rec.checks.size(), state.total ? "differs: " : "matches", a,
                restore.total ? "changed: " : "restored", b);
        }

        // ---- Stage 1: the test replay into a spare target ----
        bool EnsureSpare(IDirect3DDevice9* device, UINT w, UINT h, D3DFORMAT format)
        {
            if (g_spareFailed)
                return false;
            if (g_spare && (g_spareDevice != device || g_spareW != w || g_spareH != h || g_spareFormat != format))
            {
                g_spare->Release();
                g_spare = nullptr;
            }
            if (g_spare)
                return true;
            const HRESULT hr = device->CreateRenderTarget(w, h, format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_spare, nullptr);
            if (FAILED(hr))
            {
                g_spare = nullptr;
                g_spareFailed = true;
                Log("hz90: could not create the test replay's target (%ux%u, 0x%08X); test replays off", w, h,
                    (unsigned)hr);
                return false;
            }
            g_spareDevice = device;
            g_spareW = w;
            g_spareH = h;
            g_spareFormat = format;
            Log("hz90: test replay target %ux%u (format %d), never submitted", w, h, (int)format);
            return true;
        }

        void LogStats()
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double s = Ms(g_statsStart, now) / 1000.0;
            if (s < 10.0)
                return;
            const double f = g_sFrames ? g_sFrames : 1;
            const double r = g_sReplayed ? g_sReplayed : 1;
            if (g_config.hz90 == 1)
                Log("hz90: %u frames over %.1f s (%.1f/s): %.0f draws + %.0f model batches, %.0fk vertices a frame; "
                    "recording %.2f ms a frame; test replay %.2f ms avg / %.2f max (CPU), %u replayed, skipped %u video / "
                    "%u empty / %u too big",
                    g_sFrames, s, g_sFrames / s, g_sDraws / f, g_sModelDraws / f, g_sVerts / f / 1000.0, g_sRecordMs / f,
                    g_sReplayMs / r, g_sReplayMax, g_sReplayed, g_sSkipVideo, g_sSkipEmpty, g_sSkipOverflow);
            else
                Log("hz90: %u game frames over %.1f s (%.1f/s), %u drawn by the eye thread: %.0f draws + %.0f model "
                    "batches, %.0fk vertices a frame; recording %.2f ms a frame",
                    g_sFrames, s, g_sFrames / s, g_sReplayed, g_sDraws / f, g_sModelDraws / f, g_sVerts / f / 1000.0,
                    g_sRecordMs / f);
            if (g_iWaits)
                Log("hz90: idle after Present: %u waits, %.1f ms avg until the game's next tick (min %.1f, max %.1f), "
                    "first idle call %.1f ms after Present, %u%% on the drawing thread",
                    g_iWaits, g_iUntilSum / g_iWaits, g_iUntilMin, g_iUntilMax, g_iAfterPresentSum / g_iWaits,
                    100u * g_iSameThread / g_iWaits);
            if (g_otherThread)
                Log("hz90: %u draws from another thread were not recorded", g_otherThread);
            g_sFrames = g_sReplayed = g_sSkipVideo = g_sSkipEmpty = g_sSkipOverflow = 0;
            g_sDraws = g_sModelDraws = g_sVerts = g_sRecordMs = g_sReplayMs = g_sReplayMax = 0;
            g_iWaits = g_iSameThread = 0;
            g_iUntilSum = g_iAfterPresentSum = 0;
            g_iUntilMin = 1e9;
            g_iUntilMax = -1e9;
            g_otherThread = 0;
            g_statsStart = now;
        }

        // The frame just recorded, counted.
        void CountFrame(const Recording& w)
        {
            ++g_sFrames;
            unsigned models = 0;
            for (const Rec& r : w.recs)
                models += r.kind == 1;
            g_sDraws += (double)(w.recs.size() - models);
            g_sModelDraws += models;
            g_sVerts += (double)(w.verts.size() + w.modelVerts.size());
            g_sRecordMs += w.recordMs;
        }

        // The game thread's recording becomes the newest complete one; a fresh one starts.
        void Publish()
        {
            VrHeadUsedSnapshot(&g_w->head);
            {
                BufLock lock;
                std::swap(g_w, g_c);
                g_c->serial = ++g_serial;
            }
            g_w->Clear();  // the one that was waiting, never taken (the eye thread only uses g_r)
        }

        // ---- Stage 2: the eye thread ----
        void EyeLogStats()
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            if (!g_eStart.QuadPart)
                g_eStart = now;
            const double s = Ms(g_eStart, now) / 1000.0;
            if (s < 10.0)
                return;
            const double n = g_eFrames ? g_eFrames : 1;
            Log("hz90 eye thread: %u eye frames over %.1f s (%.1f/s), %u new game frames (each shown %.1f times), %u "
                "waits with no frame; pose wait %.2f ms avg, drawing %.2f ms avg / %.2f max, submit %.2f ms avg",
                g_eFrames, s, g_eFrames / s, g_eFresh, g_eFresh ? (double)g_eFrames / g_eFresh : 0.0, g_eNoFrame,
                g_eWait / n, g_eDraw / n, g_eDrawMax, g_eSubmit / n);
            g_eFrames = g_eFresh = g_eNoFrame = 0;
            g_eWait = g_eDraw = g_eDrawMax = g_eSubmit = 0;
            g_eStart = now;
        }

        void Park()
        {
            InterlockedExchange(&g_parked, 1);
        }

        DWORD WINAPI EyeThread(LPVOID)
        {
            Log("hz90: eye thread %lu started", GetCurrentThreadId());
            int ring = 0;
            while (!g_stop)
            {
                if (g_mode != kThreaded || g_wantLive || SafetyVrBlocked())
                {
                    Park();
                    WaitForSingleObject(g_wake, 20);
                    continue;
                }
                InterlockedExchange(&g_parked, 0);
                if (g_mode != kThreaded)  // the eyes were taken back in between
                    continue;
                LARGE_INTEGER t0, t1, t2, t3;
                QueryPerformanceCounter(&t0);
                VrSubmitWait();  // this eye frame's poses; no locks held
                QueryPerformanceCounter(&t1);
                if (g_mode != kThreaded || g_stop)
                    continue;
                bool fresh = false;
                {
                    BufLock lock;
                    if (g_c->serial > g_r->serial)
                    {
                        std::swap(g_c, g_r);
                        fresh = true;
                    }
                }
                if (!g_r->serial || g_r->recs.empty())
                {
                    ++g_eNoFrame;
                    continue;
                }
                unsigned w = 0, h = 0;
                VrLockDevice();
                IDirect3DSurface9* target = VrEyeTargetAt(ring, &w, &h);
                ring = (ring + 1) % 3;
                if (!target)
                {
                    VrUnlockDevice();
                    Log("hz90: the eye thread has no eye target; the eyes go back to the game thread");
                    InterlockedExchange(&g_wantLive, 1);
                    continue;
                }
                static Tally s_state, s_restore;
                const bool check = fresh && g_r->checked;
                if (check)
                {
                    s_state = Tally();
                    s_restore = Tally();
                }
                Activity("hz90 eye frame: draw");
                DrawRecording(g_device, *g_r, target, w, h, kReplayMirror | (fresh ? kReplayShot : 0),
                              check ? &s_state : nullptr, check ? &s_restore : nullptr);
                Activity(nullptr);
                VrUnlockDevice();
                QueryPerformanceCounter(&t2);
                VrSubmitEye(target);  // outside the device lock, as the live path submits
                QueryPerformanceCounter(&t3);
                if (check)
                    LogCheck("eye thread", *g_r, s_state, s_restore);
                ++g_eFrames;
                g_eFresh += fresh;
                g_eWait += Ms(t0, t1);
                const double d = Ms(t1, t2);
                g_eDraw += d;
                g_eDrawMax = d > g_eDrawMax ? d : g_eDrawMax;
                g_eSubmit += Ms(t2, t3);
                EyeLogStats();
            }
            Park();
            return 0;
        }

        bool GoThreaded(IDirect3DDevice9* device)
        {
            g_device = device;
            if (!g_thread)
            {
                g_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
                g_thread = g_wake ? CreateThread(nullptr, 0, EyeThread, nullptr, 0, nullptr) : nullptr;
                if (!g_thread)
                {
                    Log("hz90: could not start the eye thread; 90 Hz off");
                    g_fused = true;
                    return false;
                }
                SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);
            }
            InterlockedExchange(&g_wantLive, 0);
            InterlockedExchange(&g_mode, kThreaded);
            SetEvent(g_wake);
            g_threadedFrames = 0;
            DCVR_LOG_FIRST(40, "hz90: the eye thread draws the eyes (live 3D play, %u frames in a row)", g_fit);
            return true;
        }

        // Fit for the eye thread: a published 3D frame, no video lately, nothing failed.
        bool Fits(const Recording& w)
        {
            return !g_fused && g_config.hz90 >= 2 && !g_config.vrEyeFrames && VrSubmitReady() && !SafetyVrBlocked() &&
                   w.scene && !w.video && !w.overflow && !w.recs.empty() && g_videoCooldown == 0 && !g_wantLive;
        }

        const char* WhyNot(const Recording& w)
        {
            if (g_wantLive)
                return "the eye thread asked";
            if (SafetyVrBlocked())
                return "VR stopped by the safety fuse";
            if (w.video || g_videoCooldown)
                return "a video";
            if (w.overflow)
                return "a frame too big to record";
            if (w.recs.empty())
                return "a frame with nothing drawn";
            if (!w.scene)
                return "no 3D scene (menu or 2D screen)";
            return "switched off";
        }
    }

    bool ReplayRecording()
    {
        return g_config.hz90 >= 1 && !g_config.vrEyeFrames && !t_replaying;
    }

    bool ReplayThreaded()
    {
        return g_mode == kThreaded || (g_stuck && !g_parked);
    }

    void ReplaySetDrawers(ReplayEyesFn eyes, ReplayModelFn model, ReplayOverlayFn overlays)
    {
        g_drawEyes = eyes;
        g_drawModel = model;
        g_drawOverlays = overlays;
    }

    void ReplayRecordEyes(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                          const void* data, float depthPull, bool ui, bool depth)
    {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        UINT count = 0;
        switch (type)
        {
        case D3DPT_TRIANGLELIST: count = prims * 3; break;
        case D3DPT_TRIANGLESTRIP:
        case D3DPT_TRIANGLEFAN: count = prims + 2; break;
        case D3DPT_LINELIST: count = prims * 2; break;
        case D3DPT_LINESTRIP: count = prims + 1; break;
        default: count = prims; break;
        }
        Recording& w = *g_w;
        if (w.verts.size() + count > kMaxVerts)
        {
            w.overflow = true;
            return;
        }
        Rec* r = Begin(device);
        if (!r)
            return;
        r->kind = 0;
        r->view = view;
        r->type = type;
        r->prims = prims;
        r->first = (UINT)w.verts.size();
        r->count = count;
        r->ctx.depthPull = depthPull;
        r->ctx.ui = ui;
        r->depth = depth;
        const TlV* v = (const TlV*)data;
        w.verts.insert(w.verts.end(), v, v + count);
        if (!w.scene)
            for (UINT i = 0; i < count && !w.scene; ++i)
                w.scene = HasDepth(v[i].rhw);
        QueryPerformanceCounter(&t1);
        w.recordMs += Ms(t0, t1);
    }

    void ReplayRecordModel(IDirect3DDevice9* device, IDirect3DTexture9* tex, const std::vector<ModelVertex>& verts,
                           int filter, bool alphaTest, bool depth)
    {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        Recording& w = *g_w;
        if (w.modelVerts.size() + verts.size() > kMaxModelVerts)
        {
            w.overflow = true;
            return;
        }
        Rec* r = Begin(device);
        if (!r)
            return;
        r->kind = 1;
        r->first = (UINT)w.modelVerts.size();
        r->count = (UINT)verts.size();
        r->modelTex = tex;
        if (tex)
            tex->AddRef();
        r->filter = filter;
        r->alpha = alphaTest;
        r->depth = depth;
        w.modelVerts.insert(w.modelVerts.end(), verts.begin(), verts.end());
        QueryPerformanceCounter(&t1);
        w.recordMs += Ms(t0, t1);
    }

    void ReplayNoteVideo()
    {
        g_w->video = true;
        g_videoCooldown = 30;  // a second of the live path after the last video frame
    }

    void ReplayNotePresent()
    {
        if (!g_realTimeGetTime)
            return;
        QueryPerformanceCounter(&g_presentAt);
        g_presentThread = GetCurrentThreadId();
        g_waitOpen = true;
    }

    void ReplayEndFrame(IDirect3DDevice9* device, unsigned w, unsigned h, D3DFORMAT format)
    {
        if (g_config.hz90 < 1 || g_config.vrEyeFrames || !g_drawEyes)
        {
            if (!g_w->recs.empty())
                g_w->Clear();
            return;
        }
        StartClock();
        g_drawThread = GetCurrentThreadId();
        Recording& rec = *g_w;
        CountFrame(rec);
        if (g_videoCooldown > 0 && !rec.video)
            --g_videoCooldown;
        if (g_config.hz90 == 1)
        {
            // Stage 1: the frame again, into the spare target, never submitted.
            static Tally s_state, s_restore;
            const bool check = rec.checked;
            if (check)
            {
                s_state = Tally();
                s_restore = Tally();
            }
            if (rec.video)
                ++g_sSkipVideo;
            else if (rec.overflow)
                ++g_sSkipOverflow;
            else if (rec.recs.empty() || !w || !h)
                ++g_sSkipEmpty;
            else if (EnsureSpare(device, w, h, format))
            {
                LARGE_INTEGER t0, t1;
                QueryPerformanceCounter(&t0);
                VrHeadUsedSnapshot(&rec.head);
                Activity("hz90 test replay");
                DrawRecording(device, rec, g_spare, w, h, 0, check ? &s_state : nullptr, check ? &s_restore : nullptr);
                Activity(nullptr);
                QueryPerformanceCounter(&t1);
                const double ms = Ms(t0, t1);
                g_sReplayMs += ms;
                g_sReplayMax = ms > g_sReplayMax ? ms : g_sReplayMax;
                ++g_sReplayed;
                if (check)
                    LogCheck("test replay", rec, s_state, s_restore);
            }
            rec.Clear();
        }
        else
        {
            // Stage 2, live: the frame is published; after half a second of live 3D play the eye
            // thread takes the eyes.
            g_fit = Fits(rec) ? g_fit + 1 : 0;
            Publish();
            if (g_fit >= kFitToStart && g_drawOverlays)
                GoThreaded(device);
        }
        ++g_frameNo;
        g_w->checked = g_frameNo % kCheckEvery == kCheckEvery / 2;
        LogStats();
    }

    void ReplayPublish(IDirect3DDevice9* device)
    {
        StartClock();
        g_drawThread = GetCurrentThreadId();
        g_device = device;
        Recording& rec = *g_w;
        CountFrame(rec);
        ++g_sReplayed;
        if (g_videoCooldown > 0 && !rec.video)
            --g_videoCooldown;
        const bool fits = Fits(rec);
        const char* why = fits ? nullptr : WhyNot(rec);
        ++g_threadedFrames;
        if (fits && g_config.hz90SwitchTest > 0 && g_threadedFrames >= (unsigned)g_config.hz90SwitchTest)
            why = "switch test";
        // Step 192 (user test after step 133: a stutter killing a dinosaur): any one frame that did not fit handed
        // the eyes back (up to 300 ms waiting for the eye thread, then 15 good frames to take them again). A short
        // run of unfit frames (empty, no 3D scene, too big: up to 10, a third of a second) now keeps the last good
        // frame on the eye thread; a video, the fuse, the eye thread asking or the switch test still hand back.
        static int s_unfit = 0;
        const bool hard = !fits && (g_wantLive || SafetyVrBlocked() || rec.video || g_videoCooldown || g_fused);
        if (fits)
            s_unfit = 0;
        else if (!hard && why && strcmp(why, "switch test") != 0 && ++s_unfit <= 10)
        {
            DCVR_LOG_FIRST(40, "hz90: a frame did not fit (%s) -- the last good frame kept (%d in a row)", why, s_unfit);
            why = nullptr;
        }
        if (fits)
            Publish();
        else
            rec.Clear();  // not shown: the eye thread keeps the last good frame until the eyes are back
        if (why)
        {
            s_unfit = 0;
            g_fit = 0;
            ReplayGoLive(why);
        }
        ++g_frameNo;
        g_w->checked = g_frameNo % kCheckEvery == kCheckEvery / 2;
        LogStats();
    }

    bool ReplayGoLive(const char* why)
    {
        if (g_mode != kThreaded && !g_stuck)
            return true;
        InterlockedExchange(&g_mode, kLive);
        if (g_wake)
            SetEvent(g_wake);
        for (int i = 0; i < 300 && !g_parked; ++i)
            Sleep(1);
        InterlockedExchange(&g_needWait, 1);
        if (!g_parked)
        {
            if (!g_stuck)
                Log("hz90: the eye thread did not stop within 300 ms (%s); 90 Hz off for this session", why);
            InterlockedExchange(&g_stuck, 1);
            g_fused = true;
            return false;
        }
        InterlockedExchange(&g_stuck, 0);
        DCVR_LOG_FIRST(40, "hz90: the eyes are back on the game thread (%s)", why);
        return true;
    }

    bool ReplayTakeNeedWait()
    {
        return InterlockedExchange(&g_needWait, 0) != 0;
    }

    void ReplayRelease()
    {
        ReplayGoLive("device reset");
        for (Recording& r : g_buf)
        {
            r.Clear();
            r.serial = 0;
        }
        g_fit = 0;
        if (g_spare)
            g_spare->Release();
        g_spare = nullptr;
        g_spareDevice = nullptr;
    }

    void ReplayStop()
    {
        ReplayGoLive("device released");
        if (g_thread)
        {
            InterlockedExchange(&g_stop, 1);
            if (g_wake)
                SetEvent(g_wake);
            if (WaitForSingleObject(g_thread, 1000) != WAIT_OBJECT_0)
                Log("hz90: the eye thread did not end within 1 s");
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
        for (Recording& r : g_buf)
            r.Clear();
    }

    namespace
    {
        DWORD WINAPI TimeGetTimeProbe()
        {
            const DWORD t = g_realTimeGetTime();
            if ((uintptr_t)_ReturnAddress() == kIdleReturn && g_waitOpen)
            {
                g_waitOpen = false;
                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                const double until = (double)(LONG)(*(const DWORD*)kNextTick - t);
                g_iUntilSum += until;
                g_iUntilMin = until < g_iUntilMin ? until : g_iUntilMin;
                g_iUntilMax = until > g_iUntilMax ? until : g_iUntilMax;
                g_iAfterPresentSum += Ms(g_presentAt, now);
                if (GetCurrentThreadId() == g_presentThread)
                    ++g_iSameThread;
                ++g_iWaits;
            }
            return t;
        }
    }

    void ReplayInstallIdleProbe()
    {
        if (g_realTimeGetTime || !g_game.knownBuild || g_config.hz90 != 1 || g_config.vrEyeFrames)
            return;
        static const uint8_t kExpect[6] = {0xFF, 0x15, 0x08, 0x36, 0x6E, 0x00};
        if (memcmp((const void*)kIdleCallSite, kExpect, sizeof(kExpect)) != 0)
        {
            Log("hz90: signature mismatch at 0x%08X, idle probe not installed", (unsigned)kIdleCallSite);
            return;
        }
        void** slot = (void**)kTimeGetTimeIat;
        DWORD old;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
            return;
        g_realTimeGetTime = (TimeGetTimeFn)*slot;
        *slot = (void*)&TimeGetTimeProbe;
        VirtualProtect(slot, sizeof(void*), old, &old);
        StartClock();
        Log("hz90: idle probe on DINO.exe timeGetTime import (measures only)");
    }
}
