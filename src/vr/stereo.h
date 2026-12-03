#pragma once
// Desktop side-by-side stereo prototype.
//
// Every DrawPrimitiveUP that GOG's ddraw.dll sends into its game render
// target is drawn twice, once per half of that target (half-width SBS). World
// vertices are unprojected to view space (gte_view.h), shifted by half the
// eye separation, optionally turned by a test yaw, and projected again. 2D
// vertices (rhw == 1) are copied into both halves unchanged. GOG's own
// scaling pass then shows the SBS image as it would the normal one.
//
// With a headset (vr_session), each half is instead that eye's full view:
// points go camera space -> eye space with the head pose, and are projected
// with the eye's own field of view. 2D vertices become a screen floating at
// [vr] screen_depth.

#include "gte_view.h"

#include <d3d9.h>

namespace dcvr
{
    // Hotkeys (toggle, IPD -/+, yaw test). Call once per frame.
    void StereoOnFrame();
    bool StereoActive();
    // Headset rendering: VR session and submission both up.
    bool StereoVr();

    // Without a headset: draws `data` once per eye into the current render
    // target (rtWidth x rtHeight, half-width SBS). With one: draws it flat and
    // records it for eye_frames. Restores the scissor state it changes.
    HRESULT StereoDrawUP(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type,
                         UINT prims, const void* data, UINT stride, unsigned rtWidth,
                         unsigned rtHeight);

    // Both eyes of one recorded draw into the current (eye) target, width x
    // height, with the headset projection. Used by eye_frames.
    HRESULT StereoDrawEyes(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                           const void* data, UINT stride, unsigned width, unsigned height);
    // The last finished frame drew flat 2D text / menus (not shadows) over a live
    // scene: dialogue, messages, pause (step 57).
    bool StereoUiVisible();
    // Draw thread: a video frame went to the eyes this frame (step 171: nothing wrote the depth then).
    bool StereoVideoThisFrame();
    // Step 187: draw-thread time since the last call (ms): eye draws, held draws, overlays, submit; and the eye draw
    // count. Resets.
    void StereoTimingTake(float ms[4], unsigned* eyeDraws);
    bool StereoLetterboxRecent();  // the game drew a cutscene letterbox bar in the last 0.3 s (step 133)
    // Present (proxy): counts Presents since the last eye frame ended -- the
    // fallback frame boundary when GOG draws into one target (step 68).
    void StereoNotePresent();
    // A video frame the game copied (StretchRect) into its target: shown on the
    // world-fixed screen in the headset (step 69).
    void StereoVideoFrame(IDirect3DDevice9* device, IDirect3DSurface9* videoSurface, unsigned rtW, unsigned rtH);
    // Lets go of held see-through draws (and their textures) before a device Reset.
    void StereoDropDeferred();
}
