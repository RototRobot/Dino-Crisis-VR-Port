#include "gun_setup.h"
#include "controller_hands.h"
#include "vr_input.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdio>

namespace dcvr
{
    namespace
    {
        const bool kPoseEnabled = false;  // step 122: set aside; the setup and its key do nothing
        bool g_active = false;
        float g_o[3], g_X[3], g_Y[3], g_Z[3];  // the gun hand's controller when the setup started
        float g_b[3], g_d[3], g_g[3];          // the gun against it then
        DWORD g_recordAt = 0;

        float Dot(const float a[3], const float b[3])
        {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        }

        void Put(const char* key, float v)
        {
            char ini[MAX_PATH], s[32];
            snprintf(ini, sizeof(ini), "%s\\dcvr.ini", g_dllDir);
            snprintf(s, sizeof(s), "%.4f", v);
            WritePrivateProfileStringA("gun_pose", key, s, ini);
        }

        void Record()
        {
            float o[3], X[3], Y[3], Z[3];
            if (!ControllerFrame(VrGunHand(), o, X, Y, Z))
            {
                Log("gun pose: no gun hand to record");
                return;
            }
            // The frozen gun in the room, into the hand's axes now.
            float grip[3], barrel[3], down[3];
            GunSetupFrozen(grip, barrel, down);
            Config& c = g_config;
            const float rel[3] = {grip[0] - o[0], grip[1] - o[1], grip[2] - o[2]};
            const float* axes[3] = {X, Y, Z};
            for (int i = 0; i < 3; ++i)
            {
                c.gunPoseGrip[i] = Dot(axes[i], rel);
                c.gunPoseBarrel[i] = Dot(axes[i], barrel);
                c.gunPoseDown[i] = Dot(axes[i], down);
            }
            float a[5][3];
            c.gunPoseFingers = VrInputFingerAngles(VrGunHand(), a) ? 1 : 0;
            if (c.gunPoseFingers)
                for (int f = 0; f < 5; ++f)
                    for (int k = 0; k < 3; ++k)
                        c.gunPoseAngles[f][k] = a[f][k];
            c.gunPose = 1;
            static const char* const kAxis[3] = {"x", "y", "z"};
            char key[32];
            for (int i = 0; i < 3; ++i)
            {
                snprintf(key, sizeof(key), "grip_%s", kAxis[i]);
                Put(key, c.gunPoseGrip[i]);
                snprintf(key, sizeof(key), "barrel_%s", kAxis[i]);
                Put(key, c.gunPoseBarrel[i]);
                snprintf(key, sizeof(key), "down_%s", kAxis[i]);
                Put(key, c.gunPoseDown[i]);
            }
            Put("fingers", (float)c.gunPoseFingers);
            for (int f = 0; f < 5 && c.gunPoseFingers; ++f)
                for (int k = 0; k < 3; ++k)
                {
                    snprintf(key, sizeof(key), "bend_%d_%d", f, k);
                    Put(key, c.gunPoseAngles[f][k]);
                }
            Put("on", 1.0f);
            Log("gun pose: recorded -- grip (%.3f %.3f %.3f) m, barrel (%.2f %.2f %.2f), down (%.2f %.2f %.2f) in the hand's axes; "
                "fingers %s",
                c.gunPoseGrip[0], c.gunPoseGrip[1], c.gunPoseGrip[2], c.gunPoseBarrel[0], c.gunPoseBarrel[1], c.gunPoseBarrel[2],
                c.gunPoseDown[0], c.gunPoseDown[1], c.gunPoseDown[2], c.gunPoseFingers ? "too (optically tracked)" : "not (no optical tracking)");
        }
    }

    void GunPoseNow(float barrel[3], float down[3], float grip[3])
    {
        // Step 122: the hand posing is set aside -- the Gun angle tilt only, whatever [gun_pose] says.
        const Config& c = g_config;
        if (c.gunPose && kPoseEnabled)
        {
            for (int i = 0; i < 3; ++i)
            {
                barrel[i] = c.gunPoseBarrel[i];
                down[i] = c.gunPoseDown[i];
                grip[i] = c.gunPoseGrip[i];
            }
            return;
        }
        // The Gun angle setting: the barrel tilted down from the controller's pointing line.
        const float a = c.fpGunPitch * 3.14159265f / 180.0f, ca = cosf(a), sa = sinf(a);
        barrel[0] = 0.0f;
        barrel[1] = -sa;
        barrel[2] = -ca;
        down[0] = 0.0f;
        down[1] = -ca;
        down[2] = sa;
        grip[0] = grip[1] = grip[2] = 0.0f;
    }

    bool GunSetupActive()
    {
        return g_active;
    }

    void GunSetupToggle()
    {
        if (!kPoseEnabled)
            return;
        if (g_active)
        {
            g_active = false;
            g_recordAt = 0;
            Log("gun pose setup: off");
            return;
        }
        if (!ControllerFrame(VrGunHand(), g_o, g_X, g_Y, g_Z))
        {
            Log("gun pose setup: the gun hand is not tracked");
            return;
        }
        GunPoseNow(g_b, g_d, g_g);
        g_active = true;
        Log("gun pose setup: on -- the gun stays where it is; hold it with the tracked hand and record");
    }

    void GunSetupKey()
    {
        if (!kPoseEnabled)
            return;
        if (!g_active)
        {
            GunSetupToggle();
            if (g_active)
                MessageBeep(MB_ICONASTERISK);
            return;
        }
        g_recordAt = 0;
        Record();
        MessageBeep(MB_OK);
        g_active = false;
        Log("gun pose setup: saved from the keyboard; Gun pose is now Recorded");
    }

    void GunSetupRecord()
    {
        if (!g_active || g_recordAt)
            return;
        const int s = g_config.poseDelay < 1 ? 1 : (g_config.poseDelay > 60 ? 60 : g_config.poseDelay);
        g_recordAt = GetTickCount() + s * 1000;
        MessageBeep(MB_ICONASTERISK);
        Log("gun pose setup: recording the grip in %d s", s);
    }

    void GunSetupTick()
    {
        if (g_active && g_recordAt && (int)(GetTickCount() - g_recordAt) >= 0)
        {
            g_recordAt = 0;
            Record();
            MessageBeep(MB_OK);
            g_active = false;  // done: the gun goes back into the hand, held the new way
        }
    }

    bool GunSetupFrozen(float grip[3], float barrel[3], float down[3])
    {
        if (!g_active)
            return false;
        for (int i = 0; i < 3; ++i)
        {
            grip[i] = g_o[i] + g_X[i] * g_g[0] + g_Y[i] * g_g[1] + g_Z[i] * g_g[2];
            barrel[i] = g_X[i] * g_b[0] + g_Y[i] * g_b[1] + g_Z[i] * g_b[2];
            down[i] = g_X[i] * g_d[0] + g_Y[i] * g_d[1] + g_Z[i] * g_d[2];
        }
        return true;
    }
}
