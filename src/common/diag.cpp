#include "diag.h"
#include "log.h"
#include "../re/capture.h"

#include <windows.h>

namespace dcvr
{
    namespace
    {
        const unsigned kFrames = 600;  // ~10 s at 60 Hz presents
        DiagFrame g_ring[kFrames];
        unsigned g_next = 0, g_count = 0;
        CRITICAL_SECTION g_lock;
        bool g_lockReady = false;

        // Scene build reported since the last frame (scene thread -> present thread).
        volatile float g_sceneMs = 0.0f;
        volatile bool g_sceneCut = false, g_sceneCutscene = false;
        volatile bool g_captureRequest = false;

        void Lock()
        {
            if (!g_lockReady)
            {
                InitializeCriticalSection(&g_lock);
                g_lockReady = true;
            }
            EnterCriticalSection(&g_lock);
        }
    }

    void DiagSceneBuild(float ms, bool cut, bool cutscene)
    {
        if (ms > g_sceneMs)
            g_sceneMs = ms;
        if (cut)
            g_sceneCut = true;
        g_sceneCutscene = cutscene;
        // A slow build, logged even without a capture (the pause at camera cuts).
        if (ms > 25.0f)
            DCVR_LOG_FIRST(200, "diag: slow scene build %.1f ms%s", ms, cut ? " (camera cut)" : "");
    }

    float DiagPeekSceneMs()
    {
        return g_sceneMs;
    }

    void DiagPushFrame(const DiagFrame& in)
    {
        DiagFrame f = in;
        f.sceneMs = g_sceneMs;
        f.cameraCut = g_sceneCut;
        f.cutscene = g_sceneCutscene;
        g_sceneMs = 0.0f;
        g_sceneCut = false;
        Lock();
        g_ring[g_next] = f;
        g_next = (g_next + 1) % kFrames;
        if (g_count < kFrames)
            ++g_count;
        LeaveCriticalSection(&g_lock);
    }

    void DiagRequestCapture()
    {
        g_captureRequest = true;
        Log("diag: capture requested from the controllers");
    }

    bool DiagTakeCaptureRequest()
    {
        const bool r = g_captureRequest;
        g_captureRequest = false;
        return r;
    }

    void DiagDumpTimeline()
    {
        if (!CaptureActive())
            return;
        Lock();
        CaptureLine("=== timeline: last %u frames, oldest first (frame ms | scene build ms | draws prims | "
                    "textures created/updated | flags: C = camera cut, S = cutscene hand-over)",
                    g_count);
        const unsigned start = (g_next + kFrames - g_count) % kFrames;
        for (unsigned i = 0; i < g_count; ++i)
        {
            const DiagFrame& f = g_ring[(start + i) % kFrames];
            CaptureLine("t-%03u %6.1f | %5.1f | %4u %5u | %u/%u %s%s", g_count - i, f.frameMs, f.sceneMs, f.draws,
                        f.prims, f.texCreates, f.texUpdates, f.cameraCut ? "C" : "", f.cutscene ? "S" : "");
        }
        LeaveCriticalSection(&g_lock);
    }
}
