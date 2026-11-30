#pragma once
// Headset frames at the headset's rate.
//
// The game renders 30 fps; the headset wants 90. Each game frame's draws into
// GOG's game target are recorded (vertices, texture, render state), and the
// eyes are rendered from the last complete recording whenever the compositor
// is ready, each time with a fresh head pose. The game's world only moves at
// 30 Hz, but head rotation and position track at 90.
//
// Eye frames are made on the game thread while it idles in its frame limiter
// (timeGetTime polling at 0x40324D, hooked in DINO.exe's import table), so the
// device state is ours to borrow and give back. If the hook does not run (a
// loading screen), the start of each game frame stands in. Nothing is
// rendered or submitted inside Present.
//
// GOG's video player records from its own thread (step 12: the intro video
// crashed when it raced the eye frame), so the recordings are locked, and
// DXVK's device lock is held while an eye frame borrows the device. An eye
// frame is only started when it fits before the game's next tick, so the
// game keeps its own pace (step 12: the title dropped to 15 fps).

#include "gte_view.h"

#include <d3d9.h>

namespace dcvr
{
    // The real device, once created.
    void EyeFramesSetDevice(IDirect3DDevice9* device);

    // Any render state changed since the last recorded draw (texture stage 0
    // excepted: it is recorded per draw).
    void EyeFramesStateDirty();

    // A game draw into GOG's game target (FVF 0x1C4, stride 32).
    void EyeFramesRecord(IDirect3DDevice9* device, const GteView& view, D3DPRIMITIVETYPE type, UINT prims,
                         const void* data, UINT stride);

    // From the game's Present: the recording so far is a complete frame.
    void EyeFramesEndFrame(IDirect3DDevice9* device);
    // The game's first draw of a new frame (fallback when the idle hook has
    // not made a frame lately).
    void EyeFramesFrameStart(IDirect3DDevice9* device);

    // Patches DINO.exe's timeGetTime import (known build only).
    void EyeFramesInstallIdleHook();

    // Before a device Reset.
    void EyeFramesRelease();
}
