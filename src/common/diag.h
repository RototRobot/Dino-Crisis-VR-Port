#pragma once
// Diagnostics for bug reports (step 53).
//
// A frame timeline kept in memory (the last ~10 s of frames: frame time,
// scene build time, draws, texture uploads, camera cuts, cutscene state) and
// state reporters registered by the VR modules. A capture (capture key, or
// both stick clicks on the controllers) writes them into the capture file
// together with every draw of that frame.

namespace dcvr
{
    struct DiagFrame
    {
        float frameMs;
        float sceneMs;  // last scene build (scene thread), 0 if none this frame
        unsigned draws, prims, texCreates, texUpdates;
        bool cameraCut;
        bool cutscene;
    };

    // Present thread, once per frame.
    float DiagPeekSceneMs();  // step 187: the slowest scene build since the last frame pushed
    void DiagPushFrame(const DiagFrame& f);
    // Scene thread: a scene build took this long; cut = the game camera changed.
    void DiagSceneBuild(float ms, bool cut, bool cutscene);
    // Requests a capture of the next frame (controller chord).
    void DiagRequestCapture();
    bool DiagTakeCaptureRequest();
    // Writes the timeline into the open capture (CaptureLine).
    void DiagDumpTimeline();
}
