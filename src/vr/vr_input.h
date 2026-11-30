#pragma once
// VR controllers as the game's pad (FINDINGS.md section 13).
//
// 0x603510 builds the game's input word once per poll: bits 0..3 =
// up/down/left/right (stick or keys), bits 4..15 = joystick buttons 0..11
// (keyboard keys map onto the same bits). GOG's dinput.dll numbers an Xbox
// pad A=0, B=1, X=2, Y=3, LB=4, RB=5, LT=6, RT=7, Back=8, Start=9, LS=10,
// RS=11. The VR controllers act as that pad by button position: the hook ORs
// their bits into the word the game reads, so the in-game KEY CONFIG (PAD)
// remaps them like a real pad. A keyboard or pad keeps working alongside.

namespace dcvr
{
    // Fingers from the controller's own sensors, for a replacement hand: 0 open, 1 closed.
    // finger: 0 thumb, 1 index, 2 the others.
    float VrInputFinger(int hand, int finger);
    // Optical hand tracking (step 119): each finger joint's bend, radians [thumb, index, middle, ring, pinky][3].
    bool VrInputFingerAngles(int hand, float out[5][3]);
    // The physical hand that holds the gun and aims: 1 right, 0 left (left-handed, step 99).
    int VrGunHand();

    // Patches 0x603510 (known build only, bytes checked).
    void VrInputInstall();
    // Reads the controllers (draw thread, once per frame); the hook uses the
    // latest result.
    void VrInputPoll();
    // The stick that does not move the character (chase camera turn / zoom),
    // -1..1, y up.
    void VrInputLookStick(float* x, float* y);
    // GetTickCount of the last movement input the game read (any source).
    unsigned long VrInputLastMoveTick();
    // Recentre (controller long press, numpad 5): headset origin and chase heading.
    void VrInputRecenter();
    // The attack button was held in the last second.
    bool VrInputRecentAttack();
    bool VrInputAiming();  // an aim button is held
    // Step 137: this physical hand (0 left, 1 right) holds a soft part: its grip went down near one
    // (body_model's BodySoftNear) and is still held. That grip sends nothing to the game meanwhile.
    bool VrInputBodyGrab(int phys);
}
