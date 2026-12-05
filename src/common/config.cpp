#include "config.h"
#include "log.h"

#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dcvr
{
    Config g_config;
    char g_dllDir[260] = {};

    namespace
    {
        int ReadInt(const char* ini, const char* section, const char* key, int def)
        {
            return (int)GetPrivateProfileIntA(section, key, def, ini);
        }
        // Game actions -> the bits of the game's KEYBOARD input word (its key table:
        // Z 0x10 target, R 0x40 aim, Q 0x80 quick turn, X 0x100 sub screen, Shift 0x200
        // dash, E 0x800 attack, O 0x1000 option, P 0x2000 pause; bit 4+n = button n).
        // The VR buttons go into the keyboard read only (step 58): the game also reads
        // a pad config through the same function and remaps that one through the PAD
        // column, so adding them to both fired two actions per button.
        const struct
        {
            const char* name;
            int button;
        } kActions[] = {{"target", 0}, {"aim", 2},    {"quickturn", 3}, {"subscreen", 4}, {"inventory", 4},
                        {"dash", 5},   {"cancel", 5}, {"attack", 7},    {"select", 7},    {"option", 8},
                        {"pause", 9}};

        // A game action by name or a button number; -1 = none.
        int ActionButton(const char* v, int fallback)
        {
            while (*v == ' ')
                ++v;
            if (!*v)
                return fallback;
            if ((*v >= '0' && *v <= '9') || *v == '-')
                return atoi(v);
            if (_stricmp(v, "none") == 0)
                return -1;
            for (const auto& a : kActions)
                if (_stricmp(v, a.name) == 0)
                    return a.button;
            return fallback;
        }

        int ReadAction(const char* ini, const char* key, int fallback)
        {
            char v[32] = {};
            GetPrivateProfileStringA("controls", key, "", v, sizeof(v), ini);
            char* semi = strchr(v, ';');
            if (semi)
                *semi = 0;
            for (int i = (int)strlen(v) - 1; i >= 0 && (v[i] == ' ' || v[i] == '\t'); --i)
                v[i] = 0;
            return ActionButton(v, fallback);
        }


        float ReadFloat(const char* ini, const char* section, const char* key, float def)
        {
            char buf[64];
            GetPrivateProfileStringA(section, key, "", buf, sizeof(buf), ini);
            return buf[0] ? (float)atof(buf) : def;
        }

        // "x y z" (step 132); kept as it was unless all three read.
        void ReadVec3(const char* ini, const char* section, const char* key, float v[3])
        {
            char buf[96];
            GetPrivateProfileStringA(section, key, "", buf, sizeof(buf), ini);
            float a, b, c;
            if (sscanf(buf, "%f %f %f", &a, &b, &c) == 3)
            {
                v[0] = a;
                v[1] = b;
                v[2] = c;
            }
        }
    }

    void ConfigLoad(const char* dir)
    {
        char ini[MAX_PATH];
        snprintf(ini, sizeof(ini), "%s\\dcvr.ini", dir);
        bool found = GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES;

        Config& c = g_config;
        c.useDxvk = ReadInt(ini, "backend", "use_dxvk", c.useDxvk);
        c.captureKey = ReadInt(ini, "research", "capture_key", c.captureKey);
        c.captureFrame = ReadInt(ini, "research", "capture_frame", c.captureFrame);
        c.captureVerts = ReadInt(ini, "research", "capture_verts", c.captureVerts);
        c.siteStats = ReadInt(ini, "research", "site_stats", c.siteStats);
        c.siteStatsEvery = ReadInt(ini, "research", "site_stats_every", c.siteStatsEvery);
        c.stackScanBytes = ReadInt(ini, "research", "stack_scan_bytes", c.stackScanBytes);

        c.stereoEnabled = ReadInt(ini, "stereo", "enabled", c.stereoEnabled);
        c.stereoIpd = ReadFloat(ini, "stereo", "ipd", c.stereoIpd);
        c.stereoConvergence = ReadFloat(ini, "stereo", "convergence", c.stereoConvergence);
        c.stereoYawTest = ReadFloat(ini, "stereo", "yaw_test_deg", c.stereoYawTest);
        c.keyStereoToggle = ReadInt(ini, "stereo", "key_toggle", c.keyStereoToggle);
        c.keyIpdDown = ReadInt(ini, "stereo", "key_ipd_down", c.keyIpdDown);
        c.keyIpdUp = ReadInt(ini, "stereo", "key_ipd_up", c.keyIpdUp);
        c.keyYawTest = ReadInt(ini, "stereo", "key_yaw_test", c.keyYawTest);

        c.vrEnabled = ReadInt(ini, "vr", "enabled", c.vrEnabled);
        c.vrUnitsPerMetre = ReadFloat(ini, "vr", "units_per_metre", c.vrUnitsPerMetre);
        c.worldScale = ReadFloat(ini, "vr", "world_scale", c.worldScale);
        c.heightOffset = ReadFloat(ini, "vr", "height_offset", c.heightOffset);
        c.diorama = ReadInt(ini, "vr", "diorama", c.diorama);
        c.dioramaScale = ReadFloat(ini, "vr", "diorama_scale", c.dioramaScale);
        c.dioramaHeight = ReadFloat(ini, "vr", "diorama_height", c.dioramaHeight);
        c.windowView = ReadInt(ini, "vr", "window_view", c.windowView);
        c.windowWidth = ReadFloat(ini, "vr", "window_width", c.windowWidth);
        c.windowHeight = ReadFloat(ini, "vr", "window_height", c.windowHeight);
        c.windowDistance = ReadFloat(ini, "vr", "window_distance", c.windowDistance);
        c.windowDrop = ReadFloat(ini, "vr", "window_drop", c.windowDrop);
        c.windowFrame = ReadFloat(ini, "vr", "window_frame", c.windowFrame);
        c.godHands = ReadInt(ini, "vr", "god_hands", c.godHands);
        c.godHandsRegina = ReadInt(ini, "vr", "god_hands_regina", c.godHandsRegina);
        c.godReginaFall = ReadInt(ini, "vr", "god_regina_fall", c.godReginaFall);
        c.godSway = ReadFloat(ini, "vr", "god_sway", c.godSway);
        c.godTurn = ReadInt(ini, "vr", "god_turn", c.godTurn);
        c.godGrips = ReadInt(ini, "vr", "god_grips", c.godGrips);
        c.godRagdoll = ReadInt(ini, "vr", "god_ragdoll", c.godRagdoll);
        c.godReach = ReadFloat(ini, "vr", "god_reach", c.godReach);
        c.godPushDamage = ReadInt(ini, "vr", "god_push_damage", c.godPushDamage);
        c.godPushDistance = ReadFloat(ini, "vr", "god_push_distance", c.godPushDistance);
        c.godResearch = ReadInt(ini, "diag", "god_research", c.godResearch);
        c.vrScreenDepth = ReadFloat(ini, "vr", "screen_depth", c.vrScreenDepth);
        c.vrTextLast = ReadInt(ini, "vr", "text_last", c.vrTextLast);
        c.vrTextDepth = ReadFloat(ini, "vr", "text_depth", c.vrTextDepth);
        c.textBox = ReadInt(ini, "vr", "text_box", c.textBox);
        c.eyeTangentFix = ReadInt(ini, "vr", "eye_tangent_fix", c.eyeTangentFix);
        c.bodyThread = ReadInt(ini, "vr", "body_thread", c.bodyThread);
        c.textFollow = ReadInt(ini, "vr", "text_follow", c.textFollow);
        c.vrTextFollowDeg = ReadFloat(ini, "vr", "text_follow", c.vrTextFollowDeg);
        c.cutsceneSignals = ReadInt(ini, "diag", "cutscene_signals", c.cutsceneSignals);
        c.cutsceneDetect = ReadInt(ini, "vr", "cutscene_detect", c.cutsceneDetect);
        c.keyRecenter = ReadInt(ini, "vr", "key_recenter", c.keyRecenter);
        c.vrSubmitInMenus = ReadInt(ini, "vr", "submit_in_menus", c.vrSubmitInMenus);
        c.vrSubmitMode = ReadInt(ini, "vr", "submit_mode", c.vrSubmitMode);
        c.vrEyeFrames = ReadInt(ini, "vr", "eye_frames", c.vrEyeFrames);
        c.safetyRespectCrashMarker = ReadInt(ini, "safety", "respect_crash_marker", c.safetyRespectCrashMarker);
        c.controlsEnabled = ReadInt(ini, "controls", "enabled", c.controlsEnabled);
        c.videoSkip = ReadInt(ini, "controls", "video_skip", c.videoSkip);
        c.autoCaptureVideo = ReadInt(ini, "research", "auto_capture_video", c.autoCaptureVideo);
        c.padRightLower = ReadAction(ini, "right_lower", c.padRightLower);
        c.padRightUpper = ReadAction(ini, "right_upper", c.padRightUpper);
        c.padLeftLower = ReadAction(ini, "left_lower", c.padLeftLower);
        c.padLeftUpper = ReadAction(ini, "left_upper", c.padLeftUpper);
        c.padLeftGrip = ReadAction(ini, "left_grip", c.padLeftGrip);
        c.padRightGrip = ReadAction(ini, "right_grip", c.padRightGrip);
        c.padLeftTrigger = ReadAction(ini, "left_trigger", c.padLeftTrigger);
        c.padRightTrigger = ReadAction(ini, "right_trigger", c.padRightTrigger);
        c.padLeftStickClick = ReadAction(ini, "left_stick_click", c.padLeftStickClick);
        c.padRightStickClick = ReadAction(ini, "right_stick_click", c.padRightStickClick);
        c.padMoveStick = ReadInt(ini, "controls", "move_stick", c.padMoveStick);
        c.aimGripToggle = ReadInt(ini, "controls", "aim_grip_toggle", c.aimGripToggle);
        c.aimRepress = ReadInt(ini, "controls", "aim_repress", c.aimRepress);
        c.fpAimTurn = ReadInt(ini, "vr", "fp_aim_turn", c.fpAimTurn);
        c.fpGrabThird = ReadInt(ini, "vr", "fp_grab_third", c.fpGrabThird);
        c.quickTurnDoubleClick = ReadInt(ini, "controls", "quickturn_double_click", c.quickTurnDoubleClick);
        ReadVec3(ini, "controls", "support_pistol", c.supportPistol);
        ReadVec3(ini, "controls", "support_shotgun", c.supportShotgun);
        ReadVec3(ini, "controls", "support_grenade_gun", c.supportGrenade);
        c.supportRadius = ReadFloat(ini, "controls", "support_radius", c.supportRadius);
        c.padDeadzone = ReadFloat(ini, "controls", "deadzone", c.padDeadzone);
        c.longPressMs = ReadInt(ini, "controls", "long_press_ms", c.longPressMs);
        c.gamepad = ReadInt(ini, "controls", "gamepad", c.gamepad);
        c.modernChase = ReadInt(ini, "controls", "modern_movement", c.modernChase);
        c.modernFixed = ReadInt(ini, "controls", "modern_movement_fixed", c.modernFixed);
        c.modernMovement = c.modernFixed;
        c.keyModern = ReadInt(ini, "controls", "key_modern", c.keyModern);
        c.modernTurnSpeed = ReadFloat(ini, "controls", "modern_turn_speed", c.modernTurnSpeed);
        c.modernWalkAngle = ReadFloat(ini, "controls", "modern_walk_angle", c.modernWalkAngle);
        {
            // modern_pause_buttons: pad button numbers, comma separated (default 5,7 = RB, RT).
            char list[64] = {};
            GetPrivateProfileStringA("controls", "modern_pause_buttons", "aim", list, sizeof(list), ini);
            int mask = 0;
            for (char* p = list; *p;)
            {
                long b = -1;
                if (*p >= '0' && *p <= '9')
                    b = strtol(p, &p, 10);
                else
                {
                    char name[16] = {};
                    int n = 0;
                    while (*p && *p != ',' && *p != ' ' && n < 15)
                        name[n++] = *p++;
                    b = ActionButton(name, -1);
                }
                if (b >= 0 && b < 12)
                    mask |= 1 << (4 + b);
                while (*p == ',' || *p == ' ')
                    ++p;

            }
            c.modernPauseMask = mask;
        }
        c.keySubmitMode = ReadInt(ini, "vr", "key_submit_mode", c.keySubmitMode);
        c.keyFovTest = ReadInt(ini, "vr", "key_fov_test", c.keyFovTest);
        c.keyGunPose = ReadInt(ini, "vr", "key_gun_pose", c.keyGunPose);
        c.keyCameraSweep = ReadInt(ini, "vr", "key_camera_sweep", c.keyCameraSweep);
        c.quickSave = ReadInt(ini, "save", "quick_save", c.quickSave);
        c.quickSaveSlot = ReadInt(ini, "save", "quick_save_slot", c.quickSaveSlot);
        c.keyQuickSave = ReadInt(ini, "save", "key_quick_save", c.keyQuickSave);
        c.tour = ReadInt(ini, "diag", "tour", c.tour);
        c.lightLog = ReadInt(ini, "diag", "light_log", c.lightLog);
        c.gripHandOnArm = ReadInt(ini, "vr", "grip_hand_on_arm", c.gripHandOnArm);
        c.keyTourNext = ReadInt(ini, "diag", "key_tour_next", c.keyTourNext);
        c.problemDetect = ReadInt(ini, "diag", "problem_detect", c.problemDetect);
        c.autoCaptureProblems = ReadInt(ini, "diag", "auto_capture_problems", c.autoCaptureProblems);
        c.maxProblemCaptures = ReadInt(ini, "diag", "max_problem_captures", c.maxProblemCaptures);
        c.ammoFinder = ReadInt(ini, "diag", "ammo_finder", c.ammoFinder);
        c.stateWatch = ReadInt(ini, "diag", "state_watch", c.stateWatch);
        c.stateWatchGlobals = ReadInt(ini, "diag", "state_watch_globals", c.stateWatchGlobals);
        c.keyCullRect = ReadInt(ini, "vr", "key_cull_rect", c.keyCullRect);
        c.keyHeadCamera = ReadInt(ini, "vr", "key_head_camera", c.keyHeadCamera);
        c.headCameraStart = ReadInt(ini, "vr", "head_camera", c.headCameraStart);
        c.keyChase = ReadInt(ini, "vr", "key_chase", c.keyChase);
        c.keyChaseFlip = ReadInt(ini, "vr", "key_chase_flip", c.keyChaseFlip);
        c.chaseEntity = ReadInt(ini, "vr", "chase_entity", c.chaseEntity);
        c.chaseDistance = ReadFloat(ini, "vr", "chase_distance", c.chaseDistance);
        c.chaseHeight = ReadFloat(ini, "vr", "chase_height", c.chaseHeight);
        c.chaseLookHeight = ReadFloat(ini, "vr", "chase_look_height", c.chaseLookHeight);
        c.chaseLevel = ReadInt(ini, "vr", "chase_level", c.chaseLevel);
        c.chaseTurnMode = ReadInt(ini, "vr", "chase_turn_mode", c.chaseTurnMode);
        c.chaseSmooth = ReadFloat(ini, "vr", "chase_smooth", c.chaseSmooth);
        c.vignetteMode = ReadInt(ini, "comfort", "vignette", c.vignetteMode);
        c.menuDebugOpen = ReadInt(ini, "research", "menu_open_at_start", c.menuDebugOpen);
        c.vignetteStrength = ReadFloat(ini, "comfort", "vignette_strength", c.vignetteStrength);
        c.guideMode = ReadInt(ini, "guide", "mode", c.guideMode);
        c.guidePage = ReadInt(ini, "guide", "page", c.guidePage);
        c.textureFilter = ReadInt(ini, "graphics", "texture_filter", c.textureFilter);
        c.modelLighting = ReadInt(ini, "graphics", "model_lighting", c.modelLighting);
        c.postProcess = ReadInt(ini, "graphics", "post_process", c.postProcess);
        c.brightness = ReadFloat(ini, "graphics", "brightness", c.brightness);
        c.contrast = ReadFloat(ini, "graphics", "contrast", c.contrast);
        c.gamma = ReadFloat(ini, "graphics", "gamma", c.gamma);
        c.sharpen = ReadFloat(ini, "graphics", "sharpen", c.sharpen);
        c.softShadows = ReadInt(ini, "graphics", "soft_shadows", c.softShadows);
        c.shadowStrength = ReadFloat(ini, "graphics", "shadow_strength", c.shadowStrength);
        c.hz90 = ReadInt(ini, "vr", "hz90", c.hz90);
        c.hz90SwitchTest = ReadInt(ini, "vr", "hz90_switch_test", c.hz90SwitchTest);
        c.vrExplicitTiming = ReadInt(ini, "vr", "explicit_timing", c.vrExplicitTiming);
        // Step 110: the eye thread (hz90 = 2) lost the GPU within seconds, in the smoke test and in
        // the game. Step 133: the cause found -- WaitGetPoses used the Vulkan queue unlocked (OpenVR's
        // default timing mode) while the game thread made DXVK submit. Only with explicit_timing = 1.
        if (c.hz90 >= 2 && !c.vrExplicitTiming)
        {
            Log("config: hz90 = %d refused without explicit_timing = 1 (the eye thread lost the GPU in step 110); "
                "90 Hz off", c.hz90);
            c.hz90 = 0;
        }
        c.keyFirstPerson = ReadInt(ini, "vr", "key_first_person", c.keyFirstPerson);
        c.fpEyeHeight = ReadFloat(ini, "vr", "fp_eye_height", c.fpEyeHeight);
        c.fpForward = ReadFloat(ini, "vr", "fp_forward", c.fpForward);
        c.fpSmooth = ReadFloat(ini, "vr", "fp_smooth", c.fpSmooth);
        c.fpTrackHands = ReadInt(ini, "vr", "fp_track_hands", c.fpTrackHands);
        c.leftHanded = ReadInt(ini, "controls", "left_handed", c.leftHanded);
        c.fpGunPitch = ReadFloat(ini, "vr", "fp_gun_pitch", c.fpGunPitch);
        {
            static const char* const kAxis[3] = {"x", "y", "z"};
            char key[32];
            for (int i = 0; i < 3; ++i)
            {
                snprintf(key, sizeof(key), "grip_%s", kAxis[i]);
                c.gunPoseGrip[i] = ReadFloat(ini, "gun_pose", key, c.gunPoseGrip[i]);
                snprintf(key, sizeof(key), "barrel_%s", kAxis[i]);
                c.gunPoseBarrel[i] = ReadFloat(ini, "gun_pose", key, c.gunPoseBarrel[i]);
                snprintf(key, sizeof(key), "down_%s", kAxis[i]);
                c.gunPoseDown[i] = ReadFloat(ini, "gun_pose", key, c.gunPoseDown[i]);
            }
            c.gunPoseFingers = ReadInt(ini, "gun_pose", "fingers", c.gunPoseFingers);
            for (int f = 0; f < 5; ++f)
                for (int k = 0; k < 3; ++k)
                {
                    snprintf(key, sizeof(key), "bend_%d_%d", f, k);
                    c.gunPoseAngles[f][k] = ReadFloat(ini, "gun_pose", key, c.gunPoseAngles[f][k]);
                }
            c.gunPose = ReadInt(ini, "gun_pose", "on", c.gunPose);
        }
        c.fpArmScale = ReadFloat(ini, "vr", "fp_arm_scale", c.fpArmScale);
        c.customModels = ReadInt(ini, "vr", "custom_models", c.customModels);
        c.desktopMirror = ReadInt(ini, "vr", "desktop_mirror", c.desktopMirror);
        c.gunModel = ReadInt(ini, "vr", "gun_model", c.gunModel);
        c.bodyModel = ReadInt(ini, "vr", "body_model", c.bodyModel);
        c.gripPose = ReadInt(ini, "vr", "grip_pose", c.gripPose);
        c.creatureModel = ReadInt(ini, "vr", "creature_model", c.creatureModel);
        c.bodySoft = ReadInt(ini, "vr", "body_soft", c.bodySoft);
        c.bodySoftAmount = ReadFloat(ini, "vr", "body_soft_amount", c.bodySoftAmount);
        c.bodySoftHz = ReadFloat(ini, "vr", "body_soft_hz", c.bodySoftHz);
        c.bodySoftDamping = ReadFloat(ini, "vr", "body_soft_damping", c.bodySoftDamping);
        c.bodySoftTouch = ReadInt(ini, "vr", "body_soft_touch", c.bodySoftTouch);
        c.lookAt = ReadInt(ini, "vr", "look_at", c.lookAt);
        c.lookAtDelay = ReadFloat(ini, "vr", "look_at_delay", c.lookAtDelay);
        c.bodyHair = ReadInt(ini, "vr", "body_hair", c.bodyHair);
        c.fpLaser = ReadInt(ini, "vr", "fp_laser", c.fpLaser);
        c.ammoWrist = ReadInt(ini, "vr", "ammo_wrist", c.ammoWrist);
        c.healthWrist = ReadInt(ini, "vr", "health_wrist", c.healthWrist);
        c.struggleHint = ReadInt(ini, "vr", "struggle_hint", c.struggleHint);
        c.fpBody = ReadInt(ini, "vr", "fp_body", c.fpBody);
        c.vrHands = ReadInt(ini, "vr", "vr_hands", c.vrHands);
        c.steamvrInput = ReadInt(ini, "controls", "steamvr_input", c.steamvrInput);
        c.handCurls = ReadInt(ini, "controls", "hand_curls", c.handCurls);
        c.poseDelay = ReadInt(ini, "controls", "pose_delay", c.poseDelay);
        c.chaseAutoCutscene = ReadInt(ini, "vr", "chase_auto_cutscene", c.chaseAutoCutscene);
        c.chaseSnapDegrees = ReadFloat(ini, "vr", "chase_snap_degrees", c.chaseSnapDegrees);
        c.chaseTurnSpeed = ReadFloat(ini, "vr", "chase_turn_speed", c.chaseTurnSpeed);
        c.chaseMinDistance = ReadFloat(ini, "vr", "chase_min_distance", c.chaseMinDistance);
        c.chaseMaxDistance = ReadFloat(ini, "vr", "chase_max_distance", c.chaseMaxDistance);
        c.chaseCollide = ReadInt(ini, "vr", "chase_collide", c.chaseCollide);
        c.chaseWallMargin = ReadFloat(ini, "vr", "chase_wall_margin", c.chaseWallMargin);
        c.chaseIgnoreNear = ReadFloat(ini, "vr", "chase_ignore_near", c.chaseIgnoreNear);
        c.chaseFlip = ReadInt(ini, "vr", "chase_flip", c.chaseFlip);
        c.chaseFollowTurn = ReadFloat(ini, "vr", "chase_follow_turn", c.chaseFollowTurn);
        c.cullRectOff = ReadInt(ini, "vr", "cull_rect_off", c.cullRectOff);
        c.twoSidedTransparent = ReadInt(ini, "vr", "two_sided_transparent", c.twoSidedTransparent);
        c.twoSidedFixedCam = ReadInt(ini, "vr", "two_sided_fixed_cam", c.twoSidedFixedCam);
        c.keyCullRoom = ReadInt(ini, "vr", "key_cull_room", c.keyCullRoom);
        c.hideLetterbox = ReadInt(ini, "vr", "hide_letterbox", c.hideLetterbox);
        c.cullPullBack = ReadFloat(ini, "vr", "cull_pull_back", c.cullPullBack);
        c.nearClip = ReadInt(ini, "vr", "near_clip", c.nearClip);
        c.headFacing = ReadInt(ini, "vr", "head_facing", c.headFacing);
        c.roomParts = ReadInt(ini, "vr", "room_parts", c.roomParts);
        c.cameraMode = ReadInt(ini, "vr", "camera_mode", c.cameraMode);
        c.vrRenderScale = ReadFloat(ini, "vr", "render_scale", c.vrRenderScale);
        c.vrDepthBuffer = ReadInt(ini, "vr", "depth_buffer", c.vrDepthBuffer);
        c.captureShots = ReadInt(ini, "research", "capture_shots", c.captureShots);
        c.captureShotEvery = ReadInt(ini, "research", "capture_shot_every", c.captureShotEvery);
        c.vrDepthTolerance = ReadFloat(ini, "vr", "depth_tolerance", c.vrDepthTolerance);
        c.vrDecalPriority = ReadFloat(ini, "vr", "decal_priority", c.vrDecalPriority);
        c.vrDepthFirst = ReadInt(ini, "vr", "depth_first", c.vrDepthFirst);
        c.vrFlatAspect = ReadInt(ini, "vr", "flat_aspect", c.vrFlatAspect);

        Log("config: %s (%s) use_dxvk=%d capture_key=0x%X capture_frame=%d capture_verts=%d "
            "site_stats=%d site_stats_every=%d stack_scan_bytes=%d",
            ini, found ? "found" : "missing, defaults", c.useDxvk, c.captureKey,
            c.captureFrame, c.captureVerts, c.siteStats, c.siteStatsEvery, c.stackScanBytes);
        Log("config: stereo enabled=%d ipd=%.1f convergence=%.0f yaw_test=%.1f keys toggle=0x%X ipd-=0x%X ipd+=0x%X yaw=0x%X",
            c.stereoEnabled, c.stereoIpd, c.stereoConvergence, c.stereoYawTest, c.keyStereoToggle,
            c.keyIpdDown, c.keyIpdUp, c.keyYawTest);
        Log("config: vr enabled=%d units_per_metre=%.0f screen_depth=%.0f key_recenter=0x%X submit_in_menus=%d submit_mode=%d eye_frames=%d "
            "respect_crash_marker=%d",
            c.vrEnabled, c.vrUnitsPerMetre, c.vrScreenDepth, c.keyRecenter, c.vrSubmitInMenus, c.vrSubmitMode,
            c.vrEyeFrames, c.safetyRespectCrashMarker);
    }
}
