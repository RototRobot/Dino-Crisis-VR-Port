#pragma once
// Comfort vignette (step 55): the edges of each eye darken while the camera
// moves the player artificially (chase / first-person turning and following).
// Drawn into the finished eye target just before it is submitted.

#include <d3d9.h>

namespace dcvr
{
    // Camera motion this frame, 0 (still) .. 1 (fast); scene thread.
    void ComfortSetMotion(float amount);
    // Draws the vignette into both halves of the eye target (draw thread,
    // between the game's draws: every state it touches is restored).
    void ComfortDrawVignette(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height);
}
