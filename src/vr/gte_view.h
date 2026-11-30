#pragma once
#include <cmath>
// The game's software GTE state, read live, and the mapping between a
// pre-transformed D3D vertex in GOG's game render target and the view-space
// point it came from (FINDINGS.md section 6):
//
//   sx_psx = (sx_rt - drawOffset) / scaleX          (scaleX: GOG sets it to RT width / 320)
//   z      = 3276.8 / rhw                           (GOG: rhw = 3276.8 / GTE SZ)
//   x      = (sx_psx - OFX) * z / H
//   y      = (sy_psx - OFY) * z / H
//
// View space is the GTE's: x right, y down, z forward, in game units.

namespace dcvr
{
    struct GteView
    {
        bool valid = false;   // usable (live values, or the fallback)
        bool live = false;    // read from the game (known build and H > 0)
        int h = 0;            // projection distance, 0x686ED8
        int ofx = 0, ofy = 0; // screen offset, 0x686ED0 / 0x686ED4
        float scaleX = 0, scaleY = 0;  // PS1 pixel -> RT pixel, 0x66C530 / 0x66C534
        float drawOffset = 0; // added to x and y in the GPU handlers, 0x686FC8
    };

    const float kRhwNumerator = 3276.8f;  // 0x62048C

    // Snapshot of the GTE globals. When the game has not set them up (title,
    // menus) a 320x240 PS1 screen filling the rtWidth x rtHeight target is
    // assumed, so 2D screens can still be placed.
    GteView GteRead(unsigned rtWidth, unsigned rtHeight);

    // Logs the parameters when any of them change (rate-limited).
    void GteLogIfChanged(const GteView& v, unsigned frame);

    // A vertex has no depth when rhw == 1 (a packet GOG gave no SZ) or when
    // GOG wrote its placeholder SZ 0xCCD (rhw 3276.8 / 3277: characters,
    // decals, 2D prims; FINDINGS section 9). Step 28 treated the placeholder
    // as a real 3.3 m depth: the depth buffer then hid Regina behind nearer floor.
    inline bool HasDepth(float rhw)
    {
        return rhw != 1.0f && rhw > 0.0f && fabsf(rhw - 3276.8f / 3277.0f) > 2e-6f;
    }

    // Culling experiment: the game sets H once (SetGeomScreen 0x5F3AA0, one
    // caller at 0x406310), so writing a smaller H widens the field of view the
    // game projects and culls with. The unprojection reads the live H, so the
    // headset image stays correct; the desktop picture zooms out.
    // 0 restores the game's own value.
    void GteSetHOverride(int h);
    // Call once per frame: re-applies the override if the game wrote H.
    void GteApplyHOverride();

    void Unproject(const GteView& v, float sx, float sy, float rhw, float out[3]);
    // Returns false if the point is behind the near plane.
    bool Project(const GteView& v, const float p[3], float* sx, float* sy, float* rhw);
}
