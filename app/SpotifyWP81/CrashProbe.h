// CrashProbe.h -- a last word from a dying process.
//
// A phone has no debugger attached and an app that faults just disappears.
// These handlers write the fault to the log first: its code, where it
// happened (module and offset) and the stack, unwound from the faulting
// thread's context. The Windows 10 Mobile app carries gecko-w10m's much
// larger probe set, which is about Gecko; this is what is left of it without
// the engine. Both processes install it: the app and its audio task.
#pragma once

namespace spotify::probe {

// Call as early as there is a log to write to.
void InstallProcessProbes();

}  // namespace spotify::probe
