#pragma once
// Controller hands (step 111, [vr] vr_hands, VR menu View > Controller hands): where the player's own
// hands are, a hand model (an optional pack, mods\player\hands\<pack>\hands.bin made by
// tools/hand_convert.py) is drawn at each controller, in third person and the fixed cameras (first
// person shows Regina's own, unless its body is hidden). 1 = solid skin, 2 = ghost: see-through blue.
// Depth-tested against the scene, into the finished eye frame before the colour pass.

#include <d3d9.h>

namespace dcvr
{
    // A controller's position and axes in the room (OpenVR: columns x right, y up, z back; metres).
    bool ControllerFrame(int hand, float o[3], float X[3], float Y[3], float Z[3]);
    // Step 143: the controller hands are drawn now (vr_hands on, a pack loaded, not first person with her body).
    bool ControllerHandsShown();
    // The palm's middle of the hand drawn at that controller (0 left, 1 right) in the recentred room
    // (OpenVR axes, metres), for the body touch.
    bool ControllerHandPalm(int hand, float room[3]);
    // Step 167: the hand model's own frame in the room (as hands.bin's coordinates, and the held tool draws
    // them): origin and axes (right, up, back; right-handed for both hands -- the left hand's model is this
    // frame mirrored in its own x).
    bool ControllerHandModelFrame(int hand, float o[3], float ax[3], float ay[3], float az[3]);
    void ControllerHandsDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height);
}
