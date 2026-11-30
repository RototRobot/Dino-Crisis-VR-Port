#pragma once
// Held pose (step 159, tools/held_tool.py): how Regina's custom model is posed while god hands hold her, and how
// the holding controller hand's fingers close. The body pack's held.ini, read again within half a second of a
// change, so the tool's saves show while the game runs. Step 167: one set per grab (waist, collar, her right
// hand, her left hand), each with where the holding hand sits on her:
//   [held]  bone_<0..14> = x y z   degrees, each game bone's turn against its parent, in its own axes (x her
//                                  right, y down, z forward), applied as Rx(x) * Ry(y) * Rz(z); bone 0 (chest)
//                                  is turned against the game's own chest
//           blend = 0.3            seconds to blend into the pose (and out as she is let go)
//           stiffness = 0.15       step 168: how hard the rag doll's limbs keep this pose (0 limp .. 1 held)
//   [hand]  thumb, index, others = 0..1  the holding hand's finger curls (missing: the controller's own)
//   [place] hand = x y z yaw pitch roll  the right controller hand's model (hands.bin, as the tool draws it) on
//                                  her: x y z game units from her chest bone in her axes; turned Ry(yaw) *
//                                  Rx(pitch) * Rz(roll) degrees from its own (x right, y up, z back) flipped to
//                                  hers (y down, z forward). Missing: the step 166 hold (pinned at the palm).
//   The waist grab's sections are [held], [hand], [place]; the others add .collar, .right_hand, .left_hand
//   ([held.collar] ...). Held in the left hand, the set is mirrored (her sides swapped, so the left hand on
//   her left hand uses the right_hand set mirrored).
// The game's bones 0..14 (FINDINGS 16): 0 chest; 1-2-3 right upper arm, forearm, hand; 4-5-6 left; 7 head;
// 8 hips; 9-10-11 right thigh, shin, foot; 12-13-14 left. Shared with the tool (keep both the same).

namespace dcvr
{
    struct HeldPose
    {
        bool have;            // any bone given
        float rot[15][3][3];  // each bone's turn against its parent
        bool set[15];         // bone given in the file (the rest keep the game's own turn)
        float blend;          // seconds
        float stiffness;      // 0 limp .. 1 holds the pose (rag doll)
        bool handSet[3];
        float hand[3];        // thumb, index, others: 0 open .. 1 closed
        bool placeSet;        // [place] given
        float placeA[3][3];   // the hand model's axes in hers (columns)
        float placeC[3];      // the hand model's origin from her chest bone, her axes, game units
    };

    // The body pack's folder (body_model.cpp, when it loads).
    void HeldSetBodyPack(const char* folder);
    // The set for a grab (kGrip*, body_model.h; -1 = the waist) held in the left hand (mirrored) or the right,
    // from held.ini (re-read when it changes), or null when there is no held.ini. Any thread.
    const HeldPose* HeldPoseFor(int grip, bool leftHand);
    // The holding hand's curl for finger group g (0 thumb, 1 index, 2 others) from held.ini, while this physical
    // hand holds a character with god hands. False: use the controller's own.
    bool HeldHandCurl(int phys, int g, float* curl);
}
