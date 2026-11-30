#pragma once
// State watch (step 135, research; [diag] state_watch = 0 by default). Writes dcvr_state_watch.txt beside
// the game, with dcvr.log's clock: every 100 ms, the words of each character's record (G+0x288, 0x260
// each; Regina slot 10) that changed, leaving out the ones that change most frames (animation counters)
// and the position / angles (shown on their own); the game's G+0x3C / G+0x40 on change; the pad word the
// game gets on change; and marked events (aim, attack, view mode, capture). To find the game's "Regina
// is grabbed / hurt" state, what a view change does to the dinosaurs, and what slides her while aiming.

#include <cstdint>

namespace dcvr
{
    // Scene thread, each scene build (G: the game's work struct); live = gameplay, not a cutscene.
    void StateWatchOnScene(const uint8_t* g, bool live);
    // Any thread: the pad word the game receives (each read).
    void StateWatchPad(uint32_t word);
    // Any thread: a marked line.
    void StateWatchEvent(const char* fmt, ...);
}
