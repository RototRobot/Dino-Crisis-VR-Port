#include "god_research.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace dcvr
{
    namespace
    {
        // As head_camera.cpp: the character records (FINDINGS "Regina's record").
        const uintptr_t kEntityBase = 0x288;
        const uintptr_t kEntityStride = 0x260;
        const int kEntityCount = 11;
        const int kPlayerSlot = 10;

        const char* const kNames[GodTestCount] = {"lift Regina", "push Regina", "lift dinosaur", "push dinosaur",
                                                  "snapshot"};
        const int kHoldBuilds = 90;   // ~3 s at the game's 30 builds a second
        const int kAfterBuilds = 60;  // logged after the mod lets go

        volatile LONG g_request = -1;  // menu -> scene thread
        int g_test = -1, g_slot = -1, g_build = 0;
        int16_t g_baseY = 0;
        int32_t g_base18 = 0;
        int16_t g_yaw = 0;
        int g_runNo = 0;
        FILE* g_file = nullptr;

        int32_t& I32(uint8_t* e, int off) { return *(int32_t*)(e + off); }
        int16_t& I16(uint8_t* e, int off) { return *(int16_t*)(e + off); }

        bool Shown(const uint8_t* e) { return (*(const uint32_t*)(e + 0x30) & 2) != 0; }

        void Out(const char* fmt, ...)
        {
            if (!g_file)
            {
                char path[MAX_PATH];
                snprintf(path, sizeof(path), "%s\\dcvr_god.txt", g_dllDir[0] ? g_dllDir : ".");
                g_file = fopen(path, "w");
                if (!g_file)
                    return;
                fprintf(g_file, "; dcvr_god.txt: god mode research round 2 (dcvr.ini [diag] god_research). Per scene build,\n"
                                "; as the game left the record (before the mod's write): m = +0x14 matrix translation\n"
                                "; (x y z), v = +0x20 short vector (x y z), o = +0x34/+0x38, c = +0x13C/+0x13E, yaw,\n"
                                "; state (+0x3D +0x3C), flags (+0x30); then what the mod wrote. y is down.\n");
            }
            va_list ap;
            va_start(ap, fmt);
            vfprintf(g_file, fmt, ap);
            va_end(ap);
            fflush(g_file);
        }

        // The nearest shown character other than Regina (a dinosaur in play; logged so it can be checked).
        int NearestOther(uint8_t* g)
        {
            uint8_t* pl = g + kEntityBase + kPlayerSlot * kEntityStride;
            int best = -1;
            double bestD = 0.0;
            for (int i = 0; i < kEntityCount; ++i)
            {
                if (i == kPlayerSlot)
                    continue;
                uint8_t* e = g + kEntityBase + i * kEntityStride;
                if (!Shown(e))
                    continue;
                const double dx = I32(e, 0x14) - I32(pl, 0x14), dz = I32(e, 0x1C) - I32(pl, 0x1C), d = dx * dx + dz * dz;
                if (best < 0 || d < bestD)
                {
                    best = i;
                    bestD = d;
                }
            }
            return best;
        }

        void Dump(uint8_t* g, int slot, const char* what)
        {
            uint8_t* e = g + kEntityBase + slot * kEntityStride;
            Out("  %s slot %d, 16-bit words (hex):", what, slot);
            for (int i = 0; i < (int)kEntityStride; i += 2)
            {
                if (i % 32 == 0)
                    Out("\n   +%03X", i);
                Out(" %04X", *(const uint16_t*)(e + i));
            }
            Out("\n");
        }

        void Line(const uint8_t* rec, const char* wrote)
        {
            uint8_t* e = const_cast<uint8_t*>(rec);  // read only (the accessors are shared with the writes)
            Out("  b%3d m(%6d %5d %6d) v(%6d %5d %6d) o(%6d %6d) c(%6d %6d) yaw %4d st %02X%02X fl %X%s%s\n", g_build,
                I32(e, 0x14), I32(e, 0x18), I32(e, 0x1C), I16(e, 0x20), I16(e, 0x22), I16(e, 0x24), I32(e, 0x34),
                I32(e, 0x38), I16(e, 0x13C), I16(e, 0x13E), I16(e, 0x2A), e[0x3D], e[0x3C], *(const uint32_t*)(e + 0x30),
                wrote[0] ? "  << " : "", wrote);
        }

        // Moves x and z: the short vector only, or every copy.
        void MoveXZ(uint8_t* e, int dx, int dz, bool all)
        {
            const int x = I16(e, 0x20) + dx, z = I16(e, 0x24) + dz;
            I16(e, 0x20) = (int16_t)x;
            I16(e, 0x24) = (int16_t)z;
            if (!all)
                return;
            I32(e, 0x14) = x;
            I32(e, 0x1C) = z;
            I32(e, 0x34) = x;
            I32(e, 0x38) = z;
            I16(e, 0x13C) = (int16_t)x;
            I16(e, 0x13E) = (int16_t)z;
        }
    }

    const char* GodTestName(int test) { return test >= 0 && test < GodTestCount ? kNames[test] : "?"; }

    void GodResearchRequest(int test)
    {
        if (!g_config.godResearch || test < 0 || test >= GodTestCount)
            return;
        InterlockedExchange(&g_request, test);
        Log("god research: %s requested", kNames[test]);
    }

    void GodResearchSceneBuild(uint8_t* g)
    {
        if (!g_config.godResearch || !g)
            return;
        const LONG req = InterlockedExchange(&g_request, -1);
        if (req == GodSnapshot)
        {
            Out("\n#%d snapshot\n", ++g_runNo);
            Dump(g, kPlayerSlot, "Regina");
            const int other = NearestOther(g);
            if (other >= 0)
                Dump(g, other, "nearest other");
            Log("god research: snapshot (dcvr_god.txt #%d, other slot %d)", g_runNo, other);
            MessageBeep(MB_OK);
        }
        else if (req >= 0)
        {
            const bool dino = req == GodLiftDino || req == GodPushDino;
            const int slot = dino ? NearestOther(g) : kPlayerSlot;
            if (slot < 0)
            {
                Out("\n#%d %s: no other character shown, not run\n", ++g_runNo, kNames[req]);
                MessageBeep(MB_ICONHAND);
                return;
            }
            g_test = req;
            g_slot = slot;
            g_build = 0;
            uint8_t* e = g + kEntityBase + slot * kEntityStride;
            g_baseY = I16(e, 0x22);
            g_base18 = I32(e, 0x18);
            g_yaw = I16(e, 0x2A);
            Out("\n#%d %s: slot %d\n", ++g_runNo, kNames[req], slot);
            Dump(g, slot, "before");
            Log("god research: %s on slot %d (dcvr_god.txt #%d)", kNames[req], slot, g_runNo);
            MessageBeep(MB_OK);
        }
        if (g_test < 0)
            return;
        uint8_t* e = g + kEntityBase + g_slot * kEntityStride;
        uint8_t before[0x140];  // as the game left it, for the log line
        memcpy(before, e, sizeof(before));
        const bool lift = g_test == GodLiftRegina || g_test == GodLiftDino;
        char wrote[96] = "";
        if (lift && g_build < kHoldBuilds)
        {
            // 50 cm up (y is down): the short vector's y alone for the first half, then +0x18 too.
            I16(e, 0x22) = (int16_t)(g_baseY - 500);
            if (g_build >= kHoldBuilds / 2)
            {
                I32(e, 0x18) = g_base18 - 500;
                snprintf(wrote, sizeof(wrote), "v.y %d, m.y %d", g_baseY - 500, g_base18 - 500);
            }
            else
                snprintf(wrote, sizeof(wrote), "v.y %d", g_baseY - 500);
        }
        else if (!lift && (g_build == 0 || g_build == kHoldBuilds))
        {
            // 1 m along the facing she had at the start (yaw 0..4096; the sign of "forward" is read from the log).
            const float a = g_yaw * (6.2831853f / 4096.0f), s = g_build == 0 ? 1000.0f : -1000.0f;
            const int dx = (int)(sinf(a) * s), dz = (int)(cosf(a) * s);
            MoveXZ(e, dx, dz, g_build != 0);
            snprintf(wrote, sizeof(wrote), "%s by (%d %d)", g_build ? "every copy" : "v alone", dx, dz);
        }
        Line(before, wrote);
        if (++g_build >= kHoldBuilds + kAfterBuilds)
        {
            Dump(g, g_slot, "after");
            Out("  done\n");
            Log("god research: %s done", kNames[g_test]);
            g_test = -1;
        }
    }
}
