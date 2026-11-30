#pragma once
// Quick save (step 124, test; [save] quick_save = 0 by default). The game saves only at set doors; this
// writes a save of the room Regina is in now, with the game's own save packer (0x41D380, FINDINGS "The
// game's own save"): the resume room is set to the current room for the packing, then put back. The file
// is Save\SAVENO<quick_save_slot>.dns; a file already there is copied to "Save backups" first. Load it
// from the game's own Load menu; she starts where she stood (step 127: the game's spot snapshot, 0x40D9D9). Key: [save] key_quick_save (F3), or the
// VR menu's "Quick save (test)" button. Refused during cutscenes, door scenes and menus.

#include <cstdint>

namespace dcvr
{
    void QuickSaveRequest();
    // Scene thread, each scene build (G: the game's work struct); live = gameplay, not a cutscene.
    void QuickSaveOnScene(uint8_t* g, bool live);
}
