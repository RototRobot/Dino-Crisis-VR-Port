#pragma once
// The eye image's colour pass (step 107, VR menu Graphics): brightness, contrast, gamma and
// sharpening, on the finished eye target before the vignette and the menu. The target is copied
// (StretchRect, as the desktop mirror copies it) into a texture of ours, then drawn back through a
// pixel shader (post.hlsl, compiled ahead into post_ps.h). Only runs when a setting is off its
// neutral value and [graphics] post_process = 1; any failure turns it off for the session.

#include <d3d9.h>

namespace dcvr
{
    void PostProcessEye(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height);
    void PostRelease();  // device reset / shutdown
}
