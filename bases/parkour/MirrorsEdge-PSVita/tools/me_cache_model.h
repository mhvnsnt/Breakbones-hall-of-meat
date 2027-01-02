#pragma once
#include <cstdint>
#include <string>

// The data cache of the console, fed by every load and store of a build made
// with -DME_CACHE_MODEL=ON. Counts only between begin and end, on one thread.
namespace cache_model {
bool built();
void begin();
// Goes on after end() in the same tick, for a part of the picture capture.
struct Count { uint64_t lines = 0, l1 = 0, l2 = 0; };
constexpr const char* kParts[] = {"bound", "full", "p.body", "guards", "props", "weapons"};
void part(int index);
Count part_total(int index);
void end();
void save(const std::string& path, int ticks);
}
