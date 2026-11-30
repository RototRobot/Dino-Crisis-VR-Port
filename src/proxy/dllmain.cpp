// d3d9.dll proxy. GOG's ddraw.dll imports d3d9.dll statically, so this file
// in the game folder is loaded in place of the system one. Every export is
// resolved from the real backend (system d3d9, or d3d9_dxvk.dll) at first use.

#include "proxy_d3d9.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/watchdog.h"
#include "../common/safety.h"
#include "../re/capture.h"
#include "../re/game_image.h"

#include <windows.h>
#include <intrin.h>
#include <cstdio>
#include <cstring>

using namespace dcvr;

namespace
{
    HMODULE g_backend = nullptr;

    // Real entry points, in the order of kExportNames.
    const char* const kExportNames[] = {
        "Direct3DCreate9", "Direct3DCreate9Ex", "D3DPERF_BeginEvent", "D3DPERF_EndEvent",
        "D3DPERF_GetStatus", "D3DPERF_QueryRepeatFrame", "D3DPERF_SetMarker",
        "D3DPERF_SetOptions", "D3DPERF_SetRegion", "DebugSetLevel", "DebugSetMute",
        "Direct3DShaderValidatorCreate9", "PSGPError", "PSGPSampleTexture",
    };
    const int kExportCount = sizeof(kExportNames) / sizeof(kExportNames[0]);
    FARPROC g_real[kExportCount] = {};

    void LoadBackend()
    {
        char path[MAX_PATH];
        if (g_config.useDxvk)
        {
            snprintf(path, sizeof(path), "%s\\d3d9_dxvk.dll", g_dllDir);
        }
        else
        {
            GetSystemDirectoryA(path, MAX_PATH);  // SysWOW64 for a 32-bit process
            strcat_s(path, "\\d3d9.dll");
        }
        g_backend = LoadLibraryA(path);
        Log("backend: %s -> %p", path, g_backend);
        if (!g_backend)
            return;
        for (int i = 0; i < kExportCount; ++i)
            g_real[i] = GetProcAddress(g_backend, kExportNames[i]);
    }
}

extern "C" void __stdcall EnsureBackend()
{
    // Single-threaded in practice (ddraw creates D3D9 once); LoadLibrary is
    // refcounted, so a race would only cost a duplicate log line.
    if (!g_backend)
        LoadBackend();
}

extern "C" IDirect3D9* WINAPI Direct3DCreate9(UINT sdk)
{
    EnsureBackend();
    typedef IDirect3D9*(WINAPI * Fn)(UINT);
    Fn real = (Fn)g_real[0];
    IDirect3D9* d3d = real ? real(sdk) : nullptr;
    Log("Direct3DCreate9(%u) -> real %p, caller %p", sdk, d3d, _ReturnAddress());
    return d3d ? new ProxyD3D9(d3d) : nullptr;
}

// The rest pass straight through. x86 naked stubs: make sure the backend is
// loaded, then jump to the real export with the caller's stack untouched.
#define DCVR_PASSTHROUGH(name, index)                                          \
    extern "C" __declspec(naked) void name##_stub()                            \
    {                                                                          \
        __asm pushad                                                           \
        __asm call EnsureBackend                                               \
        __asm popad                                                            \
        __asm jmp dword ptr [g_real + index * 4]                               \
    }

DCVR_PASSTHROUGH(Direct3DCreate9Ex, 1)
DCVR_PASSTHROUGH(D3DPERF_BeginEvent, 2)
DCVR_PASSTHROUGH(D3DPERF_EndEvent, 3)
DCVR_PASSTHROUGH(D3DPERF_GetStatus, 4)
DCVR_PASSTHROUGH(D3DPERF_QueryRepeatFrame, 5)
DCVR_PASSTHROUGH(D3DPERF_SetMarker, 6)
DCVR_PASSTHROUGH(D3DPERF_SetOptions, 7)
DCVR_PASSTHROUGH(D3DPERF_SetRegion, 8)
DCVR_PASSTHROUGH(DebugSetLevel, 9)
DCVR_PASSTHROUGH(DebugSetMute, 10)
DCVR_PASSTHROUGH(Direct3DShaderValidatorCreate9, 11)
DCVR_PASSTHROUGH(PSGPError, 12)
DCVR_PASSTHROUGH(PSGPSampleTexture, 13)

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameA(inst, g_dllDir, sizeof(g_dllDir));
        if (char* slash = strrchr(g_dllDir, '\\'))
            *slash = 0;
        LogOpen(g_dllDir);
        Log("dcvr d3d9 proxy loaded (built " __DATE__ " " __TIME__ ") from %s", g_dllDir);
        ConfigLoad(g_dllDir);
        SafetyStart(g_dllDir);
        GameImageInit();
        WatchdogStart();
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        SitesDump("exit");
        SafetyCleanExit();
        Log("unloading");
        LogClose();
    }
    return TRUE;
}
