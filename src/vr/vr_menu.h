#pragma once
// In-headset settings menu (step 70).
//
// Hold both grips to open / close. A panel ~1.1 m ahead of where the head
// looks when it opens, fixed in the room; a laser from the right controller
// points at it. Right trigger clicks / drags, the right stick moves the
// selection (up / down) and changes values (left / right), B closes. While it
// is open the controllers send nothing to the game. Settings apply at once and
// are saved to dcvr.ini when it closes.
//
// The panel is drawn with GDI into a texture (no font library) and composited
// into the finished eye frame like the vignette.

#include <d3d9.h>

namespace dcvr
{
    bool VrMenuOpen();
    void VrMenuToggle();

    struct MenuInput
    {
        bool trigger;   // right trigger (or the left when the right is missing)
        bool lower;     // A / right touchpad click
        bool upper;     // B / right menu
        float stickX, stickY;
    };
    // Draw thread, once per frame while open (vr_input).
    void VrMenuUpdate(const MenuInput& in);
    // Into the finished eye target, before it is submitted.
    void VrMenuDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height);
}
