#pragma once
// The player's body from a rigged model (step 90): body.bin in a regina pack (mod_files.h),
// made by tools/body_convert.py. An optional add-on; missing, wrong or switched off, the game's
// model stays. The game's bones drive it, so it follows every animation in every camera.

#include <d3d9.h>
#include <cstdint>
#include <vector>

namespace dcvr
{
    // One corner, in the game's view space (with the pull-back), ready for the eyes.
    struct ModelVertex
    {
        float p[3];
        float u, v;
        DWORD colour;
        uint32_t id = 0xFFFFFFFFu;  // step 189: the body's vertex number (its eye projection is shared), else none
    };

    // Switched on and loaded (on first use, on the scene thread).
    bool BodyModelOn();
    // The build's view: its rows (R', 4096 = 1.0) and translation, world to view, and the
    // pull-back.
    void BodySetView(const int16_t* viewRows, const int32_t* trans, float pull);
    // A player bone (0..14), complete, just before the game loads it.
    void BodyPoseBone(int index, const uint8_t* bone);
    // The build's pose is complete. mode: 1 no head, 2 hands only, 3 everything.
    void BodyPoseDone(int mode);
    // Step 158 (scene thread, before the bones are posed): god hands hold her (true) and her held position's
    // acceleration (world units / s^2); her legs and arms swing from it ([vr] god_sway).
    void BodyHeldSway(bool held, const float accelWorld[3]);
    // Step 160 (scene thread): the holding hand's turn since the grab (world, 3x3) and its palm (recentred room);
    // her whole model is turned by it about the palm ([vr] god_turn). on false: upright again.
    void BodyHeldTurn(bool on, const float turnWorld[3][3], const float palmRoom[3]);
    // Step 166: grab types. The grabbed point is pinned to the palm (pushed off it along its normal), and for
    // the collar and hand grabs she hangs from it; limbs not held hang floppy with gravity.
    enum
    {
        kGripWaist = 0,
        kGripCollar = 1,
        kGripHandR = 2,  // her right hand (game bone 3)
        kGripHandL = 3   // her left hand (bone 6)
    };
    // Any thread: the grab points from the last drawn pose (game world): waist, the back of the collar, her
    // right and left hands; false when her custom model is not posed.
    bool BodyGripPoints(float waist[3], float collar[3], float handR[3], float handL[3]);
    // Step 168: the grab for a palm (recentred room) on the last drawn pose: the torso unless a hand or the collar
    // is clearly nearer; cm: the palm's distance to waist, collar, right hand, left hand (room cm). -1: not posed.
    int BodyGripPick(const float palmRoom[3], float cm[4]);
    // Scene thread, each build: the grab type held (-1 none) by physical hand phys, and the palm and its normal
    // (recentred room). Step 167: with a [place] for the grab in held.ini she is set in the hand's model as the
    // held tool shows her.
    void BodyHeldGrip(int type, int phys, const float palmRoom[3], const float normalRoom[3]);
    // Scene thread: where the placed model's feet are (game world) and which way she faces (world x, z);
    // false when she is not placed in the hand.
    // Step 170: root is from the holding palm (world units, world directions), not a world point.
    bool BodyPlacedRoot(float root[3], float facing[2]);
    // Scene thread: the held rag doll's waist (game world); false when the rag doll is not running.
    bool BodyRagdollWaist(float w[3]);  // step 170: from the holding palm, as BodyPlacedRoot
    // The eye frame ended: the pose built for the next one applies, as its polygons will.
    void BodyPoseLatch();
    // True when the game built her lately.
    bool BodyModelPosed();
    bool BodyModelHolding();  // a rigid mesh in the right hand
    // fingers[side 0 left, 1 right][0 thumb, 1 index, 2 others]: 0 open, 1 closed. angles (optional,
    // [2][5][3]): tracked bends in radians per finger (thumb, index, middle, ring, pinky) and joint, used
    // for a side where tracked[side] is true (step 119, optical hand tracking).
    // grip (grip tool, grip_pose.h): her right hand against the gun; gripFingers: its fingers too, the
    // index closing by grip->trigger times pull (0..1); offFingers: the left hand's off_ fingers (two hands on
    // the gun, 2026-11-09).
    void BodyModelBuild(const float fingers[2][3], const float (*angles)[5][3] = nullptr, const bool* tracked = nullptr,
                        const struct GripPose* grip = nullptr, bool gripFingers = false, float pull = 0.0f,
                        bool offFingers = false);
    int BodyModelBatches();
    // Touch (step 137): the physical controller of each model side (0 left, 1 right; mirrored when left-handed)
    // and whether first person's tracked hands drive it; called before BodyModelBuild.
    // controllers (step 143): the controller hands (third person, fixed cameras) touch instead.
    void BodyTouchHands(const int physOfSide[2], bool tracked, bool controllers = false);
    // The physical hand (0 left, 1 right) was within reach of a soft part in the last build.
    bool BodySoftNear(int phys);
    // The game's own model (body_soft): its chest bone, about to be loaded, and its mesh
    // record (e+0x9C) with the chest's vertex count. Moves the soft vertices until restored.
    void BodyGameSoft(const uint8_t* chest, const void* mesh, int count);
    void BodyGameSoftRestore();
    // One batch's triangles from the last build. False when it has none.
    bool BodyModelBatch(int batch, IDirect3DDevice9* device, std::vector<ModelVertex>& out, IDirect3DTexture9** tex,
                        bool* alphaTest);
}
