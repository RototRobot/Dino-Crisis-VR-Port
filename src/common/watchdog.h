#pragma once
// A background thread that notices when the render thread stops returning
// from a call. Callers name what they are about to do; if the same activity is
// still current after two seconds, the watchdog logs it once. A GPU hang then
// leaves "stuck in IVRCompositor::Submit" (say) in dcvr.log instead of silence.

namespace dcvr
{
    void WatchdogStart();
    // `what` must be a string literal (stored, not copied); null = idle.
    void Activity(const char* what);
    // Frame number shown with a stuck report.
    void WatchdogFrame(unsigned frame);
}
