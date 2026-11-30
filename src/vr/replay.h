#pragma once
// 90 Hz ([vr] hz90). The eye frame's draws are recorded as the live path makes them -- after all of
// its own work (depth recovery, shadows on the floor, decals, deferred draws) -- at the two calls that
// draw into the eye target (DrawBothEyes, DrawModelEyes), with each draw's device state.
//
// Stage 1 (step 109, hz90 = 1): after the live frame is submitted, the recording is drawn once more,
// from the new poses, into a spare target that is never submitted, and the cost and a check of every
// state are logged.
//
// Stage 2 (step 110, hz90 = 2): in live 3D play an eye thread draws the eyes. It waits for SteamVR's
// frame (WaitGetPoses), draws the newest complete recording from those poses into the next eye target
// and submits it, at the headset's rate; the game thread only records. Menus, the title, videos and
// loading stay on the live path (the game thread draws and submits, as before). The eye thread holds
// DXVK's device lock while it draws and puts back every state it touches, so the game thread's calls
// never see its state. Each recording keeps its frame's head snapshot and latched values.

#include <d3d9.h>
#include <vector>

namespace dcvr
{
    struct GteView;
    struct ModelVertex;

    // What DrawBothEyes / DrawModelEyes read from the frame for a draw, kept with it.
    struct ReplayCtx
    {
        float depthPull;
        bool ui, frameActive, sceneLive;
        float pullBack;
    };

    // Record now: hz90 on and not inside a replay on this thread.
    bool ReplayRecording();
    // The eye thread draws the eyes: the game thread records only.
    bool ReplayThreaded();
    // DrawBothEyes into the eye target: its vertices (TL, 32 bytes) and how it is drawn. depth: the
    // eye depth surface is (or would be) bound.
    void ReplayRecordEyes(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                          const void* data, float depthPull, bool ui, bool depth);
    // DrawModelEyes: a replacement model's batch.
    void ReplayRecordModel(IDirect3DDevice9* device, IDirect3DTexture9* tex, const std::vector<ModelVertex>& verts,
                           int filter, bool alphaTest, bool depth);
    void ReplayNoteVideo();    // a video frame: the eyes go live for a while
    void ReplayNotePresent();  // the game presented (idle probe)

    // Drawers stereo.cpp provides (with the recorded context set for the thread).
    typedef void (*ReplayEyesFn)(IDirect3DDevice9* device, const ReplayCtx& ctx, const GteView& view,
                                 D3DPRIMITIVETYPE type, UINT prims, const void* data, unsigned w, unsigned h);
    typedef void (*ReplayModelFn)(IDirect3DDevice9* device, const ReplayCtx& ctx, IDirect3DTexture9* tex,
                                  const std::vector<ModelVertex>& verts, int filter, bool alphaTest);
    // After the draws: the colour pass, vignette and menu; flags: kReplayMirror (the desktop mirror's
    // copy), kReplayShot (a capture's screenshot, once per game frame).
    typedef void (*ReplayOverlayFn)(IDirect3DDevice9* device, IDirect3DSurface9* target, unsigned w, unsigned h,
                                    unsigned flags);
    const unsigned kReplayMirror = 1, kReplayShot = 2;
    void ReplaySetDrawers(ReplayEyesFn eyes, ReplayModelFn model, ReplayOverlayFn overlays);

    // Game thread, the live path's frame end, after the submit and the poses: hz90 1 test-replays the
    // frame; hz90 2 publishes it and may hand the eyes to the eye thread. w, h, format: the eye target's.
    void ReplayEndFrame(IDirect3DDevice9* device, unsigned w, unsigned h, D3DFORMAT format);
    // Game thread, a frame end while the eye thread draws: publishes the frame; may take the eyes back.
    void ReplayPublish(IDirect3DDevice9* device);
    // Takes the eyes back (waits until the eye thread has stopped drawing). True once it has.
    bool ReplayGoLive(const char* why);
    // The eye thread submitted last: the live path waits for the poses before its next submit.
    bool ReplayTakeNeedWait();
    void ReplayRelease();  // device reset: the eyes back, recordings and our target dropped
    void ReplayStop();     // device release: the eye thread ends
    void ReplayInstallIdleProbe();
}
