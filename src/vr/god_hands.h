#pragma once
// God hands (step 151, 2026-11-22, [vr] god_hands, Diorama view only, third person): reach into the diorama.
// - Grip with a hand at a dinosaur (or Regina): it is held and follows the hand; let go and the game drops it.
// - Trigger + A (the lower face button) together on a hand at a dinosaur: knocked back the way the hand was
//   moving (the raptor's own knocked-back reaction, state 0x0604, as a laser fence does) and hurt
//   (god_push_damage off +0x118; at 0 or below it dies). Regina is knocked over (0x0A05, step 152), not hurt.
//   Step 152: the flick fires when trigger or A is let go, so the swing while they are held sets the way.
// The position written is the record's short vector at +0x20 (FINDINGS "Character position": the game rebuilds
// every other copy from it).

#include <cstdint>

namespace dcvr
{
    // Input thread: the character slot this physical hand (0 left, 1 right) is at now, or -1.
    int GodHandsNear(int phys);
    // Input thread: a grip went down at a character -- hold it (the slot GodHandsNear gave).
    void GodHandsGrab(int phys, int slot);
    void GodHandsRelease(int phys);
    bool GodHandsHolding(int phys);
    // Any thread: the grab (kGrip*, body_model.h) this physical hand holds Regina by, -1 none or not her.
    int GodHandsGrip(int phys);
    // Any thread: Regina is held (step 168: the camera stays put, the stick moves it).
    bool GodHandsCarrying();
    // Input thread: Trigger + A pressed together at a character.
    void GodHandsPush(int phys, int slot);
    // Game thread, each scene build after the camera is set. active: Diorama view, third person, own camera,
    // not a cutscene. g = the game's state block.
    void GodHandsSceneBuild(uint8_t* g, bool active);
}
