#pragma once
// Handing the frame to SteamVR.
//
// OpenVR takes no Direct3D 9 texture; our DXVK fork exposes the VkImage
// behind a D3D9 surface (d3d9_vr.h). What is submitted is our own
// double-wide eye target (left half / right half, at the headset's
// recommended size), one of a ring of three so the compositor can still read
// the previous one. eye_frames.cpp renders it; GOG's own render target keeps
// the flat picture for the desktop window.
//
// Copying GOG's render target into the submitted image (StretchRect) lost the
// GPU within seconds every time (steps 5-7); our own fills and draws did not.

#include <d3d9.h>

namespace dcvr
{
    // After CreateDevice, with the real device. False (and flat) without our
    // DXVK fork or a VR session.
    bool VrSubmitInit(IDirect3DDevice9* realDevice);
    bool VrSubmitReady();

    // The next of our eye targets (created on first use) and its size; null
    // without VR. Each call moves round the ring of three.
    IDirect3DSurface9* VrNextEyeTarget(unsigned* width, unsigned* height);
    // One of the ring by number (0..2), for the 90 Hz eye thread, which keeps its own turn (step 110).
    IDirect3DSurface9* VrEyeTargetAt(int index, unsigned* width, unsigned* height);
    // The depth surface that goes with the eye targets (null if none, or
    // [vr] depth_buffer = 0).
    IDirect3DSurface9* VrEyeDepth();
    // Hands an eye target (left half / right half) to the compositor.
    void VrSubmitEye(IDirect3DSurface9* eye);

    // Diagnosis mode 3 only: a copy of GOG's render target, from Present.
    void VrSubmitFrame(IDirect3DSurface9* gameImage, bool sideBySide);
    bool VrSubmitFromPresent();

    // Diagnosis: what is submitted.
    //   0  nothing (the eyes are still rendered)
    //   1  the eye target
    //   2  a red/green fill of the eye target
    //   3  a copy of GOG's render target (lost the GPU, step 7)
    //   4  the eye target drawn without textures or GOG's pixel shader
    //   5  the eye target, after waiting for the GPU to go idle
    // Starts at [vr] submit_mode; the key steps 0 -> 4 -> 5 -> 1 -> 0.
    void VrSubmitCycleMode();
    int VrSubmitMode();
    // A draw with real depth went out this frame (a 3D scene is up).
    void VrNoteSceneDraw();
    // Before a device Reset: our default-pool targets must go.
    void VrSubmitReleaseTargets();
    // Before rendering an eye frame: wait for the compositor and take the
    // poses to render it with.
    void VrSubmitWait();

    // DXVK's device lock (recursive): held around a whole eye frame so GOG's
    // video thread cannot slip its own calls in between ours.
    void VrLockDevice();
    void VrUnlockDevice();

    // Desktop mirror ([vr] desktop_mirror, VR menu "Desktop view"; step 95): the left eye,
    // cropped to 16:9, shown in the game's window in place of its flat picture, so a window
    // capture sees what the headset does. Capture: an eye target before it is submitted,
    // copied into our own 1920x1080 target. Present: that target into the back buffer.
    // Neither touches an image the compositor holds.
    void VrMirrorCapture(IDirect3DSurface9* eye);
    void VrMirrorPresent();

    // Milliseconds until the compositor's next vsync (0 if unknown).
    float VrFrameTimeRemainingMs();
}
