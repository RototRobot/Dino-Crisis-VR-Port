#pragma once
// Ammo finder (step 130, research; [diag] ammo_finder = 0 by default). Watches the game's work struct
// (G) during live gameplay and counts, per byte, how often it dropped by exactly one and how often it
// changed any other way. dcvr_ammo_finder.txt (beside the game) lists the bytes that dropped by one at
// least 3 times and changed little otherwise, with the times of each drop, rewritten every 5 s: fire
// single shots a few seconds apart and the ammo bytes drop at the shot times.

#include <cstdint>

namespace dcvr
{
    // Scene thread, each scene build (G: the game's work struct); live = gameplay, not a cutscene.
    void AmmoFinderOnScene(const uint8_t* g, bool live);
}
