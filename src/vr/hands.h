#pragma once
// The player's arms follow the controllers in first person (step 81). The game
// builds each bone in 0x44F560 as parent matrix * local matrix, in the view's space;
// just before a bone is loaded into the GTE the arm's bones are replaced. Children are
// built from their parent, so the rigid gun and whatever the game hangs on the hand
// follow.

#include <cstdint>

namespace dcvr
{
    // From the bone tree: upper arm, forearm, hand of each arm; the chest and the head.
    void HandsSetArms(const uint8_t* const arms[2][3], const uint8_t* chest, const uint8_t* head, const uint8_t* hips);
    // A scene build drawn with the arms tracked: view rows (R', 4096 = 1.0), the pull-back,
    // and the way the player faces on the ground (world x, z).
    void HandsBeginBuild(const int16_t* viewRows, float pull, float fwdX, float fwdZ);
    void HandsEndBuild();
    // Any bone, just before the game loads it.
    void HandsBone(uint8_t* bone);
    // The game is about to draw this rigid mesh on one of her bones: true if gun_model
    // replaces it.
    bool HandsGunSkip(const void* mesh, const uint8_t* bone);
    // The eye frame ended: the pose built for the next one applies.
    void HandsGunLatch();
    // The replaced gun, in the game's view space: its grip and axes. False when the game
    // drew no such gun lately.
    bool HandsGunPose(float pos[3], float fwd[3], float dn[3], float third[3]);
    // Which gun_model slot that gun is (GunPistol, GunShotgun, GunGrenade).
    int HandsGunPoseSlot();
    // The slot (GunPistol ...) of the last gun the hands found in her right hand, or -1.
    int HandsGunSlotNow();
    // The last gun of that slot found in her right hand: its grip point, barrel and the grip's down, in the
    // hand bone's space (the grip tool's gun frame). Kept until another of that slot is found.
    bool HandsGunFrame(int slot, float at[3], float barrel[3], float down[3]);
    // The grip tool's hand correction is in the gun hand's bone this build (body_model.cpp then does not
    // apply it again).
    bool HandsGripApplied(const uint8_t* handBone);
    // Left-handed (step 100): this build mirrors her model (first person, tracked arms).
    bool HandsMirrored();
}
