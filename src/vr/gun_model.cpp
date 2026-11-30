#include "gun_model.h"
#include "../common/config.h"
#include "../common/log.h"
#include "mod_files.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace dcvr
{
    namespace
    {
        const unsigned kMaxTris = 40000, kMaxTex = 2048;
        const char* const kSlotName[GunSlots] = {"pistol", "shotgun", "grenade_gun"};
        // Longer than the handgun (271) and up to here: the shotgun (493); longer: the grenade gun (668). The user
        // found them the other way round in game (2026-11-09).
        const float kHandgunMax = 350.0f, kShotgunMax = 580.0f;

        struct Slot
        {
            bool tried = false, ok = false, texFailed = false;
            std::vector<GunTri> tris;
            std::vector<uint8_t> texels;
            unsigned texW = 0, texH = 0;
            float anchor[3] = {};
            char pack[MAX_PATH] = {};
            IDirect3DTexture9* tex = nullptr;
            GunPlace place = {100.0f, 0.9f, 0, 0, 0, 0, 0, 0};
        };
        Slot g_slot[GunSlots];

        Slot& At(int slot)
        {
            return g_slot[slot >= 0 && slot < GunSlots ? slot : GunPistol];
        }

        void Load(int slot)
        {
            Slot& s = At(slot);
            s.tried = true;
            char path[MAX_PATH], pack[MAX_PATH];
            if (!ModFind(kSlotName[slot], "gun.bin", path, sizeof(path), pack, sizeof(pack)))
                return;
            if (slot == GunPistol)
            {
                g_config.gunModelScale = ModPackFloat(pack, "scale", g_config.gunModelScale);
                g_config.gunModelLight = ModPackFloat(pack, "light", g_config.gunModelLight);
                g_config.gunModelUp = ModPackFloat(pack, "up", g_config.gunModelUp);
                g_config.gunModelForward = ModPackFloat(pack, "forward", g_config.gunModelForward);
                g_config.gunModelTilt = ModPackFloat(pack, "tilt", g_config.gunModelTilt);
                g_config.gunModelSide = ModPackFloat(pack, "side", g_config.gunModelSide);
                g_config.gunModelYaw = ModPackFloat(pack, "yaw", g_config.gunModelYaw);
                g_config.gunModelRoll = ModPackFloat(pack, "roll", g_config.gunModelRoll);
            }
            else
            {
                GunPlace& p = s.place;
                p.light = g_config.gunModelLight;
                p.scale = ModPackFloat(pack, "scale", p.scale);
                p.light = ModPackFloat(pack, "light", p.light);
                p.up = ModPackFloat(pack, "up", p.up);
                p.forward = ModPackFloat(pack, "forward", p.forward);
                p.tilt = ModPackFloat(pack, "tilt", p.tilt);
                p.side = ModPackFloat(pack, "side", p.side);
                p.yaw = ModPackFloat(pack, "yaw", p.yaw);
                p.roll = ModPackFloat(pack, "roll", p.roll);
            }
            snprintf(s.pack, sizeof(s.pack), "%s", pack);
            FILE* f = fopen(path, "rb");
            if (!f)
            {
                Log("gun model (%s): no gun.bin in %s, the game's gun stays", kSlotName[slot], pack);
                return;
            }
            struct Header
            {
                char magic[4];
                uint32_t tris, w, h;
                float anchor[3];
            } h;
            bool ok = fread(&h, sizeof(h), 1, f) == 1 && memcmp(h.magic, "DCGN", 4) == 0 && h.tris && h.tris <= kMaxTris &&
                      h.w && h.h && h.w <= kMaxTex && h.h <= kMaxTex;
            if (ok)
            {
                s.tris.resize(h.tris);
                s.texels.resize((size_t)h.w * h.h * 4);
                ok = fread(s.tris.data(), sizeof(GunTri), h.tris, f) == h.tris &&
                     fread(s.texels.data(), 1, s.texels.size(), f) == s.texels.size() && fgetc(f) == EOF;
            }
            fclose(f);
            if (!ok)
            {
                Log("gun model (%s): gun.bin is not valid, the game's gun stays", kSlotName[slot]);
                s.tris.clear();
                s.texels.clear();
                return;
            }
            s.texW = h.w;
            s.texH = h.h;
            memcpy(s.anchor, h.anchor, sizeof(s.anchor));
            s.ok = true;
            Log("gun model (%s): %u triangles, texture %ux%u, anchor (%.3f %.3f %.3f)", kSlotName[slot], h.tris, h.w, h.h,
                h.anchor[0], h.anchor[1], h.anchor[2]);
        }
    }

    int GunSlotForLength(float length)
    {
        return length <= kHandgunMax ? GunPistol : (length <= kShotgunMax ? GunShotgun : GunGrenade);
    }

    bool GunModelReady(int slot)
    {
        Slot& s = At(slot);
        if (!s.tried)
            Load(slot >= 0 && slot < GunSlots ? slot : GunPistol);
        return s.ok && !s.texFailed;
    }

    const GunTri* GunModelTris(unsigned* count, int slot)
    {
        Slot& s = At(slot);
        *count = (unsigned)s.tris.size();
        return s.tris.data();
    }

    void GunModelPlacement(int slot, GunPlace* out)
    {
        if (slot == GunPistol)
        {
            const Config& c = g_config;
            *out = {c.gunModelScale, c.gunModelLight, c.gunModelUp, c.gunModelForward, c.gunModelTilt,
                    c.gunModelSide, c.gunModelYaw, c.gunModelRoll};
            return;
        }
        *out = At(slot).place;
    }

    void GunModelSave()
    {
        Slot& s = At(GunPistol);
        if (!s.ok || !s.pack[0])
            return;
        char ini[MAX_PATH], v[32];
        snprintf(ini, sizeof(ini), "%s\\pack.ini", s.pack);
        snprintf(v, sizeof(v), "%.0f", g_config.gunModelUp);
        WritePrivateProfileStringA("model", "up", v, ini);
        snprintf(v, sizeof(v), "%.0f", g_config.gunModelForward);
        WritePrivateProfileStringA("model", "forward", v, ini);
        snprintf(v, sizeof(v), "%.0f", g_config.gunModelTilt);
        WritePrivateProfileStringA("model", "tilt", v, ini);
        Log("gun model: up %.0f, forward %.0f, tilt %.0f saved to the pack", g_config.gunModelUp, g_config.gunModelForward,
            g_config.gunModelTilt);
    }

    const char* GunModelPackName(int slot)
    {
        Slot& s = At(slot);
        if (!s.ok || !s.pack[0])
            return "";
        const char* p = strrchr(s.pack, '\\');
        return p ? p + 1 : s.pack;
    }

    const float* GunModelAnchor(int slot)
    {
        return At(slot).anchor;
    }

    IDirect3DTexture9* GunModelTexture(IDirect3DDevice9* device, int slot)
    {
        Slot& s = At(slot);
        if (s.tex || !s.ok || s.texFailed)
            return s.tex;
        D3DLOCKED_RECT lock;
        if (FAILED(device->CreateTexture(s.texW, s.texH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &s.tex, nullptr)) ||
            FAILED(s.tex->LockRect(0, &lock, nullptr, 0)))
        {
            Log("gun model (%s): no texture, the game's gun stays", kSlotName[slot]);
            if (s.tex)
                s.tex->Release();
            s.tex = nullptr;
            s.texFailed = true;
            return nullptr;
        }
        for (unsigned y = 0; y < s.texH; ++y)
            memcpy((uint8_t*)lock.pBits + (size_t)y * lock.Pitch, s.texels.data() + (size_t)y * s.texW * 4, s.texW * 4);
        s.tex->UnlockRect(0);
        return s.tex;
    }
}
