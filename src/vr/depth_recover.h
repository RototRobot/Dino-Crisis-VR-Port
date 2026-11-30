#pragma once
// Depth for vertices GOG's patch sends without it (FINDINGS.md section 10).
//
// GOG's rhw = 3276.8 / SZ only works where its caves copied the GTE depth
// into the packet. The object renderers that read the shared, pre-transformed
// vertex array (0x5F1890, 0x5F16A0) and two others write a placeholder
// (0xCCD -> rhw 1.0), and game code GOG never patched (the player's shadow,
// effects) leaves the field empty (rhw 1.0 too). In the headset those
// vertices fell back to the flat 2.5 m screen: the shadow floated, and the
// characters slid against the room as the head moved.
//
// Every projected point passes through RTPS (0x5F5030) or RTPT (0x5F52B0).
// Both are hooked: after each call, the screen position (GOG's float and the
// integer one) and its depth are recorded. A depth-less vertex in a 3D scene
// is then looked up by its screen position. Two frames are kept, since the
// game may draw the ordering table it built in the previous frame.

#include "gte_view.h"

#include <cstdint>

namespace dcvr
{
    // Patches the two GTE entry points (known build only, bytes checked).
    void DepthRecoverInstall();
    // Once per scene build (the scene draw hook, on the game's scene thread --
    // not Present: the scene is built on another thread than it is drawn).
    void DepthRecoverFrame();
    // A vertex at RT position (sx, sy): its rhw from the recorded depth.
    bool DepthRecoverLookup(const GteView& v, float sx, float sy, float* rhw);
    // A shape none (or not all) of whose corners matched: the farthest depth
    // recorded within a few pixels of its centre (the shadow: a quad projected
    // around the player's feet). The whole shape gets that one depth.
    bool DepthRecoverLookupNear(const GteView& v, float sx, float sy, float* rhw);
    // Only a point the GTE projected at exactly this position (1/16 px) in this
    // or the last scene build -- no neighbours (step 64: effects vs 2D text).
    bool DepthRecoverLookupExact(const GteView& v, float sx, float sy, float* rhw);
    // A projected point within one PS1 pixel of (sx, sy): the middle of a billboard's
    // box (step 77: keypad lights).
    bool DepthRecoverLookupCentre(const GteView& v, float sx, float sy, float* rhw);
    // The nearest point projected within a few pixels of (sx, sy): a light on a wall
    // (step 78: keypad lights).
    bool DepthRecoverLookupNearest(const GteView& v, float sx, float sy, float* rhw);
    // Character points nearer than this stay out of the near lookups: the player's own
    // body in first person. 0 = none. Set for a scene build.
    void DepthRecoverSetMinSz(int32_t sz);
    // The SZ of three vertices of the shared object array (0x6B86C0), by index.
    bool DepthRecoverObjectSz(const uint16_t* indices, int32_t sz[3]);
    // A 3D scene was built in the last 250 ms (outside: title, menus, videos).
    bool DepthRecoverLive();
    // Object renderer packets given the real SZ / left with the placeholder.
    void DepthRecoverObjectStats(unsigned* real, unsigned* missing);
    // Counters for the log: lookups and hits since the last call.
    void DepthRecoverStats(unsigned* lookups, unsigned* hits);
    // Running totals since start (never reset; step 123's problem detector).
    void DepthRecoverTotals(unsigned* lookups, unsigned* hits, unsigned* objReal, unsigned* objMissing);
}
