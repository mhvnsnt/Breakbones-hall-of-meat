#pragma once

namespace amr {

// Names each part of a session's end before it runs, so a log that stops there
// says which one did not come back. Null unless somebody listens.
inline void (*exit_step)(const char* name) = nullptr;
inline void begin_exit_step(const char* name) {
    if (exit_step) exit_step(name);
}

}  // namespace amr
