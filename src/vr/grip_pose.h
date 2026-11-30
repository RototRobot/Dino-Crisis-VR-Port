#pragma once
// Gun grips from tools/grip_tool.py (grip tool, 2026-11-07). The body pack's grip.ini holds, per gun pack,
// how this model's right hand holds it: the hand against the gun (moved along and turned about the gun's
// own axes) and each finger joint's bend / spread / twist. The file is read again within half a second of
// a change, so the tool's saves show while the game runs.
// Sections (2026-11-09): the pistol pack's folder name, or [game] for the game's own handgun; the long
// guns [shotgun:<pack>] / [shotgun:game], [grenade_gun:<pack>] / [grenade_gun:game].
// Two hands on the gun (2026-11-09): off_hand = x y z tilt yaw roll places her left hand bone on the gun
// (its wrist at x y z in the gun frame, its axes the right hand bone's turned by the Euler angles in the
// gun frame), riding along with the placement as the right hand does; off_<finger>_<n> its fingers.
// support = x y z is the support spot (gun frame): where the off controller takes the gun.
// Styles (2026-11-09): "<name>:off_hand", "<name>:support", "<name>:off_<finger>_<n>" are another off-hand
// pose (the pistol's teacup, low, wrist). The one whose spot the off hand is nearest when it takes the gun
// is used (GripPickSupport).
//
// Shared with the tool (keep both the same):
//  - The game's gun frame G0, in the hand bone's space: forward = the barrel, down = the grip's down made
//    square to it, right = forward x down; columns right, up (= -down), forward; origin the grip point.
//  - Euler(tilt, yaw, roll), degrees, in a frame's own axes: tilt the muzzle up, then yaw it left about
//    the new up, then roll about the new forward.
//  - The pistol's placement (pack.ini up forward side tilt yaw roll): G = G0 * [Euler(tilt, yaw, roll),
//    (side, up, forward)].
//  - The hand bone's correction: W = G(placement now) * [Euler(hand tilt, yaw, roll), (x, y, z)]
//    * G(reference)^-1, so the hand rides along when the placement changes later.

namespace dcvr
{
    struct GripPose
    {
        float w[3][3], wt[3];   // the hand bone's correction, in its own space (game units)
        float trigger;          // radians each index joint closes more at a full pull
        int count;
        char key[80][24];       // finger_n, off_finger_n (the off hand's), style:off_finger_n
        float value[80][3];     // bend, spread, twist (radians)
        char offPrefix[16];     // the off-hand style in use: "" or "teacup:" (its fingers' keys have it in front)
    };

    // The body pack's folder (body_model.cpp, when it loads).
    void GripSetBodyPack(const char* folder);
    // The grip for the pistol in her hand now, or null: no grip.ini section for it, or the gun's frame
    // is not known yet (hands.cpp finds it when the game draws the gun). Draw thread.
    const GripPose* GripCurrent();
    // The custom pistol's placement applied to a gun frame in any space (DrawGunModel): pos the grip
    // point, fwd the barrel, dn the grip's down, third = fwd x dn.
    void GripPlaceGun(float pos[3], float fwd[3], float dn[3], float third[3]);
    // The same with a pack's own placement (shotgun, grenade gun: their pack.ini).
    void GripPlaceGunAt(const struct GunPlace& place, float pos[3], float fwd[3], float dn[3], float third[3]);
    // Euler(tilt, yaw, roll) in degrees: columns the new right, up, forward in the old right, up, forward.
    void GripEuler(float tilt, float yaw, float roll, float out[3][3]);
    // The off hand's bone on the gun (grip.ini off_hand) from the last GripCurrent: its matrix and origin
    // in the gun frame G0 (columns right, up, forward; game units). False when the section has none or
    // the grip was not worked out lately. Any thread (hands.cpp); m or t may be null.
    bool GripOffHand(float m[3][3], float t[3]);
    // The section's support spot (grip.ini support = x y z, gun frame, riding with the placement) in the gun
    // hand controller's frame: metres, x right, y up, z back, NOT mirrored (as dcvr.ini's support_* keys).
    // From the last GripCurrent, false when the section has none or not lately. Any thread (vr_input.cpp).
    bool GripSupportSpot(float out[3]);
    // As the off hand takes the gun: the style whose support spot is nearest off (the off controller in the
    // gun hand controller's frame, metres, unmirrored like the spots) becomes the one in use; its spot in out.
    // False when no style has a spot. Any thread (vr_input.cpp).
    bool GripPickSupport(const float off[3], float out[3]);
    // The hand bone's correction (GripPose w / wt) from the last GripCurrent, for hands.cpp to put the arm
    // where the posed hand is (2026-11-09). False when no grip lately. Any thread.
    bool GripHandCorrection(float m[3][3], float t[3]);
}
