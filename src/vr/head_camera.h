#pragma once
#include <cstdint>
// Head camera experiment (FINDINGS.md section 11): the game renders from the
// headset instead of its fixed camera.
//
// The scene draw 0x44D482 (once per frame) transforms the whole scene from a
// root "camera" coordinate system at R = G + 0xB4 (G: the pointer at the
// emulated PS1 scratchpad 0x1F800000 -> [0x67E108]). 0x44C910 loads R as the
// GTE rotation (3x3 s16 at R+0x00, 4096 = 1.0) and builds the translation from
// shorts at R+0x38/0x3A/0x3C; every object and room part is composed from it.
//
// Hooked at 0x44D482: on entry R is multiplied by the head pose (so the game
// itself transforms, culls and back-face-culls from the head), and restored
// on exit, so game logic outside the draw keeps its own camera. The eyes are
// then drawn from the head pose the game used (VrHeadCameraToEye).

namespace dcvr
{
    void HeadCameraInstall();
    void HeadCameraSetEnabled(bool on);
    bool HeadCameraEnabled();

    // Chase camera (step 23): the base camera follows the character
    // ([vr] chase_entity, default 0 = Regina) from behind and above instead
    // of the game's fixed camera; the head pose goes on top. Its heading
    // stays fixed until a recentre (comfort).
    void HeadCameraSetChase(bool on);
    // First person, aim held: the body turns to where the right controller points.
    void HeadCameraAimFace();
    // Modern or tank movement, remembered for the current kind of camera (step 79).
    void HeadCameraSetModern(bool on);
    // First person (step 51): the chase camera at the character's eyes, her
    // body hidden; numpad . toggles. Turning on also turns the chase camera on.
    void HeadCameraSetFirstPerson(bool on);
    // fixed -> third person -> first person -> fixed (controller long press).
    void HeadCameraCycleMode();
    bool HeadCameraFirstPerson();
    bool HeadCameraChase();
    // Step 151: a recentred-room point (OpenVR axes, metres) in the game's world (absolute, y down) by the last
    // scene build's third-person camera; false when that camera is not in use.
    bool HeadCameraRoomToWorld(const float room[3], float world[3]);
    void HeadCameraRecentred();
    // The frame being drawn was rendered by the game from the head (latched
    // by HeadCameraLatch on the draw thread at the start of each frame).
    bool HeadCameraFrameActive();
    // Step 184: she is aiming (any gun); first person: the turn that faces her to the view (-1, 0, +1).
    bool HeadCameraAimingNow();
    int HeadCameraAimTurnToView();
    // Step 173, scene thread, during a scene build: the root's rotation (s16 rows, 4096 = 1) and translation as
    // the head / chase camera set them; false when the game's own are in use.
    bool HeadCameraRootNow(int16_t rows[9], int32_t t[3]);
    // Step 139: Regina was in the last scene built (gameplay), not a scene without her (2581).
    bool HeadCameraPlayerInScene();
    // Step 146: how long Regina has stood idle in play (ms; 0 = not idle): standing (state 0x0001), not aiming,
    // no movement input, not in a cutscene, in the scene.
    unsigned HeadCameraIdleMs();
    // How far behind the head the game camera of the frame being drawn sat (game
    // units along its view z, step 73): subtract from view z before VrHeadCameraToEye.
    float HeadCameraPullBack();
    // Scene builds seen between the last two latches (1 = in step; 0 or 2+ = the
    // draw used another frame's feet / pose; step 74 diagnostics).
    int HeadCameraBuildsAtLatch();
    void HeadCameraLatch();
    // Chase camera wall test (step 40): a drawn 3D triangle list (GOG's
    // pre-transformed vertices: x, y, z, rhw first) is tested against the line
    // from the character to the wanted camera position.
    // solid: the draw hides what is behind it (the laser sight stops at it).
    void HeadCameraTestDraw(const struct GteView& view, unsigned triangles, const void* verts, unsigned stride, bool solid);
    // The laser sight: shown this frame, and how far along its kLaserUnits it hit (1 = nothing).
    bool HeadCameraLaserOn();
    bool HeadCameraGameAiming();  // the game is aiming now (G+0x40 bit 0x800, step 135)
    float HeadCameraLaserHit();
    const float kLaserUnits = 20000.0f;
    const float kLaserStart = 200.0f;  // units from the controller to the muzzle
    // Room parts drawn (numpad 4 cycles): 0 = the game's per-camera list,
    // 1 = room memory (every part shown from any camera in this room),
    // 2 = all parts (experiment).
    void HeadCameraCycleRoomParts();
    // Modern movement (step 50): the movement stick (-1..1, y up) relative to
    // the view; turns the player to face it. Returns false outside live
    // gameplay (menus, cutscenes) or with the stick centred; *forward = hold
    // forward this poll.
    bool HeadCameraModernMove(float sx, float sy, bool* forward, bool* backward);
    // The quick turn button, first person with modern movement: true = handled here, the
    // view turns round and the body with it; the game's own turn would bounce back.
    bool HeadCameraQuickTurn(bool pressed);
    // First person with the stick centred: turns the player to the view (step 77).
    void HeadCameraFaceView();
    // Is RT position (sx, sy) near a visible character's feet in the frame being
    // drawn? (the shadow test, step 57)
    bool HeadCameraNearFeet(const struct GteView& view, float sx, float sy);
    // A shadow corner at RT (sx, sy), for the shadow centred at (cx, cy): its rhw
    // on the floor plane under the nearest character (step 59).
    // An effect at RT (sx, sy) near a visible character on screen (shells, muzzle
    // smoke): that character's depth there (step 65).
    bool HeadCameraNearCharacterRhw(const struct GteView& view, float sx, float sy, float* rhw);
    bool HeadCameraFloorRhw(const struct GteView& view, float cx, float cy, float sx, float sy, float* rhw);
    void HeadCameraSetRoomMode(int mode);
    // Capture line for a shadow centred at RT (cx, cy): each character's feet on
    // screen and in render space, the floor normal and where the centre's ray
    // meets the floor (step 71: an NPC shadow off in first person).
    void HeadCameraShadowDiag(const struct GteView& view, float cx, float cy, char* out, unsigned size);
}
