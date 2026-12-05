#pragma once
// dcvr.ini beside the DLL. Read once at load; missing keys take the defaults
// below, so the DLL works with no INI at all.

namespace dcvr
{
    struct Config
    {
        // [backend]
        int useDxvk = 0;          // 1 = load d3d9_dxvk.dll from the game folder

        // [research]
        int captureKey = 0x6A;    // VK code for "capture next frame" (numpad *; the game uses F1 F4 F5 F7 F8 F9)
        int captureFrame = 0;     // >0: also capture this frame number automatically
        int captureVerts = 4;     // vertices dumped per draw in a capture
        int siteStats = 1;        // keep the per-call-site draw histogram
        int siteStatsEvery = 1800;// frames between histogram dumps to the log (0 = exit only)
        int stackScanBytes = 8192;// how far up the stack to look for game return addresses

        // [stereo] desktop side-by-side prototype (half-width SBS in GOG's render target)
        int stereoEnabled = 0;    // start with stereo on
        float stereoIpd = 64.0f;  // eye separation, game units (believed mm)
        float stereoConvergence = 3000.0f; // depth with zero disparity, game units
        float stereoYawTest = 20.0f;       // degrees per press of the yaw-test key
        int keyStereoToggle = 0x60;        // numpad 0
        int keyIpdDown = 0x61;             // numpad 1
        int keyIpdUp = 0x63;               // numpad 3
        int keyYawTest = 0x67;             // numpad 7: cycles 0 / +yaw / -yaw (desktop)

        // [vr] headset
        int vrEnabled = 0;                 // start an OpenVR session
        float vrUnitsPerMetre = 1000.0f;   // game units in a metre (believed mm)
        float worldScale = 1.0f;           // 1 life size; 2 world twice as big (you small); 0.5 half (a giant)
        float heightOffset = 0.0f;         // metres, + = view higher (all camera modes)
        // Diorama view (2026-11-22, VR menu View > Diorama view): the world small, the view raised over it
        int diorama = 0;
        float dioramaScale = 0.12f;        // [vr] diorama_scale: world scale while on (0.12: Regina about 22 cm)
        float dioramaHeight = 0.35f;       // [vr] diorama_height: metres the view is raised while on
        // Window view (2026-11-22, VR menu View > Window view): the game through a framed window in the room
        int windowView = 0;
        float windowWidth = 1.2f, windowHeight = 0.9f;  // metres
        float windowDistance = 1.0f;       // metres in front of where you recentred
        float windowDrop = 0.15f;          // metres its middle sits below eye level
        float windowFrame = 0.04f;         // metres of frame round it (0 = none)
        // God hands (step 151, Diorama view, third person): grip holds a dinosaur / Regina, trigger + A knocks back
        int godHands = 1;                  // [vr] god_hands
        int godHandsRegina = 1;            // [vr] god_hands_regina: Regina can be held / pushed too (never hurt)
        int godReginaFall = 1;             // [vr] god_regina_fall: a push knocks her over (her hurt fall, state 0x0202; step 155)
        int godRagdoll = 0;                // [vr] god_ragdoll: held Regina hangs as a rag doll from the grab (step 168)
        int godGrips = 1;                  // [vr] god_grips: posed hold and collar / hand grabs (step 166)
        int godTurn = 1;                   // [vr] god_turn: held, she turns with the hand (step 160)
        float godSway = 1.0f;              // [vr] god_sway: her legs / arms swing while held (0 off, 1 natural)
        float godReach = 0.04f;            // [vr] god_reach: metres (in the room) past a character that still count
        int godPushDamage = 300;           // [vr] god_push_damage: health off a dinosaur per knock (a handgun shot ~300)
        float godPushDistance = 600.0f;    // [vr] god_push_distance: extra slide after a knock, game units
        int godResearch = 0;               // [diag] god_research: VR menu tests that move characters (dcvr_god.txt)
        float vrScreenDepth = 2500.0f;     // 2D screens (menus, sprites without depth) float this far, game units
        int keyRecenter = 0x65;            // numpad 5
        int vrSubmitInMenus = 0;           // also send menus/videos to the headset (GPU hang risk)
        int vrEyeFrames = 0;               // 1 = record/replay eye frames at the headset rate (EXPERIMENTAL:
                                           //     lost the GPU at the intro video, steps 12-14); 0 = eyes drawn
                                           //     with the game's draws, submitted at the next frame start
        int vrSubmitMode = 1;              // 0 never submit, 1 eye target, 2 test pattern, 3 copy of GOG's target
        float vrRenderScale = 1.0f;
        int vrDepthBuffer = 1;
        int vrFlatAspect = 1;              // [vr] flat_aspect: menus keep 4:3 in the game's 480-line screens (step 129)
        int vrDepthFirst = 1;              // [vr] depth_first: each draw writes depth before colour (step 128)
        float vrDecalPriority = 0.004f;    // small draws (decals) pulled this much nearer: win coplanar ties
        int captureShots = 6;              // eye screenshots with each capture (0 = none)
        int captureShotEvery = 2;          // ... one every N eye frames
        // [controls] VR controllers as an Xbox-layout pad (game button numbers:
        // A0 B1 X2 Y3 LB4 RB5 LT6 RT7 Back8 Start9 LS10 RS11; -1 = unused).
        int controlsEnabled = 1;
        int videoSkip = 1;                 // A / right trigger skips videos (Enter to the game window)
        int autoCaptureVideo = 1;          // one automatic capture when a video starts (diagnosis)
        // Keyboard input word buttons (step 58): 0 change target, 2 aim, 3 quick
        // turn, 4 sub screen, 5 cancel / dash, 7 select / investigate / attack,
        // 8 option screen, 9 pause.
        int padRightLower = 7;      // A / right touchpad click: select / attack
        int padRightUpper = 5;      // B / right menu: cancel / dash
        int padLeftLower = 0;       // X / left touchpad click: change target
        int padLeftUpper = 4;       // Y / left menu: sub screen (inventory)
        int padLeftGrip = 2;        // aim (step 132: held or toggled; first person: at the gun's support spot)
        int padRightGrip = 5;       // dash (hold while moving)
        int padLeftTrigger = 7;     // interact (attack / select) while not aiming (step 132)
        int padRightTrigger = 7;    // attack
        int padLeftStickClick = 9;  // short press: pause (long press: camera mode)
        int padRightStickClick = 8; // short press: option screen (long press: recentre)
        int longPressMs = 600;
        int gamepad = 1;  // [controls] gamepad: an XInput pad's right stick turns, Back held = VR menu (step 196)
        int padMoveStick = 0;       // 0 = left stick moves, 1 = right
        int fpAimTurn = 0;          // [vr] fp_aim_turn: 0 the game turns her to its target while aiming, 1 the gun does (step 136)
        int fpGrabThird = 1;        // [vr] fp_grab_third: first person -> third while a dinosaur has her (step 136)
        int aimRepress = 1;         // [controls] aim_repress: aim held but the game not aiming -> pressed again (step 135)
        int aimGripToggle = 0;      // off-hand grip aim: 0 hold, 1 toggle (VR menu Controls > Aim grip)
        int quickTurnDoubleClick = 1; // a double click of the turn stick is a quick turn
        float supportPistol[3] = {0.0f, -0.02f, 0.0f};    // the off hand's spot on the gun, gun controller frame (m)
        float supportShotgun[3] = {0.0f, -0.02f, -0.30f};
        float supportGrenade[3] = {0.0f, -0.02f, -0.30f};
        float supportRadius = 0.15f;                     // how near it must be to take hold
        float padDeadzone = 0.5f;
        int modernMovement = 0;            // stick direction relative to the view (0 = tank controls): the camera mode's choice
        int modernChase = 1;               // that choice in third and first person
        int modernFixed = 0;               // ... and with the game's fixed cameras
        int keyModern = 0x6F;              // numpad /: modern / tank movement
        float modernTurnSpeed = 540.0f;    // degrees a second
        float modernWalkAngle = 60.0f;     // walk once facing within this; turn on the spot before
        int modernPauseMask = 1 << (4 + 2);  // buttons that pause it: aim (2)
        float vrDepthTolerance = 0.001f;   // depth near-ties (as a fraction of distance) go to the later draw             // real depth for the eyes (the game's PS1 order is for its fixed camera)        // eye target size, x the headset's recommended size
        int keySubmitMode = 0x68;          // numpad 8: steps submit_mode (diagnosis)
        // [safety]
        int safetyRespectCrashMarker = 1;  // a crashed last session -> this launch runs with VR off

        int twoSidedFixedCam = 0;          // [vr] two_sided_fixed_cam: only those facing the room's camera (step 173; off, 174)
        int twoSidedTransparent = 1;       // semi-transparent room polygons (laser walls) from both sides
        int cullRectOff = 1;               // start with the screen-rectangle cull off (step 17: works well)
        int cameraMode = 0;                // at start: 0 fixed (game cameras), 1 third person, 2 first person
        int roomParts = 3;                 // 0 game per-camera list, 1 room memory, 2 all parts, 3 whole room (numpad 4 cycles)
        int headCameraStart = 1;           // start with the game rendering from the headset (step 21: stable)
        int keyHeadCamera = 0x62;
        int keyChase = 0x6B;               // numpad +: chase camera on/off
        int keyChaseFlip = 0x6D;           // numpad -: flip which way is "behind" (test)
        int chaseEntity = -1;              // entity followed; -1 = the first visible one
        float chaseDistance = 2500.0f;     // behind the character, game units
        float chaseHeight = -1600.0f;      // camera height vs the character's position (y is down)
        float chaseLookHeight = -900.0f;   // aim point height vs the character's position
        int chaseLevel = 1;
        float chaseSmooth = 0.2f;
        int menuDebugOpen = 0;             // open the settings menu at start (testing)
        int vignetteMode = 1;              // comfort vignette: 0 off, 1 while the camera moves you, 2 always
        float vignetteStrength = 0.6f;     // 0..1: how far in and how dark
        int keyFirstPerson = 0x6E;         // numpad .: first person
        float fpEyeHeight = -1650.0f;      // eye height (PS1 y is down: negative = up)
        float fpForward = 120.0f;          // camera ahead of the body's centre (clears her head)
        int leftHanded = 0;                // the controllers' roles swapped, the gun in the left hand (VR menu Handedness)
        int fpTrackHands = 1;              // first person: the arms follow the controllers, aiming the right one
        int fpLaser = 1;                   // laser sight on the gun: 0 off, 1 while aiming, 2 always
        int vrTextLast = 1;                // [vr] text_last: text / menus drawn after the models (step 133)
        int bodyThread = 1;                // [vr] body_thread: her model built on its own thread (step 190)
        int eyeTangentFix = 1;             // [vr] eye_tangent_fix: step 191's top / bottom order (0 = the old one, testing)
        int textBox = 0;                   // [vr] text_box: a see-through dark box behind the game's text in play (step 171)
        int textFollow = 0;                // [vr] text_follow: 0 the text stays in the room (turns after you), 1 fixed to the view
        float vrTextDepth = 1400.0f;       // [vr] text_depth: text / menus this far (game units); 0 = screen_depth
        float vrTextFollowDeg = 35.0f;     // [vr] text_follow: text turns after the head past this; 0 = fixed
        int cutsceneDetect = 1;            // [vr] cutscene_detect: 1 = the game's flag G+0x3C bit 0x1000 (step 134), 0 = the old guessing
        int cutsceneSignals = 0;           // [diag] cutscene_signals: log the game's cutscene candidates (step 133)
        int ammoWrist = 0;                 // rounds | spare ammo on the gun hand's wrist (step 131)
        int struggleHint = 1;              // [vr] struggle_hint: "break free" shown while a dinosaur holds her (step 171)
        int healthWrist = 0;               // [vr] health_wrist: health and bleeding on the other wrist (step 165)
        float fpArmScale = 1.3f;           // her arms are this much longer in first person (her reach is 49 cm)
        int desktopMirror = 0;             // the game's window shows the left eye (VR menu "Desktop view")
        int customModels = 1;              // the optional models below, all of them (VR menu)
        int gunModel = 1;                  // a pistol pack replaces the handgun (mods\player\pistol)
        float gunModelScale = 100.0f;      // the pack's pack.ini: game units per model unit
        float gunModelLight = 0.9f;        //   brightness
        float gunModelUp = 0.0f;           //   moves it up, game units
        float gunModelForward = 0.0f;      //   moves it forward, game units
        int gunPose = 0;                   // [gun_pose] on: the recorded grip (VR menu Gun > Gun pose setup), else Gun angle
        float gunPoseGrip[3] = {0, 0, 0};  //   the grip point against the gun hand's controller (OpenVR axes, metres)
        float gunPoseBarrel[3] = {0, 0, -1};
        float gunPoseDown[3] = {0, -1, 0};
        int gunPoseFingers = 0;            //   the recorded finger bends are there
        float gunPoseAngles[5][3] = {};    //   radians: thumb, index, middle, ring, pinky x three joints
        float gunModelTilt = 0.0f;         //   tilts the muzzle up, degrees (VR menu Gun up / forward / tilt)
        float gunModelSide = 0.0f;         //   moves it right, game units (grip tool)
        float gunModelYaw = 0.0f;          //   turns the muzzle left, degrees (grip tool)
        float gunModelRoll = 0.0f;         //   rolls it about the barrel, degrees (grip tool)
        int gripPose = 1;                  // [vr] grip_pose: the body pack's grip.ini holds the pistol (grip tool)
        int creatureModel = 1;             // a raptor pack replaces the raptors (mods\enemy\raptor)
        float creatureModelLight = 0.8f;   //   brightness, from its pack.ini
        int bodyModel = 1;                 // a regina pack replaces her body (mods\player\regina)
        float bodyModelLight = 0.75f;      // the pack's pack.ini: brightness
        int bodySoft = 1;                  // soft parts of a body pack bounce on springs
        float bodySoftAmount = 1.0f;       // how far (1 = 2.5 cm at most; the pack's soft multiplies it)
        float bodySoftHz = 2.4f;           // how quickly they swing
        int bodySoftTouch = 1;             // [vr] body_soft_touch: hands push and grab the soft parts (step 137)
        int lookAt = 1;                    // [vr] look_at: idle, a body pack's head turns to the headset (step 146)
        float lookAtDelay = 4.0f;          // [vr] look_at_delay: seconds idle before she looks
        float bodySoftDamping = 0.35f;     // how soon a swing dies away (1 = at once)
        int bodyHair = 1;                  // a body pack's hair chains swing (its pack.ini tunes them)
        int guideMode = 1;                 // the walkthrough (mods\guide): 0 off, 1 beside the VR menu, 2 also while playing
        int guidePage = 0;                 // its page, kept
        int textureFilter = 0;             // [graphics] the eyes' textures: 0 the game's (F7), 1 smooth, 2 sharp
        int modelLighting = 1;             // replacement models: 0 flat (step 90), 1 soft, 2 sharp, 3 off (step 142;
                                           // a shading = ao body pack: soft / sharp are the game's lights)
        int postProcess = 1;               // the eye colour pass below may run (0: never)
        float brightness = 0.0f;           // -0.5..0.5, added
        float contrast = 1.0f;             // 0.25..2, about the middle
        float gamma = 1.0f;                // 0.3..3: above 1 lifts the shadows
        float sharpen = 0.0f;              // 0..1
        int softShadows = 1;               // the game's floor shadows drawn as soft discs (0: as the game draws them)
        float shadowStrength = 0.6f;       // how dark a soft shadow's middle is, 0..1
        int hz90 = 0;                      // [vr] 90 Hz: 0 off, 1 stage 1 test (never submitted); 2 (the eye thread) is refused: it lost the GPU
        int vrExplicitTiming = 0;          // [vr] explicit_timing: OpenVR explicit timing mode, every queue use locked (step 133)
        int hz90SwitchTest = 0;            // testing: hand the eyes back to the game thread every N frames (0 never)
        float fpGunPitch = 33.0f;          // degrees the gun is tilted from the controller's pointing line (+ = down; step 99: 33, the user's)
        float fpSmooth = 0.08f;            // seconds: eases the eye after the body
        int fpBody = 2;                    // first person: 0 no body, 1 body without the head, 2 forearms and hands
        int poseDelay = 10;                // [controls] seconds before Record hand poses takes them
        int handCurls = 1;                 // [controls] skeleton finger curls: 0 never, 1 when better than SteamVR's estimate, 2 always
        int steamvrInput = 0;              // [controls] 1: SteamVR's action system (hand tracking's finger curls), 0: legacy input
        int vrHands = 1;                   // a hands pack at the controllers (not in first person): 0 off, 1 solid, 2 ghost
        int chaseAutoCutscene = 1;         // cutscenes: 1 the game's camera until the player has control, 0 stay in the current view
        int chaseTurnMode = 0;             // other stick: 0 = smooth (free) turning, 1 = snap turns
        float chaseSnapDegrees = 30.0f;
        float chaseTurnSpeed = 120.0f;     // degrees a second (smooth)
        float chaseMinDistance = 800.0f;   // stick zoom range
        float chaseMaxDistance = 6000.0f;
        int chaseCollide = 0;              // experimental: keep the camera in front of walls (step 41: false hits)
        float chaseWallMargin = 250.0f;    // gap left in front of a wall
        float chaseIgnoreNear = 700.0f;    // hits this close to the character are ignored                // 1 = no pitch (floor stays level); 0 = aim at the look height
        int chaseFlip = 0;                 // 1 = "behind" is the other way
        float chaseFollowTurn = 0.0f;      // 0 = heading fixed until recentre; 0.05-1 = swing round behind, smoothed          // numpad 2: the game renders from the headset (experiment)
        int keyCullRect = 0;               // (was numpad 6) screen-rectangle cull off/on; off by default (step 72)
        int keyCullRoom = 0;               // (was numpad 4) room parts mode; off by default (step 72)
        int hideLetterbox = 1;
        float cullPullBack = 3500.0f;      // game camera this far behind the head (units, step 73)
        int headFacing = 1;                // back faces judged from the head, not that camera (step 76)
        int nearClip = 1;                  // clip triangles at the eye's near plane (step 73)             // cutscene letterbox bars not drawn in the headset (step 72)
        int quickSave = 0;                 // [save] quick_save: save the room now (test, step 124)
        int quickSaveSlot = 2;             // [save] quick_save_slot: Save\SAVENO<n>.dns (the old one backed up)
        int gripHandOnArm = 1;             // [vr] grip_hand_on_arm: outside first person the hand stays on the forearm (step 135)
        int lightLog = 0;                  // [diag] light_log: the game's lights on her to dcvr_lights.txt (step 136)
        int tour = 0;                      // [diag] tour: the room tour (step 134)
        int keyTourNext = 0x71;            // [diag] key_tour_next: F2
        int keyQuickSave = 0x72;           // [save] key_quick_save: F3
        int keyCameraSweep = 0x7B;         // F12: camera sweep for the problem detector (step 123)
        int problemDetect = 1;             // [diag] problem_detect: count depth problems per room (dcvr_problems.txt)
        int autoCaptureProblems = 1;       // [diag] auto_capture_problems: a capture the first time one shows in a room
        int stateWatch = 0;                // [diag] state_watch: dcvr_state_watch.txt (step 135, research)
        int stateWatchGlobals = 0;         // [diag] state_watch_globals: also the game's globals (step 164)
        int ammoFinder = 0;                // [diag] ammo_finder: log bytes that drop by one (step 130, research)
        int maxProblemCaptures = 30;       // [diag] max_problem_captures: per session
        int keyGunPose = 0x75;             // F6: gun pose setup -- freeze the gun, then save the hand on it (step 121)
        int keyFovTest = 0x69;             // numpad 9: game FOV off / 1.33x / 2x / 3x (culling test)
    };

    extern Config g_config;
    extern char g_dllDir[260];

    void ConfigLoad(const char* dir);
}
