#pragma once
// Hand tracking debug (step 116, VR menu Controls > Hand tracking debug; for this session only).
// While it is on the game gets no input from the controllers (the menu still opens with both grips),
// and SteamVR's hand skeleton is drawn at each controller over everything: bones green, joints yellow,
// and above each hand two rows of bars, the five finger curls SteamVR reports (green) and the three
// Regina's hand is given (thumb, index, others; red). "Record hand poses" waits [controls] pose_delay
// seconds, 10 by default, time to put the controllers down (a white bar runs down), then appends both hands' full skeletons to dcvr_hand_poses.txt beside the game: the level,
// curls, splays and 31 bones (position, rotation), for fitting her gun hand to a real grip.

#include <d3d9.h>

namespace dcvr
{
    bool HandDebugOn();
    void HandDebugSet(bool on);
    void HandDebugRecord();  // in 3 s
    void HandDebugDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height);
}
