#pragma once
#include <cstdint>
#include <string>

namespace boot {
struct Info {
    uint32_t entry = 0;
    uint32_t ios = 0;
    uint64_t title_id = 0;
};
bool load(const std::string& disc_root, Info& info);
}  // namespace boot
