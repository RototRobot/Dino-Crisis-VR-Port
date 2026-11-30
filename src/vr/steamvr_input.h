#pragma once
// SteamVR Input (step 115, [controls] steamvr_input = 1): the controllers read through SteamVR's action
// system instead of the legacy controller state, which is what gives the hands' skeleton -- finger curls
// from optical hand tracking (the XR Elite's cameras, through its streaming driver), or estimated from a
// controller's touch sensors. An app that sets an action manifest is no longer a legacy-input app, so every
// button is an action here and is handed back as a legacy VRControllerState_t (axis 0 the stick, 1 the
// trigger, 2 an analog grip), so vr_input's controls stay as they are.
//
// The manifest and default bindings (Quest / Touch, WMR, Index, Vive wands) are written beside the DLL.

#include "openvr.h"

namespace dcvr
{
    // Once, at the first poll: true when the action system is in use.
    bool SvrInputStart();
    // Every poll, before reading: the actions' state.
    void SvrInputUpdate();
    // A hand's buttons as a legacy controller state (phys 0 left, 1 right); false when it is not there.
    bool SvrInputState(int phys, vr::VRControllerState_t* st);
    // A hand's finger curls (0 straight, 1 curled): thumb, index, the other three's mean. *level:
    // SteamVR's tracking level, 0 estimated (from buttons), 1 partial (finger sensors), 2 full (optical).
    bool SvrInputCurls(int phys, float curls[3], int* level);
    // The whole skeleton (step 116, the hand debug mode): 31 bones in the hand's model space (the
    // controller's, metres), all five curls and four splays, the level.
    bool SvrInputSkeleton(int phys, vr::VRBoneTransform_t bones[31], float curls[5], float splays[4], int* level);
    // SteamVR's reference poses for a hand (step 120): open hand and fist, model space, read once.
    bool SvrInputReference(int phys, const vr::VRBoneTransform_t** open, const vr::VRBoneTransform_t** fist);
}
