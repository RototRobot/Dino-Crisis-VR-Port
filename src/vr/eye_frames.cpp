#include "eye_frames.h"
#include "stereo.h"
#include "vr_submit.h"
#include "../common/log.h"
#include "../common/watchdog.h"
#include "../re/game_image.h"

#include <windows.h>
#include <intrin.h>
#include <cstring>
#include <vector>

namespace dcvr
{
    namespace
    {
        const UINT kStride = 32;  // D3DTLVERTEX, FVF 0x1C4

        struct Batch
        {
            D3DPRIMITIVETYPE type;
            UINT prims;
            UINT first;  // vertex index into Frame::verts
            UINT count;
            GteView view;
            IDirect3DBaseTexture9* tex;  // referenced
            int state;                   // index into Frame::states
        };

        struct Frame
        {
            std::vector<uint8_t> verts;
            std::vector<Batch> batches;
            std::vector<IDirect3DStateBlock9*> states;  // referenced

            void Clear()
            {
                for (Batch& b : batches)
                {
                    if (b.tex)
                        b.tex->Release();
                }
                for (IDirect3DStateBlock9* s : states)
                    s->Release();
                verts.clear();
                batches.clear();
                states.clear();
            }
        };

        IDirect3DDevice9* g_device = nullptr;
        Frame g_frames[2];
        int g_recording = 0;       // the other one is the last complete frame
        bool g_haveComplete = false;
        bool g_dirty = true;
        bool g_rendering = false;

        IDirect3DStateBlock9* g_saved = nullptr;  // the game's state around an eye frame

        // Recordings are written by the game thread and GOG's video thread.
        CRITICAL_SECTION g_lock;
        bool g_lockReady = false;

        struct Lock
        {
            Lock() { EnterCriticalSection(&g_lock); }
            ~Lock() { LeaveCriticalSection(&g_lock); }
        };

        double g_renderMsSum = 0, g_renderMsMax = 0, g_waitMsSum = 0;
        unsigned g_skippedForTick = 0;

        // Idle-loop (headset-rate) eye frames only while a live 3D scene is
        // up. Menus, warnings and videos use one eye frame per game frame, at
        // its start: the step-11 path, which played the intro video, where the
        // idle-loop frames lost the GPU as the video began (step 13).
        LARGE_INTEGER g_lastSceneDraw = {};

        LARGE_INTEGER g_freq = {};
        LARGE_INTEGER g_lastEye = {};
        unsigned g_eyeFrames = 0, g_gameFrames = 0, g_fallbackFrames = 0;
        LARGE_INTEGER g_statsStart = {};

        double MsSince(const LARGE_INTEGER& t)
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            if (!g_freq.QuadPart)
                QueryPerformanceFrequency(&g_freq);
            return (now.QuadPart - t.QuadPart) * 1000.0 / g_freq.QuadPart;
        }

        UINT VertexCount(D3DPRIMITIVETYPE t, UINT prims)
        {
            switch (t)
            {
            case D3DPT_TRIANGLELIST: return prims * 3;
            case D3DPT_TRIANGLESTRIP:
            case D3DPT_TRIANGLEFAN: return prims + 2;
            case D3DPT_LINELIST: return prims * 2;
            case D3DPT_LINESTRIP: return prims + 1;
            default: return prims;
            }
        }

        // Renders the last complete game frame into the next eye target and
        // submits it. Borrows the device state and restores it.
        void RenderAndSubmit(bool fallback)
        {
            if (!g_device || !g_haveComplete || g_rendering || !StereoVr())
                return;
            g_rendering = true;

            LARGE_INTEGER t0, t1, t2;
            QueryPerformanceCounter(&t0);
            Activity("eye frame: WaitGetPoses");
            VrSubmitWait();  // the pose this frame is rendered with (no locks held)
            QueryPerformanceCounter(&t1);

            Lock lock;
            VrLockDevice();
            const Frame& f = g_frames[1 - g_recording];
            unsigned w = 0, h = 0;
            IDirect3DSurface9* eye = VrNextEyeTarget(&w, &h);
            if (eye)
            {
                Activity("eye frame: render");
                if (!g_saved)
                    g_device->CreateStateBlock(D3DSBT_ALL, &g_saved);
                if (g_saved)
                    g_saved->Capture();
                IDirect3DSurface9* oldRt = nullptr;
                g_device->GetRenderTarget(0, &oldRt);

                g_device->SetRenderTarget(0, eye);
                g_device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
                g_device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);

                const bool plain = VrSubmitMode() == 4;  // diagnosis: no textures / pixel shader
                const D3DVIEWPORT9 vp = {0, 0, w, h, 0.0f, 1.0f};
                int current = -1;
                for (const Batch& b : f.batches)
                {
                    if (b.state != current)
                    {
                        f.states[b.state]->Apply();
                        current = b.state;
                        if (plain)
                            g_device->SetPixelShader(nullptr);
                    }
                    g_device->SetViewport(&vp);  // the state block carries GOG's viewport
                    g_device->SetTexture(0, plain ? nullptr : b.tex);
                    g_device->SetFVF(0x1C4);
                    StereoDrawEyes(g_device, b.view, b.type, b.prims, &f.verts[b.first * kStride], kStride, w, h);
                }

                g_device->SetRenderTarget(0, oldRt);
                if (g_saved)
                    g_saved->Apply();
                if (oldRt)
                    oldRt->Release();

                Activity(nullptr);
                VrSubmitEye(eye);
            }
            VrUnlockDevice();
            Activity(nullptr);

            QueryPerformanceCounter(&t2);
            const double renderMs = (t2.QuadPart - t1.QuadPart) * 1000.0 / g_freq.QuadPart;
            g_renderMsSum += renderMs;
            g_renderMsMax = renderMs > g_renderMsMax ? renderMs : g_renderMsMax;
            g_waitMsSum += (t1.QuadPart - t0.QuadPart) * 1000.0 / g_freq.QuadPart;
            QueryPerformanceCounter(&g_lastEye);
            ++g_eyeFrames;
            if (fallback)
                ++g_fallbackFrames;
            if (MsSince(g_statsStart) >= 10000.0)
            {
                const double s = MsSince(g_statsStart) / 1000.0;
                Log("eye frames: %.1f/s (game %.1f/s, %u from the frame-start fallback) over %.1f s; "
                    "render+submit %.2f ms avg / %.2f max, pose wait %.2f ms avg, %u skipped for the game's tick",
                    g_eyeFrames / s, g_gameFrames / s, g_fallbackFrames, s,
                    g_eyeFrames ? g_renderMsSum / g_eyeFrames : 0.0, g_renderMsMax,
                    g_eyeFrames ? g_waitMsSum / g_eyeFrames : 0.0, g_skippedForTick);
                g_eyeFrames = g_gameFrames = g_fallbackFrames = g_skippedForTick = 0;
                g_renderMsSum = g_renderMsMax = g_waitMsSum = 0;
                QueryPerformanceCounter(&g_statsStart);
            }
            g_rendering = false;
        }

        bool SceneRecent()
        {
            return g_lastSceneDraw.QuadPart && MsSince(g_lastSceneDraw) < 500.0;
        }

        const uintptr_t kNextTick = 0x672A9C;  // the frame limiter's next tick (timeGetTime ms)
        const double kEyeFrameCostMs = 3.0;    // render + submit, measured ~1-2 ms; margin

        // The game idles here between frames (busy loop around timeGetTime).
        // `now` is the time the game just read.
        void Idle(DWORD now)
        {
            if (!g_haveComplete || g_rendering || !SceneRecent())
                return;
            // WaitGetPoses paces the frames; this keeps the busy loop from
            // calling into it again straight after a submit.
            if (MsSince(g_lastEye) < 6.0)
                return;
            // Only if the wait for the compositor plus the render fit before
            // the game's next tick; otherwise let the game run its frame.
            const DWORD next = *(const DWORD*)kNextTick;
            const double untilTick = (double)(LONG)(next - now);
            const double untilVsync = VrFrameTimeRemainingMs();
            if (untilTick < untilVsync + kEyeFrameCostMs)
            {
                ++g_skippedForTick;
                return;
            }
            RenderAndSubmit(false);
        }

        typedef DWORD(WINAPI* TimeGetTimeFn)();
        TimeGetTimeFn g_realTimeGetTime = nullptr;
        const uintptr_t kTimeGetTimeIat = 0x6E3608;   // DINO.exe import slot
        const uintptr_t kIdleCallSite = 0x40324D;     // call [0x6E3608] in the frame limiter
        const uintptr_t kIdleReturn = kIdleCallSite + 6;

        DWORD WINAPI TimeGetTimeHook()
        {
            const DWORD t = g_realTimeGetTime();
            if ((uintptr_t)_ReturnAddress() == kIdleReturn)
                Idle(t);
            return t;
        }
    }

    void EyeFramesSetDevice(IDirect3DDevice9* device)
    {
        if (!g_lockReady)
        {
            InitializeCriticalSection(&g_lock);
            g_lockReady = true;
        }
        g_device = device;
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_statsStart);
    }

    void EyeFramesStateDirty()
    {
        g_dirty = true;
    }

    void EyeFramesRecord(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                         const void* data, UINT stride)
    {
        if (stride != kStride || !data || !g_lockReady)
            return;
        Lock lock;
        static DWORD s_lastTid = 0;
        if (GetCurrentThreadId() != s_lastTid)
        {
            s_lastTid = GetCurrentThreadId();
            DCVR_LOG_FIRST(20, "eye frames: now recording from thread %lu", s_lastTid);
        }
        Frame& f = g_frames[g_recording];
        if (g_dirty || f.states.empty())
        {
            IDirect3DStateBlock9* sb = nullptr;
            if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb)
                return;
            f.states.push_back(sb);
            g_dirty = false;
        }
        const UINT count = VertexCount(type, prims);
        Batch b;
        b.type = type;
        b.prims = prims;
        b.first = (UINT)(f.verts.size() / kStride);
        b.count = count;
        b.view = view;
        b.tex = nullptr;
        device->GetTexture(0, &b.tex);
        b.state = (int)f.states.size() - 1;
        const uint8_t* p = (const uint8_t*)data;
        f.verts.insert(f.verts.end(), p, p + count * kStride);
        f.batches.push_back(b);

        if (view.live)
        {
            const float* v = (const float*)data;
            for (UINT i = 0; i < count; ++i, v += 8)
            {
                if (HasDepth(v[3]))
                {
                    VrNoteSceneDraw();
                    QueryPerformanceCounter(&g_lastSceneDraw);
                    break;
                }
            }
        }
    }

    void EyeFramesEndFrame(IDirect3DDevice9* device)
    {
        // Called from the game's Present: only swaps the recordings (no GPU
        // work here -- submitting inside Present lost the GPU, steps 5-9).
        g_device = device;
        if (!g_lockReady)
            return;
        Lock lock;
        Frame& rec = g_frames[g_recording];
        if (rec.batches.empty())
            return;  // nothing drawn this frame: keep showing the last one
        ++g_gameFrames;
        g_recording = 1 - g_recording;
        g_frames[g_recording].Clear();
        g_haveComplete = true;
        g_dirty = true;
    }

    void EyeFramesFrameStart(IDirect3DDevice9* device)
    {
        // Menus and videos: one eye frame per game frame, here. In a 3D scene
        // the idle loop makes them; this only covers it stalling (loading).
        g_device = device;
        if (!SceneRecent() || MsSince(g_lastEye) > 50.0)
            RenderAndSubmit(true);
    }

    void EyeFramesInstallIdleHook()
    {
        if (g_realTimeGetTime || !g_game.knownBuild)
            return;
        static const uint8_t kExpect[6] = {0xFF, 0x15, 0x08, 0x36, 0x6E, 0x00};
        if (memcmp((const void*)kIdleCallSite, kExpect, sizeof(kExpect)) != 0)
        {
            Log("eye frames: signature mismatch at 0x%08X, idle hook not installed (frames only at game "
                "frame starts)", (unsigned)kIdleCallSite);
            return;
        }
        void** slot = (void**)kTimeGetTimeIat;
        DWORD old;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
            return;
        g_realTimeGetTime = (TimeGetTimeFn)*slot;
        *slot = (void*)&TimeGetTimeHook;
        VirtualProtect(slot, sizeof(void*), old, &old);
        Log("eye frames: idle hook on DINO.exe timeGetTime import (0x%08X -> %p)", (unsigned)kTimeGetTimeIat,
            (void*)g_realTimeGetTime);
    }

    void EyeFramesRelease()
    {
        if (!g_lockReady)
            return;
        Lock lock;
        g_frames[0].Clear();
        g_frames[1].Clear();
        g_haveComplete = false;
        if (g_saved)
            g_saved->Release();
        g_saved = nullptr;
    }
}
