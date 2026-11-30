#include "ammo_wrist.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <atomic>
#include <cstring>

namespace dcvr
{
    namespace
    {
        const unsigned kWord = 0x1C8E;    // the pistol's: rounds (low byte) and ammo type (high)
        const unsigned kSlots = 0x9EBC;   // inventory: id, count, 2 more bytes each
        const unsigned kSlotCount = 0x9AEE;
        const int kWords = 4;             // kWord - 4, - 2, itself and + 2 (step 172: the grenade gun's)
        // Step 172 (user test, state watch 2026-11-29): the equipped gun, G+0x1C88 (Regina +0x240): 0x20 handgun,
        // 0x10 shotgun, 0x30 grenade gun; its word is at Regina +0x242 + 2 * (that >> 4), i.e. word k = that >> 4
        // here (shotgun +0x244 = 1, handgun +0x246 = 2, grenade gun +0x248 = 3).
        const unsigned kEquipped = 0x1C88;

        std::atomic<int> g_packed{-1};    // loaded | spare + 1 << 8 | 1 << 20 shown; -1 nothing
        std::atomic<unsigned> g_version{0};
        uint16_t g_last[kWords] = {};
        bool g_have = false;
        int g_active = 2;  // the handgun's

        uint16_t Word(const uint8_t* g, int k)
        {
            uint16_t w;
            memcpy(&w, g + kWord - 4 + 2 * k, 2);
            return w;
        }
    }

    void AmmoWristOnScene(const uint8_t* g, bool live)
    {
        if (!g_config.ammoWrist || !g || !g_game.knownBuild)
        {
            g_packed = -1;
            return;
        }
        uint16_t w[kWords];
        for (int k = 0; k < kWords; ++k)
            w[k] = Word(g, k);
        if (g_have)
        {
            bool changed = false;
            for (int k = 0; k < kWords; ++k)
                if (w[k] != g_last[k])
                {
                    changed = true;
                    if (w[k] == (uint16_t)(g_last[k] - 1))
                        g_active = k;  // a shot from that one
                }
            if (changed)
                Log("ammo: words %04X %04X %04X %04X, showing %d", w[0], w[1], w[2], w[3], g_active);
        }
        // The equipped gun's word when the game says which (else the one that last dropped by one).
        {
            static uint8_t s_eq = 0xFF;
            const uint8_t eq = g[kEquipped];
            const int k = eq >> 4;
            if (eq != s_eq)
            {
                Log("ammo: equipped %02X -> word %d", eq, (eq & 0x0F) == 0 && k >= 0 && k < kWords ? k : -1);
                s_eq = eq;
            }
            if ((eq & 0x0F) == 0 && k >= 0 && k < kWords && w[k] != 0xFF00)
                g_active = k;
        }
        memcpy(g_last, w, sizeof(w));
        g_have = true;
        if (!live)
        {
            g_packed = -1;
            return;
        }
        const int loaded = w[g_active] & 0xFF, type = w[g_active] >> 8;
        int spare = -1;
        const int n = g[kSlotCount];
        if (type < 0x10 && type != 0xA && n <= 64)
        {
            spare = 0;
            for (int i = 0; i < n; ++i)
                if (g[kSlots + 4 * i] == type + 0x10)
                    spare += g[kSlots + 4 * i + 1];
            if (spare > 999)
                spare = 999;
        }
        const int packed = loaded | (spare + 1) << 8 | 1 << 20;
        if (g_packed.exchange(packed) != packed)
        {
            ++g_version;
            DCVR_LOG_FIRST(1, "ammo: shown %d | %d (type %d)", loaded, spare, type);
        }
    }

    bool AmmoWristValues(int* loaded, int* spare, unsigned* version)
    {
        const int p = g_packed;
        if (p < 0)
            return false;
        *loaded = p & 0xFF;
        *spare = ((p >> 8) & 0xFFF) - 1;
        *version = g_version;
        return true;
    }
}
