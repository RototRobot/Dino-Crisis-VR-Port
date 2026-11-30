#include "held_pose.h"
#include "god_hands.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dcvr
{
    namespace
    {
        struct HeldSet
        {
            HeldPose g[4][2];  // [grab][held in the left hand: mirrored]
        };
        char g_body[MAX_PATH] = "";
        HeldSet g_pose[2];             // double buffer: readers keep the one they got
        volatile LONG g_current = -1;   // index into g_pose, -1 none
        FILETIME g_stamp = {};
        DWORD g_checked = 0;
        bool g_loggedMissing = false;
        CRITICAL_SECTION g_lock;
        INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;

        BOOL CALLBACK InitLock(PINIT_ONCE, PVOID, PVOID*)
        {
            InitializeCriticalSection(&g_lock);
            return TRUE;
        }

        // Rotation about a unit axis (as body_model.cpp Rotation).
        void Rot(const float a[3], float ang, float r[3][3])
        {
            const float c = cosf(ang), s = sinf(ang), t = 1.0f - c;
            r[0][0] = t * a[0] * a[0] + c;
            r[0][1] = t * a[0] * a[1] - s * a[2];
            r[0][2] = t * a[0] * a[2] + s * a[1];
            r[1][0] = t * a[0] * a[1] + s * a[2];
            r[1][1] = t * a[1] * a[1] + c;
            r[1][2] = t * a[1] * a[2] - s * a[0];
            r[2][0] = t * a[0] * a[2] - s * a[1];
            r[2][1] = t * a[1] * a[2] + s * a[0];
            r[2][2] = t * a[2] * a[2] + c;
        }

        void Mul(const float a[3][3], const float b[3][3], float o[3][3])
        {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
        }

        // One grab's sections: held<sfx>, hand<sfx>, place<sfx>.
        void LoadGrab(HeldPose& p, const char* path, const char* sfx)
        {
            memset(&p, 0, sizeof(p));
            p.blend = 0.3f;
            p.stiffness = 0.15f;
            char buf[128], held[32], hand[32], place[32];
            snprintf(held, sizeof(held), "held%s", sfx);
            snprintf(hand, sizeof(hand), "hand%s", sfx);
            snprintf(place, sizeof(place), "place%s", sfx);
            static const float kX[3] = {1, 0, 0}, kY[3] = {0, 1, 0}, kZ[3] = {0, 0, 1};
            const float d = 3.14159265f / 180.0f;
            for (int b = 0; b < 15; ++b)
            {
                char key[16];
                snprintf(key, sizeof(key), "bone_%d", b);
                float e[3] = {0.0f, 0.0f, 0.0f};
                p.rot[b][0][0] = p.rot[b][1][1] = p.rot[b][2][2] = 1.0f;
                if (!GetPrivateProfileStringA(held, key, "", buf, sizeof(buf), path) ||
                    sscanf(buf, "%f %f %f", &e[0], &e[1], &e[2]) != 3)
                    continue;
                float rx[3][3], ry[3][3], rz[3][3], t[3][3];
                Rot(kX, e[0] * d, rx);
                Rot(kY, e[1] * d, ry);
                Rot(kZ, e[2] * d, rz);
                Mul(rx, ry, t);
                Mul(t, rz, p.rot[b]);
                p.set[b] = true;
                p.have = true;
            }
            if (GetPrivateProfileStringA(held, "blend", "", buf, sizeof(buf), path))
            {
                const float v = (float)atof(buf);
                p.blend = v < 0.0f ? 0.0f : (v > 3.0f ? 3.0f : v);
            }
            if (GetPrivateProfileStringA(held, "stiffness", "", buf, sizeof(buf), path))
            {
                const float v = (float)atof(buf);
                p.stiffness = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
            }
            static const char* const kFinger[3] = {"thumb", "index", "others"};
            for (int g = 0; g < 3; ++g)
                if (GetPrivateProfileStringA(hand, kFinger[g], "", buf, sizeof(buf), path))
                {
                    const float v = (float)atof(buf);
                    p.hand[g] = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
                    p.handSet[g] = true;
                }
            float v[6];
            if (GetPrivateProfileStringA(place, "hand", "", buf, sizeof(buf), path) &&
                sscanf(buf, "%f %f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6)
            {
                // Ry(yaw) * Rx(pitch) * Rz(roll), then the hand's own axes (y up, z back) flipped to hers.
                float ry[3][3], rx[3][3], rz[3][3], t[3][3], r[3][3];
                Rot(kY, v[3] * d, ry);
                Rot(kX, v[4] * d, rx);
                Rot(kZ, v[5] * d, rz);
                Mul(ry, rx, t);
                Mul(t, rz, r);
                for (int i = 0; i < 3; ++i)
                {
                    p.placeA[i][0] = r[i][0];
                    p.placeA[i][1] = -r[i][1];
                    p.placeA[i][2] = -r[i][2];
                    p.placeC[i] = v[i];
                }
                p.placeSet = true;
            }
        }

        // The mirror image across her middle (x): each side's bones to the other side's, S R S (S = diag(-1, 1, 1));
        // the hand's placing as S A S (the left hand model is the right one mirrored in its own x) and S c.
        void Mirror(const HeldPose& a, HeldPose& o)
        {
            static const int kMirror[15] = {0, 4, 5, 6, 1, 2, 3, 7, 8, 12, 13, 14, 9, 10, 11};
            o = a;
            auto flip = [](const float m[3][3], float r[3][3]) {
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        r[i][j] = (i == 0) != (j == 0) ? -m[i][j] : m[i][j];
            };
            for (int b = 0; b < 15; ++b)
            {
                flip(a.rot[b], o.rot[kMirror[b]]);
                o.set[kMirror[b]] = a.set[b];
            }
            flip(a.placeA, o.placeA);
            o.placeC[0] = -a.placeC[0];
        }

        void Load(HeldSet& s, const char* path)
        {
            static const char* const kSfx[4] = {"", ".collar", ".right_hand", ".left_hand"};
            for (int t = 0; t < 4; ++t)
                LoadGrab(s.g[t][0], path, kSfx[t]);
            static const int kSwap[4] = {0, 1, 3, 2};  // her right hand mirrored is her left
            for (int t = 0; t < 4; ++t)
                Mirror(s.g[kSwap[t]][0], s.g[t][1]);
        }
    }

    void HeldSetBodyPack(const char* folder)
    {
        InitOnceExecuteOnce(&g_once, InitLock, nullptr, nullptr);
        EnterCriticalSection(&g_lock);
        snprintf(g_body, sizeof(g_body), "%s", folder ? folder : "");
        g_stamp = {};
        g_checked = 0;
        InterlockedExchange(&g_current, -1);
        LeaveCriticalSection(&g_lock);
    }

    const HeldPose* HeldPoseFor(int grip, bool leftHand)
    {
        InitOnceExecuteOnce(&g_once, InitLock, nullptr, nullptr);
        const DWORD now = GetTickCount();
        if (now - g_checked > 500 && TryEnterCriticalSection(&g_lock))
        {
            g_checked = now;
            if (g_body[0])
            {
                char path[MAX_PATH];
                snprintf(path, sizeof(path), "%s\\held.ini", g_body);
                WIN32_FILE_ATTRIBUTE_DATA a;
                if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a))
                {
                    if (g_current >= 0 || !g_loggedMissing)
                        Log("held pose: no held.ini in the body pack (the game's pose while held)");
                    g_loggedMissing = true;
                    InterlockedExchange(&g_current, -1);
                    g_stamp = {};
                }
                else if (CompareFileTime(&a.ftLastWriteTime, &g_stamp) != 0)
                {
                    g_stamp = a.ftLastWriteTime;
                    const LONG next = g_current == 0 ? 1 : 0;
                    Load(g_pose[next], path);
                    InterlockedExchange(&g_current, next);
                    g_loggedMissing = false;
                    static const char* const kName[4] = {"waist", "collar", "right_hand", "left_hand"};
                    for (int k = 0; k < 4; ++k)
                    {
                        const HeldPose& h = g_pose[next].g[k][0];
                        int bones = 0;
                        for (int b = 0; b < 15; ++b)
                            bones += h.set[b] ? 1 : 0;
                        if (k && !bones && !h.placeSet && !h.handSet[0] && !h.handSet[1] && !h.handSet[2])
                            continue;
                        Log("held pose: held.ini %s: %d bones, blend %.2f s, hand curls %s, hand placed %s", kName[k],
                            bones, h.blend, h.handSet[0] || h.handSet[1] || h.handSet[2] ? "set" : "the controller's",
                            h.placeSet ? "yes" : "no (pinned at the palm)");
                    }
                }
            }
            LeaveCriticalSection(&g_lock);
        }
        const LONG c = g_current;
        const int k = grip < 0 || grip > 3 ? 0 : grip;
        return c >= 0 ? &g_pose[c].g[k][leftHand ? 1 : 0] : nullptr;
    }

    bool HeldHandCurl(int phys, int g, float* curl)
    {
        if (g < 0 || g > 2 || !curl || !GodHandsHolding(phys))
            return false;
        const HeldPose* p = HeldPoseFor(GodHandsGrip(phys), phys == 0);
        if (!p || !p->handSet[g])
            return false;
        *curl = p->hand[g];
        return true;
    }
}
