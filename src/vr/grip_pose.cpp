#include "grip_pose.h"
#include "gun_model.h"
#include "gun_setup.h"
#include "hands.h"
#include "vr_session.h"
#include "../common/config.h"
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
        const float kD2R = 3.14159265f / 180.0f;
        const DWORD kCheckMs = 500;

        struct Rigid
        {
            float m[3][3], t[3];
        };

        char g_body[MAX_PATH] = "";
        char g_section[MAX_PATH] = "";
        FILETIME g_stamp = {};
        bool g_have = false;      // the section is in the file
        DWORD g_checked = 0;
        // As read: reference placement, the hand, trigger (degrees), fingers (degrees).
        float g_reference[6], g_hand[6], g_triggerDeg;
        // Off-hand styles (2026-11-09): the unprefixed off_hand / support / off_* keys are one, "<name>:" in front
        // another (the pistol's teacup:, low:, wrist:). As read, and as last worked out.
        const int kMaxStyles = 4;
        struct Style
        {
            char name[16];          // "" for the unprefixed keys
            float off[6], support[3];
            bool haveOff, haveSupport;
            float offM[3][3], offT[3], supportCtrl[3];
        };
        Style g_styles[kMaxStyles];
        int g_styleCount = 0;
        volatile int g_style = 0;   // the one in use: picked by the off hand's spot when it takes the gun
        volatile DWORD g_supportTick = 0;
        float g_handW[3][3], g_handWt[3];
        volatile DWORD g_handTick = 0;
        GripPose g_pose = {};
        // When the off hands were last worked out.
        volatile DWORD g_offTick = 0;
        const DWORD kOffHoldMs = 300;
        const char* const kSlotName[GunSlots] = {"", "shotgun", "grenade_gun"};

        void MulMM(const float a[3][3], const float b[3][3], float o[3][3])
        {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
        }

        void MulMV(const float m[3][3], const float v[3], float o[3])
        {
            for (int i = 0; i < 3; ++i)
                o[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2];
        }

        Rigid Compose(const Rigid& a, const Rigid& b)
        {
            Rigid c;
            MulMM(a.m, b.m, c.m);
            MulMV(a.m, b.t, c.t);
            for (int i = 0; i < 3; ++i)
                c.t[i] += a.t[i];
            return c;
        }

        Rigid Inverse(const Rigid& a)
        {
            Rigid c;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    c.m[i][j] = a.m[j][i];
            MulMV(c.m, a.t, c.t);
            for (int i = 0; i < 3; ++i)
                c.t[i] = -c.t[i];
            return c;
        }

        bool Norm(float a[3])
        {
            const float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (l < 1e-6f)
                return false;
            for (int i = 0; i < 3; ++i)
                a[i] /= l;
            return true;
        }

        // The game's gun frame in the hand bone's space.
        bool Frame0(int slot, Rigid* g)
        {
            float at[3], f[3], d[3];
            if (!HandsGunFrame(slot, at, f, d) || !Norm(f))
                return false;
            const float k = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
            for (int i = 0; i < 3; ++i)
                d[i] -= f[i] * k;
            if (!Norm(d))
                return false;
            const float r[3] = {f[1] * d[2] - f[2] * d[1], f[2] * d[0] - f[0] * d[2], f[0] * d[1] - f[1] * d[0]};
            for (int i = 0; i < 3; ++i)
            {
                g->m[i][0] = r[i];
                g->m[i][1] = -d[i];
                g->m[i][2] = f[i];
                g->t[i] = at[i];
            }
            return true;
        }

        // [up forward side tilt yaw roll], in the gun frame.
        Rigid Local(const float p[6])
        {
            Rigid local;
            GripEuler(p[3], p[4], p[5], local.m);
            local.t[0] = p[2];
            local.t[1] = p[0];
            local.t[2] = p[1];
            return local;
        }

        Rigid Placed(const Rigid& g0, const float p[6])
        {
            return Compose(g0, Local(p));
        }

        int Numbers(const char* s, float* out, int n)
        {
            int k = 0;
            char* end = nullptr;
            while (k < n)
            {
                const float v = strtof(s, &end);
                if (end == s)
                    break;
                out[k++] = v;
                s = end;
            }
            return k;
        }

        Style* StyleNamed(const char* name, size_t len)
        {
            for (int i = 0; i < g_styleCount; ++i)
                if (strlen(g_styles[i].name) == len && _strnicmp(g_styles[i].name, name, len) == 0)
                    return &g_styles[i];
            if (g_styleCount >= kMaxStyles || len >= sizeof(g_styles[0].name))
                return nullptr;
            Style& s = g_styles[g_styleCount++];
            memset(&s, 0, sizeof(s));
            memcpy(s.name, name, len);
            s.name[len] = 0;
            return &s;
        }

        void Read(const char* path)
        {
            // The style in use stays across a reload (the tool saving while she holds the gun).
            char was[16];
            snprintf(was, sizeof(was), "%s", g_style >= 0 && g_style < g_styleCount ? g_styles[g_style].name : "");
            g_have = false;
            g_styleCount = 0;
            g_style = 0;
            g_pose.count = 0;
            snprintf(g_pose.offPrefix, sizeof(g_pose.offPrefix), "%s", "");
            char buf[64];
            if (!GetPrivateProfileStringA(g_section, "hand", "", buf, sizeof(buf), path))
                return;
            if (Numbers(buf, g_hand, 6) != 6)
            {
                Log("grip: [%s] hand is not six numbers -- no grip", g_section);
                return;
            }
            GetPrivateProfileStringA(g_section, "reference", "", buf, sizeof(buf), path);
            if (Numbers(buf, g_reference, 6) != 6)
                memset(g_reference, 0, sizeof(g_reference));
            GetPrivateProfileStringA(g_section, "trigger", "15", buf, sizeof(buf), path);
            if (Numbers(buf, &g_triggerDeg, 1) != 1)
                g_triggerDeg = 15.0f;
            static char keys[8192];
            const DWORD n = GetPrivateProfileStringA(g_section, nullptr, "", keys, sizeof(keys), path);
            for (const char* k = keys; k < keys + n && *k; k += strlen(k) + 1)
            {
                // A style's off_hand / support.
                const char* colon = strchr(k, ':');
                const char* rest = colon ? colon + 1 : k;
                const size_t plen = colon ? (size_t)(colon - k) : 0;
                const bool isOff = _stricmp(rest, "off_hand") == 0, isSupport = _stricmp(rest, "support") == 0;
                if (isOff || isSupport)
                {
                    Style* s = StyleNamed(k, plen);
                    if (s && GetPrivateProfileStringA(g_section, k, "", buf, sizeof(buf), path))
                    {
                        if (isOff)
                            s->haveOff = Numbers(buf, s->off, 6) == 6;
                        else
                            s->haveSupport = Numbers(buf, s->support, 3) == 3;
                    }
                    continue;
                }
                const char* u = strrchr(k, '_');
                float v[3];
                if (g_pose.count >= 80 || !u || u == k || strlen(k) >= sizeof(g_pose.key[0]) ||
                    !GetPrivateProfileStringA(g_section, k, "", buf, sizeof(buf), path) || Numbers(buf, v, 3) != 3)
                    continue;
                snprintf(g_pose.key[g_pose.count], sizeof(g_pose.key[0]), "%s", k);
                for (int i = 0; i < 3; ++i)
                    g_pose.value[g_pose.count][i] = v[i] * kD2R;
                ++g_pose.count;
            }
            g_pose.trigger = g_triggerDeg * kD2R;
            g_have = true;
            for (int i = 0; i < g_styleCount; ++i)
                if (_stricmp(g_styles[i].name, was) == 0)
                    g_style = i;
            char list[96] = "";
            for (int i = 0; i < g_styleCount; ++i)
                if (g_styles[i].haveOff && strlen(list) + strlen(g_styles[i].name) + 12 < sizeof(list))
                {
                    strcat(list, list[0] ? ", " : "");
                    strcat(list, g_styles[i].name[0] ? g_styles[i].name : "one");
                    strcat(list, g_styles[i].haveSupport ? "" : " (no spot)");
                }
            Log("grip: [%s] from %s -- hand (%.1f %.1f %.1f, %.1f %.1f %.1f deg), %d finger joints, trigger %.1f deg, "
                "off hand %s",
                g_section, path, g_hand[0], g_hand[1], g_hand[2], g_hand[3], g_hand[4], g_hand[5], g_pose.count,
                g_triggerDeg, list[0] ? list : "none");
        }

        bool Fresh(DWORD tick)
        {
            return tick && (int)(GetTickCount() - tick) <= (int)kOffHoldMs;  // signed: the stamp is "| 1" (132f)
        }
    }

    void GripEuler(float tilt, float yaw, float roll, float out[3][3])
    {
        const float cp = cosf(tilt * kD2R), sp = sinf(tilt * kD2R), cy = cosf(yaw * kD2R), sy = sinf(yaw * kD2R);
        const float cr = cosf(roll * kD2R), sr = sinf(roll * kD2R);
        const float r[3] = {1, 0, 0}, u[3] = {0, 1, 0}, f[3] = {0, 0, 1};
        float f1[3], u1[3], f2[3], r2[3], r3[3], u3[3];
        for (int i = 0; i < 3; ++i)
        {
            f1[i] = f[i] * cp + u[i] * sp;
            u1[i] = u[i] * cp - f[i] * sp;
        }
        for (int i = 0; i < 3; ++i)
        {
            f2[i] = f1[i] * cy - r[i] * sy;
            r2[i] = r[i] * cy + f1[i] * sy;
        }
        for (int i = 0; i < 3; ++i)
        {
            r3[i] = r2[i] * cr - u1[i] * sr;
            u3[i] = u1[i] * cr + r2[i] * sr;
        }
        for (int i = 0; i < 3; ++i)
        {
            out[i][0] = r3[i];
            out[i][1] = u3[i];
            out[i][2] = f2[i];
        }
    }

    bool GripHandCorrection(float m[3][3], float t[3])
    {
        const DWORD tick = g_handTick;
        if (!tick || (int)(GetTickCount() - tick) > (int)kOffHoldMs)  // signed, as below (132f)
            return false;
        memcpy(m, g_handW, sizeof(g_handW));
        memcpy(t, g_handWt, sizeof(g_handWt));
        return true;
    }

    bool GripSupportSpot(float out[3])
    {
        const int k = g_style;
        if (!Fresh(g_supportTick) || k < 0 || k >= g_styleCount || !g_styles[k].haveSupport)
            return false;
        memcpy(out, g_styles[k].supportCtrl, sizeof(g_styles[k].supportCtrl));
        return true;
    }

    bool GripPickSupport(const float off[3], float out[3])
    {
        if (!Fresh(g_supportTick))
            return false;
        int best = -1;
        float bd = 0.0f;
        for (int i = 0; i < g_styleCount; ++i)
        {
            if (!g_styles[i].haveSupport)
                continue;
            float d2 = 0.0f;
            for (int a = 0; a < 3; ++a)
            {
                const float d = g_styles[i].supportCtrl[a] - off[a];
                d2 += d * d;
            }
            if (best < 0 || d2 < bd)
            {
                best = i;
                bd = d2;
            }
        }
        if (best < 0)
            return false;
        if (best != g_style)
        {
            g_style = best;
            Log("grip: off-hand style %s (%.0f cm from its spot)", g_styles[best].name[0] ? g_styles[best].name : "one",
                sqrtf(bd) * 100.0f);
        }
        memcpy(out, g_styles[best].supportCtrl, sizeof(g_styles[best].supportCtrl));
        return true;
    }

    bool GripOffHand(float m[3][3], float t[3])
    {
        const int k = g_style;
        if (!Fresh(g_offTick) || k < 0 || k >= g_styleCount || !g_styles[k].haveOff)
            return false;
        if (m)
            memcpy(m, g_styles[k].offM, sizeof(g_styles[k].offM));
        if (t)
            memcpy(t, g_styles[k].offT, sizeof(g_styles[k].offT));
        return true;
    }

    void GripPlaceGun(float pos[3], float fwd[3], float dn[3], float third[3])
    {
        GunPlace p;
        GunModelPlacement(GunPistol, &p);
        GripPlaceGunAt(p, pos, fwd, dn, third);
    }

    void GripPlaceGunAt(const GunPlace& c, float pos[3], float fwd[3], float dn[3], float third[3])
    {
        float e[3][3];
        GripEuler(c.tilt, c.yaw, c.roll, e);
        float r[3], u[3], f[3];
        for (int i = 0; i < 3; ++i)
        {
            r[i] = third[i];
            u[i] = -dn[i];
            f[i] = fwd[i];
            pos[i] += r[i] * c.side + u[i] * c.up + f[i] * c.forward;
        }
        for (int i = 0; i < 3; ++i)
        {
            third[i] = r[i] * e[0][0] + u[i] * e[1][0] + f[i] * e[2][0];
            dn[i] = -(r[i] * e[0][1] + u[i] * e[1][1] + f[i] * e[2][1]);
            fwd[i] = r[i] * e[0][2] + u[i] * e[1][2] + f[i] * e[2][2];
        }
    }

    void GripSetBodyPack(const char* folder)
    {
        snprintf(g_body, sizeof(g_body), "%s", folder ? folder : "");
        g_section[0] = 0;
        g_have = false;
    }

    const GripPose* GripCurrent()
    {
        if (!g_body[0] || !g_config.gripPose)
            return nullptr;
        // The gun in her hand and its section: the pack's folder, or "game"; the long guns' with their slot's
        // name in front.
        const int slot = HandsGunSlotNow();
        if (slot < 0 || slot >= GunSlots)
            return nullptr;
        const char* pack = g_config.customModels && g_config.gunModel && GunModelReady(slot) ? GunModelPackName(slot) : "";
        char want[MAX_PATH];
        if (slot == GunPistol)
            snprintf(want, sizeof(want), "%s", pack[0] ? pack : "game");
        else
            snprintf(want, sizeof(want), "%s:%s", kSlotName[slot], pack[0] ? pack : "game");
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\grip.ini", g_body);
        const DWORD now = GetTickCount();
        if (strcmp(want, g_section) != 0 || now - g_checked > kCheckMs)
        {
            g_checked = now;
            WIN32_FILE_ATTRIBUTE_DATA a;
            const bool exists = GetFileAttributesExA(path, GetFileExInfoStandard, &a) != 0;
            const FILETIME stamp = exists ? a.ftLastWriteTime : FILETIME{};
            if (strcmp(want, g_section) != 0 || CompareFileTime(&stamp, &g_stamp) != 0)
            {
                snprintf(g_section, sizeof(g_section), "%s", want);
                g_stamp = stamp;
                if (exists)
                    Read(path);
                else
                    g_have = false;
            }
        }
        if (!g_have)
        {
            g_offTick = 0;
            g_supportTick = 0;
            g_handTick = 0;
            return nullptr;
        }
        Rigid g0;
        if (!Frame0(slot, &g0))
            return nullptr;
        float p[6] = {0, 0, 0, 0, 0, 0};
        if (pack[0])
        {
            GunPlace gp;
            GunModelPlacement(slot, &gp);
            const float q[6] = {gp.up, gp.forward, gp.side, gp.tilt, gp.yaw, gp.roll};
            memcpy(p, q, sizeof(p));
        }
        Rigid hand;
        GripEuler(g_hand[3], g_hand[4], g_hand[5], hand.m);
        for (int i = 0; i < 3; ++i)
            hand.t[i] = g_hand[i];
        const Rigid w = Compose(Compose(Placed(g0, p), hand), Inverse(Placed(g0, g_reference)));
        memcpy(g_pose.w, w.m, sizeof(w.m));
        memcpy(g_pose.wt, w.t, sizeof(w.t));
        memcpy(g_handW, w.m, sizeof(w.m));
        memcpy(g_handWt, w.t, sizeof(w.t));
        g_handTick = GetTickCount() | 1;
        // Each style's off hand bone in G0: Local(now) Local(reference)^-1 [Euler(off), xyz] B, B the right hand
        // bone's axes in G0 (G0's rotation transposed); its support spot into the gun hand controller's frame
        // (tools/grip_tool.html toCtrl): G0's columns there are barrel x down, -down, barrel (gun_setup.cpp
        // GunPoseNow), its origin the grip offset.
        const Rigid rd = Compose(Local(p), Inverse(Local(g_reference)));
        Rigid b;
        for (int i = 0; i < 3; ++i)
        {
            b.t[i] = 0.0f;
            for (int j = 0; j < 3; ++j)
                b.m[i][j] = g0.m[j][i];
        }
        float gb[3], gd[3], gg[3];
        GunPoseNow(gb, gd, gg);
        const float gr[3] = {gb[1] * gd[2] - gb[2] * gd[1], gb[2] * gd[0] - gb[0] * gd[2], gb[0] * gd[1] - gb[1] * gd[0]};
        const float upm = VrUnitsPerMetre();
        bool anyOff = false, anySupport = false;
        for (int k = 0; k < g_styleCount; ++k)
        {
            Style& st = g_styles[k];
            if (st.haveOff)
            {
                Rigid q;
                GripEuler(st.off[3], st.off[4], st.off[5], q.m);
                for (int i = 0; i < 3; ++i)
                    q.t[i] = st.off[i];
                const Rigid o = Compose(Compose(rd, q), b);
                memcpy(st.offM, o.m, sizeof(o.m));
                memcpy(st.offT, o.t, sizeof(o.t));
                anyOff = true;
            }
            if (st.haveSupport)
            {
                float s[3];
                MulMV(rd.m, st.support, s);
                for (int i = 0; i < 3; ++i)
                    s[i] += rd.t[i];
                for (int i = 0; i < 3; ++i)
                    st.supportCtrl[i] = gg[i] + (gr[i] * s[0] - gd[i] * s[1] + gb[i] * s[2]) / (upm > 1.0f ? upm : 1.0f);
                anySupport = true;
                DCVR_LOG_FIRST(10, "grip: [%s] %s support spot (%.3f %.3f %.3f) m in the gun hand's frame", g_section,
                               st.name[0] ? st.name : "the", st.supportCtrl[0], st.supportCtrl[1], st.supportCtrl[2]);
            }
        }
        g_offTick = anyOff ? GetTickCount() | 1 : 0;
        g_supportTick = anySupport ? GetTickCount() | 1 : 0;
        // The off hand's fingers: the style in use's keys ("<name>:off_thumb_1").
        {
            const int k = g_style;
            const char* name = k >= 0 && k < g_styleCount ? g_styles[k].name : "";
            snprintf(g_pose.offPrefix, sizeof(g_pose.offPrefix), "%s%s", name, name[0] ? ":" : "");
        }
        return &g_pose;
    }
}
