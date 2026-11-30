#pragma once
// A higher resolution gun (step 88): gun.bin in a pack (mod_files.h), made by tools/gun_convert.py. Missing or
// wrong, the game's own gun stays. Three slots (weapon packs, 2026-11-08): pistol (mods\player\pistol), shotgun
// (mods\player\shotgun), grenade gun (mods\player\grenade_gun). The game's gun in her hand is told apart by its
// mesh's length (hands.cpp): the handgun 271, the shotgun 493, the grenade gun 668.

#include <d3d9.h>

namespace dcvr
{
    struct GunTri
    {
        float p[3][3];
        float uv[3][2];
        float normal[3];
    };

    enum GunSlot
    {
        GunPistol = 0,
        GunShotgun = 1,
        GunGrenade = 2,
        GunSlots = 3
    };

    // The pack's placement (pack.ini [model]); the pistol's are g_config's (VR menu, grip tool).
    struct GunPlace
    {
        float scale, light, up, forward, tilt, side, yaw, roll;
    };

    // Which slot the game's gun is, from its mesh's length along the barrel (game units).
    int GunSlotForLength(float length);

    // Loaded on first use, on the scene thread.
    bool GunModelReady(int slot = GunPistol);
    const GunTri* GunModelTris(unsigned* count, int slot = GunPistol);
    const float* GunModelAnchor(int slot = GunPistol);
    IDirect3DTexture9* GunModelTexture(IDirect3DDevice9* device, int slot = GunPistol);
    void GunModelPlacement(int slot, GunPlace* out);
    // The pack's folder name ("" when none is loaded).
    const char* GunModelPackName(int slot = GunPistol);
    // Writes the pistol's up, forward and tilt (the VR menu's) into its pack.ini.
    void GunModelSave();
}
