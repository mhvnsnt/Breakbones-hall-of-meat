#pragma once
#include <chrono>
#include <cstdlib>
#include <iostream>

namespace amrtest {
// Compare the same unit fixtures on two revisions. Time is never a pass/fail condition.
template<class F> void pose_cost(const char* label, int count, F run) {
    if (!std::getenv("ME_POSE_COST")) return;
    using namespace std::chrono;
    for (int i = 0; i < 128; ++i) run(i);
    const auto start = steady_clock::now();
    for (int i = 0; i < count; ++i) run(i);
    const double ns = duration<double, std::nano>(steady_clock::now() - start).count();
    std::cout << label << " ns/call " << ns / count << '\n';
}
}
