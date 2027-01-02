#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace amr { class World; }

namespace amr::campaign {
using Levels = std::vector<std::string>;

struct Checkpoint {
    std::string name;
    unsigned zone;
    int order;  // Retail CheckpointWeight, with a tie-break for Edge's second SWAT checkpoint.

    bool can_follow(const Checkpoint* current) const {
        return !current || order >= current->order;
    }
};

struct Destination {
    std::string map, checkpoint;
};

struct ChapterSpec {
    struct Request { unsigned export_number; Levels levels; };
    std::string id, title, persistent, default_checkpoint;
    Destination completion;
    Levels assets;
    Levels sublevels;  // WorldInfo order, disk spelling
    std::vector<Levels> zones;  // persistent first, including zone-only restores
    std::vector<unsigned> reads_after;  // of each zone, the one to read ahead. Empty: the order of the story says it
    std::vector<Request> loads, streaming_volumes;
    std::vector<Levels> live_sets;  // additional provider sets, never valid restores
    size_t provider_count() const { return zones.size() + live_sets.size(); }
    const Levels& providers(size_t i) const {
        return i < zones.size() ? zones.at(i) : live_sets.at(i - zones.size());
    }
    std::string provider_dir(size_t i) const {
        return i < zones.size() ? "E" + std::to_string(i) : "L" + std::to_string(i - zones.size());
    }
    std::vector<Checkpoint> checkpoints;  // story order, independent of zone number
    std::vector<Levels> unload_groups;
    Levels volume_levels, cast_levels;
    std::string intro_event, playable_checkpoint, intro_level, input_handoff_level;
    std::string handoff_manifest;

    const Checkpoint* checkpoint(const std::string& name) const;
    const std::string* sublevel(const std::string& name) const;
};

const ChapterSpec* chapter_for_id(const std::string& id);
const ChapterSpec* chapter_for_map(const std::string& persistent);

// Add the chapters of a table written by tools/me_chapter_table.py --table. A chapter that this
// file or an earlier table already describes keeps its first description. Returns the chapters of the table that name
// another map or other levels than that description: nothing of theirs was taken.
Levels add_chapters(std::istream& table);

// Require a complete authored set. The file may list sublevels in any order.
// Returned levels always follow WorldInfo order.
const Levels& chapter_levels(const Levels& levels);
Levels read_chapter_levels(std::istream& stream);
Levels read_chapter_levels(const std::string& file);
Levels chapter_packages(const Levels& levels);
// The zone whose picture to read while `zone` is drawn, -1: none. A guess: the game alone loads and shows levels.
int zone_to_read(const ChapterSpec& spec, int zone);
// The levels that Kismet loads together with those of a zone and that no checkpoint lists for it, such as the city behind
// a roof. They are in memory while the zone is drawn. In WorldInfo order.
Levels late_levels(const ChapterSpec& spec, const Levels& zone);
// The levels of the picture of a zone: its own, then the late ones.
Levels scene_levels(const ChapterSpec& spec, const Levels& zone);
Levels startup_packages();

// For a disposable host cooker world, before baking fixed collision.
void prepare_collision_cook(World& world);
}  // namespace amr::campaign
