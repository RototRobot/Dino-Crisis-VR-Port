#pragma once
// Health and bleeding on the off hand's wrist (step 165; [vr] health_wrist, VR menu View > Health on wrist).
// Regina's record (G+0x1A48): +0x118 health, +0x11A max (2400), +0x1C0 bit 4 bleeding (FINDINGS, Health: the
// game's bleed code 0x45B3D8 takes 1 health every 18 ticks of the +0x1E8 timer while it is set; a hemostat or
// the timer running out clears it).

#include <cstdint>

namespace dcvr
{
    // Scene thread, each scene build (G: the game's work struct); live = gameplay, not a cutscene.
    void HealthWristOnScene(const uint8_t* g, bool live);
    // Draw thread: health, max and bleeding; false when there is nothing to show. version changes with any.
    bool HealthWristValues(int* health, int* maxHealth, bool* bleeding, unsigned* version);
    // Step 171 ([vr] struggle_hint): Regina's state word +0x3C each scene build (FINDINGS "Regina's state":
    // 0x0C05 held by a dinosaur through a whole grab); true on the draw thread while it is.
    void StruggleOnScene(const uint8_t* g, bool live);
    bool StruggleNow();
}
