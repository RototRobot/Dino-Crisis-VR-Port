#pragma once
// Research instruments.
//
// Frame capture: the capture key (F11) or [research] capture_frame writes the
// next whole frame to dcvr_capture_<frame>.txt: every D3D9 call with its
// arguments, the GOG ddraw.dll code that made it, the game code that started
// it (stack scan), and a few decoded vertices per draw.
//
// Call-site histogram: every draw is attributed to the nearest game return
// addresses; the busiest chains are written to dcvr.log periodically and at
// exit. That list is where the game's render functions are.

#include <windows.h>
#include <cstdint>

namespace dcvr
{
    bool CaptureActive();

    // Called from Present, before forwarding. Ends a capture in progress and
    // decides (key / configured frame) whether the next frame is captured.
    void CaptureOnPresent(unsigned frame);

    void CaptureLine(const char* fmt, ...);
    // Called when a capture starts, to write the mod's state into it.
    void CaptureSetStateWriter(void (*writer)());
    void CaptureVertices(const uint8_t* data, UINT bytes, UINT stride, DWORD fvf, UINT count);

    void SitesRecord(const uintptr_t* rets, int n, UINT prims);
    void SitesDump(const char* why);
}
