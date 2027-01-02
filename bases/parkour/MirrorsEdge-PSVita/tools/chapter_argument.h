#pragma once

#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/me_campaign.h"
#include "core/package.h"

namespace amr::campaign {

// "--chapters FILE" as the first option of a tool: the chapters of a table of tools/me_chapter_table.py.
inline void take_chapter_table(int& argc, char**& argv) {
    if (argc < 3 || std::string(argv[1]) != "--chapters") return;
    std::ifstream table(argv[2]);
    if (!table) throw std::runtime_error(std::string("cannot read ") + argv[2]);
    const auto refused = add_chapters(table);
    // The chapters of the program win over the table. One that differs would be cooked from other levels than it says.
    if (!refused.empty()) throw std::runtime_error("the table and the program disagree about " + refused.front());
    argc -= 2;
    argv += 2;
}

// Whether anything of the chapter brings the level into memory: a zone, a load action, a streaming volume. The world of
// some chapters lists a level that only served its editor. A chapter that tells of no action or volume leaves it open: yes.
inline bool may_load(const ChapterSpec& spec, const std::string& level) {
    const auto in = [&](const Levels& levels) { return std::find(levels.begin(), levels.end(), level) != levels.end(); };
    const auto asks = [&](const ChapterSpec::Request& request) { return in(request.levels); };
    return (spec.loads.empty() && spec.streaming_volumes.empty()) || std::any_of(spec.zones.begin(), spec.zones.end(), in) ||
           std::any_of(spec.live_sets.begin(), spec.live_sets.end(), in) ||
           std::any_of(spec.loads.begin(), spec.loads.end(), asks) ||
           std::any_of(spec.streaming_volumes.begin(), spec.streaming_volumes.end(), asks);
}

// Judges a level that no scene holds: true if nothing loads it, so that it stays out. `drawn` gives the class of its package that has
// a picture, or nothing. It is not asked about a level that stays out: a stage has the packages of its zones and live sets alone.
template<class Drawn>
bool left_out(const ChapterSpec& spec, const std::string& level, Drawn drawn) {
    if (!may_load(spec, level)) return true;
    const std::string shown = drawn(level);
    if (!shown.empty()) throw std::runtime_error(level + " has a " + shown + " and is in no scene");
    return false;
}

// Whether a list of levels names those of a set, in any order. read_chapter_levels takes zones alone: nobody starts in a live set.
inline bool holds_levels(const std::string& file, const Levels& levels) {
    std::ifstream stream(file);
    Levels named;
    for (std::string name; stream >> name;) named.push_back(name);
    return named.size() == levels.size() && std::is_permutation(named.begin(), named.end(), levels.begin());
}

// The first class of the package that puts something in a picture, or nothing.
inline std::string drawn_class(const std::string& file) {
    std::string why;
    const auto package = Package::load_file(file, &why);
    if (!package) throw std::runtime_error(why);
    for (size_t i = 0; i < package->exports().size(); ++i) {
        const auto name = package->class_name_of_export(i);
        for (const char* drawn : {"MeshComponent", "ModelComponent", "DecalComponent", "TerrainComponent"})
            if (name.find(drawn) != std::string::npos) return name;
    }
    return {};
}

// The live sets that bring a level with a picture which is in the scene of no zone, late levels included. Their own scenes hold its picture.
template<class Drawn>
std::vector<size_t> live_sets_with_new_pictures(const ChapterSpec& spec, Drawn drawn) {
    std::set<std::string> seen;
    for (const auto& zone : spec.zones) for (const auto& level : scene_levels(spec, zone)) seen.insert(level);
    std::vector<size_t> out;
    for (size_t i = 0; i < spec.live_sets.size(); ++i) {
        bool fresh = false;
        for (const auto& level : spec.live_sets[i]) fresh |= seen.insert(level).second && drawn(level);
        if (fresh) out.push_back(i);
    }
    return out;
}

} // namespace amr::campaign
