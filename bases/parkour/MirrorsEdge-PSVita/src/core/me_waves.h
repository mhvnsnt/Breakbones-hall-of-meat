#pragma once
// Two copies of one picture that slide over a surface and are multiplied: the waves on the water behind the menu.
//
// The cook writes the numbers behind the name of the material, "<path>@pan:<first>;<second>", each side with its
// tiles in u and v and its speed in u and v. The renderer reads them back. A scene without such a name is as before.
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>

namespace amr::me::waves {

using Side = std::array<float, 4>;  // tiles in u and v, pictures per second in u and v
struct Sheet {
    Side first{}, second{};
    bool operator==(const Sheet& o) const { return first == o.first && second == o.second; }
};

inline std::string name(const std::string& path, const Sheet& s) {
    char text[160];
    std::snprintf(text, sizeof text, "@pan:%.9g,%.9g,%.9g,%.9g;%.9g,%.9g,%.9g,%.9g", s.first[0], s.first[1], s.first[2],
                  s.first[3], s.second[0], s.second[1], s.second[2], s.second[3]);
    return path + text;
}

inline std::optional<Sheet> read(const std::string& name) {
    const auto at = name.rfind("@pan:");
    if (at == std::string::npos) return {};
    Sheet s;
    if (std::sscanf(name.c_str() + at, "@pan:%f,%f,%f,%f;%f,%f,%f,%f", &s.first[0], &s.first[1], &s.first[2], &s.first[3],
                    &s.second[0], &s.second[1], &s.second[2], &s.second[3]) != 8) return {};
    return s;
}

// Tiles and place of one side at this time. The place stays under one picture, so it keeps its precision after hours.
inline Side placed(const Side& side, double seconds) {
    const double u = double(side[2]) * seconds, v = double(side[3]) * seconds;
    return {side[0], side[1], float(u - std::floor(u)), float(v - std::floor(v))};
}

}  // namespace amr::me::waves
