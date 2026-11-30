#pragma once
// The game's raptors from a rigged model (step 98): creature.bin in a raptor pack
// (mods\enemy\raptor\<pack>, mod_files.h), made by tools/raptor_convert.py. An optional
// add-on; missing, wrong or switched off, the game's raptors stay. Each raptor's 21 bones,
// as the game built them, pose its copy, so it follows every animation.

#include "body_model.h"

#include <d3d9.h>
#include <cstdint>
#include <vector>

namespace dcvr
{
    // Switched on and loaded (on first use, on the scene thread).
    bool CreatureModelOn();
    // A scene build starts: its view rows (R', 4096 = 1.0).
    void CreatureSetView(const int16_t* viewRows);
    // A character's skin draw, with the bones loaded for it in build order. True when it is a
    // raptor and the replacement takes it: the game's draw is skipped.
    bool CreatureTake(const void* mesh, const uint8_t* const* bones, int count);
    // The build ended; the eye frame ended: the poses built for the next one apply.
    void CreatureBuildDone();
    void CreaturePoseLatch();
    // Raptors in the latched build.
    int CreatureCount();
    int CreatureBatches();
    // One batch's triangles, every raptor. False when it has none.
    bool CreatureBatch(int batch, IDirect3DDevice9* device, std::vector<ModelVertex>& out, IDirect3DTexture9** tex,
                       bool* alphaTest);
}
