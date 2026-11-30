#pragma once
// God mode research (2026-11-22, [diag] god_research, off by default): what the game does when the mod moves a
// character, before picking up, pushing, flicking or squashing is built. Each test is a VR menu button; the
// scene thread moves Regina (slot 10) or the nearest dinosaur and writes every build's position fields to
// dcvr_god.txt.
//
// Round 1 (step 149) wrote only +0x14..+0x1C: the game puts it back every build (it is the translation of
// the record's drawing matrix, +0x00..+0x13 being its rotation), so nothing moved but the camera that reads it.
// Round 2 (step 150) writes the short vector at +0x20 (x y z; state watch: +0x22 changed on stairs) first on
// its own, then together with every other copy (+0x14 matrix, +0x34 previous, +0x13C), to see which one holds.

#include <cstdint>

namespace dcvr
{
    enum GodTest
    {
        GodLiftRegina,  // 50 cm up: +0x22 alone for 1.5 s, then with +0x18 for 1.5 s, then let go
        GodPushRegina,  // 1 m along her facing via +0x20 alone; 3 s later back via every copy
        GodLiftDino,
        GodPushDino,
        GodSnapshot,    // Regina's and the nearest dinosaur's whole records (0x260 bytes), for finding health
        GodTestCount
    };
    const char* GodTestName(int test);
    // Any thread (the VR menu): runs the test from the next scene build.
    void GodResearchRequest(int test);
    // The game's thread, each scene build (head_camera.cpp DcvrSceneDrawEnter); g = the game's state block.
    void GodResearchSceneBuild(uint8_t* g);
}
