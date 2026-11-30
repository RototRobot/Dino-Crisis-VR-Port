#include "ammo_finder.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <unordered_map>
#include <algorithm>

namespace dcvr
{
    namespace
    {
        const int kMaxTimes = 24;

        struct Region
        {
            const char* name;
            const uint8_t* base;
            size_t size;
            std::vector<uint8_t> prev;
            std::vector<uint16_t> drops, rises, other;
        };

        struct Times
        {
            uint8_t n = 0;
            uint32_t t[kMaxTimes];
        };

        std::vector<Region> g_regions;
        std::unordered_map<uintptr_t, Times> g_times;  // absolute address -> drop times
        const uint8_t* g_g = nullptr;
        DWORD g_start = 0, g_lastWrite = 0;
        unsigned g_frames = 0;
        bool g_wasLive = false;

        size_t Committed(const uint8_t* p, size_t want)
        {
            size_t got = 0;
            while (got < want)
            {
                MEMORY_BASIC_INFORMATION mbi = {};
                if (!VirtualQuery(p + got, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
                    (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                    break;
                got = (size_t)((const uint8_t*)mbi.BaseAddress + mbi.RegionSize - p);
            }
            return got < want ? got : want;
        }

        void Add(const char* name, const uint8_t* base, size_t want)
        {
            if (!base)
                return;
            for (const Region& r : g_regions)  // already inside one
                if (base >= r.base && base < r.base + r.size)
                    return;
            const size_t n = Committed(base, want);
            if (!n)
                return;
            Region r;
            r.name = name;
            r.base = base;
            r.size = n;
            r.prev.assign(base, base + n);
            r.drops.assign(n, 0);
            r.rises.assign(n, 0);
            r.other.assign(n, 0);
            g_regions.push_back(std::move(r));
            Log("ammo finder: watching %s, %zu bytes at %p", name, n, (const void*)base);
        }

        void WriteReport()
        {
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s\\dcvr_ammo_finder.txt", g_dllDir);
            FILE* f = fopen(path, "w");
            if (!f)
                return;
            fprintf(f, "Dino Crisis VR -- ammo finder (step 130)\n");
            fprintf(f, "%u live frames, %.0f s. G = %p.\n", g_frames, (GetTickCount() - g_start) / 1000.0,
                    (const void*)g_g);
            fprintf(f, "Bytes that dropped by exactly one 3 to 100 times and changed otherwise at most as often.\n");
            fprintf(f, "address (G+offset when in G) | now | drops by 1 | rises | other changes | drop times (s)\n\n");
            struct Hit
            {
                const Region* r;
                size_t i;
                unsigned noise;
            };
            std::vector<Hit> hits;
            for (const Region& r : g_regions)
                for (size_t i = 0; i < r.size; ++i)
                    if (r.drops[i] >= 3 && r.drops[i] <= 100 && r.other[i] <= r.drops[i])
                        hits.push_back({&r, i, (unsigned)r.other[i] + r.rises[i]});
            std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.noise < b.noise; });
            int shown = 0;
            for (const Hit& h : hits)
            {
                if (++shown > 300)
                    break;
                const uint8_t* p = h.r->base + h.i;
                if (g_g && p >= g_g && p < g_g + 0x20000)
                    fprintf(f, "%08X (G+0x%05X) %-5s", (unsigned)(uintptr_t)p, (unsigned)(p - g_g), h.r->name);
                else
                    fprintf(f, "%08X              %-5s", (unsigned)(uintptr_t)p, h.r->name);
                fprintf(f, " | %3u | %3u | %3u | %3u |", h.r->prev[h.i], h.r->drops[h.i], h.r->rises[h.i],
                        h.r->other[h.i]);
                auto it = g_times.find((uintptr_t)p);
                if (it != g_times.end())
                    for (int t = 0; t < it->second.n; ++t)
                        fprintf(f, " %.1f", it->second.t[t] / 1000.0);
                fprintf(f, "\n");
            }
            if (hits.empty())
                fprintf(f, "(none yet)\n");
            fclose(f);
        }
    }

    void AmmoFinderOnScene(const uint8_t* g, bool live)
    {
        if (!g_config.ammoFinder || !g || !g_game.knownBuild)
            return;
        if (g_regions.empty())
        {
            g_g = g;
            Add("G", g, 0x20000);
            Add("RAM", *(const uint8_t* const*)0x67E10C, 0x400000);
            Add("data", (const uint8_t*)0x624000, 0xBE5F9);
            g_start = g_lastWrite = GetTickCount();
            return;
        }
        // Only live gameplay counts; a menu or cutscene just refreshes the copy (items used, scripts).
        const bool count = live && g_wasLive;
        const DWORD now = GetTickCount() - g_start;
        for (Region& r : g_regions)
        {
            if (count)
            {
                for (size_t i = 0; i < r.size; ++i)
                {
                    if ((i & 63) == 0 && i + 64 <= r.size && memcmp(&r.prev[i], r.base + i, 64) == 0)
                    {
                        i += 63;  // a block with no change
                        continue;
                    }
                    const uint8_t a = r.prev[i], b = r.base[i];
                    if (a == b)
                        continue;
                    if (b == (uint8_t)(a - 1))
                    {
                        if (r.drops[i] < 0xFFFF)
                            ++r.drops[i];
                        if (r.drops[i] <= 64 && r.other[i] <= r.drops[i])
                        {
                            Times& t = g_times[(uintptr_t)(r.base + i)];
                            if (t.n < kMaxTimes)
                                t.t[t.n++] = now;
                        }
                    }
                    else if (b > a)
                    {
                        if (r.rises[i] < 0xFFFF)
                            ++r.rises[i];
                    }
                    else if (r.other[i] < 0xFFFF)
                        ++r.other[i];
                }
            }
            memcpy(r.prev.data(), r.base, r.size);
        }
        if (count)
            ++g_frames;
        g_wasLive = live;
        if (GetTickCount() - g_lastWrite > 5000)
        {
            g_lastWrite = GetTickCount();
            WriteReport();
        }
    }
}
