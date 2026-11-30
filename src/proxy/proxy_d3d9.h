#pragma once
// IDirect3D9 wrapper: forwards everything and wraps the device CreateDevice
// returns.

#include <d3d9.h>
#include <windows.h>

namespace dcvr
{
    struct ProxyD3D9 : IDirect3D9
    {
        IDirect3D9* _d3d;
        volatile LONG _ref;

        explicit ProxyD3D9(IDirect3D9* d3d);

        STDMETHOD(QueryInterface)(THIS_ REFIID riid, void** ppvObj);
        STDMETHOD_(ULONG, AddRef)(THIS);
        STDMETHOD_(ULONG, Release)(THIS);
        STDMETHOD(RegisterSoftwareDevice)(THIS_ void* pInitializeFunction) { return _d3d->RegisterSoftwareDevice(pInitializeFunction); }
        STDMETHOD_(UINT, GetAdapterCount)(THIS) { return _d3d->GetAdapterCount(); }
        STDMETHOD(GetAdapterIdentifier)(THIS_ UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER9* pIdentifier) { return _d3d->GetAdapterIdentifier(Adapter, Flags, pIdentifier); }
        STDMETHOD_(UINT, GetAdapterModeCount)(THIS_ UINT Adapter, D3DFORMAT Format) { return _d3d->GetAdapterModeCount(Adapter, Format); }
        STDMETHOD(EnumAdapterModes)(THIS_ UINT Adapter, D3DFORMAT Format, UINT Mode, D3DDISPLAYMODE* pMode) { return _d3d->EnumAdapterModes(Adapter, Format, Mode, pMode); }
        STDMETHOD(GetAdapterDisplayMode)(THIS_ UINT Adapter, D3DDISPLAYMODE* pMode) { return _d3d->GetAdapterDisplayMode(Adapter, pMode); }
        STDMETHOD(CheckDeviceType)(THIS_ UINT Adapter, D3DDEVTYPE DevType, D3DFORMAT AdapterFormat, D3DFORMAT BackBufferFormat, BOOL bWindowed) { return _d3d->CheckDeviceType(Adapter, DevType, AdapterFormat, BackBufferFormat, bWindowed); }
        STDMETHOD(CheckDeviceFormat)(THIS_ UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat) { return _d3d->CheckDeviceFormat(Adapter, DeviceType, AdapterFormat, Usage, RType, CheckFormat); }
        STDMETHOD(CheckDeviceMultiSampleType)(THIS_ UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType, DWORD* pQualityLevels) { return _d3d->CheckDeviceMultiSampleType(Adapter, DeviceType, SurfaceFormat, Windowed, MultiSampleType, pQualityLevels); }
        STDMETHOD(CheckDepthStencilMatch)(THIS_ UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat) { return _d3d->CheckDepthStencilMatch(Adapter, DeviceType, AdapterFormat, RenderTargetFormat, DepthStencilFormat); }
        STDMETHOD(CheckDeviceFormatConversion)(THIS_ UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SourceFormat, D3DFORMAT TargetFormat) { return _d3d->CheckDeviceFormatConversion(Adapter, DeviceType, SourceFormat, TargetFormat); }
        STDMETHOD(GetDeviceCaps)(THIS_ UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS9* pCaps) { return _d3d->GetDeviceCaps(Adapter, DeviceType, pCaps); }
        STDMETHOD_(HMONITOR, GetAdapterMonitor)(THIS_ UINT Adapter) { return _d3d->GetAdapterMonitor(Adapter); }
        STDMETHOD(CreateDevice)(THIS_ UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DDevice9** ppReturnedDeviceInterface);
    };
}
