#include "core/vfs.h"
#include "me_campaign.h"

#include <algorithm>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <stdexcept>

#include "names.h"
#include "world.h"

namespace amr::campaign {
namespace {
struct Level {
    const char* name;
    std::initializer_list<unsigned> zones;
};

// Keep each disk stem in one row. Membership comes from the persistent
// TdCheckpoint and SeqAct_StreamingZone descriptor arrays, not name prefixes.
void populate(ChapterSpec& spec, unsigned count, std::initializer_list<Level> levels) {
    spec.zones.resize(count, Levels{spec.persistent});
    for (const auto& level : levels) {
        spec.sublevels.emplace_back(level.name);
        for (auto zone : level.zones) spec.zones.at(zone).emplace_back(level.name);
    }
}

ChapterSpec edge() {
    ChapterSpec s;
    s.id = "SP01a";
    s.title = "The Edge";
    s.persistent = "Edge_p";
    s.default_checkpoint = "Edge_Start";
    s.completion = {"Escape_p", "Start"};
    populate(s, 3, {
        {"Edge_Ext_Lgts", {0, 1, 2}},
        {"Edge_Pt1_CS", {0}},
        {"Edge_Bac", {0, 1, 2}},
        {"Edge_Bac2", {0, 1, 2}},
        {"Edge_Pt1", {0, 1}},
        {"Edge_Pt1_Art", {0, 1}},
        {"Edge_Pt1_Lw", {0, 1}},
        {"Edge_Pt1_Bac", {0, 1}},
        {"Edge_Pt1_Bac2", {0, 1}},
        {"Edge_Pt1_Bac3", {0}},
        {"Edge_Pt1_Spt", {0, 1}},
        {"Edge_Pt1_Aud", {0, 1}},
        {"Edge_Pt1-Pt2_Slc", {0, 1, 2}},
        {"Edge_Pt1-Pt2_Aud", {0, 1, 2}},
        {"Edge_Pt1-Pt2_Slc_Lgts", {0, 1, 2}},
        {"Edge_Pt2", {2}},
        {"Edge_Pt2_Art", {2}},
        {"Edge_Pt2_Lw", {2}},
        {"Edge_Pt2_Bac", {2}},
        {"Edge_Pt2_Spt", {0, 1, 2}},
        {"Edge_Pt2_Aud", {2}},
        {"Edge_LookAt", {0, 1, 2}},
        {"Edge_SB01_Mus_", {0, 1, 2}},
    });
    // The two SWAT checkpoints have equal weight. A start from the second makes the first one active: the level does it,
    // and the script accepts a checkpoint of the same weight.
    s.checkpoints = {
        {"Edge_Start", 0, 0}, {"After_Intro", 1, 5}, {"Before_Balance_Walk", 1, 10},
        {"After_Balance_Walk", 1, 15}, {"News_Chopper", 2, 20}, {"Cops", 2, 25},
        {"Rooftop_Action", 2, 30}, {"SWAT_Response", 2, 40}, {"SWAT_Response2", 2, 40},
    };
    s.unload_groups = {
        {"Edge_Pt1_CS", "Edge_Pt1_Bac3"},
        {"Edge_Pt1", "Edge_Pt1_Art", "Edge_Pt1_Lw", "Edge_Pt1_Bac",
         "Edge_Pt1_Bac2", "Edge_Pt1_Spt", "Edge_Pt1_Aud"},
    };
    s.volume_levels = {"Edge_Pt1", "Edge_Pt1-Pt2_Slc", "Edge_Pt2"};
    s.cast_levels = {"Edge_Pt1_Spt", "Edge_Pt2_Spt"};
    s.intro_event = "IntroCS_Finished";
    s.playable_checkpoint = "After_Intro";
    s.intro_level = "Edge_Pt1_CS";
    s.input_handoff_level = "Edge_Pt1";
    s.handoff_manifest = "zone2.levels";
    return s;
}

ChapterSpec flight() {
    ChapterSpec s;
    s.id = "SP01b";
    s.title = "Flight";
    s.persistent = "Escape_p";
    s.default_checkpoint = "Start";
    s.completion = {"Stormdrain_p", "Canals"};
    s.assets = {"FX_TextureGeneric"};
    s.volume_levels = {"Escape_Intro", "Escape_Plaza", "Escape_Plaza_Spt"};
    s.reads_after = {2, 6, 3, 4, 6, 6, 7, 8};  // E1 is a flight past the chase, and all of E5 is in E4
    populate(s, 9, {
        {"Escape_bac", {0, 1, 2, 3, 4, 5, 6, 7, 8}},
        {"Escape_Ext_Lgts", {0, 1, 2, 3, 4, 5, 6, 7, 8}},
        {"Escape_Intro", {0}},
        {"Escape_Intro_Art", {0}},
        {"Escape_Intro_Aud", {0}},
        {"Escape_Intro_Bac", {0}},
        {"Escape_Intro_LW", {0}},
        {"Escape_Intro_Spt", {0}},
        {"Escape_Intro_Lgts", {0}},
        {"Escape_Intro-Off_Aud", {0}},
        {"Escape_Intro-Off_Spt", {0, 2, 3}},
        {"Escape_Off_CS", {2}},
        {"Escape_Off", {2, 3}},
        {"Escape_Off_Spt", {2, 3}},
        {"Escape_Off_Art", {2, 3}},
        {"Escape_Off_Aud", {2, 3}},
        {"Escape_Off_Bac", {0, 1, 2, 3, 4, 5, 6}},
        {"Escape_Off_LW", {2}},
        {"Escape_Off_Lgts", {2, 3}},
        {"Escape_Off-R1_Slc", {1, 2, 3, 4, 5}},
        {"Escape_Off-R1_Spt", {3, 4}},
        {"Escape_Off-R1_Aud", {1, 2, 3, 4, 5}},
        {"Escape_Off-R1_Bac", {1, 2, 3, 4, 5, 6}},
        {"Escape_Off-R1_Slc_Lgts", {1, 2, 3, 4, 5}},
        {"Escape_R1", {1, 4, 5, 6}},
        {"Escape_R1_Art", {1, 4, 5, 6}},
        {"Escape_R1_Aud", {1, 4, 5, 6}},
        {"Escape_R1_Bac", {1, 4, 5, 6}},
        {"Escape_R1_Spt", {1, 4, 5, 6}},
        {"Escape_R1_LW", {1, 4, 5, 6}},
        {"Escape_R1_Lgts", {1, 4, 5, 6}},
        {"Escape_R1-R2_Slc", {1, 6}},
        {"Escape_R1-R2_Aud", {1, 6}},
        {"Escape_R1-St1_Spt", {1, 6, 7}},
        {"Escape_R1-R2_Slc_lgts", {1, 6}},
        {"Escape_St1", {7}},
        {"Escape_St1_Art", {7}},
        {"Escape_St1_Aud", {7}},
        {"Escape_St1_Spt", {7}},
        {"Escape_St1_Bac", {7}},
        {"Escape_St1_LW", {7}},
        {"Escape_St1_Lgts", {7}},
        {"Escape_St1-Plaza_Slc", {7, 8}},
        {"Escape_St1-Plaza_Spt", {7, 8}},
        {"Escape_St1-Plaza_Aud", {7, 8}},
        {"Escape_St1-Plaza_Slc_Lgts", {7, 8}},
        {"Escape_Plaza", {8}},
        {"Escape_Plaza_Spt", {8}},
        {"Escape_Plaza_Art", {8}},
        {"Escape_Plaza_Aud", {8}},
        {"Escape_Plaza_LW", {8}},
        {"Escape_Plaza_Bac", {8}},
        {"Escape_Plaza_Lgts", {8}},
        {"Edge_SB01_Mus", {0, 1, 2, 3, 4, 5, 6}},
        {"Edge_SL01_Mus", {7}},
        {"Edge_SB02_Mus", {7, 8}},
        {"Escape_LookAt", {0, 1, 2, 3, 4, 5, 6, 7, 8}},
    });
    s.checkpoints = {
        {"Start", 0, 0},
        {"ChaseFlyby", 1, 0},  // Alternate entry, never the default.
        {"after_intro_flight", 0, 5},
        {"RPA_Lower", 0, 10},
        {"Office", 2, 15},
        {"Office_AfterCS", 3, 20},
        {"After_Office", 4, 25},
        {"Chase", 5, 30},
        {"Chase_SoftLanding", 6, 35},
        {"Chase_SolarPanels", 6, 40},
        {"Elev_R1-St1", 7, 45},
        {"Avenue", 7, 50},
        {"01bPlaza_Tunnels", 8, 55},
        {"Plaza", 8, 60},
    };
    // #1446 targets alias #1132 for Escape_R1_LW (#1133 in WorldInfo).
    s.unload_groups = {
        // #1439
        {"Escape_R1-St1_Spt", "Escape_St1", "Escape_St1_Spt",
         "Escape_St1_Art", "Escape_St1_Aud", "Escape_St1_Bac",
         "Escape_St1_Lgts", "Escape_St1_LW"},
        // #1440
        {"Escape_Off", "Escape_Off_Art", "Escape_Off_Aud",
         "Escape_Off_Spt", "Escape_Off_Lgts", "Escape_Intro-Off_Spt",
         "Escape_Intro-Off_Aud", "Escape_Off_LW"},
        // #1442
        {"Escape_Intro", "Escape_Intro_Art", "Escape_Intro_Aud",
         "Escape_Intro_Bac", "Escape_Intro_Spt", "Escape_Intro_Lgts",
         "Escape_Intro_LW"},
        // #1446
        {"Escape_Off_Bac", "Escape_Off-R1_Bac", "Escape_R1",
         "Escape_R1_Art", "Escape_R1_Aud", "Escape_R1_Bac",
         "Escape_R1_Spt", "Escape_R1_Lgts", "Escape_R1_LW",
         "Escape_R1-R2_Slc", "Escape_R1-R2_Aud", "Escape_R1-R2_Slc_lgts",
         "Edge_SB01_Mus"},
        // #1449
        {"Escape_Off_CS"},
        // #1450
        {"Escape_Off-R1_Spt"},
        // #1451
        {"Escape_Off-R1_Slc", "Escape_Off-R1_Slc_Lgts", "Escape_Off-R1_Aud"},
    };
    s.playable_checkpoint = s.default_checkpoint;
    return s;
}

ChapterSpec jacknife() {
    ChapterSpec s;
    s.id = "SP02";
    s.title = "Jacknife";
    s.persistent = "Stormdrain_p";
    s.default_checkpoint = "Canals";
    s.completion = {"Cranes_p", "SP03_Start"};
    s.assets = {"FX_TextureGeneric", "A_VO_SP_Static"};
    s.volume_levels = {"Stormdrain_All", "Stormdrain_All-std_Slc", "Stormdrain_Std",
                       "Stormdrain_Std-StdP_Slc", "Stormdrain_StdP", "Stormdrain_StdE",
                       "Stormdrain_Roof", "Stormdrain_boss"};
    populate(s, 11, {
        {"Stormdrain_All", {0}},
        {"Stormdrain_All_Art", {0}},
        {"Stormdrain_All_Aud", {0}},
        {"Stormdrain_All_Bac", {0}},
        {"Stormdrain_All_SPT", {0}},
        {"Stormdrain_All_Art_Lgts", {0}},
        {"Stormdrain_All-std_Slc", {0, 1}},
        {"Stormdrain_All-std_Slc_Spt", {0, 1}},
        {"Stormdrain_All-std_Aud", {0, 1}},
        {"Stormdrain_All-std_Slc_Lgts", {0, 1}},
        {"Stormdrain_Std", {1, 2}},
        {"Stormdrain_Std_Art", {1, 2}},
        {"Stormdrain_Std_Aud", {1, 2}},
        {"Stormdrain_Std_Bac", {1, 2}},
        {"Stormdrain_Std_Spt", {1, 2}},
        {"Stormdrain_Std_Lgts", {1, 2}},
        {"Stormdrain_Std-StdP_Slc", {1, 2, 3}},
        {"Stormdrain_Std-StdP_Slc_Spt", {1, 2, 3, 4}},
        {"Stormdrain_Std-StdP_Aud", {1, 2, 3}},
        {"Stormdrain_Std-StdP_slc_Lgts", {1, 2, 3}},
        {"Stormdrain_StdP", {3, 4}},
        {"Stormdrain_StdP_Art", {3, 4}},
        {"Stormdrain_StdP_Aud", {3, 4}},
        {"Stormdrain_StdP_Bac", {}},
        {"Stormdrain_StdP_Spt", {3, 4}},
        {"Stormdrain_StdP_Lgts", {3, 4}},
        {"Stormdrain_StdP-StdE_slc", {3, 4, 5}},
        {"Stormdrain_StdP-StdE_slc_Spt", {3, 4, 5, 6, 7}},
        {"Stormdrain_StdP-StdE_Aud", {3, 4, 5, 6}},
        {"Stormdrain_StdP-StdE_slc_Lgts", {3, 4, 5, 6}},
        {"Stormdrain_StdE", {5, 6, 7}},
        {"Stormdrain_StdE_Art", {5, 6, 7}},
        {"Stormdrain_StdE_Aud", {5, 6, 7}},
        {"Stormdrain_StdE_Bac", {5, 6, 7}},
        {"Stormdrain_StdE_Spt", {5, 6, 7}},
        {"Stormdrain_StdE_Lgts", {5, 6, 7}},
        {"Stormdrain_StdE-Out_slc", {5, 8}},
        {"Stormdrain_StdE-Out_slc_Spt", {6, 7, 8}},
        {"Stormdrain_StdE-Out_Blding_slc", {6, 7, 8}},
        {"Stormdrain_StdE-Out_Aud", {5, 6, 7}},
        {"Stormdrain_StdE-Out_slc_lgts", {5, 6, 7, 8}},
        {"Stormdrain_Roof", {8}},
        {"Stormdrain_Roof_Art", {8}},
        {"Stormdrain_Roof_Aud", {8}},
        {"Stormdrain_Roof_Bac", {8}},
        {"Stormdrain_Roof_spt", {8}},
        {"Stormdrain_Roof_LW", {8, 10}},
        {"Stormdrain_boss_Slc", {8, 9, 10}},
        {"Stormdrain_boss_Slc_spt", {8, 9}},
        {"Stormdrain_boss_Slc_Aud", {8, 9, 10}},
        {"Stormdrain_boss_Slc_Lgts", {9, 10}},
        {"Stormdrain_boss", {8, 9, 10}},
        {"Stormdrain_boss_art", {9, 10}},
        {"Stormdrain_boss_Aud", {9, 10}},
        {"Stormdrain_boss_Bac", {}},
        {"Stormdrain_boss_Spt", {9, 10}},
        {"Stormdrain_StdE_Roof_Bac", {5, 6, 7, 8, 9}},
        {"Stormdrain_bac", {0, 1, 2, 5, 6, 7, 8, 9, 10}},
        {"Stormdrain_All_Std_Bac", {0, 1, 2}},
        {"Stormdrain_Std_StdE_Bac", {1, 2, 5, 6}},
        {"Stormdrain_Roof_boss_Bac", {8, 9, 10}},
        {"Stormdrain_StdE_Roof_boss_Bac", {6, 7, 8, 9, 10}},
        {"Stormdrain_Ext_Lgts", {0, 1, 2, 5, 6, 7, 8, 9, 10}},
        {"Stormdrain_Roof_lgts", {8, 9, 10}},
        {"Stormdrain_SB01_Mus", {0, 1, 2, 3, 4}},
        {"Stormdrain_SB02_Mus", {5, 6, 7, 8, 9, 10}},
        {"Stormdrain_SL01_Mus", {}},
        {"Stormdrain_LookAt", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}},
    });
    s.checkpoints = {
        {"Canals", 0, 0},
        {"Canals_checkpoint_1", 0, 10},
        {"Canals_checkpoint_2", 0, 15},
        {"Canals_checkpoint_3", 0, 20},
        {"Sluice_canals1", 1, 25},
        {"Container", 1, 30},
        {"Container_cp1", 2, 35},
        {"Container_cp2", 2, 40},
        {"Container_cp3", 2, 45},
        {"Gate1", 3, 50},
        {"PillarRoom_Savepoint", 4, 55},
        {"Gate1_cp1", 4, 60},
        {"Gate1_cp2", 4, 65},
        {"Gate_3", 4, 70},
        {"Gate_4", 4, 75},
        {"Gate_5", 4, 75},
        {"Gate_6", 4, 75},
        {"Gate_8", 4, 80},
        {"Gate_7", 4, 80},
        {"Gate_9", 4, 80},
        {"Gate1_cp5", 4, 85},
        {"Gate1_cp4", 4, 85},
        {"Gate1_cp6", 4, 85},
        {"Waterfall", 5, 90},
        {"Chute2", 6, 95},
        {"Exit_checkpoint1", 6, 100},
        {"Exit_checkpoint2", 6, 105},
        {"Exit_checkpoint3", 6, 110},
        {"bottons", 6, 115},
        {"construction", 7, 120},
        {"Sluice_out1", 7, 125},
        {"Sluice_Out_RoofUp", 8, 130},
        {"ChaseJK", 8, 135},
        {"JKfight", 8, 140},
        {"after_loading_boss", 9, 143},
        {"Boss_checkpoint1", 9, 145},
        {"jk_lastjump", 9, 150},
    };
    // #1136 names descriptor #741 twice. Retire that package once.
    s.unload_groups = {
        // #1120
        {"Stormdrain_StdE", "Stormdrain_StdE_Art", "Stormdrain_StdE_Aud",
         "Stormdrain_StdE_Spt", "Stormdrain_StdE_Bac", "Stormdrain_StdE_Lgts",
         "Stormdrain_Std_StdE_Bac", "Stormdrain_StdP-StdE_slc_Spt"},
        // #1121
        {"Stormdrain_StdP", "Stormdrain_StdP_Art", "Stormdrain_StdP_Aud",
         "Stormdrain_StdP_Spt", "Stormdrain_StdP_Bac", "Stormdrain_Std-StdP_Slc",
         "Stormdrain_Std-StdP_Slc_Spt", "Stormdrain_Std-StdP_Aud", "Stormdrain_Std-StdP_slc_Lgts",
         "Stormdrain_StdP_Lgts"},
        // #1123
        {"Stormdrain_SB01_Mus"},
        // #1124
        {"Stormdrain_SL01_Mus"},
        // #1125
        {"Stormdrain_StdE_Spt", "Stormdrain_StdE_Bac", "Stormdrain_StdE_Lgts",
         "Stormdrain_Std_StdE_Bac"},
        // #1130
        {"Stormdrain_All", "Stormdrain_All_Art", "Stormdrain_All_Aud",
         "Stormdrain_All_SPT", "Stormdrain_All_Bac", "Stormdrain_All_Art_Lgts"},
        // #1132
        {"Stormdrain_StdP-StdE_slc", "Stormdrain_StdP-StdE_Aud", "Stormdrain_StdP-StdE_slc_Lgts"},
        // #1133
        {"Stormdrain_Roof_spt", "Stormdrain_StdE-Out_slc_lgts", "Stormdrain_StdE-Out_slc",
         "Stormdrain_StdE-Out_Aud", "Stormdrain_Roof_Art", "Stormdrain_Roof",
         "Stormdrain_Roof_Bac", "Stormdrain_StdE-Out_Blding_slc"},
        // #1136
        {"Stormdrain_Std", "Stormdrain_Std_Art", "Stormdrain_Std_Aud",
         "Stormdrain_Std_Spt", "Stormdrain_Std_Bac", "Stormdrain_All-std_Slc_Lgts",
         "Stormdrain_All-std_Slc_Spt", "Stormdrain_All-std_Slc", "Stormdrain_All-std_Aud",
         "Stormdrain_All_Art_Lgts", "Stormdrain_bac", "Stormdrain_All_Std_Bac",
         "Stormdrain_Std_Lgts", "Stormdrain_Ext_Lgts"},
        // #1137
        {"Stormdrain_StdE-Out_slc", "Stormdrain_StdE-Out_slc_lgts", "Stormdrain_StdE-Out_Aud"},
    };
    s.playable_checkpoint = s.default_checkpoint;
    return s;
}

// A deque: callers keep pointers to the chapters.
std::deque<ChapterSpec>& chapters() {
    static std::deque<ChapterSpec> all{edge(), flight(), jacknife()};
    return all;
}

const ChapterSpec* lookup(const std::string& name, std::string ChapterSpec::*field) {
    const auto key = NameTable::lower(name);
    for (const auto& chapter : chapters())
        if (NameTable::lower(chapter.*field) == key) return &chapter;
    return nullptr;
}
}  // namespace

const ChapterSpec* chapter_for_id(const std::string& id) {
    return lookup(id, &ChapterSpec::id);
}

const ChapterSpec* chapter_for_map(const std::string& persistent) {
    return lookup(persistent, &ChapterSpec::persistent);
}

Levels add_chapters(std::istream& table) {
    std::deque<ChapterSpec> read;
    int row = 0;
    for (std::string line; std::getline(table, line);) {
        ++row;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        Levels cells;  // names may hold spaces
        std::istringstream split(line);
        for (std::string cell; std::getline(split, cell, '\t');) cells.push_back(cell);
        const auto bad = [&](const std::string& why) {
            return std::runtime_error("chapter table line " + std::to_string(row) + ": " + why);
        };
        const auto number = [&](const std::string& text) {
            if (text.empty() || text.size() > 6 || text.find_first_not_of("0123456789") != std::string::npos)
                throw bad("expected a number: " + text);
            return unsigned(std::stoul(text));
        };
        const auto& key = cells.front();
        const Levels rest(cells.begin() + 1, cells.end());
        if (key == "chapter") {
            if (rest.size() != 4) throw bad("expected id, title, persistent map and zone count");
            ChapterSpec next;
            next.id = rest[0];
            next.title = rest[1];
            next.persistent = rest[2];
            const auto zones = number(rest[3]);
            if (!zones || zones > 64) throw bad("bad zone count");
            next.zones.resize(zones, Levels{next.persistent});
            read.push_back(std::move(next));
            continue;
        }
        if (read.empty()) throw bad("expected a chapter first");
        auto& spec = read.back();
        const auto level = [&](const std::string& name) {
            if (const auto* disk = spec.sublevel(name); disk && *disk == name) return name;
            throw bad("unknown level " + name);
        };
        if (key == "level" && !rest.empty()) {
            if (spec.sublevel(rest[0])) throw bad("duplicate level " + rest[0]);
            spec.sublevels.push_back(rest[0]);
            for (size_t i = 1; i < rest.size(); ++i) {
                const auto zone = number(rest[i]);
                if (zone >= spec.zones.size()) throw bad("no zone " + rest[i]);
                spec.zones[zone].push_back(rest[0]);
            }
        } else if (key == "checkpoint" && rest.size() == 3) {
            const auto zone = number(rest[1]);
            if (zone >= spec.zones.size() || spec.checkpoint(rest[0])) throw bad("bad checkpoint " + rest[0]);
            spec.checkpoints.push_back({rest[0], zone, int(number(rest[2]))});
        } else if (key == "default" && rest.size() == 1) {
            if (!spec.checkpoint(rest[0])) throw bad("unknown checkpoint " + rest[0]);
            spec.default_checkpoint = spec.playable_checkpoint = rest[0];
        } else if (key == "completion" && (rest.size() == 1 || rest.size() == 2)) {
            spec.completion = {rest[0], rest.size() == 2 ? rest[1] : ""};  // the last chapter names no checkpoint
        } else if ((key == "live" || key == "load" || key == "volume") && rest.size() >= 2) {
            const auto id = number(rest[0]);
            Levels members;
            auto next = spec.sublevels.begin();
            for (size_t i = 1; i < rest.size(); ++i) {
                next = std::find(next, spec.sublevels.end(), rest[i]);
                if (next == spec.sublevels.end()) throw bad("unknown, unordered or duplicate member " + rest[i]);
                members.push_back(*next++);
            }
            if (key == "live") {
                if (id != spec.live_sets.size()) throw bad("nonsequential live set");
                members.insert(members.begin(), spec.persistent);
                spec.live_sets.push_back(std::move(members));
            } else {
                auto& requests = key == "load" ? spec.loads : spec.streaming_volumes;
                if (!id || std::any_of(requests.begin(), requests.end(), [&](const auto& r) {
                        return r.export_number == id;
                    })) throw bad("invalid request export");
                requests.push_back({id, std::move(members)});
            }
        } else if (key == "unload" && !rest.empty()) {
            spec.unload_groups.emplace_back();
            for (const auto& name : rest) spec.unload_groups.back().push_back(level(name));
        } else if (key == "asset" && rest.size() == 1) {
            spec.assets.push_back(rest[0]);
        } else if (key == "volumes" && rest.size() == 1) {
            spec.volume_levels.push_back(level(rest[0]));
        } else {
            throw bad("unknown row " + line);
        }
    }
    if (table.bad()) throw std::runtime_error("chapter table read failed");
    for (const auto& spec : read)
        if (spec.default_checkpoint.empty()) throw std::runtime_error(spec.id + ": no default checkpoint");
    Levels refused;
    for (auto& spec : read) {
        auto* known = chapter_for_id(spec.id);
        if (known && (known->persistent != spec.persistent || known->sublevels != spec.sublevels)) refused.push_back(spec.id);
        if (!known && !chapter_for_map(spec.persistent)) chapters().push_back(std::move(spec));
        else if (known && known->persistent == spec.persistent && known->sublevels == spec.sublevels &&
                 known->live_sets.empty() && known->loads.empty() && known->streaming_volumes.empty()) {
            // Enrich an existing description without changing its restore indices.
            for (auto& chapter : chapters()) if (&chapter == known) {
                chapter.live_sets = std::move(spec.live_sets);
                chapter.loads = std::move(spec.loads);
                chapter.streaming_volumes = std::move(spec.streaming_volumes);
            }
        }
    }
    return refused;
}

const Checkpoint* ChapterSpec::checkpoint(const std::string& name) const {
    const auto key = NameTable::lower(name);
    for (const auto& cp : checkpoints)
        if (NameTable::lower(cp.name) == key) return &cp;
    return nullptr;
}

const std::string* ChapterSpec::sublevel(const std::string& name) const {
    const auto key = NameTable::lower(name);
    for (const auto& level : sublevels)
        if (NameTable::lower(level) == key) return &level;
    return nullptr;
}

const Levels& chapter_levels(const Levels& levels) {
    auto* spec = levels.empty() ? nullptr : chapter_for_map(levels.front());
    if (!spec || levels.front() != spec->persistent)
        throw std::runtime_error("expected persistent-first chapter manifest");
    for (const auto& zone : spec->zones)
        if (levels.size() == zone.size() && std::is_permutation(levels.begin(), levels.end(), zone.begin()))
            return zone;
    throw std::runtime_error("invalid restore set for " + spec->persistent);
}

Levels read_chapter_levels(std::istream& stream) {
    Levels levels;
    for (std::string name; stream >> name;) levels.push_back(name);
    if (stream.bad() || !stream.eof()) throw std::runtime_error("chapter manifest read failed");
    return chapter_levels(levels);
}

Levels read_chapter_levels(const std::string& file) {
    auto stream = amr::vfs::input(file);
    if (!stream) throw std::runtime_error("cannot read " + file);
    return read_chapter_levels(stream);
}

Levels startup_packages() {
    return {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "TdSharedContent", "TdSpContent"};
}

int zone_to_read(const ChapterSpec& spec, int zone) {
    if (zone < 0) return -1;
    if (!spec.reads_after.empty()) return size_t(zone) < spec.reads_after.size() ? int(spec.reads_after[size_t(zone)]) : -1;
    bool here = false;
    for (const auto& cp : spec.checkpoints) {
        if (int(cp.zone) == zone) here = true;
        else if (here) return int(cp.zone);
    }
    return -1;
}

Levels late_levels(const ChapterSpec& spec, const Levels& zone) {
    Levels late;
    const auto in = [](const Levels& levels, const std::string& name) {
        return std::find(levels.begin(), levels.end(), name) != levels.end();
    };
    std::vector<const ChapterSpec::Request*> with;  // the actions that bring at least half of their levels to this zone
    for (const auto& load : spec.loads) {
        const auto own = size_t(std::count_if(load.levels.begin(), load.levels.end(), [&](const auto& name) { return in(zone, name); }));
        if (load.levels.size() > 1 && 2 * own >= load.levels.size()) with.push_back(&load);
    }
    for (const auto& name : spec.sublevels)
        if (!in(zone, name) && std::any_of(with.begin(), with.end(), [&](const auto* load) { return in(load->levels, name); }))
            late.push_back(name);
    return late;
}

Levels scene_levels(const ChapterSpec& spec, const Levels& zone) {
    auto levels = zone;
    const auto late = late_levels(spec, zone);
    levels.insert(levels.end(), late.begin(), late.end());
    return levels;
}

Levels chapter_packages(const Levels& levels) {
    const auto* spec = levels.empty() ? nullptr : chapter_for_map(levels.front());
    const bool live = spec && std::find(spec->live_sets.begin(), spec->live_sets.end(), levels) != spec->live_sets.end();
    const bool scene = spec && std::any_of(spec->zones.begin(), spec->zones.end(),
        [&](const auto& zone) { return levels.size() > zone.size() && scene_levels(*spec, zone) == levels; });
    const auto& zone = live || scene ? levels : chapter_levels(levels);
    const auto& assets = spec->assets;
    auto names = startup_packages();
    names.insert(names.end(), assets.begin(), assets.end());
    names.insert(names.end(), zone.begin(), zone.end());
    return names;
}

void prepare_collision_cook(World& world) {
    // The fixed-brush cooker walks every export. Stormdrain_All_Art contains
    // a Canal bridge prefab whose template brush has no placed actor to bind.
    // Exclude only templates from the static pass, keeping all placed copies.
    auto* blocker = world.linker().find_class("Engine.BlockingVolume");
    if (!blocker) throw std::runtime_error("missing BlockingVolume metadata");
    auto* info = world.world_info();
    const auto* chapter = info && info->package ? chapter_for_map(info->package->name()) : nullptr;
    if (!chapter) throw std::runtime_error("expected an adopted story world");
    for (auto* object : world.linker().objects()) {
        if (!object || !(object->flags & RF_ArchetypeObject) || !object->is_a(blocker) ||
            !object->package || !chapter->sublevel(object->package->name())) continue;
        if (object->outer && object->outer->cls && object->outer->cls->name != names().make("Level"))
            world.set_bool(object, "bStatic", false);
    }
}
}  // namespace amr::campaign
