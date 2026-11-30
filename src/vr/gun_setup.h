#pragma once
// Gun pose setup (step 120, VR menu Gun > Gun pose setup). Started, the gun stays where the gun hand's
// controller was, drawn in the room, and the game gets no controller input. Put the controllers down and
// hold it with the tracked hand as it should be held; "Record gun grip" counts down (pose_delay seconds, a
// sound at the start and when taken) and keeps where the gun sits against the hand -- grip point, barrel
// and down, in the hand's (controller's) own axes -- and the hand's finger bends, in dcvr.ini [gun_pose].
// From then on the gun hand holds the gun that way (hands.cpp), and Regina's fingers on the gun take the
// recorded grip when the hand is not optically tracked (stereo.cpp). Gun > Gun pose: Recorded / Default.

namespace dcvr
{
    bool GunSetupActive();
    void GunSetupToggle();
    void GunSetupRecord();  // after the countdown
    // The keyboard (step 121, [vr] key_gun_pose, F6): off -> on (the gun frozen); on -> saved now, off.
    void GunSetupKey();
    void GunSetupTick();    // each eye frame: the countdown
    // The frozen gun in the room (OpenVR axes, metres): grip point, barrel and down directions.
    bool GunSetupFrozen(float grip[3], float barrel[3], float down[3]);
    // The gun against the gun hand's controller (OpenVR controller axes, metres): the recording, or the
    // Gun angle setting's tilt.
    void GunPoseNow(float barrel[3], float down[3], float grip[3]);
}
