#pragma once
// Optional model packs (step 92), outside the mod itself:
//   <game>\mods\player\<slot>\<pack>\<file>
// slot: regina, pistol, shotgun, grenade_gun. The pack is the one dcvr.ini names
// ([models] <slot> = <folder>), else the first folder by name. pack.ini in the pack
// holds its settings ([model]) and credits ([credits], logged).

#include <cstddef>

namespace dcvr
{
    // The pack's file and folder for a slot. False when there is none.
    bool ModFind(const char* slot, const char* file, char* path, size_t pathSize, char* pack, size_t packSize);
    // The same under mods\<group>\<slot> (step 98: group "enemy", slot "raptor").
    bool ModFindIn(const char* group, const char* slot, const char* file, char* path, size_t pathSize, char* pack,
                   size_t packSize);
    // A [model] value from the pack's pack.ini, else def.
    float ModPackFloat(const char* pack, const char* key, float def);
    // A [model] text value from pack.ini (empty when none); true when it equals want (any case).
    bool ModPackIs(const char* pack, const char* key, const char* want);
}
