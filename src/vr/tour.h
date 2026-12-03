#pragma once
// Room tour (step 134; [diag] tour = 1, key [diag] key_tour_next = F2, VR menu "Room tour: next room").
// For testing every room without playing to it. The game's rooms hang together by door records: each room's
// triggers are 32 pointers at G+0x1E8 (0x449200.. scans them); a record's type byte (+0x10) picks a handler
// from 0x653324, type 0 = a door (0x44974D checks its lock, +0x23 / +0x24). 0x449C39(record) is the game's
// own "go through this door": resume room G+0x9AEC = the room now, G+0x9AB0 = the record's target (+0x18,
// room in the low byte, stage in the high), start spot G+0x4C..0x52 = +0x1A..+0x20 (x, y, z, facing),
// G+0x47 = +0x22, the spot snapshot (0x40D9D9), then the game state G+0x28 = 6 (7 when +0x25 is 1) with
// its sub-states cleared, and the room's triggers dropped. The room load that follows is the game's.
//
// The tour collects every door record it sees in each room it is in (dcvr_tour.txt beside the DLL, kept
// across sessions), and "next room" calls 0x449C39 with a copy of the record of a room not yet visited:
// one behind a door of this room first, else any known one. Locks are not checked (the lock test is in the
// handler, not in 0x449C39). Rooms only reached by scripts (lifts, cutscenes) are not found this way.
// Story state is whatever the save has: a room entered early may play its scene or miss one. Use a spare
// save.

#include <cstdint>

namespace dcvr
{
    void TourRequestNext();
    // Step 182: back to the room before this one (the rooms she was in, newest last).
    void TourRequestPrevious();
    // Scene thread, each scene build (G: the game's work struct); live = gameplay, not a cutscene.
    void TourOnScene(uint8_t* g, bool live);
}
