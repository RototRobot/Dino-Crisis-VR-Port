#pragma once
// Culling experiments (FINDINGS.md section 9). The game hides what its fixed
// camera cannot see at two levels:
//
// A. Screen rectangle: the six PS1-library mesh renderers (0x5F0F60,
//    0x5F1330, 0x5F16A0, 0x5F1890, 0x5F1BD0, 0x5F1DB0) drop a polygon when
//    all its vertices are left of x=0, right of x=320, above y=0 or below
//    y=240. 24 conditional jumps; patched to fall through. The GTE's own
//    limits (vertices beyond +-1024 px or too near) still apply.
// B. Room parts: the room loop in the scene draw (0x44D796) skips a part
//    whose flags (+0x30) lack bit 1, or whose parent lacks it. Bit 1 is set
//    and cleared by the game's scripts (per camera). Patched to draw all
//    existing parts.
//
// Every patch checks the original bytes first and is undone when toggled off.

#include <cstdint>

namespace dcvr
{
    void CullingSetRect(bool off);
    // Semi-transparent room polygons (laser walls) drawn from both sides.
    void CullingSetTwoSidedTransparent(bool on);
    // Step 173: the game's own root camera for this scene build (rows s16 4096 = 1, translation); a see-through
    // back face is kept only when it faces it. nullptr: not known (kept as before).
    void CullingSetGameCamera(const int16_t* rows, const float t[3]);
    // NCLIP answers for the head instead of the game camera (step 76). HeadZ: where
    // the head is on the game camera's view z during a scene build; 0 = not in one.
    void CullingSetHeadFacing(bool on);
    void CullingSetHeadZ(float z);
    // First person with the player's model drawn (step 78), for a scene build:
    // mode 1 hides the head, 2 all but the forearms and hands. nullptr = off.
    void CullingSetBody(const uint8_t* entity, int mode);
    void CullingSetRoomParts(bool all);
    bool CullingRectOff();
    bool CullingRoomPartsAll();
}
