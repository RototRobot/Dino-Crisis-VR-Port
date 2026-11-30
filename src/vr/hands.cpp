#include "hands.h"
#include "gun_model.h"
#include "grip_pose.h"
#include "gun_setup.h"
#include "vr_session.h"
#include "../common/config.h"
#include "../common/log.h"

#include <cmath>
#include <cstring>
#include <windows.h>

namespace dcvr
{
    namespace
    {
        const float kPi = 3.14159265f;
        const float kPalm = 90.0f;  // controller to wrist, a free hand
        const float kStraightWristKeep = 0.25f;  // how much of the elbow-down pole a held hand's elbow keeps
        const float kElbowControllerShare = 0.5f;  // a held hand's forearm line: this much the controller's
        const float kElbowOutMin = 0.25f;  // a held hand's elbow: at least this much of its circle's outward side
        const float kNeckBack = 100.0f;  // the neck, behind the eyes
        // Looking down the chest came up into the view (burst 1420): at straight down it
        // sits this much further back and lower. The legs keep their place.
        const float kLookDownBack = 80.0f, kLookDownDrop = 50.0f;
        // The chest turns about its own pivot (the waist) up to this to put the neck under the
        // head; only what is left slides the body (step 98: aiming leans her forward, and the
        // whole body slid back, feet and all).
        const float kLeanMax = 0.5f;  // radians
        const DWORD kGunHoldMs = 200;

        struct Arm
        {
            uint8_t* bone[3];       // upper arm, forearm, hand
        };
        Arm g_arm[2];               // 0 left, 1 right
        uint8_t* g_chest = nullptr;
        uint8_t* g_headBone = nullptr;
        uint8_t* g_hips = nullptr;
        float g_chestDrop = 0.0f;   // this build's, given back at the hips
        float g_lean[3][3];         // this build's turn of the chest, taken back at the hips
        bool g_leanOn = false;
        bool g_haveArms = false;

        // This build.
        bool g_on = false;
        bool g_hand[2] = {false, false};
        float g_pos[2][3], g_rot[2][3][3];
        float g_down[3];            // world down in the view's space
        float g_headPos[3], g_fwd[3];  // the head and its heading on the ground, view space
        float g_wrist[2][3];
        float g_handM[2][3][3];     // the gun hand's matrix
        // Left-handed (step 100): her whole model mirrored about her own middle, at the
        // chest, so her right arm, its fist and the gun are on the left and follow the left
        // controller, held exactly as on the right. g_pos / g_rot / g_hand are per arm: in
        // a mirrored build arm 1 (the gun arm) has the left controller. A controller's frame
        // takes its third axis negated (the mirrored image of the other hand's), and the
        // renderers' back-face test is turned round for her polygons (culling.cpp).
        bool g_mirror = false;
        // Her reach is 49 cm, so a real arm in a natural bend is past it and hers stays
        // straight (burst 1424). The two arm bones are stretched along their length: the
        // scale goes into their matrices, so vertices and child offsets follow, and each
        // child's matrix, built from the parent's, has it taken out again.
        float g_upperR[2][3][3], g_foreR[2][3][3];  // those bones' rotations
        float g_upperAxis[2][3], g_foreAxis[2][3];  // their length in their own space
        float g_upperK[2], g_foreK[2];

        // The gun, in the hand bone's space; found from the mesh when it changes.
        const void* g_gunMesh = nullptr;
        bool g_gunOk = false;
        float g_barrel[3], g_gripDown[3], g_gripAt[3];
        // The grip tool's frames (grip_pose.cpp): the last gun of each slot found, kept across builds, and
        // which slot the last gun found was.
        bool g_haveSlot[GunSlots] = {};
        int g_lastSlot = -1;
        float g_lastAt[GunSlots][3], g_lastBarrel[GunSlots][3], g_lastDown[GunSlots][3];
        // Two hands on the gun (grip tool): the off hand's bone on it this build.
        bool g_offOn = false;
        float g_offM[3][3];
        // The grip tool's hand correction put into the gun hand's bone this build (the arm reaches the posed
        // hand), and taken back out where the gun is placed from that bone.
        bool g_gripOn = false;
        float g_gripW[3][3], g_gripWt[3];
        float g_gunLength = 0.0f;
        struct GunPose
        {
            float pos[3], fwd[3], dn[3], third[3];
            DWORD tick;             // when the game drew the gun it replaces
            int slot;               // gun_model's slot: pistol, shotgun, grenade gun
        };
        GunPose g_gunBuilt = {}, g_gunPose = {};  // gun_model's: built, and for this eye frame
        float g_handFwd[2][3], g_handDn[2][3];  // the controller's axes, this build

        float Dot(const float a[3], const float b[3])
        {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        }

        float Length(const float a[3])
        {
            return sqrtf(Dot(a, a));
        }

        bool Norm(float a[3])
        {
            const float l = Length(a);
            if (l < 1e-5f)
                return false;
            a[0] /= l;
            a[1] /= l;
            a[2] /= l;
            return true;
        }

        void Cross(const float a[3], const float b[3], float out[3])
        {
            out[0] = a[1] * b[2] - a[2] * b[1];
            out[1] = a[2] * b[0] - a[0] * b[2];
            out[2] = a[0] * b[1] - a[1] * b[0];
        }

        void MulVec(const float m[3][3], const float v[3], float out[3])
        {
            for (int i = 0; i < 3; ++i)
                out[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2];
        }

        void MulMat(const float a[3][3], const float b[3][3], float out[3][3])
        {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    out[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
        }

        // The shortest rotation taking direction a to direction b.
        void RotBetween(const float aIn[3], const float bIn[3], float r[3][3])
        {
            float a[3] = {aIn[0], aIn[1], aIn[2]}, b[3] = {bIn[0], bIn[1], bIn[2]};
            memset(r, 0, sizeof(float) * 9);
            r[0][0] = r[1][1] = r[2][2] = 1.0f;
            if (!Norm(a) || !Norm(b))
                return;
            const float c = Dot(a, b);
            if (c < -0.999f)
                return;
            float v[3];
            Cross(a, b, v);
            const float k = 1.0f / (1.0f + c);
            r[0][0] = v[0] * v[0] * k + c;
            r[0][1] = v[0] * v[1] * k - v[2];
            r[0][2] = v[0] * v[2] * k + v[1];
            r[1][0] = v[1] * v[0] * k + v[2];
            r[1][1] = v[1] * v[1] * k + c;
            r[1][2] = v[1] * v[2] * k - v[0];
            r[2][0] = v[2] * v[0] * k - v[1];
            r[2][1] = v[2] * v[1] * k + v[0];
            r[2][2] = v[2] * v[2] * k + c;
        }

        void ReadMatrix(const uint8_t* bone, float m[3][3])
        {
            const int16_t* s = (const int16_t*)bone;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    m[i][j] = s[i * 3 + j] / 4096.0f;
        }

        // The gun hand's bone has the grip correction written this build: its matrix is the one written
        // (third person and fixed cameras build without the tracked arms, so a flag alone could be stale).
        bool BoneHasGrip(const uint8_t* bone)
        {
            if (!g_gripOn || !bone || bone != g_arm[1].bone[2])
                return false;
            const int16_t* s = (const int16_t*)bone;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    const float d = s[i * 3 + j] / 4096.0f - g_handM[1][i][j];
                    if (d > 0.002f || d < -0.002f)
                        return false;
                }
            return true;
        }

        void WriteMatrix(uint8_t* bone, const float m[3][3])
        {
            int16_t* s = (int16_t*)bone;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    const float v = m[i][j] * 4096.0f;
                    s[i * 3 + j] = (int16_t)(v < -32768.0f ? -32768 : (v > 32767.0f ? 32767 : (int)lrintf(v)));
                }
        }

        // r times a stretch by k along the unit axis a.
        void Stretch(const float r[3][3], const float a[3], float k, float out[3][3])
        {
            float s[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    s[i][j] = (i == j ? 1.0f : 0.0f) + (k - 1.0f) * a[i] * a[j];
            MulMat(r, s, out);
        }

        // A child's matrix as if its parent (rotation r, stretch k along a) had no stretch.
        void Unstretch(float m[3][3], const float r[3][3], const float a[3], float k)
        {
            float rt[3][3], local[3][3], inv[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    rt[i][j] = r[j][i];
                    inv[i][j] = (i == j ? 1.0f : 0.0f) + (1.0f / k - 1.0f) * a[i] * a[j];
                }
            float tmp[3][3];
            MulMat(rt, m, tmp);
            MulMat(inv, tmp, local);
            MulMat(r, local, m);
        }

        void ReadLocal(const uint8_t* bone, float v[3])
        {
            const int16_t* s = (const int16_t*)(bone + 0x44);
            v[0] = s[0];
            v[1] = s[1];
            v[2] = s[2];
        }

        void ReadTrans(const uint8_t* bone, float t[3])
        {
            const int32_t* s = (const int32_t*)(bone + 0x14);
            t[0] = (float)s[0];
            t[1] = (float)s[1];
            t[2] = (float)s[2];
        }

        void WriteTrans(uint8_t* bone, const float t[3])
        {
            int32_t* s = (int32_t*)(bone + 0x14);
            s[0] = (int32_t)lrintf(t[0]);
            s[1] = (int32_t)lrintf(t[1]);
            s[2] = (int32_t)lrintf(t[2]);
        }

        // The gun's axes from its own polygons (a rigid mesh: [+0] triangles, count
        // [+8]; [+4] quads, count [+0xA]; stride 0x30 / 0x40; vertices are SVECTORs at
        // the start of each). Its longest line is the barrel; the next is the grip,
        // which makes the rear half wider than the front, so the shape says which way
        // both point without any measured pose.
        void FindGun(const void* mesh)
        {
            if (mesh == g_gunMesh)
                return;
            g_gunMesh = mesh;
            g_gunOk = false;
            if (!mesh)
                return;
            const uint8_t* m = (const uint8_t*)mesh;
            const uint8_t* tris = *(const uint8_t* const*)m;
            const uint8_t* quads = *(const uint8_t* const*)(m + 4);
            const int triCount = *(const uint16_t*)(m + 8), quadCount = *(const uint16_t*)(m + 0xA);
            static float pts[2048][3];
            int n = 0;
            const auto add = [&](const uint8_t* p) {
                if (n >= 2048)
                    return;
                const int16_t* s = (const int16_t*)p;
                pts[n][0] = s[0];
                pts[n][1] = s[1];
                pts[n][2] = s[2];
                ++n;
            };
            for (int i = 0; i < triCount; ++i)
                for (int k = 0; k < 3; ++k)
                    add(tris + i * 0x30 + k * 8);
            for (int i = 0; i < quadCount; ++i)
                for (int k = 0; k < 4; ++k)
                    add(quads + i * 0x40 + k * 8);
            if (n < 8)
            {
                Log("hands: rigid mesh %p has %d vertices: no gun axes", mesh, n);
                return;
            }
            float mean[3] = {};
            for (int i = 0; i < n; ++i)
                for (int k = 0; k < 3; ++k)
                    mean[k] += pts[i][k] / n;
            float cov[3][3] = {};
            for (int i = 0; i < n; ++i)
                for (int a = 0; a < 3; ++a)
                    for (int b = 0; b < 3; ++b)
                        cov[a][b] += (pts[i][a] - mean[a]) * (pts[i][b] - mean[b]) / n;
            const auto strongest = [&](float out[3]) {
                float v[3] = {0.57f, 0.61f, 0.53f};
                for (int it = 0; it < 40; ++it)
                {
                    float w[3];
                    MulVec(cov, v, w);
                    if (!Norm(w))
                        return false;
                    memcpy(v, w, sizeof(v));
                }
                memcpy(out, v, sizeof(v));
                return true;
            };
            float bar[3], side[3];
            if (!strongest(bar))
                return;
            float mv[3];
            MulVec(cov, bar, mv);
            const float lam = Dot(bar, mv);
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    cov[a][b] -= lam * bar[a] * bar[b];
            if (!strongest(side))
                return;
            // Split along the barrel: the half that is wider across holds the grip.
            float bMin = 1e30f, bMax = -1e30f;
            for (int i = 0; i < n; ++i)
            {
                const float b = Dot(pts[i], bar);
                bMin = b < bMin ? b : bMin;
                bMax = b > bMax ? b : bMax;
            }
            const float bMid = (bMin + bMax) * 0.5f;
            float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
            for (int i = 0; i < n; ++i)
            {
                const int half = Dot(pts[i], bar) > bMid ? 1 : 0;
                const float u = Dot(pts[i], side);
                lo[half] = u < lo[half] ? u : lo[half];
                hi[half] = u > hi[half] ? u : hi[half];
            }
            const int rear = hi[1] - lo[1] > hi[0] - lo[0] ? 1 : 0;
            const float frontMid = (lo[1 - rear] + hi[1 - rear]) * 0.5f;
            const float gripSign = hi[rear] - frontMid > frontMid - lo[rear] ? 1.0f : -1.0f;
            const float barSign = rear == 1 ? -1.0f : 1.0f;
            float at[3] = {};
            int atCount = 0;
            for (int i = 0; i < n; ++i)
                if ((Dot(pts[i], bar) > bMid ? 1 : 0) == rear)
                {
                    for (int k = 0; k < 3; ++k)
                        at[k] += pts[i][k];
                    ++atCount;
                }
            for (int k = 0; k < 3; ++k)
            {
                g_barrel[k] = bar[k] * barSign;
                g_gripDown[k] = side[k] * gripSign;
                g_gripAt[k] = at[k] / atCount;
            }
            g_gunLength = bMax - bMin;
            g_gunOk = true;
            {
                const int slot = GunSlotForLength(g_gunLength);
                memcpy(g_lastAt[slot], g_gripAt, sizeof(g_gripAt));
                memcpy(g_lastBarrel[slot], g_barrel, sizeof(g_barrel));
                memcpy(g_lastDown[slot], g_gripDown, sizeof(g_gripDown));
                g_haveSlot[slot] = true;
                g_lastSlot = slot;
                // tools/grip_tool.py reads these (the handgun's line keeps its old start).
                static const char* const kName[GunSlots] = {"handgun", "shotgun", "grenade gun"};
                DCVR_LOG_FIRST(40, "hands: %s frame exact: barrel (%.5f %.5f %.5f), grip down (%.5f %.5f %.5f), "
                                   "grip at (%.3f %.3f %.3f), length %.1f",
                               kName[slot], g_barrel[0], g_barrel[1], g_barrel[2], g_gripDown[0], g_gripDown[1],
                               g_gripDown[2], g_gripAt[0], g_gripAt[1], g_gripAt[2], g_gunLength);
            }
            Log("hands: gun mesh %p, %d vertices: barrel (%.2f %.2f %.2f), grip down (%.2f %.2f %.2f), grip at (%.0f %.0f %.0f), "
                "length %.0f",
                mesh, n, g_barrel[0], g_barrel[1], g_barrel[2], g_gripDown[0], g_gripDown[1], g_gripDown[2], g_gripAt[0],
                g_gripAt[1], g_gripAt[2], bMax - bMin);
        }

        // Left-handed: the chest, the root, reflected about her middle (the plane through
        // its pivot across her right axis); every bone built from it is reflected with it.
        void MirrorChest()
        {
            float m[3][3], n[3] = {}, out[3][3];
            ReadMatrix(g_chest, m);
            for (int i = 0; i < 3; ++i)
                n[i] = m[i][0];
            if (!Norm(n))
                return;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    float v = m[i][j];
                    for (int k = 0; k < 3; ++k)
                        v -= 2.0f * n[i] * n[k] * m[k][j];
                    out[i][j] = v;
                }
            WriteMatrix(g_chest, out);
        }

        // Sprinting and aiming lean her body, and the eyes stay where they are, so the neck
        // came out from under the headset (burst 5892). The whole body slides on the
        // ground to keep it there: the chest is the root, everything follows from it.
        void PlaceBody()
        {
            if (!g_headBone)
                return;
            float t[3], m[3][3], l[3], neck[3];
            ReadTrans(g_chest, t);
            ReadMatrix(g_chest, m);
            ReadLocal(g_headBone, l);
            MulVec(m, l, neck);
            // How far the view looks down: its forward (view z) along world down.
            const float tip = g_down[2] > 0.0f ? g_down[2] : 0.0f;
            const float back = kNeckBack + kLookDownBack * tip;
            g_chestDrop = kLookDownDrop * tip;
            // The lean: the neck turned toward where it belongs on the ground (looking down
            // aside), at most kLeanMax.
            float d[3], want[3];
            for (int i = 0; i < 3; ++i)
                d[i] = g_headPos[i] - g_fwd[i] * kNeckBack - (t[i] + neck[i]);
            float k = Dot(d, g_down);
            for (int i = 0; i < 3; ++i)
                want[i] = neck[i] + d[i] - g_down[i] * k;
            float axis[3];
            Cross(neck, want, axis);
            const float sinA = Length(axis), cosA = Dot(neck, want);
            float angle = atan2f(sinA, cosA);
            angle = angle > kLeanMax ? kLeanMax : angle;
            g_leanOn = false;
            if (g_hips && angle > 0.002f && Norm(axis))  // no hips: nothing could take it back
            {
                const float c = cosf(angle), sn = sinf(angle), u = 1.0f - c;
                float(*r)[3] = g_lean;
                r[0][0] = u * axis[0] * axis[0] + c;
                r[0][1] = u * axis[0] * axis[1] - sn * axis[2];
                r[0][2] = u * axis[0] * axis[2] + sn * axis[1];
                r[1][0] = u * axis[0] * axis[1] + sn * axis[2];
                r[1][1] = u * axis[1] * axis[1] + c;
                r[1][2] = u * axis[1] * axis[2] - sn * axis[0];
                r[2][0] = u * axis[0] * axis[2] - sn * axis[1];
                r[2][1] = u * axis[1] * axis[2] + sn * axis[0];
                r[2][2] = u * axis[2] * axis[2] + c;
                float turned[3][3], n2[3];
                MulMat(g_lean, m, turned);
                WriteMatrix(g_chest, turned);
                MulVec(g_lean, neck, n2);
                memcpy(neck, n2, sizeof(n2));
                g_leanOn = true;
            }
            // What is left, with the look-down's step back, slides the body.
            for (int i = 0; i < 3; ++i)
                d[i] = g_headPos[i] - g_fwd[i] * back - (t[i] + neck[i]);
            k = Dot(d, g_down);
            for (int i = 0; i < 3; ++i)
                t[i] += d[i] - g_down[i] * k + g_down[i] * g_chestDrop;
            WriteTrans(g_chest, t);
        }

        // The hips and legs as the animation had them under the chest: without the chest's
        // lean and drop, so the feet stay put.
        void PlaceHips()
        {
            float t[3], c[3];
            ReadTrans(g_hips, t);
            if (g_leanOn)
            {
                float m[3][3], back[3][3], rt[3][3], rel[3], q[3];
                ReadTrans(g_chest, c);
                ReadMatrix(g_hips, m);
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        rt[i][j] = g_lean[j][i];
                MulMat(rt, m, back);
                WriteMatrix(g_hips, back);
                for (int i = 0; i < 3; ++i)
                    rel[i] = t[i] - c[i];
                MulVec(rt, rel, q);
                for (int i = 0; i < 3; ++i)
                    t[i] = c[i] + q[i];
            }
            for (int i = 0; i < 3; ++i)
                t[i] -= g_down[i] * g_chestDrop;
            WriteTrans(g_hips, t);
        }

        // The gun's frame (the grip tool's G0) in the view's space from the gun hand's controller, as
        // PlaceHand gives it to the hand: columns right (= barrel x grip down, mirrored), up, barrel.
        bool GunFrameView(float o[3], float r[3][3])
        {
            if (!g_hand[1] || !g_gunOk)
                return false;
            const float (*rc)[3] = g_rot[1];
            const float x[3] = {rc[0][0], rc[1][0], rc[2][0]}, d0[3] = {rc[0][1], rc[1][1], rc[2][1]},
                        f0[3] = {rc[0][2], rc[1][2], rc[2][2]};
            float b[3], d[3], g[3], fwd[3], dn[3], third[3];
            GunPoseNow(b, d, g);
            const float upm = VrUnitsPerMetre();
            for (int i = 0; i < 3; ++i)
            {
                fwd[i] = x[i] * b[0] - d0[i] * b[1] - f0[i] * b[2];
                dn[i] = x[i] * d[0] - d0[i] * d[1] - f0[i] * d[2];
                o[i] = g_pos[1][i] + (x[i] * g[0] - d0[i] * g[1] - f0[i] * g[2]) * upm;
            }
            if (!Norm(fwd))
                return false;
            const float k = Dot(dn, fwd);
            for (int i = 0; i < 3; ++i)
                dn[i] -= fwd[i] * k;
            if (!Norm(dn))
                return false;
            Cross(fwd, dn, third);
            for (int i = 0; i < 3; ++i)
            {
                r[i][0] = g_mirror ? -third[i] : third[i];
                r[i][1] = -dn[i];
                r[i][2] = fwd[i];
            }
            return true;
        }

        // Two hands on the gun (grip tool): the off hand's bone where grip.ini puts it on the gun.
        bool PlaceOffHand()
        {
            float pm[3][3], pt[3], o[3], r[3][3];
            if (!VrTwoHandOn() || !GripOffHand(pm, pt) || !GunFrameView(o, r))
                return false;
            MulMat(r, pm, g_offM);
            float w[3];
            MulVec(r, pt, w);
            for (int i = 0; i < 3; ++i)
                g_wrist[0][i] = o[i] + w[i];
            return true;
        }

        // The hand's matrix and wrist position for this build.
        void PlaceHand(int side)
        {
            if (side == 0)
            {
                g_offOn = PlaceOffHand();
                if (g_offOn)
                    return;
            }
            float c[3] = {g_pos[side][0], g_pos[side][1], g_pos[side][2]};
            const float (*rc)[3] = g_rot[side];
            // Controller axes in view space: columns right, down, forward.
            float fwd[3] = {rc[0][2], rc[1][2], rc[2][2]}, dn[3] = {rc[0][1], rc[1][1], rc[2][1]};
            if (side == 1)
            {
                // The gun against the controller (step 120, gun_setup.h): the recorded grip, or the Gun
                // angle setting's tilt (the same as before). Controller axes (x right, y up, z back) into
                // the view: right x - down y - forward z.
                float b[3], d[3], g[3];
                GunPoseNow(b, d, g);
                const float r[3] = {rc[0][0], rc[1][0], rc[2][0]}, f0[3] = {fwd[0], fwd[1], fwd[2]}, d0[3] = {dn[0], dn[1], dn[2]};
                const float upm = VrUnitsPerMetre();
                for (int i = 0; i < 3; ++i)
                {
                    fwd[i] = r[i] * b[0] - d0[i] * b[1] - f0[i] * b[2];
                    dn[i] = r[i] * d[0] - d0[i] * d[1] - f0[i] * d[2];
                    c[i] += (r[i] * g[0] - d0[i] * g[1] - f0[i] * g[2]) * upm;
                }
                Norm(fwd);
                Norm(dn);
                FindGun(*(const void* const*)(g_arm[1].bone[2] + 0x3C));
            }
            memcpy(g_handFwd[side], fwd, sizeof(fwd));
            memcpy(g_handDn[side], dn, sizeof(dn));
            if (side == 1 && g_gunOk)
            {
                float third[3], gunThird[3];
                Cross(fwd, dn, third);
                if (g_mirror)
                    for (int i = 0; i < 3; ++i)
                        third[i] = -third[i];
                Cross(g_barrel, g_gripDown, gunThird);
                const float v[3][3] = {{fwd[0], dn[0], third[0]}, {fwd[1], dn[1], third[1]}, {fwd[2], dn[2], third[2]}};
                const float lt[3][3] = {{g_barrel[0], g_barrel[1], g_barrel[2]},
                                        {g_gripDown[0], g_gripDown[1], g_gripDown[2]},
                                        {gunThird[0], gunThird[1], gunThird[2]}};
                MulMat(v, lt, g_handM[1]);
                float grip[3];
                MulVec(g_handM[1], g_gripAt, grip);
                for (int i = 0; i < 3; ++i)
                    g_wrist[1][i] = c[i] - grip[i];
                // The grip tool's hand against the gun (a custom gun only: the game's own is drawn from this
                // bone and would move with it): the bone turned and moved by it, so the forearm ends where the
                // posed hand's wrist is, not where the game's hand was.
                const int slot = GunSlotForLength(g_gunLength);
                g_gripOn = g_config.customModels && g_config.gunModel && GunModelReady(slot) &&
                           GripHandCorrection(g_gripW, g_gripWt);
                if (g_gripOn)
                {
                    float m[3][3], wt[3];
                    MulMat(g_handM[1], g_gripW, m);
                    MulVec(g_handM[1], g_gripWt, wt);
                    memcpy(g_handM[1], m, sizeof(m));
                    for (int i = 0; i < 3; ++i)
                        g_wrist[1][i] += wt[i];
                }
                return;
            }
            for (int i = 0; i < 3; ++i)
                g_wrist[side][i] = c[i] - fwd[i] * kPalm;
        }

        // Shoulder and wrist known: the elbow, bent down and outward, and the upper arm
        // turned to it, keeping what the animation gave it otherwise.
        void PlaceUpperArm(int side)
        {
            uint8_t* upper = g_arm[side].bone[0];
            float s[3], l1[3], l2[3];
            ReadTrans(upper, s);
            ReadLocal(g_arm[side].bone[1], l1);
            ReadLocal(g_arm[side].bone[2], l2);
            const float scale = g_config.fpArmScale < 0.5f ? 0.5f : g_config.fpArmScale;
            g_upperK[side] = 1.0f;
            const float a1 = Length(l1) * scale, a2 = Length(l2) * scale;
            float to[3] = {g_wrist[side][0] - s[0], g_wrist[side][1] - s[1], g_wrist[side][2] - s[2]};
            float d = Length(to);
            if (!Norm(to) || a1 < 1.0f || a2 < 1.0f)
                return;
            const float dMax = (a1 + a2) * 0.999f, dMin = fabsf(a1 - a2) * 1.01f + 1.0f;
            d = d > dMax ? dMax : (d < dMin ? dMin : d);
            const float along = (a1 * a1 - a2 * a2 + d * d) / (2.0f * d);
            const float h2 = a1 * a1 - along * along;
            const float h = h2 > 0.0f ? sqrtf(h2) : 0.0f;
            const float sideSign = (side == 1) != g_mirror ? 1.0f : -1.0f;  // outward, on the side it is on
            float pole[3] = {g_down[0] + 0.6f * sideSign, g_down[1], g_down[2]};
            const float k = Dot(pole, to);
            for (int i = 0; i < 3; ++i)
                pole[i] -= to[i] * k;
            if (!Norm(pole))
                return;
            // A hand held on the gun (2026-11-09, captures 1259 / 1339: the off hand's wrist bent hard under the
            // pistol): its turn is set, so the elbow goes where the forearm runs along the hand's own line and the
            // wrist stays straight. Of the elbow's circle about shoulder-to-wrist that one is opposite the hand
            // line's part square to it (forearm = wrist - elbow lines up with the hand). Weighted by how much of
            // the hand line is square to that axis, with the elbow-down-and-out pole kept a little, so an arm
            // reaching along the hand's line keeps its natural bend; never more than square to it.
            // The line the forearm should follow is half the hand's and half the real controller's pointing line (as
            // a free hand's: it sits along the controller), so how the controller is held moves the elbow too.
            const float (*hm)[3] = side == 1 && g_gunOk ? g_handM[1] : (side == 0 && g_offOn ? g_offM : nullptr);
            if (hm)
            {
                float lineLocal[3] = {l2[0], l2[1], l2[2]}, line[3];
                if (Norm(lineLocal))
                {
                    MulVec(hm, lineLocal, line);
                    const float (*rc)[3] = g_rot[side];
                    for (int i = 0; i < 3; ++i)
                        line[i] = line[i] * (1.0f - kElbowControllerShare) + rc[i][2] * kElbowControllerShare;
                    Norm(line);
                    const float kl = Dot(line, to);
                    float want[3];
                    for (int i = 0; i < 3; ++i)
                        want[i] = -(line[i] - to[i] * kl);
                    float p[3];
                    for (int i = 0; i < 3; ++i)
                        p[i] = want[i] + pole[i] * kStraightWristKeep;
                    float pn[3] = {p[0], p[1], p[2]};
                    if (Norm(pn))
                    {
                        const float back = Dot(pn, pole);
                        if (back < 0.0f)
                            for (int i = 0; i < 3; ++i)
                                pn[i] -= pole[i] * back;  // not against the natural bend: at most square to it
                        if (Norm(pn))
                            memcpy(pole, pn, sizeof(pole));
                    }
                }
                // Never folded in (capture 1157, Low grip: the off elbow came in across her chest): the elbow keeps
                // at least kElbowOutMin of its circle's outward side (her body's right for her right arm), out
                // being square to shoulder-to-wrist.
                float outP[3], body[3];
                Cross(g_down, g_fwd, body);  // her right on the ground
                for (int i = 0; i < 3; ++i)
                    outP[i] = body[i] * sideSign;
                const float ko = Dot(outP, to);
                for (int i = 0; i < 3; ++i)
                    outP[i] -= to[i] * ko;
                const bool haveOut = Norm(outP);
                if (haveOut)
                {
                    const float a = Dot(pole, outP);
                    if (a < kElbowOutMin)
                    {
                        float rest[3];
                        for (int i = 0; i < 3; ++i)
                            rest[i] = pole[i] - outP[i] * a;
                        if (!Norm(rest))
                            Cross(to, outP, rest);
                        const float k2 = sqrtf(1.0f - kElbowOutMin * kElbowOutMin);
                        for (int i = 0; i < 3; ++i)
                            pole[i] = rest[i] * k2 + outP[i] * kElbowOutMin;
                        Norm(pole);
                    }
                }
                // Never above the gun (its grip, at the gun hand's controller): of the elbow's circle, the point
                // nearest the wanted one that is not higher, on the outward side when one of the two is; the
                // circle's lowest point if all of it is higher.
                float u[3] = {pole[0], pole[1], pole[2]}, v[3];
                Cross(to, u, v);
                const float gunDown = Dot(g_pos[1], g_down);
                const float base = Dot(s, g_down) + along * Dot(to, g_down);
                const float du = Dot(u, g_down), dv = Dot(v, g_down);
                const float amp = h * sqrtf(du * du + dv * dv);
                if (g_hand[1] && base + h * du < gunDown && amp > 1e-3f)
                {
                    const float phi = atan2f(dv, du);  // the lowest point's angle
                    const float c = (gunDown - base) / amp;
                    float theta = phi;
                    if (c <= 1.0f)
                    {
                        const float w = acosf(c < -1.0f ? -1.0f : c);
                        float t1 = phi - w, t2 = phi + w;
                        const auto wrap = [](float a) {
                            while (a > kPi)
                                a -= 2.0f * kPi;
                            while (a < -kPi)
                                a += 2.0f * kPi;
                            return a;
                        };
                        t1 = wrap(t1);
                        t2 = wrap(t2);
                        theta = fabsf(t1) < fabsf(t2) ? t1 : t2;
                        if (haveOut)
                        {
                            // The outward one if only one of them is outward enough.
                            const auto outOf = [&](float t) {
                                return cosf(t) * Dot(u, outP) + sinf(t) * Dot(v, outP);
                            };
                            const float v1 = outOf(t1), v2 = outOf(t2);
                            const bool o1 = v1 >= kElbowOutMin - 1e-4f, o2 = v2 >= kElbowOutMin - 1e-4f;
                            if (o1 != o2)
                                theta = o1 ? t1 : t2;
                            else if (!o1)
                                theta = v1 > v2 ? t1 : t2;  // both in: the less so
                        }
                    }
                    for (int i = 0; i < 3; ++i)
                        pole[i] = u[i] * cosf(theta) + v[i] * sinf(theta);
                }
            }
            const float e[3] = {to[0] * along + pole[0] * h, to[1] * along + pole[1] * h, to[2] * along + pole[2] * h};
            float m[3][3], cur[3], r[3][3], stretched[3][3];
            ReadMatrix(upper, m);
            MulVec(m, l1, cur);
            RotBetween(cur, e, r);
            MulMat(r, m, g_upperR[side]);
            memcpy(g_upperAxis[side], l1, sizeof(l1));
            Norm(g_upperAxis[side]);
            g_upperK[side] = scale;
            Stretch(g_upperR[side], g_upperAxis[side], scale, stretched);
            WriteMatrix(upper, stretched);
        }

        // The game placed the forearm at the elbow from the upper arm. Its far end goes
        // to the wrist exactly, even past the arm's reach: the hand stays on the controller.
        void PlaceForearm(int side)
        {
            uint8_t* fore = g_arm[side].bone[1];
            float t[3], l[3], m[3][3], cur[3], r[3][3], stretched[3][3], end[3];
            ReadTrans(fore, t);
            ReadLocal(g_arm[side].bone[2], l);
            ReadMatrix(fore, m);
            if (g_upperK[side] != 1.0f)
                Unstretch(m, g_upperR[side], g_upperAxis[side], g_upperK[side]);
            MulVec(m, l, cur);
            const float want[3] = {g_wrist[side][0] - t[0], g_wrist[side][1] - t[1], g_wrist[side][2] - t[2]};
            RotBetween(cur, want, r);
            MulMat(r, m, g_foreR[side]);
            memcpy(g_foreAxis[side], l, sizeof(l));
            const bool axis = Norm(g_foreAxis[side]);
            g_foreK[side] = axis ? g_upperK[side] : 1.0f;
            Stretch(g_foreR[side], g_foreAxis[side], g_foreK[side], stretched);
            WriteMatrix(fore, stretched);
            MulVec(stretched, l, end);
            for (int i = 0; i < 3; ++i)
                t[i] = g_wrist[side][i] - end[i];
            WriteTrans(fore, t);
        }

        void PlaceHandBone(int side)
        {
            uint8_t* hand = g_arm[side].bone[2];
            if (side == 1 && g_gunOk)
            {
                WriteMatrix(hand, g_handM[1]);
                return;
            }
            if (side == 0 && g_offOn)
            {
                WriteMatrix(hand, g_offM);
                return;
            }
            // No gun in it: the whole hand follows the controller (step 89; it took only
            // the direction, so it never rolled with the wrist). The hand's line is its
            // offset from the forearm. Its other axis is the one the gun hand gives:
            // local +z is its back, as the gun's grip runs along -z (log, step 81).
            float along[3], dn[3] = {0.0f, 0.0f, -1.0f}, third[3];
            ReadLocal(hand, along);
            if (!Norm(along))
                return;
            const float k = Dot(dn, along);
            for (int i = 0; i < 3; ++i)
                dn[i] -= along[i] * k;
            if (!Norm(dn))
                return;
            Cross(along, dn, third);
            const float* cf = g_handFwd[side];
            const float* cd = g_handDn[side];
            float ct[3];
            Cross(cf, cd, ct);
            if (g_mirror)
                for (int i = 0; i < 3; ++i)
                    ct[i] = -ct[i];
            const float v[3][3] = {{cf[0], cd[0], ct[0]}, {cf[1], cd[1], ct[1]}, {cf[2], cd[2], ct[2]}};
            const float lt[3][3] = {{along[0], along[1], along[2]}, {dn[0], dn[1], dn[2]}, {third[0], third[1], third[2]}};
            float out[3][3];
            MulMat(v, lt, out);
            WriteMatrix(hand, out);
        }
    }

    void HandsSetArms(const uint8_t* const arms[2][3], const uint8_t* chest, const uint8_t* head, const uint8_t* hips)
    {
        g_hips = (uint8_t*)hips;
        g_chest = (uint8_t*)chest;
        g_headBone = (uint8_t*)head;
        g_haveArms = false;
        g_gunMesh = nullptr;
        g_gunOk = false;
        // The gun is a rigid mesh on the right hand.
        const int right = *(const void* const*)(arms[1][2] + 0x3C) || !*(const void* const*)(arms[0][2] + 0x3C) ? 1 : 0;
        for (int a = 0; a < 2; ++a)
        {
            Arm& arm = g_arm[a == right ? 1 : 0];
            for (int b = 0; b < 3; ++b)
                arm.bone[b] = (uint8_t*)arms[a][b];
        }
        g_haveArms = true;
        float l1[2][3], l2[2][3];
        for (int s = 0; s < 2; ++s)
        {
            ReadLocal(g_arm[s].bone[1], l1[s]);
            ReadLocal(g_arm[s].bone[2], l2[s]);
        }
        Log("hands: arms found; upper arm and forearm lengths left %.0f %.0f, right %.0f %.0f", Length(l1[0]), Length(l2[0]),
            Length(l1[1]), Length(l2[1]));
    }

    void HandsBeginBuild(const int16_t* viewRows, float pull, float fwdX, float fwdZ)
    {
        g_on = false;
        if (!g_haveArms)
            return;
        g_mirror = g_config.leftHanded != 0;
        for (int side = 0; side < 2; ++side)
        {
            g_hand[side] = VrHeadCameraHand(g_mirror ? 1 - side : side, g_pos[side], g_rot[side]);
            g_pos[side][2] += pull;
            g_on = g_on || g_hand[side];
        }
        for (int i = 0; i < 3; ++i)
        {
            g_down[i] = viewRows[i * 3 + 1] / 4096.0f;
            g_fwd[i] = (viewRows[i * 3] * fwdX + viewRows[i * 3 + 2] * fwdZ) / 4096.0f;
            g_headPos[i] = i == 2 ? pull : 0.0f;
        }
        DCVR_LOG_FIRST(1, "hands: tracked (left %d, right %d), controller right at view (%.0f %.0f %.0f)", g_hand[0], g_hand[1],
                       g_pos[1][0], g_pos[1][1], g_pos[1][2]);
    }

    void HandsEndBuild()
    {
        g_on = false;
        g_mirror = false;
    }

    int HandsGunSlotNow()
    {
        return g_lastSlot;
    }

    bool HandsGunFrame(int slot, float at[3], float barrel[3], float down[3])
    {
        if (slot < 0 || slot >= GunSlots || !g_haveSlot[slot])
            return false;
        memcpy(at, g_lastAt[slot], sizeof(g_lastAt[slot]));
        memcpy(barrel, g_lastBarrel[slot], sizeof(g_lastBarrel[slot]));
        memcpy(down, g_lastDown[slot], sizeof(g_lastDown[slot]));
        return true;
    }

    namespace
    {
        // Step 135: outside first person nothing places the arm, so the grip's correction on the hand alone
        // left it off the forearm's end (about 4 cm and 12 degrees on the sci-fi warrior: captures 1271, 965).
        // There the hand stays on its bone and a custom gun takes the correction's inverse, so the grip still
        // fits. Only with a custom gun: the game's own is drawn from the bone and cannot be moved.
        bool GripOnGunOnly(const uint8_t* bone, int slot, float w[3][3], float wt[3])
        {
            return g_config.gripHandOnArm && !g_on && bone && !BoneHasGrip(bone) && g_config.customModels &&
                   g_config.gunModel && slot >= 0 && slot < GunSlots && GunModelReady(slot) &&
                   GripHandCorrection(w, wt);
        }
    }

    bool HandsGripApplied(const uint8_t* bone)
    {
        float w[3][3], wt[3];
        return BoneHasGrip(bone) || GripOnGunOnly(bone, g_lastSlot, w, wt);
    }

    bool HandsMirrored()
    {
        return g_on && g_mirror;
    }

    bool HandsGunSkip(const void* mesh, const uint8_t* bone)
    {
        if (!g_config.customModels || !g_config.gunModel || g_config.vrEyeFrames)
            return false;
        FindGun(mesh);
        // The weapon by its length (weapon packs): a pack for that slot replaces it.
        const int slot = g_gunOk ? GunSlotForLength(g_gunLength) : GunPistol;
        if (!g_gunOk || !GunModelReady(slot))
            return false;
        g_gunBuilt.slot = slot;
        // From the hand bone, tracked or not, so it holds in every camera.
        float m[3][3], t[3], grip[3];
        ReadMatrix(bone, m);
        ReadTrans(bone, t);
        float gw[3][3], gwt[3];
        const bool inBone = BoneHasGrip(bone);
        const bool gunOnly = !inBone && GripOnGunOnly(bone, slot, gw, gwt);
        if (gunOnly)
            DCVR_LOG_FIRST(1, "hands: outside first person the hand stays on the forearm; the gun takes the grip");
        if (inBone)
        {
            memcpy(gw, g_gripW, sizeof(gw));
            memcpy(gwt, g_gripWt, sizeof(gwt));
        }
        if (inBone || gunOnly)
        {
            // The bone has the grip's correction X W: the gun goes where X puts it (m W^T, t - m W^T wt).
            // Outside first person the bone is plain and the hand stays on it: the same move takes the gun
            // to where the grip has it against the hand.
            float mt[3][3], u[3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    mt[i][j] = gw[j][i];
            float x[3][3];
            MulMat(m, mt, x);
            memcpy(m, x, sizeof(x));
            MulVec(m, gwt, u);
            for (int i = 0; i < 3; ++i)
                t[i] -= u[i];
        }
        MulVec(m, g_gripAt, grip);
        MulVec(m, g_barrel, g_gunBuilt.fwd);
        MulVec(m, g_gripDown, g_gunBuilt.dn);
        Cross(g_gunBuilt.fwd, g_gunBuilt.dn, g_gunBuilt.third);
        for (int i = 0; i < 3; ++i)
            g_gunBuilt.pos[i] = t[i] + grip[i];
        g_gunBuilt.tick = GetTickCount();
        return true;
    }

    void HandsGunLatch()
    {
        g_gunPose = g_gunBuilt;
    }

    int HandsGunPoseSlot()
    {
        return g_gunPose.slot;
    }

    bool HandsGunPose(float pos[3], float fwd[3], float dn[3], float third[3])
    {
        if (!g_gunPose.tick || GetTickCount() - g_gunPose.tick > kGunHoldMs)
            return false;
        memcpy(pos, g_gunPose.pos, sizeof(g_gunPose.pos));
        memcpy(fwd, g_gunPose.fwd, sizeof(g_gunPose.fwd));
        memcpy(dn, g_gunPose.dn, sizeof(g_gunPose.dn));
        memcpy(third, g_gunPose.third, sizeof(g_gunPose.third));
        return true;
    }

    void HandsBone(uint8_t* bone)
    {
        if (!g_on)
            return;
        if (bone == g_chest)
        {
            g_chestDrop = 0.0f;
            g_leanOn = false;
            if (g_mirror)
                MirrorChest();
            PlaceBody();
        }
        else if (bone == g_hips && (g_chestDrop != 0.0f || g_leanOn))
            PlaceHips();
        for (int side = 0; side < 2; ++side)
        {
            if (!g_hand[side])
                continue;
            if (bone == g_arm[side].bone[0])
            {
                PlaceHand(side);
                PlaceUpperArm(side);
            }
            else if (bone == g_arm[side].bone[1])
                PlaceForearm(side);
            else if (bone == g_arm[side].bone[2])
                PlaceHandBone(side);
        }
    }
}
