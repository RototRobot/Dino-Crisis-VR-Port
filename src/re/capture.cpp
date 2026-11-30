#include "../vr/state_watch.h"
#include "capture.h"
#include "game_image.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/diag.h"
#include "../vr/screenshot.h"

#include <d3d9.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace dcvr
{
    namespace
    {
        FILE* g_capture = nullptr;
        void (*g_stateWriter)() = nullptr;
        unsigned g_captureFrame = 0;
        bool g_keyWasDown = false;

        // Deep enough to get above the GPU-emulation layer (OT walker at
        // 0x5F2E40 -> per-packet handler -> poly submit) into game code.
        const int kSiteDepth = 5;

        struct Site
        {
            uintptr_t rets[kSiteDepth];
            uint64_t draws;
            uint64_t prims;
        };
        std::unordered_map<uint64_t, Site>* g_sites = nullptr;

        uint64_t SiteKey(const uintptr_t* r, int n)
        {
            uint64_t k = 1469598103934665603ull;
            for (int i = 0; i < kSiteDepth; ++i)
                k = (k ^ (i < n ? r[i] : 0)) * 1099511628211ull;
            return k;
        }
    }

    bool CaptureActive()
    {
        return g_capture != nullptr;
    }

    void CaptureOnPresent(unsigned frame)
    {
        // The capture runs on while its screenshot burst does (step 59), so every
        // screenshot has the draw data of its frame ("=== screenshot shotN" marks).
        // ... but at most 60 Presents: with no eye frames (a video the mod does not
        // draw) the burst would never finish and the file would grow forever.
        static unsigned s_presentsOpen = 0;
        if (g_capture && ScreenshotBurstActive() && ++s_presentsOpen <= 60)
        {
            fprintf(g_capture, "=== Present (frame %u)\n", frame);
            return;
        }
        if (g_capture && ScreenshotBurstActive())
        {
            ScreenshotBurstCancel();
            fprintf(g_capture, "=== screenshot burst cancelled: no eye frames in 60 Presents\n");
        }
        s_presentsOpen = 0;
        if (g_capture)
        {
            fprintf(g_capture, "=== end of capture %u (Present, frame %u)\n", g_captureFrame, frame);
            fclose(g_capture);
            g_capture = nullptr;
            Log("capture: %u written", g_captureFrame);
        }

        bool down = (GetAsyncKeyState(g_config.captureKey) & 0x8000) != 0;
        bool keyEdge = (down && !g_keyWasDown) || DiagTakeCaptureRequest();
        g_keyWasDown = down;

        unsigned next = frame + 1;
        if (keyEdge || (g_config.captureFrame > 0 && next == (unsigned)g_config.captureFrame))
        {
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s\\dcvr_capture_%u.txt", g_dllDir, next);
            g_capture = fopen(path, "w");
            g_captureFrame = next;
            StateWatchEvent("capture %u", next);
            if (g_capture)
            {
                fprintf(g_capture,
                        "dcvr frame capture, frame %u (%s)\n"
                        "Columns: call | args | caller = GOG ddraw code that called D3D9 | "
                        "game = return addresses into DINO.exe found on the stack, nearest first "
                        "(-> callee for direct calls)\n\n",
                        next, keyEdge ? "capture key" : "capture_frame");
                Log("capture: recording frame %u to %s", next, path);
                // Bug-report context first (step 53): mod state and the recent
                // frame timeline, then the frame's calls.
                if (g_stateWriter)
                    g_stateWriter();
                ScreenshotBurstStart(next);
                DiagDumpTimeline();
                fprintf(g_capture, "=== frame %u calls (\"vr:\" lines = what the mod did with the draw above)\n", next);
            }
            else
            {
                Log("capture: could not open %s", path);
            }
        }
    }

    void CaptureSetStateWriter(void (*writer)())
    {
        g_stateWriter = writer;
    }

    void CaptureLine(const char* fmt, ...)
    {
        if (!g_capture)
            return;
        va_list args;
        va_start(args, fmt);
        vfprintf(g_capture, fmt, args);
        va_end(args);
        fputc('\n', g_capture);
    }

    void CaptureVertices(const uint8_t* data, UINT bytes, UINT stride, DWORD fvf, UINT count)
    {
        if (!g_capture || !data || stride == 0)
            return;
        UINT shown = std::min<UINT>(count, (UINT)g_config.captureVerts);
        for (UINT v = 0; v < shown && (v + 1) * stride <= bytes; ++v)
        {
            const uint8_t* p = data + v * stride;
            char line[512];
            int len = snprintf(line, sizeof(line), "      v%u:", v);
            auto put = [&](const char* f, ...) {
                va_list a;
                va_start(a, f);
                len += vsnprintf(line + len, sizeof(line) - len, f, a);
                va_end(a);
            };
            if (fvf)
            {
                const float* f = (const float*)p;
                int at = 0;
                DWORD pos = fvf & D3DFVF_POSITION_MASK;
                if (pos == D3DFVF_XYZRHW)
                {
                    put(" xyzrhw=(%.3f %.3f %.6f %.6f)", f[0], f[1], f[2], f[3]);
                    at = 4;
                }
                else if (pos == D3DFVF_XYZ)
                {
                    put(" xyz=(%.3f %.3f %.3f)", f[0], f[1], f[2]);
                    at = 3;
                }
                else
                {
                    put(" pos=fvf%03X", (unsigned)pos);
                }
                if (fvf & D3DFVF_NORMAL)
                {
                    put(" n=(%.3f %.3f %.3f)", f[at], f[at + 1], f[at + 2]);
                    at += 3;
                }
                if (fvf & D3DFVF_DIFFUSE)
                    put(" diffuse=%08X", ((const DWORD*)f)[at++]);
                if (fvf & D3DFVF_SPECULAR)
                    put(" specular=%08X", ((const DWORD*)f)[at++]);
                UINT tex = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
                for (UINT t = 0; t < tex && (UINT)(at + 2) * 4 <= stride; ++t, at += 2)
                    put(" uv%u=(%.4f %.4f)", t, f[at], f[at + 1]);
            }
            else
            {
                // Vertex declaration: raw dwords, as float and hex.
                UINT words = std::min<UINT>(stride / 4, 12);
                for (UINT w = 0; w < words; ++w)
                {
                    float fv;
                    DWORD dv;
                    memcpy(&fv, p + w * 4, 4);
                    memcpy(&dv, p + w * 4, 4);
                    put(" %.4g[%08X]", fv, dv);
                }
            }
            fprintf(g_capture, "%s\n", line);
        }
    }

    void SitesRecord(const uintptr_t* rets, int n, UINT prims)
    {
        if (!g_sites)
            g_sites = new std::unordered_map<uint64_t, Site>();
        Site& s = (*g_sites)[SiteKey(rets, n)];
        if (s.draws == 0)
        {
            for (int i = 0; i < kSiteDepth; ++i)
                s.rets[i] = i < n ? rets[i] : 0;
        }
        ++s.draws;
        s.prims += prims;
    }

    void SitesDump(const char* why)
    {
        if (!g_sites || g_sites->empty())
            return;
        std::vector<const Site*> all;
        uint64_t total = 0;
        for (auto& kv : *g_sites)
        {
            all.push_back(&kv.second);
            total += kv.second.draws;
        }
        std::sort(all.begin(), all.end(),
                  [](const Site* a, const Site* b) { return a->draws > b->draws; });
        Log("sites (%s): %u distinct game call chains, %llu draws total. Top chains "
            "(nearest game return address first, -> callee for direct calls):",
            why, (unsigned)all.size(), (unsigned long long)total);
        size_t shown = std::min<size_t>(all.size(), 40);
        for (size_t i = 0; i < shown; ++i)
        {
            const Site* s = all[i];
            char chain[400];
            int len = 0;
            for (int r = 0; r < kSiteDepth && s->rets[r]; ++r)
            {
                uintptr_t callee = DirectCallee(s->rets[r]);
                if (callee)
                    len += snprintf(chain + len, sizeof(chain) - len, " %08X(->%08X)",
                                    (unsigned)s->rets[r], (unsigned)callee);
                else
                    len += snprintf(chain + len, sizeof(chain) - len, " %08X(indirect)",
                                    (unsigned)s->rets[r]);
            }
            if (len == 0)
                snprintf(chain, sizeof(chain), " (no game frame found)");
            Log("  %5.1f%% draws=%llu prims=%llu :%s", 100.0 * s->draws / total,
                (unsigned long long)s->draws, (unsigned long long)s->prims, chain);
        }
    }
}
