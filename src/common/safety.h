#pragma once
// Keeping a VR fault from becoming a system crash.
//
// Every "device lost" in steps 5-13 was the GPU hanging and Windows resetting
// the NVIDIA driver (TDR, nvlddmkm events 13/153). After several resets in
// one Windows session the driver failed and the PC bugchecked (0x139, step 14).
// So a fault must stop VR at once, and must not be retried on the next launch:
//
// - dcvr.running is written at load and deleted on a clean exit. If it is
//   still there at the next load, the last session crashed, hung or took
//   the PC down: that launch runs with VR off and says so.
// - In a session, the watchdog trips the fuse when a VR call stalls; from then
//   on no VR work is done, and the marker is kept so the next launch is safe too.

namespace dcvr
{
    // At DLL load (after the config is read). May force VR off.
    void SafetyStart(const char* dir);
    // At a clean DLL unload.
    void SafetyCleanExit();

    // VR must not run: last session ended badly, or a fault this session.
    bool SafetyVrBlocked();
    // A VR call stalled or failed badly: stop all VR work now.
    void SafetyTrip(const char* why);

    // Once a device exists: tells the user, once, if this launch is in safe mode.
    void SafetyNotifyUser();
}
