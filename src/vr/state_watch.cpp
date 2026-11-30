#include "state_watch.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace dcvr
{
    namespace
    {
        const uintptr_t kEntityBase = 0x288;
        const size_t kEntityStride = 0x260;
        const int kEntityCount = 11;
        const int kWords = (int)(kEntityStride / 2);
        const int kMaxLines = 40000;

        struct Slot
        {
            uint8_t prev[kEntityStride];  // last frame
            uint8_t last[kEntityStride];  // last logged
            uint16_t busy[kWords];        // how often each word changes (256 a frame, decaying by 1/16)
            bool have;
            bool shown;
            int frames;
        };

        Slot g_slots[kEntityCount];
        CRITICAL_SECTION g_lock;
        struct LockInit
        {
            LockInit() { InitializeCriticalSection(&g_lock); }
        } g_lockInit;
        FILE* g_file = nullptr;
        bool g_failed = false;
        int g_lines = 0;
        DWORD g_lastLog = 0, g_lastFlush = 0;
        uint32_t g_g3C = ~0u, g_g40 = ~0u;
        uint32_t g_pad = ~0u;

        bool Open()
        {
            if (!g_config.stateWatch || g_failed)  // under g_lock
                return false;
            if (g_file)
                return true;
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s\\dcvr_state_watch.txt", g_dllDir);
            g_file = fopen(path, "w");
            if (!g_file)
            {
                g_failed = true;
                Log("state watch: could not write %s", path);
                return false;
            }
            fprintf(g_file, "State watch (step 135). Times as dcvr.log. eN = character slot N (10 = Regina): "
                            "pos x y z, yaw (4096 = 360), then +offset old>new for words that changed since its "
                            "last line (16-bit, hex). Words changing most frames are left out (listed once as noisy).\n");
            Log("state watch: writing %s", path);
            return true;
        }

        void Line(const char* fmt, ...)
        {
            if (!g_file || g_lines >= kMaxLines)
                return;
            va_list a;
            va_start(a, fmt);
            const unsigned ms = LogMs();
            fprintf(g_file, "[%6u.%03u] ", ms / 1000, ms % 1000);
            vfprintf(g_file, fmt, a);
            fputc('\n', g_file);
            va_end(a);
            if (++g_lines == kMaxLines)
                fprintf(g_file, "(line limit reached)\n");
            const DWORD now = GetTickCount();
            if (now - g_lastFlush > 500)
            {
                fflush(g_file);
                g_lastFlush = now;
            }
        }

        // Step 164: the game's work struct outside the character records (G+0..0x288 and after the 11 records up
        // to the save block's end, 0xA2E8), diffed every 100 ms the same way, to find bleeding (not in her record).
        const uint32_t kGlobalLo2 = 0x288 + 11 * 0x260, kGlobalHi = 0xA2E8;
        const int kGlobalWords = (int)((0x288 + (kGlobalHi - kGlobalLo2)) / 2);
        uint16_t g_gPrev[kGlobalWords], g_gLast[kGlobalWords], g_gBusy[kGlobalWords];
        bool g_gHave = false, g_gShown = false;
        int g_gFrames = 0;

        uint32_t GlobalOff(int k)  // word index -> offset in G
        {
            const uint32_t b = (uint32_t)k * 2;
            return b < 0x288 ? b : kGlobalLo2 + (b - 0x288);
        }

        void Globals(const uint8_t* g, bool logNow)
        {
            uint16_t now[kGlobalWords];
            memcpy(now, g, 0x288);
            memcpy((uint8_t*)now + 0x288, g + kGlobalLo2, kGlobalHi - kGlobalLo2);
            if (!g_gHave)
            {
                memcpy(g_gPrev, now, sizeof(now));
                memcpy(g_gLast, now, sizeof(now));
                memset(g_gBusy, 0, sizeof(g_gBusy));
                g_gHave = true;
                return;
            }
            for (int k = 0; k < kGlobalWords; ++k)
                g_gBusy[k] = (uint16_t)(g_gBusy[k] - (g_gBusy[k] >> 4) + (now[k] != g_gPrev[k] ? 256 : 0));
            memcpy(g_gPrev, now, sizeof(now));
            ++g_gFrames;
            if (!logNow)
                return;
            if (!g_gShown && g_gFrames >= 150)
            {
                char list[2048];
                int len = 0;
                for (int k = 0; k < kGlobalWords && len < 1980; ++k)
                    if (g_gBusy[k] > 1500)
                        len += sprintf_s(list + len, sizeof(list) - len, " +%X", GlobalOff(k));
                Line("G noisy (left out):%s", len ? list : " (none)");
                g_gShown = true;
            }
            char list[1400];
            int len = 0, n = 0;
            for (int k = 0; k < kGlobalWords && n < 40; ++k)
            {
                if (now[k] == g_gLast[k] || g_gBusy[k] > 1500)
                    continue;
                len += sprintf_s(list + len, sizeof(list) - len, " +%X %X>%X", GlobalOff(k), g_gLast[k], now[k]);
                ++n;
            }
            if (n)
            {
                const uint8_t* pl = g + kEntityBase + 10 * kEntityStride;
                Line("G (Regina health %d) |%s", *(const int16_t*)(pl + 0x118), list);
            }
            memcpy(g_gLast, now, sizeof(now));
        }

        bool PosAngle(int off)  // +0x14..0x1F position, +0x28..0x2D angles
        {
            return (off >= 0x14 && off < 0x20) || (off >= 0x28 && off < 0x2E);
        }
    }

    void StateWatchEvent(const char* fmt, ...)
    {
        if (!g_config.stateWatch)
            return;
        char text[256];
        va_list a;
        va_start(a, fmt);
        vsnprintf(text, sizeof(text), fmt, a);
        va_end(a);
        EnterCriticalSection(&g_lock);
        if (Open())
            Line("** %s", text);
        LeaveCriticalSection(&g_lock);
    }

    void StateWatchPad(uint32_t word)
    {
        if (word == g_pad || !g_config.stateWatch)
            return;
        EnterCriticalSection(&g_lock);
        if (!Open())
        {
            LeaveCriticalSection(&g_lock);
            return;
        }
        g_pad = word;
        char list[96];
        int len = sprintf_s(list, sizeof(list), "%s%s%s%s", (word & 1) ? " up" : "", (word & 2) ? " down" : "",
                            (word & 4) ? " left" : "", (word & 8) ? " right" : "");
        for (int b = 0; b < 12; ++b)
            if (word & (1u << (4 + b)))
                len += sprintf_s(list + len, sizeof(list) - len, " b%d", b);
        Line("pad %04X:%s", word & 0xFFFF, len ? list : " none");
        LeaveCriticalSection(&g_lock);
    }

    void StateWatchOnScene(const uint8_t* g, bool live)
    {
        if (!g || !g_game.knownBuild || !g_config.stateWatch)
            return;
        EnterCriticalSection(&g_lock);
        if (!Open())
        {
            LeaveCriticalSection(&g_lock);
            return;
        }
        const uint32_t g3C = *(const uint32_t*)(g + 0x3C), g40 = *(const uint32_t*)(g + 0x40);
        if (g3C != g_g3C || g40 != g_g40)
        {
            Line("game g3C %08X  g40 %08X%s%s", g3C, g40, (g40 & 0x800) ? " (aiming)" : "", live ? "" : " (not live)");
            g_g3C = g3C;
            g_g40 = g40;
        }
        {
            // Step 154: Regina's state 5 (held / knocked down) calls the routine at G+0x148, state 6 the one at
            // G+0x14C (0x45E2CD / 0x45E345); nothing in DINO.exe writes either by name, so the attacker must set
            // them. Logged when they change, with the words round them, to learn what a real knock-down sets.
            static uint32_t s_gw[8] = {};
            static bool s_gHave = false;
            const uint32_t* gw = (const uint32_t*)(g + 0x140);
            if (!s_gHave || s_gw[2] != gw[2] || s_gw[3] != gw[3])  // the two routines (the words round them shown)
            {
                const uint8_t* pl = g + kEntityBase + 10 * kEntityStride;
                Line("game G+140: %08X %08X %08X %08X %08X %08X %08X %08X  (+148 state 5 routine, +14C state 6; "
                     "Regina %02X%02X step %02X)",
                     gw[0], gw[1], gw[2], gw[3], gw[4], gw[5], gw[6], gw[7], pl[0x3D], pl[0x3C], pl[0x3E]);
                memcpy(s_gw, gw, sizeof(s_gw));
                s_gHave = true;
            }
        }
        const DWORD now = GetTickCount();
        const bool logNow = now - g_lastLog >= 100;
        if (logNow)
            g_lastLog = now;
        if (g_config.stateWatchGlobals)
            Globals(g, logNow);
        for (int i = 0; i < kEntityCount; ++i)
        {
            Slot& s = g_slots[i];
            const uint8_t* e = g + kEntityBase + i * kEntityStride;
            if (!s.have)
            {
                if (!*(const uint32_t*)(e + 0x30))
                    continue;
                memcpy(s.prev, e, kEntityStride);
                memcpy(s.last, e, kEntityStride);
                memset(s.busy, 0, sizeof(s.busy));
                s.have = true;
                s.shown = false;
                s.frames = 0;
                Line("e%d appears (flags %08X)", i, *(const uint32_t*)(e + 0x30));
                continue;
            }
            const uint16_t* w = (const uint16_t*)e;
            const uint16_t* p = (const uint16_t*)s.prev;
            for (int k = 0; k < kWords; ++k)
                s.busy[k] = (uint16_t)(s.busy[k] - (s.busy[k] >> 4) + (w[k] != p[k] ? 256 : 0));
            memcpy(s.prev, e, kEntityStride);
            ++s.frames;
            if (!logNow)
                continue;
            if (!s.shown && s.frames >= 150)
            {
                // Once, after a while: the words that change most frames, left out from here on.
                bool any = false;
                for (int k = 0; k < kWords; ++k)
                    any = any || s.busy[k] > 1500;
                if (any)
                {
                    char list[1024];
                    int len = 0;
                    for (int k = 0; k < kWords && len < 960; ++k)
                        if (s.busy[k] > 1500 && !PosAngle(k * 2))
                            len += sprintf_s(list + len, sizeof(list) - len, " +%X", k * 2);
                    Line("e%d noisy:%s", i, len ? list : " (none)");
                    s.shown = true;
                }
            }
            const uint16_t* l = (const uint16_t*)s.last;
            char list[1024];
            int len = 0, n = 0;
            for (int k = 0; k < kWords && n < 24; ++k)
            {
                if (w[k] == l[k] || PosAngle(k * 2) || s.busy[k] > 1500)
                    continue;
                len += sprintf_s(list + len, sizeof(list) - len, " +%X %X>%X", k * 2, l[k], w[k]);
                ++n;
            }
            const int32_t* pos = (const int32_t*)(e + 0x14);
            const int32_t* lp = (const int32_t*)(s.last + 0x14);
            const bool moved = pos[0] != lp[0] || pos[1] != lp[1] || pos[2] != lp[2] ||
                               *(const int16_t*)(e + 0x2A) != *(const int16_t*)(s.last + 0x2A);
            if (n || (moved && (i == 10 || n)))
                Line("e%d pos %d %d %d (%+d %+d %+d) yaw %d |%s", i, pos[0], pos[1], pos[2], pos[0] - lp[0], pos[1] - lp[1],
                     pos[2] - lp[2], *(const int16_t*)(e + 0x2A) & 4095, n ? list : "");
            if (!*(const uint32_t*)(e + 0x30))
            {
                Line("e%d gone", i);
                s.have = false;
            }
            memcpy(s.last, e, kEntityStride);
        }
        LeaveCriticalSection(&g_lock);
    }
}
