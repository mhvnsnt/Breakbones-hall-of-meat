#pragma once
#include <cstdio>

namespace logging {
extern int level;  // 0 error, 1 warn, 2 info, 3 debug, 4 trace
void write(int lvl, const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
}  // namespace logging

#define LOG_ERR(...) ::logging::write(0, __VA_ARGS__)
#define LOG_WARN(...) do { if (::logging::level >= 1) ::logging::write(1, __VA_ARGS__); } while (0)
#define LOG_INFO(...) do { if (::logging::level >= 2) ::logging::write(2, __VA_ARGS__); } while (0)
#define LOG_DBG(...) do { if (::logging::level >= 3) ::logging::write(3, __VA_ARGS__); } while (0)
#define LOG_TRACE(...) do { if (::logging::level >= 4) ::logging::write(4, __VA_ARGS__); } while (0)

[[noreturn]] void fatal(const char* fmt, ...);

// Leaving the program. Call begin_exit once settings are saved: it ends the
// process after 5 s if stopping the threads or the graphics driver hangs.
void begin_exit();
[[noreturn]] void finish_exit();
