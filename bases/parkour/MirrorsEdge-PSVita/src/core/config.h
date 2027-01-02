// UE3 config and localization: reads loose PC files or a coalesced container and
// applies `config` / `localized` class default object properties from it.
//
// The container is the Xbox 360 "coalesced" file (CookedXenon/Coalesced_INT.bin
// and friends). Format, verified byte for byte against the game's files
// (docs/CONFIG.md): every int32 is big-endian, every string is an FString whose
// length is that big-endian int32 and whose UTF-16 code units are little-endian.
//
//   int32 file_count
//   file_count x { FString path, int32 section_count,
//                  section_count x { FString name, int32 key_count,
//                                    key_count x { FString key, FString value } } }
//
// One container holds both the ini files ("AliceGame.ini", "Engine.ini" ...) and
// the localization files ("Engine.int", "AliceGame.int" ...).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "linker.h"
#include "cache_hash.h"

namespace amr {

// One key=value line. `op` is the UE3 source operator that prefixed the key
// ('+' append-if-missing, '.' append, '-' remove, '!' clear). Cooked files hold
// the merged values, so the operator is normally absent; one '+' line survives
// in the game's data and is treated as an append.
struct ConfigKey {
    std::string key;
    std::string value;
    char op = 0;

    bool read_int(int32_t* out, const std::string& member = {}) const;
    bool read_float(float* out, const std::string& member = {}) const;
};

struct ConfigSection {
    std::string name;
    std::vector<ConfigKey> keys;

    // First entry whose key matches (case-insensitive), or nullptr.
    const ConfigKey* find(const std::string& key) const;
    int count(const std::string& key) const;
};

struct ConfigFile {
    std::string path;  // path as stored in the container
    std::string name;  // basename, e.g. "Xe-AliceGame.ini"
    std::string stem;  // basename without its extension, e.g. "Xe-AliceGame"
    std::vector<ConfigSection> sections;
    int keys = 0;      // stored keys, comments excluded

    const ConfigSection* section(const std::string& name) const;
};

struct ConfigDb {
    std::vector<ConfigFile> files;
    std::string language;  // of load_pc_config, such as "FRA"
    int sections = 0;
    int keys = 0;
    int comments = 0;  // ';' lines the cooker kept as data
    int sources = 0;   // loose files merged, before localization fallback

    // File by basename or stem (case-insensitive).
    const ConfigFile* file(const std::string& name) const;
    // File a class config_name names: an exact stem match, else the shortest
    // stem that ends with the name, so "Game" finds "Xe-AliceGame.ini".
    const ConfigFile* file_for_config(const std::string& config_name) const;
    // Localization file of a package: "<Package>.<language>", where the
    // extension is the container's language (".int" for English, ".deu",
    // ".fra", ".esn", ".ita", ".jpn" ...). ".int" wins if both exist.
    const ConfigFile* localization_file(const std::string& package_name) const;
    const ConfigSection* section(const std::string& file_name, const std::string& section) const;
};

// Reads a coalesced container from disk, or from memory (parse_coalesced is for
// tests). `err` receives a one-line reason on failure.
bool load_coalesced(const std::string& path, ConfigDb* db, std::string* err,
                    Sha256Digest* digest = nullptr);
bool parse_coalesced(const void* data, size_t size, ConfigDb* db, std::string* err);

// Loose PC config, in precedence order. Merge BaseX/DefaultX into X.ini.
// A selected translation overlays INT by key, not by replacing whole files.
bool merge_pc_config(const std::string& path, const std::string& bytes,
                     ConfigDb* db, std::string* err);
// Drop the title's snapshot after replacing loose sources in a running process.
// Pack changes are detected automatically.
void invalidate_pc_config();
// `language` is a folder of the player's Localization folders: INT, FRA, DEU, JPN...
// Only the title keeps a copy. The next chapter takes it or reads the files
// itself, leaving no cached database in either case.
bool load_pc_config(const std::string& game_root, const std::string& language,
                    ConfigDb* db, std::string* err, bool keep_snapshot = false);

// The text behind a value of a localisation file, quotes and escapes taken off as the PC does (0113ab20).
std::string localized_text(const std::string& value);
// Core.Object.Localize (010e41d0): the text in the chosen language, else in INT, else nothing.
std::string localize(const ConfigDb& db, const std::string& section, const std::string& key,
                     const std::string& package);

struct ConfigStats {
    int classes = 0;              // classes with a CDO whose values were visited
    int classes_with_config = 0;  // ... of which declare a config property
    int classes_with_localized = 0;
    int classes_with_section = 0;    // found their own section (config pass)
    int classes_without_file = 0;    // config_name with no file in the container
    int props_applied = 0;           // config values imported from an own section
    int props_inherited = 0;         // config values copied down from a super CDO
    int props_no_value = 0;          // config properties with no key anywhere
    int localized_applied = 0;
    int localized_inherited = 0;
    int localized_no_value = 0;
    int import_failed = 0;       // values that could not be parsed
    int objects_missing = 0;     // object/class paths that did not resolve
    // Grouped diagnostics.
    std::map<std::string, int> failed;           // reason -> count
    std::map<std::string, std::string> failed_example;  // reason -> "Class.Prop = value"
    std::map<std::string, int> missing_objects;  // path -> count
    std::map<std::string, int> unknown_keys;     // "File [Section] Key" -> count
    std::map<std::string, int> applied_by_kind;  // property kind -> config values imported
    int sections_matched = 0;    // section names that name a loaded class
    int sections_unmatched = 0;  // ... and those that do not
    std::vector<std::string> unmatched_sections;  // "File [Section]" (capped)
};

// Applies the config values (game_ini) and the localized values (loc) to every
// class default object. `loc` and `game_ini` may be the same container: one
// coalesced file holds both the ini and the .int files.
//
// Rule, matching UE3's construct-then-LoadConfig order: classes are walked
// super-first; a class reads its own "[Package.Class]" section, and where it has
// no key it takes the value its superclass's config produced, unless the class
// itself changed the property's default in its package.
ConfigStats apply_config(Linker& lk, const ConfigDb& game_ini, const ConfigDb& loc);

// One object whose values have a section of their own, "[SP01a UIDataProvider_TdMaps]" (01110bf8 for the texts).
// False when the configuration has no such section.
bool apply_object_config(Linker& lk, const ConfigDb& db, Object* object, const std::string& name);

}  // namespace amr
