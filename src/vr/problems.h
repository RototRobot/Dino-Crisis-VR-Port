#pragma once
// Depth-problem detector and camera sweep (step 123), for playtesting.
//
// Detector: while the scene is live (not a cutscene, menu or video), the draw path reports
// known signs of a depth problem -- a shadow that could not be placed on the floor, a
// shadow with only its first pass placed, a lone flat (2D) draw in the scene, object
// vertices with no depth, depth-less vertices recovery could not find. They are counted
// per room (a new room = the set of room parts changes, or the player goes through a
// door) and per camera within it. dcvr_problems.txt (beside the DLL) lists every room
// seen this session with its counts; the first time a problem shows in a room a capture
// is taken by itself ([diag] auto_capture_problems, at most max_problem_captures a
// session, one every 15 s at most).
//
// Camera sweep ([vr] key_camera_sweep, F12): about 18 s of set views while the detector
// runs -- third / first person: the camera orbits Regina in 45-degree steps; every mode:
// the head view is turned and tilted (left / right / up / down) on top of the headset.
// The game draws from the turned view, so the headset shows the room in place with its
// edges missing while it runs. Press again to stop.

namespace dcvr
{
    enum ProblemKind
    {
        PShadowHidden = 0,  // a shadow that could not be placed on the floor
        PShadowSplit,       // a shadow with only its first pass placed
        PStrayFlat,         // a lone flat draw in a live scene
        PObjectNoDepth,     // object vertices drawn without depth
        PRecoverMiss,       // depth-less vertices depth recovery could not find
        PKindCount
    };

    // Draw path (game thread): one sign of a problem in the frame being drawn.
    void ProblemNote(ProblemKind k);
    // End of each eye frame (game thread): flatDraws / flatVerts of 2D draws this frame.
    void ProblemsEndFrame(unsigned flatDraws, unsigned flatVerts);
    // Scene thread, each scene build: the room key and whether a cutscene holds.
    void ProblemsSceneBuild(unsigned long long partsExist, int parts, const int playerPos[3], bool cameraCut,
                            bool cutscene);

    // Camera sweep.
    // orbit: the chase / first-person camera is on (the orbit steps are used).
    void SweepToggle(bool orbit);
    bool SweepActive();
    // Head view offset now (radians; yaw left +, pitch up +).
    void SweepHeadOffset(float* yaw, float* pitch);
    // Orbit to add to the chase heading since the last call (radians; scene thread).
    float SweepTakeOrbit();
}
