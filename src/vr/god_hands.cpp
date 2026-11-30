#include "god_hands.h"
#include "body_model.h"
#include "controller_hands.h"
#include "head_camera.h"
#include "held_pose.h"
#include "state_watch.h"
#include "vr_session.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstring>

namespace dcvr
{
    namespace
    {
        // As head_camera.cpp: the character records (FINDINGS "Regina's record", "Character position", "Health").
        const uintptr_t kEntityBase = 0x288;
        const uintptr_t kEntityStride = 0x260;
        const int kEntityCount = 11;
        const int kPlayerSlot = 10;

        const int kHist = 15;  // builds of palm history (~0.5 s at 30 a second)
        volatile LONG g_near[2] = {-1, -1};      // scene -> input: the slot at each hand
        volatile DWORD g_nearTick = 0;           // when g_near was last set (stale after 300 ms)
        volatile LONG g_grabReq[2] = {-1, -1};   // input -> scene: the slot to hold (-1 none)
        volatile LONG g_pushReq[2] = {-1, -1};   // input -> scene: the slot to knock back

        // Scene thread only.
        int g_held[2] = {-1, -1};
        float g_offset[2][3];        // character - palm at the grab (world units)
        float g_palmRoom[2][3];      // palm in the recentred room (step 160: the pivot she turns about)
        float g_hand0[2][3][3];      // the hand's axes (world, columns) at the grab
        float g_turn[2][3][3];       // the hand's turn since the grab (world)
        bool g_turnOk[2] = {false, false};
        // Step 166: Regina's grab type and the ease into it (offset and yaw) over 0.25 s.
        int g_grip[2] = {-1, -1};
        float g_offFrom[2][3], g_offTo[2][3], g_yawFrom[2], g_yawTo[2], g_ease[2];
        float g_normalRoom[2][3];   // the palm's normal (recentred room) this build
        bool g_placed[2] = {false, false};  // step 167: set in the hand's model from held.ini's [place]
        float g_palm[2][3];          // palm (world) this build
        bool g_palmOk[2] = {false, false};
        float g_hist[2][kHist][3];   // the palm over the last builds, for the hand's motion (step 157: 0.5 s)
        int g_histN[2] = {0, 0};
        int g_slide[kEntityCount];   // builds of extra slide left after a knock
        float g_slideStep[kEntityCount][2];

        int16_t& S16(uint8_t* e, int off) { return *(int16_t*)(e + off); }
        uint8_t* Rec(uint8_t* g, int slot) { return g + kEntityBase + slot * kEntityStride; }
        bool Shown(const uint8_t* e) { return (*(const uint32_t*)(e + 0x30) & 2) != 0; }

        bool Palm(int phys, float world[3])
        {
            float* room = g_palmRoom[phys];
            if (!ControllerHandPalm(phys, room))
            {
                float x[3], y[3], z[3];
                if (!VrControllerAxes(phys, room, x, y, z))
                    return false;
            }
            return HeadCameraRoomToWorld(room, world);
        }

        // Step 166: the palm's outward normal in the room (the left palm faces the controller's +x, the right -x).
        bool PalmNormal(int phys, float n[3])
        {
            float o[3], x[3], y[3], z[3];
            if (!VrControllerAxes(phys, o, x, y, z))
                return false;
            const float s = phys == 0 ? 1.0f : -1.0f;
            for (int i = 0; i < 3; ++i)
                n[i] = x[i] * s;
            return true;
        }

        float Dist2(const float a[3], const float b[3])
        {
            const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
            return d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        }

        // Step 160: the controller's axes (right, up, back) in the game's world, as matrix columns.
        bool HandAxes(int phys, float m[3][3])
        {
            float o[3], ax[3][3];
            if (!VrControllerAxes(phys, o, ax[0], ax[1], ax[2]))
                return false;
            float wo[3];
            if (!HeadCameraRoomToWorld(o, wo))
                return false;
            for (int c = 0; c < 3; ++c)
            {
                const float tip[3] = {o[0] + ax[c][0], o[1] + ax[c][1], o[2] + ax[c][2]};
                float wt[3];
                if (!HeadCameraRoomToWorld(tip, wt))
                    return false;
                float d[3] = {wt[0] - wo[0], wt[1] - wo[1], wt[2] - wo[2]};
                const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (l < 1e-3f)
                    return false;
                for (int i = 0; i < 3; ++i)
                    m[i][c] = d[i] / l;
            }
            return true;
        }

        // The character at this world point: inside an upright capsule round its position (feet), the reach
        // (metres in the room, so the same feel at any diorama scale) added.
        int NearestAt(uint8_t* g, const float p[3])
        {
            const float reach = (g_config.godReach > 0.0f ? g_config.godReach : 0.0f) * VrUnitsPerMetre();
            int best = -1;
            float bestD = 0.0f;
            for (int i = 0; i < kEntityCount; ++i)
            {
                uint8_t* e = Rec(g, i);
                if (!Shown(e))
                    continue;
                if (i == kPlayerSlot && !g_config.godHandsRegina)
                    continue;
                const float x = S16(e, 0x20), y = S16(e, 0x22), z = S16(e, 0x24);
                const float dx = p[0] - x, dz = p[2] - z, h = sqrtf(dx * dx + dz * dz);
                // Raptors are long. Regina (step 156, user: "a little small, taller and a tad wider"): 450 round
                // and 2100 up (she is ~1700 tall), so a hand at her head or a little above still counts.
                const float r = (i == kPlayerSlot ? 450.0f : 700.0f) + reach;
                const float top = y - (i == kPlayerSlot ? 2100.0f : 1300.0f) - reach, bottom = y + reach;
                if (h > r || p[1] < top || p[1] > bottom)
                    continue;
                if (best < 0 || h < bestD)
                {
                    best = i;
                    bestD = h;
                }
            }
            return best;
        }

        void Knock(uint8_t* g, int phys, int slot)
        {
            uint8_t* e = Rec(g, slot);
            if (!Shown(e))
                return;
            // Direction: the hand's motion over the last builds, level; slow, then from the hand to it.
            float d[2] = {0.0f, 0.0f};
            const int n = g_histN[phys];
            if (n >= 2)
            {
                const float* a = g_hist[phys][n - 1];
                const float* b = g_hist[phys][0];
                d[0] = a[0] - b[0];
                d[1] = a[2] - b[2];
            }
            float len = sqrtf(d[0] * d[0] + d[1] * d[1]);
            const float slowWorld = 0.03f * VrUnitsPerMetre();  // under 3 cm of hand travel: a poke, not a flick
            const char* how = "flick";
            if (len < slowWorld)
            {
                d[0] = S16(e, 0x20) - g_palm[phys][0];
                d[1] = S16(e, 0x24) - g_palm[phys][2];
                len = sqrtf(d[0] * d[0] + d[1] * d[1]);
                how = "poke";
            }
            if (len < 1.0f)
            {
                d[0] = 0.0f;
                d[1] = 1.0f;
                len = 1.0f;
            }
            d[0] /= len;
            d[1] /= len;
            // Extra slide along it (the knock-back animation itself moves the raptor about 1.3 m backward).
            const int builds = 8;
            const float total = g_config.godPushDistance > 0.0f ? g_config.godPushDistance : 0.0f;
            g_slide[slot] = total > 0.0f ? builds : 0;
            g_slideStep[slot][0] = d[0] * total / builds;
            g_slideStep[slot][1] = d[1] * total / builds;
            // Face the hand (yaw 0..4096, facing = (sin, cos): FINDINGS), so knocked back = away from it.
            const float yaw = atan2f(-d[0], -d[1]) * (4096.0f / 6.2831853f);
            S16(e, 0x2A) = (int16_t)(((int)lrintf(yaw) % 4096 + 4096) % 4096);
            if (slot == kPlayerSlot)
            {
                // Knocked over. Step 152 entered state 5 move 0x0A (a raptor's own sequence) and CRASHED: state 5
                // (0x45E2CD) only calls the routine at G+0x148, which the attacking raptor installs (0x5E41DA,
                // step 154 log). Step 155: her own hurt knock-down instead (capture 2311): state 2, move 2
                // (0x45D963) starts the fall animation and slides her back, moves 3..6 lie and get up, move 7 ends
                // in 0x0001. It reads only her record and her own animations; +0x3E 0 skips move 3's extra call.
                // Not while she is already hurt (2) or held (5); her health is not touched.
                const bool busy = e[0x3C] == 2 || e[0x3C] == 5;
                if (g_config.godReginaFall && !busy)
                {
                    e[0x3C] = 2;
                    e[0x3D] = 2;
                    e[0x3E] = 0;
                }
                const bool down = busy;
                Log("god hands: Regina pushed (%s, toward %.2f %.2f)%s", how, d[0], d[1],
                    g_config.godReginaFall && !down ? ", knocked over" : "");
                StateWatchEvent("god hands: Regina pushed (%s)%s", how, g_config.godReginaFall && !down ? ", knocked over" : "");
                return;
            }
            const int hp = S16(e, 0x118);
            const int dmg = g_config.godPushDamage > 0 ? g_config.godPushDamage : 0;
            const int left = hp - dmg;
            S16(e, 0x118) = (int16_t)(left < -999 ? -999 : left);
            S16(e, 0x11C) = (int16_t)dmg;
            if (left <= 0 && dmg > 0)
            {
                e[0x3C] = 3;  // dying (state watch: 0x0002 -> 0x0003 after the last shot)
                e[0x3D] = 0;
            }
            else
            {
                e[0x3C] = 4;  // knocked back: 0x0604, as a laser fence or its own lunge
                e[0x3D] = 6;
            }
            e[0x3E] = 0;  // the state's first step: the game starts its animation
            Log("god hands: slot %d knocked (%s, toward %.2f %.2f), health %d -> %d%s", slot, how, d[0], d[1], hp, left,
                left <= 0 && dmg > 0 ? " (dies)" : "");
            StateWatchEvent("god hands: slot %d knocked (%s), health %d -> %d", slot, how, hp, left);
        }
    }

    int GodHandsNear(int phys)
    {
        if (phys < 0 || phys > 1 || GetTickCount() - g_nearTick > 300)
            return -1;
        return g_near[phys];
    }

    void GodHandsGrab(int phys, int slot)
    {
        if (phys >= 0 && phys < 2)
            InterlockedExchange(&g_grabReq[phys], slot);
    }

    void GodHandsRelease(int phys)
    {
        if (phys >= 0 && phys < 2)
            InterlockedExchange(&g_grabReq[phys], -1);
    }

    bool GodHandsHolding(int phys)
    {
        return phys >= 0 && phys < 2 && g_grabReq[phys] >= 0;
    }

    bool GodHandsCarrying()
    {
        return g_held[0] == kPlayerSlot || g_held[1] == kPlayerSlot;
    }

    int GodHandsGrip(int phys)
    {
        return phys >= 0 && phys < 2 && g_held[phys] == kPlayerSlot ? g_grip[phys] : -1;
    }

    void GodHandsPush(int phys, int slot)
    {
        if (phys >= 0 && phys < 2)
            InterlockedExchange(&g_pushReq[phys], slot);
    }

    void GodHandsSceneBuild(uint8_t* g, bool active)
    {
        if (!g || !g_config.godHands || !active)
        {
            for (int h = 0; h < 2; ++h)
            {
                g_near[h] = -1;
                if (g_held[h] >= 0)
                    Log("god hands: let go (view changed)");
                g_held[h] = -1;
                g_histN[h] = 0;
                InterlockedExchange(&g_grabReq[h], -1);
                InterlockedExchange(&g_pushReq[h], -1);
            }
            memset(g_slide, 0, sizeof(g_slide));
            BodyHeldSway(false, nullptr);
            BodyHeldTurn(false, nullptr, nullptr);
            BodyHeldGrip(-1, 0, nullptr, nullptr);
            return;
        }
        DCVR_LOG_FIRST(1, "god hands: on (Diorama view): grip holds, trigger + A knocks back");
        for (int h = 0; h < 2; ++h)
        {
            g_palmOk[h] = Palm(h, g_palm[h]);
            if (!g_palmOk[h])
            {
                g_near[h] = -1;
                g_histN[h] = 0;
                continue;
            }
            // Motion history (the oldest dropped).
            if (g_histN[h] == kHist)
            {
                memmove(g_hist[h][0], g_hist[h][1], sizeof(g_hist[h][0]) * (kHist - 1));
                g_histN[h] = kHist - 1;
            }
            memcpy(g_hist[h][g_histN[h]++], g_palm[h], sizeof(g_palm[h]));
            g_near[h] = g_held[h] >= 0 ? g_held[h] : NearestAt(g, g_palm[h]);
        }
        g_nearTick = GetTickCount();

        for (int h = 0; h < 2; ++h)
        {
            // Pushes.
            const LONG push = InterlockedExchange(&g_pushReq[h], -1);
            if (push >= 0 && push < kEntityCount && g_palmOk[h] && push != g_held[0] && push != g_held[1])
                Knock(g, h, push);
            // Holds.
            const LONG want = g_grabReq[h];
            if (want != g_held[h])
            {
                if (g_held[h] >= 0)
                {
                    // Step 160: let go of Regina turned: she lands where the turned model showed her, facing
                    // its way (the game has only her yaw; the tilt goes as she drops).
                    float root[3], facing[2], rw[3];
                    if (g_held[h] == kPlayerSlot && g_grip[h] >= 0 && BodyRagdollWaist(rw))
                    {
                        // Step 169: she lands under the rag doll's waist, where you saw her.
                        uint8_t* e = Rec(g, kPlayerSlot);
                        for (int k = 0; k < 3; ++k)
                            rw[k] += g_palm[h][k];  // step 170: it is from the palm
                        S16(e, 0x20) = (int16_t)lrintf(rw[0] < -32000.0f ? -32000.0f : (rw[0] > 32000.0f ? 32000.0f : rw[0]));
                        S16(e, 0x24) = (int16_t)lrintf(rw[2] < -32000.0f ? -32000.0f : (rw[2] > 32000.0f ? 32000.0f : rw[2]));
                        if (g_placed[h] && BodyPlacedRoot(root, facing) && facing[0] * facing[0] + facing[1] * facing[1] > 0.04f)
                        {
                            const int yaw = (int)lrintf(atan2f(facing[0], facing[1]) * (4096.0f / 6.2831853f));
                            S16(e, 0x2A) = (int16_t)(((yaw % 4096) + 4096) % 4096);
                        }
                    }
                    else if (g_held[h] == kPlayerSlot && g_placed[h] && BodyPlacedRoot(root, facing))
                    {
                        // Step 167: she lands under where the placed model was, facing its way.
                        uint8_t* e = Rec(g, kPlayerSlot);
                        for (int k = 0; k < 3; ++k)
                            root[k] += g_palm[h][k];  // step 170: it is from the palm
                        S16(e, 0x20) = (int16_t)lrintf(root[0] < -32000.0f ? -32000.0f : (root[0] > 32000.0f ? 32000.0f : root[0]));
                        S16(e, 0x24) = (int16_t)lrintf(root[2] < -32000.0f ? -32000.0f : (root[2] > 32000.0f ? 32000.0f : root[2]));
                        if (facing[0] * facing[0] + facing[1] * facing[1] > 0.04f)
                        {
                            const int yaw = (int)lrintf(atan2f(facing[0], facing[1]) * (4096.0f / 6.2831853f));
                            S16(e, 0x2A) = (int16_t)(((yaw % 4096) + 4096) % 4096);
                        }
                    }
                    else if (g_held[h] == kPlayerSlot && g_turnOk[h] && g_palmOk[h])
                    {
                        uint8_t* e = Rec(g, kPlayerSlot);
                        const float(*r)[3] = g_turn[h];
                        float q[3];
                        for (int i = 0; i < 3; ++i)
                            q[i] = g_grip[h] >= 0 ? g_palm[h][i]  // step 166: she hangs from the palm or sits on it
                                                  : g_palm[h][i] + r[i][0] * g_offset[h][0] + r[i][1] * g_offset[h][1] +
                                                        r[i][2] * g_offset[h][2];
                        S16(e, 0x20) = (int16_t)lrintf(q[0] < -32000.0f ? -32000.0f : (q[0] > 32000.0f ? 32000.0f : q[0]));
                        S16(e, 0x24) = (int16_t)lrintf(q[2] < -32000.0f ? -32000.0f : (q[2] > 32000.0f ? 32000.0f : q[2]));
                        const float a = S16(e, 0x2A) * (6.2831853f / 4096.0f);
                        const float f[3] = {sinf(a), 0.0f, cosf(a)};
                        const float fx = r[0][0] * f[0] + r[0][2] * f[2], fz = r[2][0] * f[0] + r[2][2] * f[2];
                        if (fx * fx + fz * fz > 0.04f)
                        {
                            const int yaw = (int)lrintf(atan2f(fx, fz) * (4096.0f / 6.2831853f));
                            S16(e, 0x2A) = (int16_t)(((yaw % 4096) + 4096) % 4096);
                        }
                    }
                    Log("god hands: slot %d let go", g_held[h]);
                    StateWatchEvent("god hands: slot %d let go", g_held[h]);
                }
                g_held[h] = -1;
                g_turnOk[h] = false;
                g_grip[h] = -1;
                g_placed[h] = false;
                if (want >= 0 && want < kEntityCount && g_palmOk[h] && Shown(Rec(g, want)) &&
                    want != g_held[1 - h])
                {
                    uint8_t* e = Rec(g, want);
                    g_held[h] = want;
                    g_offset[h][0] = S16(e, 0x20) - g_palm[h][0];
                    g_offset[h][1] = S16(e, 0x22) - g_palm[h][1];
                    g_offset[h][2] = S16(e, 0x24) - g_palm[h][2];
                    g_slide[want] = 0;
                    g_turnOk[h] = HandAxes(h, g_hand0[h]);
                    if (g_turnOk[h])
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j)
                                g_turn[h][i][j] = i == j ? 1.0f : 0.0f;
                    // Step 166: Regina, the grab by the part nearest the palm, eased into its posed hold.
                    float n[3], nr[3];
                    if (want == kPlayerSlot && g_config.godGrips && g_turnOk[h] && PalmNormal(h, nr))
                    {
                        for (int i = 0; i < 3; ++i)  // the normal in the world (the hand's axes: x column)
                            n[i] = g_hand0[h][i][0] * (h == 0 ? 1.0f : -1.0f);
                        float cm[4];
                        int type = BodyGripPick(g_palmRoom[h], cm);
                        if (type < 0)
                            type = kGripWaist;
                        else
                            Log("god hands: palm to waist %.1f cm, collar %.1f, her right hand %.1f, left %.1f (room)",
                                cm[0], cm[1], cm[2], cm[3]);
                        g_grip[h] = type;
                        const HeldPose* hp = HeldPoseFor(type, h == 0);
                        g_placed[h] = hp && hp->placeSet;
                        // Her feet from the palm: the grabbed point pushed off the palm, her standing height of it.
                        static const float kOff[4] = {110.0f, 45.0f, 0.0f, 0.0f}, kUp[4] = {1174.0f, 1440.0f, 1990.0f, 1990.0f};
                        for (int i = 0; i < 3; ++i)
                        {
                            g_offFrom[h][i] = g_offset[h][i];
                            g_offTo[h][i] = n[i] * kOff[type] + (i == 1 ? kUp[type] : 0.0f);
                        }
                        // Waist and collar: her back to the palm. Hands: her own facing.
                        g_yawFrom[h] = S16(e, 0x2A) * (6.2831853f / 4096.0f);
                        g_yawTo[h] = g_yawFrom[h];
                        if (type <= kGripCollar && n[0] * n[0] + n[2] * n[2] > 0.09f)
                            g_yawTo[h] = atan2f(n[0], n[2]);
                        g_ease[h] = 0.0f;
                        static const char* kName[4] = {"waist", "collar", "right hand", "left hand"};
                        Log("god hands: Regina held by the %s (%s)", kName[type],
                            g_placed[h] ? "placed in the hand as held.ini's [place]" : "pinned at the palm");
                        StateWatchEvent("god hands: held by the %s", kName[type]);
                    }
                    Log("god hands: slot %d held (%s hand)", want, h ? "right" : "left");
                    StateWatchEvent("god hands: slot %d held", want);
                }
            }
            if (g_held[h] >= 0)
            {
                uint8_t* e = Rec(g, g_held[h]);
                if (!Shown(e) || !g_palmOk[h])
                {
                    Log("god hands: slot %d slipped (%s)", g_held[h], Shown(e) ? "hand lost" : "gone");
                    g_held[h] = -1;
                    continue;
                }
                // Step 160: the hand's turn since the grab, H * H0^T (world); Regina's model is turned by it about
                // the palm (body_model), her game position staying palm + offset as before.
                float hn[3][3];
                if (g_turnOk[h] && HandAxes(h, hn))
                    for (int i = 0; i < 3; ++i)
                        for (int j = 0; j < 3; ++j)
                            g_turn[h][i][j] = hn[i][0] * g_hand0[h][j][0] + hn[i][1] * g_hand0[h][j][1] +
                                              hn[i][2] * g_hand0[h][j][2];
                float root[3], facing[2];
                if (g_grip[h] >= 0 && g_placed[h])
                {
                    // Step 167: the model is set in the hand (body_model); the game's position follows its feet
                    // (a build late) so the game draws and lights her there. Her yaw is left: the model is
                    // placed whatever it is.
                    if (BodyPlacedRoot(root, facing))
                        for (int k = 0; k < 3; ++k)
                            g_offset[h][k] = root[k];  // step 170: from the palm already
                }
                else if (g_grip[h] >= 0)
                {
                    // Step 166: eased into the posed hold (about 0.25 s at 30 builds a second).
                    g_ease[h] = g_ease[h] + 1.0f / 8.0f > 1.0f ? 1.0f : g_ease[h] + 1.0f / 8.0f;
                    const float s = g_ease[h] * g_ease[h] * (3.0f - 2.0f * g_ease[h]);
                    for (int k = 0; k < 3; ++k)
                        g_offset[h][k] = g_offFrom[h][k] + (g_offTo[h][k] - g_offFrom[h][k]) * s;
                    float dy = g_yawTo[h] - g_yawFrom[h];
                    dy -= 6.2831853f * floorf((dy + 3.14159265f) / 6.2831853f);
                    const int yaw = (int)lrintf((g_yawFrom[h] + dy * s) * (4096.0f / 6.2831853f));
                    S16(e, 0x2A) = (int16_t)(((yaw % 4096) + 4096) % 4096);
                }
                float rw[3];
                if (g_grip[h] >= 0 && BodyRagdollWaist(rw))
                {
                    // Step 169 (capture 2948: shadow and pistol off from her): the game's x / z under the rag
                    // doll's waist, so its shadow and the game's own drawing stay with the body you see.
                    g_offset[h][0] = rw[0];  // step 170: from the palm already
                    g_offset[h][2] = rw[2];
                }
                float p[3];
                for (int k = 0; k < 3; ++k)
                    p[k] = g_palm[h][k] + g_offset[h][k];
                // Never pushed under its floor: the game drops it back there anyway.
                S16(e, 0x20) = (int16_t)lrintf(p[0] < -32000.0f ? -32000.0f : (p[0] > 32000.0f ? 32000.0f : p[0]));
                S16(e, 0x22) = (int16_t)lrintf(p[1] < -32000.0f ? -32000.0f : (p[1] > 32000.0f ? 32000.0f : p[1]));
                S16(e, 0x24) = (int16_t)lrintf(p[2] < -32000.0f ? -32000.0f : (p[2] > 32000.0f ? 32000.0f : p[2]));
            }
        }
        // Held sway (step 158): Regina's held position's acceleration, for her legs and arms (body_model).
        {
            static LARGE_INTEGER s_freq = {}, s_last = {};
            static float s_p[3], s_v[3], s_a[3];
            static int s_n = 0;
            const bool heldHer = g_held[0] == kPlayerSlot || g_held[1] == kPlayerSlot;
            LARGE_INTEGER q;
            QueryPerformanceCounter(&q);
            if (!s_freq.QuadPart)
                QueryPerformanceFrequency(&s_freq);
            float dt = s_last.QuadPart ? (float)((double)(q.QuadPart - s_last.QuadPart) / (double)s_freq.QuadPart) : 0.0f;
            s_last = q;
            if (!heldHer || dt <= 0.005f || dt > 0.2f)
            {
                s_n = 0;
                memset(s_a, 0, sizeof(s_a));
            }
            if (heldHer)
            {
                uint8_t* e = Rec(g, kPlayerSlot);
                const float p[3] = {(float)S16(e, 0x20), (float)S16(e, 0x22), (float)S16(e, 0x24)};
                if (s_n >= 1 && dt > 0.005f)
                {
                    float v[3];
                    for (int k = 0; k < 3; ++k)
                        v[k] = (p[k] - s_p[k]) / dt;
                    if (s_n >= 2)
                        for (int k = 0; k < 3; ++k)
                            s_a[k] += ((v[k] - s_v[k]) / dt - s_a[k]) * 0.5f;  // eased: builds come unevenly
                    memcpy(s_v, v, sizeof(v));
                }
                memcpy(s_p, p, sizeof(p));
                ++s_n;
            }
            BodyHeldSway(heldHer, s_a);
            const int hh = g_held[0] == kPlayerSlot ? 0 : 1;
            BodyHeldTurn(heldHer && g_turnOk[hh] && g_config.godTurn, g_turn[hh], g_palmRoom[hh]);
            if (heldHer && g_grip[hh] >= 0 && PalmNormal(hh, g_normalRoom[hh]))
                BodyHeldGrip(g_grip[hh], hh, g_palmRoom[hh], g_normalRoom[hh]);
            else
                BodyHeldGrip(-1, hh, nullptr, nullptr);
        }
        // Slides after a knock.
        for (int i = 0; i < kEntityCount; ++i)
        {
            if (g_slide[i] <= 0)
                continue;
            uint8_t* e = Rec(g, i);
            --g_slide[i];
            if (!Shown(e))
                continue;
            S16(e, 0x20) = (int16_t)(S16(e, 0x20) + (int)g_slideStep[i][0]);
            S16(e, 0x24) = (int16_t)(S16(e, 0x24) + (int)g_slideStep[i][1]);
        }
    }
}
