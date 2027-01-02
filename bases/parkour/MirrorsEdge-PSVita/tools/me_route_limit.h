#pragma once
#include <cstdio>
#include <string>

// Host QA only. The measured profile and uncertainty are in FLIGHT_HEAP.md.
class RouteLimit {
    FILE* file = nullptr;
    size_t max_bytes = 0, zone_high = 0, host_high = 0;
    int previous = -1;
public:
    explicit RouteLimit(const std::string& table);
    ~RouteLimit();
    RouteLimit(const RouteLimit&) = delete;
    RouteLimit& operator=(const RouteLimit&) = delete;
    bool enabled() const { return file != nullptr; }
    void sample(int frame, int zone, const std::string& checkpoint, int next = -1, bool end = false);
};
