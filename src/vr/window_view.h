#pragma once
// Window view (2026-11-22, [vr] window_view, VR menu View > Window view): the game seen through a framed window
// that floats in the room in front of where you recentred, still in 3D (each eye looks through it from where it
// is, so moving your head looks round the inside). Outside the frame the view is dark. Drawn into the finished
// eye image after the comfort vignette and before the VR menu, as the vignette is (no render target, submit or
// read-back change). Only over frames the game drew from the head; menus and videos keep their own screen.

#include <d3d9.h>

namespace dcvr
{
    void WindowViewDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height);
}
