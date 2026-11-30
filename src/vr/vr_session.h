#pragma once
// The OpenVR session: headset, eyes, head pose.
//
// openvr_api.dll is loaded at run time (beside the game first), so a missing
// or broken VR runtime never stops the game starting -- it just stays flat.
//
// Points are exchanged in the GTE's camera space (x right, y down, z forward,
// game units; gte_view.h). The game camera is the room origin: after a
// recentre, the headset's place and heading map onto the camera.

namespace dcvr
{
    bool VrInit();
    void VrShutdown();
    bool VrReady();
    void* VrCompositor();  // vr::IVRCompositor*
    void* VrSystem();      // vr::IVRSystem* (null without a session)
    void* VrInterface(const char* version);  // another OpenVR interface by its version string (step 115)

    // From IVRCompositor::WaitGetPoses (vr_submit).
    void VrSetPoses(const void* poses, unsigned count);
    bool VrPoseValid();
    void VrRecenter();
    void VrRecenterSoon();  // from the scene thread: at the next head pose

    // Camera-space point -> this eye's space, same axes and units. The head
    // pose comes from the last WaitGetPoses.
    void VrCameraToEye(int eye, const float p[3], float out[3]);
    // The same for text and menus (step 133): their screen turns after the head when it looks away.
    void VrTextToEye(int eye, const float p[3], float out[3]);
    // Step 171 ([vr] text_follow 1): camera space taken as the head's own (fixed to the view) -> this eye.
    void VrHeadLockedToEye(int eye, const float p[3], float out[3]);

    // The eye's field of view as tangents: left, right, top, bottom
    // (top negative = up, as OpenVR's GetProjectionRaw).
    void VrEyeTangents(int eye, float tan[4]);

    // Head camera (head_camera.h): the game renders from the head instead of
    // its fixed camera. Called as the game's scene draw begins: snapshots the
    // head pose the frame is rendered with and returns the transform from the
    // game camera's space to that head's space, in the GTE's axes and game
    // units: p_head = rot * p_camera + trans.
    void VrHeadCameraBegin(float rot[3][3], float trans[3]);
    // A point in the head space of that snapshot -> this eye's space now
    // (GTE axes). Also makes up for the head moving since the snapshot.
    void VrHeadCameraToEye(int eye, const float p[3], float out[3]);
    // The scene is built on another thread than it is drawn: the draw thread
    // latches the snapshot of the scene it is about to draw.
    void VrHeadCameraLatch();
    // 90 Hz (step 110): the latched snapshot, kept with a recorded frame, and handed back on the
    // thread that replays it, so that frame keeps its own head while the game latches the next.
    struct VrHeadSnapshot
    {
        float r[3][3], t[3];
    };
    void VrHeadUsedSnapshot(VrHeadSnapshot* out);
    void VrUseHeadSnapshot(const VrHeadSnapshot* snapshot);  // this thread only; null = the latched one
    // A point in the recentred room (OpenVR axes, metres) into that head snapshot's space, as
    // VrHeadCameraToEye takes it (GTE axes, game units; step 120, the gun pose setup's frozen gun).
    void VrRoomToHeadCamera(const float room[3], float out[3]);

    // A controller in that head snapshot's space, GTE axes and game units; rot's columns
    // are its right, down and forward (0 left, 1 right; false when it is not tracked).
    bool VrHeadCameraHand(int hand, float pos[3], float rot[3][3]);

    // The runtime's recommended render size for one eye.
    void VrRecommendedSize(unsigned* width, unsigned* height);

    // Settings menu (step 70): the recentred room (OpenVR axes, metres).
    bool VrHeadInRoom(float pos[3], float fwd[3]);
    bool VrControllerRay(int hand, float pos[3], float dir[3]);  // 0 left, 1 right
    bool VrControllerDown(int hand, float down[3]);              // its own down
    // Two hands on the gun (step 132): while on, the gun hand's pose turns about its own position so its
    // support spot (its controller frame, metres) lies toward the off hand -- everything that reads the
    // gun hand (arms, gun, laser, aim) follows. A spot under 10 cm from the grip (a pistol) only holds.
    void VrSetTwoHand(bool on, int gunHand, const float support[3], bool pivot = true);  // pivot false: the off hand only rides (pistol, 132g)
    bool VrTwoHandOn();  // two hands on the gun now (both controllers tracked); for the off hand's pose
    bool VrControllerAxes(int hand, float pos[3], float x[3], float y[3], float z[3]);  // right, up, back (step 131)
    float VrUnitsPerMetre();  // game units, world scale included
    float VrHeightOffset();   // metres, the view raised by (height_offset, or the diorama's while it is on)
    void VrRoomToEye(int eye, const float p[3], float out[3]);   // -> eye space (OpenVR axes)
    // Window view's cut (step 150): the window's plane in this eye's space as the stereo path holds it (game
    // units; x right, y down, z forward). a*x + b*y + c*z + d < 0 is between the eye and the window, not drawn.
    // False when window view is off.
    bool VrWindowPlane(int eye, float plane[4]);
}
