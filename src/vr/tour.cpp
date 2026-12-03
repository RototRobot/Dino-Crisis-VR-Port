#include "tour.h"
#include <vector>
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <map>

namespace dcvr
{
    namespace
    {
        const uintptr_t kDoorGo = 0x449C39;  // void __cdecl (door record)
        const uint8_t kDoorGoBytes[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x30, 0x01, 0x00, 0x00};
        const unsigned kTriggers = 0x1E8, kTriggerCount = 32;
        const unsigned kRoomWord = 0x9AB0;
        const unsigned kRecSize = 0x28;  // what 0x449C39 reads ends at +0x25

        struct Room
        {
            bool visited = false;
            bool haveDoor = false;
            uint16_t from = 0;  // the room whose door leads here
            uint8_t rec[kRecSize] = {};
        };
        std::map<uint16_t, Room> g_rooms;
        bool g_loaded = false, g_dirty = false, g_checked = false, g_ok = false;
        volatile LONG g_request = 0;
        uint16_t g_room = 0;
        int g_liveBuilds = 0;
        DWORD g_lastJump = 0;
        bool g_backJump = false;  // step 182: the next room change is a jump back

        void Path(char* out, size_t n)
        {
            snprintf(out, n, "%s\\dcvr_tour.txt", g_dllDir);
        }

        void Load()
        {
            g_loaded = true;
            char path[MAX_PATH];
            Path(path, sizeof(path));
            FILE* f = fopen(path, "r");
            if (!f)
                return;
            char line[512];
            while (fgets(line, sizeof(line), f))
            {
                unsigned word, visited, haveDoor, from;
                int used = 0;
                if (sscanf(line, "room %x visited %u door %u from %x rec %n", &word, &visited, &haveDoor, &from, &used) < 4 ||
                    !used)
                    continue;
                Room r;
                r.visited = visited != 0;
                r.haveDoor = haveDoor != 0;
                r.from = (uint16_t)from;
                const char* p = line + used;
                for (unsigned i = 0; i < kRecSize; ++i)
                {
                    unsigned b;
                    if (sscanf(p, "%2x", &b) != 1)
                    {
                        r.haveDoor = false;
                        break;
                    }
                    r.rec[i] = (uint8_t)b;
                    p += 2;
                }
                g_rooms[(uint16_t)word] = r;
            }
            fclose(f);
            Log("tour: %zu rooms known from dcvr_tour.txt", g_rooms.size());
        }

        void Save()
        {
            g_dirty = false;
            char path[MAX_PATH];
            Path(path, sizeof(path));
            FILE* f = fopen(path, "w");
            if (!f)
                return;
            fprintf(f, "; Dino Crisis VR room tour (step 134). One line per room: stage in the high byte, room in the low.\n");
            fprintf(f, "; visited 1 = been there with the tour on; door 1 = a door record to it is known (rec, 0x28 bytes).\n");
            fprintf(f, "; Delete this file to start the tour again.\n");
            for (const auto& kv : g_rooms)
            {
                fprintf(f, "room %04X visited %d door %d from %04X rec ", kv.first, kv.second.visited ? 1 : 0,
                        kv.second.haveDoor ? 1 : 0, kv.second.from);
                for (unsigned i = 0; i < kRecSize; ++i)
                    fprintf(f, "%02X", kv.second.rec[i]);
                fprintf(f, "\n");
            }
            fclose(f);
        }

        bool PlausibleRoom(uint16_t word)
        {
            const unsigned stage = word >> 8, room = word & 0xFF;
            return stage >= 1 && stage <= 15 && room < 64;
        }

        // The door records among this room's triggers; fn(record) for each.
        template <typename F> void EachDoor(const uint8_t* g, F fn)
        {
            for (unsigned i = 0; i < kTriggerCount; ++i)
            {
                uintptr_t p;
                memcpy(&p, g + kTriggers + 4 * i, 4);
                if (p >= 0x80000000u && p < 0x80400000u)
                    p = p - 0x80000000u + 0x29000000u;  // a PS1 address (RAM is mapped at 0x29000000)
                // Records are in the room's script (0x426C34 stores script pointer + 4): wherever the game
                // loaded it, so any committed, readable memory is taken.
                if (p < 0x10000)
                    continue;
                MEMORY_BASIC_INFORMATION mbi = {};
                if (!VirtualQuery((const void*)p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
                    (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
                    (const uint8_t*)mbi.BaseAddress + mbi.RegionSize < (const uint8_t*)p + kRecSize)
                    continue;
                const uint8_t* rec = (const uint8_t*)p;
                if (rec[0x10] != 0)
                    continue;  // not a door
                uint16_t target;
                memcpy(&target, rec + 0x18, 2);
                if (PlausibleRoom(target))
                    fn(rec, target);
            }
        }

        void Collect(const uint8_t* g, uint16_t cur)
        {
            EachDoor(g, [&](const uint8_t* rec, uint16_t target) {
                if (target == cur)
                    return;
                Room& r = g_rooms[target];
                if (r.haveDoor)
                    return;
                r.haveDoor = true;
                r.from = cur;
                memcpy(r.rec, rec, kRecSize);
                g_dirty = true;
                int16_t s[4];
                memcpy(s, rec + 0x1A, 8);
                Log("tour: door found in stage %u room %u -> stage %u room %u, spot (%d %d %d) facing %d, lock %u/%u",
                    cur >> 8, cur & 0xFF, target >> 8, target & 0xFF, s[0], s[1], s[2], s[3], rec[0x23], rec[0x24]);
            });
        }

        void Counts(unsigned* known, unsigned* visited, unsigned* reachable)
        {
            *known = *visited = *reachable = 0;
            for (const auto& kv : g_rooms)
            {
                ++*known;
                *visited += kv.second.visited;
                *reachable += !kv.second.visited && kv.second.haveDoor;
            }
        }

        std::vector<uint16_t> g_history;  // step 182: rooms left, newest last (at most 64)

        // Step 182 (user: a "previous room" to go back for more logs): the newest room left that has a door record.
        void JumpBack(uint16_t cur)
        {
            while (!g_history.empty())
            {
                const uint16_t back = g_history.back();
                g_history.pop_back();
                auto it = g_rooms.find(back);
                if (back == cur || it == g_rooms.end() || !it->second.haveDoor)
                    continue;
                static uint8_t s_rec[0x40];
                memset(s_rec, 0, sizeof(s_rec));
                memcpy(s_rec, it->second.rec, kRecSize);
                Log("tour: back to stage %u room %u", back >> 8, back & 0xFF);
                g_backJump = true;  // the room change this causes is not pushed again
                typedef void(__cdecl * DoorGo)(const uint8_t*);
                ((DoorGo)kDoorGo)(s_rec);
                g_lastJump = GetTickCount();
                return;
            }
            Log("tour: no earlier room to go back to");
        }

        void Jump(uint8_t* g, uint16_t cur)
        {
            // A room behind a door of this one first, else the lowest known one not yet visited.
            uint16_t pick = 0;
            EachDoor(g, [&](const uint8_t*, uint16_t target) {
                if (pick || target == cur)
                    return;
                auto it = g_rooms.find(target);
                if (it != g_rooms.end() && it->second.haveDoor && !it->second.visited)
                    pick = target;
            });
            if (!pick)
                for (const auto& kv : g_rooms)
                    if (kv.second.haveDoor && !kv.second.visited && kv.first != cur)
                    {
                        pick = kv.first;
                        break;
                    }
            unsigned known, visited, reachable;
            Counts(&known, &visited, &reachable);
            if (!pick)
            {
                Log("tour: no room left to visit (%u known, %u visited); delete dcvr_tour.txt to start again", known,
                    visited);
                return;
            }
            Room& r = g_rooms[pick];
            // Marked now: a room that will not load (a script-only door) is not offered again.
            r.visited = true;
            g_dirty = true;
            Save();
            static uint8_t s_rec[0x40];  // the game may keep the pointer for the frame
            memset(s_rec, 0, sizeof(s_rec));
            memcpy(s_rec, r.rec, kRecSize);
            int16_t s[4];
            memcpy(s, s_rec + 0x1A, 8);
            Log("tour: going to stage %u room %u (door seen in stage %u room %u), spot (%d %d %d) facing %d; %u of %u "
                "known rooms visited, %u more to go",
                pick >> 8, pick & 0xFF, r.from >> 8, r.from & 0xFF, s[0], s[1], s[2], s[3], visited + 1, known,
                reachable - 1);
            typedef void(__cdecl * DoorGo)(const uint8_t*);
            ((DoorGo)kDoorGo)(s_rec);
            g_lastJump = GetTickCount();
        }
    }

    void TourRequestPrevious()
    {
        if (g_config.tour)
            InterlockedExchange(&g_request, 2);
    }

    void TourRequestNext()
    {
        if (g_config.tour)
            InterlockedExchange(&g_request, 1);
    }

    void TourOnScene(uint8_t* g, bool live)
    {
        if (!g_config.tour || !g || !g_game.knownBuild)
            return;
        if (!g_checked)
        {
            g_checked = true;
            g_ok = memcmp((const void*)kDoorGo, kDoorGoBytes, sizeof(kDoorGoBytes)) == 0;
            Log(g_ok ? "tour: on (next room: F2 or the VR menu)" : "tour: the door routine is not where expected; off");
        }
        if (!g_ok)
            return;
        if (!g_loaded)
            Load();
        uint16_t cur;
        memcpy(&cur, g + kRoomWord, 2);
        if (cur != g_room)
        {
            if (PlausibleRoom(g_room) && PlausibleRoom(cur) && !g_backJump)
            {
                g_history.push_back(g_room);
                if (g_history.size() > 64)
                    g_history.erase(g_history.begin());
            }
            g_backJump = false;
            g_room = cur;
            g_liveBuilds = 0;
        }
        if (!live || !PlausibleRoom(cur))
        {
            // A request made in a cutscene, a door scene or a menu is dropped, not kept for later.
            if (InterlockedExchange(&g_request, 0))
                Log("tour: not now (a cutscene, a door or a menu)");
            return;
        }
        ++g_liveBuilds;
        // The room's own triggers are loaded a little after it starts: looked at for the first seconds,
        // then now and then (scripts add doors).
        if (g_liveBuilds == 15 || g_liveBuilds % 150 == 0)
        {
            Collect(g, cur);
            Room& r = g_rooms[cur];
            if (!r.visited)
            {
                r.visited = true;
                g_dirty = true;
                unsigned known, visited, reachable;
                Counts(&known, &visited, &reachable);
                Log("tour: in stage %u room %u; %u of %u known rooms visited, %u more to go", cur >> 8, cur & 0xFF,
                    visited, known, reachable);
            }
            if (g_dirty)
                Save();
        }
        if (const LONG req = InterlockedExchange(&g_request, 0))
        {
            if (g_liveBuilds < 30 || GetTickCount() - g_lastJump < 3000)
            {
                Log("tour: not yet (the room has only just loaded)");
                return;
            }
            Collect(g, cur);
            if (req == 2)
                JumpBack(cur);
            else
                Jump(g, cur);
        }
    }
}
