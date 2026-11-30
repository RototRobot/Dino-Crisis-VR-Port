#pragma once
// Ammo on the wrist (step 131; [vr] ammo_wrist, VR menu Gun > Ammo on wrist). The game's fire code
// (0x48711b and nine like it, called from Regina's state tables at 0x65DDC8..) takes one from a word of
// hers, low byte the rounds in the gun and high byte the ammo type, then one from the inventory item with
// id type + 0x10 (0x430BE5: slots of 4 bytes at G+0x9EBC, id then count, G+0x9AEE of them; type 0xA takes
// none). The step 130 finder caught that word at G+0x1C8E (17) and the pistol ammo item at G+0x9EC5 (28,
// as the inventory showed). The other fire routines use the words 2 and 4 bytes before it; the one that
// last dropped by one is shown, logged on every change to confirm it for the other guns.

#include <cstdint>

namespace dcvr
{
    // Scene thread, each scene build (G: the game's work struct); live = gameplay, not a cutscene.
    void AmmoWristOnScene(const uint8_t* g, bool live);
    // Draw thread: rounds in the gun and spare (-1: none counted); false when there is nothing to show.
    // version changes whenever either does.
    bool AmmoWristValues(int* loaded, int* spare, unsigned* version);
}
