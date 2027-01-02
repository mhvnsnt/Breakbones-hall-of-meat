#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "test.h"
#include "suite_fixture.h"

namespace amrtest {
std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}
int g_failures = 0;
std::atomic<unsigned long long> g_checks{0};
static bool g_skipped = false;

void skip(const char* reason, ...) {
    g_skipped = true;
    std::printf("    SKIP: ");
    va_list args;
    va_start(args, reason);
    std::vprintf(reason, args);
    va_end(args);
    std::printf("\n");
}

static std::vector<void (*)()> cleanups;
void register_fixture_cleanup(void (*cleanup)()) {
    cleanups.push_back(cleanup);
}

static std::vector<void (*)()>& starts() {  // filled while the program loads
    static std::vector<void (*)()> r;
    return r;
}
EachCase::EachCase(void (*start)()) { starts().push_back(start); }

static void release_fixtures() {
    while (!cleanups.empty()) {
        auto cleanup = cleanups.back();
        cleanups.pop_back();
        cleanup();
    }
}
}  // namespace amrtest

// Usage: <tests> [--no-skip] [name filter]
//
// PASS     every CHECK that ran held
// PARTIAL  checks held, but the case skipped a section for missing inputs
// SKIP     no CHECK ran, normally because retail inputs are not configured
// FAIL     a CHECK did not hold, or --no-skip met a SKIP or PARTIAL case
//
// Exit codes: 0 verified, 1 failure, 2 no case matched, 77 everything skipped
// (CTest SKIP_RETURN_CODE).
int main(int argc, char** argv) {
    // Unbuffered: a crash mid-suite must show its own PASS/FAIL site instead
    // of losing the last buffered block of output.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const char* filter = nullptr;
    bool no_skip = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--no-skip")) no_skip = true;
        else if (!filter) filter = argv[i];
        else {
            std::fprintf(stderr, "unexpected argument: %s\n", argv[i]);
            return 2;
        }
    }
    int run = 0, passed = 0, partial = 0, skipped = 0, failed = 0;
    for (auto& c : amrtest::registry()) {
        if (filter && !std::strstr(c.name, filter)) continue;
        const int failures = amrtest::g_failures;
        const auto checks = amrtest::g_checks.load();
        amrtest::g_skipped = false;
        for (auto* start : amrtest::starts()) start();
        c.fn();
        ++run;
        const bool empty = amrtest::g_checks.load() == checks;
        const char* result = "PASS";
        if (amrtest::g_failures != failures || (no_skip && (empty || amrtest::g_skipped))) {
            ++failed;
            result = "FAIL";
        } else if (empty) {
            ++skipped;
            result = "SKIP";
            if (!amrtest::g_skipped) std::printf("    SKIP: no CHECK ran, inputs not configured\n");
        } else if (amrtest::g_skipped) {
            ++partial;
            result = "PARTIAL";
        } else {
            ++passed;
        }
        std::printf("%s %s\n", result, c.name);
    }
    amrtest::release_fixtures();
    std::printf("%d cases, %d failed, %d checks failed, %d passed, %d partial, %d skipped\n", run, failed,
                amrtest::g_failures, passed, partial, skipped);
    if (failed) return 1;
    if (!run) return 2;
    return skipped == run ? 77 : 0;
}
