#include "proxy_d3d9.h"
#include "proxy_device.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/safety.h"
#include "../vr/vr_session.h"
#include "../vr/vr_submit.h"

namespace dcvr
{
    HWND g_gameWindow = nullptr;  // the game window (video skip, step 68)

    ProxyD3D9::ProxyD3D9(IDirect3D9* d3d) : _d3d(d3d), _ref(1) {}

    HRESULT ProxyD3D9::QueryInterface(REFIID riid, void** ppvObj)
    {
        if (!ppvObj)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirect3D9)
        {
            AddRef();
            *ppvObj = this;
            return S_OK;
        }
        return _d3d->QueryInterface(riid, ppvObj);
    }

    ULONG ProxyD3D9::AddRef()
    {
        return InterlockedIncrement(&_ref);
    }

    ULONG ProxyD3D9::Release()
    {
        ULONG left = InterlockedDecrement(&_ref);
        if (left == 0)
        {
            _d3d->Release();
            delete this;
        }
        return left;
    }

    HRESULT ProxyD3D9::CreateDevice(UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow,
                                    DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pp,
                                    IDirect3DDevice9** ppDevice)
    {
        if (pp)
        {
            Log("CreateDevice: adapter=%u type=%d hwnd=%p behavior=0x%X backbuffer=%ux%u fmt=%d "
                "count=%u msaa=%d swap=%d windowed=%d depth=%d fmt=%d flags=0x%X refresh=%u interval=0x%X",
                Adapter, DeviceType, hFocusWindow, BehaviorFlags, pp->BackBufferWidth,
                pp->BackBufferHeight, pp->BackBufferFormat, pp->BackBufferCount,
                pp->MultiSampleType, pp->SwapEffect, pp->Windowed, pp->EnableAutoDepthStencil,
                pp->AutoDepthStencilFormat, pp->Flags, pp->FullScreen_RefreshRateInHz,
                pp->PresentationInterval);
        }
        // The DXVK interop's locks only lock with a multithreaded device
        // (d3d9_vr.h), so VR forces the flag on.
        if (g_config.vrEnabled && VrInit())
            BehaviorFlags |= D3DCREATE_MULTITHREADED;
        g_gameWindow = hFocusWindow ? hFocusWindow : (pp ? pp->hDeviceWindow : nullptr);
        IDirect3DDevice9* real = nullptr;
        HRESULT hr = _d3d->CreateDevice(Adapter, DeviceType, hFocusWindow, BehaviorFlags, pp, &real);
        if (FAILED(hr) || !real)
        {
            Log("CreateDevice failed: 0x%08X", (unsigned)hr);
            if (ppDevice)
                *ppDevice = nullptr;
            return hr;
        }
        if (VrReady())
            VrSubmitInit(real);
        SafetyNotifyUser();
        *ppDevice = new ProxyDevice(real, this);
        Log("CreateDevice: ok, real=%p proxy=%p", real, *ppDevice);
        return hr;
    }
}
