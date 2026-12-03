// Hand-written ProxyDevice methods (the rest are generated forwards in
// proxy_device.h). The research instruments (re/) record what GOG's
// ddraw.dll asks of D3D9 and which game code is behind it. The only call that
// is changed is DrawPrimitiveUP into GOG's game render target, which the
// stereo prototype (vr/stereo) draws once per eye when it is on.

#include "proxy_device.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/watchdog.h"
#include "../re/capture.h"
#include "../re/game_image.h"
#include "../re/vb_shadow.h"
#include "../vr/gte_view.h"
#include "../vr/stereo.h"
#include "../vr/vr_submit.h"
#include "../vr/eye_frames.h"
#include "../vr/replay.h"
#include "../vr/depth_recover.h"
#include "../vr/head_camera.h"
#include "../vr/vr_input.h"
#include "../common/diag.h"
#include "../vr/vr_session.h"

#include <intrin.h>
#include <cstdarg>
#include <cstdio>
#include <vector>

namespace dcvr
{
    volatile bool g_videoLikely = false;  // see FrameBoundary (step 68)
    bool ProxyVideoLikely() { return g_videoLikely; }

    namespace
    {
        // Device state the proxy tracks for its logs. One device per process.
        struct State
        {
            unsigned frame = 0;
            DWORD fvf = 0;
            IDirect3DVertexDeclaration9* decl = nullptr;
            IDirect3DVertexBuffer9* vb = nullptr;
            UINT vbOffset = 0;
            UINT vbStride = 0;
            IDirect3DBaseTexture9* tex0 = nullptr;

            // Render target sizes. GOG renders the game into its own target
            // (2560x1920 at 4K) and scales that into the back buffer.
            unsigned bbW = 0, bbH = 0;
            unsigned rtW = 0, rtH = 0;
            unsigned gameRtW = 0, gameRtH = 0;  // last non-back-buffer target seen
            IDirect3DSurface9* gameRt = nullptr; // ... and the surface (GOG's, not referenced)

            bool InGameTarget() const { return rtW && (rtW != bbW || rtH != bbH); }

            // Per-frame counters, reset at Present.
            unsigned dp = 0, dip = 0, dpup = 0, dipup = 0;
            unsigned prims = 0, clears = 0, rtSets = 0, blits = 0, scenes = 0;
            unsigned texCreates = 0, texUpdates = 0;
            unsigned gameDrawsThisFrame = 0, presentsWithoutGameDraw = 0;

            // Frame timing (QueryPerformanceCounter), for hitches.
            LARGE_INTEGER lastPresent = {};
            double sumMs = 0, maxMs = 0;
            unsigned timedFrames = 0;
        };
        State g_s;
        IDirect3DDevice9* g_realDevice = nullptr;

        const char* PrimName(D3DPRIMITIVETYPE t)
        {
            switch (t)
            {
            case D3DPT_POINTLIST: return "POINTLIST";
            case D3DPT_LINELIST: return "LINELIST";
            case D3DPT_LINESTRIP: return "LINESTRIP";
            case D3DPT_TRIANGLELIST: return "TRILIST";
            case D3DPT_TRIANGLESTRIP: return "TRISTRIP";
            case D3DPT_TRIANGLEFAN: return "TRIFAN";
            default: return "?";
            }
        }

        UINT VertexCount(D3DPRIMITIVETYPE t, UINT prims)
        {
            switch (t)
            {
            case D3DPT_POINTLIST: return prims;
            case D3DPT_LINELIST: return prims * 2;
            case D3DPT_LINESTRIP: return prims + 1;
            case D3DPT_TRIANGLELIST: return prims * 3;
            case D3DPT_TRIANGLESTRIP:
            case D3DPT_TRIANGLEFAN: return prims + 2;
            default: return 0;
            }
        }

        const char* SurfaceDesc(IDirect3DSurface9* s, char* buf, size_t len)
        {
            D3DSURFACE_DESC d;
            if (s && SUCCEEDED(s->GetDesc(&d)))
                snprintf(buf, len, "surf %p %ux%u fmt=%d usage=0x%X pool=%d", s, d.Width,
                         d.Height, d.Format, d.Usage, d.Pool);
            else
                snprintf(buf, len, "surf %p", s);
            return buf;
        }

        const char* TextureDesc(IDirect3DBaseTexture9* t, char* buf, size_t len)
        {
            if (!t)
            {
                snprintf(buf, len, "null");
                return buf;
            }
            if (t->GetType() == D3DRTYPE_TEXTURE)
            {
                D3DSURFACE_DESC d;
                if (SUCCEEDED(((IDirect3DTexture9*)t)->GetLevelDesc(0, &d)))
                {
                    snprintf(buf, len, "tex %p %ux%u fmt=%d usage=0x%X pool=%d", t, d.Width,
                             d.Height, d.Format, d.Usage, d.Pool);
                    return buf;
                }
            }
            snprintf(buf, len, "tex %p type=%d", t, t->GetType());
            return buf;
        }

        // Attributes a draw to game code: histogram always (if enabled), and a
        // full line in a capture. `args` is the formatted argument list.
        void NoteDraw(const char* what, void* caller, UINT prims, const char* args)
        {
            bool cap = CaptureActive();
            if (!cap && !g_config.siteStats)
                return;
            uintptr_t rets[6];
            int n = ScanGameReturns(_AddressOfReturnAddress(), rets, 6,
                                    g_config.stackScanBytes);
            if (g_config.siteStats)
                SitesRecord(rets, n, prims);
            if (!cap)
                return;

            char callerBuf[64], chain[256];
            int len = 0;
            chain[0] = 0;
            for (int i = 0; i < n; ++i)
            {
                uintptr_t callee = DirectCallee(rets[i]);
                if (callee)
                    len += snprintf(chain + len, sizeof(chain) - len, " %08X->%08X",
                                    (unsigned)rets[i], (unsigned)callee);
                else
                    len += snprintf(chain + len, sizeof(chain) - len, " %08X",
                                    (unsigned)rets[i]);
            }
            char texBuf[96];
            CaptureLine("%s(%s) caller=%s game=%s", what, args,
                        DescribeAddress((uintptr_t)caller, callerBuf, sizeof(callerBuf)),
                        n ? chain : " none");
            CaptureLine("    state: fvf=0x%X decl=%p stream0=%p+%u stride=%u tex0=%s", g_s.fvf,
                        g_s.decl, g_s.vb, g_s.vbOffset, g_s.vbStride,
                        TextureDesc(g_s.tex0, texBuf, sizeof(texBuf)));
        }

        // Formats into a short-lived buffer for NoteDraw/CaptureLine args.
        const char* Fmt(char* buf, size_t len, const char* f, ...)
        {
            va_list a;
            va_start(a, f);
            vsnprintf(buf, len, f, a);
            va_end(a);
            return buf;
        }

        void LogFrameStats(const char* via)
        {
            Log("frame %u (%s): DrawPrimitive=%u DrawIndexedPrimitive=%u DrawPrimitiveUP=%u "
                "DrawIndexedPrimitiveUP=%u prims=%u clears=%u SetRenderTarget=%u blits=%u scenes=%u",
                g_s.frame, via, g_s.dp, g_s.dip, g_s.dpup, g_s.dipup, g_s.prims, g_s.clears,
                g_s.rtSets, g_s.blits, g_s.scenes);
        }

        // End of a frame, from whichever Present the frame used.
        float g_presentMs = 0.0f;  // step 187: the last real Present's time

        void FrameBoundary(const char* via)
        {
            if (CaptureActive())
                CaptureLine("%s", via);

            // Frame time since the previous Present; long ones are logged with
            // what the frame did (texture churn shows camera/room loads).
            LARGE_INTEGER now, freq;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&freq);
            if (g_s.lastPresent.QuadPart)
            {
                const double ms = (now.QuadPart - g_s.lastPresent.QuadPart) * 1000.0 / freq.QuadPart;
                g_s.sumMs += ms;
                g_s.maxMs = ms > g_s.maxMs ? ms : g_s.maxMs;
                ++g_s.timedFrames;
                const float sceneMs = DiagPeekSceneMs();  // step 187: before DiagPushFrame resets it
                DiagFrame df = {};
                df.frameMs = (float)ms;
                df.draws = g_s.dpup + g_s.dp;
                df.prims = g_s.prims;
                df.texCreates = g_s.texCreates;
                df.texUpdates = g_s.texUpdates;
                DiagPushFrame(df);
                float st[4];
                unsigned eyeDraws = 0;
                StereoTimingTake(st, &eyeDraws);
                if (ms > 50.0)
                    DCVR_LOG_FIRST(300, "slow frame %u: %.1f ms (textures created %u, updated %u, draws %u, prims %u) -- "
                                        "draw thread: eyes %.1f ms (%u eye draws), held %.1f, overlays %.1f, submit %.1f, "
                                        "last Present %.1f; scene build %.1f",
                                   g_s.frame, ms, g_s.texCreates, g_s.texUpdates, g_s.dpup + g_s.dp, g_s.prims, st[0],
                                   eyeDraws, st[1], st[2], st[3], g_presentMs, sceneMs);
                if (g_s.timedFrames == 300)
                {
                    unsigned lookups = 0, hits = 0, objReal = 0, objMissing = 0;
                    DepthRecoverStats(&lookups, &hits);
                    DepthRecoverObjectStats(&objReal, &objMissing);
                    Log("frame time: %.2f ms average, %.1f ms worst over the last 300 frames; depth recovery "
                        "%u of %u depth-less vertices found; object vertices %u exact, %u without depth",
                        g_s.sumMs / g_s.timedFrames, g_s.maxMs, hits, lookups, objReal, objMissing);
                    g_s.sumMs = g_s.maxMs = 0;
                    g_s.timedFrames = 0;
                }
            }
            g_s.lastPresent = now;

            EyeFramesEndFrame(g_realDevice);
            StereoOnFrame();
            if (g_s.gameRtW)
                GteLogIfChanged(GteRead(g_s.gameRtW, g_s.gameRtH), g_s.frame);

            if (g_s.frame < 5 || (g_config.siteStatsEvery > 0 && g_s.frame % g_config.siteStatsEvery == 0))
                LogFrameStats(via);
            if (g_config.siteStats && g_config.siteStatsEvery > 0 && g_s.frame > 0 &&
                g_s.frame % g_config.siteStatsEvery == 0)
                SitesDump("periodic");

            // Video playback (step 68): Presents with no game draws reaching the
            // eyes. Once per session, ~1 s into it, a capture is taken by itself so
            // the video's draw path can be seen.
            StereoNotePresent();
            ReplayNotePresent();
            if (g_s.gameDrawsThisFrame)
                g_s.presentsWithoutGameDraw = 0;
            else
                ++g_s.presentsWithoutGameDraw;
            g_s.gameDrawsThisFrame = 0;
            g_videoLikely = g_s.presentsWithoutGameDraw >= 10;
            {
                static bool s_autoCaptured = false;
                if (!s_autoCaptured && g_config.autoCaptureVideo && g_s.presentsWithoutGameDraw == 30 &&
                    VrReady())
                {
                    s_autoCaptured = true;
                    Log("diag: 30 Presents without game draws (a video?) -- capturing once");
                    DiagRequestCapture();
                }
            }
            CaptureOnPresent(g_s.frame);

            g_s.dp = g_s.dip = g_s.dpup = g_s.dipup = 0;
            g_s.prims = g_s.clears = g_s.rtSets = g_s.blits = g_s.scenes = 0;
            g_s.texCreates = g_s.texUpdates = 0;
            ++g_s.frame;
        }

        // GOG's ddraw.dll presents through the implicit swap chain, never
        // IDirect3DDevice9::Present (measured: "device released after 0
        // frames"). The swap chain is not wrapped; its shared vtable's Present
        // is patched once instead.
        typedef HRESULT(STDMETHODCALLTYPE* SwapPresentFn)(IDirect3DSwapChain9*, CONST RECT*, CONST RECT*,
                                                          HWND, CONST RGNDATA*, DWORD);
        SwapPresentFn g_swapPresent = nullptr;
        bool g_inDevicePresent = false;

        HRESULT STDMETHODCALLTYPE SwapPresentHook(IDirect3DSwapChain9* self, CONST RECT* src,
                                                  CONST RECT* dst, HWND hwnd, CONST RGNDATA* dirty,
                                                  DWORD flags)
        {
            if (g_inDevicePresent)
                return g_swapPresent(self, src, dst, hwnd, dirty, flags);
            FrameBoundary("SwapChain::Present");
            WatchdogFrame(g_s.frame);
            DCVR_LOG_FIRST(1, "swapchain: Present is called on this thread");
            const bool vrHere = VrSubmitFromPresent();
            if (vrHere)
                VrSubmitFrame(g_s.gameRt, StereoActive());
            VrMirrorPresent();
            Activity("SwapChain::Present (DXVK)");
            LARGE_INTEGER p0, p1, pf;
            QueryPerformanceCounter(&p0);
            HRESULT hr = g_swapPresent(self, src, dst, hwnd, dirty, flags);
            QueryPerformanceCounter(&p1);
            QueryPerformanceFrequency(&pf);
            g_presentMs = (float)((double)(p1.QuadPart - p0.QuadPart) * 1000.0 / (double)pf.QuadPart);
            Activity(nullptr);
            if (vrHere)
                VrSubmitWait();
            return hr;
        }

        void HookSwapChainPresent(IDirect3DDevice9* device)
        {
            if (g_swapPresent)
                return;
            IDirect3DSwapChain9* chain = nullptr;
            if (FAILED(device->GetSwapChain(0, &chain)) || !chain)
            {
                Log("swapchain: GetSwapChain(0) failed, frames counted from Device::Present only");
                return;
            }
            void** vtable = *(void***)chain;
            const int kPresent = 3;  // after IUnknown's three
            DWORD old;
            VirtualProtect(&vtable[kPresent], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
            g_swapPresent = (SwapPresentFn)vtable[kPresent];
            vtable[kPresent] = (void*)&SwapPresentHook;
            VirtualProtect(&vtable[kPresent], sizeof(void*), old, &old);
            Log("swapchain: hooked IDirect3DSwapChain9::Present (vtable %p)", vtable);
            chain->Release();
        }
    }

    ProxyDevice::ProxyDevice(IDirect3DDevice9* device, IDirect3D9* parent)
        : _device(device), _parent(parent), _ref(1)
    {
        _parent->AddRef();
        HookSwapChainPresent(device);
        g_realDevice = device;
        EyeFramesSetDevice(device);
        if (VrSubmitReady() && g_config.vrEyeFrames)
            EyeFramesInstallIdleHook();
        if (VrSubmitReady())
            ReplayInstallIdleProbe();
        if (VrSubmitReady())
        {
            DepthRecoverInstall();
            HeadCameraInstall();
            VrInputInstall();
        }

        IDirect3DSurface9* bb = nullptr;
        D3DSURFACE_DESC d;
        if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb)
        {
            if (SUCCEEDED(bb->GetDesc(&d)))
            {
                g_s.bbW = g_s.rtW = d.Width;
                g_s.bbH = g_s.rtH = d.Height;
            }
            bb->Release();
        }
        Log("back buffer %ux%u", g_s.bbW, g_s.bbH);
    }

    ProxyDevice::~ProxyDevice()
    {
        _parent->Release();
    }

    HRESULT ProxyDevice::QueryInterface(REFIID riid, void** ppvObj)
    {
        if (!ppvObj)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirect3DDevice9)
        {
            AddRef();
            *ppvObj = this;
            return S_OK;
        }
        return _device->QueryInterface(riid, ppvObj);
    }

    ULONG ProxyDevice::AddRef()
    {
        return InterlockedIncrement(&_ref);
    }

    ULONG ProxyDevice::Release()
    {
        ULONG left = InterlockedDecrement(&_ref);
        if (left == 0)
        {
            Log("device released after %u frames", g_s.frame);
            SitesDump("device released");
            ReplayStop();  // the 90 Hz eye thread ends before the device goes
            _device->Release();
            delete this;
        }
        return left;
    }

    HRESULT ProxyDevice::GetDirect3D(IDirect3D9** ppD3D9)
    {
        if (!ppD3D9)
            return D3DERR_INVALIDCALL;
        _parent->AddRef();
        *ppD3D9 = _parent;
        return D3D_OK;
    }

    HRESULT ProxyDevice::Present(CONST RECT* src, CONST RECT* dst, HWND hwnd, CONST RGNDATA* dirty)
    {
        FrameBoundary("Device::Present");
        const bool vrHere = VrSubmitFromPresent();
        if (vrHere)
            VrSubmitFrame(g_s.gameRt, StereoActive());
        VrMirrorPresent();
        g_inDevicePresent = true;  // in case the runtime presents via the swap chain vtable
        HRESULT hr = _device->Present(src, dst, hwnd, dirty);
        g_inDevicePresent = false;
        if (vrHere)
            VrSubmitWait();
        return hr;
    }

    HRESULT ProxyDevice::Reset(D3DPRESENT_PARAMETERS* pp)
    {
        if (pp)
            Log("Reset: %ux%u fmt=%d windowed=%d", pp->BackBufferWidth, pp->BackBufferHeight,
                pp->BackBufferFormat, pp->Windowed);
        StereoDropDeferred();
        VrSubmitReleaseTargets();
        EyeFramesRelease();
        HRESULT hr = _device->Reset(pp);
        Log("Reset -> 0x%08X", (unsigned)hr);
        return hr;
    }

    HRESULT ProxyDevice::CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt,
                                       D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared)
    {
        ++g_s.texCreates;
        HRESULT hr = _device->CreateTexture(w, h, levels, usage, fmt, pool, out, shared);
        DCVR_LOG_FIRST(150, "CreateTexture %ux%u levels=%u usage=0x%X fmt=%d pool=%d -> 0x%08X %p",
                       w, h, levels, usage, fmt, pool, (unsigned)hr, out ? *out : nullptr);
        return hr;
    }

    HRESULT ProxyDevice::CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
                                            IDirect3DVertexBuffer9** out, HANDLE* shared)
    {
        HRESULT hr = _device->CreateVertexBuffer(length, usage, fvf, pool, out, shared);
        DCVR_LOG_FIRST(50, "CreateVertexBuffer len=%u usage=0x%X fvf=0x%X pool=%d -> 0x%08X %p caller=%p",
                       length, usage, fvf, pool, (unsigned)hr, out ? *out : nullptr, _ReturnAddress());
        if (SUCCEEDED(hr) && out && *out)
            VbShadowRegister(*out, length);
        return hr;
    }

    HRESULT ProxyDevice::CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                           IDirect3DIndexBuffer9** out, HANDLE* shared)
    {
        HRESULT hr = _device->CreateIndexBuffer(length, usage, fmt, pool, out, shared);
        DCVR_LOG_FIRST(50, "CreateIndexBuffer len=%u usage=0x%X fmt=%d pool=%d -> 0x%08X %p",
                       length, usage, fmt, pool, (unsigned)hr, out ? *out : nullptr);
        return hr;
    }

    HRESULT ProxyDevice::SetRenderTarget(DWORD index, IDirect3DSurface9* rt)
    {
        ++g_s.rtSets;
        D3DSURFACE_DESC d;
        if (index == 0 && rt && SUCCEEDED(rt->GetDesc(&d)))
        {
            g_s.rtW = d.Width;
            g_s.rtH = d.Height;
            if (g_s.InGameTarget())
            {
                g_s.gameRtW = d.Width;
                g_s.gameRtH = d.Height;
                g_s.gameRt = rt;
            }
        }
        char buf[128];
        DCVR_LOG_FIRST(20, "SetRenderTarget(%u, %s) caller=%p", index,
                       SurfaceDesc(rt, buf, sizeof(buf)), _ReturnAddress());
        if (CaptureActive())
            CaptureLine("SetRenderTarget(%u, %s)", index, SurfaceDesc(rt, buf, sizeof(buf)));
        return _device->SetRenderTarget(index, rt);
    }

    HRESULT ProxyDevice::SetViewport(CONST D3DVIEWPORT9* vp)
    {
        if (vp)
        {
            DCVR_LOG_FIRST(20, "SetViewport(%u,%u %ux%u z=%.2f..%.2f)", vp->X, vp->Y, vp->Width,
                           vp->Height, vp->MinZ, vp->MaxZ);
            if (CaptureActive())
                CaptureLine("SetViewport(%u,%u %ux%u z=%.2f..%.2f)", vp->X, vp->Y, vp->Width,
                            vp->Height, vp->MinZ, vp->MaxZ);
        }
        return _device->SetViewport(vp);
    }

    HRESULT ProxyDevice::Clear(DWORD count, CONST D3DRECT* rects, DWORD flags, D3DCOLOR color,
                               float z, DWORD stencil)
    {
        ++g_s.clears;
        if (CaptureActive())
            CaptureLine("Clear(count=%u flags=0x%X color=%08X z=%.3f) caller=%p", count, flags,
                        color, z, _ReturnAddress());
        return _device->Clear(count, rects, flags, color, z, stencil);
    }

    HRESULT ProxyDevice::BeginScene()
    {
        ++g_s.scenes;
        if (CaptureActive())
            CaptureLine("BeginScene caller=%p", _ReturnAddress());
        return _device->BeginScene();
    }

    HRESULT ProxyDevice::EndScene()
    {
        if (CaptureActive())
            CaptureLine("EndScene");
        return _device->EndScene();
    }

    HRESULT ProxyDevice::SetTransform(D3DTRANSFORMSTATETYPE state, CONST D3DMATRIX* m)
    {
        // FINDINGS.md predicts none of these for the game's own draws (they are
        // pre-transformed). Any that appear are worth knowing about.
        if (m)
        {
            DCVR_LOG_FIRST(20, "SetTransform(%d) [%.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | "
                               "%.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f] caller=%p",
                           state, m->_11, m->_12, m->_13, m->_14, m->_21, m->_22, m->_23, m->_24,
                           m->_31, m->_32, m->_33, m->_34, m->_41, m->_42, m->_43, m->_44,
                           _ReturnAddress());
            if (CaptureActive())
                CaptureLine("SetTransform(%d) row3=(%.3f %.3f %.3f %.3f)", state, m->_41, m->_42,
                            m->_43, m->_44);
        }
        return _device->SetTransform(state, m);
    }

    HRESULT ProxyDevice::SetRenderState(D3DRENDERSTATETYPE state, DWORD value)
    {
        EyeFramesStateDirty();
        if (CaptureActive())
            CaptureLine("SetRenderState(%d, 0x%X)", state, value);
        return _device->SetRenderState(state, value);
    }

    HRESULT ProxyDevice::SetTexture(DWORD stage, IDirect3DBaseTexture9* tex)
    {
        if (stage != 0)
            EyeFramesStateDirty();  // stage 0 is recorded per draw
        if (stage == 0)
            g_s.tex0 = tex;
        if (CaptureActive())
        {
            char buf[96];
            CaptureLine("SetTexture(%u, %s)", stage, TextureDesc(tex, buf, sizeof(buf)));
        }
        return _device->SetTexture(stage, tex);
    }

    HRESULT ProxyDevice::SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value)
    {
        EyeFramesStateDirty();
        if (CaptureActive())
            CaptureLine("SetTextureStageState(%u, %d, 0x%X)", stage, type, value);
        return _device->SetTextureStageState(stage, type, value);
    }

    HRESULT ProxyDevice::SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value)
    {
        EyeFramesStateDirty();
        if (CaptureActive())
            CaptureLine("SetSamplerState(%u, %d, 0x%X)", sampler, type, value);
        return _device->SetSamplerState(sampler, type, value);
    }

    HRESULT ProxyDevice::SetFVF(DWORD fvf)
    {
        EyeFramesStateDirty();
        if (fvf != g_s.fvf)
            DCVR_LOG_FIRST(20, "SetFVF(0x%X) caller=%p", fvf, _ReturnAddress());
        g_s.fvf = fvf;
        if (fvf)
            g_s.decl = nullptr;
        if (CaptureActive())
            CaptureLine("SetFVF(0x%X)", fvf);
        return _device->SetFVF(fvf);
    }

    HRESULT ProxyDevice::SetVertexDeclaration(IDirect3DVertexDeclaration9* decl)
    {
        EyeFramesStateDirty();
        g_s.decl = decl;
        if (decl)
            g_s.fvf = 0;  // until the runtime says otherwise, decode raw
        if (decl && CaptureActive())
        {
            D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1];
            UINT n = MAXD3DDECLLENGTH + 1;
            CaptureLine("SetVertexDeclaration(%p)", decl);
            if (SUCCEEDED(decl->GetDeclaration(el, &n)))
            {
                for (UINT i = 0; i < n && el[i].Stream != 0xFF; ++i)
                    CaptureLine("    element stream=%u offset=%u type=%u usage=%u index=%u",
                                el[i].Stream, el[i].Offset, el[i].Type, el[i].Usage,
                                el[i].UsageIndex);
            }
        }
        return _device->SetVertexDeclaration(decl);
    }

    HRESULT ProxyDevice::SetStreamSource(UINT stream, IDirect3DVertexBuffer9* vb, UINT offset, UINT stride)
    {
        if (stream == 0)
        {
            g_s.vb = vb;
            g_s.vbOffset = offset;
            g_s.vbStride = stride;
        }
        if (CaptureActive())
            CaptureLine("SetStreamSource(%u, %p, %u, %u)", stream, vb, offset, stride);
        return _device->SetStreamSource(stream, vb, offset, stride);
    }

    HRESULT ProxyDevice::SetIndices(IDirect3DIndexBuffer9* ib)
    {
        if (CaptureActive())
            CaptureLine("SetIndices(%p)", ib);
        return _device->SetIndices(ib);
    }

    HRESULT ProxyDevice::SetVertexShader(IDirect3DVertexShader9* vs)
    {
        EyeFramesStateDirty();
        if (vs)
            DCVR_LOG_FIRST(10, "SetVertexShader(%p) caller=%p", vs, _ReturnAddress());
        if (CaptureActive())
            CaptureLine("SetVertexShader(%p)", vs);
        return _device->SetVertexShader(vs);
    }

    HRESULT ProxyDevice::SetPixelShader(IDirect3DPixelShader9* ps)
    {
        EyeFramesStateDirty();
        if (ps)
            DCVR_LOG_FIRST(10, "SetPixelShader(%p) caller=%p", ps, _ReturnAddress());
        if (CaptureActive())
            CaptureLine("SetPixelShader(%p)", ps);
        return _device->SetPixelShader(ps);
    }

    HRESULT ProxyDevice::SetVertexShaderConstantF(UINT start, CONST float* data, UINT count)
    {
        if (CaptureActive() && data)
        {
            for (UINT i = 0; i < count && i < 8; ++i)
                CaptureLine("SetVertexShaderConstantF c%u = (%.4f %.4f %.4f %.4f)", start + i,
                            data[i * 4], data[i * 4 + 1], data[i * 4 + 2], data[i * 4 + 3]);
        }
        return _device->SetVertexShaderConstantF(start, data, count);
    }

    HRESULT ProxyDevice::SetPixelShaderConstantF(UINT start, CONST float* data, UINT count)
    {
        EyeFramesStateDirty();
        if (CaptureActive() && data)
        {
            for (UINT i = 0; i < count && i < 8; ++i)
                CaptureLine("SetPixelShaderConstantF c%u = (%.4f %.4f %.4f %.4f)", start + i, data[i * 4],
                            data[i * 4 + 1], data[i * 4 + 2], data[i * 4 + 3]);
        }
        return _device->SetPixelShaderConstantF(start, data, count);
    }

    HRESULT ProxyDevice::DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT prims)
    {
        ++g_s.dp;
        g_s.prims += prims;
        char args[96];
        NoteDraw("DrawPrimitive", _ReturnAddress(), prims,
                 Fmt(args, sizeof(args), "%s, start=%u, prims=%u", PrimName(type), start, prims));
        if (CaptureActive() && g_s.vb && g_s.vbStride)
        {
            UINT count = VertexCount(type, prims);
            UINT want = (count < (UINT)g_config.captureVerts ? count : (UINT)g_config.captureVerts) * g_s.vbStride;
            std::vector<uint8_t> buf(want);
            UINT got = VbShadowRead(g_s.vb, g_s.vbOffset + start * g_s.vbStride, buf.data(), want);
            if (got)
                CaptureVertices(buf.data(), got, g_s.vbStride, g_s.fvf, count);
            else
                CaptureLine("      (vertex buffer not shadowed)");
        }
        return _device->DrawPrimitive(type, start, prims);
    }

    HRESULT ProxyDevice::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minIndex,
                                              UINT numVerts, UINT startIndex, UINT prims)
    {
        ++g_s.dip;
        g_s.prims += prims;
        char args[128];
        NoteDraw("DrawIndexedPrimitive", _ReturnAddress(), prims,
                 Fmt(args, sizeof(args), "%s, base=%d, min=%u, verts=%u, startIndex=%u, prims=%u",
                     PrimName(type), base, minIndex, numVerts, startIndex, prims));
        if (CaptureActive() && g_s.vb && g_s.vbStride)
        {
            // Index buffers are not shadowed: show the first vertices of the
            // referenced range instead.
            UINT want = (numVerts < (UINT)g_config.captureVerts ? numVerts : (UINT)g_config.captureVerts) * g_s.vbStride;
            std::vector<uint8_t> buf(want);
            UINT got = VbShadowRead(g_s.vb, g_s.vbOffset + (base + minIndex) * g_s.vbStride,
                                    buf.data(), want);
            if (got)
                CaptureVertices(buf.data(), got, g_s.vbStride, g_s.fvf, numVerts);
        }
        return _device->DrawIndexedPrimitive(type, base, minIndex, numVerts, startIndex, prims);
    }

    HRESULT ProxyDevice::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT prims, CONST void* data, UINT stride)
    {
        ++g_s.dpup;
        g_s.prims += prims;
        char args[96];
        NoteDraw("DrawPrimitiveUP", _ReturnAddress(), prims,
                 Fmt(args, sizeof(args), "%s, prims=%u, stride=%u", PrimName(type), prims, stride));
        const bool gameDraw = g_s.InGameTarget() && g_s.fvf == 0x1C4 && stride == 32 && data;
        GteView view;
        if (gameDraw)
            view = GteRead(g_s.rtW, g_s.rtH);
        if (CaptureActive())
        {
            UINT count = VertexCount(type, prims);
            CaptureVertices((const uint8_t*)data, count * stride, stride, g_s.fvf, count);
            if (gameDraw && view.live)
            {
                // The unprojection under test (gte_view.h): view-space x y z per vertex.
                const float* f = (const float*)data;
                UINT shown = count < (UINT)g_config.captureVerts ? count : (UINT)g_config.captureVerts;
                for (UINT v = 0; v < shown; ++v, f += 8)
                {
                    if (!HasDepth(f[3]))
                        continue;
                    float p[3];
                    Unproject(view, f[0], f[1], f[3], p);
                    CaptureLine("      v%u: view=(%.1f %.1f %.1f)", v, p[0], p[1], p[2]);
                }
            }
        }
        if (gameDraw)
            ++g_s.gameDrawsThisFrame;
        if (gameDraw && StereoActive())
            return StereoDrawUP(_device, view, type, prims, data, stride, g_s.rtW, g_s.rtH);
        return _device->DrawPrimitiveUP(type, prims, data, stride);
    }

    HRESULT ProxyDevice::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT minIndex, UINT numVerts,
                                                UINT prims, CONST void* indices, D3DFORMAT ifmt,
                                                CONST void* data, UINT stride)
    {
        ++g_s.dipup;
        g_s.prims += prims;
        char args[128];
        NoteDraw("DrawIndexedPrimitiveUP", _ReturnAddress(), prims,
                 Fmt(args, sizeof(args), "%s, min=%u, verts=%u, prims=%u, ifmt=%d, stride=%u",
                     PrimName(type), minIndex, numVerts, prims, ifmt, stride));
        if (CaptureActive() && indices)
        {
            char line[160];
            int len = 0;
            UINT shown = VertexCount(type, prims);
            if (shown > 12)
                shown = 12;
            for (UINT i = 0; i < shown; ++i)
            {
                UINT idx = ifmt == D3DFMT_INDEX32 ? ((const UINT*)indices)[i]
                                                  : ((const USHORT*)indices)[i];
                len += snprintf(line + len, sizeof(line) - len, " %u", idx);
            }
            CaptureLine("      indices:%s", line);
            CaptureVertices((const uint8_t*)data + minIndex * stride, numVerts * stride, stride,
                            g_s.fvf, numVerts);
        }
        return _device->DrawIndexedPrimitiveUP(type, minIndex, numVerts, prims, indices, ifmt, data, stride);
    }

    HRESULT ProxyDevice::StretchRect(IDirect3DSurface9* src, CONST RECT* srcRect, IDirect3DSurface9* dst,
                                     CONST RECT* dstRect, D3DTEXTUREFILTERTYPE filter)
    {
        ++g_s.blits;
        char a[128], b[128];
        DCVR_LOG_FIRST(20, "StretchRect(%s -> %s, filter=%d) caller=%p", SurfaceDesc(src, a, sizeof(a)),
                       SurfaceDesc(dst, b, sizeof(b)), filter, _ReturnAddress());
        if (CaptureActive())
            CaptureLine("StretchRect(%s -> %s, filter=%d)", SurfaceDesc(src, a, sizeof(a)),
                        SurfaceDesc(dst, b, sizeof(b)), filter);
        const HRESULT hr = _device->StretchRect(src, srcRect, dst, dstRect, filter);
        // A smaller surface stretched into a game-sized target: a
        // video frame (step 69). Step 72: no longer only after 10 Presents without
        // game draws -- the in-game videos (new game) came with game draws too, so
        // they were never shown. (The video surface is itself a render target, usage 1:
        // step 72 also required non-render-target sources and showed none -- step 73.)
        if (SUCCEEDED(hr) && src && dst && StereoActive())
        {
            D3DSURFACE_DESC sd, dd;
            if (SUCCEEDED(src->GetDesc(&sd)) && SUCCEEDED(dst->GetDesc(&dd)) && sd.Width < dd.Width &&
                sd.Height < dd.Height && dd.Width != g_s.bbW)
            {
                DCVR_LOG_FIRST(8, "video: %ux%u surface (usage 0x%X) stretched into the %ux%u target -- shown in the "
                                  "headset (presents without game draws %u)",
                               sd.Width, sd.Height, sd.Usage, dd.Width, dd.Height, g_s.presentsWithoutGameDraw);
                StereoVideoFrame(_device, src, dd.Width, dd.Height);
            }
        }
        return hr;
    }

    HRESULT ProxyDevice::UpdateSurface(IDirect3DSurface9* src, CONST RECT* srcRect, IDirect3DSurface9* dst,
                                       CONST POINT* dstPoint)
    {
        ++g_s.blits;
        char a[128], b[128];
        DCVR_LOG_FIRST(20, "UpdateSurface(%s -> %s) caller=%p", SurfaceDesc(src, a, sizeof(a)),
                       SurfaceDesc(dst, b, sizeof(b)), _ReturnAddress());
        if (CaptureActive())
            CaptureLine("UpdateSurface(%s -> %s)", SurfaceDesc(src, a, sizeof(a)), SurfaceDesc(dst, b, sizeof(b)));
        return _device->UpdateSurface(src, srcRect, dst, dstPoint);
    }

    HRESULT ProxyDevice::UpdateTexture(IDirect3DBaseTexture9* src, IDirect3DBaseTexture9* dst)
    {
        ++g_s.blits;
        ++g_s.texUpdates;
        char a[96], b[96];
        DCVR_LOG_FIRST(20, "UpdateTexture(%s -> %s) caller=%p", TextureDesc(src, a, sizeof(a)),
                       TextureDesc(dst, b, sizeof(b)), _ReturnAddress());
        if (CaptureActive())
            CaptureLine("UpdateTexture(%s -> %s)", TextureDesc(src, a, sizeof(a)), TextureDesc(dst, b, sizeof(b)));
        return _device->UpdateTexture(src, dst);
    }

    HRESULT ProxyDevice::ColorFill(IDirect3DSurface9* surface, CONST RECT* rect, D3DCOLOR color)
    {
        ++g_s.blits;
        if (CaptureActive())
        {
            char a[128];
            CaptureLine("ColorFill(%s, color=%08X)", SurfaceDesc(surface, a, sizeof(a)), color);
        }
        return _device->ColorFill(surface, rect, color);
    }
}
