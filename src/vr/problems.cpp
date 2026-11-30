#include "problems.h"
#include "depth_recover.h"
#include "../common/config.h"
#include "../common/diag.h"
#include "../common/log.h"

#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace dcvr
{
    namespace
    {
        const char* const kKindName[PKindCount] = {"shadow not placed on the floor", "shadow with one pass placed",
                                                   "lone flat draw in the scene", "object vertices without depth",
                                                   "depth-less vertices not recovered"};
        // Frames with the sign in one room before it counts as a problem there.
        const unsigned kFramesToFlag[PKindCount] = {3, 3, 10, 3, 3};
        const unsigned kMaxRooms = 400;
        const unsigned kMaxCams = 16;
        const DWORD kCaptureGapMs = 15000;

        struct Room
        {
            unsigned long long parts;
            int partCount;
            int pos[3];          // the player when it was entered
            unsigned visits;
            unsigned liveFrames;
            unsigned frames[PKindCount];                // frames with the sign
            unsigned camFrames[kMaxCams][PKindCount];  // ... by camera in this visit order
            unsigned cams;
            bool flagged[PKindCount];
            bool captured[PKindCount];
        };

        Room g_rooms[kMaxRooms];
        unsigned g_roomCount = 0;
        volatile int g_room = -1;     // current room (index), scene thread sets
        volatile int g_cam = 0;       // camera within the visit
        volatile bool g_cutscene = true;
        CRITICAL_SECTION g_lock;
        bool g_lockReady = false;

        // This frame's signs (game thread).
        bool g_seen[PKindCount];
        unsigned g_capturesTaken = 0;
        DWORD g_lastCapture = 0;
        DWORD g_lastWrite = 0;
        bool g_dirty = false;
        unsigned g_lastTotals[4];
        bool g_haveTotals = false;

        void Lock()
        {
            if (!g_lockReady)
            {
                InitializeCriticalSection(&g_lock);
                g_lockReady = true;
            }
            EnterCriticalSection(&g_lock);
        }

        void WriteReport()
        {
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s\\dcvr_problems.txt", g_dllDir);
            FILE* f = fopen(path, "w");
            if (!f)
                return;
            fprintf(f, "Dino Crisis VR -- depth problems seen this session (step 123)\n");
            fprintf(f, "A room is keyed by its set of room parts; 'cam' counts the game's camera cuts in a visit.\n");
            fprintf(f, "Counts are frames with the sign while the scene was live. ! = counted as a problem there,\n");
            fprintf(f, "C = a capture was taken for it. Automatic captures: %u.\n\n", g_capturesTaken);
            unsigned bad = 0;
            for (unsigned r = 0; r < g_roomCount; ++r)
                for (int k = 0; k < PKindCount; ++k)
                    if (g_rooms[r].flagged[k])
                    {
                        ++bad;
                        break;
                    }
            fprintf(f, "Rooms seen: %u, with problems: %u\n\n", g_roomCount, bad);
            for (unsigned r = 0; r < g_roomCount; ++r)
            {
                const Room& m = g_rooms[r];
                fprintf(f, "room %u: %d parts (mask %016llX), entered at (%d, %d, %d), visits %u, live frames %u, cameras %u\n",
                        r + 1, m.partCount, m.parts, m.pos[0], m.pos[1], m.pos[2], m.visits, m.liveFrames, m.cams + 1);
                for (int k = 0; k < PKindCount; ++k)
                {
                    if (!m.frames[k])
                        continue;
                    fprintf(f, "   %c%c %-36s %6u frames;", m.flagged[k] ? '!' : ' ', m.captured[k] ? 'C' : ' ',
                            kKindName[k], m.frames[k]);
                    for (unsigned c = 0; c <= m.cams && c < kMaxCams; ++c)
                        if (m.camFrames[c][k])
                            fprintf(f, " cam %u: %u", c + 1, m.camFrames[c][k]);
                    fprintf(f, "\n");
                }
            }
            fclose(f);
        }

        // Sweep.
        struct SweepStep
        {
            float orbitDeg;  // added at the start of the step (third / first person)
            float yawDeg, pitchDeg;
        };
        const SweepStep kSweep[] = {
            {0, 0, 0},     {45, 0, -25},  {45, 0, 25},  {45, 35, 0}, {45, -35, 0}, {45, 0, -25},
            {45, 0, 25},   {45, 35, -20}, {45, -35, 20}, {0, 35, 20}, {0, -35, -20}, {0, 0, 0},
        };
        const int kSweepSteps = sizeof(kSweep) / sizeof(kSweep[0]);
        const DWORD kStepMs = 1500;
        volatile bool g_sweep = false;
        bool g_orbit = false;
        DWORD g_sweepStart = 0;
        int g_sweepStep = -1;
        std::atomic<float> g_orbitPending{0.0f};
        float g_orbitDone = 0.0f;  // degrees added this sweep (rounded back to a full turn at the end)
        std::atomic<float> g_headYaw{0.0f}, g_headPitch{0.0f};

        void AddOrbit(float deg)
        {
            float cur = g_orbitPending.load();
            while (!g_orbitPending.compare_exchange_weak(cur, cur + deg))
            {
            }
            g_orbitDone += deg;
        }

        void SweepStop(const char* why)
        {
            if (!g_sweep)
                return;
            g_sweep = false;
            // Back to the heading it started from.
            float rest = -g_orbitDone;
            while (rest <= -360.0f)
                rest += 360.0f;
            if (rest != 0.0f)
                AddOrbit(rest);
            g_orbitDone = 0.0f;
            g_headYaw = 0.0f;
            g_headPitch = 0.0f;
            g_sweepStep = -1;
            Log("camera sweep: %s", why);
        }

        void SweepTick()
        {
            if (!g_sweep)
                return;
            const int step = (int)((GetTickCount() - g_sweepStart) / kStepMs);
            if (step >= kSweepSteps)
            {
                SweepStop("done");
                return;
            }
            while (g_sweepStep < step)
            {
                ++g_sweepStep;
                const SweepStep& s = kSweep[g_sweepStep];
                if (s.orbitDeg != 0.0f && g_orbit)
                    AddOrbit(s.orbitDeg);
                g_headYaw = s.yawDeg * (3.14159265f / 180.0f);
                g_headPitch = s.pitchDeg * (3.14159265f / 180.0f);
            }
        }
    }

    void ProblemNote(ProblemKind k)
    {
        if (k >= 0 && k < PKindCount)
            g_seen[k] = true;
    }

    void ProblemsSceneBuild(unsigned long long partsExist, int parts, const int playerPos[3], bool cameraCut,
                            bool cutscene)
    {
        g_cutscene = cutscene;
        if (!g_config.problemDetect)
            return;
        static unsigned long long s_parts = ~0ull;
        static int s_last[3];
        static bool s_have = false;
        bool jump = false;
        if (s_have)
        {
            const float dx = (float)(playerPos[0] - s_last[0]), dz = (float)(playerPos[2] - s_last[2]);
            jump = dx * dx + dz * dz > 3000.0f * 3000.0f;
        }
        memcpy(s_last, playerPos, sizeof(s_last));
        s_have = true;
        if (partsExist != s_parts || jump)
        {
            s_parts = partsExist;
            Lock();
            int found = -1;
            for (unsigned r = 0; r < g_roomCount; ++r)
                if (g_rooms[r].parts == partsExist)
                {
                    found = (int)r;
                    break;
                }
            if (found < 0 && g_roomCount < kMaxRooms)
            {
                found = (int)g_roomCount++;
                Room& m = g_rooms[found];
                memset(&m, 0, sizeof(m));
                m.parts = partsExist;
                m.partCount = parts;
                memcpy(m.pos, playerPos, sizeof(m.pos));
            }
            if (found >= 0)
            {
                ++g_rooms[found].visits;
                g_rooms[found].cams = 0;
            }
            g_room = found;
            g_cam = 0;
            g_dirty = true;
            LeaveCriticalSection(&g_lock);
            if (found >= 0)
                DCVR_LOG_FIRST(400, "problems: room %d (%d parts)%s", found + 1, parts,
                               g_rooms[found].visits > 1 ? ", seen before" : "");
        }
        else if (cameraCut)
        {
            Lock();
            if (g_room >= 0 && g_rooms[g_room].cams + 1 < kMaxCams)
                g_cam = ++g_rooms[g_room].cams;
            LeaveCriticalSection(&g_lock);
        }
    }

    void ProblemsEndFrame(unsigned flatDraws, unsigned flatVerts)
    {
        SweepTick();
        // The depth counters (running totals; no reset).
        unsigned t[4];
        DepthRecoverTotals(&t[0], &t[1], &t[2], &t[3]);
        if (g_haveTotals)
        {
            const unsigned lookups = t[0] - g_lastTotals[0], hits = t[1] - g_lastTotals[1];
            const unsigned missing = t[3] - g_lastTotals[3];
            if (missing > 0)
                g_seen[PObjectNoDepth] = true;
            if (lookups > hits)
                g_seen[PRecoverMiss] = true;
        }
        memcpy(g_lastTotals, t, sizeof(t));
        g_haveTotals = true;
        // A lone flat quad in the scene (text and menus are several draws or more vertices).
        if (flatDraws == 1 && flatVerts <= 6)
            g_seen[PStrayFlat] = true;

        bool seen[PKindCount];
        memcpy(seen, g_seen, sizeof(seen));
        memset(g_seen, 0, sizeof(g_seen));
        const int room = g_room;
        if (!g_config.problemDetect || room < 0 || g_cutscene || !DepthRecoverLive())
            return;
        bool capture = false;
        int captureKind = -1;
        Lock();
        Room& m = g_rooms[room];
        ++m.liveFrames;
        const unsigned cam = (unsigned)g_cam < kMaxCams ? (unsigned)g_cam : kMaxCams - 1;
        for (int k = 0; k < PKindCount; ++k)
        {
            if (!seen[k])
                continue;
            ++m.frames[k];
            ++m.camFrames[cam][k];
            g_dirty = true;
            if (!m.flagged[k] && m.frames[k] >= kFramesToFlag[k])
            {
                m.flagged[k] = true;
                Log("problems: room %d camera %u -- %s", room + 1, cam + 1, kKindName[k]);
            }
            if (m.flagged[k] && !m.captured[k] && !capture && g_config.autoCaptureProblems &&
                g_capturesTaken < (unsigned)g_config.maxProblemCaptures &&
                (!g_lastCapture || GetTickCount() - g_lastCapture > kCaptureGapMs))
            {
                m.captured[k] = true;
                capture = true;
                captureKind = k;
            }
        }
        LeaveCriticalSection(&g_lock);
        if (capture)
        {
            ++g_capturesTaken;
            g_lastCapture = GetTickCount();
            Log("problems: automatic capture %u for room %d camera %u (%s)", g_capturesTaken, room + 1, cam + 1,
                kKindName[captureKind]);
            DiagRequestCapture();
        }
        if (g_dirty && GetTickCount() - g_lastWrite > 5000)
        {
            g_dirty = false;
            g_lastWrite = GetTickCount();
            Lock();
            WriteReport();
            LeaveCriticalSection(&g_lock);
        }
    }

    void SweepToggle(bool orbit)
    {
        if (g_sweep)
        {
            SweepStop("stopped");
            return;
        }
        g_sweep = true;
        g_sweepStart = GetTickCount();
        g_sweepStep = -1;
        g_orbitDone = 0.0f;
        g_orbitPending = 0.0f;
        g_orbit = orbit;
        Log("camera sweep: started (%d views, %.1f s each%s)", kSweepSteps, kStepMs / 1000.0f,
            orbit ? ", orbiting the camera" : ", head view only (fixed camera)");
        MessageBeep(MB_ICONASTERISK);
    }

    bool SweepActive()
    {
        return g_sweep;
    }

    void SweepHeadOffset(float* yaw, float* pitch)
    {
        *yaw = g_headYaw;
        *pitch = g_headPitch;
    }

    float SweepTakeOrbit()
    {
        return g_orbitPending.exchange(0.0f) * (3.14159265f / 180.0f);
    }
}
