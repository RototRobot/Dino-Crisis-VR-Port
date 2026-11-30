// Adapted from the Tomb Raider: Underworld VR mod's vr_submit.cpp (same
// author): the DXVK interop and the locking order are unchanged.

#include "vr_submit.h"
#include "post.h"
#include "replay.h"
#include "screenshot.h"
#include "vr_session.h"
#include "d3d9_vr.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/watchdog.h"
#include "../common/safety.h"

#include "openvr.h"

namespace dcvr
{
    namespace
    {
        typedef HRESULT(__stdcall* PFN_Direct3DCreateVR9)(IDirect3DDevice9*, IDirect3DVR9**);

        IDirect3DVR9* g_vr = nullptr;
        vr::IVRCompositor* g_comp = nullptr;
        bool g_ready = false;
        unsigned g_frames = 0, g_failures = 0;
        bool g_waited = false;  // Submit is refused before the first WaitGetPoses
        // Step 133 ([vr] explicit_timing): OpenVR's default timing mode lets WaitGetPoses use the Vulkan
        // queue (openvr.h, SetExplicitTimingMode), unlocked against DXVK's submit thread -- a race whenever
        // another thread (the 90 Hz eye thread, GOG's video thread) makes DXVK submit meanwhile. In explicit
        // mode WaitGetPoses leaves the queue alone; SubmitExplicitTimingData, Submit and PostPresentHandoff
        // do use it and all run under LockSubmissionQueue.
        bool g_explicit = false;
        volatile LONG g_handedOff = 1;  // PostPresentHandoff done since the last WaitGetPoses
        IDirect3DDevice9* g_device = nullptr;  // the real one

        int g_mode = -1;  // set from config on first use

        int Mode()
        {
            if (g_mode < 0)
                g_mode = g_config.vrSubmitMode;
            return g_mode;
        }

        // Our copies of the game image, used in turn so the compositor can
        // still be reading one while the next frame is copied.
        const int kRing = 3;
        IDirect3DSurface9* g_ring[kRing] = {};
        UINT g_ringW = 0, g_ringH = 0;
        D3DFORMAT g_ringFormat = D3DFMT_UNKNOWN;
        int g_ringNext = 0;

        // Our eye targets: double-wide, headset size, used in turn.
        IDirect3DSurface9* g_eyeRing[kRing] = {};
        // Depth for the eye targets (the game has none; PS1 draw order is
        // decided for the fixed camera, so from the head/chase camera things
        // behind the character were painted over her -- step 25).
        IDirect3DSurface9* g_eyeDepth = nullptr;
        UINT g_eyeW = 0, g_eyeH = 0;
        int g_eyeIndex = 0;

        // The desktop mirror's own target (VrMirrorCapture).
        const UINT kMirrorW = 1920, kMirrorH = 1080;
        IDirect3DSurface9* g_mirror = nullptr;
        bool g_mirrorValid = false;
        bool g_mirrorFailed = false;

        bool CreateEyeTargets()
        {
            unsigned w = 0, h = 0;
            VrRecommendedSize(&w, &h);
            const float scale = g_config.vrRenderScale > 0.1f ? g_config.vrRenderScale : 1.0f;
            w = (unsigned)(w * scale) & ~1u;
            h = (unsigned)(h * scale) & ~1u;
            if (!w || !h)
                return false;
            for (int i = 0; i < kRing; ++i)
            {
                if (FAILED(g_device->CreateRenderTarget(w * 2, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE,
                                                        &g_eyeRing[i], nullptr)))
                {
                    Log("submit: could not create a %ux%u eye target", w * 2, h);
                    for (int j = 0; j <= i; ++j)
                    {
                        if (g_eyeRing[j])
                            g_eyeRing[j]->Release();
                        g_eyeRing[j] = nullptr;
                    }
                    return false;
                }
            }
            g_eyeW = w * 2;
            g_eyeH = h;
            if (FAILED(g_device->CreateDepthStencilSurface(w * 2, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE,
                                                           &g_eyeDepth, nullptr)))
            {
                g_eyeDepth = nullptr;
                Log("submit: no depth surface for the eye targets; drawing in the game's order");
            }
            Log("submit: %d eye targets %ux%u (%ux%u per eye, render_scale %.2f)%s", kRing, g_eyeW, g_eyeH, w, h,
                scale, g_eyeDepth ? " with a depth buffer" : "");
            return true;
        }

        IDirect3DSurface9* CopyToRing(IDirect3DSurface9* src)
        {
            D3DSURFACE_DESC d = {};
            if (FAILED(src->GetDesc(&d)))
                return nullptr;
            if (g_ring[0] && (d.Width != g_ringW || d.Height != g_ringH || d.Format != g_ringFormat))
                VrSubmitReleaseTargets();
            if (!g_ring[0])
            {
                for (int i = 0; i < kRing; ++i)
                {
                    if (FAILED(g_device->CreateRenderTarget(d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0,
                                                            FALSE, &g_ring[i], nullptr)))
                    {
                        Log("submit: could not create a %ux%u submit target", d.Width, d.Height);
                        VrSubmitReleaseTargets();
                        return nullptr;
                    }
                }
                g_ringW = d.Width;
                g_ringH = d.Height;
                g_ringFormat = d.Format;
                Log("submit: %d submit targets %ux%u fmt=%d", kRing, d.Width, d.Height, d.Format);
            }
            IDirect3DSurface9* dst = g_ring[g_ringNext];
            g_ringNext = (g_ringNext + 1) % kRing;
            Activity("copy GOG target to submit target");
            const HRESULT hr = g_device->StretchRect(src, nullptr, dst, nullptr, D3DTEXF_NONE);
            Activity(nullptr);
            return SUCCEEDED(hr) ? dst : nullptr;
        }

        // Menus and videos are not handed to SteamVR unless [vr]
        // submit_in_menus is set: the TRU mod hung the GPU at its intro video
        // with VR on, and so did the first run here. Submission runs while a
        // 3D scene has been drawn recently.
        // Timing for the heartbeat lines (first 900 submitted frames).
        double Ms(const LARGE_INTEGER& a, const LARGE_INTEGER& b)
        {
            LARGE_INTEGER f;
            QueryPerformanceFrequency(&f);
            return (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart;
        }
        double g_lastWaitMs = 0;

        unsigned g_frameCounter = 0, g_lastSceneFrame = 0;
        bool g_sawScene = false;
        bool g_paused = false, g_pauseKnown = false;

        bool Submitting()
        {
            const bool scene = g_sawScene && g_frameCounter - g_lastSceneFrame < 30;
            const bool paused = Mode() == 0 || (!g_config.vrSubmitInMenus && !scene);
            if (!g_pauseKnown || paused != g_paused)
            {
                Log("submit: %s (%u frames submitted so far)",
                    paused ? "paused -- no 3D scene (menu or video)" : "running", g_frames);
                g_paused = paused;
                g_pauseKnown = true;
            }
            return !paused;
        }

        // Prepared outside the queue lock: TransferSurface waits for the GPU,
        // and DXVK's own submit thread needs that lock to finish (a deadlock
        // in the Legend mod when the two were together).
        bool Prepare(IDirect3DSurface9* surface, vr::VRVulkanTextureData_t* vk)
        {
            Activity("DXVK TransferSurface");
            const bool moved = SUCCEEDED(g_vr->TransferSurface(surface, TRUE));
            D3D9_TEXTURE_VR_DESC d = {};
            Activity("DXVK GetVRDesc");
            const bool described = moved && SUCCEEDED(g_vr->GetVRDesc(surface, &d));
            Activity(nullptr);
            if (!described || !d.Image || !d.Device || !d.PhysicalDevice || !d.Instance || !d.Queue ||
                !d.Width || !d.Height || !d.Format || d.SampleCount != 1)
                return false;
            vk->m_nImage = d.Image;
            vk->m_pDevice = (VkDevice_T*)d.Device;
            vk->m_pPhysicalDevice = (VkPhysicalDevice_T*)d.PhysicalDevice;
            vk->m_pInstance = (VkInstance_T*)d.Instance;
            vk->m_pQueue = (VkQueue_T*)d.Queue;
            vk->m_nQueueFamilyIndex = d.QueueFamilyIndex;
            vk->m_nWidth = d.Width;
            vk->m_nHeight = d.Height;
            vk->m_nFormat = (uint32_t)d.Format;
            vk->m_nSampleCount = d.SampleCount;
            return true;
        }
    }

    bool VrSubmitInit(IDirect3DDevice9* realDevice)
    {
        if (g_ready)
            return true;
        if (!realDevice || !VrReady())
            return false;
        g_comp = static_cast<vr::IVRCompositor*>(VrCompositor());
        if (!g_comp)
            return false;
        g_comp->SetTrackingSpace(vr::TrackingUniverseSeated);

        HMODULE backend = GetModuleHandleA("d3d9_dxvk.dll");
        PFN_Direct3DCreateVR9 create =
            backend ? (PFN_Direct3DCreateVR9)GetProcAddress(backend, "Direct3DCreateVR9") : nullptr;
        if (!create)
        {
            Log("submit: no Direct3DCreateVR9 -- d3d9_dxvk.dll (our DXVK fork) must be beside the game "
                "with [backend] use_dxvk = 1");
            return false;
        }
        const HRESULT hr = create(realDevice, &g_vr);
        if (FAILED(hr) || !g_vr)
        {
            Log("submit: Direct3DCreateVR9 failed (0x%08lX)", hr);
            g_vr = nullptr;
            return false;
        }
        g_device = realDevice;
        g_ready = true;
        Log("submit: Vulkan interop up");
        if (g_config.vrExplicitTiming)
        {
            g_comp->SetExplicitTimingMode(vr::VRCompositorTimingMode_Explicit_ApplicationPerformsPostPresentHandoff);
            g_explicit = true;
            Log("submit: explicit timing mode -- WaitGetPoses leaves the Vulkan queue alone; timing data, Submit "
                "and the post-present handoff run under DXVK's queue lock");
        }
        return true;
    }

    bool VrSubmitReady()
    {
        return g_ready;
    }

    IDirect3DSurface9* VrNextEyeTarget(unsigned* width, unsigned* height)
    {
        if (!g_ready)
            return nullptr;
        if (!g_eyeRing[0] && !CreateEyeTargets())
            return nullptr;
        *width = g_eyeW;
        *height = g_eyeH;
        g_eyeIndex = (g_eyeIndex + 1) % kRing;
        return g_eyeRing[g_eyeIndex];
    }

    IDirect3DSurface9* VrEyeTargetAt(int index, unsigned* width, unsigned* height)
    {
        if (!g_ready || index < 0 || index >= kRing)
            return nullptr;
        if (!g_eyeRing[0] && !CreateEyeTargets())
            return nullptr;
        *width = g_eyeW;
        *height = g_eyeH;
        return g_eyeRing[index];
    }

    IDirect3DSurface9* VrEyeDepth()
    {
        return g_config.vrDepthBuffer ? g_eyeDepth : nullptr;
    }

    int VrSubmitMode()
    {
        return Mode();
    }

    void VrSubmitCycleMode()
    {
        static const int kNext[6] = {4, 0, 1, 1, 5, 1};  // 0 -> 4 -> 5 -> 1 -> 0; 2 and 3 -> 1
        static const char* const kName[6] = {
            "nothing submitted (eyes still rendered)", "eye target", "red/green fill",
            "copy of GOG target", "eye target drawn untextured, no pixel shader", "eye target after GPU idle"};
        g_mode = Mode() == 1 ? 0 : kNext[Mode()];
        Log("submit: mode %d (%s), %u frames submitted so far", g_mode, kName[g_mode], g_frames);
    }

    void VrNoteSceneDraw()
    {
        g_lastSceneFrame = g_frameCounter;
        g_sawScene = true;
    }

    void VrSubmitReleaseTargets()
    {
        ReplayGoLive("device reset");  // the 90 Hz eye thread stops drawing before its targets go
        for (int i = 0; i < kRing; ++i)
        {
            if (g_ring[i])
                g_ring[i]->Release();
            g_ring[i] = nullptr;
            if (g_eyeRing[i])
                g_eyeRing[i]->Release();
            g_eyeRing[i] = nullptr;
        }
        if (g_eyeDepth)
            g_eyeDepth->Release();
        g_eyeDepth = nullptr;
        if (g_mirror)
            g_mirror->Release();
        g_mirror = nullptr;
        g_mirrorValid = false;
        ScreenshotRelease();
        PostRelease();
        ReplayRelease();
        g_ringNext = 0;
        g_eyeIndex = 0;
    }

    namespace
    {
        // Hands one image to the compositor, half per eye (or the whole image
        // to both when not side by side), with the diagnosis modes applied.
        void SubmitImage(IDirect3DSurface9* image, bool sideBySide, bool isEyeTarget)
        {
            ++g_frameCounter;
            if (!g_ready || !g_waited || !image || SafetyVrBlocked() || !Submitting())
                return;
            LARGE_INTEGER t0, t1, t2;
            QueryPerformanceCounter(&t0);
            if (isEyeTarget && Mode() == 2)
            {
                // Test pattern: only our own fills.
                RECT l = {0, 0, (LONG)(g_eyeW / 2), (LONG)g_eyeH};
                RECT r = {(LONG)(g_eyeW / 2), 0, (LONG)g_eyeW, (LONG)g_eyeH};
                if (FAILED(g_device->ColorFill(image, &l, D3DCOLOR_XRGB(160, 40, 40))) ||
                    FAILED(g_device->ColorFill(image, &r, D3DCOLOR_XRGB(40, 140, 60))))
                    return;
            }
            if (Mode() == 5)
            {
                Activity("DXVK WaitDeviceIdle");
                g_vr->WaitDeviceIdle();
                Activity(nullptr);
            }
            vr::VRVulkanTextureData_t vk = {};
            bool ok = Prepare(image, &vk);
            QueryPerformanceCounter(&t1);
            if (ok)
            {
                vr::Texture_t tex = {};
                tex.handle = &vk;
                tex.eType = vr::TextureType_Vulkan;
                tex.eColorSpace = vr::ColorSpace_Auto;
                const vr::VRTextureBounds_t left = {0.0f, 0.0f, sideBySide ? 0.5f : 1.0f, 1.0f};
                const vr::VRTextureBounds_t right = {sideBySide ? 0.5f : 0.0f, 0.0f, 1.0f, 1.0f};
                Activity("DXVK LockSubmissionQueue");
                g_vr->LockSubmissionQueue();
                Activity("IVRCompositor::Submit (left)");
                const vr::EVRCompositorError l = g_comp->Submit(vr::Eye_Left, &tex, &left);
                Activity("IVRCompositor::Submit (right)");
                const vr::EVRCompositorError r = g_comp->Submit(vr::Eye_Right, &tex, &right);
                if (g_explicit)
                {
                    Activity("IVRCompositor::PostPresentHandoff");
                    g_comp->PostPresentHandoff();
                    InterlockedExchange(&g_handedOff, 1);
                }
                g_vr->UnlockSubmissionQueue();
                Activity(nullptr);
                ok = l == vr::VRCompositorError_None && r == vr::VRCompositorError_None;
                // Repeated compositor errors: stop rather than keep pushing frames.
                if (!ok && g_failures >= 30)
                    SafetyTrip("30 compositor submit errors");
                if (!ok && g_failures < 5)
                    Log("submit: compositor error left %d right %d (frame %u; %ux%u, format %u)", (int)l, (int)r,
                        g_frames, vk.m_nWidth, vk.m_nHeight, vk.m_nFormat);
            }
            else if (g_failures < 5)
            {
                Log("submit: could not prepare the image (frame %u)", g_frames);
            }
            if (!ok)
            {
                ++g_failures;
                return;
            }
            QueryPerformanceCounter(&t2);
            if (++g_frames == 1)
                Log("submit: first frame accepted (%ux%u, %s, mode %d)", vk.m_nWidth, vk.m_nHeight,
                    sideBySide ? "side by side" : "flat, both eyes", Mode());
            if ((g_frames <= 900 && g_frames % 90 == 0) || g_frames % 2700 == 0)
                Log("submit: %u frames accepted; last: prepare %.2f ms, submit %.2f ms, previous wait %.2f ms",
                    g_frames, Ms(t0, t1), Ms(t1, t2), g_lastWaitMs);
        }
    }

    void VrMirrorCapture(IDirect3DSurface9* eye)
    {
        if (!g_config.desktopMirror || g_mirrorFailed || !eye || !g_device || !g_eyeW || !g_eyeH)
        {
            g_mirrorValid = false;
            return;
        }
        if (!g_mirror && FAILED(g_device->CreateRenderTarget(kMirrorW, kMirrorH, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0,
                                                             FALSE, &g_mirror, nullptr)))
        {
            g_mirror = nullptr;
            g_mirrorFailed = true;
            Log("mirror: could not create its %ux%u target; the window keeps the game's picture", kMirrorW, kMirrorH);
            return;
        }
        // The middle of the left eye at 16:9.
        const UINT ew = g_eyeW / 2, eh = g_eyeH;
        UINT cw = ew, ch = ew * 9 / 16;
        if (ch > eh)
        {
            ch = eh;
            cw = eh * 16 / 9;
        }
        const RECT r = {(LONG)((ew - cw) / 2), (LONG)((eh - ch) / 2), (LONG)((ew - cw) / 2 + cw), (LONG)((eh - ch) / 2 + ch)};
        Activity("copy the left eye to the desktop mirror");
        const HRESULT hr = g_device->StretchRect(eye, &r, g_mirror, nullptr, D3DTEXF_LINEAR);
        Activity(nullptr);
        g_mirrorValid = SUCCEEDED(hr);
        if (FAILED(hr))
            DCVR_LOG_FIRST(3, "mirror: copying the eye failed (0x%08X)", (unsigned)hr);
        else
            DCVR_LOG_FIRST(1, "mirror: the left eye goes to the desktop window (%ux%u of %ux%u)", cw, ch, ew, eh);
    }

    void VrMirrorPresent()
    {
        if (!g_config.desktopMirror || !g_mirrorValid || !g_mirror || !g_device)
            return;
        IDirect3DSurface9* bb = nullptr;
        if (FAILED(g_device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb)
            return;
        Activity("desktop mirror into the back buffer");
        const HRESULT hr = g_device->StretchRect(g_mirror, nullptr, bb, nullptr, D3DTEXF_LINEAR);
        Activity(nullptr);
        bb->Release();
        if (FAILED(hr))
            DCVR_LOG_FIRST(3, "mirror: copying into the back buffer failed (0x%08X)", (unsigned)hr);
    }

    void VrSubmitEye(IDirect3DSurface9* eye)
    {
        SubmitImage(eye, true, true);
    }

    void VrSubmitFrame(IDirect3DSurface9* gameImage, bool sideBySide)
    {
        if (Mode() != 3)
            return;
        SubmitImage(gameImage ? CopyToRing(gameImage) : nullptr, sideBySide, false);
    }

    bool VrSubmitFromPresent()
    {
        return Mode() == 3;
    }

    void VrLockDevice()
    {
        if (g_vr)
            g_vr->LockDevice();
    }

    void VrUnlockDevice()
    {
        if (g_vr)
            g_vr->UnlockDevice();
    }

    float VrFrameTimeRemainingMs()
    {
        return g_comp ? g_comp->GetFrameTimeRemaining() * 1000.0f : 0.0f;
    }

    namespace
    {
        // What the compositor does with our game-rate frames (step 61): how many
        // headset refreshes reused (reprojected) a frame, whether asynchronous
        // reprojection and motion smoothing are on, drops. Every ~3 s.
        void LogCompositorTiming()
        {
            static unsigned s_waits = 0;
            if (++s_waits % 90 != 0)
                return;
            static vr::Compositor_FrameTiming t[90];
            t[0].m_nSize = sizeof(vr::Compositor_FrameTiming);
            const uint32_t got = g_comp->GetFrameTimings(t, 90);
            if (!got)
                return;
            unsigned reproj = 0, cpu = 0, gpu = 0, async = 0, motion = 0, mis = 0, dropped = 0, presents = 0;
            for (uint32_t i = 0; i < got; ++i)
            {
                const uint32_t f = t[i].m_nReprojectionFlags;
                if (f & (vr::VRCompositor_ReprojectionReason_Cpu | vr::VRCompositor_ReprojectionReason_Gpu))
                    ++reproj;
                if (f & vr::VRCompositor_ReprojectionReason_Cpu)
                    ++cpu;
                if (f & vr::VRCompositor_ReprojectionReason_Gpu)
                    ++gpu;
                if (f & vr::VRCompositor_ReprojectionAsync)
                    ++async;
                if (f & vr::VRCompositor_ReprojectionMotion)
                    ++motion;
                mis += t[i].m_nNumMisPresented;
                dropped += t[i].m_nNumDroppedFrames;
                presents += t[i].m_nNumFramePresents;
            }
            float hz = 0.0f;
            vr::IVRSystem* sys = (vr::IVRSystem*)VrSystem();
            if (sys)
                hz = sys->GetFloatTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_DisplayFrequency_Float);
            DCVR_LOG_FIRST(60, "vr timing: last %u compositor frames (%.0f Hz display): %u reused our frame (cpu %u, gpu %u), "
                           "async reprojection mode %u, motion smoothing triggered %u (enabled %d, supported %d), presents %u, "
                           "mispresented %u, dropped %u",
                           got, hz, reproj, cpu, gpu, async, motion, g_comp->IsMotionSmoothingEnabled() ? 1 : 0,
                           g_comp->IsMotionSmoothingSupported() ? 1 : 0, presents, mis, dropped);
        }
    }

    void VrSubmitWait()
    {
        // Every frame, submitted or not: the compositor refuses Submit
        // (error 101, no focus) until the app has called WaitGetPoses.
        if (!g_ready || SafetyVrBlocked())
            return;
        g_waited = true;
        vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount] = {};
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        if (g_explicit && !InterlockedExchange(&g_handedOff, 0))
        {
            // No frame went out since the last wait (a menu, a video, a skipped frame): the handoff the
            // runtime would have done inside WaitGetPoses is ours to do, under the queue lock.
            Activity("DXVK LockSubmissionQueue");
            g_vr->LockSubmissionQueue();
            Activity("IVRCompositor::PostPresentHandoff");
            g_comp->PostPresentHandoff();
            g_vr->UnlockSubmissionQueue();
        }
        Activity("IVRCompositor::WaitGetPoses");
        const bool posed =
            g_comp->WaitGetPoses(poses, vr::k_unMaxTrackedDeviceCount, nullptr, 0) == vr::VRCompositorError_None;
        Activity(nullptr);
        if (g_explicit)
        {
            // The frame's GPU timestamp, before this frame's first submission to the queue.
            Activity("DXVK LockSubmissionQueue");
            g_vr->LockSubmissionQueue();
            Activity("IVRCompositor::SubmitExplicitTimingData");
            const vr::EVRCompositorError e = g_comp->SubmitExplicitTimingData();
            g_vr->UnlockSubmissionQueue();
            Activity(nullptr);
            if (e != vr::VRCompositorError_None)
                DCVR_LOG_FIRST(5, "submit: SubmitExplicitTimingData error %d", (int)e);
        }
        QueryPerformanceCounter(&b);
        g_lastWaitMs = Ms(a, b);
        if (posed)
            VrSetPoses(poses, vr::k_unMaxTrackedDeviceCount);
        LogCompositorTiming();
    }
}
