#include "stereo.h"
#include "body_model.h"
#include "creature_model.h"
#include "gun_model.h"
#include "hands.h"
#include "../common/config.h"
#include "../common/log.h"
#include "vr_session.h"
#include "vr_submit.h"
#include "eye_frames.h"
#include "culling.h"
#include "depth_recover.h"
#include "head_camera.h"
#include "vr_input.h"
#include "comfort.h"
#include "screenshot.h"
#include "vr_menu.h"
#include "model_light.h"
#include "post.h"
#include "replay.h"
#include "controller_hands.h"
#include "window_view.h"
#include "hand_debug.h"
#include "gun_setup.h"
#include "problems.h"
#include "quick_save.h"
#include "tour.h"
#include "grip_pose.h"
#include "../common/safety.h"
#include "../re/capture.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace dcvr
{
    namespace
    {
        bool g_videoThisFrame = false;  // step 171: a video frame went to the eyes this frame
        bool g_windowDrawn = false;     // step 195: the window view was drawn under the text this frame
        // Step 187 (user: frame drops in a 30 fps game): draw-thread time per frame, QPC ticks -- the eyes' draws
        // (CPU re-projection and the two eye passes; held draws included), the held draws at the frame's end,
        // the overlays (post process, menu, hands), the VR submit and its wait.
        long long g_qEyes = 0, g_qFlush = 0, g_qOverlay = 0, g_qSubmit = 0;
        unsigned g_nEyeDraws = 0;
        struct QTimer
        {
            long long& acc;
            LARGE_INTEGER s;
            explicit QTimer(long long& a) : acc(a) { QueryPerformanceCounter(&s); }
            ~QTimer()
            {
                LARGE_INTEGER e;
                QueryPerformanceCounter(&e);
                acc += e.QuadPart - s.QuadPart;
            }
        };
    }

    namespace
    {
        // D3DFVF_TLVERTEX layout, the only format the game's draws use (FVF 0x1C4).
        struct TlVertex
        {
            float x, y, z, rhw;
            DWORD diffuse, specular;
            float u, v;
        };

        bool g_active = false;
        bool g_initDone = false;
        float g_ipd = 64.0f;
        int g_yawStep = 0;  // 0, +1, -1
        bool g_keyDown[256] = {};

        bool KeyPressed(int vk)
        {
            if (vk <= 0 || vk > 255)
                return false;
            bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
            bool edge = down && !g_keyDown[vk];
            g_keyDown[vk] = down;
            return edge;
        }

        bool OurWindowFocused()
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            return pid == GetCurrentProcessId();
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

        float YawDegrees()
        {
            return g_yawStep * g_config.stereoYawTest;
        }

        // Per thread (step 110): the 90 Hz eye thread draws with these while the game thread records.
        thread_local std::vector<TlVertex> g_eye;
        thread_local std::vector<bool> g_bad;
        thread_local std::vector<float> g_q;          // eye-space position per vertex (near clip, step 73)
        thread_local std::vector<TlVertex> g_clipped;  // triangles after the near clip
        thread_local std::vector<char> g_cut;          // step 150: vertex cut at the window view's plane too
    }

    void StereoOnFrame()
    {
        VrInputPoll();
        if (!g_initDone)
        {
            g_initDone = true;
            g_active = g_config.stereoEnabled != 0;
            g_ipd = g_config.stereoIpd;
            Log("stereo: %s at start, ipd=%.1f convergence=%.0f", g_active ? "on" : "off", g_ipd,
                g_config.stereoConvergence);
            if (g_config.cullRectOff)
                CullingSetRect(true);
            if (g_config.twoSidedTransparent)
                CullingSetTwoSidedTransparent(true);
                if (g_config.headFacing)
                    CullingSetHeadFacing(true);
            if (g_config.headCameraStart)
                HeadCameraSetEnabled(true);
            HeadCameraSetRoomMode(g_config.roomParts);
            // Start-up camera mode ([vr] camera_mode: 0 fixed, 1 third person, 2 first person).
            if (g_config.cameraMode == 1)
                HeadCameraSetChase(true);
            else if (g_config.cameraMode == 2 && !g_config.diorama)
                HeadCameraSetFirstPerson(true);
            else if (g_config.cameraMode == 2)
                HeadCameraSetChase(true);  // step 166: Diorama saved on: third person
            else
                HeadCameraSetChase(false);
        }
        if (!OurWindowFocused())
            return;
        if (KeyPressed(g_config.keyStereoToggle))
        {
            g_active = !g_active;
            Log("stereo: %s", g_active ? "on" : "off");
        }
        if (KeyPressed(g_config.keyIpdDown))
        {
            g_ipd = g_ipd > 8.0f ? g_ipd * 0.8f : g_ipd;
            Log("stereo: ipd %.1f", g_ipd);
        }
        if (KeyPressed(g_config.keyIpdUp))
        {
            g_ipd *= 1.25f;
            Log("stereo: ipd %.1f", g_ipd);
        }
        if (KeyPressed(g_config.keyRecenter))
            VrInputRecenter();
        if (KeyPressed(g_config.keyChase))
            HeadCameraSetChase(!HeadCameraChase());
        if (KeyPressed(g_config.keyFirstPerson))
            HeadCameraSetFirstPerson(!HeadCameraFirstPerson());
        if (KeyPressed(g_config.keyModern))
        {
            HeadCameraSetModern(!g_config.modernMovement);
        }
        if (KeyPressed(g_config.keyChaseFlip))
        {
            g_config.chaseFlip = !g_config.chaseFlip;
            HeadCameraRecentred();
            Log("camera: chase flip %d", g_config.chaseFlip);
        }
        if (KeyPressed(g_config.keySubmitMode) && VrReady())
            VrSubmitCycleMode();
        // Gun pose setup on the keyboard (step 121): the first press freezes the gun and cuts the game's
        // input, the second saves the tracked hand and fingers on it.
        if (KeyPressed(g_config.keyGunPose))
            GunSetupKey();
        // Camera sweep for the problem detector (step 123).
        if (KeyPressed(g_config.keyQuickSave))
            QuickSaveRequest();
        if (g_config.tour && KeyPressed(g_config.keyTourNext))
            TourRequestNext();
        if (KeyPressed(g_config.keyCameraSweep))
            SweepToggle(HeadCameraChase() || HeadCameraFirstPerson());
        if (KeyPressed(g_config.keyFovTest))
        {
            // off -> 1.33x -> 2x -> 3x wider (H 320 -> 240 -> 160 -> 107)
            static const int kH[4] = {0, 240, 160, 107};
            static int s_step = 0;
            s_step = (s_step + 1) % 4;
            GteSetHOverride(kH[s_step]);
        }
        GteApplyHOverride();
        if (KeyPressed(g_config.keyHeadCamera))
            HeadCameraSetEnabled(!HeadCameraEnabled());
        if (KeyPressed(g_config.keyCullRect))
            CullingSetRect(!CullingRectOff());
        if (KeyPressed(g_config.keyCullRoom))
            HeadCameraCycleRoomParts();
        if (KeyPressed(g_config.keyYawTest))
        {
            g_yawStep = g_yawStep == 0 ? 1 : (g_yawStep == 1 ? -1 : 0);
            Log("stereo: yaw test %.1f deg", YawDegrees());
        }
    }

    bool StereoActive()
    {
        return g_active;
    }

    bool StereoVr()
    {
        return VrReady() && VrSubmitReady() && !SafetyVrBlocked();
    }

    namespace
    {
        HRESULT DrawBothEyes(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                             const void* data, UINT stride, unsigned rtWidth, unsigned rtHeight, bool vr,
                             float depthPull = 1.0f);

        // The default headset path (the step-11 build, the last one that never
        // hung the GPU): each game draw goes flat into GOG's target and, at
        // once, into both halves of our eye target; the finished eye target is
        // submitted at the start of the next game frame, then the poses for
        // that frame are read. Head tracking moves at the game's 30 fps.
        IDirect3DSurface9* g_nowEye = nullptr;
        unsigned g_nowW = 0, g_nowH = 0;
        bool g_nowClear = false;

        unsigned g_eyeFrameNo = 0;  // eye frames submitted (per-frame caches)
        volatile unsigned g_uiDrawsThisFrame = 0, g_uiVertsThisFrame = 0;
        volatile bool g_uiVisible = false;  // last finished frame had text / menu draws
        bool g_drawIsUi = false;            // the draw being made is 2D text / a menu
        volatile DWORD g_letterboxTick = 0; // the last cutscene letterbox bar the game drew (step 133)
        bool g_recDepth = false;            // 90 Hz recording: the eye depth is (or would be) bound
        // A replayed draw's own frame values, for the thread replaying it (step 110).
        struct ReplayNow
        {
            bool active;
            ReplayCtx ctx;
        };
        __declspec(thread) ReplayNow t_replay = {};

        // Which of the game's GPU-emulator handlers produced the draw (step 65): the
        // stack holds a return address right after `call 0x5F6C40` (sprites: 2D
        // text, menus) or `call 0x5F6E30` (polygons: shadows, effects -- points the
        // GTE projected). 0 = not found.
        int FlatHandlerKind()
        {
            const uint8_t* sp = (const uint8_t*)_AddressOfReturnAddress();
            __try
            {
                for (int off = 0; off < 8192; off += 4)
                {
                    const uintptr_t d = *(const uintptr_t*)(sp + off);
                    if (d < 0x401005 || d >= 0x620000)
                        continue;
                    const uint8_t* c = (const uint8_t*)d - 5;
                    if (c[0] != 0xE8)
                        continue;
                    const uintptr_t target = d + *(const int32_t*)(c + 1);
                    if (target == 0x5F6C40)
                        return 1;
                    if (target == 0x5F6E30)
                        return 2;
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            return 0;
        }

        // Where the shadow's multiply pass (blend DESTCOLOR / ZERO) was drawn this eye
        // frame and the last: only flat quads there are shadow passes (step 65).
        struct ShadowMark
        {
            float x, y;
            unsigned frame;
        };
        ShadowMark g_marks[16];
        unsigned g_nextMark = 0;
        // Shadow-test results of the draw being made (capture "vr:" lines).
        int g_flatDiagKind = -1;
        bool g_flatDiagMarked = false, g_flatDiagNearFeet = false, g_flatDiagOnFloor = false;
        float g_flatDiagCx = 0.0f, g_flatDiagCy = 0.0f;
        int g_flatDiagPass = 0;  // shadow pass: 0 not one, 1 first of its group, 2 reused the first's result
        int g_flatDiagMode = 0;  // its group's result: 1 floor, 2 decal, 3 hidden

        // Flight recorder (step 74): the small flat draws (shadow passes, effects) of the
        // last few eye frames, always kept, dumped into a capture when it starts. The
        // broken shadow was only ever in the frame before a capture (shot 0), which has
        // no draw lines, and the slow capture frames looked right.
        const int kRecFrames = 4, kRecPerFrame = 24;
        struct RecLine
        {
            unsigned frame;
            char text[320];
        };
        RecLine g_rec[kRecFrames * kRecPerFrame];
        unsigned g_recNext = 0;
        bool g_recWasCapturing = false;

        void RecordFlat(unsigned frame, const char* fmt, ...)
        {
            RecLine& r = g_rec[g_recNext++ % (kRecFrames * kRecPerFrame)];
            r.frame = frame;
            va_list ap;
            va_start(ap, fmt);
            _vsnprintf_s(r.text, sizeof(r.text), _TRUNCATE, fmt, ap);
            va_end(ap);
        }

        void DumpRecorderIfCaptureStarted()
        {
            const bool cap = CaptureActive();
            if (cap && !g_recWasCapturing)
            {
                CaptureLine("=== flight recorder: small flat draws of the last eye frames (oldest first; "
                            "pass 1 = first of a shadow group, 2 = reused it; mode 1 floor, 2 decal, 3 hidden)");
                const unsigned total = kRecFrames * kRecPerFrame;
                for (unsigned i = 0; i < total; ++i)
                {
                    const RecLine& r = g_rec[(g_recNext + i) % total];
                    if (r.text[0])
                        CaptureLine("  [eye frame %u] %s", r.frame, r.text);
                }
                CaptureLine("=== end of flight recorder");
            }
            g_recWasCapturing = cap;
        }

        // Shadow groups whose passes did not all reuse the first pass's result (white
        // patch: the inverting pass alone), checked at the end of each eye frame.
        struct GroupCheck
        {
            float x, y;
            int passes, mode;
        };
        GroupCheck g_groups[8];
        int g_groupCount = 0;

        volatile unsigned g_presentsSinceEyeEnd = 0;

        // See-through draws (lasers, glows, additive effects) wait until the opaque
        // scene is finished (step 77). They write no depth, so anything the game drew
        // after them painted over them even from far behind: its room parts are not in
        // back-to-front order (burst 5110: far ceiling over the laser wall). Kept in
        // the game's order among themselves.
        struct DeferredDraw
        {
            std::vector<TlVertex> verts;
            D3DPRIMITIVETYPE type;
            UINT prims;
            GteView view;
            float pull;
            IDirect3DBaseTexture9* tex;
            IDirect3DPixelShader9* ps;
            float constants[8 * 4];
            DWORD src, dst, op, minF, magF, mipF, addrU, addrV;
            bool ui;  // 2D text / a menu (step 133): drawn after everything else, no depth test
        };
        // Her model alone has a see-through pass per polygon: 139 draws in burst 3569,
        // and the draws past 64 went straight through, under the far ceiling (step 79).
        const unsigned kMaxDeferred = 512;
        DeferredDraw g_deferred[kMaxDeferred];
        unsigned g_deferredCount = 0;

        // Soft shadows (step 108, [graphics] soft_shadows): the game's shadow is a hard spot drawn
        // in passes that invert the floor and darken it back. Where its first pass is laid on the
        // floor, its spot (centre, long and short axes, the floor's normal) is kept and all its
        // passes are hidden; after the opaque scene a disc there darkens the floor smoothly to
        // nothing at its edge, depth-tested so legs and walls stay in front.
        struct SoftShadow
        {
            GteView view;
            float c[3], e1[3], e2[3];  // view space: centre and the two axes, scaled to the spot's extent
        };
        const int kMaxSoft = 8;
        SoftShadow g_soft[kMaxSoft];
        int g_softCount = 0;

        bool RecordSoftShadow(const GteView& view, const TlVertex* v, UINT n)
        {
            if (g_softCount >= kMaxSoft || n < 3 || n > 18)
                return false;
            float p[18][3], c[3] = {0, 0, 0};
            for (UINT i = 0; i < n; ++i)
            {
                if (!HasDepth(v[i].rhw))
                    return false;
                Unproject(view, v[i].x, v[i].y, v[i].rhw, p[i]);
                for (int k = 0; k < 3; ++k)
                    c[k] += p[i][k] / n;
            }
            // The long axis to the farthest corner; the floor's normal from the corner most across it.
            float a[3] = {0, 0, 0}, best = 0.0f;
            for (UINT i = 0; i < n; ++i)
            {
                const float d[3] = {p[i][0] - c[0], p[i][1] - c[1], p[i][2] - c[2]};
                const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                if (l2 > best)
                {
                    best = l2;
                    memcpy(a, d, sizeof(a));
                }
            }
            const float la = sqrtf(best);
            if (la < 50.0f)
                return false;
            for (int k = 0; k < 3; ++k)
                a[k] /= la;
            float nn[3] = {0, 0, 0};
            best = 0.0f;
            for (UINT i = 0; i < n; ++i)
            {
                const float d[3] = {p[i][0] - c[0], p[i][1] - c[1], p[i][2] - c[2]};
                const float x[3] = {a[1] * d[2] - a[2] * d[1], a[2] * d[0] - a[0] * d[2], a[0] * d[1] - a[1] * d[0]};
                const float l2 = x[0] * x[0] + x[1] * x[1] + x[2] * x[2];
                if (l2 > best)
                {
                    best = l2;
                    memcpy(nn, x, sizeof(nn));
                }
            }
            if (best < 1.0f)
                return false;
            const float ln = sqrtf(best);
            for (int k = 0; k < 3; ++k)
                nn[k] /= ln;
            if (nn[0] * c[0] + nn[1] * c[1] + nn[2] * c[2] > 0.0f)  // toward the camera (the view's origin)
                for (int k = 0; k < 3; ++k)
                    nn[k] = -nn[k];
            const float b[3] = {nn[1] * a[2] - nn[2] * a[1], nn[2] * a[0] - nn[0] * a[2], nn[0] * a[1] - nn[1] * a[0]};
            float r1 = 0.0f, r2 = 0.0f;
            for (UINT i = 0; i < n; ++i)
            {
                const float d[3] = {p[i][0] - c[0], p[i][1] - c[1], p[i][2] - c[2]};
                const float u = fabsf(d[0] * a[0] + d[1] * a[1] + d[2] * a[2]), w = fabsf(d[0] * b[0] + d[1] * b[1] + d[2] * b[2]);
                r1 = u > r1 ? u : r1;
                r2 = w > r2 ? w : r2;
            }
            if (r2 < 0.35f * r1)
                r2 = 0.35f * r1;  // a thin spot still reads as round
            SoftShadow& sh = g_soft[g_softCount++];
            sh.view = view;
            for (int k = 0; k < 3; ++k)
            {
                sh.c[k] = c[k] + nn[k] * 4.0f;  // just off the floor
                sh.e1[k] = a[k] * r1;
                sh.e2[k] = b[k] * r2;
            }
            return true;
        }

        void DropDeferred()
        {
            for (unsigned i = 0; i < g_deferredCount; ++i)
            {
                if (g_deferred[i].tex)
                    g_deferred[i].tex->Release();
                if (g_deferred[i].ps)
                    g_deferred[i].ps->Release();
            }
            g_deferredCount = 0;
        }

        bool DeferDraw(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                       const void* data, UINT count, float pull, DWORD src, DWORD dst, DWORD op, bool ui = false)
        {
            if (g_deferredCount >= kMaxDeferred)
                return false;
            IDirect3DPixelShader9* ps = nullptr;
            device->GetPixelShader(&ps);
            if (!ps)
                return false;
            DeferredDraw& d = g_deferred[g_deferredCount++];
            const TlVertex* v = (const TlVertex*)data;
            d.verts.assign(v, v + count);
            d.type = type;
            d.prims = prims;
            d.view = view;
            d.pull = pull;
            d.ui = ui;
            d.ps = ps;
            d.tex = nullptr;
            device->GetTexture(0, &d.tex);
            device->GetPixelShaderConstantF(0, d.constants, 8);
            d.src = src;
            d.dst = dst;
            d.op = op;
            device->GetSamplerState(0, D3DSAMP_MINFILTER, &d.minF);
            device->GetSamplerState(0, D3DSAMP_MAGFILTER, &d.magF);
            device->GetSamplerState(0, D3DSAMP_MIPFILTER, &d.mipF);
            device->GetSamplerState(0, D3DSAMP_ADDRESSU, &d.addrU);
            device->GetSamplerState(0, D3DSAMP_ADDRESSV, &d.addrV);
            return true;
        }

        // The kept spots as discs, darkest in the middle, multiplying the floor.
        void DrawSoftShadows(IDirect3DDevice9* device)
        {
            const int kSeg = 24;
            const float strength = g_config.shadowStrength < 0.0f ? 0.0f : (g_config.shadowStrength > 1.0f ? 1.0f : g_config.shadowStrength);
            static const float kRing[3] = {0.0f, 0.55f, 1.0f};
            DWORD oldTs[4], oldSrc = 0, oldDst = 0, oldOp = 0;
            static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
            for (int i = 0; i < 4; ++i)
                device->GetTextureStageState(0, kTs[i], &oldTs[i]);
            device->GetRenderState(D3DRS_SRCBLEND, &oldSrc);
            device->GetRenderState(D3DRS_DESTBLEND, &oldDst);
            device->GetRenderState(D3DRS_BLENDOP, &oldOp);
            device->SetTexture(0, nullptr);
            device->SetPixelShader(nullptr);
            device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);  // floor x the disc's grey
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
            device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            static TlVertex ring[3][kSeg];
            static TlVertex tris[kSeg * 9];
            for (int s = 0; s < g_softCount; ++s)
            {
                const SoftShadow& sh = g_soft[s];
                bool ok = true;
                for (int r = 0; r < 3 && ok; ++r)
                {
                    // Smooth to nothing at the edge: (1 - t^2)^2.
                    const float t = kRing[r], fall = (1.0f - t * t) * (1.0f - t * t);
                    const DWORD g = (DWORD)(255.0f * (1.0f - strength * fall) + 0.5f);
                    const DWORD colour = 0xFF000000u | (g << 16) | (g << 8) | g;
                    for (int k = 0; k < kSeg && ok; ++k)
                    {
                        const float ang = 6.2831853f * k / kSeg, ca = cosf(ang) * t, sa = sinf(ang) * t;
                        float q[3];
                        for (int i = 0; i < 3; ++i)
                            q[i] = sh.c[i] + sh.e1[i] * ca + sh.e2[i] * sa;
                        TlVertex& v = ring[r][k];
                        memset(&v, 0, sizeof(v));
                        ok = Project(sh.view, q, &v.x, &v.y, &v.rhw);
                        v.z = 0.5f;
                        v.diffuse = colour;
                    }
                }
                if (!ok)
                    continue;
                int n = 0;
                for (int k = 0; k < kSeg; ++k)
                {
                    const int j = (k + 1) % kSeg;
                    tris[n++] = ring[0][0];  // the centre (ring 0 is one point)
                    tris[n++] = ring[1][k];
                    tris[n++] = ring[1][j];
                    for (int r = 1; r < 2; ++r)
                    {
                        tris[n++] = ring[r][k];
                        tris[n++] = ring[r + 1][k];
                        tris[n++] = ring[r + 1][j];
                        tris[n++] = ring[r][k];
                        tris[n++] = ring[r + 1][j];
                        tris[n++] = ring[r][j];
                    }
                }
                DrawBothEyes(device, sh.view, D3DPT_TRIANGLELIST, n / 3, tris, sizeof(TlVertex), g_nowW, g_nowH, true, 0.99f);
            }
            DCVR_LOG_FIRST(1, "stereo: soft shadows drawn (%d this frame)", g_softCount);
            g_softCount = 0;
            for (int i = 0; i < 4; ++i)
                device->SetTextureStageState(0, kTs[i], oldTs[i]);
            device->SetRenderState(D3DRS_SRCBLEND, oldSrc);
            device->SetRenderState(D3DRS_DESTBLEND, oldDst);
            device->SetRenderState(D3DRS_BLENDOP, oldOp);
        }

        // Replacement models (steps 88, 90): the handgun from dcvr_gun.bin and her body from
        // dcvr_body.bin, in place of the game's, placed like the game's polygons from the
        // bones of the build. Before the see-through draws, as they are opaque.
        // Colour and depth in one draw, into the targets bound.
        thread_local std::vector<TlVertex> g_modelEye;
        std::vector<ModelVertex> g_modelVerts;

        // Step 189 (slow frames: the held draws averaged 10.7 ms, most of it her 47k-vertex model projected per triangle
        // corner, ~250k corners, for each eye): a vertex shared by triangles is projected once per eye per pose.
        // Step 193 (90 Hz user test: the game at 4-8 fps, 35 ms recording, models flickering): the eye thread's replays
        // re-projected her ~230k corners per eye 90 times a second, holding DXVK's lock. The replay now shares
        // projections too, in its own cache set ([1]; the draw thread's is [0]), a new generation per eye frame
        // (bumped in ReplayOverlays, the end of each replayed frame: every eye frame has its own head pose).
        uint32_t g_modelCacheGen = 1;      // draw thread (set 0)
        uint32_t g_replayCacheGen = 1;     // eye thread (set 1)
        std::vector<float> g_modelQ[2][2];          // [set][eye]
        std::vector<uint32_t> g_modelStamp[2][2];

        void DrawModelEyes(IDirect3DDevice9* device, IDirect3DTexture9* tex, const std::vector<ModelVertex>& verts,
                           D3DTEXTUREFILTERTYPE filter, bool alphaTest)
        {
            if (ReplayRecording())
            {
                ReplayRecordModel(device, tex, verts, (int)filter, alphaTest, g_recDepth);
                if (ReplayThreaded())
                    return;  // the eye thread draws it
            }
            const float pull = t_replay.active ? t_replay.ctx.pullBack : HeadCameraPullBack();
            const float nearZ = 30.0f, kDepthNear = 4.0f;
            const float half = g_nowW * 0.5f;
            const UINT count = (UINT)verts.size();

            static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                                           D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
            DWORD oldTs[5], oldCull = 0, oldScissorOn = FALSE, oldRef = 0, oldFunc = 0;
            RECT oldScissor = {};
            device->GetRenderState(D3DRS_ALPHAREF, &oldRef);
            device->GetRenderState(D3DRS_ALPHAFUNC, &oldFunc);
            for (int i = 0; i < 5; ++i)
                device->GetTextureStageState(0, kTs[i], &oldTs[i]);
            device->GetRenderState(D3DRS_CULLMODE, &oldCull);
            device->GetRenderState(D3DRS_SCISSORTESTENABLE, &oldScissorOn);
            device->GetScissorRect(&oldScissor);

            device->SetTexture(0, tex);
            device->SetPixelShader(nullptr);
            device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
            device->SetSamplerState(0, D3DSAMP_MINFILTER, filter);
            device->SetSamplerState(0, D3DSAMP_MAGFILTER, filter);
            device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
            device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
            device->SetRenderState(D3DRS_ALPHATESTENABLE, alphaTest ? TRUE : FALSE);
            device->SetRenderState(D3DRS_ALPHAREF, 0x80);
            device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
            device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, alphaTest ? D3DTA_TEXTURE : D3DTA_DIFFUSE);

            g_modelEye.resize(count);
            for (int eye = 0; eye < 2; ++eye)
            {
                float tan[4] = {};
                VrEyeTangents(eye, tan);
                // Window view (step 150): as the scene, nothing between the eye and the window.
                float wp[4] = {};
                const bool winCut = (t_replay.active ? t_replay.ctx.frameActive : HeadCameraFrameActive()) &&
                                    VrWindowPlane(eye, wp);
                UINT out = 0;
                for (UINT t = 0; t + 2 < count; t += 3)
                {
                    bool bad = false;
                    TlVertex* v = &g_modelEye[out];
                    for (int c = 0; c < 3 && !bad; ++c)
                    {
                        const ModelVertex& m = verts[t + c];
                        float q[3];
                        if (m.id != 0xFFFFFFFFu)
                        {
                            const int set = t_replay.active ? 1 : 0;
                            const uint32_t gen = set ? g_replayCacheGen : g_modelCacheGen;
                            std::vector<uint32_t>& stamp = g_modelStamp[set][eye];
                            std::vector<float>& qs = g_modelQ[set][eye];
                            if (m.id >= stamp.size())
                            {
                                stamp.resize(m.id + 1024, 0);
                                qs.resize((size_t)(m.id + 1024) * 3);
                            }
                            float* cq = &qs[(size_t)m.id * 3];
                            if (stamp[m.id] != gen)
                            {
                                const float p[3] = {m.p[0], m.p[1], m.p[2] - pull};
                                VrHeadCameraToEye(eye, p, cq);
                                stamp[m.id] = gen;
                            }
                            q[0] = cq[0];
                            q[1] = cq[1];
                            q[2] = cq[2];
                        }
                        else
                        {
                            const float p[3] = {m.p[0], m.p[1], m.p[2] - pull};
                            VrHeadCameraToEye(eye, p, q);
                        }
                        if (q[2] < nearZ || (winCut && wp[0] * q[0] + wp[1] * q[1] + wp[2] * q[2] + wp[3] < 0.0f))
                        {
                            bad = true;
                            break;
                        }
                        TlVertex& o = v[c];
                        memset(&o, 0, sizeof(o));
                        o.x = (q[0] / q[2] - tan[0]) / (tan[1] - tan[0]) * half + (eye == 0 ? 0.0f : half);
                        o.y = (q[1] / q[2] - tan[2]) / (tan[3] - tan[2]) * g_nowH;
                        o.z = 1.0f - kDepthNear / q[2];
                        o.rhw = kRhwNumerator / q[2];
                        o.diffuse = m.colour;
                        o.u = m.u;
                        o.v = m.v;
                    }
                    if (!bad)
                        out += 3;
                }
                RECT r = {eye == 0 ? 0 : (LONG)half, 0, eye == 0 ? (LONG)half : (LONG)g_nowW, (LONG)g_nowH};
                device->SetScissorRect(&r);
                if (out)
                    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, out / 3, g_modelEye.data(), sizeof(TlVertex));
            }

            device->SetScissorRect(&oldScissor);
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, oldScissorOn);
            device->SetRenderState(D3DRS_CULLMODE, oldCull);
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            device->SetRenderState(D3DRS_ALPHAREF, oldRef);
            device->SetRenderState(D3DRS_ALPHAFUNC, oldFunc);
            device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            for (int i = 0; i < 5; ++i)
                device->SetTextureStageState(0, kTs[i], oldTs[i]);
        }

        void DrawGunModel(IDirect3DDevice9* device)
        {
            float pos[3], fwd[3], dn[3], third[3];
            float fg[3], fb[3], fd[3];
            int slot = GunPistol;
            if (GunSetupFrozen(fg, fb, fd))
            {
                // Gun pose setup (step 120): the gun held still in the room, into this frame's head space.
                float tip[3], low[3];
                for (int i = 0; i < 3; ++i)
                {
                    tip[i] = fg[i] + fb[i] * 0.1f;
                    low[i] = fg[i] + fd[i] * 0.1f;
                }
                VrRoomToHeadCamera(fg, pos);
                VrRoomToHeadCamera(tip, fwd);
                VrRoomToHeadCamera(low, dn);
                float lf = 0.0f, ld = 0.0f;
                for (int i = 0; i < 3; ++i)
                {
                    fwd[i] -= pos[i];
                    dn[i] -= pos[i];
                    lf += fwd[i] * fwd[i];
                    ld += dn[i] * dn[i];
                }
                lf = sqrtf(lf);
                ld = sqrtf(ld);
                if (lf < 1e-4f || ld < 1e-4f)
                    return;
                for (int i = 0; i < 3; ++i)
                {
                    fwd[i] /= lf;
                    dn[i] /= ld;
                }
                third[0] = fwd[1] * dn[2] - fwd[2] * dn[1];
                third[1] = fwd[2] * dn[0] - fwd[0] * dn[2];
                third[2] = fwd[0] * dn[1] - fwd[1] * dn[0];
                pos[2] += HeadCameraPullBack();
            }
            else if (!HandsGunPose(pos, fwd, dn, third))
                return;
            else
                slot = HandsGunPoseSlot();
            // The pack's placement: up / forward / side, then tilt / yaw / roll (grip_pose.h; tilt and the
            // offsets as before). The shotgun and grenade gun: their own pack.ini's.
            GunPlace place;
            GunModelPlacement(slot, &place);
            GripPlaceGunAt(place, pos, fwd, dn, third);
            const float down[3] = {0.0f, 1.0f, 0.0f};  // lit in the gun's own frame, near enough
            unsigned n = 0;
            const GunTri* tris = GunModelTris(&n, slot);
            IDirect3DTexture9* tex = GunModelTexture(device, slot);
            if (!n || !tex)
                return;
            const float* anchor = GunModelAnchor(slot);
            const float k = place.scale, light = place.light;
            g_modelVerts.resize(n * 3);
            for (unsigned t = 0; t < n; ++t)
            {
                const GunTri& g = tris[t];
                // Model: +x, +y up, +z muzzle; its normal into the view.
                float nv[3];
                for (int i = 0; i < 3; ++i)
                    nv[i] = third[i] * g.normal[0] - dn[i] * g.normal[1] + fwd[i] * g.normal[2];
                const float shade = ModelShade(nv, down, light, g_config.modelLighting);
                const DWORD grey = (DWORD)(shade * 255.0f);
                const DWORD colour = 0xFF000000u | (grey << 16) | (grey << 8) | grey;
                for (int c = 0; c < 3; ++c)
                {
                    const float x = (g.p[c][0] - anchor[0]) * k, y = (g.p[c][1] - anchor[1]) * k,
                                z = (g.p[c][2] - anchor[2]) * k;
                    ModelVertex& m = g_modelVerts[t * 3 + c];
                    for (int i = 0; i < 3; ++i)
                        m.p[i] = pos[i] + third[i] * x - dn[i] * y + fwd[i] * z;
                    m.u = g.uv[c][0];
                    m.v = g.uv[c][1];
                    m.colour = colour;
                    m.id = 0xFFFFFFFFu;  // step 190: the buffer is reused -- no body vertex number left over (gun went missing)
                }
            }
            DrawModelEyes(device, tex, g_modelVerts, D3DTEXF_POINT, false);  // flat colours per face
            DCVR_LOG_FIRST(1, "stereo: gun model drawn, %u triangles", n);
        }

        // Step 190 (user: "move the custom models and soft body to their own thread"): her model's build (skinning,
        // soft parts, hair, lighting: BodyModelBuild) runs on a worker thread from the eye frame's start (the pose is
        // latched then), alongside the game's draws; DrawBodyModel only waits for it. [vr] body_thread 0: inline.
        struct BodyArgs
        {
            float fingers[2][3];
            float angles[2][5][3];
            bool real[2];
            const GripPose* grip;
            float pull;
            bool off;
        };

        void GatherBody(BodyArgs& A)
        {
            // Fingers: the controllers in first person, resting elsewhere; the gun hand
            // closes on what it holds, the trigger finger follows the trigger.
            const bool tracked = HeadCameraFirstPerson() && g_config.fpTrackHands;
            // Left-handed her model is mirrored: her right hand is on the left controller.
            const bool swap = tracked && g_config.leftHanded;
            float fingers[2][3];
            for (int s = 0; s < 2; ++s)
                for (int f = 0; f < 3; ++f)
                    fingers[s][f] = tracked ? VrInputFinger(swap ? 1 - s : s, f) : 0.15f;
            if (BodyModelHolding())
            {
                // The gun hand: the others round the grip; the index along the frame while it is off
                // the trigger, on it when it touches, closing with the pull (step 114); the thumb on
                // the grip's side, lower when it rests on a button.
                const float idx = tracked ? VrInputFinger(swap ? 0 : 1, 1) : 0.3f;
                const float thumb = tracked ? VrInputFinger(swap ? 0 : 1, 0) : 1.0f;
                fingers[1][0] = 0.45f + 0.25f * thumb;
                fingers[1][1] = idx < 0.15f ? 0.12f + idx : 0.45f + 0.35f * ((idx - 0.3f) / 0.7f < 0.0f ? 0.0f : (idx - 0.3f) / 0.7f);
                fingers[1][2] = 1.0f;
            }
            // Optical hand tracking: each finger joint from the real hand (step 119), even on the gun.
            float angles[2][5][3];
            bool real[2] = {false, false};
            for (int s = 0; s < 2 && tracked; ++s)
                real[s] = VrInputFingerAngles(swap ? 1 - s : s, angles[s]);
            // On the gun without optical tracking: the recorded grip (step 120), the index closing a
            // little more with the trigger.
            if (false && BodyModelHolding() && !real[1] && g_config.gunPose && g_config.gunPoseFingers)  // set aside (step 122)
            {
                const float pull = tracked ? VrInputFinger(swap ? 0 : 1, 1) : 0.0f;
                memcpy(angles[1], g_config.gunPoseAngles, sizeof(angles[1]));
                for (int k = 0; k < 3; ++k)
                    angles[1][1][k] += (pull > 0.3f ? (pull - 0.3f) / 0.7f : 0.0f) * 0.35f;
                real[1] = true;
            }
            // The grip tool's grip (grip_pose.h) on a handgun: the hand against the gun always, its fingers
            // unless the hand is optically tracked; the index closes more with the trigger.
            const bool holding = BodyModelHolding();
            const GripPose* grip = holding ? GripCurrent() : nullptr;
            float pull = tracked ? VrInputFinger(swap ? 0 : 1, 1) : 0.0f;
            pull = pull > 0.3f ? (pull - 0.3f) / 0.7f : 0.0f;
            // Two hands on the gun (grip.ini off_hand): hands.cpp put the off hand on it; its fingers too.
            // Step 132d: on the gun the posed fingers win over the real hand's (SteamVR's full skeleton came and
            // went every few frames, so the off hand flickered between the pose and a pointing index, 1977).
            // Step 132e: still flickering one eye frame in several (2512 shot5: the hand on the gun, the fingers
            // pointing), so a frame where one condition drops keeps the last grip for 300 ms, and which one
            // dropped is logged.
            const bool twoHand = VrTwoHandOn(), offPose = GripOffHand(nullptr, nullptr);
            bool off = grip && tracked && twoHand && offPose;
            static const GripPose* s_lastGrip = nullptr;
            static DWORD s_offTick = 0;
            const DWORD nowTick = GetTickCount();
            if (off)
            {
                s_lastGrip = grip;
                s_offTick = nowTick;
            }
            else if (tracked && twoHand && s_offTick && nowTick - s_offTick < 300 && s_lastGrip)
            {
                DCVR_LOG_FIRST(20, "stereo: off hand on the gun dropped for a frame (holding %d, grip %d, off pose %d) -- kept",
                               holding, grip != nullptr, offPose);
                if (!grip)
                    grip = s_lastGrip;
                off = true;
            }
            if (off)
                real[0] = false;
            {
                const int physOfSide[2] = {swap ? 1 : 0, swap ? 0 : 1};
                BodyTouchHands(physOfSide, tracked, !tracked && ControllerHandsShown());
            }
            memcpy(A.fingers, fingers, sizeof(fingers));
            memcpy(A.angles, angles, sizeof(angles));
            A.real[0] = real[0];
            A.real[1] = real[1];
            A.grip = grip;
            A.pull = pull;
            A.off = off;
        }

        void RunBodyBuild(const BodyArgs& A)
        {
            BodyModelBuild(A.fingers, A.angles, A.real, A.grip, A.grip && !A.real[1], A.pull, A.off);
        }

        HANDLE g_bodyGo = nullptr, g_bodyDone = nullptr;
        BodyArgs g_bodyArgs;
        bool g_bodyPending = false;

        DWORD WINAPI BodyWorker(LPVOID)
        {
            for (;;)
            {
                WaitForSingleObject(g_bodyGo, INFINITE);
                RunBodyBuild(g_bodyArgs);
                SetEvent(g_bodyDone);
            }
        }

        // Draw thread, before a latch: a build never collected (no model drawn that frame) must not run on while
        // the pose it reads is replaced.
        void JoinBodyBuild()
        {
            if (g_bodyPending)
            {
                WaitForSingleObject(g_bodyDone, 200);
                g_bodyPending = false;
            }
        }

        // Draw thread, right after the latch.
        void StartBodyBuild()
        {
            if (!g_config.bodyThread || g_bodyPending || !StereoVr() || !BodyModelOn() || !BodyModelPosed())
                return;
            if (!g_bodyGo)
            {
                g_bodyGo = CreateEventA(nullptr, FALSE, FALSE, nullptr);
                g_bodyDone = CreateEventA(nullptr, FALSE, FALSE, nullptr);
                HANDLE th = g_bodyGo && g_bodyDone ? CreateThread(nullptr, 0, BodyWorker, nullptr, 0, nullptr) : nullptr;
                if (!th)
                {
                    Log("stereo: no worker thread for her model; built on the draw thread");
                    g_config.bodyThread = 0;
                    return;
                }
                CloseHandle(th);
                Log("stereo: her model is built on its own thread");
            }
            GatherBody(g_bodyArgs);
            g_bodyPending = true;
            SetEvent(g_bodyGo);
        }

        void DrawBodyModel(IDirect3DDevice9* device)
        {
            if (!BodyModelOn() || !BodyModelPosed())
                return;
            if (g_bodyPending)
            {
                if (WaitForSingleObject(g_bodyDone, 200) != WAIT_OBJECT_0)
                    DCVR_LOG_FIRST(5, "stereo: her model's build took over 200 ms");
                g_bodyPending = false;
            }
            else
            {
                BodyArgs A;
                GatherBody(A);
                RunBodyBuild(A);
            }
            IDirect3DTexture9* tex = nullptr;
            bool alpha = false;
            ++g_modelCacheGen;  // step 189: a new pose -- the shared projections start again
            for (int i = 0; i < BodyModelBatches(); ++i)
                if (BodyModelBatch(i, device, g_modelVerts, &tex, &alpha))
                    DrawModelEyes(device, tex, g_modelVerts, D3DTEXF_LINEAR, alpha);
            DCVR_LOG_FIRST(1, "stereo: body model drawn");
        }

        void DrawCreatureModels(IDirect3DDevice9* device)
        {
            if (!CreatureModelOn() || !CreatureCount())
                return;
            IDirect3DTexture9* tex = nullptr;
            bool alpha = false;
            for (int i = 0; i < CreatureBatches(); ++i)
                if (CreatureBatch(i, device, g_modelVerts, &tex, &alpha))
                    DrawModelEyes(device, tex, g_modelVerts, D3DTEXF_LINEAR, alpha);
            DCVR_LOG_FIRST(1, "stereo: raptor model drawn, %d in the build", CreatureCount());
        }

        // Step 171 ([vr] text_box, capture 17158): a see-through dark box behind the game's text in play. The held
        // text draws' screen rectangles, merged where they touch (6 PS1 pixels apart), each padded by 4; a cluster
        // wider than 280 is a full screen panel with its own background and gets none.
        void DrawTextBoxes(IDirect3DDevice9* device, const GteView& view, float pull)
        {
            if (view.scaleX <= 0.0f || view.scaleY <= 0.0f)
                return;
            struct Box
            {
                float x0, y0, x1, y1;
            };
            Box box[64];
            int nb = 0;
            const float gap = 6.0f * view.scaleX, pad = 4.0f * view.scaleX;
            for (unsigned i = 0; i < g_deferredCount; ++i)
            {
                const DeferredDraw& d = g_deferred[i];
                if (!d.ui || d.verts.empty())
                    continue;
                Box b = {1e30f, 1e30f, -1e30f, -1e30f};
                for (const TlVertex& v : d.verts)
                {
                    b.x0 = v.x < b.x0 ? v.x : b.x0;
                    b.y0 = v.y < b.y0 ? v.y : b.y0;
                    b.x1 = v.x > b.x1 ? v.x : b.x1;
                    b.y1 = v.y > b.y1 ? v.y : b.y1;
                }
                if (nb < 64)
                    box[nb++] = b;
            }
            // Merge until nothing touches.
            for (bool merged = true; merged;)
            {
                merged = false;
                for (int a = 0; a < nb && !merged; ++a)
                    for (int c = a + 1; c < nb && !merged; ++c)
                    {
                        const Box& p = box[a];
                        const Box& q = box[c];
                        if (p.x0 - gap <= q.x1 && q.x0 - gap <= p.x1 && p.y0 - gap <= q.y1 && q.y0 - gap <= p.y1)
                        {
                            box[a] = {p.x0 < q.x0 ? p.x0 : q.x0, p.y0 < q.y0 ? p.y0 : q.y0, p.x1 > q.x1 ? p.x1 : q.x1,
                                      p.y1 > q.y1 ? p.y1 : q.y1};
                            box[c] = box[--nb];
                            merged = true;
                        }
                    }
            }
            DWORD oldTs[4];
            static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
            for (int k = 0; k < 4; ++k)
                device->GetTextureStageState(0, kTs[k], &oldTs[k]);
            device->SetTexture(0, nullptr);
            device->SetPixelShader(nullptr);
            device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
            device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            int drawn = 0;
            for (int k = 0; k < nb; ++k)
            {
                const Box& b = box[k];
                if (b.x1 - b.x0 > 280.0f * view.scaleX)
                    continue;
                const float x0 = b.x0 - pad, y0 = b.y0 - pad, x1 = b.x1 + pad, y1 = b.y1 + pad;
                const DWORD c = 0xA0000000;  // black, 63% opaque
                const TlVertex q[6] = {{x0, y0, 0, 1, c, 0, 0, 0}, {x1, y0, 0, 1, c, 0, 0, 0}, {x0, y1, 0, 1, c, 0, 0, 0},
                                       {x0, y1, 0, 1, c, 0, 0, 0}, {x1, y0, 0, 1, c, 0, 0, 0}, {x1, y1, 0, 1, c, 0, 0, 0}};
                g_drawIsUi = true;
                DrawBothEyes(device, view, D3DPT_TRIANGLELIST, 2, q, sizeof(TlVertex), g_nowW, g_nowH, true, pull);
                g_drawIsUi = false;
                ++drawn;
            }
            for (int k = 0; k < 4; ++k)
                device->SetTextureStageState(0, kTs[k], oldTs[k]);
            if (drawn)
                DCVR_LOG_FIRST(1, "stereo: text box drawn behind the game's text (%d)", drawn);
        }

        void FlushDeferred(IDirect3DDevice9* device)
        {
            IDirect3DSurface9* eyeDepth = VrEyeDepth();
            float gunProbe[4][3];
            const bool threaded = ReplayThreaded();  // record only: no eye target bound
            const bool models = (g_nowEye || threaded) && HeadCameraFrameActive() &&
                                (GunSetupActive() || HandsGunPose(gunProbe[0], gunProbe[1], gunProbe[2], gunProbe[3]) ||
                                 (BodyModelOn() && BodyModelPosed()) || (CreatureModelOn() && CreatureCount()));
            if ((!g_deferredCount && !models && !g_softCount) || (!g_nowEye && !threaded) || !eyeDepth)
            {
                DropDeferred();
                g_softCount = 0;
                return;
            }
            // Save what is touched.
            IDirect3DSurface9* oldRt = nullptr;
            IDirect3DSurface9* oldDepth = nullptr;
            IDirect3DBaseTexture9* oldTex = nullptr;
            IDirect3DPixelShader9* oldPs = nullptr;
            IDirect3DVertexShader9* oldVs = nullptr;
            IDirect3DVertexDeclaration9* oldDecl = nullptr;
            DWORD oldFvf = 0;
            D3DVIEWPORT9 oldVp;
            float oldC[8 * 4];
            device->GetRenderTarget(0, &oldRt);
            device->GetDepthStencilSurface(&oldDepth);
            device->GetTexture(0, &oldTex);
            device->GetPixelShader(&oldPs);
            device->GetVertexShader(&oldVs);
            device->GetVertexDeclaration(&oldDecl);
            device->GetFVF(&oldFvf);
            device->GetViewport(&oldVp);
            device->GetPixelShaderConstantF(0, oldC, 8);
            static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE,    D3DRS_ZWRITEENABLE,     D3DRS_ZFUNC,
                                                     D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,   D3DRS_DESTBLEND,
                                                     D3DRS_BLENDOP,    D3DRS_ALPHATESTENABLE,  D3DRS_COLORWRITEENABLE};
            const int nRs = (int)(sizeof(kRs) / sizeof(kRs[0]));
            DWORD oldRs[sizeof(kRs) / sizeof(kRs[0])];
            for (int i = 0; i < nRs; ++i)
                device->GetRenderState(kRs[i], &oldRs[i]);
            static const D3DSAMPLERSTATETYPE kSs[] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER,
                                                      D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV};
            DWORD oldSs[5];
            for (int i = 0; i < 5; ++i)
                device->GetSamplerState(0, kSs[i], &oldSs[i]);

            if (!threaded)
            {
                device->SetRenderTarget(0, g_nowEye);
                device->SetDepthStencilSurface(eyeDepth);
            }
            g_recDepth = true;
            device->SetVertexShader(nullptr);
            device->SetFVF(0x1C4);
            device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
            device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
            if (models)
            {
                DrawBodyModel(device);
                DrawCreatureModels(device);
                DrawGunModel(device);
            }
            if (g_softCount)
                DrawSoftShadows(device);
            unsigned uiCount = 0;
            bool boxDone = !g_config.textBox;
            bool windowDone = threaded || !g_nowEye;
            for (int uiPass = 0; uiPass < 2; ++uiPass)
            for (unsigned i = 0; i < g_deferredCount; ++i)
            {
                const DeferredDraw& d = g_deferred[i];
                if (d.ui != (uiPass == 1))
                    continue;
                if (d.ui && !windowDone)
                {
                    // Step 195 (user: the game's menus cut off in the window view): the window's dark surround
                    // goes over the scene and models but under the game's text and menus.
                    windowDone = true;
                    WindowViewDraw(device, g_nowEye, g_nowW, g_nowH);
                    g_windowDrawn = true;
                }
                if (d.ui && !boxDone)
                {
                    boxDone = true;
                    DrawTextBoxes(device, d.view, d.pull);
                }
                if (d.ui)
                {
                    // Text and menus last (step 133): over the models, soft shadows and see-through
                    // draws, which used to paint over them; no depth test, as before.
                    ++uiCount;
                    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
                    g_drawIsUi = true;
                }
                device->SetTexture(0, d.tex);
                device->SetPixelShader(d.ps);
                device->SetPixelShaderConstantF(0, d.constants, 8);
                device->SetRenderState(D3DRS_SRCBLEND, d.src);
                device->SetRenderState(D3DRS_DESTBLEND, d.dst);
                device->SetRenderState(D3DRS_BLENDOP, d.op);
                device->SetSamplerState(0, D3DSAMP_MINFILTER, d.minF);
                device->SetSamplerState(0, D3DSAMP_MAGFILTER, d.magF);
                device->SetSamplerState(0, D3DSAMP_MIPFILTER, d.mipF);
                device->SetSamplerState(0, D3DSAMP_ADDRESSU, d.addrU);
                device->SetSamplerState(0, D3DSAMP_ADDRESSV, d.addrV);
                DrawBothEyes(device, d.view, d.type, d.prims, d.verts.data(), sizeof(TlVertex), g_nowW, g_nowH, true, d.pull);
                g_drawIsUi = false;
            }
            DCVR_LOG_FIRST(1, "stereo: see-through draws held until the opaque scene is done (%u this frame)",
                           g_deferredCount);
            if (uiCount)
                DCVR_LOG_FIRST(1, "stereo: text / menus drawn last, over the scene and models (%u draws)", uiCount);
            DropDeferred();

            // Restore.
            for (int i = 0; i < 5; ++i)
                device->SetSamplerState(0, kSs[i], oldSs[i]);
            for (int i = 0; i < nRs; ++i)
                device->SetRenderState(kRs[i], oldRs[i]);
            device->SetPixelShaderConstantF(0, oldC, 8);
            if (oldDecl)
                device->SetVertexDeclaration(oldDecl);
            else
                device->SetFVF(oldFvf);
            device->SetVertexShader(oldVs);
            device->SetPixelShader(oldPs);
            device->SetTexture(0, oldTex);
            device->SetRenderTarget(0, oldRt);
            device->SetDepthStencilSurface(oldDepth);
            device->SetViewport(&oldVp);
            if (oldRt)
                oldRt->Release();
            if (oldDepth)
                oldDepth->Release();
            if (oldTex)
                oldTex->Release();
            if (oldPs)
                oldPs->Release();
            if (oldVs)
                oldVs->Release();
            if (oldDecl)
                oldDecl->Release();
        }

        // 90 Hz replays (replay.h) draw a recording through these, with each draw's own frame values.
        void ReplayEyes(IDirect3DDevice9* device, const ReplayCtx& ctx, const GteView& view, D3DPRIMITIVETYPE type,
                        UINT prims, const void* data, unsigned w, unsigned h)
        {
            t_replay.active = true;
            t_replay.ctx = ctx;
            DrawBothEyes(device, view, type, prims, data, sizeof(TlVertex), w, h, true, ctx.depthPull);
            t_replay.active = false;
        }

        void ReplayModel(IDirect3DDevice9* device, const ReplayCtx& ctx, IDirect3DTexture9* tex,
                         const std::vector<ModelVertex>& verts, int filter, bool alphaTest)
        {
            t_replay.active = true;
            t_replay.ctx = ctx;
            DrawModelEyes(device, tex, verts, (D3DTEXTUREFILTERTYPE)filter, alphaTest);
            t_replay.active = false;
        }

        void ReplayOverlays(IDirect3DDevice9* device, IDirect3DSurface9* target, unsigned w, unsigned h, unsigned flags)
        {
            ++g_replayCacheGen;  // step 193: the next replayed frame has a new head pose
            PostProcessEye(device, target, w, h);
            ComfortDrawVignette(device, target, w, h);
            WindowViewDraw(device, target, w, h);
            VrMenuDraw(device, target, w, h);
            // Step 192: the controller hands (and god hands in Diorama) were drawn on the live path only -- missing
            // at 90 Hz. After the menu, as on the live path.
            ControllerHandsDraw(device, target, w, h);
            if (flags & kReplayShot)
                ScreenshotOnEyeFrame(device, target, w, h);
            if (flags & kReplayMirror)
                VrMirrorCapture(target);
        }

        void EndEyeFrameNow(IDirect3DDevice9* device)
        {
            g_presentsSinceEyeEnd = 0;
            for (int k = 0; k < g_groupCount; ++k)
                if (g_groups[k].passes == 1)
                {
                    ProblemNote(PShadowSplit);
                    DCVR_LOG_FIRST(30, "shadow check: eye frame %u -- a shadow at (%.0f, %.0f) had only its first pass "
                                       "placed (mode %d); the others went elsewhere (white patch?)",
                                   g_eyeFrameNo, g_groups[k].x, g_groups[k].y, g_groups[k].mode);
                }
            g_groupCount = 0;
            // A lone quad is not text (step 78: a blood pool drawn flat handed the stick
            // back as a d-pad, so left and right only turned her, unseen in first person).
            // Held 0.6 s (step 134): a note's page dropped to one flat draw now and then, the stick went
            // back to moving her and scrolling the note turned her (8865).
            static DWORD s_uiSeen = 0;
            const bool uiNow = g_uiDrawsThisFrame > 1 || g_uiVertsThisFrame > 6;
            if (uiNow)
                s_uiSeen = GetTickCount();
            const bool ui = uiNow || (s_uiSeen && GetTickCount() - s_uiSeen < 600);
            if (ui != g_uiVisible)
                DCVR_LOG_FIRST(60, "stereo: 2D text / menu %s (%u flat draws)", ui ? "on screen: stick = d-pad" : "gone",
                               g_uiDrawsThisFrame);
            g_uiVisible = ui;
            ProblemsEndFrame(g_uiDrawsThisFrame, g_uiVertsThisFrame);
            g_uiDrawsThisFrame = 0;
            g_uiVertsThisFrame = 0;
            {
                QTimer qt(g_qFlush);
                FlushDeferred(device);
            }
            if (ReplayThreaded())
            {
                // 90 Hz: the eye thread draws and submits; this frame's recording is handed over.
                ++g_eyeFrameNo;
                ReplayPublish(device);
                return;
            }
            QTimer* qOverlay = new QTimer(g_qOverlay);
            if (g_nowEye)
            {
                PostProcessEye(device, g_nowEye, g_nowW, g_nowH);
                ComfortDrawVignette(device, g_nowEye, g_nowW, g_nowH);
                if (!g_windowDrawn)
                    WindowViewDraw(device, g_nowEye, g_nowW, g_nowH);
                VrMenuDraw(device, g_nowEye, g_nowW, g_nowH);
                // After the menu and the guide, which write their depth: in front or behind by distance.
                ControllerHandsDraw(device, g_nowEye, g_nowW, g_nowH);
                g_videoThisFrame = false;
                HandDebugDraw(device, g_nowEye, g_nowW, g_nowH);
                GunSetupTick();
                ScreenshotOnEyeFrame(device, g_nowEye, g_nowW, g_nowH);
            }
            delete qOverlay;
            g_windowDrawn = false;
            ++g_eyeFrameNo;
            D3DSURFACE_DESC eyeDesc = {};
            {
                QTimer qs(g_qSubmit);
                if (g_nowEye)
                {
                    g_nowEye->GetDesc(&eyeDesc);
                    VrMirrorCapture(g_nowEye);
                    if (ReplayTakeNeedWait())
                        VrSubmitWait();  // the eye thread submitted last: one wait between submits
                    VrSubmitEye(g_nowEye);
                }
                g_nowEye = nullptr;
                VrSubmitWait();
            }
            // 90 Hz: stage 1 draws the frame once more into a target never submitted; stage 2 may hand
            // the eyes to the eye thread.
            ReplaySetDrawers(ReplayEyes, ReplayModel, ReplayOverlays);
            ReplayEndFrame(device, eyeDesc.Width ? g_nowW : 0, eyeDesc.Width ? g_nowH : 0, eyeDesc.Format);
        }

        HRESULT DrawEyesNow(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                            const void* data, UINT stride)
        {
            HRESULT hr = device->DrawPrimitiveUP(type, prims, data, stride);
            DCVR_LOG_FIRST(1, "stereo: eyes drawn with the game's draws on this thread");

            // GOG alternates two game targets, one per frame: the first draw
            // into the other one starts a new frame, so the eye target is done.
            static IDirect3DSurface9* s_lastGameRt = nullptr;
            IDirect3DSurface9* cur = nullptr;
            device->GetRenderTarget(0, &cur);
            if (cur)
            {
                // ... or, when GOG keeps drawing into one target (the intro video,
                // step 68), the first draw after two Presents.
                const bool switched = s_lastGameRt && cur != s_lastGameRt;
                if ((switched || g_presentsSinceEyeEnd >= 2) && !VrSubmitFromPresent())
                {
                    if (!switched)
                        DCVR_LOG_FIRST(3, "stereo: eye frame ended by Presents (no render-target switch)");
                    EndEyeFrameNow(device);
                    JoinBodyBuild();    // step 190
                    HeadCameraLatch();  // this frame's head pose, from the scene thread
                    StartBodyBuild();   // step 190: her model built alongside the game's draws
                    RecordFlat(g_eyeFrameNo, "-- eye frame starts; scene builds since the last latch: %d",
                               HeadCameraBuildsAtLatch());
                }
                s_lastGameRt = cur;
            }

            if (view.live)
            {
                const TlVertex* v = (const TlVertex*)data;
                const UINT n = VertexCount(type, prims);
                for (UINT i = 0; i < n; ++i)
                {
                    if (HasDepth(v[i].rhw))
                    {
                        VrNoteSceneDraw();
                        break;
                    }
                }
            }

            const bool threaded = ReplayThreaded();  // record only (90 Hz): the eye thread draws the eyes
            if (!g_nowEye && !threaded)
            {
                g_nowEye = VrNextEyeTarget(&g_nowW, &g_nowH);
                g_nowClear = true;
            }
            if ((!g_nowEye && !threaded) || !cur)
            {
                if (cur)
                    cur->Release();
                return hr;
            }
            D3DVIEWPORT9 vp;
            device->GetViewport(&vp);
            // Flat draws the game's own screen never shows (step 72): wholly outside
            // its target (a HUD element parked at x 3550+ of a 2560 target was drawn
            // as a dot and counted as text on screen, so modern movement kept
            // handing the stick back), and the cutscene letterbox bars (full-width
            // strips at the top / bottom edge; in the headset they floated as black
            // bars in the room).
            if (view.live && stride == sizeof(TlVertex) && vp.Width && vp.Height)
            {
                const TlVertex* v = (const TlVertex*)data;
                const UINT n = VertexCount(type, prims);
                bool flat = n > 0;
                float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
                for (UINT i = 0; i < n && flat; ++i)
                {
                    flat = v[i].rhw == 1.0f;
                    x0 = v[i].x < x0 ? v[i].x : x0;
                    x1 = v[i].x > x1 ? v[i].x : x1;
                    y0 = v[i].y < y0 ? v[i].y : y0;
                    y1 = v[i].y > y1 ? v[i].y : y1;
                }
                const float L = (float)vp.X, T = (float)vp.Y, R = L + vp.Width, B = T + vp.Height;
                const bool outside = x1 <= L || x0 >= R || y1 <= T || y0 >= B;
                const bool bar = x0 <= L + 2.0f && x1 >= R - 2.0f && (y0 <= T + 2.0f || y1 >= B - 2.0f) &&
                                 (y1 - y0) <= vp.Height * 0.2f;
                if (flat && bar)
                    g_letterboxTick = GetTickCount();  // step 133: a cutscene signal for head_camera
                const bool letterbox = g_config.hideLetterbox && bar;
                if (flat && (outside || letterbox))
                {
                    DCVR_LOG_FIRST(4, "stereo: flat draw not shown in the headset (%s, x %.0f..%.0f y %.0f..%.0f)",
                                   outside ? "outside the game's target" : "letterbox bar", x0, x1, y0, y1);
                    if (cur)
                        cur->Release();
                    return hr;
                }
            }
            IDirect3DSurface9* eyeDepth = VrEyeDepth();
            IDirect3DSurface9* oldDepth = nullptr;
            DWORD oldZ = 0, oldZWrite = 0, oldZFunc = 0;
            if (eyeDepth)
            {
                device->GetDepthStencilSurface(&oldDepth);
                device->GetRenderState(D3DRS_ZENABLE, &oldZ);
                device->GetRenderState(D3DRS_ZWRITEENABLE, &oldZWrite);
                device->GetRenderState(D3DRS_ZFUNC, &oldZFunc);
            }
            g_recDepth = eyeDepth != nullptr;
            if (!threaded)
                device->SetRenderTarget(0, g_nowEye);  // also sets the viewport to the whole target
            if (eyeDepth && !threaded)
                device->SetDepthStencilSurface(eyeDepth);
            if (g_nowClear && !threaded)
            {
                DWORD scissorOn = FALSE;
                device->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissorOn);
                device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
                device->Clear(0, nullptr, D3DCLEAR_TARGET | (eyeDepth ? D3DCLEAR_ZBUFFER : 0),
                              D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
                device->SetRenderState(D3DRS_SCISSORTESTENABLE, scissorOn);
                g_nowClear = false;
            }
            // Diagnosis mode 4: the eyes without textures or GOG's pixel shader.
            IDirect3DBaseTexture9* tex0 = nullptr;
            IDirect3DPixelShader9* ps = nullptr;
            const bool plain = VrSubmitMode() == 4;
            if (plain)
            {
                device->GetTexture(0, &tex0);
                device->GetPixelShader(&ps);
                device->SetTexture(0, nullptr);
                device->SetPixelShader(nullptr);
            }
            // Vertices GOG sent without depth (rhw 1: characters from the
            // shared vertex array, the shadow, effects) get it back from the
            // GTE hooks, looked up by screen position (depth_recover.h).
            const void* eyeData = data;
            bool decal = false;      // depth recovered near the centre: no depth test
            bool flatUi = false;     // a flat (2D) draw that is not a shadow: text, menus
            bool shadowShape = false;  // a flat quad under a character's feet
            bool shadowOnFloor = false;  // ... placed on the floor plane: depth-tested
            bool flatEffect = false;     // a flat effect given depth from exact GTE matches
            bool smallDecal = false;  // small draw with recovered depth (floor blood): test only, pulled
            if (view.live && stride == sizeof(TlVertex))
            {
                static std::vector<TlVertex> s_fixed;
                const UINT n = VertexCount(type, prims);
                s_fixed.assign((const TlVertex*)data, (const TlVertex*)data + n);
                // GOG's "no depth" placeholder is SZ 0xCCD = 3277, and a real vertex at
                // exactly 3277 units reads the same. In a triangle whose other corners
                // have real depth it is real (step 60: such a corner got z = 0 and its
                // quad covered everything nearby -- the "random box").
                if (type == D3DPT_TRIANGLELIST)
                {
                    const float kPlaceholder = kRhwNumerator / 3277.0f;
                    for (UINT t = 0; t + 2 < n; t += 3)
                    {
                        TlVertex* tri = &s_fixed[t];
                        const bool anyReal = HasDepth(tri[0].rhw) || HasDepth(tri[1].rhw) || HasDepth(tri[2].rhw);
                        if (!anyReal)
                            continue;
                        for (int k = 0; k < 3; ++k)
                            if (fabsf(tri[k].rhw - kPlaceholder) <= 2e-6f)
                                tri[k].rhw = kPlaceholder * (1.0f - 1e-5f);  // 3277, now accepted as depth
                    }
                }
                // Per-vertex lookup only for GOG's placeholder depth (0xCCD: vertices
                // the GTE projected). Flat vertices (rhw exactly 1: packets GOG never
                // gave a depth -- the shadow, text, effects) matched unrelated
                // geometry at the same pixel: the shadow quad tilted up over her feet
                // and PAUSE letters jumped to scene depths (step 57).
                for (TlVertex& v : s_fixed)
                {
                    float rhw;
                    if (!HasDepth(v.rhw) && v.rhw != 1.0f && DepthRecoverLookup(view, v.x, v.y, &rhw))
                        v.rhw = rhw;
                }
                // A vertex that was not found, or whose depth is far from the draw's
                // median (a hit on other geometry at that pixel), takes the median,
                // so a body stays in one piece (step 29: misses scattered parts of
                // Regina). Fewer than half found: the draw is not a 3D shape the GTE
                // drew (2D), so it keeps no depth.
                {
                    const TlVertex* orig = (const TlVertex*)data;
                    static std::vector<float> s_z;
                    s_z.clear();
                    unsigned depthless = 0;
                    for (UINT i = 0; i < n; ++i)
                    {
                        if (HasDepth(orig[i].rhw) || orig[i].rhw == 1.0f)
                            continue;  // native depth, or flat (handled below)
                        ++depthless;
                        if (HasDepth(s_fixed[i].rhw))
                            s_z.push_back(kRhwNumerator / s_fixed[i].rhw);
                    }
                    if (s_z.size() * 4 < depthless)
                    {
                        for (UINT i = 0; i < n; ++i)
                            if (orig[i].rhw != 1.0f)
                                s_fixed[i].rhw = orig[i].rhw;
                    }
                    else if (!s_z.empty())
                    {
                        if (n <= 18)
                            smallDecal = true;
                        std::nth_element(s_z.begin(), s_z.begin() + s_z.size() / 2, s_z.end());
                        const float med = s_z[s_z.size() / 2];
                        for (UINT i = 0; i < n; ++i)
                        {
                            if (HasDepth(orig[i].rhw) || orig[i].rhw == 1.0f)
                                continue;
                            const float z = HasDepth(s_fixed[i].rhw) ? kRhwNumerator / s_fixed[i].rhw : 0.0f;
                            if (z < med * 0.75f || z > med * 1.33f)
                                s_fixed[i].rhw = kRhwNumerator / med;
                        }
                    }
                }
                // Triangles still (partly) without depth are treated as ONE shape
                // per draw (the shadow is a 2-triangle quad, drawn in 3 passes):
                // one depth near its centre for all of them, so the quad cannot
                // split (step 20).
                // Flat draws (no depth at all): who drew them, and the shadow's mark.
                g_flatDiagKind = -1;
                g_flatDiagMarked = g_flatDiagNearFeet = g_flatDiagOnFloor = false;
                g_flatDiagPass = 0;
                g_flatDiagMode = 0;
                DumpRecorderIfCaptureStarted();
                bool allFlatOrig = n > 0;
                for (UINT i = 0; i < n && allFlatOrig; ++i)
                    allFlatOrig = ((const TlVertex*)data)[i].rhw == 1.0f;
                const int flatKind = allFlatOrig ? FlatHandlerKind() : 0;
                if (allFlatOrig)
                    g_flatDiagKind = flatKind;
                DWORD fsrc = 0, fdst = 0, fblend = 0;
                device->GetRenderState(D3DRS_ALPHABLENDENABLE, &fblend);
                device->GetRenderState(D3DRS_SRCBLEND, &fsrc);
                device->GetRenderState(D3DRS_DESTBLEND, &fdst);
                // The shadow's darkening pass: INVDESTCOLOR / ZERO (blend 10/1 in the
                // captures; step 65 tested DESTCOLOR = 9 and never matched -- step 67).
                const bool multiplyPass = fblend && fsrc == D3DBLEND_INVDESTCOLOR && fdst == D3DBLEND_ZERO;
                if (allFlatOrig && multiplyPass && flatKind != 1 && n <= 18)
                {
                    float mx = 0.0f, my = 0.0f;
                    for (UINT i = 0; i < n; ++i)
                    {
                        mx += s_fixed[i].x;
                        my += s_fixed[i].y;
                    }
                    g_marks[g_nextMark++ % 16] = {mx / n, my / n, g_eyeFrameNo};
                }
                // Step 181 (captures 50833, 56971: the "Save complete" banner and the overwrite question white
                // again): a darkened panel is invert / add / invert over one rectangle; the first two passes come
                // from the sprite handler (2D), the last from the polygon handler -- and as an invert pass it was
                // taken for a shadow and laid in the room as a decal. A flat pass over exactly the rectangle of
                // an invert pass the sprite handler drew this frame is that panel's: it stays 2D.
                bool panelPass = false;
                if (allFlatOrig && n >= 3)
                {
                    struct Rect
                    {
                        float x0, y0, x1, y1;
                        unsigned frame;
                    };
                    static Rect s_panels[16];
                    static unsigned s_nextPanel = 0;
                    Rect r = {1e30f, 1e30f, -1e30f, -1e30f, g_eyeFrameNo};
                    for (UINT i = 0; i < n; ++i)
                    {
                        r.x0 = s_fixed[i].x < r.x0 ? s_fixed[i].x : r.x0;
                        r.y0 = s_fixed[i].y < r.y0 ? s_fixed[i].y : r.y0;
                        r.x1 = s_fixed[i].x > r.x1 ? s_fixed[i].x : r.x1;
                        r.y1 = s_fixed[i].y > r.y1 ? s_fixed[i].y : r.y1;
                    }
                    const bool sized = r.x1 - r.x0 > 16.0f * view.scaleX && r.y1 - r.y0 > 8.0f * view.scaleX;
                    if (flatKind == 1 && multiplyPass && sized)
                        s_panels[s_nextPanel++ % 16] = r;
                    else if (flatKind != 1 && sized)
                        for (const Rect& q : s_panels)
                            if (q.frame == g_eyeFrameNo && fabsf(q.x0 - r.x0) < 2.0f && fabsf(q.y0 - r.y0) < 2.0f &&
                                fabsf(q.x1 - r.x1) < 2.0f && fabsf(q.y1 - r.y1) < 2.0f)
                            {
                                panelPass = true;
                                DCVR_LOG_FIRST(3, "stereo: a panel's last pass (handler %d) kept 2D with its first", flatKind);
                            }
                }
                if (type == D3DPT_TRIANGLELIST && n <= 18 && !panelPass)
                {
                    float cx = 0.0f, cy = 0.0f;
                    unsigned corners = 0;
                    for (UINT t = 0; t + 2 < n; t += 3)
                    {
                        const TlVertex* tri = &s_fixed[t];
                        if (tri[0].rhw != 1.0f && tri[1].rhw != 1.0f && tri[2].rhw != 1.0f)
                            continue;  // only shapes with no SZ at all (the shadow)
                        for (int k = 0; k < 3; ++k, ++corners)
                        {
                            cx += tri[k].x;
                            cy += tri[k].y;
                        }
                    }
                    // The shadow is drawn in several passes (separate draws): every pass
                    // around the same centre in this frame takes the same depth, or
                    // the passes no longer cancel (step 31: a light square). A miss
                    // keeps the last depth found for a moment.
                    static float s_lastRhw = 0.0f;
                    static DWORD s_lastTick = 0;
                    struct Shape
                    {
                        float x, y, rhw;
                        unsigned frame;
                    };
                    static Shape s_shapes[8];
                    static unsigned s_nextShape = 0;
                    float rhw = 0.0f;
                    bool found = false;
                    // Only a flat quad under a character's feet is a shadow; anything else
                    // flat (text, menus, effects) stays on the 2D layer.
                    // A shadow pass: a polygon (not a sprite), under a character's feet,
                    // at a spot where the shadow's multiply pass is drawn (step 65: shells
                    // near her feet passed as shadows and were laid on the floor far away).
                    bool marked = multiplyPass;
                    if (corners && !marked)
                    {
                        const float tol = 8.0f * view.scaleX;
                        for (const ShadowMark& m : g_marks)
                            if ((m.frame == g_eyeFrameNo || m.frame + 1 == g_eyeFrameNo) &&
                                fabsf(m.x - cx / corners) < tol && fabsf(m.y - cy / corners) < tol)
                                marked = true;
                    }
                    // The multiply pass is used only by shadows, so a polygon at a marked
                    // spot is a shadow even if the feet check disagrees (step 66: in the
                    // fixed-camera view the check failed and the shadow broke apart).
                    const bool nearFeet = corners ? HeadCameraNearFeet(view, cx / corners, cy / corners) : false;
                    g_flatDiagKind = flatKind;
                    g_flatDiagMarked = marked;
                    g_flatDiagNearFeet = nearFeet;
                    g_flatDiagCx = corners ? cx / corners : 0.0f;
                    g_flatDiagCy = corners ? cy / corners : 0.0f;
                    // A blood pool (step 78, burst 2866): a sprite-handler quad, alpha
                    // blended, under a character near a shadow pass, followed by a blend
                    // 5/2 pass at the same corners. Left 2D it stayed on the screen as
                    // the head moved, and counted as text. Its dark passes are a shadow
                    // with their own, smaller corners: from a fixed camera this quad is
                    // 15 PS1 px off their centre and 236 wide (burst 4459). Dialogue
                    // boxes are wider. With the pool's character out of sight there is no
                    // shadow to go by (burst 3638, 279 wide, under a dinosaur behind the
                    // head), but text and boxes are upright rectangles and a floor quad
                    // turned to the view is not.
                    bool floorSprite = false;
                    if (corners && n == 6 && flatKind != 2 && fblend && fsrc == D3DBLEND_SRCALPHA &&
                        fdst == D3DBLEND_INVSRCALPHA && DepthRecoverLive())
                    {
                        const float dx1 = fabsf(s_fixed[1].x - s_fixed[0].x), dy1 = fabsf(s_fixed[1].y - s_fixed[0].y);
                        const float dx2 = fabsf(s_fixed[2].x - s_fixed[0].x), dy2 = fabsf(s_fixed[2].y - s_fixed[0].y);
                        const float slant = 2.0f * view.scaleX;
                        const bool turned = (dx1 > slant && dy1 > slant) || (dx2 > slant && dy2 > slant);
                        const float tol = 24.0f * view.scaleX;
                        bool nearMark = marked;
                        for (const ShadowMark& m : g_marks)
                            if ((m.frame == g_eyeFrameNo || m.frame + 1 == g_eyeFrameNo) &&
                                fabsf(m.x - cx / corners) < tol && fabsf(m.y - cy / corners) < tol)
                                nearMark = true;
                        float x0 = s_fixed[0].x, x1 = s_fixed[0].x;
                        for (UINT i = 1; i < n; ++i)
                        {
                            x0 = s_fixed[i].x < x0 ? s_fixed[i].x : x0;
                            x1 = s_fixed[i].x > x1 ? s_fixed[i].x : x1;
                        }
                        floorSprite = turned || (nearFeet && nearMark && x1 - x0 < 280.0f * view.scaleX);
                        if (floorSprite)
                            g_flatDiagMarked = marked = true;
                    }
                    // The same three passes (10/1, 5/2, 10/1) also darken menu panels. Nothing
                    // is on a floor with no scene, and an upright box this wide is a panel:
                    // laid out as a shadow, one pass of the three left the other inverted, a
                    // white box on the load screen (burst 426). The feet there were stale.
                    if (corners && !floorSprite)
                    {
                        const float dx1 = fabsf(s_fixed[1].x - s_fixed[0].x), dy1 = fabsf(s_fixed[1].y - s_fixed[0].y);
                        const float dx2 = fabsf(s_fixed[2].x - s_fixed[0].x), dy2 = fabsf(s_fixed[2].y - s_fixed[0].y);
                        const float slant = 2.0f * view.scaleX;
                        const bool upright = !((dx1 > slant && dy1 > slant) || (dx2 > slant && dy2 > slant));
                        const float wide = dx1 > dx2 ? dx1 : dx2;
                        if (!DepthRecoverLive() || (n == 6 && upright && wide > 200.0f * view.scaleX))
                            marked = false;
                    }
                    if (corners && ((flatKind == 1 && !floorSprite) || !marked))
                    {
                        corners = 0;
                        flatUi = true;
                    }
                    else if (corners)
                        shadowShape = true;
                    // The shadow on the floor plane (step 59): every flat corner gets the
                    // depth where its ray meets the floor under the character, and the
                    // shadow is depth-tested. Drawn without a test (game order) its
                    // floor-textured passes landed after her shins in some frames and
                    // painted the floor over her legs.
                    if (corners)
                    {
                        static std::vector<float> s_floor;
                        s_floor.assign(n, 0.0f);
                        bool onFloor = true;
                        for (UINT i = 0; i < n && onFloor; ++i)
                            if (s_fixed[i].rhw == 1.0f)
                                onFloor = HeadCameraFloorRhw(view, cx / corners, cy / corners, s_fixed[i].x,
                                                             s_fixed[i].y, &s_floor[i]);
                        // A shadow covers a real patch of floor (~30 cm or more); a letter
                        // near her feet on screen laid on the floor is a few centimetres
                        // (step 60: PAUSE / option text split and moved).
                        if (onFloor)
                        {
                            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
                            for (UINT i = 0; i < n; ++i)
                            {
                                if (s_fixed[i].rhw != 1.0f)
                                    continue;
                                float p[3];
                                Unproject(view, s_fixed[i].x, s_fixed[i].y, s_floor[i], p);
                                for (int k = 0; k < 3; ++k)
                                {
                                    lo[k] = p[k] < lo[k] ? p[k] : lo[k];
                                    hi[k] = p[k] > hi[k] ? p[k] : hi[k];
                                }
                            }
                            const float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
                            if (dx * dx + dy * dy + dz * dz < 300.0f * 300.0f)
                            {
                                onFloor = false;
                                corners = 0;
                                shadowShape = false;
                                flatUi = true;
                            }
                        }
                        g_flatDiagOnFloor = onFloor;
                        if (onFloor)
                        {
                            for (UINT i = 0; i < n; ++i)
                                if (s_fixed[i].rhw == 1.0f)
                                    s_fixed[i].rhw = s_floor[i];
                            shadowOnFloor = true;
                            corners = 0;  // done: skip the one-depth fallback below
                        }
                    }
                    if (corners)
                    {
                        cx /= corners;
                        cy /= corners;
                        const float tol = 4.0f * view.scaleX;  // 4 PS1 px
                        for (const Shape& sh : s_shapes)
                        {
                            if (sh.frame == g_eyeFrameNo && fabsf(sh.x - cx) < tol && fabsf(sh.y - cy) < tol)
                            {
                                rhw = sh.rhw;
                                found = true;
                                break;
                            }
                        }
                        if (!found && DepthRecoverLookupNear(view, cx, cy, &rhw))
                        {
                            found = true;
                            s_shapes[s_nextShape++ % 8] = {cx, cy, rhw, g_eyeFrameNo};
                        }
                    }
                    if (found)
                    {
                        s_lastRhw = rhw;
                        s_lastTick = GetTickCount();
                    }
                    else if (corners && s_lastRhw > 0.0f && GetTickCount() - s_lastTick < 200)
                    {
                        rhw = s_lastRhw;
                        found = true;
                    }
                    if (found)
                    {
                        decal = true;
                        for (UINT t = 0; t + 2 < n; t += 3)
                        {
                            TlVertex* tri = &s_fixed[t];
                            if (tri[0].rhw == 1.0f || tri[1].rhw == 1.0f || tri[2].rhw == 1.0f)
                                tri[0].rhw = tri[1].rhw = tri[2].rhw = rhw;
                        }
                    }
                    // Step 73: every pass of one shadow (same corners, same eye frame) gets
                    // the FIRST pass's result. The first pass inverts the floor
                    // (INVDESTCOLOR) and the next ones darken it back; a pass placed
                    // differently (a 2D fallback, a different depth) left the inverted pass
                    // alone: a white patch beside her (burst 9062). A shadow that cannot be
                    // placed at all is no longer drawn 2D on the screen: it is hidden.
                    // Step 75: a pass at exactly the corners of a shadow already placed this
                    // eye frame belongs to it whatever the stack scan says -- the middle
                    // pass (blend 5/2) of a shadow was sometimes seen as a sprite (handler
                    // 1), drawn 2D, and the inverting pass was left alone (bursts 9608,
                    // 8179 flight recorder).
                    if (allFlatOrig && n <= 18)
                    {
                        struct Pass
                        {
                            float x[18], y[18], rhw[18];
                            UINT n;
                            unsigned frame;
                            int mode;  // 1 on the floor, 2 one depth (decal), 3 hidden
                        };
                        static Pass s_pass[4];
                        static unsigned s_nextPass = 0;
                        const Pass* hit = nullptr;
                        for (const Pass& pp : s_pass)
                        {
                            if (pp.n != n || pp.frame != g_eyeFrameNo || !pp.mode)
                                continue;
                            bool same = true;
                            for (UINT i = 0; i < n && same; ++i)
                                same = fabsf(pp.x[i] - s_fixed[i].x) < 0.5f && fabsf(pp.y[i] - s_fixed[i].y) < 0.5f;
                            if (same)
                            {
                                hit = &pp;
                                break;
                            }
                        }
                        const bool shadowGroup = hit || (marked && (flatKind != 1 || (floorSprite && shadowOnFloor)));
                        if (shadowGroup)
                        {
                        int mode = 0;
                        if (hit)
                        {
                            mode = hit->mode;
                            g_flatDiagPass = 2;
                            for (UINT i = 0; i < n; ++i)
                                s_fixed[i].rhw = hit->rhw[i];
                        }
                        else
                        {
                            mode = shadowOnFloor ? 1 : (decal ? 2 : 3);
                            const bool soft = mode == 1 && g_config.softShadows && RecordSoftShadow(view, s_fixed.data(), n);
                            if (soft)
                                mode = 3;  // drawn soft after the scene; the game's passes are hidden
                            g_flatDiagPass = 1;
                            Pass& np = s_pass[s_nextPass++ % 4];
                            np.n = n;
                            np.frame = g_eyeFrameNo;
                            np.mode = mode;
                            for (UINT i = 0; i < n; ++i)
                            {
                                np.x[i] = s_fixed[i].x;
                                np.y[i] = s_fixed[i].y;
                                np.rhw[i] = mode == 3 ? kRhwNumerator / 1000.0f : s_fixed[i].rhw;
                            }
                            if (mode == 3 && !soft)
                            {
                                ProblemNote(PShadowHidden);
                                DCVR_LOG_FIRST(10, "stereo: a shadow could not be placed on the floor -- hidden, not drawn 2D");
                            }
                        }
                        g_flatDiagMode = mode;
                        {
                            const float gx = s_fixed[0].x, gy = s_fixed[0].y;
                            int k = 0;
                            for (; k < g_groupCount; ++k)
                                if (fabsf(g_groups[k].x - gx) < 0.5f && fabsf(g_groups[k].y - gy) < 0.5f)
                                    break;
                            if (k == g_groupCount && g_groupCount < 8)
                                g_groups[g_groupCount++] = {gx, gy, 0, mode};
                            if (k < g_groupCount)
                                ++g_groups[k].passes;
                        }
                        flatUi = false;
                        shadowShape = true;
                        shadowOnFloor = mode == 1 || mode == 3;
                        decal = mode == 2;
                        if (mode == 3)
                        {
                            // Collapsed to one point: nothing is drawn.
                            for (UINT i = 0; i < n; ++i)
                            {
                                s_fixed[i].x = s_fixed[0].x;
                                s_fixed[i].y = s_fixed[0].y;
                                s_fixed[i].rhw = kRhwNumerator / 1000.0f;
                            }
                        }
                        }
                    }
                }
                // Safety net (step 60): in a triangle with real depth, a corner still
                // without depth takes the mean of the others -- never z = 0 (the
                // nearest value), which threw the polygon in front of everything.
                if (type == D3DPT_TRIANGLELIST && !flatUi)
                {
                    for (UINT t = 0; t + 2 < n; t += 3)
                    {
                        TlVertex* tri = &s_fixed[t];
                        float sum = 0.0f;
                        int have = 0;
                        for (int k = 0; k < 3; ++k)
                            if (HasDepth(tri[k].rhw))
                            {
                                sum += kRhwNumerator / tri[k].rhw;
                                ++have;
                            }
                        if (have == 0 || have == 3)
                            continue;
                        const float rhw = kRhwNumerator / (sum / have);
                        for (int k = 0; k < 3; ++k)
                            if (!HasDepth(tri[k].rhw))
                                tri[k].rhw = rhw;
                    }
                }
                eyeData = s_fixed.data();
                // Flat draws that are not shadows mean text / a menu is on screen
                // (modern movement hands the stick back as a d-pad, step 57).
                if (!flatUi && !shadowShape)
                {
                    bool allFlat = n > 0;
                    for (UINT i = 0; i < n && allFlat; ++i)
                        allFlat = ((const TlVertex*)data)[i].rhw == 1.0f;
                    flatUi = allFlat;
                }
                bool bigPanel = panelPass;
                // Game effects (muzzle flash and smoke, shells, bullet hits) are flat
                // too -- GOG gave that code no depth -- but their corners, or each
                // quad's centre for a billboard, are points the GTE projected this
                // frame: exactly on a recorded key. Text glyphs (PS1 sprites) never
                // are. Every quad must match, else the draw stays 2D (step 64).
                // A light (step 78, keypads): several quads, one over the other, round one
                // point. They all take that point's depth; looked up quad by quad they
                // fell back to whatever was farthest near it, 8 m behind the keypad in
                // some frames (bursts 2019, 2866).
                // Step 171 (captures 31311, 31351: the save screens' panel white and inverted): the game darkens a
                // panel in three passes, invert / add / invert (blend 10/1, 5/2, 10/1); the last came from the
                // polygon handler, found depth behind it and went into the room as an effect, so the screen stayed
                // inverted. Capture 47586 (the code disc screen): its left picture went into the room the same way
                // and moved apart from the rest as the head turned. A flat draw over 30% of the screen wide and a
                // third high that is not additive (glows and flashes are 5/2) is a panel, never an effect.
                if (flatUi && n >= 3)
                {
                    float bx0 = 1e30f, bx1 = -1e30f, by0 = 1e30f, by1 = -1e30f;
                    for (UINT i = 0; i < n; ++i)
                    {
                        bx0 = s_fixed[i].x < bx0 ? s_fixed[i].x : bx0;
                        bx1 = s_fixed[i].x > bx1 ? s_fixed[i].x : bx1;
                        by0 = s_fixed[i].y < by0 ? s_fixed[i].y : by0;
                        by1 = s_fixed[i].y > by1 ? s_fixed[i].y : by1;
                    }
                    const bool additive = fblend && fdst == D3DBLEND_ONE;
                    if (!additive && view.scaleX > 0.0f && view.scaleY > 0.0f && bx1 - bx0 > 96.0f * view.scaleX &&
                        by1 - by0 > 80.0f * view.scaleY)
                    {
                        bigPanel = true;
                        DCVR_LOG_FIRST(3, "stereo: a flat draw %.0f x %.0f (handler %d) kept 2D as a panel", bx1 - bx0,
                                       by1 - by0, flatKind);
                    }
                }
                if (flatUi && !bigPanel && flatKind == 2 && type == D3DPT_TRIANGLELIST && n >= 12 && n % 6 == 0 && DepthRecoverLive())
                {
                    float cx0 = 0.0f, cy0 = 0.0f;
                    bool same = true;
                    for (UINT g0 = 0; g0 < n && same; g0 += 6)
                    {
                        float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
                        for (UINT i = g0; i < g0 + 6; ++i)
                        {
                            x0 = s_fixed[i].x < x0 ? s_fixed[i].x : x0;
                            x1 = s_fixed[i].x > x1 ? s_fixed[i].x : x1;
                            y0 = s_fixed[i].y < y0 ? s_fixed[i].y : y0;
                            y1 = s_fixed[i].y > y1 ? s_fixed[i].y : y1;
                        }
                        const float qx = (x0 + x1) * 0.5f, qy = (y0 + y1) * 0.5f;
                        if (!g0)
                        {
                            cx0 = qx;
                            cy0 = qy;
                        }
                        same = fabsf(qx - cx0) < 2.0f * view.scaleX && fabsf(qy - cy0) < 2.0f * view.scaleY;
                    }
                    float rhw = 0.0f;
                    if (same && DepthRecoverLookupNearest(view, cx0, cy0, &rhw))
                    {
                        for (UINT i = 0; i < n; ++i)
                            s_fixed[i].rhw = rhw;
                        flatUi = false;
                        flatEffect = true;
                    }
                }
                if (flatUi && !bigPanel && flatKind != 1 && type == D3DPT_TRIANGLELIST && DepthRecoverLive() && n >= 3)
                {
                    const UINT group = (n % 6 == 0) ? 6 : 3;
                    static std::vector<float> s_eff;
                    s_eff.assign(n, 0.0f);
                    bool ok = true;
                    for (UINT g0 = 0; g0 < n && ok; g0 += group)
                    {
                        // Corners first.
                        bool corners = true;
                        float zMin = 1e30f, zMax = 0.0f;
                        for (UINT i = g0; i < g0 + group && corners; ++i)
                        {
                            corners = DepthRecoverLookupExact(view, s_fixed[i].x, s_fixed[i].y, &s_eff[i]);
                            if (corners)
                            {
                                const float z = kRhwNumerator / s_eff[i];
                                zMin = z < zMin ? z : zMin;
                                zMax = z > zMax ? z : zMax;
                            }
                        }
                        if (corners && zMax <= zMin * 1.25f)
                            continue;
                        // A billboard: its centre (the middle of its bounding box).
                        float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
                        for (UINT i = g0; i < g0 + group; ++i)
                        {
                            x0 = s_fixed[i].x < x0 ? s_fixed[i].x : x0;
                            x1 = s_fixed[i].x > x1 ? s_fixed[i].x : x1;
                            y0 = s_fixed[i].y < y0 ? s_fixed[i].y : y0;
                            y1 = s_fixed[i].y > y1 ? s_fixed[i].y : y1;
                        }
                        float rhw = 0.0f;
                        const float qx = (x0 + x1) * 0.5f, qy = (y0 + y1) * 0.5f;
                        ok = DepthRecoverLookupExact(view, qx, qy, &rhw);
                        if (!ok && flatKind == 2)
                            ok = DepthRecoverLookupCentre(view, qx, qy, &rhw);
                        // A polygon effect (flatKind 2) that is not on GTE points: near a
                        // character (shells, muzzle smoke) her depth there; else the
                        // surface behind it (bullet hits on walls and the floor).
                        if (!ok && flatKind == 2)
                            ok = HeadCameraNearCharacterRhw(view, qx, qy, &rhw) || DepthRecoverLookupNear(view, qx, qy, &rhw);
                        for (UINT i = g0; i < g0 + group; ++i)
                            s_eff[i] = rhw;
                    }
                    if (ok)
                    {
                        for (UINT i = 0; i < n; ++i)
                            s_fixed[i].rhw = s_eff[i];
                        flatUi = false;
                        flatEffect = true;
                    }
                }
                if (flatUi && DepthRecoverLive() && flatKind != 2)
                {
                    g_uiDrawsThisFrame = g_uiDrawsThisFrame + 1;
                    g_uiVertsThisFrame = g_uiVertsThisFrame + n;
                }
                g_drawIsUi = flatUi;
                if (allFlatOrig && n <= 24)
                {
                    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
                    for (UINT i = 0; i < n; ++i)
                    {
                        x0 = s_fixed[i].x < x0 ? s_fixed[i].x : x0;
                        x1 = s_fixed[i].x > x1 ? s_fixed[i].x : x1;
                        y0 = s_fixed[i].y < y0 ? s_fixed[i].y : y0;
                        y1 = s_fixed[i].y > y1 ? s_fixed[i].y : y1;
                    }
                    const float z0 = HasDepth(s_fixed[0].rhw) ? kRhwNumerator / s_fixed[0].rhw : 0.0f;
                    RecordFlat(g_eyeFrameNo,
                               "n=%u x %.0f..%.0f y %.0f..%.0f blend %u/%u handler %d marked %d nearFeet %d onFloor %d "
                               "pass %d mode %d -> %s z0 %.0f live %d",
                               n, x0, x1, y0, y1, fblend ? fsrc : 0, fblend ? fdst : 0, flatKind, g_flatDiagMarked,
                               g_flatDiagNearFeet, g_flatDiagOnFloor, g_flatDiagPass, g_flatDiagMode,
                               flatUi ? "2D" : (shadowOnFloor ? "floor" : (decal ? "decal" : (flatEffect ? "effect" : "other"))),
                               z0, DepthRecoverLive() ? 1 : 0);
                }
            }
            struct UiReset
            {
                ~UiReset() { g_drawIsUi = false; }
            } uiReset;
            if (!eyeDepth)
            {
                DrawBothEyes(device, view, type, prims, eyeData, stride, g_nowW, g_nowH, true);
            }
            else
            {
                // 2D draws (menus, rhw 1 throughout): no depth test. The recovered
                // shadow: no depth test either (its one recovered depth can land
                // behind the floor and flicker), drawn in the game's order as before.
                bool anyDepth = false;
                const TlVertex* tv = (const TlVertex*)eyeData;
                const UINT nv = VertexCount(type, prims);
                for (UINT i = 0; i < nv && !anyDepth; ++i)
                    anyDepth = HasDepth(tv[i].rhw);
                // GOG draws nearly everything with SRCALPHA/INVSRCALPHA, solid or
                // see-through (log, step 27), so that mode is split per pixel by
                // alpha: opaque texels write depth, the rest (glass, empty texels)
                // only test. Multiply/additive decals test only, pulled 1% nearer
                // so they win against the floor they lie on.
                DWORD blend = FALSE, srcB = D3DBLEND_ONE, dstB = D3DBLEND_ZERO, op = D3DBLENDOP_ADD;
                device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
                device->GetRenderState(D3DRS_SRCBLEND, &srcB);
                device->GetRenderState(D3DRS_DESTBLEND, &dstB);
                device->GetRenderState(D3DRS_BLENDOP, &op);
                const bool opaque = !blend || (op == D3DBLENDOP_ADD && srcB == D3DBLEND_ONE && dstB == D3DBLEND_ZERO);
                const bool split = blend && op == D3DBLENDOP_ADD && srcB == D3DBLEND_SRCALPHA &&
                                   dstB == D3DBLEND_INVSRCALPHA;
                DWORD oldAt = FALSE, oldAref = 0, oldAfunc = D3DCMP_ALWAYS;
                device->GetRenderState(D3DRS_ALPHATESTENABLE, &oldAt);
                device->GetRenderState(D3DRS_ALPHAREF, &oldAref);
                device->GetRenderState(D3DRS_ALPHAFUNC, &oldAfunc);
                device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
                // Draw order within a tolerance (step 37): the PS1 game resolves
                // details lying on a surface (frames, panels, decals) by draw order;
                // with a depth buffer they tied with the surface and flickered. The
                // colour pass is tested [vr] depth_tolerance nearer than it is and
                // writes no depth; a depth-only pass then writes the true depth. Real
                // occlusion (more than the tolerance apart) still works; near-ties go
                // to the later draw, as on the PS1.
                // Small draws (blood and other decals; also the pieces characters are
                // drawn in) win coplanar ties whatever the draw order, which the game
                // re-sorts from the head every frame (step 60: blood sank under the
                // floor when the floor came later). Applied to the test and the depth
                // write alike; the draw-order tolerance stays below it.
                // Step 181 (capture 75607: panels' three lights flickering, mostly unlit): additive glows lie on
                // the surface they light, often in draws of more than 18 vertices that missed the decal pull and
                // tied with the panel. An additive draw always takes the decal pull (a glow hides nothing).
                const bool glow = blend && dstB == D3DBLEND_ONE && op == D3DBLENDOP_ADD;
                const float prio = ((nv <= 18 || glow) && !shadowOnFloor) ? 1.0f - g_config.vrDecalPriority : 1.0f;
                const float tolPull = (1.0f - g_config.vrDepthTolerance) * prio;
                if (CaptureActive())
                {
                    // What the mod did with this draw (step 53).
                    const TlVertex* ov = (const TlVertex*)data;
                    unsigned native = 0, placeholder = 0, flat = 0, recovered = 0;
                    float zMin = 1e9f, zMax = 0.0f;
                    for (UINT i = 0; i < nv; ++i)
                    {
                        const float orhw = ov[i].rhw;
                        if (HasDepth(orhw))
                            ++native;
                        else if (orhw == 1.0f)
                            ++flat;
                        else
                            ++placeholder;
                        if (!HasDepth(orhw) && HasDepth(tv[i].rhw))
                            ++recovered;
                        if (HasDepth(tv[i].rhw))
                        {
                            const float z = kRhwNumerator / tv[i].rhw;
                            zMin = z < zMin ? z : zMin;
                            zMax = z > zMax ? z : zMax;
                        }
                    }
                    CaptureLine("    vr: %s verts=%u native=%u placeholder=%u flat=%u recovered=%u z=%.0f..%.0f blend=%lu/%lu/%lu "
                                "op=%lu%s",
                                flatEffect ? "effect(depth from GTE points)"
                                : shadowOnFloor ? "shadow-on-floor(z test, no write)"
                                : (!anyDepth || decal) ? (decal ? "shadow-decal(no z test)" : "2D(no z test)")
                                                     : (opaque ? "opaque(z test+write)"
                                                               : (split ? "alpha-split(z test, write opaque texels)"
                                                                        : "see-through(z test only)")),
                                nv, native, placeholder, flat, recovered, zMin < 1e9f ? zMin : 0.0f, zMax, blend, srcB, dstB,
                                op, smallDecal ? " small-recovered" : "");
                    if (g_flatDiagKind >= 0)
                        CaptureLine("    vr-flat: handler %s, multiply mark %d, near feet %d, on floor %d",
                                    g_flatDiagKind == 1 ? "sprite" : (g_flatDiagKind == 2 ? "polygon" : "unknown"),
                                    g_flatDiagMarked, g_flatDiagNearFeet, g_flatDiagOnFloor);
                    if (g_flatDiagKind >= 0 && g_flatDiagOnFloor)
                    {
                        char diag[1024];
                        HeadCameraShadowDiag(view, g_flatDiagCx, g_flatDiagCy, diag, sizeof(diag));
                        CaptureLine("    vr-shadow: %s", diag);
                    }
                }
                if (anyDepth && !decal && type == D3DPT_TRIANGLELIST && HeadCameraChase())
                    HeadCameraTestDraw(view, prims, eyeData, stride, opaque || split);
                DWORD oldColourWrite = 0xF;
                device->GetRenderState(D3DRS_COLORWRITEENABLE, &oldColourWrite);
                if (shadowOnFloor)
                {
                    // On the floor plane, a little in front of it; characters and
                    // furniture in front always win, whatever the draw order.
                    device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
                    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
                    DrawBothEyes(device, view, type, prims, eyeData, stride, g_nowW, g_nowH, true, 0.99f);
                }
                else if (!anyDepth || decal)
                {
                    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
                    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
                    // Text and menus wait for the end of the frame (step 133, [vr] text_last).
                    // Not in a scene without her (step 139, capture 2581): there the game draws its 2D
                    // first and a figure over it, so it keeps the game's order.
                    const bool held = g_drawIsUi && !decal && g_config.vrTextLast && HeadCameraPlayerInScene() &&
                                      stride == sizeof(TlVertex) &&
                                      DeferDraw(device, view, type, prims, eyeData, nv, 1.0f,
                                                blend ? srcB : (DWORD)D3DBLEND_ONE, blend ? dstB : (DWORD)D3DBLEND_ZERO,
                                                blend ? op : (DWORD)D3DBLENDOP_ADD, true);
                    if (!held)
                        DrawBothEyes(device, view, type, prims, eyeData, stride, g_nowW, g_nowH, true);
                }
                else
                {
                    device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
                    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
                    // Depth before colour (step 128): one game draw holds many polygons
                    // (a texture's worth); with colour first, a far polygon later in the
                    // same draw painted over a near one (a wall band showing the wall
                    // behind, 4283; one box's side over the box in front, 4357). The depth
                    // pass first, then the colour pass tested against it pulled by the
                    // tolerance: near-ties with earlier draws still go to this draw.
                    const bool depthFirst = g_config.vrDepthFirst && (opaque || split);
                    for (int pass = depthFirst ? 0 : 1; pass < 3; ++pass)
                    {
                    if (pass == 1)
                    {
                    const bool deferred = !opaque && !split && !plain && stride == sizeof(TlVertex) &&
                                          DeferDraw(device, view, type, prims, eyeData, nv, tolPull, srcB, dstB, op);
                    if (!deferred)
                        DrawBothEyes(device, view, type, prims, eyeData, stride, g_nowW, g_nowH, true, tolPull);
                    continue;
                    }
                    if ((pass == 0) != depthFirst)
                        continue;
                    // Depth: opaque draws, and the opaque texels of SRCALPHA/INVSRCALPHA
                    // draws (glass and empty texels write none). Multiply/additive: none.
                    if (opaque || split)
                    {
                        if (split)
                        {
                            device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
                            device->SetRenderState(D3DRS_ALPHAREF, 0xF0);
                            device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
                        }
                        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
                        device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
                        DrawBothEyes(device, view, type, prims, eyeData, stride, g_nowW, g_nowH, true, prio);
                        device->SetRenderState(D3DRS_COLORWRITEENABLE, oldColourWrite);
                        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
                        device->SetRenderState(D3DRS_ALPHATESTENABLE, oldAt);
                        device->SetRenderState(D3DRS_ALPHAREF, oldAref);
                        device->SetRenderState(D3DRS_ALPHAFUNC, oldAfunc);
                    }
                    }
                }
                if (anyDepth)
                {
                    // Log each blend mode seen on 3D draws once (bug-report aid).
                    static DWORD s_seen[16];
                    static unsigned s_nSeen = 0;
                    const DWORD key = (blend ? 0x80000000u : 0) | (op << 16) | (srcB << 8) | dstB;
                    bool known = false;
                    for (unsigned k = 0; k < s_nSeen && !known; ++k)
                        known = s_seen[k] == key;
                    if (!known && s_nSeen < 16)
                    {
                        s_seen[s_nSeen++] = key;
                        Log("depth: 3D blend mode seen: blend=%lu op=%lu src=%lu dst=%lu -> %s", blend, op, srcB, dstB,
                            opaque ? "writes depth" : split ? "opaque texels write depth" : "decal, tests only");
                    }
                }
                device->SetRenderState(D3DRS_ALPHATESTENABLE, oldAt);
                device->SetRenderState(D3DRS_ALPHAREF, oldAref);
                device->SetRenderState(D3DRS_ALPHAFUNC, oldAfunc);
                device->SetRenderState(D3DRS_ZENABLE, oldZ);
                device->SetRenderState(D3DRS_ZWRITEENABLE, oldZWrite);
                device->SetRenderState(D3DRS_ZFUNC, oldZFunc);
            }
            if (plain)
            {
                device->SetTexture(0, tex0);
                device->SetPixelShader(ps);
                if (tex0)
                    tex0->Release();
                if (ps)
                    ps->Release();
            }
            device->SetRenderTarget(0, cur);
            if (eyeDepth)
            {
                device->SetDepthStencilSurface(oldDepth);
                if (oldDepth)
                    oldDepth->Release();
            }
            device->SetViewport(&vp);
            cur->Release();
            return hr;
        }
    }

    void StereoTimingTake(float ms[4], unsigned* eyeDraws)
    {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        const double k = 1000.0 / (double)f.QuadPart;
        ms[0] = (float)(g_qEyes * k);
        ms[1] = (float)(g_qFlush * k);
        ms[2] = (float)(g_qOverlay * k);
        ms[3] = (float)(g_qSubmit * k);
        *eyeDraws = g_nEyeDraws;
        g_qEyes = g_qFlush = g_qOverlay = g_qSubmit = 0;
        g_nEyeDraws = 0;
    }

    bool StereoVideoThisFrame()
    {
        return g_videoThisFrame;
    }

    bool StereoUiVisible()
    {
        return g_uiVisible;
    }

    bool StereoLetterboxRecent()
    {
        const DWORD t = g_letterboxTick;
        return t && GetTickCount() - t < 300;
    }

    void StereoDropDeferred()
    {
        DropDeferred();
    }

    void StereoVideoFrame(IDirect3DDevice9* device, IDirect3DSurface9* videoSurface, unsigned rtW, unsigned rtH)
    {
        // The game copies each decoded video frame (640x480) into its target with
        // StretchRect; nothing is drawn, so the eyes never saw the video (step 69).
        // Here the video texture is drawn as one quad onto the world-fixed screen in
        // the eye target -- read as a texture like any game draw; GOG's targets are
        // never copied.
        if (!StereoVr() || g_config.vrEyeFrames || !videoSurface || !rtW || !rtH)
            return;
        ReplayNoteVideo();
        if (ReplayThreaded() && !ReplayGoLive("a video"))
            return;
        IDirect3DTexture9* tex = nullptr;
        if (FAILED(videoSurface->GetContainer(__uuidof(IDirect3DTexture9), (void**)&tex)) || !tex)
        {
            DCVR_LOG_FIRST(1, "stereo: video surface is not a texture level; not shown");
            return;
        }
        if (g_nowEye && g_presentsSinceEyeEnd >= 1 && !VrSubmitFromPresent())
            EndEyeFrameNow(device);
        if (!g_nowEye)
        {
            g_nowEye = VrNextEyeTarget(&g_nowW, &g_nowH);
            g_nowClear = true;
        }
        if (!g_nowEye)
        {
            tex->Release();
            return;
        }
        // Step 139 (captures 3738 / 4120): the game copies the video over its whole target, so
        // whatever it drew before (full-screen fades) is covered. Held to the frame's end (text
        // last) a fade went on top, nearer: a black plane in front of the video.
        if (g_deferredCount)
            DCVR_LOG_FIRST(5, "stereo: video frame covers %u held draws (dropped)", g_deferredCount);
        DropDeferred();
        // Save what is touched.
        IDirect3DSurface9* oldRt = nullptr;
        IDirect3DSurface9* oldDepth = nullptr;
        IDirect3DBaseTexture9* oldTex = nullptr;
        IDirect3DPixelShader9* oldPs = nullptr;
        IDirect3DVertexShader9* oldVs = nullptr;
        IDirect3DVertexDeclaration9* oldDecl = nullptr;
        DWORD oldFvf = 0;
        D3DVIEWPORT9 oldVp;
        device->GetRenderTarget(0, &oldRt);
        device->GetDepthStencilSurface(&oldDepth);
        device->GetTexture(0, &oldTex);
        device->GetPixelShader(&oldPs);
        device->GetVertexShader(&oldVs);
        device->GetVertexDeclaration(&oldDecl);
        device->GetFVF(&oldFvf);
        device->GetViewport(&oldVp);
        static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE,         D3DRS_ZWRITEENABLE,    D3DRS_ALPHABLENDENABLE,
                                                 D3DRS_CULLMODE,        D3DRS_ALPHATESTENABLE, D3DRS_COLORWRITEENABLE,
                                                 D3DRS_SCISSORTESTENABLE, D3DRS_LIGHTING,      D3DRS_FOGENABLE};
        const int nRs = (int)(sizeof(kRs) / sizeof(kRs[0]));
        DWORD oldRs[16];
        for (int i = 0; i < nRs; ++i)
            device->GetRenderState(kRs[i], &oldRs[i]);
        static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
        DWORD oldTs[4];
        for (int i = 0; i < 4; ++i)
            device->GetTextureStageState(0, kTs[i], &oldTs[i]);
        DWORD oldMin = 0, oldMag = 0;
        device->GetSamplerState(0, D3DSAMP_MINFILTER, &oldMin);
        device->GetSamplerState(0, D3DSAMP_MAGFILTER, &oldMag);

        device->SetRenderTarget(0, g_nowEye);
        device->SetDepthStencilSurface(nullptr);
        if (g_nowClear)
        {
            device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
            device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
            g_nowClear = false;
        }
        device->SetTexture(0, tex);
        device->SetPixelShader(nullptr);
        device->SetVertexShader(nullptr);
        device->SetFVF(0x1C4);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);

        const float w = (float)rtW, h = (float)rtH;
        const TlVertex quad[6] = {{0, 0, 0, 1, 0xFFFFFFFF, 0, 0, 0}, {w, 0, 0, 1, 0xFFFFFFFF, 0, 1, 0},
                                  {0, h, 0, 1, 0xFFFFFFFF, 0, 0, 1}, {0, h, 0, 1, 0xFFFFFFFF, 0, 0, 1},
                                  {w, 0, 0, 1, 0xFFFFFFFF, 0, 1, 0}, {w, h, 0, 1, 0xFFFFFFFF, 0, 1, 1}};
        const GteView view = GteRead(rtW, rtH);
        DrawBothEyes(device, view, D3DPT_TRIANGLELIST, 2, quad, sizeof(TlVertex), g_nowW, g_nowH, true);
        g_videoThisFrame = true;
        DCVR_LOG_FIRST(1, "stereo: video frames shown on the screen in the headset (%ux%u game target)", rtW, rtH);

        // Restore.
        device->SetSamplerState(0, D3DSAMP_MINFILTER, oldMin);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, oldMag);
        for (int i = 0; i < 4; ++i)
            device->SetTextureStageState(0, kTs[i], oldTs[i]);
        for (int i = 0; i < nRs; ++i)
            device->SetRenderState(kRs[i], oldRs[i]);
        if (oldDecl)
            device->SetVertexDeclaration(oldDecl);
        else
            device->SetFVF(oldFvf);
        device->SetVertexShader(oldVs);
        device->SetPixelShader(oldPs);
        device->SetTexture(0, oldTex);
        device->SetRenderTarget(0, oldRt);
        device->SetDepthStencilSurface(oldDepth);
        device->SetViewport(&oldVp);
        if (oldRt)
            oldRt->Release();
        if (oldDepth)
            oldDepth->Release();
        if (oldTex)
            oldTex->Release();
        if (oldPs)
            oldPs->Release();
        if (oldVs)
            oldVs->Release();
        if (oldDecl)
            oldDecl->Release();
        tex->Release();
    }

    void StereoNotePresent()
    {
        g_presentsSinceEyeEnd = g_presentsSinceEyeEnd + 1;
    }

    HRESULT StereoDrawUP(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type,
                         UINT prims, const void* data, UINT stride, unsigned rtWidth,
                         unsigned rtHeight)
    {
        if (!StereoVr())
            return DrawBothEyes(device, view, type, prims, data, stride, rtWidth, rtHeight, false);

        if (!g_config.vrEyeFrames)
            return DrawEyesNow(device, view, type, prims, data, stride);

        // Experimental ([vr] eye_frames = 1): the flat picture stays in GOG's
        // target for the desktop window; the draw is recorded, and eye_frames
        // renders both eyes from the recording at the headset's rate.
        HRESULT hr = device->DrawPrimitiveUP(type, prims, data, stride);
        DCVR_LOG_FIRST(1, "stereo: game draws are recorded on this thread");

        // GOG alternates two game targets, one per frame: the first draw into
        // the other one is the start of a new game frame.
        static IDirect3DSurface9* s_lastGameRt = nullptr;
        {
            IDirect3DSurface9* cur = nullptr;
            device->GetRenderTarget(0, &cur);
            if (cur)
            {
                if (s_lastGameRt && cur != s_lastGameRt && !VrSubmitFromPresent())
                    EyeFramesFrameStart(device);
                s_lastGameRt = cur;
                cur->Release();
            }
        }
        EyeFramesRecord(device, view, type, prims, data, stride);
        return hr;
    }

    HRESULT StereoDrawEyes(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                           const void* data, UINT stride, unsigned width, unsigned height)
    {
        return DrawBothEyes(device, view, type, prims, data, stride, width, height, true);
    }

    namespace
    {
    HRESULT DrawBothEyes(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                         const void* data, UINT stride, unsigned rtWidth, unsigned rtHeight, bool vr,
                         float depthPull)
    {
        QTimer qt(g_qEyes);
        ++g_nEyeDraws;
        if (vr && stride == sizeof(TlVertex) && ReplayRecording())
        {
            ReplayRecordEyes(device, view, type, prims, data, depthPull, g_drawIsUi, g_recDepth);
            if (ReplayThreaded())
                return D3D_OK;  // the eye thread draws it
        }
        // A replay draws with its frame's values, not the game thread's now.
        const bool isUi = t_replay.active ? t_replay.ctx.ui : g_drawIsUi;
        const bool frameActive = t_replay.active ? t_replay.ctx.frameActive : HeadCameraFrameActive();
        const UINT count = VertexCount(type, prims);
        const TlVertex* src = (const TlVertex*)data;
        g_eye.resize(count);
        g_bad.assign(count, false);
        g_q.resize(count * 3);
        const float pull = t_replay.active ? t_replay.ctx.pullBack : HeadCameraPullBack();

        const float yaw = YawDegrees() * 3.14159265f / 180.0f;
        const float cy = cosf(yaw), sy = sinf(yaw);
        const float half = rtWidth * 0.5f;
        // Screen shift that puts zero disparity at the convergence depth.
        const float pxPerUnit = view.valid ? view.h * view.scaleX : 0.0f;

        DWORD oldScissorOn = FALSE;
        RECT oldScissor = {};
        device->GetRenderState(D3DRS_SCISSORTESTENABLE, &oldScissorOn);
        device->GetScissorRect(&oldScissor);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        // Texture filtering (step 107, VR menu Graphics): the game's own (F7), smooth or sharp, in the eyes only.
        DWORD oldMin = 0, oldMag = 0;
        const int filtering = vr ? g_config.textureFilter : 0;
        if (filtering == 1 || filtering == 2)
        {
            device->GetSamplerState(0, D3DSAMP_MINFILTER, &oldMin);
            device->GetSamplerState(0, D3DSAMP_MAGFILTER, &oldMag);
            const DWORD f = filtering == 1 ? D3DTEXF_LINEAR : D3DTEXF_POINT;
            device->SetSamplerState(0, D3DSAMP_MINFILTER, f);
            device->SetSamplerState(0, D3DSAMP_MAGFILTER, f);
        }

        // Flat screens keep the target's shape (step 129): the game's 480-line screens (the
        // inventory, map) set the y scale to 4.01 with x at 8.01, so unprojected with it a menu
        // came out twice as tall as wide for its 4:3 (too narrow). Depth-less vertices use the
        // x scale for y too (GOG's target is 4:3, 320x240 PS1 units at the x scale).
        GteView flatView = view;
        if (view.valid && g_config.vrFlatAspect)
            flatView.scaleY = view.scaleX;
        const float nearZ = 30.0f;  // 3 cm (was 8; step 73 clips here instead of dropping)
        const bool sceneLive = vr && (t_replay.active ? t_replay.ctx.sceneLive : DepthRecoverLive());
        const float kDepthNear = 4.0f;  // game units

        HRESULT hr = D3D_OK;
        for (int eye = 0; eye < 2; ++eye)
        {
            const float e = (eye == 0 ? -0.5f : 0.5f) * g_ipd;  // eye position on view x
            const float shift = pxPerUnit * e / g_config.stereoConvergence;
            float tan[4] = {};
            if (vr)
                VrEyeTangents(eye, tan);
            // Window view (step 150): the scene between the eye and the window is not drawn, so the room is
            // seen cut open at the glass (walls between her and the far-back camera would hide her).
            float wp[4] = {};
            const bool winCut = vr && view.valid && frameActive && VrWindowPlane(eye, wp);
            g_cut.assign(count, 0);
            for (UINT i = 0; i < count; ++i)
            {
                TlVertex v = src[i];
                if (vr && view.valid)
                {
                    // Camera space (2D at the screen depth) -> eye -> this eye's half.
                    float p[3], q[3];
                    // Text and menus nearer than the scene (step 133, [vr] text_depth): the same size to
                    // the eye, but in front of her in third person.
                    // Without her in the scene (step 139) on the screen, behind a figure drawn over it.
                    const bool textNear = isUi && g_config.vrTextDepth > 0.0f && (t_replay.active || HeadCameraPlayerInScene());
                    const float flatDepth = textNear ? g_config.vrTextDepth : g_config.vrScreenDepth;
                    const float rhw = HasDepth(v.rhw) ? v.rhw : kRhwNumerator / flatDepth;
                    Unproject(HasDepth(v.rhw) ? view : flatView, v.x, v.y, rhw, p);
                    // Rendered from the head by the game: only the eye offset (and the
                    // head's movement since) remains. 2D screens stay world-locked.
                    // Depth-less vertices of a live scene too: the game's screen IS the
                    // head view then, so its 2D (and unrecovered) parts belong there; the
                    // fixed camera's space put a ghost copy elsewhere (step 31: feet).
                    // Text and menus (flat, not a shadow) stay on the world-fixed screen like
                    // the game's menus: placed from the head they jumped with every head
                    // movement at the game's 30 Hz (step 58).
                    if (frameActive && (HasDepth(v.rhw) || (sceneLive && !isUi)))
                    {
                        // The game camera sat behind the head; depth-less vertices keep
                        // their screen-depth placement from the head as before.
                        if (HasDepth(v.rhw))
                        {
                            p[2] -= pull;
                            g_cut[i] = winCut;
                        }
                        VrHeadCameraToEye(eye, p, q);
                    }
                    else if (isUi && frameActive && g_config.textFollow == 1)
                        VrHeadLockedToEye(eye, p, q);  // step 171: fixed to the view
                    else if (isUi && frameActive)
                        VrTextToEye(eye, p, q);  // step 133: turns after the head when it looks away
                    else
                        VrCameraToEye(eye, p, q);
                    g_q[i * 3] = q[0];
                    g_q[i * 3 + 1] = q[1];
                    g_q[i * 3 + 2] = q[2];
                    if (q[2] < nearZ || (g_cut[i] && wp[0] * q[0] + wp[1] * q[1] + wp[2] * q[2] + wp[3] < 0.0f))
                    {
                        g_bad[i] = true;
                    }
                    else
                    {
                        v.x = (q[0] / q[2] - tan[0]) / (tan[1] - tan[0]) * half + (eye == 0 ? 0.0f : half);
                        v.y = (q[1] / q[2] - tan[2]) / (tan[3] - tan[2]) * rtHeight;
                        // Keep near-eye vertices inside a sane range (the scissor still clips).
                        const float lim = 16.0f * rtWidth;
                        v.x = v.x < -lim ? -lim : (v.x > lim ? lim : v.x);
                        v.y = v.y < -lim ? -lim : (v.y > lim ? lim : v.y);
                        v.rhw = kRhwNumerator / q[2];
                        // Depth buffer value: 1 - near/z is linear in screen space, so
                        // the rasteriser interpolates it correctly. depthPull < 1 draws a
                        // decal (the recovered shadow) slightly in front of the floor.
                        v.z = HasDepth(src[i].rhw) ? 1.0f - kDepthNear / (q[2] * depthPull) : 0.0f;
                        if (v.z < 0.0f)
                            v.z = 0.0f;
                    }
                    g_eye[i] = v;
                    continue;
                }
                if (view.valid && HasDepth(v.rhw))
                {
                    float p[3];
                    Unproject(view, v.x, v.y, v.rhw, p);
                    // Turn the head (test yaw), then step to this eye.
                    float rx = p[0] * cy - p[2] * sy;
                    float rz = p[0] * sy + p[2] * cy;
                    p[0] = rx - e;
                    p[2] = rz;
                    if (Project(view, p, &v.x, &v.y, &v.rhw))
                        v.x += shift;
                    else
                        g_bad[i] = true;
                }
                v.x = v.x * 0.5f + (eye == 0 ? 0.0f : half);
                g_eye[i] = v;
            }
            // Near clip (step 73): a triangle crossing the eye's near plane is cut
            // there (one or two triangles) instead of dropped, so the floor under
            // and behind the head stays.
            bool anyBad = false;
            for (UINT i = 0; i < count && !anyBad; ++i)
                anyBad = g_bad[i];
            if (anyBad && vr && view.valid && g_config.nearClip && type == D3DPT_TRIANGLELIST &&
                stride == sizeof(TlVertex))
            {
                g_clipped.clear();
                const float lim = 16.0f * rtWidth;
                auto emit = [&](const float* q, const TlVertex& a, bool depth) {
                    TlVertex v = a;
                    v.x = (q[0] / q[2] - tan[0]) / (tan[1] - tan[0]) * half + (eye == 0 ? 0.0f : half);
                    v.y = (q[1] / q[2] - tan[2]) / (tan[3] - tan[2]) * rtHeight;
                    v.x = v.x < -lim ? -lim : (v.x > lim ? lim : v.x);
                    v.y = v.y < -lim ? -lim : (v.y > lim ? lim : v.y);
                    v.rhw = kRhwNumerator / q[2];
                    v.z = depth ? 1.0f - kDepthNear / (q[2] * depthPull) : 0.0f;
                    if (v.z < 0.0f)
                        v.z = 0.0f;
                    g_clipped.push_back(v);
                };
                auto lerpColour = [](DWORD c0, DWORD c1, float t) {
                    DWORD out = 0;
                    for (int s = 0; s < 32; s += 8)
                    {
                        const float a0 = (float)((c0 >> s) & 0xFF), a1 = (float)((c1 >> s) & 0xFF);
                        const DWORD b = (DWORD)(a0 + (a1 - a0) * t + 0.5f);
                        out |= (b > 255 ? 255 : b) << s;
                    }
                    return out;
                };
                for (UINT t = 0; t + 2 < count; t += 3)
                {
                    const bool b0 = g_bad[t], b1 = g_bad[t + 1], b2 = g_bad[t + 2];
                    if (!b0 && !b1 && !b2)
                    {
                        g_clipped.push_back(g_eye[t]);
                        g_clipped.push_back(g_eye[t + 1]);
                        g_clipped.push_back(g_eye[t + 2]);
                        continue;
                    }
                    if (b0 && b1 && b2)
                        continue;
                    // Sutherland-Hodgman against z >= nearZ in eye space, then (window view) the window's plane;
                    // attributes (uv, colours) are linear along each edge in 3D.
                    struct Cv
                    {
                        float q[3];
                        TlVertex a;
                        bool d;
                    };
                    Cv poly[2][8];
                    int pn = 3;
                    for (int k = 0; k < 3; ++k)
                    {
                        memcpy(poly[0][k].q, &g_q[(t + k) * 3], sizeof(poly[0][k].q));
                        poly[0][k].a = src[t + k];
                        poly[0][k].d = HasDepth(src[t + k].rhw);
                    }
                    const bool cutTri = g_cut[t] || g_cut[t + 1] || g_cut[t + 2];
                    int cur = 0;
                    for (int plane = 0; plane < (cutTri ? 2 : 1) && pn >= 3; ++plane)
                    {
                        auto side = [&](const float* q) {
                            return plane == 0 ? q[2] - nearZ : wp[0] * q[0] + wp[1] * q[1] + wp[2] * q[2] + wp[3];
                        };
                        const Cv* in = poly[cur];
                        Cv* outp = poly[cur ^ 1];
                        int on = 0;
                        for (int k = 0; k < pn; ++k)
                        {
                            const Cv& A = in[k];
                            const Cv& B = in[(k + 1) % pn];
                            const float fa = side(A.q), fb = side(B.q);
                            if (fa >= 0.0f && on < 8)
                                outp[on++] = A;
                            if ((fa >= 0.0f) != (fb >= 0.0f) && on < 8)
                            {
                                const float f = fa / (fa - fb);
                                Cv& M = outp[on++];
                                for (int c = 0; c < 3; ++c)
                                    M.q[c] = A.q[c] + (B.q[c] - A.q[c]) * f;
                                if (plane == 0)
                                    M.q[2] = nearZ;
                                M.a = A.a;
                                M.a.u = A.a.u + (B.a.u - A.a.u) * f;
                                M.a.v = A.a.v + (B.a.v - A.a.v) * f;
                                M.a.diffuse = lerpColour(A.a.diffuse, B.a.diffuse, f);
                                M.a.specular = lerpColour(A.a.specular, B.a.specular, f);
                                M.d = A.d && B.d;
                            }
                        }
                        pn = on;
                        cur ^= 1;
                    }
                    const Cv* fin = poly[cur];
                    for (int k = 1; k + 1 < pn; ++k)
                    {
                        emit(fin[0].q, fin[0].a, fin[0].d);
                        emit(fin[k].q, fin[k].a, fin[k].d);
                        emit(fin[k + 1].q, fin[k + 1].a, fin[k + 1].d);
                    }
                }
                DCVR_LOG_FIRST(2, "stereo: near clip -- triangles crossing the eye's near plane cut, not dropped");
                RECT rc = {eye == 0 ? 0 : (LONG)half, 0, eye == 0 ? (LONG)half : (LONG)rtWidth, (LONG)rtHeight};
                device->SetScissorRect(&rc);
                if (!g_clipped.empty())
                    hr = device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(g_clipped.size() / 3), g_clipped.data(),
                                                 sizeof(TlVertex));
                continue;
            }
            // A triangle with a vertex behind the eye is dropped (collapsed).
            if (type == D3DPT_TRIANGLELIST)
            {
                for (UINT t = 0; t + 2 < count; t += 3)
                {
                    if (g_bad[t] || g_bad[t + 1] || g_bad[t + 2])
                        g_eye[t + 1] = g_eye[t + 2] = g_eye[t];
                }
            }

            RECT r = {eye == 0 ? 0 : (LONG)half, 0, eye == 0 ? (LONG)half : (LONG)rtWidth, (LONG)rtHeight};
            device->SetScissorRect(&r);
            hr = device->DrawPrimitiveUP(type, prims, g_eye.data(), stride);
        }

        device->SetScissorRect(&oldScissor);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, oldScissorOn);
        if (filtering == 1 || filtering == 2)
        {
            device->SetSamplerState(0, D3DSAMP_MINFILTER, oldMin);
            device->SetSamplerState(0, D3DSAMP_MAGFILTER, oldMag);
        }
        return hr;
    }
    }
}
