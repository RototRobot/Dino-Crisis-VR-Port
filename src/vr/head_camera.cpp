#include "head_camera.h"
#include "god_research.h"
#include "god_hands.h"
#include "stereo.h"
#include "vr_session.h"
#include "depth_recover.h"
#include "culling.h"
#include "hands.h"
#include "body_model.h"
#include "creature_model.h"
#include "vr_input.h"
#include "gte_view.h"
#include "comfort.h"
#include "problems.h"
#include "quick_save.h"
#include "tour.h"
#include "ammo_finder.h"
#include "ammo_wrist.h"
#include "health_wrist.h"
#include "state_watch.h"
#include "../common/diag.h"
#include "../re/capture.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace dcvr
{
    namespace
    {
        const uintptr_t kSceneDraw = 0x44D482;
        const uintptr_t kScratchPtr = 0x67E108;  // emulated PS1 scratchpad buffer
        const uintptr_t kRootOffset = 0xB4;
        // In 0x44C910: `call SetTransMatrix(R)` right after R+0x14..1C are
        // filled from the shorts at R+0x38..3C. Hooked to hand the GTE full
        // 32-bit translations (a chase camera far from the world origin would
        // overflow the shorts).
        const uintptr_t kSetTransCall = 0x44C996;
        const uintptr_t kSetTransMatrix = 0x5F3FD0;
        // Entities (characters): G + 0x288, stride 0x260, up to G + 0x1CA8.
        // +0x14/18/1C position (s32), +0x28/2A/2C angles (s16, 4096 = 360
        // degrees), +0x30 flags (bit 1 visible).
        const uintptr_t kEntityBase = 0x288;
        const uintptr_t kEntityStride = 0x260;
        const int kEntityCount = 11;
        const int kPlayerSlot = 10;  // Regina
        // The camera target (s16 x, y, z) is kept in the root at R+0x30..0x35;
        // 0x44C910 copies it to the scratchpad at 0x1F80002C right AFTER loading
        // the root (0x44C9D2), and 0x44D09D places characters at (position -
        // target), so the frame the root maps from is room space minus the
        // target. Reading the scratch copy at the start of a build gave last
        // frame's value or temp data (scratch 0x2C is the game's GTE work area,
        // 1467 references): the chase camera lurched and its pivot was off
        // Regina (step 46).
        const uintptr_t kTargetInRoot = 0x30;

        uint8_t* g_tramp = nullptr;
        bool g_enabled = false;
        bool g_chase = false;
        bool g_firstPerson = false;  // step 51: the chase camera at the character's eyes
        uint32_t* g_hiddenFlags = nullptr;  // player flags whose visible bit is cleared for this build
        volatile bool g_pendingActive = false;  // scene thread: last scene built from the head
        volatile bool g_frameActive = false;    // draw thread: the frame being drawn
        // Step 139: Regina is in the last scene built (slot 10 shown): gameplay, not a scene of
        // its own (capture 2581: a figure in front of a 2D monitor, Regina absent). Kept through
        // frames with no build (menus over gameplay).
        volatile bool g_playerPending = false, g_playerFrame = false;
        uint8_t g_saved[0x40];
        uint8_t* g_root = nullptr;

        // Translation handed to SetTransMatrix while a scene is overridden.
        volatile bool g_transOverride = false;
        int32_t g_trans[3];

        // Chase camera: the root translation is computed when the game loads it
        // (0x44C996), from the camera target as it is then (step 45: the target
        // tracks the character and moves every frame while she walks; a value
        // read earlier in the build moved the whole scene = the walking lurch).
        bool g_chaseLive = false;
        float g_chaseRf[3][3];  // A * M (4096 = 1.0)
        float g_chaseC[3];      // camera position (world)
        float g_chaseRows[3][3];  // step 151: the camera's right, down, forward (world, unit), with g_chaseC
        volatile bool g_chaseRowsOk = false;
        float g_chaseAt[3];     // head translation
        int16_t g_tgEnter[3];
        // Diagnostics: builds where the target changed after the build started.
        unsigned g_tgBuilds = 0, g_tgMovedBeforeLoad = 0, g_tgMovedAfterLoad = 0;
        int g_tgMaxBefore = 0, g_tgMaxAfter = 0;
        int16_t g_tgAtLoad[3];

        const int16_t* Target()
        {
            const uintptr_t scratch = *(const uintptr_t*)kScratchPtr;
            const uintptr_t g = *(const uintptr_t*)scratch;
            return (const int16_t*)(g + kRootOffset + kTargetInRoot);
        }

        int TargetDelta(const int16_t* a, const int16_t* b)
        {
            int d = 0;
            for (int i = 0; i < 3; ++i)
            {
                const int v = abs(a[i] - b[i]);
                if (v > d)
                    d = v;
            }
            return d;
        }

        // Chase camera heading: fixed until a recentre (comfort: the camera does
        // not swing round with the character's tank turns).
        float g_chaseYaw = 0.0f;
        volatile bool g_quickTurn = false;
        float g_quickTurnLeft = 0.0f;  // radians still to turn
        const float kQuickTurnSpeed = 7.85f;  // radians a second: half a turn in 0.4 s
        volatile bool g_chaseYawReset = true;

        // Chase camera distance: what the player asked for (stick zoom) and what
        // is used after the wall test (step 40).
        float g_chaseDistWant = -1.0f;
        float g_windowDepth = 0.35f;  // step 150: window view, metres she stands behind the window (stick zooms)
        float g_chaseDistNow = -1.0f;
        DWORD g_chaseTick = 0;
        bool g_snapArmed = true;

        // Wall test (step 40): the line from the character's aim point to where
        // the camera wants to be, in the space the game renders the scene in
        // (head space; the eyes unproject every drawn vertex into it). Scene
        // thread -> pending; draw thread latches it per frame, tests every drawn
        // triangle and publishes the nearest hit for the next scene build.
        struct CollideLine
        {
            float s[3], e[3];
            bool valid;
        };
        CollideLine g_linePending = {}, g_lineUsed = {};
        // The laser sight's line, same spaces; from the muzzle (step 83).
        CollideLine g_laserPending = {}, g_laserUsed = {};
        volatile float g_laserMinT = 1.0f, g_laserLastT = 1.0f;
        float g_chaseAimW[3], g_chaseCamW[3];
        bool g_chaseWorldValid = false;
        // The view's forward and right on the ground (world x, z), from the
        // rotation the scene was last built with (game camera, chase camera and
        // head together): modern movement is relative to what the player sees.
        volatile float g_viewFwd[2] = {0.0f, 1.0f}, g_viewRight[2] = {1.0f, 0.0f};
        volatile float g_carryStick[2] = {0.0f, 0.0f};  // step 168: the movement stick, for carrying
        volatile DWORD g_carryStickTick = 0;
        volatile DWORD g_viewTick = 0;
        volatile bool g_viewCutscene = false;
        // Where the right controller points on the ground (world x, z), each build.
        volatile float g_aimFwd[2] = {0.0f, 1.0f};
        volatile DWORD g_aimTick = 0;

        void SetViewFromRows(const int16_t* m)
        {
            // Forward flattened on the ground comes to nothing, then flips, as the view
            // tips past straight down, and the body turned round with it (burst 2055).
            // So the more the view tips, the more its up stands in: looking straight
            // down, the top of the view is the way the head faces.
            const float tip = m[7] / 4096.0f;  // world y is down: 1 = straight down
            const float fx = m[6] - tip * m[3], fz = m[8] - tip * m[5];
            const float fl = sqrtf(fx * fx + fz * fz);
            if (fl < 1.0f)
                return;
            g_viewFwd[0] = fx / fl;
            g_viewFwd[1] = fz / fl;
            g_viewRight[0] = fz / fl;
            g_viewRight[1] = -fx / fl;
            g_viewTick = GetTickCount();
        }
        // Feet of the visible characters in the space the scene is rendered in
        // (scene thread -> latched by the draw thread with the frame): the shadow
        // test (step 57).
        struct Feet
        {
            float p[kEntityCount][3];
            int count;
            float up[3];  // the floor's normal (world up) in render space
            int player;   // index of the player's feet, -1 if not listed
        };
        Feet g_feetPending = {}, g_feetUsed = {};
        float g_pullPending = 0.0f, g_pullUsed = 0.0f;  // camera pull-back (step 73)
        volatile int g_buildsSinceLatch = 0;            // scene builds between two latches (step 74)
        int g_buildsAtLatch = 0;

        void StoreFeet(uint8_t* g, const int16_t* m, const float t[3])
        {
            Feet f = {};
            f.player = -1;
            // World up is -y (PS1 y points down): column 1 of the rotation, negated.
            f.up[0] = -m[1] / 4096.0f;
            f.up[1] = -m[4] / 4096.0f;
            f.up[2] = -m[7] / 4096.0f;
            const int16_t* tg = Target();
            for (int i = 0; i < kEntityCount; ++i)
            {
                const uint8_t* e = g + kEntityBase + i * kEntityStride;
                if (!(*(const uint32_t*)(e + 0x30) & 2))
                    continue;
                const float rel[3] = {(float)(*(const int32_t*)(e + 0x14) - tg[0]), (float)(*(const int32_t*)(e + 0x18) - tg[1]),
                                      (float)(*(const int32_t*)(e + 0x1C) - tg[2])};
                for (int r = 0; r < 3; ++r)
                    f.p[f.count][r] = (m[r * 3] * rel[0] + m[r * 3 + 1] * rel[1] + m[r * 3 + 2] * rel[2]) / 4096.0f + t[r];
                if (i == kPlayerSlot)
                    f.player = f.count;
                ++f.count;
            }
            g_feetPending = f;
            ++g_buildsSinceLatch;
        }
        volatile float g_hitMinT = 1.0f;   // draw thread, this frame
        volatile float g_lastMinT = 1.0f;  // last full frame, read by the scene thread
        unsigned g_logCount = 0;

        // Room parts (FINDINGS section 8): 0x88-byte records from G + 0x7CE8 to
        // G + 0x9008; drawn when flags (+0x30) bits 0 and 1 are set. Scripts set
        // bit 1 per fixed camera, so from the head/chase camera whole walls were
        // missing. Room memory: every part the game has shown from any camera in
        // this room is drawn from then on (bit 1 set for the room loop only and
        // restored after). Forcing ALL parts (the old numpad 4) also drew parts
        // meant for other views.
        // Whole room (mode 3, step 87): the third and first person views look where no
        // game camera does, so a part unseen so far can be in view (bursts 4710, 4299,
        // 9525). Each existing part is drawn in those views too, unless the game hid it
        // with its camera still (gameplay). The game's own views keep memory's rule, as
        // its cameras rely on walls in the way being hidden.
        const uintptr_t kPartBase = 0x7CE8;
        const uintptr_t kPartEnd = 0x9008;
        const uintptr_t kPartStride = 0x88;
        const int kPartCount = (int)((kPartEnd - kPartBase) / kPartStride);  // 36
        int g_roomMode = 3;  // 0 game, 1 room memory, 2 all parts, 3 whole room
        const DWORD kRoomSettleMs = 2000;  // scripts set a new room's parts up in this time
        bool g_partSeen[kPartCount];
        bool g_partGone[kPartCount];  // hidden by the game with its camera still
        bool g_ownView = false;       // last build: the third or first person view
        bool g_partForced[kPartCount];
        uint64_t g_partExistMask = 0;
        int32_t g_lastPlayer[3];
        bool g_havePlayer = false;
        uint8_t* g_partGame = nullptr;

        int PopCount64(uint64_t v)
        {
            int n = 0;
            for (; v; v &= v - 1)
                ++n;
            return n;
        }

        bool g_partShownLast[kPartCount];  // the game's own bit 1, last build
        DWORD g_newRoomTick = 0;
        int g_roomPartCount = 0;

        // Step 174 (captures 2073 / 3375: a laser wall turned off came back on after the room was left and entered
        // again): the whole room view draws every existing part the game has not hidden with its camera still
        // since this room was entered -- but a part the game keeps hidden from the start (the lasers' part when
        // they are off) never gets that mark. Parts the game has ever switched off with its camera still (the
        // lasers flicker parts 4 / 5 while on, and leave 4 when off) are gameplay parts of that room: kept here
        // per room (G+0x9AB0) and in dcvr_room_parts.ini beside the DLL, and never forced on again.
        uint64_t g_playMask = 0;   // this room's gameplay parts
        uint16_t g_playRoom = 0xFFFF;

        void PlayPartsPath(char* out, size_t n)
        {
            snprintf(out, n, "%s\\dcvr_room_parts.ini", g_dllDir);
        }

        void PlayPartsLoad(uint16_t room)
        {
            g_playRoom = room;
            g_playMask = 0;
            char path[MAX_PATH], key[16], buf[32];
            PlayPartsPath(path, sizeof(path));
            snprintf(key, sizeof(key), "r%04X", room);
            if (GetPrivateProfileStringA("gameplay_parts", key, "", buf, sizeof(buf), path))
                g_playMask = _strtoui64(buf, nullptr, 16);
            if (g_playMask)
                Log("room memory: room %04X: gameplay parts %llX (never forced on)", room, g_playMask);
        }

        void PlayPartsAdd(int part)
        {
            const uint64_t bit = 1ull << part;
            if (g_playRoom == 0xFFFF || (g_playMask & bit))
                return;
            g_playMask |= bit;
            char path[MAX_PATH], key[16], buf[32];
            PlayPartsPath(path, sizeof(path));
            snprintf(key, sizeof(key), "r%04X", g_playRoom);
            snprintf(buf, sizeof(buf), "%llX", g_playMask);
            WritePrivateProfileStringA("gameplay_parts", key, buf, path);
            Log("room memory: room %04X part %d switched by gameplay -- follows the game from now on", g_playRoom, part);
        }

        void RoomMemoryEnter(uint8_t* g, bool cameraChanged)
        {
            g_partGame = nullptr;
            if ((g_roomMode != 1 && g_roomMode != 3) || !g)
                return;
            // A new room: the set of existing parts (bit 0) changes, or the player
            // jumps (a door).
            uint64_t exist = 0;
            for (int i = 0; i < kPartCount; ++i)
                if (*(const uint32_t*)(g + kPartBase + i * kPartStride + 0x30) & 1)
                    exist |= 1ull << i;
            const uint8_t* pl = g + kEntityBase + 10 * kEntityStride;
            const int32_t p[3] = {*(const int32_t*)(pl + 0x14), *(const int32_t*)(pl + 0x18),
                                  *(const int32_t*)(pl + 0x1C)};
            bool jump = false;
            if (g_havePlayer)
            {
                const float dx = (float)(p[0] - g_lastPlayer[0]), dz = (float)(p[2] - g_lastPlayer[2]);
                jump = dx * dx + dz * dz > 3000.0f * 3000.0f;
            }
            memcpy(g_lastPlayer, p, sizeof(p));
            g_havePlayer = true;
            const uint16_t roomId = *(const uint16_t*)(g + 0x9AB0);
            if (roomId != g_playRoom)
                PlayPartsLoad(roomId);
            if (exist != g_partExistMask || jump)
            {
                g_partExistMask = exist;
                g_newRoomTick = GetTickCount();
                g_roomPartCount = PopCount64(exist);
                memset(g_partSeen, 0, sizeof(g_partSeen));
                memset(g_partGone, 0, sizeof(g_partGone));
                Log("room memory: new room (%d parts exist%s)", PopCount64(exist),
                    jump ? ", player moved through a door" : "");
            }
            int learned = 0;
            const bool settled = GetTickCount() - g_newRoomTick > kRoomSettleMs;
            for (int i = 0; i < kPartCount; ++i)
            {
                uint32_t* f = (uint32_t*)(g + kPartBase + i * kPartStride + 0x30);
                g_partForced[i] = false;
                // The game hid a part while its camera stayed put: gameplay (a laser
                // wall switching off, a door), not the per-camera list -- forget it
                // (step 47: lasers stayed visible after being deactivated).
                const bool shown = (*f & 2) != 0;
                // Step 181 (captures 71000 / 71728: areas missing at the heliport; 15 rooms had parts learned): a
                // single switch with the camera still is also how the game hides walls as she moves under a
                // following camera, so it no longer counts. A gameplay part flickers: three switches within 2 s with
                // the camera still (the lasers flip parts 4 / 5 every frame while on).
                {
                    static DWORD s_flip[kPartCount][3];
                    if (g_partShownLast[i] != shown && !cameraChanged && settled)
                    {
                        const DWORD now = GetTickCount();
                        s_flip[i][0] = s_flip[i][1];
                        s_flip[i][1] = s_flip[i][2];
                        s_flip[i][2] = now;
                        if (s_flip[i][0] && now - s_flip[i][0] < 2000)
                        {
                            g_partGone[i] = !shown;
                            PlayPartsAdd(i);
                        }
                    }
                }
                if (shown)
                    g_partGone[i] = false;
                if (g_partShownLast[i] && !shown && !cameraChanged && g_partSeen[i])
                {
                    g_partSeen[i] = false;
                    DCVR_LOG_FIRST(40, "room memory: part %d hidden by the game (not a camera cut), forgotten", i);
                }
                g_partShownLast[i] = shown;
                {
                    static uint32_t s_partFlags[kPartCount];
                    if (*f != s_partFlags[i])
                    {
                        const uint8_t* rec = g + kPartBase + i * kPartStride;
                        StateWatchEvent("part %d flags %08X>%08X  cam %u  seen %u gone %u  +00 %08X %08X %08X %08X  +34 %08X %08X",
                                        i, s_partFlags[i], *f, g[0x124], g_partSeen[i] ? 1u : 0u, g_partGone[i] ? 1u : 0u,
                                        *(const uint32_t*)rec, *(const uint32_t*)(rec + 4), *(const uint32_t*)(rec + 8),
                                        *(const uint32_t*)(rec + 12), *(const uint32_t*)(rec + 0x34), *(const uint32_t*)(rec + 0x38));
                        s_partFlags[i] = *f;
                    }
                }
                if ((*f & 3) == 3 && !g_partSeen[i])
                {
                    g_partSeen[i] = true;
                    ++learned;
                }
                const bool play = (g_playMask >> i) & 1;
                const bool whole = g_roomMode == 3 && g_ownView && !g_partGone[i] && !play;
                if ((*f & 1) && !(*f & 2) && !play && (g_partSeen[i] || whole))
                {
                    *f |= 2;
                    g_partForced[i] = true;
                }
            }
            // Step 186 (heliport captures 12296..13050: parts 11 / 13 forced and still not drawn): the room loop
            // (0x44D8A5) also skips a part whose parent (+0x40, unless the root G+0xB4) lacks bit 1. A forced part's
            // hidden parents are forced too; if one is a gameplay part (learned), the child stays hidden with it.
            for (int i = 0; i < kPartCount; ++i)
            {
                if (!g_partForced[i])
                    continue;
                uint8_t* par = *(uint8_t**)(g + kPartBase + i * kPartStride + 0x40);
                int chain[8], n = 0;
                bool blocked = false;
                while (par && par != g + kRootOffset && n < 8)
                {
                    const uintptr_t base = (uintptr_t)(g + kPartBase), at = (uintptr_t)par;
                    if (at < base || at >= base + kPartCount * kPartStride || (at - base) % kPartStride)
                        break;  // not one of the part records: left to the game
                    const int k = (int)((at - base) / kPartStride);
                    const uint32_t pf = *(const uint32_t*)(par + 0x30);
                    if (pf & 2)
                        break;  // shown: the rest of the chain is the game's
                    if (!(pf & 1) || ((g_playMask >> k) & 1))
                    {
                        blocked = true;  // a missing or gameplay parent: the child follows it
                        break;
                    }
                    chain[n++] = k;
                    par = *(uint8_t**)(par + 0x40);
                }
                if (blocked)
                {
                    *(uint32_t*)(g + kPartBase + i * kPartStride + 0x30) &= ~2u;
                    g_partForced[i] = false;
                    continue;
                }
                for (int c = 0; c < n; ++c)
                {
                    *(uint32_t*)(g + kPartBase + chain[c] * kPartStride + 0x30) |= 2;
                    g_partForced[chain[c]] = true;
                    DCVR_LOG_FIRST(40, "room memory: part %d forced on as the parent of part %d", chain[c], i);
                }
            }
            if (learned)
                DCVR_LOG_FIRST(30, "room memory: learned %d part(s) from this camera", learned);
            g_partGame = g;
        }

        void RoomMemoryLeave()
        {
            if (!g_partGame)
                return;
            for (int i = 0; i < kPartCount; ++i)
                if (g_partForced[i])
                    *(uint32_t*)(g_partGame + kPartBase + i * kPartStride + 0x30) &= ~2u;
            g_partGame = nullptr;
        }

        uint8_t* Game()
        {
            const uintptr_t scratch = *(const uintptr_t*)kScratchPtr;
            if (!scratch)
                return nullptr;
            return (uint8_t*)*(const uintptr_t*)scratch;
        }

        int16_t Clamp16(float v)
        {
            return (int16_t)(v < -32768.0f ? -32768 : (v > 32767.0f ? 32767 : (int)lrintf(v)));
        }

        void Normalize(float v[3])
        {
            const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1e-6f)
                for (int i = 0; i < 3; ++i)
                    v[i] /= l;
        }

        void Cross(const float a[3], const float b[3], float out[3])
        {
            out[0] = a[1] * b[2] - a[2] * b[1];
            out[1] = a[2] * b[0] - a[0] * b[2];
            out[2] = a[0] * b[1] - a[1] * b[0];
        }

        void LogState(uint8_t* g, const int16_t* m, const int16_t* tShorts)
        {
            if (g_logCount >= 40)
                return;
            ++g_logCount;
            const int16_t* tg = Target();
            Log("camera: R rows (%d %d %d | %d %d %d | %d %d %d) T shorts (%d %d %u) target (%d %d %d)", m[0], m[1],
                m[2], m[3], m[4], m[5], m[6], m[7], m[8], tShorts[0], tShorts[1], (unsigned)(uint16_t)tShorts[2],
                tg[0], tg[1], tg[2]);
            for (int i = 0; i < kEntityCount; ++i)
            {
                const uint8_t* e = g + kEntityBase + i * kEntityStride;
                if (!*(const uint32_t*)(e + 0x30))
                    continue;  // empty slot (step 23: slots 0-3 were empty)
                Log("camera:   entity %d flags=0x%X pos=(%d %d %d) angles=(%d %d %d)", i, *(const uint32_t*)(e + 0x30),
                    *(const int32_t*)(e + 0x14), *(const int32_t*)(e + 0x18), *(const int32_t*)(e + 0x1C),
                    *(const int16_t*)(e + 0x28), *(const int16_t*)(e + 0x2A), *(const int16_t*)(e + 0x2C));
            }
        }

        // World -> camera for the chase camera: rows (4096 = 1.0) and translation.
        bool ChaseCamera(uint8_t* g, float m[3][3], float t[3])
        {
            // chase_entity < 0: the first visible entity (believed to be the player).
            // Automatic choice (chase_entity = -1): the player is slot 10 (every log
            // so far); else stay on the entity already followed; only then the first
            // visible one. The first-visible rule alone switched to a dinosaur in
            // slot 0 as soon as it appeared (step 48).
            int idx = g_config.chaseEntity;
            static int s_follow = -1;
            if (idx < 0)
            {
                auto visible = [&](int i) {
                    return i >= 0 && i < kEntityCount &&
                           (*(const uint32_t*)(g + kEntityBase + i * kEntityStride + 0x30) & 2) != 0;
                };
                if (visible(kPlayerSlot))
                    idx = kPlayerSlot;
                else if (visible(s_follow))
                    idx = s_follow;
                for (int i = 0; i < kEntityCount && idx < 0; ++i)
                    if (visible(i))
                        idx = i;
                s_follow = idx;
            }
            if (idx < 0 || idx >= kEntityCount)
                return false;
            const uint8_t* e = g + kEntityBase + idx * kEntityStride;
            if (!(*(const uint32_t*)(e + 0x30) & 2))
                return false;
            static int s_lastIdx = -2;
            if (idx != s_lastIdx)
            {
                s_lastIdx = idx;
                Log("camera: chase follows entity %d", idx);
            }
            const float p[3] = {(float)*(const int32_t*)(e + 0x14), (float)*(const int32_t*)(e + 0x18),
                                (float)*(const int32_t*)(e + 0x1C)};
            const float yawNow = *(const int16_t*)(e + 0x2A) * (6.2831853f / 4096.0f);
            if (g_chaseYawReset)
            {
                g_chaseYaw = yawNow;
                g_chaseYawReset = false;
                Log("camera: chase heading set from entity %d (yaw %.1f deg)", idx, g_chaseYaw * 57.29578f);
            }
            else if (g_firstPerson && !g_config.modernMovement)
            {
                // First person with tank controls: the view turns with her.
                g_chaseYaw = yawNow;
            }
            else if (g_config.chaseFollowTurn > 0.0f)
            {
                // Optional: swing round behind the character, smoothed (per
                // scene build, ~30 a second).
                float d = yawNow - g_chaseYaw;
                while (d > 3.14159265f)
                    d -= 6.2831853f;
                while (d < -3.14159265f)
                    d += 6.2831853f;
                g_chaseYaw += d * (g_config.chaseFollowTurn > 1.0f ? 1.0f : g_config.chaseFollowTurn);
            }
            // The other stick (step 40): turn round the character (snap or smooth)
            // and zoom (up = in).
            const DWORD now = GetTickCount();
            // Real time between builds for the sticks (step 138: the precise counter;
            // GetTickCount moves in 15.6 ms steps, so 32 ms builds read 16, 31 or 47).
            float dt = 0.0f;
            {
                static LARGE_INTEGER s_freq = {}, s_last = {};
                LARGE_INTEGER q;
                QueryPerformanceCounter(&q);
                if (!s_freq.QuadPart)
                    QueryPerformanceFrequency(&s_freq);
                if (g_chaseTick && s_last.QuadPart)
                    dt = (float)((double)(q.QuadPart - s_last.QuadPart) / (double)s_freq.QuadPart);
                s_last = q;
            }
            if (dt > 0.1f)
                dt = 0.1f;
            g_chaseTick = now ? now : 1;
            // Quick turn (steps 84, 85): quick but seen, as a snap of half a turn looked
            // like a jump across the room. The body follows the view (HeadCameraFaceView).
            if (g_quickTurn)
            {
                g_quickTurn = false;
                g_quickTurnLeft += 3.14159265f;
            }
            if (g_quickTurnLeft > 0.0f)
            {
                const float step = kQuickTurnSpeed * dt < g_quickTurnLeft ? kQuickTurnSpeed * dt : g_quickTurnLeft;
                g_chaseYaw += step;
                g_quickTurnLeft -= step;
            }
            g_chaseYaw += SweepTakeOrbit();  // the camera sweep (step 123)
            if (g_chaseDistWant < 0.0f)
                g_chaseDistWant = g_chaseDistNow = g_config.chaseDistance;
            float lx = 0.0f, ly = 0.0f;
            VrInputLookStick(&lx, &ly);
            if (!g_firstPerson && HeadCameraAimingNow())
            {
                // Step 184: aiming, the look stick turns her (vr_input.cpp) and the camera swings round behind her.
                lx = 0.0f;
                float d = yawNow - g_chaseYaw;
                while (d > 3.14159265f)
                    d -= 6.2831853f;
                while (d < -3.14159265f)
                    d += 6.2831853f;
                g_chaseYaw += d * 0.25f;
            }
            if (g_config.chaseTurnMode == 1)
            {
                if (fabsf(lx) < 0.3f)
                    g_snapArmed = true;
                else if (g_snapArmed && fabsf(lx) > 0.7f)
                {
                    g_chaseYaw += (lx > 0.0f ? 1.0f : -1.0f) * g_config.chaseSnapDegrees * (3.14159265f / 180.0f);
                    g_snapArmed = false;
                    DCVR_LOG_FIRST(40, "camera: snap turn to %.0f deg", g_chaseYaw * 57.29578f);
                }
            }
            else if (fabsf(lx) > 0.2f)
            {
                g_chaseYaw += lx * g_config.chaseTurnSpeed * (3.14159265f / 180.0f) * dt;
            }
            // Window view (step 150, third person): the camera is placed from the window (below), so the stick
            // moves her deeper behind the glass or nearer to it instead (capture 7498: the chase range put the
            // camera past her at a diorama's scale).
            const bool windowMode = g_config.windowView && !g_firstPerson;
            if (fabsf(ly) > 0.3f && windowMode)
            {
                g_windowDepth -= ly * 0.6f * dt;
                g_windowDepth = g_windowDepth < 0.0f ? 0.0f : (g_windowDepth > 1.5f ? 1.5f : g_windowDepth);
            }
            else if (fabsf(ly) > 0.3f && !g_firstPerson)
            {
                g_chaseDistWant -= ly * 2000.0f * dt;
                if (g_chaseDistWant < g_config.chaseMinDistance)
                    g_chaseDistWant = g_config.chaseMinDistance;
                if (g_chaseDistWant > g_config.chaseMaxDistance)
                    g_chaseDistWant = g_config.chaseMaxDistance;
            }
            // Walls: the nearest wall hit last frame on the line to the wanted
            // position. Move in quickly; out slowly (walls behind the camera are
            // not drawn by the game, so they cannot be seen coming).
            float allowed = g_chaseDistWant;
            // A hit must be seen on two frames running (a wall seen on one frame
            // only made the camera pump in and out -- step 40 test).
            static float s_prevMinT = 1.0f;
            const float lastT = g_lastMinT;
            const float minT = lastT > s_prevMinT ? lastT : s_prevMinT;
            s_prevMinT = lastT;
            if (g_config.chaseCollide && minT < 1.0f)
            {
                allowed = g_chaseDistWant * minT - g_config.chaseWallMargin;
                if (allowed < g_config.chaseMinDistance * 0.5f)
                    allowed = g_config.chaseMinDistance * 0.5f;
            }
            static DWORD s_lastWallLog = 0;
            if (allowed < g_chaseDistNow - 50.0f && now - s_lastWallLog > 500)
            {
                s_lastWallLog = now;
                DCVR_LOG_FIRST(60, "camera: wall at %.0f%% of the line, distance %.0f -> %.0f (wanted %.0f)",
                               minT * 100.0f, g_chaseDistNow, allowed, g_chaseDistWant);
            }
            if (allowed < g_chaseDistNow)
                g_chaseDistNow += (allowed - g_chaseDistNow) * 0.3f;
            else
            {
                float step = (allowed - g_chaseDistNow) * 0.08f;
                if (step > 1500.0f * dt)
                    step = 1500.0f * dt;
                g_chaseDistNow += step;
            }
            const float k = g_chaseDistWant > 1.0f ? g_chaseDistNow / g_chaseDistWant : 1.0f;

            // Smoothed follow (step 44): the game moves the character in uneven
            // steps (walk animation, frames of 33 or 63 ms), and a camera locked to
            // her position lurched with every step. The pivot eases toward her
            // (time constant chase_smooth); a jump (door) or a recentre snaps it.
            // Step 138 (capture 7647): it eases by game frames, not the clock. She moves
            // one step a build whatever the frame took, so a slow frame (63 ms, or a
            // capture) let a clock-timed pivot catch up twice as far and the camera
            // popped toward her and dropped back; a build with no tick between snapped it.
            static float s_pivot[3];
            static bool s_havePivot = false;
            static bool s_carry = false;
            // Step 168 (user: carrying her "sends the camera flying"): the camera followed her, and she follows
            // the hand, which moves with the camera -- a loop. While god hands hold her the pivot stays where it
            // is; the movement stick moves it (and so you and her) along the ground.
            const bool carry = s_havePivot && !g_firstPerson && GodHandsCarrying();
            if (carry != s_carry)
            {
                s_carry = carry;
                Log("camera: %s", carry ? "carrying Regina -- the view stays put (the stick moves it)" : "carry over -- following her again");
            }
            if (carry)
            {
                float sx = g_carryStick[0], sy = g_carryStick[1];
                if (GetTickCount() - g_carryStickTick > 200)
                    sx = sy = 0.0f;
                if (sx * sx + sy * sy > g_config.padDeadzone * g_config.padDeadzone)
                {
                    const float speed = 2500.0f / 30.0f;  // game units a build (her run is about that)
                    s_pivot[0] += (g_viewFwd[0] * sy + g_viewRight[0] * sx) * speed;
                    s_pivot[2] += (g_viewFwd[1] * sy + g_viewRight[1] * sx) * speed;
                }
            }
            else
            {
                const float dx = p[0] - s_pivot[0], dy = p[1] - s_pivot[1], dz = p[2] - s_pivot[2];
                const bool jump = dx * dx + dy * dy + dz * dz > 3000.0f * 3000.0f;
                const float smooth = g_firstPerson ? g_config.fpSmooth : g_config.chaseSmooth;
                if (!s_havePivot || jump || smooth <= 0.0f)
                {
                    memcpy(s_pivot, p, sizeof(s_pivot));
                    s_havePivot = true;
                }
                else
                {
                    const float a = 1.0f - expf(-(1.0f / 30.0f) / smooth);
                    s_pivot[0] += dx * a;
                    s_pivot[1] += dy * a;
                    s_pivot[2] += dz * a;
                }
            }
            const float* pv = s_pivot;

            const float sign = g_config.chaseFlip ? -1.0f : 1.0f;
            const float f0[3] = {sinf(g_chaseYaw) * sign, 0.0f, cosf(g_chaseYaw) * sign};
            const float target[3] = {pv[0], pv[1] + g_config.chaseLookHeight, pv[2]};
            // Wanted camera position, then pulled toward the aim point by k.
            const float cw[3] = {pv[0] - f0[0] * g_chaseDistWant, pv[1] + g_config.chaseHeight,
                                 pv[2] - f0[2] * g_chaseDistWant};
            float c[3] = {target[0] + (cw[0] - target[0]) * k, target[1] + (cw[1] - target[1]) * k,
                          target[2] + (cw[2] - target[2]) * k};
            if (windowMode)
            {
                // Her middle (the look point) in the middle of the window, window_depth behind its glass. The
                // recentred room's origin is this camera; the window's middle is (0, height offset - drop,
                // -distance) in it (window_view.cpp), so the camera is that far from her, level. Capture 7376:
                // the chase camera's own distance and height left her low in the window and in front of it.
                const float upm = VrUnitsPerMetre();
                const float dist = (g_config.windowDistance > 0.2f ? g_config.windowDistance : 0.2f) + g_windowDepth;
                const float up = VrHeightOffset() - g_config.windowDrop;
                c[0] = target[0] - f0[0] * dist * upm;
                c[1] = target[1] + up * upm;  // y down: her middle is "up" metres above the camera
                c[2] = target[2] - f0[2] * dist * upm;
                DCVR_LOG_FIRST(1, "camera: window view places her %.2f m behind the window (%.0f units/m)",
                               g_windowDepth, upm);
            }
            if (g_firstPerson)
            {
                // At her eyes, a little forward of the face, looking level along the
                // heading.
                c[0] = pv[0] + f0[0] * g_config.fpForward;
                c[1] = pv[1] + g_config.fpEyeHeight;
                c[2] = pv[2] + f0[2] * g_config.fpForward;
            }
            memcpy(g_chaseC, c, sizeof(c));
            // Comfort vignette (step 55): how fast the camera turns and travels.
            {
                static float s_prevC[3], s_prevYaw = 0.0f;
                static bool s_havePrev = false;
                float motion = 0.0f;
                if (s_havePrev && dt > 0.0f)
                {
                    float dyaw = g_chaseYaw - s_prevYaw;
                    while (dyaw > 3.14159265f)
                        dyaw -= 6.2831853f;
                    while (dyaw < -3.14159265f)
                        dyaw += 6.2831853f;
                    const float turn = fabsf(dyaw) / dt * 57.29578f;  // degrees a second
                    const float ddx = c[0] - s_prevC[0], ddz = c[2] - s_prevC[2];
                    const float speed = sqrtf(ddx * ddx + ddz * ddz) / dt;  // units a second
                    const float m1 = turn / 60.0f, m2 = speed > 300.0f ? (speed - 300.0f) / 1500.0f : 0.0f;
                    motion = m1 > m2 ? m1 : m2;
                    if (speed > 20000.0f)
                        motion = 0.0f;  // a jump (door, mode switch), not motion
                }
                memcpy(s_prevC, c, sizeof(s_prevC));
                s_prevYaw = g_chaseYaw;
                s_havePrev = true;
                ComfortSetMotion(motion);
            }
            memcpy(g_chaseAimW, target, sizeof(target));
            memcpy(g_chaseCamW, cw, sizeof(cw));
            g_chaseWorldValid = true;
            float fwd[3] = {target[0] - c[0], target[1] - c[1], target[2] - c[2]};
            if (g_firstPerson)
            {
                fwd[0] = f0[0];
                fwd[1] = 0.0f;
                fwd[2] = f0[2];
            }
            // Level camera (default): no pitch, so the virtual floor stays parallel to
            // the real one; look down with the head.
            if (g_config.chaseLevel || windowMode)
                fwd[1] = 0.0f;
            Normalize(fwd);
            const float down[3] = {0.0f, 1.0f, 0.0f};  // PS1 world: y down
            float right[3], d[3];
            Cross(down, fwd, right);
            Normalize(right);
            Cross(fwd, right, d);
            for (int j = 0; j < 3; ++j)
            {
                m[0][j] = right[j] * 4096.0f;
                m[1][j] = d[j] * 4096.0f;
                m[2][j] = fwd[j] * 4096.0f;
                g_chaseRows[0][j] = right[j];
                g_chaseRows[1][j] = d[j];
                g_chaseRows[2][j] = fwd[j];
            }
            // The root maps (room - target): T = M * (target - camera).
            const int16_t* tg = Target();
            const float rel[3] = {tg[0] - c[0], tg[1] - c[1], tg[2] - c[2]};
            for (int i = 0; i < 3; ++i)
                t[i] = (m[i][0] * rel[0] + m[i][1] * rel[1] + m[i][2] * rel[2]) / 4096.0f;
            return true;
        }

        LARGE_INTEGER g_buildStart = {};
        bool g_buildCut = false, g_buildCutscene = false;
        volatile DWORD g_idleSince = 0;  // step 146: first build of the current idle (0 = not idle)

        // Capture state report (step 53).
        void WriteState()
        {
            CaptureLine("=== mod state");
            CaptureLine("camera: head camera %d, chase %d, first person %d, room parts mode %d, modern movement %d",
                        g_enabled, g_chase, g_firstPerson, g_roomMode, g_config.modernMovement);
            CaptureLine("chase: yaw %.1f deg, distance wanted %.0f / now %.0f, last wall hit %.2f, cutscene now %d",
                        g_chaseYaw * 57.29578f, g_chaseDistWant, g_chaseDistNow, g_lastMinT, g_buildCutscene);
            CaptureLine("view on ground: forward (%.2f %.2f) right (%.2f %.2f)", g_viewFwd[0], g_viewFwd[1],
                        g_viewRight[0], g_viewRight[1]);
            uint8_t* g = Game();
            if (!g)
                return;
            const int16_t* r = (const int16_t*)(g + kRootOffset);
            const int16_t* tg = Target();
            CaptureLine("game root (live, may be overridden mid-build): R (%d %d %d | %d %d %d | %d %d %d) T shorts (%d %d "
                        "%u) target (%d %d %d)",
                        r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[0x1C], r[0x1D], (unsigned)(uint16_t)r[0x1E],
                        tg[0], tg[1], tg[2]);
            for (int i = 0; i < kEntityCount; ++i)
            {
                const uint8_t* e = g + kEntityBase + i * kEntityStride;
                if (!*(const uint32_t*)(e + 0x30))
                    continue;
                CaptureLine("entity %d flags=0x%X pos=(%d %d %d) short pos=(%d %d %d) yaw=%d", i,
                            *(const uint32_t*)(e + 0x30), *(const int32_t*)(e + 0x14), *(const int32_t*)(e + 0x18),
                            *(const int32_t*)(e + 0x1C), *(const int16_t*)(e + 0x20), *(const int16_t*)(e + 0x22),
                            *(const int16_t*)(e + 0x24), *(const int16_t*)(e + 0x2A));
            }
            char line[256];
            int len = 0;
            for (int i = 0; i < kPartCount; ++i)
            {
                const uint32_t f = *(const uint32_t*)(g + kPartBase + i * kPartStride + 0x30);
                if (!(f & 1))
                    continue;
                len += sprintf_s(line + len, sizeof(line) - len, " %d:%c%c%c", i, (f & 2) ? 'G' : '-',
                                 g_partSeen[i] ? 'M' : '-', g_partShownLast[i] ? 'L' : '-');
                if (len > 200)
                {
                    CaptureLine("room parts (G = game shows, M = remembered, L = shown last build):%s", line);
                    len = 0;
                }
            }
            if (len)
                CaptureLine("room parts (G = game shows, M = remembered, L = shown last build):%s", line);
        }

        extern "C" void __cdecl DcvrSceneDrawEnter()
        {
            QueryPerformanceCounter(&g_buildStart);
            DepthRecoverFrame();  // a new scene build: new depth generation
            g_root = nullptr;
            g_pendingActive = false;
            g_transOverride = false;
            if (!StereoVr())
                return;
            uint8_t* g = Game();
            if (!g)
                return;
            g_playerPending = (*(const uint32_t*)(g + kEntityBase + kPlayerSlot * kEntityStride + 0x30) & 2) != 0;
            GodResearchSceneBuild(g);  // [diag] god_research tests (2026-11-22)
            // The game's own camera this build (before any override): a change
            // means a camera cut (room memory) or, on consecutive builds, a moving
            // cutscene camera.
            const int16_t* gameR = (const int16_t*)(g + kRootOffset);
            static int16_t s_lastR[9];
            static bool s_haveR = false;
            const bool camChanged = s_haveR && memcmp(s_lastR, gameR, sizeof(s_lastR)) != 0;
            memcpy(s_lastR, gameR, sizeof(s_lastR));
            s_haveR = true;
            static int s_changedRun = 0;
            s_changedRun = camChanged ? s_changedRun + 1 : 0;
            // Camera-cut trace (step 62): for 20 builds after each cut (and 3 before),
            // the player's movement per build, whether movement input was held, and
            // room-part bit changes -- to see whether the game pauses her at a cut or
            // swaps the part list a build early / late.
            {
                static int s_traceLeft = 0, s_cutNo = 0;
                static int32_t s_prevPos[3];
                static uint64_t s_prevShown = 0;
                static bool s_havePrev = false;
                const uint8_t* pl = g + kEntityBase + kPlayerSlot * kEntityStride;
                const int32_t pos[3] = {*(const int32_t*)(pl + 0x14), *(const int32_t*)(pl + 0x18),
                                        *(const int32_t*)(pl + 0x1C)};
                uint64_t shown = 0;
                for (int i = 0; i < kPartCount; ++i)
                    if ((*(const uint32_t*)(g + kPartBase + i * kPartStride + 0x30) & 3) == 3)
                        shown |= 1ull << i;
                if (camChanged && s_cutNo < 12)
                {
                    ++s_cutNo;
                    s_traceLeft = 20;
                }
                if (s_traceLeft > 0 && s_havePrev)
                {
                    const float dx = (float)(pos[0] - s_prevPos[0]), dz = (float)(pos[2] - s_prevPos[2]);
                    const bool input = GetTickCount() - (DWORD)VrInputLastMoveTick() < 100;
                    Log("cut %d trace %2d: player moved %4.0f%s%s, parts shown +0x%llX -0x%llX, chase %d", s_cutNo,
                        20 - s_traceLeft, sqrtf(dx * dx + dz * dz), input ? " (input held)" : "",
                        camChanged ? " CUT" : "", shown & ~s_prevShown, s_prevShown & ~shown, g_chase ? 1 : 0);
                    --s_traceLeft;
                }
                memcpy(s_prevPos, pos, sizeof(pos));
                s_prevShown = shown;
                s_havePrev = true;
            }
            RoomMemoryEnter(g, camChanged);
            // Cutscenes (steps 47, 79): fixed gameplay cameras hold still between cuts;
            // a camera that keeps moving is a cutscene / scripted shot. Some gameplay
            // cameras pan to follow the player (main hallway, step 52), so it only counts
            // while the player is not moving her: the camera moved for 0.7 s with no
            // movement input for 1.5 s. Gameplay cameras cut when she crosses into their
            // zone, so a cut with her standing still, outside a room change, is scripted
            // too. Either holds until she moves under the stick: a timer handed a still
            // shot of a cutscene back to the head (burst 2828).
            static bool s_cutscene = false;
            static DWORD s_movingSince = 0;
            static int s_stillBuilds = 0;
            static int32_t s_lastPos[3];
            static int16_t s_lastYaw = 0;
            static bool s_doorScene = false;
            static DWORD s_roomSeen = 0;
            const DWORD nowTick = GetTickCount();
            const uint8_t* player = g + kEntityBase + kPlayerSlot * kEntityStride;
            const int32_t* playerPos = (const int32_t*)(player + 0x14);
            const int16_t playerYaw = *(const int16_t*)(player + 0x2A);
            const bool playerMoved = memcmp(s_lastPos, playerPos, sizeof(s_lastPos)) != 0 || playerYaw != s_lastYaw;
            memcpy(s_lastPos, playerPos, sizeof(s_lastPos));
            s_lastYaw = playerYaw;
            s_stillBuilds = playerMoved ? 0 : s_stillBuilds + 1;
            if (s_changedRun >= 2 && !s_movingSince)
                s_movingSince = nowTick;
            else if (s_changedRun == 0)
                s_movingSince = 0;
            const DWORD sinceInput = nowTick - (DWORD)VrInputLastMoveTick();
            if (s_movingSince && nowTick - s_movingSince >= 700 && sinceInput > 1500)
                s_cutscene = true;
            if (camChanged && s_stillBuilds >= 8 && nowTick - g_newRoomTick > 3000)
                s_cutscene = true;
            if (playerMoved && sinceInput < 200 && (!s_doorScene || nowTick - g_newRoomTick > 500))
            {
                s_cutscene = false;
                s_doorScene = false;
            }
            // The door between rooms is a small 3D room of its own, one or two parts, shot
            // by the game's camera. Whatever the settings that camera is used, and the
            // view is recentred to face it: it and its 2D caption sit where the recentred
            // room's forward is, and everything else is black (burst 10717). The next
            // room starts from the way she faces.
            if (g_newRoomTick != s_roomSeen)
            {
                s_roomSeen = g_newRoomTick;
                const bool door = g_roomPartCount > 0 && g_roomPartCount <= 2;
                if (door && !s_doorScene)
                {
                    VrRecenterSoon();
                    g_chaseYawReset = true;
                    Log("camera: door scene (%d room parts): game camera, view recentred", g_roomPartCount);
                }
                else if (!door && s_doorScene)
                {
                    s_cutscene = false;
                    g_chaseYawReset = true;
                }
                s_doorScene = door;
                if (door)
                    s_cutscene = true;
            }
            // Scripts park her far outside the room while a scene plays without her, and a
            // view that followed her went with her (burst 4336).
            const bool parked = abs(playerPos[0]) >= 28000 && abs(playerPos[2]) >= 28000;
            if (parked)
                s_cutscene = true;
            // Step 134 ([vr] cutscene_detect = 1): the game's own flag. The step 133 log showed G+0x3C bit
            // 0x1000 set from the first build of both cutscenes to their last (60.1-79.7 s, 115.6-126.9 s) and
            // never in play, at doors, aiming or an inspection close-up. So it decides, with the door scenes
            // and a parked player kept; the guessing above (camera moving with no input, a cut while she
            // stood still) is not used: it took the return from an inspection close-up for a cutscene and
            // held it until she moved (12583), and saw every end late.
            const bool gameCutscene = (*(const uint32_t*)(g + 0x3C) & 0x1000) != 0;
            if (g_config.cutsceneDetect == 1)
                s_cutscene = gameCutscene || s_doorScene || parked;
            const bool inCutscene = s_cutscene;
            // Step 133 ([diag] cutscene_signals): the game's own candidates for "a cutscene is playing",
            // logged on any change beside this guess, to pick the one(s) to replace it with. State G+0x28,
            // G+0x3C, flags G+0x40 (bit 3: camera under script), camera mode G+0x124 (R+0x70, 0 = zone
            // camera), the letterbox bars, the event-script slots' busy byte (0x6B68E0 + n*0xB0 + 5).
            if (g_config.cutsceneSignals && g_game.knownBuild)
            {
                static uint32_t s_sig[6] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
                static int s_sigLines = 0;
                uint32_t slots = 0;
                for (int n = 0; n < 16; ++n)
                    if (((const uint8_t*)0x6B68E0)[n * 0xB0 + 5])
                        slots |= 1u << n;
                const uint32_t sig[6] = {*(const uint16_t*)(g + 0x28), *(const uint32_t*)(g + 0x3C),
                                         *(const uint32_t*)(g + 0x40), g[0x124], StereoLetterboxRecent() ? 1u : 0u,
                                         slots};
                static bool s_sigGuess = false;
                bool changed = inCutscene != s_sigGuess;  // G+0x3C is shown, not a trigger: it may be a counter
                for (int k = 0; k < 6; ++k)
                    changed = changed || (k != 1 && sig[k] != s_sig[k]);
                if (changed && s_sigLines < 1500)
                {
                    ++s_sigLines;
                    Log("cutscene signals: state %u  g3C %08X  flags40 %08X (bit3 %u)  cam mode %u  letterbox %u  "
                        "scripts %04X  | guess %s%s%s  input %ums ago",
                        sig[0], sig[1], sig[2], (sig[2] >> 3) & 1, sig[3], sig[4], sig[5],
                        inCutscene ? "CUTSCENE" : "play", s_doorScene ? " door" : "", parked ? " parked" : "",
                        (unsigned)sinceInput);
                    memcpy(s_sig, sig, sizeof(sig));
                    s_sigGuess = inCutscene;
                }
            }
            static bool s_wasCutscene = false;
            if (inCutscene != s_wasCutscene && g_chase)
                Log("camera: %s (cutscene view: %s)", inCutscene ? "cutscene" : "player has control",
                    g_config.chaseAutoCutscene ? "original" : "current");
            s_wasCutscene = inCutscene;
            g_buildCut = camChanged;
            g_buildCutscene = inCutscene;
            g_viewCutscene = inCutscene;
            {
                // Step 146: idle for the look-at.
                const bool idle = !inCutscene && !playerMoved && sinceInput > 300 && player[0x3C] == 1 &&
                                  player[0x3D] == 0 && (*(const uint32_t*)(g + 0x40) & 0x800) == 0 &&
                                  (*(const uint32_t*)(player + 0x30) & 2) != 0;
                if (!idle && g_idleSince)
                    DCVR_LOG_FIRST(30, "look-at: idle ended after %u ms (cutscene %d, moved %d, input %u ms ago, state %02X%02X, "
                                       "aiming %d)", (unsigned)(nowTick - g_idleSince), inCutscene, playerMoved,
                                   (unsigned)sinceInput, player[0x3D], player[0x3C], (*(const uint32_t*)(g + 0x40) & 0x800) != 0);
                if (!idle)
                    g_idleSince = 0;
                else if (!g_idleSince)
                    g_idleSince = nowTick ? nowTick : 1;
            }
            {
                // The problem detector's room key (step 123): the set of existing parts.
                unsigned long long exist = 0;
                for (int i = 0; i < kPartCount; ++i)
                    if (*(const uint32_t*)(g + kPartBase + i * kPartStride + 0x30) & 1)
                        exist |= 1ull << i;
                ProblemsSceneBuild(exist, PopCount64(exist), (const int*)playerPos, camChanged && s_changedRun == 1,
                                   inCutscene);
            }
            QuickSaveOnScene(g, !inCutscene && !s_doorScene);
            TourOnScene(g, !inCutscene && !s_doorScene);
            AmmoFinderOnScene(g, !inCutscene && !s_doorScene);
            AmmoWristOnScene(g, !inCutscene && !s_doorScene);
            HealthWristOnScene(g, !inCutscene && !s_doorScene);
            StruggleOnScene(g, !inCutscene && !s_doorScene);  // step 171
            StateWatchOnScene(g, !inCutscene && !s_doorScene);
            {
                // Step 136: a dinosaur has her -- Regina's +0x3C byte 5 (state watch: 0x0C05 while one held and
                // shook her, capture 6415; 0x0905 / 0A05 / 0B05 in three other attacks). First person shows
                // nothing of it, so the view goes to third person until 0.7 s after it lets go, then back.
                static bool s_grabView = false;
                static DWORD s_grabSeen = 0;
                const DWORD nowG = GetTickCount();
                const uint8_t* pl = g + kEntityBase + kPlayerSlot * kEntityStride;
                const bool held = *(const uint32_t*)(pl + 0x30) && pl[0x3C] == 5 && !inCutscene;
                if (held)
                    s_grabSeen = nowG;
                if (held && !s_grabView && g_firstPerson && g_chase && g_config.fpGrabThird)
                {
                    s_grabView = true;
                    Log("camera: a dinosaur has her (state %04X) -- third person until it lets go", *(const uint16_t*)(pl + 0x3C));
                    StateWatchEvent("grabbed (state %04X): third person", *(const uint16_t*)(pl + 0x3C));
                    HeadCameraSetFirstPerson(false);
                }
                else if (s_grabView && !held && nowG - s_grabSeen > 700)
                {
                    s_grabView = false;
                    if (g_chase && !g_firstPerson)
                    {
                        Log("camera: let go -- back to first person");
                        StateWatchEvent("let go: first person");
                        HeadCameraSetFirstPerson(true);
                    }
                }
                else if (s_grabView && (!g_chase || g_firstPerson))
                    s_grabView = false;  // the mode was changed by hand meanwhile
            }
            {
                // The game's own room (step 125): G+0x9AB1 stage, +0x9AB0 room in it; +0x9AEC/D the resume room.
                static uint16_t s_gameRoom = 0xFFFF;
                const uint16_t room = *(const uint16_t*)(g + 0x9AB0), resume = *(const uint16_t*)(g + 0x9AEC);
                if (room != s_gameRoom)
                {
                    s_gameRoom = room;
                    // The block's stored checksum (+0x9AA8) names the save last loaded or written (step 126).
                    Log("game room: stage %u room %u (resume room: stage %u room %u), player at (%d, %d, %d); "
                        "save block sum %X, play time %u s",
                        room >> 8, room & 0xFF, resume >> 8, resume & 0xFF, playerPos[0], playerPos[1], playerPos[2],
                        *(const uint32_t*)(g + 0x9AA8), *(const uint32_t*)(g + 0x9AB4) / 60);
                }
            }
            SetViewFromRows(gameR);  // replaced below when the head / chase camera override it
            if (!g_enabled)
            {
                const int16_t* ts0 = (const int16_t*)(g + kRootOffset + 0x38);
                const float t0[3] = {(float)ts0[0], (float)ts0[1], (float)(uint16_t)ts0[2]};
                StoreFeet(g, gameR, t0);
                return;
            }
            uint8_t* r = g + kRootOffset;
            memcpy(g_saved, r, sizeof(g_saved));
            g_root = r;

            int16_t* m = (int16_t*)r;
            int16_t* ts = (int16_t*)(r + 0x38);
            {
                // Step 173: the game's own camera, before the head / chase camera replace it (culling.cpp).
                const float gt[3] = {(float)ts[0], (float)ts[1], (float)(uint16_t)ts[2]};
                CullingSetGameCamera(m, gt);
            }
            static DWORD s_lastLog = 0;
            if (GetTickCount() - s_lastLog >= 1000)
            {
                s_lastLog = GetTickCount();
                LogState(g, m, ts);
            }

            // Base camera: the chase camera, or the game's own.
            float base[3][3], bt[3];
            g_chaseWorldValid = false;
            ComfortSetMotion(0.0f);  // set again by the chase camera when it moves the view
            const bool gameView = (inCutscene && g_config.chaseAutoCutscene) || s_doorScene || parked;  // the menu's Cutscene view
            g_ownView = g_chase && !gameView;
            if (!(g_chase && !gameView && ChaseCamera(g, base, bt)))
            {
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        base[i][j] = m[i * 3 + j];
                bt[0] = (float)ts[0];
                bt[1] = (float)ts[1];
                bt[2] = (float)(uint16_t)ts[2];
            }

            // Head on top: R' = A * base (4096 = 1.0); T' = A * T + At.
            float a[3][3], at[3];
            VrHeadCameraBegin(a, at);
            // Step 73: the game camera sits cull_pull_back units behind the head. The
            // GTE drops a polygon with a vertex behind (or within 16 cm of) its camera
            // (FLAG bit 31; GOG's float projection skips such vertices), so floor
            // tiles under and just behind the head vanished in big squares. Moved
            // back, they are in front of it; the eyes undo the shift
            // (HeadCameraPullBack) and clip at their own near plane.
            g_pullPending = g_config.cullPullBack > 0.0f ? g_config.cullPullBack : 0.0f;
            at[2] += g_pullPending;
            g_chaseLive = g_chaseWorldValid;
            if (g_chaseLive)
            {
                for (int i = 0; i < 3; ++i)
                {
                    for (int j = 0; j < 3; ++j)
                        g_chaseRf[i][j] = a[i][0] * base[0][j] + a[i][1] * base[1][j] + a[i][2] * base[2][j];
                    g_chaseAt[i] = at[i];
                }
                memcpy(g_tgEnter, Target(), sizeof(g_tgEnter));
                memcpy(g_tgAtLoad, g_tgEnter, sizeof(g_tgAtLoad));
            }
            float tn[3];
            for (int i = 0; i < 3; ++i)
            {
                for (int j = 0; j < 3; ++j)
                    m[i * 3 + j] = Clamp16(a[i][0] * base[0][j] + a[i][1] * base[1][j] + a[i][2] * base[2][j]);
                tn[i] = a[i][0] * bt[0] + a[i][1] * bt[1] + a[i][2] * bt[2] + at[i];
                g_trans[i] = (int32_t)lrintf(tn[i]);
            }
            ts[0] = Clamp16(tn[0]);
            ts[1] = Clamp16(tn[1]);
            ts[2] = (int16_t)(uint16_t)(tn[2] < 0.0f ? 0 : (tn[2] > 65535.0f ? 65535 : (int)lrintf(tn[2])));
            g_transOverride = true;
            CullingSetHeadZ(g_pullPending);
            g_pendingActive = true;
            SetViewFromRows(m);
            {
                float tf[3];
                for (int i = 0; i < 3; ++i)
                    tf[i] = (float)g_trans[i];
                StoreFeet(g, m, tf);
            }
            // First person: the player's own body is not drawn this build (visible
            // bit cleared for the scene draw only, restored on leave), or drawn with
            // only some of its bones (step 78).
            g_laserPending.valid = false;
            if (g_firstPerson && g_chaseWorldValid)
            {
                float hp[3], hr[3][3];
                if (g_config.fpTrackHands && VrHeadCameraHand(VrGunHand(), hp, hr))
                {
                    const float pitch = g_config.fpGunPitch * (3.14159265f / 180.0f), cp = cosf(pitch), sp = sinf(pitch);
                    float f[3];
                    for (int i = 0; i < 3; ++i)
                        f[i] = hr[i][2] * cp + hr[i][1] * sp;
                    // Forward in the view back to the world: R' transposed.
                    const float wx = m[0] * f[0] + m[3] * f[1] + m[6] * f[2];
                    const float wz = m[2] * f[0] + m[5] * f[1] + m[8] * f[2];
                    const float wl = sqrtf(wx * wx + wz * wz);
                    if (wl > 100.0f)  // not pointing straight up or down
                    {
                        g_aimFwd[0] = wx / wl;
                        g_aimFwd[1] = wz / wl;
                        g_aimTick = GetTickCount();
                    }
                    hp[2] += g_pullPending;
                    for (int i = 0; i < 3; ++i)
                    {
                        g_laserPending.s[i] = hp[i] + f[i] * kLaserStart;
                        g_laserPending.e[i] = g_laserPending.s[i] + f[i] * kLaserUnits;
                    }
                    g_laserPending.valid = true;
                }
                uint8_t* pe = g + kEntityBase + kPlayerSlot * kEntityStride;
                uint32_t* fl = (uint32_t*)(pe + 0x30);
                if (!g_config.fpBody)
                {
                    if (*fl & 2)
                    {
                        *fl &= ~2u;
                        g_hiddenFlags = fl;
                    }
                }
                else
                {
                    CullingSetBody(pe, g_config.fpBody);
                    DepthRecoverSetMinSz((int32_t)(g_pullPending + 900.0f));
                    if (g_config.fpTrackHands)
                        HandsBeginBuild(m, g_pullPending, g_viewFwd[0], g_viewFwd[1]);
                }
            }
            else if (BodyModelOn() || (g_config.customModels && g_config.gunModel) || g_config.bodySoft)
                CullingSetBody(g + kEntityBase + kPlayerSlot * kEntityStride, 3);  // every other view: only for the models
            BodySetView(m, g_trans, g_pullPending);
            CreatureSetView(m);
            // God hands (step 151): Diorama view, third person, the mod's own camera.
            g_chaseRowsOk = g_chaseLive && !g_firstPerson && !gameView;
            GodHandsSceneBuild(g, g_chaseRowsOk && g_config.diorama && !inCutscene && !s_doorScene);
            DCVR_LOG_FIRST(1, "head camera: first frame rendered from the head (root at %p)", r);

            // The wall-test line in render space: q = R' (w - target) / 4096 + T'.
            CollideLine line = {};
            if (g_chaseWorldValid && g_config.chaseCollide)
            {
                const int16_t* tg = Target();
                const float* w[2] = {g_chaseAimW, g_chaseCamW};
                float* out[2] = {line.s, line.e};
                for (int n = 0; n < 2; ++n)
                {
                    const float rel[3] = {w[n][0] - tg[0], w[n][1] - tg[1], w[n][2] - tg[2]};
                    for (int i = 0; i < 3; ++i)
                        out[n][i] = (m[i * 3] * rel[0] + m[i * 3 + 1] * rel[1] + m[i * 3 + 2] * rel[2]) / 4096.0f +
                                    tn[i];
                }
                line.valid = true;
            }
            g_linePending = line;
        }

        extern "C" void __cdecl DcvrSceneDrawLeave()
        {
            if (g_buildStart.QuadPart)
            {
                LARGE_INTEGER end, freq;
                QueryPerformanceCounter(&end);
                QueryPerformanceFrequency(&freq);
                DiagSceneBuild((float)((end.QuadPart - g_buildStart.QuadPart) * 1000.0 / freq.QuadPart), g_buildCut,
                               g_buildCutscene);
                g_buildStart.QuadPart = 0;
            }
            if (g_hiddenFlags)
            {
                *g_hiddenFlags |= 2u;
                g_hiddenFlags = nullptr;
            }
            HandsEndBuild();
            BodyGameSoftRestore();
            CreatureBuildDone();
            CullingSetBody(nullptr, 0);
            DepthRecoverSetMinSz(0);
            if (g_chaseLive && g_root)
            {
                ++g_tgBuilds;
                const int before = TargetDelta(g_tgEnter, g_tgAtLoad);
                const int after = TargetDelta(g_tgAtLoad, Target());
                if (before)
                    ++g_tgMovedBeforeLoad;
                if (after)
                    ++g_tgMovedAfterLoad;
                if (before > g_tgMaxBefore)
                    g_tgMaxBefore = before;
                if (after > g_tgMaxAfter)
                    g_tgMaxAfter = after;
                static DWORD s_last = 0;
                if (GetTickCount() - s_last >= 2000)
                {
                    s_last = GetTickCount();
                    DCVR_LOG_FIRST(30, "camera: target moved after build start in %u of %u builds (max %d), after root "
                                   "load in %u (max %d)",
                                   g_tgMovedBeforeLoad, g_tgBuilds, g_tgMaxBefore, g_tgMovedAfterLoad, g_tgMaxAfter);
                    g_tgBuilds = g_tgMovedBeforeLoad = g_tgMovedAfterLoad = 0;
                    g_tgMaxBefore = g_tgMaxAfter = 0;
                }
            }
            g_chaseLive = false;
            RoomMemoryLeave();
            g_transOverride = false;
            CullingSetHeadZ(0.0f);
            if (g_root)
                memcpy(g_root, g_saved, sizeof(g_saved));
            g_root = nullptr;
        }

        typedef void(__cdecl* SetTransFn)(void*);

        void __cdecl SetTransHook(void* coord)
        {
            if (g_transOverride && coord == g_root && g_chaseLive)
            {
                // T' = R'(target now - C) / 4096 + At.
                const int16_t* tg = Target();
                memcpy(g_tgAtLoad, tg, sizeof(g_tgAtLoad));
                const float rel[3] = {tg[0] - g_chaseC[0], tg[1] - g_chaseC[1], tg[2] - g_chaseC[2]};
                for (int i = 0; i < 3; ++i)
                    g_trans[i] = (int32_t)lrintf(
                        (g_chaseRf[i][0] * rel[0] + g_chaseRf[i][1] * rel[1] + g_chaseRf[i][2] * rel[2]) / 4096.0f +
                        g_chaseAt[i]);
            }
            if (g_transOverride && coord == g_root)
            {
                int32_t* t = (int32_t*)((uint8_t*)coord + 0x14);
                t[0] = g_trans[0];
                t[1] = g_trans[1];
                t[2] = g_trans[2];
            }
            ((SetTransFn)kSetTransMatrix)(coord);
        }

        __declspec(naked) void SceneDrawHook()
        {
            __asm {
                pushad
                call DcvrSceneDrawEnter
                popad
                call dword ptr [g_tramp]
                pushad
                call DcvrSceneDrawLeave
                popad
                ret
            }
        }
    }

    void HeadCameraInstall()
    {
        if (g_tramp || !g_game.knownBuild)
            return;
        static const uint8_t kExpect[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x50};
        static const uint8_t kCallExpect[5] = {0xE8, 0x35, 0x76, 0x1A, 0x00};  // call 0x5F3FD0
        if (memcmp((const void*)kSceneDraw, kExpect, 6) != 0 ||
            memcmp((const void*)kSetTransCall, kCallExpect, 5) != 0)
        {
            Log("head camera: signature mismatch at 0x%08X / 0x%08X, not installed", (unsigned)kSceneDraw,
                (unsigned)kSetTransCall);
            return;
        }
        g_tramp = (uint8_t*)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!g_tramp)
            return;
        memcpy(g_tramp, (const void*)kSceneDraw, 6);
        g_tramp[6] = 0xE9;
        *(int32_t*)(g_tramp + 7) = (int32_t)((kSceneDraw + 6) - ((uintptr_t)g_tramp + 11));
        DWORD old;
        VirtualProtect((void*)kSceneDraw, 6, PAGE_EXECUTE_READWRITE, &old);
        uint8_t* p = (uint8_t*)kSceneDraw;
        p[0] = 0xE9;
        *(int32_t*)(p + 1) = (int32_t)((uintptr_t)&SceneDrawHook - (kSceneDraw + 5));
        p[5] = 0x90;
        VirtualProtect((void*)kSceneDraw, 6, old, &old);

        VirtualProtect((void*)kSetTransCall, 5, PAGE_EXECUTE_READWRITE, &old);
        *(int32_t*)(kSetTransCall + 1) = (int32_t)((uintptr_t)&SetTransHook - (kSetTransCall + 5));
        VirtualProtect((void*)kSetTransCall, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
        Log("head camera: scene draw 0x%08X and SetTransMatrix call 0x%08X hooked", (unsigned)kSceneDraw,
            (unsigned)kSetTransCall);
        CaptureSetStateWriter(&WriteState);
    }

    void HeadCameraCycleRoomParts()
    {
        g_roomMode = (g_roomMode + 1) % 4;
        CullingSetRoomParts(g_roomMode == 2);
        memset(g_partSeen, 0, sizeof(g_partSeen));
        memset(g_partGone, 0, sizeof(g_partGone));
        g_partExistMask = 0;
        Log("room parts: %s", g_roomMode == 0   ? "game's per-camera list"
                              : g_roomMode == 1 ? "room memory (parts shown from any camera in this room)"
                              : g_roomMode == 2 ? "all parts (experiment)"
                                                : "whole room (all but what the game hides in play)");
    }

    void HeadCameraSetRoomMode(int mode)
    {
        g_roomMode = mode < 0 || mode > 3 ? 3 : mode;
        CullingSetRoomParts(g_roomMode == 2);
        Log("room parts: mode %d at start", g_roomMode);
    }

    void HeadCameraSetEnabled(bool on)
    {
        g_enabled = on;
        if (!on)
            g_frameActive = false;
        Log("head camera: %s", on ? "ON (the game renders from the headset)" : "off (fixed game camera)");
    }

    bool HeadCameraEnabled()
    {
        return g_enabled;
    }

    void HeadCameraCycleMode()
    {
        // fixed (game camera, from the head) -> third person -> first person -> fixed
        if (!g_chase)
            HeadCameraSetChase(true);
        else if (!g_firstPerson)
            HeadCameraSetFirstPerson(true);
        else
            HeadCameraSetChase(false);
        Log("camera: mode %s", !g_chase ? "fixed (game cameras)" : (g_firstPerson ? "first person" : "third person"));
        StateWatchEvent("view mode %s", !g_chase ? "fixed" : (g_firstPerson ? "first person" : "third person"));
    }

    void HeadCameraSetFirstPerson(bool on)
    {
        if (on && g_config.diorama)
        {
            // Step 166: Diorama works in third person or fixed only; first person turns it off.
            g_config.diorama = 0;
            Log("camera: first person -- Diorama view off");
        }
        g_firstPerson = on;
        StateWatchEvent("first person %s", on ? "on" : "off");
        Log("camera: first person %s (eye height %.0f, forward %.0f, body %s)", on ? "ON" : "off",
            g_config.fpEyeHeight, g_config.fpForward, g_config.fpBody == 0 ? "hidden" : (g_config.fpBody == 1 ? "shown" : "hands only"));
        if (on && !g_chase)
            HeadCameraSetChase(true);
        else if (!on && g_chase)
            g_chaseYawReset = true;
    }

    bool HeadCameraFirstPerson()
    {
        return g_firstPerson;
    }

    void HeadCameraSetModern(bool on)
    {
        (g_chase ? g_config.modernChase : g_config.modernFixed) = on ? 1 : 0;
        g_config.modernMovement = on ? 1 : 0;
        Log("controls: %s movement (%s cameras)", on ? "modern (camera-relative)" : "tank", g_chase ? "chase" : "fixed");
    }

    void HeadCameraSetChase(bool on)
    {
        g_chase = on;
        g_chaseYawReset = true;
        g_config.modernMovement = on ? g_config.modernChase : g_config.modernFixed;
        if (!on)
            g_firstPerson = false;
        g_logCount = 0;  // log the camera and entities again
        Log("camera: chase camera %s (entity %d, distance %.0f, height %.0f, look height %.0f, flip %d, follow turn "
            "%.2f, stick turn %s)",
            on ? "ON" : "off", g_config.chaseEntity, g_config.chaseDistance, g_config.chaseHeight,
            g_config.chaseLookHeight, g_config.chaseFlip, g_config.chaseFollowTurn,
            g_config.chaseTurnMode == 1 ? "snap" : "smooth");
        if (on && !g_enabled)
            HeadCameraSetEnabled(true);
    }

    bool HeadCameraChase()
    {
        return g_chase;
    }

    void HeadCameraRecentred()
    {
        g_chaseYawReset = true;
    }

    bool HeadCameraRootNow(int16_t rows[9], int32_t t[3])
    {
        if (!g_transOverride || !g_root)
            return false;
        memcpy(rows, g_root, 9 * sizeof(int16_t));
        memcpy(t, g_trans, 3 * sizeof(int32_t));
        return true;
    }

    bool HeadCameraFrameActive()
    {
        return g_frameActive;
    }

    bool HeadCameraPlayerInScene()
    {
        return g_playerFrame;
    }

    unsigned HeadCameraIdleMs()
    {
        const DWORD since = g_idleSince;
        return since ? (unsigned)(GetTickCount() - since) + 1u : 0u;
    }

    int HeadCameraBuildsAtLatch()
    {
        return g_buildsAtLatch;
    }

    bool HeadCameraRoomToWorld(const float room[3], float world[3])
    {
        // The recentred room's origin is the base camera (the head is put on top of it), its axes the camera's
        // with y and z flipped, metres: camera space p = (x, -y, -z) * upm; world = camera + rows^T p.
        if (!g_chaseRowsOk)
            return false;
        const float upm = VrUnitsPerMetre();
        const float p[3] = {room[0] * upm, -room[1] * upm, -room[2] * upm};
        for (int a = 0; a < 3; ++a)
            world[a] = g_chaseC[a] + g_chaseRows[0][a] * p[0] + g_chaseRows[1][a] * p[1] + g_chaseRows[2][a] * p[2];
        return _finite(world[0] + world[1] + world[2]) != 0;
    }

    float HeadCameraPullBack()
    {
        return g_frameActive ? g_pullUsed : 0.0f;
    }

    // The nearest of a draw's triangles on a line, as a fraction of it, past tMin.
    static float LineHit(const CollideLine& line, float tMin, float best, const GteView& view, unsigned triangles,
                         const void* verts, unsigned stride)
    {
        const float* s = line.s;
        const float dir[3] = {line.e[0] - s[0], line.e[1] - s[1], line.e[2] - s[2]};
        const uint8_t* base = (const uint8_t*)verts;
        for (unsigned t = 0; t < triangles; ++t)
        {
            float v[3][3];
            bool ok = true;
            for (int k = 0; k < 3 && ok; ++k)
            {
                const float* f = (const float*)(base + (t * 3 + k) * stride);
                if (!HasDepth(f[3]))
                    ok = false;
                else
                    Unproject(view, f[0], f[1], f[3], v[k]);
            }
            if (!ok)
                continue;
            // Moller-Trumbore, both faces.
            const float e1[3] = {v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2]};
            const float e2[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]};
            const float pv[3] = {dir[1] * e2[2] - dir[2] * e2[1], dir[2] * e2[0] - dir[0] * e2[2],
                                 dir[0] * e2[1] - dir[1] * e2[0]};
            const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
            if (fabsf(det) < 1e-6f)
                continue;
            const float inv = 1.0f / det;
            const float tv[3] = {s[0] - v[0][0], s[1] - v[0][1], s[2] - v[0][2]};
            const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
            if (u < 0.0f || u > 1.0f)
                continue;
            const float qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2],
                                 tv[0] * e1[1] - tv[1] * e1[0]};
            const float w = (dir[0] * qv[0] + dir[1] * qv[1] + dir[2] * qv[2]) * inv;
            if (w < 0.0f || u + w > 1.0f)
                continue;
            const float hit = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
            if (hit > tMin && hit < best)
                best = hit;
        }
        return best;
    }

    void HeadCameraTestDraw(const GteView& view, unsigned triangles, const void* verts, unsigned stride, bool solid)
    {
        if (!g_frameActive)
            return;
        if (g_lineUsed.valid)
        {
            const float* s = g_lineUsed.s;
            const float dir[3] = {g_lineUsed.e[0] - s[0], g_lineUsed.e[1] - s[1], g_lineUsed.e[2] - s[2]};
            const float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            // Hits closer to the character than this belong to her, her shadow or
            // what she stands on.
            if (len >= 1.0f)
                g_hitMinT = LineHit(g_lineUsed, g_config.chaseIgnoreNear / len, g_hitMinT, view, triangles, verts, stride);
        }
        if (g_laserUsed.valid && solid && HeadCameraLaserOn())
            g_laserMinT = LineHit(g_laserUsed, 0.0f, g_laserMinT, view, triangles, verts, stride);
    }

    // Step 184: aiming = the game's busy flag AND her aim step (+0x3E word 0x100..0x1FF), any gun.
    bool HeadCameraAimingNow()
    {
        uint8_t* g = g_game.knownBuild ? Game() : nullptr;
        if (!g)
            return false;
        const uint8_t* pe = g + kEntityBase + kPlayerSlot * kEntityStride;
        // Step 188 (captures 1135 / 1374, state watch: turning while aiming, +0x3E went 105 > 107 > 106 > 0007 with her
        // state still 0x0601): the aim step drops out of 0x1xx mid-turn, modern movement cut in and the turn restarted
        // (a rapid step sound, no turn). Her state +0x3C 1 / +0x3D 6 is aiming throughout, any gun.
        if (pe[0x3C] == 1 && pe[0x3D] == 6)
            return true;
        if (!(*(const uint32_t*)(g + 0x40) & 0x800))
            return false;
        uint16_t step;
        memcpy(&step, pe + 0x3E, 2);
        return (step & 0xFF00) == 0x100;
    }

    // Step 184, first person while aiming: which way the game should turn her to face the view (-1 left, +1 right,
    // 0 within 10 degrees). Her yaw grows turning right (the modern movement's stick right = view right).
    int HeadCameraAimTurnToView()
    {
        uint8_t* g = g_game.knownBuild ? Game() : nullptr;
        if (!g)
            return 0;
        const float want = atan2f(g_viewFwd[0], g_viewFwd[1]);
        const float now = *(const int16_t*)(g + kEntityBase + kPlayerSlot * kEntityStride + 0x2A) * (6.2831853f / 4096.0f);
        float d = want - now;
        while (d > 3.14159265f)
            d -= 6.2831853f;
        while (d < -3.14159265f)
            d += 6.2831853f;
        // Step 185 (user: a rapid stepping sound turning in first person, smooth in third): the turn stopped at
        // 10 degrees and small head movements restarted it, a new step each time. Hysteresis: start beyond 10
        // degrees, keep turning (the same way) until within 2.
        const float d2r = 3.14159265f / 180.0f;
        static int s_turning = 0;
        if (s_turning && (d * s_turning < 2.0f * d2r))
            s_turning = 0;
        if (!s_turning && (d > 10.0f * d2r || d < -10.0f * d2r))
            s_turning = d > 0.0f ? 1 : -1;
        return s_turning;
    }

    bool HeadCameraGameAiming()
    {
        const uint8_t* g = g_game.knownBuild ? Game() : nullptr;
        return g && (*(const uint32_t*)(g + 0x40) & 0x800) != 0;
    }

    bool HeadCameraLaserOn()
    {
        return g_firstPerson && g_config.fpTrackHands && g_laserUsed.valid && !StereoUiVisible() &&
               (g_config.fpLaser == 2 || (g_config.fpLaser == 1 && VrInputAiming()));
    }

    float HeadCameraLaserHit()
    {
        return g_laserLastT;
    }

    bool HeadCameraFloorRhw(const GteView& view, float cx, float cy, float sx, float sy, float* rhw)
    {
        if (!view.valid || g_feetUsed.count <= 0)
            return false;
        // The character whose feet are nearest the shadow's centre on screen.
        int best = -1;
        float bestD = 1e30f;
        for (int i = 0; i < g_feetUsed.count; ++i)
        {
            float x, y, r;
            if (!Project(view, g_feetUsed.p[i], &x, &y, &r))
                continue;
            const float d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
            if (d < bestD)
            {
                bestD = d;
                best = i;
            }
        }
        if (best < 0)
            return false;
        // Ray through (sx, sy) meets the floor plane through her feet.
        const float* p = g_feetUsed.p[best];
        const float* n = g_feetUsed.up;
        float d[3];
        Unproject(view, sx, sy, kRhwNumerator, d);  // the point at depth 1 on that ray
        const float nd = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
        if (fabsf(nd) < 1e-4f)
            return false;  // looking along the floor
        const float t = (n[0] * p[0] + n[1] * p[1] + n[2] * p[2]) / nd;
        if (t < 16.0f || t > 200000.0f)
            return false;
        *rhw = kRhwNumerator / t;
        return true;
    }

    void HeadCameraShadowDiag(const GteView& view, float cx, float cy, char* out, unsigned size)
    {
        const Feet& f = g_feetUsed;
        int n = _snprintf_s(out, size, _TRUNCATE, "centre (%.0f %.0f) up (%.2f %.2f %.2f)", cx, cy, f.up[0], f.up[1],
                            f.up[2]);
        for (int i = 0; i < f.count && n > 0 && (unsigned)n < size; ++i)
        {
            const float* p = f.p[i];
            float x = 0, y = 0, r = 0;
            const bool on = Project(view, p, &x, &y, &r);
            float d[3];
            Unproject(view, cx, cy, kRhwNumerator, d);
            const float nd = f.up[0] * d[0] + f.up[1] * d[1] + f.up[2] * d[2];
            const float t = fabsf(nd) > 1e-4f ? (f.up[0] * p[0] + f.up[1] * p[1] + f.up[2] * p[2]) / nd : 0.0f;
            const int m = _snprintf_s(out + n, size - n, _TRUNCATE,
                                      " | feet%d (%.0f %.0f %.0f) screen %s(%.0f %.0f) centre on its floor (%.0f %.0f %.0f)",
                                      i, p[0], p[1], p[2], on ? "" : "off ", x, y, d[0] * t, d[1] * t, d[2] * t);
            if (m < 0)
                break;
            n += m;
        }
    }

    bool HeadCameraNearCharacterRhw(const GteView& view, float sx, float sy, float* rhw)
    {
        if (!view.valid)
            return false;
        // Each visible character as a vertical segment from her feet to 1.6 m up;
        // the nearest one on screen within about half a metre of her body.
        float best = 1e30f, bestZ = 0.0f;
        // In first person her body is hidden and, the game camera being behind the
        // head, on screen in the middle of everything: only her own gunfire may take
        // her depth (step 77: keypad lights jumped to 3.4 m, behind the head).
        const bool skipPlayer = g_firstPerson && !VrInputRecentAttack();
        for (int i = 0; i < g_feetUsed.count; ++i)
        {
            if (skipPlayer && i == g_feetUsed.player)
                continue;
            const float* p = g_feetUsed.p[i];
            const float* u = g_feetUsed.up;
            const float top[3] = {p[0] + u[0] * 1600.0f, p[1] + u[1] * 1600.0f, p[2] + u[2] * 1600.0f};
            float ax, ay, ar, bx, by, br;
            if (!Project(view, p, &ax, &ay, &ar) || !Project(view, top, &bx, &by, &br))
                continue;
            const float dx = bx - ax, dy = by - ay;
            const float len2 = dx * dx + dy * dy;
            float t = len2 > 1e-3f ? ((sx - ax) * dx + (sy - ay) * dy) / len2 : 0.0f;
            t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
            const float cx = ax + dx * t, cy = ay + dy * t;
            const float d2 = (sx - cx) * (sx - cx) + (sy - cy) * (sy - cy);
            const float z = p[2] + (top[2] - p[2]) * t;
            if (z < 16.0f)
                continue;
            const float r = 600.0f * view.h * view.scaleX / z;  // ~0.6 m around her, on screen
            if (d2 < r * r && d2 < best)
            {
                best = d2;
                bestZ = z;
            }
        }
        if (best >= 1e30f)
            return false;
        *rhw = kRhwNumerator / bestZ;
        return true;
    }

    bool HeadCameraNearFeet(const GteView& view, float sx, float sy)
    {
        if (!view.valid)
            return false;
        // Radius ~48 PS1 px at the game's scale, a bit more for near characters.
        for (int i = 0; i < g_feetUsed.count; ++i)
        {
            float x, y, rhw;
            if (!Project(view, g_feetUsed.p[i], &x, &y, &rhw))
                continue;
            const float r = 48.0f * view.scaleX * (1.0f + 1500.0f / (g_feetUsed.p[i][2] > 300.0f ? g_feetUsed.p[i][2] : 300.0f));
            if ((x - sx) * (x - sx) + (y - sy) * (y - sy) < r * r)
                return true;
        }
        return false;
    }

    void FaceWorld(float want);

    void HeadCameraFaceView()
    {
        // First person, stick centred: the body turns to where the head looks. The
        // game aims, opens doors and picks things up along the body's facing, which
        // nothing else turns while the player only looks around (step 77, burst 2252).
        if (!g_firstPerson || StereoUiVisible())
            return;
        if (GetTickCount() - g_viewTick > 250 || g_viewCutscene)
            return;
        FaceWorld(atan2f(g_viewFwd[0], g_viewFwd[1]));
    }

    void HeadCameraAimFace()
    {
        // The game fires along the body's facing, so the shot goes where the gun points
        // on the ground; up and down stay the game's. Not with tank controls: there the
        // view turns with her, and the controller with the view, so she would spin.
        if (!g_firstPerson || !g_config.fpTrackHands || !g_config.modernMovement || StereoUiVisible() || g_viewCutscene ||
            GetTickCount() - g_aimTick > 250)
            return;
        // Step 136 (state watch, captures 1828 / 3666): aiming, the game turns her to its target itself
        // (Regina +0x3E 0x101) and only fires once she faces it (0x102). Turned to the gun every frame, she
        // never got there: no shot, and the turning step's own movement slid her forward and sideways for
        // seconds. [vr] fp_aim_turn = 1 keeps the old way.
        if (!g_config.fpAimTurn)
            return;
        FaceWorld(atan2f(g_aimFwd[0], g_aimFwd[1]));
    }

    // Step 139 (captures 13599 / 14869): whether the mod may turn her. Only while she stands, walks or
    // runs (+0x3C 1, +0x3D 0..4; aiming 6 too for the aim facing). Pushing a crate (0x0701) the game
    // lines her up with it and moves both; her facing rewritten every frame at the start of a push left
    // her stuck in it for good (no push, no letting go, in every view mode).
    bool PlayerSteerable(const uint8_t* e, bool aimToo)
    {
        const uint8_t state = e[0x3C], move = e[0x3D];
        // Step 140: only the push (7) is left to the game; an allow list missed the run
        // button's state 5 (0x0501) and turned the stick into tank controls while running.
        const bool ok = state == 1 && move != 7 && (aimToo || move != 6);
        static uint16_t s_lastBlocked = 0;
        const uint16_t word = (uint16_t)(state | (move << 8));
        if (!ok && word != s_lastBlocked)
        {
            s_lastBlocked = word;
            DCVR_LOG_FIRST(40, "controls: her state 0x%04X: the mod leaves her facing to the game (stick = d-pad)", word);
            StateWatchEvent("mod leaves her facing alone (state 0x%04X)", word);
        }
        else if (ok)
            s_lastBlocked = 0;
        return ok;
    }

    void FaceWorld(float want)
    {
        uint8_t* g = Game();
        if (!g)
            return;
        uint8_t* e = g + kEntityBase + kPlayerSlot * kEntityStride;
        if (!*(const uint32_t*)(e + 0x30))
            return;
        if (!PlayerSteerable(e, true))
            return;
        int16_t* yawp = (int16_t*)(e + 0x2A);
        const float now = *yawp * (6.2831853f / 4096.0f);
        float diff = want - now;
        while (diff > 3.14159265f)
            diff -= 6.2831853f;
        while (diff < -3.14159265f)
            diff += 6.2831853f;
        static DWORD s_last = 0;
        const DWORD tick = GetTickCount();
        float dt = s_last ? (tick - s_last) / 1000.0f : 0.033f;
        if (dt > 0.1f)
            dt = 0.1f;
        s_last = tick;
        const float maxStep = g_config.modernTurnSpeed * (3.14159265f / 180.0f) * dt;
        const float step = diff > maxStep ? maxStep : (diff < -maxStep ? -maxStep : diff);
        *yawp = (int16_t)((int)lrintf((now + step) * (4096.0f / 6.2831853f)) & 4095);
    }

    bool HeadCameraQuickTurn(bool pressed)
    {
        if (!g_firstPerson || !g_config.modernMovement || StereoUiVisible() || g_viewCutscene ||
            GetTickCount() - g_viewTick > 250)
            return false;
        if (pressed)
            g_quickTurn = true;
        return true;
    }

    bool HeadCameraModernMove(float sx, float sy, bool* forward, bool* backward)
    {
        *forward = false;
        *backward = false;
        g_carryStick[0] = sx;
        g_carryStick[1] = sy;
        g_carryStickTick = GetTickCount();
        if (GodHandsCarrying())
            return false;  // step 168: carrying her, the stick moves the view (the camera pivot)
        {
            // Step 182 / 183 (user: aiming the shotgun walked her in circles; then, with G+0x40 bit 0x800 alone,
            // modern movement was off whenever the shotgun was out): aiming = that flag AND her aim step
            // (+0x3E word, FINDINGS: 0x100 raising .. 0x107 aim steps) in 0x100..0x1FF, any gun.
            uint8_t* g0 = Game();
            if (g0 && HeadCameraGameAiming())
            {
                const uint8_t* pe = g0 + kEntityBase + kPlayerSlot * kEntityStride;
                uint16_t step;
                memcpy(&step, pe + 0x3E, 2);
                static uint16_t s_logged = 0;
                if (HeadCameraAimingNow())
                    return false;  // the stick stays the game's d-pad (turn on the spot)
                if (step != s_logged)
                {
                    s_logged = step;
                    DCVR_LOG_FIRST(20, "controls: game busy flag set but not aiming (+0x3E %04X, state %02X%02X): modern movement kept",
                                   step, pe[0x3D], pe[0x3C]);
                }
            }
        }
        if (StereoUiVisible())
            return false;  // text / a menu on screen: the stick is a d-pad (dialogue choices)
        const float mag = sqrtf(sx * sx + sy * sy);
        if (mag < g_config.padDeadzone)
            return false;
        // Only in live gameplay: a scene built in the last 250 ms, no moving
        // (cutscene) camera. Menus keep the plain d-pad.
        if (GetTickCount() - g_viewTick > 250 || g_viewCutscene)
            return false;
        uint8_t* g = Game();
        if (!g)
            return false;
        uint8_t* e = g + kEntityBase + kPlayerSlot * kEntityStride;
        if (!*(const uint32_t*)(e + 0x30))
            return false;  // empty slot (the visible bit may be cleared mid-draw in first person)
        if (!PlayerSteerable(e, false))
            return false;  // pushing a crate and the like: the stick is the game's d-pad (step 139)
        // Wanted direction on the ground: stick up = view forward.
        const float dx = g_viewFwd[0] * sy + g_viewRight[0] * sx;
        const float dz = g_viewFwd[1] * sy + g_viewRight[1] * sx;
        // First person: the stick pulled back walks her backward, still facing the view,
        // as with tank controls; she would otherwise turn her back on what she sees.
        const bool back = g_firstPerson && sy < -0.5f * mag;
        // Entity yaw: facing = (sin a, cos a) in (x, z), 4096 = 360 degrees.
        const float want = back ? atan2f(-dx, -dz) : atan2f(dx, dz);
        int16_t* yawp = (int16_t*)(e + 0x2A);
        const float now = *yawp * (6.2831853f / 4096.0f);
        float diff = want - now;
        while (diff > 3.14159265f)
            diff -= 6.2831853f;
        while (diff < -3.14159265f)
            diff += 6.2831853f;
        static DWORD s_last = 0;
        const DWORD tick = GetTickCount();
        float dt = s_last ? (tick - s_last) / 1000.0f : 0.033f;
        if (dt > 0.1f)
            dt = 0.1f;
        s_last = tick;
        const float maxStep = g_config.modernTurnSpeed * (3.14159265f / 180.0f) * dt;
        const float step = diff > maxStep ? maxStep : (diff < -maxStep ? -maxStep : diff);
        const float yaw = now + step;
        int a = (int)lrintf(yaw * (4096.0f / 6.2831853f)) & 4095;
        *yawp = (int16_t)a;
        // Walk once roughly facing the wanted way; turn on the spot before that.
        const bool walk = fabsf(diff - step) < g_config.modernWalkAngle * (3.14159265f / 180.0f);
        *forward = walk && !back;
        *backward = walk && back;
        DCVR_LOG_FIRST(3, "controls: modern move: want %.0f deg, facing %.0f deg", want * 57.29578f, yaw * 57.29578f);
        return true;
    }

    void HeadCameraLatch()
    {
        // The finished frame's nearest wall hit goes to the scene thread.
        g_lastMinT = g_lineUsed.valid ? g_hitMinT : 1.0f;
        g_hitMinT = 1.0f;
        g_lineUsed = g_linePending;
        g_laserLastT = g_laserUsed.valid ? g_laserMinT : 1.0f;
        g_laserMinT = 1.0f;
        g_laserUsed = g_laserPending;
        g_feetUsed = g_feetPending;
        g_pullUsed = g_pullPending;
        g_buildsAtLatch = g_buildsSinceLatch;
        g_buildsSinceLatch = 0;
        g_frameActive = g_pendingActive && g_enabled;
        if (g_playerFrame != g_playerPending)
            DCVR_LOG_FIRST(40, "stereo: Regina %s the scene: text and menus %s",
                           g_playerPending ? "in" : "not in",
                           g_playerPending ? "near and last (text_depth)" : "on the screen in the game's order");
        g_playerFrame = g_playerPending;
        BodyPoseLatch();
        CreaturePoseLatch();
        HandsGunLatch();
        VrHeadCameraLatch();
    }
}
