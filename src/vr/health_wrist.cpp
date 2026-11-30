#include "health_wrist.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <atomic>
#include <cstring>

namespace dcvr
{
    namespace
    {
        const unsigned kRegina = 0x288 + 10 * 0x260;  // her record in G
        std::atomic<long long> g_packed{-1};           // health | max << 16 | bleeding << 32; -1 nothing
        std::atomic<unsigned> g_version{0};
        bool g_wasBleeding = false;
    }

    void HealthWristOnScene(const uint8_t* g, bool live)
    {
        if (!g_config.healthWrist || !g || !g_game.knownBuild || !live)
        {
            g_packed = -1;
            return;
        }
        const uint8_t* e = g + kRegina;
        int16_t hp, mx;
        uint32_t flags;
        memcpy(&hp, e + 0x118, 2);
        memcpy(&mx, e + 0x11A, 2);
        memcpy(&flags, e + 0x1C0, 4);
        if (!*(const uint32_t*)(e + 0x30) || mx <= 0)  // no Regina in this scene
        {
            g_packed = -1;
            return;
        }
        const bool bleeding = (flags & 4) != 0;
        if (bleeding != g_wasBleeding)
        {
            Log("health: bleeding %s (health %d / %d)", bleeding ? "started" : "stopped", hp, mx);
            g_wasBleeding = bleeding;
        }
        const long long packed = (long long)(uint16_t)(hp < 0 ? 0 : hp) | (long long)(uint16_t)mx << 16 |
                                 (long long)(bleeding ? 1 : 0) << 32;
        if (g_packed.exchange(packed) != packed)
        {
            ++g_version;
            DCVR_LOG_FIRST(1, "health: shown %d / %d%s", hp, mx, bleeding ? ", bleeding" : "");
        }
    }

    namespace
    {
        std::atomic<bool> g_struggle{false};
        uint16_t g_lastState = 0;
    }

    void StruggleOnScene(const uint8_t* g, bool live)
    {
        if (!g || !g_game.knownBuild || !live)
        {
            g_struggle = false;
            return;
        }
        const uint8_t* e = g + kRegina;
        if (!*(const uint32_t*)(e + 0x30))
        {
            g_struggle = false;
            return;
        }
        uint16_t s;
        memcpy(&s, e + 0x3C, 2);
        // Every attack state (low byte 5) logged, so the grab states can be told apart from a capture.
        if (s != g_lastState && ((s & 0xFF) == 5 || (g_lastState & 0xFF) == 5))
            DCVR_LOG_FIRST(200, "struggle: Regina state %04X -> %04X", g_lastState, s);
        g_lastState = s;
        g_struggle = g_config.struggleHint && s == 0x0C05;
    }

    bool StruggleNow()
    {
        return g_struggle;
    }

    bool HealthWristValues(int* health, int* maxHealth, bool* bleeding, unsigned* version)
    {
        const long long p = g_packed;
        if (p < 0)
            return false;
        *health = (int)(p & 0xFFFF);
        *maxHealth = (int)((p >> 16) & 0xFFFF);
        *bleeding = ((p >> 32) & 1) != 0;
        *version = g_version;
        return true;
    }
}
