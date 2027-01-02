// Minimal test harness: no third-party dependency, runs on host and Vita.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace amrtest {

struct Case {
    const char* name;
    std::function<void()> fn;
};

std::vector<Case>& registry();
extern int g_failures;
// Incremented by every CHECK, including those on worker threads. A case that
// returns without evaluating one has verified nothing.
extern std::atomic<unsigned long long> g_checks;

// Prints the reason and marks the running case. The case is reported as SKIP
// when no CHECK ran, PARTIAL otherwise.
#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
void skip(const char* reason, ...);

struct Register {
    Register(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};

}  // namespace amrtest

#define AMR_CAT2(a, b) a##b
#define AMR_CAT(a, b) AMR_CAT2(a, b)
#define TEST(name)                                                                  \
    static void name();                                                             \
    static amrtest::Register AMR_CAT(reg_, name)(#name, name);                      \
    static void name()

#define CHECK(cond)                                                                 \
    do {                                                                            \
        amrtest::g_checks.fetch_add(1, std::memory_order_relaxed);                  \
        if (!(cond)) {                                                              \
            std::printf("    FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            ++amrtest::g_failures;                                                  \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b)                                                              \
    do {                                                                            \
        amrtest::g_checks.fetch_add(1, std::memory_order_relaxed);                  \
        auto _va = (a);                                                             \
        auto _vb = (b);                                                             \
        if (!(_va == _vb)) {                                                        \
            std::printf("    FAIL %s:%d: %s == %s (%s vs %s)\n", __FILE__, __LINE__, #a, #b, \
                        std::to_string(_va).c_str(), std::to_string(_vb).c_str());  \
            ++amrtest::g_failures;                                                  \
        }                                                                           \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                       \
    do {                                                                            \
        amrtest::g_checks.fetch_add(1, std::memory_order_relaxed);                  \
        double _va = (a), _vb = (b);                                                \
        if (!(std::fabs(_va - _vb) <= (tol))) {                                     \
            std::printf("    FAIL %s:%d: %s ~= %s (%.9g vs %.9g)\n", __FILE__, __LINE__, #a, #b, \
                        _va, _vb);                                                  \
            ++amrtest::g_failures;                                                  \
        }                                                                           \
    } while (0)
