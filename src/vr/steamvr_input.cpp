#include "steamvr_input.h"
#include "vr_session.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>

namespace dcvr
{
    namespace
    {
        vr::IVRInput* g_input = nullptr;
        bool g_tried = false;
        vr::VRActionSetHandle_t g_set = vr::k_ulInvalidActionSetHandle;
        enum
        {
            ATrigger,
            ATriggerTouch,
            AGrip,
            AGripClick,
            ALower,
            ALowerTouch,
            AUpper,
            AUpperTouch,
            AStick,
            AStickClick,
            AStickTouch,
            ASkelLeft,
            ASkelRight,
            ACount
        };
        const char* const kAction[ACount] = {
            "trigger", "trigger_touch", "grip", "grip_click", "lower", "lower_touch", "upper",
            "upper_touch", "stick", "stick_click", "stick_touch", "skeleton_left", "skeleton_right"};
        const char* const kType[ACount] = {
            "vector1", "boolean", "vector1", "boolean", "boolean", "boolean", "boolean",
            "boolean", "vector2", "boolean", "boolean", "skeleton", "skeleton"};
        vr::VRActionHandle_t g_action[ACount] = {};
        vr::VRInputValueHandle_t g_hand[2] = {};
        int g_lastLevel[2] = {-1, -1};

        std::string Out(const char* action)
        {
            return std::string("{\"output\": \"/actions/main/in/") + action + "\"}";
        }

        // One controller type's default bindings, both hands the same actions.
        std::string Bindings(const char* type, const char* lower[2], const char* upper[2], const char* stick,
                             const char* stickMode, const char* gripMode)
        {
            std::string s = std::string("{\n \"controller_type\": \"") + type +
                            "\",\n \"name\": \"Dino Crisis VR defaults\",\n \"description\": \"Dino Crisis VR\",\n"
                            " \"bindings\": {\"/actions/main\": {\n  \"sources\": [\n";
            for (int h = 0; h < 2; ++h)
            {
                const std::string hand = std::string("/user/hand/") + (h ? "right" : "left") + "/input/";
                if (h)
                    s += ",\n";
                s += "   {\"path\": \"" + hand + "trigger\", \"mode\": \"trigger\", \"inputs\": {\"pull\": " + Out("trigger") +
                     ", \"touch\": " + Out("trigger_touch") + "}},\n";
                if (!strcmp(gripMode, "trigger"))
                    s += "   {\"path\": \"" + hand + "grip\", \"mode\": \"trigger\", \"inputs\": {\"pull\": " + Out("grip") +
                         ", \"click\": " + Out("grip_click") + "}},\n";
                else
                    s += "   {\"path\": \"" + hand + "grip\", \"mode\": \"button\", \"inputs\": {\"click\": " + Out("grip_click") +
                         "}},\n";
                s += "   {\"path\": \"" + hand + lower[h] + "\", \"mode\": \"button\", \"inputs\": {\"click\": " + Out("lower") +
                     ", \"touch\": " + Out("lower_touch") + "}},\n";
                s += "   {\"path\": \"" + hand + upper[h] + "\", \"mode\": \"button\", \"inputs\": {\"click\": " + Out("upper") +
                     ", \"touch\": " + Out("upper_touch") + "}},\n";
                s += "   {\"path\": \"" + hand + stick + "\", \"mode\": \"" + stickMode + "\", \"inputs\": {\"position\": " +
                     Out("stick") + ", \"click\": " + Out("stick_click") + ", \"touch\": " + Out("stick_touch") + "}}";
            }
            s += "\n  ],\n  \"skeleton\": [\n"
                 "   {\"output\": \"/actions/main/in/skeleton_left\", \"path\": \"/user/hand/left/input/skeleton/left\"},\n"
                 "   {\"output\": \"/actions/main/in/skeleton_right\", \"path\": \"/user/hand/right/input/skeleton/right\"}\n"
                 "  ]\n }}\n}\n";
            return s;
        }

        bool Write(const char* name, const std::string& text, char* path, size_t n)
        {
            snprintf(path, n, "%s\\%s", g_dllDir, name);
            FILE* f = fopen(path, "wb");
            if (!f)
                return false;
            const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
            fclose(f);
            return ok;
        }

        bool WriteFiles(char* manifest, size_t n)
        {
            char path[MAX_PATH];
            const char* xy[2] = {"x", "a"};  // left X, right A (the lower face buttons)
            const char* yb[2] = {"y", "b"};
            const char* pad[2] = {"trackpad", "trackpad"};
            const char* menu[2] = {"application_menu", "application_menu"};
            const char* ab[2] = {"a", "a"};
            const char* bb[2] = {"b", "b"};
            struct
            {
                const char* type;
                const char* file;
                std::string text;
            } binds[] = {
                {"oculus_touch", "dcvr_bind_oculus_touch.json", Bindings("oculus_touch", xy, yb, "joystick", "joystick", "trigger")},
                {"knuckles", "dcvr_bind_knuckles.json", Bindings("knuckles", ab, bb, "thumbstick", "joystick", "trigger")},
                {"holographic_controller", "dcvr_bind_holographic.json",
                 Bindings("holographic_controller", pad, menu, "joystick", "joystick", "button")},
                {"vive_controller", "dcvr_bind_vive.json", Bindings("vive_controller", pad, menu, "trackpad", "trackpad", "button")},
            };
            std::string m = "{\n \"default_bindings\": [\n";
            for (size_t i = 0; i < sizeof(binds) / sizeof(binds[0]); ++i)
            {
                if (!Write(binds[i].file, binds[i].text, path, sizeof(path)))
                    return false;
                m += std::string(i ? ",\n" : "") + "  {\"controller_type\": \"" + binds[i].type + "\", \"binding_url\": \"" +
                     binds[i].file + "\"}";
            }
            m += "\n ],\n \"action_sets\": [{\"name\": \"/actions/main\", \"usage\": \"leftright\"}],\n \"actions\": [\n";
            for (int a = 0; a < ACount; ++a)
            {
                m += std::string(a ? ",\n" : "") + "  {\"name\": \"/actions/main/in/" + kAction[a] + "\", \"type\": \"" + kType[a] + "\"";
                if (a == ASkelLeft || a == ASkelRight)
                    m += std::string(", \"skeleton\": \"/skeleton/hand/") + (a == ASkelLeft ? "left" : "right") + "\"";
                m += "}";
            }
            m += "\n ],\n \"localization\": [{\"language_tag\": \"en_US\", \"/actions/main\": \"Dino Crisis VR\"";
            for (int a = 0; a < ACount; ++a)
                m += std::string(", \"/actions/main/in/") + kAction[a] + "\": \"" + kAction[a] + "\"";
            m += "}]\n}\n";
            return Write("dcvr_actions.json", m, manifest, n);
        }
    }

    bool SvrInputStart()
    {
        if (g_tried)
            return g_input != nullptr;
        g_tried = true;
        if (!g_config.steamvrInput || !VrReady())
            return false;
        vr::IVRInput* in = (vr::IVRInput*)VrInterface(vr::IVRInput_Version);
        char manifest[MAX_PATH];
        if (!in || !WriteFiles(manifest, sizeof(manifest)))
        {
            Log("steamvr input: %s; legacy controller input stays", in ? "could not write the action files" : "no IVRInput");
            return false;
        }
        vr::EVRInputError e = in->SetActionManifestPath(manifest);
        if (e != vr::VRInputError_None)
        {
            Log("steamvr input: SetActionManifestPath failed (%d); legacy controller input stays", (int)e);
            return false;
        }
        bool ok = in->GetActionSetHandle("/actions/main", &g_set) == vr::VRInputError_None;
        for (int a = 0; a < ACount && ok; ++a)
            ok = in->GetActionHandle((std::string("/actions/main/in/") + kAction[a]).c_str(), &g_action[a]) == vr::VRInputError_None;
        ok = ok && in->GetInputSourceHandle("/user/hand/left", &g_hand[0]) == vr::VRInputError_None &&
             in->GetInputSourceHandle("/user/hand/right", &g_hand[1]) == vr::VRInputError_None;
        if (!ok)
        {
            Log("steamvr input: the actions' handles were not found; the controllers will not answer (set steamvr_input = 0)");
            return false;
        }
        g_input = in;
        Log("steamvr input: on (%s); buttons and the hands' skeletons through SteamVR's action system", manifest);
        return true;
    }

    void SvrInputUpdate()
    {
        if (!g_input)
            return;
        vr::VRActiveActionSet_t set = {};
        set.ulActionSet = g_set;
        set.ulRestrictedToDevice = vr::k_ulInvalidInputValueHandle;
        const vr::EVRInputError e = g_input->UpdateActionState(&set, sizeof(set), 1);
        if (e != vr::VRInputError_None)
            DCVR_LOG_FIRST(3, "steamvr input: UpdateActionState failed (%d)", (int)e);
    }

    bool SvrInputState(int phys, vr::VRControllerState_t* st)
    {
        if (!g_input || phys < 0 || phys > 1)
            return false;
        memset(st, 0, sizeof(*st));
        const vr::VRInputValueHandle_t hand = g_hand[phys];
        auto digital = [&](int a) {
            vr::InputDigitalActionData_t d = {};
            return g_input->GetDigitalActionData(g_action[a], &d, sizeof(d), hand) == vr::VRInputError_None && d.bActive &&
                   d.bState;
        };
        bool any = false;
        auto analog = [&](int a, float* x, float* y) {
            vr::InputAnalogActionData_t d = {};
            if (g_input->GetAnalogActionData(g_action[a], &d, sizeof(d), hand) != vr::VRInputError_None || !d.bActive)
                return;
            any = true;
            *x = d.x;
            if (y)
                *y = d.y;
        };
        analog(AStick, &st->rAxis[0].x, &st->rAxis[0].y);
        analog(ATrigger, &st->rAxis[1].x, nullptr);
        analog(AGrip, &st->rAxis[2].x, nullptr);
        const bool gripClick = digital(AGripClick);
        if (gripClick && st->rAxis[2].x < 1.0f && st->rAxis[2].x < 0.01f)
            st->rAxis[2].x = 1.0f;  // a grip with a click only
        auto press = [&](bool on, int button) {
            if (on)
                st->ulButtonPressed |= vr::ButtonMaskFromId((vr::EVRButtonId)button);
        };
        auto touch = [&](bool on, int button) {
            if (on)
                st->ulButtonTouched |= vr::ButtonMaskFromId((vr::EVRButtonId)button);
        };
        press(digital(ALower), vr::k_EButton_A);
        press(digital(AUpper), vr::k_EButton_ApplicationMenu);
        press(gripClick || st->rAxis[2].x > 0.75f, vr::k_EButton_Grip);
        press(digital(AStickClick), vr::k_EButton_Axis0);
        touch(digital(ALowerTouch), vr::k_EButton_A);
        touch(digital(AUpperTouch), vr::k_EButton_ApplicationMenu);
        touch(digital(AStickTouch), vr::k_EButton_Axis0);
        touch(digital(ATriggerTouch), vr::k_EButton_Axis1);
        st->unPacketNum = 1;
        return any || st->ulButtonPressed || st->ulButtonTouched;
    }

    namespace
    {
        // The summary and level; each change of level is logged (step 116: only the first was, at start
        // with the controllers held, so the hands-only level was never seen).
        bool Summary(int phys, vr::VRSkeletalSummaryData_t* s, int* level)
        {
            if (!g_input || phys < 0 || phys > 1)
                return false;
            const vr::VRActionHandle_t a = g_action[phys ? ASkelRight : ASkelLeft];
            vr::InputSkeletalActionData_t d = {};
            if (g_input->GetSkeletalActionData(a, &d, sizeof(d)) != vr::VRInputError_None || !d.bActive)
                return false;
            if (g_input->GetSkeletalSummaryData(a, vr::VRSummaryType_FromDevice, s) != vr::VRInputError_None)
                return false;
            vr::EVRSkeletalTrackingLevel lv = vr::VRSkeletalTracking_Estimated;
            g_input->GetSkeletalTrackingLevel(a, &lv);
            *level = (int)lv;
            if (g_lastLevel[phys] != *level)
            {
                g_lastLevel[phys] = *level;
                Log("steamvr input: %s hand skeleton, tracking %s (curls %.2f %.2f %.2f %.2f %.2f)", phys ? "right" : "left",
                    lv == vr::VRSkeletalTracking_Full ? "full (optical)" :
                    (lv == vr::VRSkeletalTracking_Partial ? "partial (finger sensors)" : "estimated (buttons)"),
                    s->flFingerCurl[0], s->flFingerCurl[1], s->flFingerCurl[2], s->flFingerCurl[3], s->flFingerCurl[4]);
            }
            return true;
        }
    }

    bool SvrInputSkeleton(int phys, vr::VRBoneTransform_t bones[31], float curls[5], float splays[4], int* level)
    {
        vr::VRSkeletalSummaryData_t s = {};
        if (!Summary(phys, &s, level))
            return false;
        const vr::VRActionHandle_t a = g_action[phys ? ASkelRight : ASkelLeft];
        if (g_input->GetSkeletalBoneData(a, vr::VRSkeletalTransformSpace_Model, vr::VRSkeletalMotionRange_WithoutController,
                                         bones, 31) != vr::VRInputError_None)
            return false;
        memcpy(curls, s.flFingerCurl, sizeof(float) * 5);
        memcpy(splays, s.flFingerSplay, sizeof(float) * 4);
        return true;
    }

    bool SvrInputReference(int phys, const vr::VRBoneTransform_t** open, const vr::VRBoneTransform_t** fist)
    {
        static vr::VRBoneTransform_t s_open[2][31], s_fist[2][31];
        static bool s_have[2] = {false, false};
        if (!g_input || phys < 0 || phys > 1)
            return false;
        if (!s_have[phys])
        {
            const vr::VRActionHandle_t a = g_action[phys ? ASkelRight : ASkelLeft];
            if (g_input->GetSkeletalReferenceTransforms(a, vr::VRSkeletalTransformSpace_Model, vr::VRSkeletalReferencePose_OpenHand,
                                                        s_open[phys], 31) != vr::VRInputError_None ||
                g_input->GetSkeletalReferenceTransforms(a, vr::VRSkeletalTransformSpace_Model, vr::VRSkeletalReferencePose_Fist,
                                                        s_fist[phys], 31) != vr::VRInputError_None)
                return false;
            s_have[phys] = true;
            Log("steamvr input: %s hand reference poses read (open hand, fist)", phys ? "right" : "left");
        }
        *open = s_open[phys];
        *fist = s_fist[phys];
        return true;
    }

    bool SvrInputCurls(int phys, float curls[3], int* level)
    {
        vr::VRSkeletalSummaryData_t s = {};
        if (!Summary(phys, &s, level))
            return false;
        curls[0] = s.flFingerCurl[vr::VRFinger_Thumb];
        curls[1] = s.flFingerCurl[vr::VRFinger_Index];
        curls[2] = (s.flFingerCurl[vr::VRFinger_Middle] + s.flFingerCurl[vr::VRFinger_Ring] + s.flFingerCurl[vr::VRFinger_Pinky]) / 3.0f;
        return true;
    }
}
