#pragma once
// Screenshot burst for bug captures (step 56): when a capture starts, the next
// few finished eye frames (both eyes, side by side) are read back from OUR eye
// target -- never GOG's render target -- into system memory, halved, and
// written as dcvr_capture_<frame>_shot<n>.bmp beside the capture file.

#include <d3d9.h>

namespace dcvr
{
    // Present thread, when a capture file is opened.
    void ScreenshotBurstStart(unsigned captureFrame);
    // Draw thread, a finished eye frame just before it is submitted.
    void ScreenshotOnEyeFrame(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height);
    // Frees the system-memory copy (device reset / shutdown).
    void ScreenshotRelease();
    // Shots still to take (the capture file stays open until then).
    bool ScreenshotBurstActive();
    void ScreenshotBurstCancel();
}
