#pragma once
#include <string>

namespace amr { namespace vita {
// Gpu (default since att19) retires with sceGxmFinish only; Queue also drains the
// display queue first, which waits for the flip and pins paced frames to 2 vblanks
// (att19: 33.37 ms wall cycle). Both keep CS's final-scene fragment sync and the
// update-relative callback wait for scanout safety.
struct PresentationOptions {
    enum class Sync { Queue, Gpu };
    enum class Log { Deferred, Immediate, Summary, Cadence };
    Sync sync = Sync::Gpu;
    Log log = Log::Summary;
    bool set(const std::string& key, const std::string& value) {
        if (key == "present_sync") {
            if (value == "queue") sync = Sync::Queue;
            else if (value == "gpu") sync = Sync::Gpu;
            else return false;
        } else if (key == "present_log") {
            if (value == "deferred") log = Log::Deferred;
            else if (value == "immediate") log = Log::Immediate;
            else if (value == "summary") log = Log::Summary;
            else if (value == "cadence") log = Log::Cadence;
            else return false;
        } else return false;
        return true;
    }
    const char* sync_name() const { return sync == Sync::Queue ? "queue" : "gpu"; }
    const char* log_name() const {
        if (log == Log::Cadence) return "cadence";
        return log == Log::Deferred ? "deferred" : log == Log::Immediate ? "immediate" : "summary";
    }
};
}}
