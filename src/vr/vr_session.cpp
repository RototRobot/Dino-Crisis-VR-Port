// Adapted from the Tomb Raider: Underworld VR mod's vr_session.cpp (same
// author): runtime loading, init and recentring are unchanged in substance;
// the game-space conversions are rewritten for the GTE's axes.

#include "vr_session.h"
#include "problems.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "openvr.h"

namespace dcvr
{
    namespace
    {
        typedef uint32_t(__cdecl* PFN_InitInternal2)(vr::EVRInitError*, vr::EVRApplicationType, const char*);
        typedef void(__cdecl* PFN_ShutdownInternal)();
        typedef void*(__cdecl* PFN_GetGenericInterface)(const char*, vr::EVRInitError*);
        typedef bool(__cdecl* PFN_IsHmdPresent)();
        typedef const char*(__cdecl* PFN_ErrorText)(vr::EVRInitError);

        HMODULE g_dll = nullptr;
        PFN_InitInternal2 p_init = nullptr;
        PFN_ShutdownInternal p_shutdown = nullptr;
        PFN_GetGenericInterface p_interface = nullptr;
        PFN_IsHmdPresent p_hmdPresent = nullptr;
        PFN_ErrorText p_errorText = nullptr;

        vr::IVRSystem* g_system = nullptr;
        vr::IVRCompositor* g_compositor = nullptr;
        bool g_ready = false;
        bool g_tried = false;

        // Rigid transforms, column-vector (p' = R p + t), metres, OpenVR's
        // tracking axes (x right, y up, z back).
        struct Rigid
        {
            float r[3][3];
            float t[3];
        };

        Rigid Identity()
        {
            Rigid a = {};
            a.r[0][0] = a.r[1][1] = a.r[2][2] = 1.0f;
            return a;
        }

        Rigid From34(const vr::HmdMatrix34_t& m)
        {
            Rigid a;
            for (int i = 0; i < 3; ++i)
            {
                for (int j = 0; j < 3; ++j)
                    a.r[i][j] = m.m[i][j];
                a.t[i] = m.m[i][3];
            }
            return a;
        }

        Rigid Mul(const Rigid& a, const Rigid& b)
        {
            Rigid c;
            for (int i = 0; i < 3; ++i)
            {
                for (int j = 0; j < 3; ++j)
                    c.r[i][j] = a.r[i][0] * b.r[0][j] + a.r[i][1] * b.r[1][j] + a.r[i][2] * b.r[2][j];
                c.t[i] = a.r[i][0] * b.t[0] + a.r[i][1] * b.t[1] + a.r[i][2] * b.t[2] + a.t[i];
            }
            return c;
        }

        Rigid Inverse(const Rigid& a)
        {
            Rigid c;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    c.r[i][j] = a.r[j][i];
            for (int i = 0; i < 3; ++i)
                c.t[i] = -(c.r[i][0] * a.t[0] + c.r[i][1] * a.t[1] + c.r[i][2] * a.t[2]);
            return c;
        }

        float g_tan[2][4] = {};
        uint32_t g_eyeW = 0, g_eyeH = 0;
        Rigid g_eyeToHead[2] = {Identity(), Identity()};
        Rigid g_head = Identity();          // head -> seated space
        Rigid g_originInverse = Identity(); // seated space -> recentred room
        Rigid g_origin = Identity();        // the recentred origin (before the height offset)

        // Game units per real metre: world_scale 2 = the world twice as big (the
        // player small), 0.5 = half size (a giant) -- eye separation and head
        // movement scale together (step 63).
        float Upm()
        {
            // Diorama view (2026-11-22): its own scale while on; world_scale is left as the player set it.
            const float w = g_config.diorama ? g_config.dioramaScale : g_config.worldScale;
            const float s = w < 0.05f ? 0.05f : w;
            return g_config.vrUnitsPerMetre / s;
        }
        // Step 175 (user, capture 4094: in Diorama the game's text, inventory and menus were at her scale, tiny):
        // 2D screens and text keep the life-size scale (world_scale), Diorama or not.
        float UiUpm()
        {
            const float s = g_config.worldScale < 0.05f ? 0.05f : g_config.worldScale;
            return g_config.vrUnitsPerMetre / s;
        }
        Rigid g_roomToEye[2] = {Identity(), Identity()};  // cached per pose
        bool g_poseValid = false;
        Rigid g_hand[2] = {Identity(), Identity()};  // controllers -> seated space
        bool g_handValid[2] = {false, false};
        bool g_recenterPending = true;

        // Step 110: with 90 Hz eye frames the poses are written on the eye thread and read on the
        // game and scene threads; this lock covers each write and each copy taken by another thread.
        // The per-vertex mappings (VrHeadCameraToEye and the like) take none: only the thread that
        // waits for the poses draws the eyes.
        CRITICAL_SECTION g_poseLock;
        INIT_ONCE g_poseLockOnce = INIT_ONCE_STATIC_INIT;

        BOOL CALLBACK InitPoseLock(PINIT_ONCE, PVOID, PVOID*)
        {
            InitializeCriticalSection(&g_poseLock);
            return TRUE;
        }

        struct PoseLock
        {
            PoseLock()
            {
                InitOnceExecuteOnce(&g_poseLockOnce, InitPoseLock, nullptr, nullptr);
                EnterCriticalSection(&g_poseLock);
            }
            ~PoseLock() { LeaveCriticalSection(&g_poseLock); }
        };

        void UpdateEyes()
        {
            // Height offset (metres, + = view higher): the origin moves down.
            Rigid o = g_origin;
            o.t[1] -= g_config.diorama ? g_config.dioramaHeight : g_config.heightOffset;
            g_originInverse = Inverse(o);
            for (int i = 0; i < 2; ++i)
                g_roomToEye[i] = Inverse(Mul(Mul(g_originInverse, g_head), g_eyeToHead[i]));
        }

        void RecenterNow()
        {
            // Straight ahead = the head's heading, level; origin = the head.
            const float fx = -g_head.r[0][2], fz = -g_head.r[2][2];
            const float len = sqrtf(fx * fx + fz * fz);
            Rigid origin = Identity();
            if (len > 1e-4f)
            {
                const float s = -fx / len, c = -fz / len;
                origin.r[0][0] = c;
                origin.r[0][2] = s;
                origin.r[2][0] = -s;
                origin.r[2][2] = c;
            }
            for (int i = 0; i < 3; ++i)
                origin.t[i] = g_head.t[i];
            g_origin = origin;
            UpdateEyes();
            Log("vr: recentred (head at %.2f, %.2f, %.2f m)", g_head.t[0], g_head.t[1], g_head.t[2]);
        }

        bool LoadDll()
        {
            char path[MAX_PATH];
            snprintf(path, sizeof(path), "%s\\openvr_api.dll", g_dllDir);
            g_dll = LoadLibraryExA(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (!g_dll)
                g_dll = LoadLibraryA("openvr_api.dll");
            if (!g_dll)
            {
                Log("vr: openvr_api.dll not found beside the game or on the path -- staying flat");
                return false;
            }
            p_init = (PFN_InitInternal2)GetProcAddress(g_dll, "VR_InitInternal2");
            p_shutdown = (PFN_ShutdownInternal)GetProcAddress(g_dll, "VR_ShutdownInternal");
            p_interface = (PFN_GetGenericInterface)GetProcAddress(g_dll, "VR_GetGenericInterface");
            p_hmdPresent = (PFN_IsHmdPresent)GetProcAddress(g_dll, "VR_IsHmdPresent");
            p_errorText = (PFN_ErrorText)GetProcAddress(g_dll, "VR_GetVRInitErrorAsEnglishDescription");
            if (!p_init || !p_shutdown || !p_interface)
            {
                Log("vr: openvr_api.dll is missing the entry points we need");
                return false;
            }
            return true;
        }
    }

    bool VrInit()
    {
        if (g_ready || g_tried)
            return g_ready;
        g_tried = true;
        if (!g_config.vrEnabled)
        {
            Log("vr: disabled in dcvr.ini");
            return false;
        }
        if (!LoadDll())
            return false;
        if (p_hmdPresent && !p_hmdPresent())
        {
            Log("vr: no headset detected -- staying flat");
            return false;
        }
        vr::EVRInitError err = vr::VRInitError_None;
        p_init(&err, vr::VRApplication_Scene, nullptr);
        if (err != vr::VRInitError_None)
        {
            Log("vr: VR_Init failed: %s", p_errorText ? p_errorText(err) : "unknown error");
            return false;
        }
        g_system = (vr::IVRSystem*)p_interface(vr::IVRSystem_Version, &err);
        g_compositor = (vr::IVRCompositor*)p_interface(vr::IVRCompositor_Version, &err);
        if (!g_system || !g_compositor)
        {
            Log("vr: could not get %s / %s", vr::IVRSystem_Version, vr::IVRCompositor_Version);
            p_shutdown();
            g_system = nullptr;
            g_compositor = nullptr;
            return false;
        }

        g_system->GetRecommendedRenderTargetSize(&g_eyeW, &g_eyeH);
        const uint32_t w = g_eyeW, h = g_eyeH;
        static float rawTops[2], rawBottoms[2];  // step 194: logged below
        for (int i = 0; i < 2; ++i)
        {
            const vr::EVREye e = i == 0 ? vr::Eye_Left : vr::Eye_Right;
            float rawTop = 0.0f, rawBottom = 0.0f;
            g_system->GetProjectionRaw(e, &g_tan[i][0], &g_tan[i][1], &rawTop, &rawBottom);
            // Step 191 (0.0.1 Preview, a Quest user: a fisheye / warped view; the TRL mod's Quest 3 fix, 2026-10-05):
            // OpenVR's raw "bottom" is the tangent to the UPPER edge and "top" to the lower one (Valve's
            // ComposeProjection). Every mapping here works in the game's y-down view as (y - tan[2]) / (tan[3] -
            // tan[2]), so tan[2] must be the upper edge in y-down (-rawBottom) and tan[3] the lower (-rawTop). Equal
            // on a symmetric headset (G2: -1.050 / 1.056, a 0.3 degree error); Quest headsets are strongly
            // asymmetric, which put the picture several degrees off in pitch, swimming as the head moved.
            // Step 194 ([vr] eye_tangent_fix, default 1; user: on a G2 the bottom of the view swam a little after
            // step 191): 0 = the old mapping (raw top / bottom as given), for comparing on one headset.
            rawTops[i] = rawTop;
            rawBottoms[i] = rawBottom;
            g_tan[i][2] = g_config.eyeTangentFix ? -rawBottom : rawTop;
            g_tan[i][3] = g_config.eyeTangentFix ? -rawTop : rawBottom;
            g_eyeToHead[i] = From34(g_system->GetEyeToHeadTransform(e));
        }
        char model[128] = {};
        g_system->GetStringTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_ModelNumber_String,
                                                 model, sizeof(model), nullptr);
        Log("vr: session up (%s), headset '%s'", vr::IVRSystem_Version, model);
        Log("vr: recommended %ux%u per eye, ipd %.1f mm", w, h,
            (g_eyeToHead[1].t[0] - g_eyeToHead[0].t[0]) * 1000.0f);
        for (int i = 0; i < 2; ++i)
        {
            Log("vr: %s eye tangents l=%.4f r=%.4f up=%.4f down=%.4f (y down; raw top %.4f bottom %.4f; eye_tangent_fix %d)",
                i == 0 ? "left " : "right", g_tan[i][0], g_tan[i][1], g_tan[i][2], g_tan[i][3], rawTops[i], rawBottoms[i],
                g_config.eyeTangentFix);
            // Eye-to-head (step 64: stereo felt crossed on another headset): a
            // non-identity rotation means angled displays.
            const Rigid& e = g_eyeToHead[i];
            Log("vr: %s eye to head: t=(%.4f %.4f %.4f) m, rotation rows (%.4f %.4f %.4f | %.4f %.4f %.4f | %.4f %.4f %.4f)",
                i == 0 ? "left " : "right", e.t[0], e.t[1], e.t[2], e.r[0][0], e.r[0][1], e.r[0][2], e.r[1][0], e.r[1][1],
                e.r[1][2], e.r[2][0], e.r[2][1], e.r[2][2]);
        }
        UpdateEyes();
        g_ready = true;
        return true;
    }

    void VrShutdown()
    {
        if (g_ready && p_shutdown)
            p_shutdown();
        g_ready = false;
        g_system = nullptr;
        g_compositor = nullptr;
    }

    bool VrReady()
    {
        return g_ready;
    }

    void* VrCompositor()
    {
        return g_compositor;
    }

    void* VrSystem()
    {
        return g_system;
    }

    void* VrInterface(const char* version)
    {
        if (!g_ready || !p_interface)
            return nullptr;
        vr::EVRInitError err = vr::VRInitError_None;
        void* p = p_interface(version, &err);
        return err == vr::VRInitError_None ? p : nullptr;
    }

    namespace
    {
        volatile bool g_twoHand = false;
        volatile int g_twoHandGun = 1;
        volatile bool g_twoHandPivot = true;  // false for the pistol: it aims from the gun hand alone (132g)
        float g_twoHandSpot[3] = {};
        // Step 132b: where the off hand took hold, in the gun hand's frame (s) and its turn there (rel).
        bool g_grabbed = false;
        float g_grabAt[3] = {};
        float g_grabRel[3][3] = {};

        // Under PoseLock, right after the controllers are read: the gun hand's rotation R becomes Q R, Q the
        // shortest turn taking the grab's direction (R s) onto the off hand's direction from the gun hand;
        // then the off hand is put back where it took hold on the gun (the gun's R' s, turned R' rel).
        void TwoHandPivot()
        {
            const int gun = g_twoHandGun;
            if (!g_twoHand || !g_grabbed || gun < 0 || gun > 1 || !g_handValid[0] || !g_handValid[1])
                return;
            Rigid& g = g_hand[gun];
            Rigid& off = g_hand[1 - gun];
            const float* s = g_grabAt;
            const float sl = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
            struct Fix  // runs on every return: the off hand fixed on the gun
            {
                Rigid& g;
                Rigid& off;
                ~Fix()
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        off.t[i] = g.t[i] + g.r[i][0] * g_grabAt[0] + g.r[i][1] * g_grabAt[1] + g.r[i][2] * g_grabAt[2];
                        for (int j = 0; j < 3; ++j)
                            off.r[i][j] = g.r[i][0] * g_grabRel[0][j] + g.r[i][1] * g_grabRel[1][j] +
                                          g.r[i][2] * g_grabRel[2][j];
                    }
                }
            } fix{g, off};
            if (!g_twoHandPivot || sl < 0.04f)
                return;  // took hold right at the gun hand: no direction to follow
            const Rigid& o = off;
            float a[3], b[3];
            for (int i = 0; i < 3; ++i)
            {
                a[i] = (g.r[i][0] * s[0] + g.r[i][1] * s[1] + g.r[i][2] * s[2]) / sl;
                b[i] = o.t[i] - g.t[i];
            }
            const float bl = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
            if (bl < 0.05f)
                return;  // hands together: no direction
            for (int i = 0; i < 3; ++i)
                b[i] /= bl;
            // Rodrigues: axis a x b, cos = a.b.
            const float v[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
            const float cs = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            if (cs < -0.5f)
                return;  // the off hand behind the grip: leave it
            const float k = 1.0f / (1.0f + cs);
            const float q[3][3] = {
                {cs + v[0] * v[0] * k, v[0] * v[1] * k - v[2], v[0] * v[2] * k + v[1]},
                {v[1] * v[0] * k + v[2], cs + v[1] * v[1] * k, v[1] * v[2] * k - v[0]},
                {v[2] * v[0] * k - v[1], v[2] * v[1] * k + v[0], cs + v[2] * v[2] * k}};
            float r[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    r[i][j] = q[i][0] * g.r[0][j] + q[i][1] * g.r[1][j] + q[i][2] * g.r[2][j];
            memcpy(g.r, r, sizeof(r));
        }
    }

    void VrSetTwoHand(bool on, int gunHand, const float support[3], bool pivot)
    {
        PoseLock lock;
        if (on && !g_twoHand)
        {
            // Taking hold: the off hand's place and turn in the gun hand's frame, from this frame's poses
            // (not yet pivoted). The off hand stays there on the gun until it lets go.
            g_grabbed = gunHand >= 0 && gunHand <= 1 && g_handValid[0] && g_handValid[1];
            if (g_grabbed)
            {
                const Rigid& g = g_hand[gunHand];
                const Rigid& o = g_hand[1 - gunHand];
                for (int i = 0; i < 3; ++i)
                {
                    g_grabAt[i] = g.r[0][i] * (o.t[0] - g.t[0]) + g.r[1][i] * (o.t[1] - g.t[1]) +
                                  g.r[2][i] * (o.t[2] - g.t[2]);
                    for (int j = 0; j < 3; ++j)
                        g_grabRel[i][j] = g.r[0][i] * o.r[0][j] + g.r[1][i] * o.r[1][j] + g.r[2][i] * o.r[2][j];
                }
            }
        }
        g_twoHandGun = gunHand;
        g_twoHandPivot = pivot;
        memcpy(g_twoHandSpot, support, sizeof(g_twoHandSpot));
        g_twoHand = on;
    }

    bool VrTwoHandOn()
    {
        return g_twoHand && g_handValid[0] && g_handValid[1];
    }

    namespace
    {
        void UpdateTextYaw(const float headFwd[3]);  // step 133, below
        void ResetTextYaw();
    }

    void VrSetPoses(const void* poses, unsigned count)
    {
        if (!g_ready || !poses || count <= vr::k_unTrackedDeviceIndex_Hmd)
            return;
        const auto* list = static_cast<const vr::TrackedDevicePose_t*>(poses);
        const vr::TrackedDevicePose_t& hmd = list[vr::k_unTrackedDeviceIndex_Hmd];
        PoseLock lock;
        g_poseValid = hmd.bPoseIsValid && hmd.bDeviceIsConnected;
        if (!g_poseValid)
            return;
        g_head = From34(hmd.mDeviceToAbsoluteTracking);
        // Controllers (the settings menu's laser pointer, step 70).
        for (int hand = 0; hand < 2; ++hand)
        {
            g_handValid[hand] = false;
            const vr::TrackedDeviceIndex_t idx = g_system->GetTrackedDeviceIndexForControllerRole(
                hand == 0 ? vr::TrackedControllerRole_LeftHand : vr::TrackedControllerRole_RightHand);
            if (idx < count && list[idx].bPoseIsValid)
            {
                g_hand[hand] = From34(list[idx].mDeviceToAbsoluteTracking);
                g_handValid[hand] = true;
            }
        }
        TwoHandPivot();
        if (g_recenterPending)
        {
            g_recenterPending = false;
            RecenterNow();
            ResetTextYaw();
        }
        {
            const Rigid h = Mul(g_originInverse, g_head);
            const float f[3] = {-h.r[0][2], -h.r[1][2], -h.r[2][2]};
            UpdateTextYaw(f);
        }
        UpdateEyes();
    }

    bool VrPoseValid()
    {
        return g_poseValid;
    }

    void VrRecenterSoon()
    {
        g_recenterPending = true;
    }

    void VrRecenter()
    {
        // At the next poses, on the thread that waits for them (step 110).
        g_recenterPending = true;
    }

    namespace
    {
        // Step 195 (user: in Diorama the pause menu, map and inventory were too low): the room is lowered by the
        // diorama's raise, which took the game's flat screens down with it. They sit where they would without
        // Diorama (your own height offset still applies).
        float ScreenLift()
        {
            return g_config.diorama ? g_config.dioramaHeight - g_config.heightOffset : 0.0f;
        }

        // Text that follows the head lazily (step 133, [vr] text_follow): the text screen's turn about the
        // room's up. While the head looks within text_follow degrees of it, it stays; past that it turns
        // after the head until it is within 3 degrees again. Updated with each head pose.
        volatile float g_textYaw = 0.0f;
        bool g_textTurning = false;
        DWORD g_textTick = 0;

        void ResetTextYaw()  // a recentre puts straight ahead where the head looks
        {
            g_textYaw = 0.0f;
            g_textTurning = false;
        }

        void UpdateTextYaw(const float headFwd[3])
        {
            const float limit = g_config.vrTextFollowDeg * (3.14159265f / 180.0f);
            const DWORD now = GetTickCount();
            float dt = g_textTick ? (now - g_textTick) / 1000.0f : 0.0f;
            g_textTick = now;
            if (dt > 0.1f)
                dt = 0.1f;
            if (limit <= 0.0f)
            {
                g_textYaw = 0.0f;
                g_textTurning = false;
                return;
            }
            const float l = sqrtf(headFwd[0] * headFwd[0] + headFwd[2] * headFwd[2]);
            if (l < 0.2f)
                return;  // looking straight up or down: no heading
            const float want = atan2f(-headFwd[0], -headFwd[2]);
            float d = want - g_textYaw;
            while (d > 3.14159265f)
                d -= 6.2831853f;
            while (d < -3.14159265f)
                d += 6.2831853f;
            if (fabsf(d) > limit)
                g_textTurning = true;
            if (!g_textTurning)
                return;
            const float step = 3.0f * dt * (fabsf(d) > 0.5f ? fabsf(d) : 0.5f);  // quick when far, gentle near
            float y = g_textYaw + (fabsf(d) <= step ? d : (d > 0.0f ? step : -step));
            if (y > 3.14159265f)
                y -= 6.2831853f;
            if (y < -3.14159265f)
                y += 6.2831853f;
            g_textYaw = y;
            if (fabsf(d) < 0.05f)
                g_textTurning = false;
        }
    }

    void VrTextToEye(int eye, const float p[3], float out[3])
    {
        // As VrCameraToEye, the screen turned by the text's yaw about the room's up first.
        const float upm = UiUpm();
        const float a = g_textYaw, c = cosf(a), s = sinf(a);
        const float r0[3] = {p[0] / upm, -p[1] / upm + ScreenLift(), -p[2] / upm};
        const float q[3] = {c * r0[0] + s * r0[2], r0[1], -s * r0[0] + c * r0[2]};
        const Rigid& roomToEye = g_roomToEye[eye];
        float e[3];
        for (int i = 0; i < 3; ++i)
            e[i] = roomToEye.r[i][0] * q[0] + roomToEye.r[i][1] * q[1] + roomToEye.r[i][2] * q[2] + roomToEye.t[i];
        out[0] = e[0] * upm;
        out[1] = -e[1] * upm;
        out[2] = -e[2] * upm;
    }

    void VrHeadLockedToEye(int eye, const float p[3], float out[3])
    {
        // The head's space is the camera's with y and z flipped; the eye from the head by its own offset only.
        const float upm = UiUpm();
        const float q[3] = {p[0] / upm, -p[1] / upm, -p[2] / upm};
        const Rigid headToEye = Inverse(g_eyeToHead[eye]);
        float e[3];
        for (int i = 0; i < 3; ++i)
            e[i] = headToEye.r[i][0] * q[0] + headToEye.r[i][1] * q[1] + headToEye.r[i][2] * q[2] + headToEye.t[i];
        out[0] = e[0] * upm;
        out[1] = -e[1] * upm;
        out[2] = -e[2] * upm;
    }

    void VrCameraToEye(int eye, const float p[3], float out[3])
    {
        // Camera space (x right, y down, z forward, game units) is OpenVR's
        // room turned 180 degrees about x: flip y and z, and scale to metres.
        const float upm = UiUpm();
        const float q[3] = {p[0] / upm, -p[1] / upm + ScreenLift(), -p[2] / upm};
        const Rigid& roomToEye = g_roomToEye[eye];
        float e[3];
        for (int i = 0; i < 3; ++i)
            e[i] = roomToEye.r[i][0] * q[0] + roomToEye.r[i][1] * q[1] + roomToEye.r[i][2] * q[2] + roomToEye.t[i];
        out[0] = e[0] * upm;
        out[1] = -e[1] * upm;
        out[2] = -e[2] * upm;
    }

    namespace
    {
        Rigid g_headPending = Identity();  // set by the scene thread at its scene draw
        Rigid g_headUsed = Identity();     // latched by the draw thread for the frame it draws
        CRITICAL_SECTION g_headLock;
        bool g_headLockReady = false;

        void HeadLock()
        {
            if (!g_headLockReady)
            {
                InitializeCriticalSection(&g_headLock);
                g_headLockReady = true;
            }
            EnterCriticalSection(&g_headLock);
        }
        Rigid g_usedToEye[2] = {Identity(), Identity()};
        bool g_usedValid = false;
    }

    void VrHeadCameraBegin(float rot[3][3], float trans[3])
    {
        // p_head(OpenVR) = HeadInv * p_cam(OpenVR); the GTE axes are OpenVR's
        // with y and z flipped (D), and game units, not metres.
        Rigid head;
        {
            PoseLock lock;
            head = Mul(g_originInverse, g_head);
        }
        // The camera sweep (step 123): the view turned (yaw about the head's y) and tilted (pitch
        // about its x) on top of the headset.
        {
            float yaw = 0.0f, pitch = 0.0f;
            SweepHeadOffset(&yaw, &pitch);
            if (yaw != 0.0f || pitch != 0.0f)
            {
                const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
                Rigid tilt = Identity();
                // R = Ry(yaw) * Rx(pitch)
                tilt.r[0][0] = cy;  tilt.r[0][1] = sy * sp;  tilt.r[0][2] = sy * cp;
                tilt.r[1][0] = 0;   tilt.r[1][1] = cp;       tilt.r[1][2] = -sp;
                tilt.r[2][0] = -sy; tilt.r[2][1] = cy * sp;  tilt.r[2][2] = cy * cp;
                head = Mul(head, tilt);
            }
        }
        HeadLock();
        g_headPending = head;
        LeaveCriticalSection(&g_headLock);
        g_usedValid = true;
        const Rigid inv = Inverse(head);
        const float d[3] = {1.0f, -1.0f, -1.0f};
        const float upm = Upm();
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
                rot[i][j] = d[i] * inv.r[i][j] * d[j];
            trans[i] = d[i] * inv.t[i] * upm;
        }
    }

    void VrHeadCameraLatch()
    {
        HeadLock();
        g_headUsed = g_headPending;
        LeaveCriticalSection(&g_headLock);
    }

    bool VrHeadCameraHand(int hand, float pos[3], float rot[3][3])
    {
        if (hand < 0 || hand > 1 || !g_handValid[hand])
            return false;
        HeadLock();
        const Rigid head = g_headPending;
        LeaveCriticalSection(&g_headLock);
        Rigid inRoom;
        {
            PoseLock lock;
            inRoom = Mul(g_originInverse, g_hand[hand]);
        }
        const Rigid c = Mul(Inverse(head), inRoom);
        const float d[3] = {1.0f, -1.0f, -1.0f};
        const float upm = Upm();
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
                rot[i][j] = d[i] * c.r[i][j] * d[j];
            pos[i] = d[i] * c.t[i] * upm;
        }
        return true;
    }

    namespace
    {
        // A replayed frame's own snapshot, for the thread replaying it (step 110).
        __declspec(thread) const Rigid* t_headOverride = nullptr;
        static_assert(sizeof(Rigid) == sizeof(VrHeadSnapshot), "the snapshot is a Rigid");
    }

    void VrRoomToHeadCamera(const float room[3], float out[3])
    {
        // The latched head's space (OpenVR axes) from the recentred room, then the GTE's axes in game
        // units, as VrHeadCameraToEye takes them.
        const Rigid& h = t_headOverride ? *t_headOverride : g_headUsed;
        const Rigid inv = Inverse(h);
        float e[3];
        for (int i = 0; i < 3; ++i)
            e[i] = inv.r[i][0] * room[0] + inv.r[i][1] * room[1] + inv.r[i][2] * room[2] + inv.t[i];
        const float upm = Upm();
        out[0] = e[0] * upm;
        out[1] = -e[1] * upm;
        out[2] = -e[2] * upm;
    }

    void VrHeadUsedSnapshot(VrHeadSnapshot* out)
    {
        HeadLock();
        memcpy(out, &g_headUsed, sizeof(*out));
        LeaveCriticalSection(&g_headLock);
    }

    void VrUseHeadSnapshot(const VrHeadSnapshot* s)
    {
        t_headOverride = (const Rigid*)s;
    }

    void VrHeadCameraToEye(int eye, const float p[3], float out[3])
    {
        // eye <- room <- head (snapshot): the pose the game rendered with, to
        // where this eye is now.
        const Rigid c = Mul(g_roomToEye[eye], t_headOverride ? *t_headOverride : g_headUsed);
        const float upm = Upm();
        const float q[3] = {p[0] / upm, -p[1] / upm, -p[2] / upm};
        float e[3];
        for (int i = 0; i < 3; ++i)
            e[i] = c.r[i][0] * q[0] + c.r[i][1] * q[1] + c.r[i][2] * q[2] + c.t[i];
        out[0] = e[0] * upm;
        out[1] = -e[1] * upm;
        out[2] = -e[2] * upm;
        (void)g_usedValid;
        (void)g_usedToEye;
    }

    void VrEyeTangents(int eye, float tan[4])
    {
        memcpy(tan, g_tan[eye], sizeof(g_tan[eye]));
    }

    void VrRecommendedSize(unsigned* width, unsigned* height)
    {
        *width = g_eyeW;
        *height = g_eyeH;
    }

    // ---- Room space for the settings menu (step 70): the recentred room, OpenVR
    // axes (x right, y up, z back), metres -- the frame g_roomToEye maps from.
    bool VrHeadInRoom(float pos[3], float fwd[3])
    {
        PoseLock lock;
        if (!g_poseValid)
            return false;
        const Rigid h = Mul(g_originInverse, g_head);
        for (int i = 0; i < 3; ++i)
        {
            pos[i] = h.t[i];
            fwd[i] = -h.r[i][2];
        }
        return true;
    }

    float VrHeightOffset()
    {
        return g_config.diorama ? g_config.dioramaHeight : g_config.heightOffset;
    }

    float VrUnitsPerMetre()
    {
        return Upm();
    }

    bool VrControllerDown(int hand, float down[3])
    {
        if (hand < 0 || hand > 1 || !g_handValid[hand])
            return false;
        Rigid c;
        {
            PoseLock lock;
            c = Mul(g_originInverse, g_hand[hand]);
        }
        for (int i = 0; i < 3; ++i)
            down[i] = -c.r[i][1];
        return true;
    }

    bool VrControllerAxes(int hand, float pos[3], float x[3], float y[3], float z[3])
    {
        if (hand < 0 || hand > 1 || !g_handValid[hand])
            return false;
        Rigid c;
        {
            PoseLock lock;
            c = Mul(g_originInverse, g_hand[hand]);
        }
        for (int i = 0; i < 3; ++i)
        {
            pos[i] = c.t[i];
            x[i] = c.r[i][0];
            y[i] = c.r[i][1];
            z[i] = c.r[i][2];
        }
        return true;
    }

    bool VrControllerRay(int hand, float pos[3], float dir[3])
    {
        if (hand < 0 || hand > 1 || !g_handValid[hand])
            return false;
        Rigid c;
        {
            PoseLock lock;
            c = Mul(g_originInverse, g_hand[hand]);
        }
        for (int i = 0; i < 3; ++i)
        {
            pos[i] = c.t[i];
            dir[i] = -c.r[i][2];  // controllers point along -z
        }
        return true;
    }

    void VrRoomToEye(int eye, const float p[3], float out[3])
    {
        const Rigid& m = g_roomToEye[eye];
        for (int i = 0; i < 3; ++i)
            out[i] = m.r[i][0] * p[0] + m.r[i][1] * p[1] + m.r[i][2] * p[2] + m.t[i];
    }

    bool VrWindowPlane(int eye, float plane[4])
    {
        if (!g_config.windowView || eye < 0 || eye > 1)
            return false;
        // Kept: room z <= -distance (beyond the window). Room r = R^T (e - t) for eye e = R r + t (metres, OpenVR
        // axes); the stereo path's q is e in game units with y and z flipped: e = (qx, -qy, -qz) / upm.
        // -r_z - D >= 0  =>  -sum_i R[i][2] (e_i - t_i) - D >= 0, times upm:
        const Rigid& m = g_roomToEye[eye];
        const float dist = g_config.windowDistance > 0.2f ? g_config.windowDistance : 0.2f;
        const float upm = Upm();
        plane[0] = -m.r[0][2];
        plane[1] = m.r[1][2];
        plane[2] = m.r[2][2];
        plane[3] = (m.r[0][2] * m.t[0] + m.r[1][2] * m.t[1] + m.r[2][2] * m.t[2] - dist) * upm;
        return true;
    }
}
