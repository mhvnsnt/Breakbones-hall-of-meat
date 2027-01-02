#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/sphinx/compiler.h"
#include "sphinx_packages.h"

using namespace amr;
using namespace amr::sphinx;

namespace {

const std::vector<std::string> w1_levels{
    host::first_fight,
    "Chapter1_W1_P",
    "Chapter1_W1_VoT_World",
    "Chapter1_W1_Cin_121",
    "Chapter1_W1_VoT_01",
    "Chapter1_W1_VoT_01_S",
    "Chapter1_W1_VoT_02",
    "Chapter1_W1_VoT_02_S",
    "Chapter1_W1_VoT_03",
    "Chapter1_W1_VoT_03_S",
    "Chapter1_W1_VoT_06b",
    "Chapter1_W1_VoT_06b_S",
    "Chapter1_W1_Music_01",
    "Chapter1_W1_Sound_01",
    "Chapter1_W1_VoT_06_NPC",
};

void row(const char* scope, const char* level, const char* family, const Image& image) {
    const auto& t = image.data();
    std::printf("%s,%s,%s,%zu,%zu,%zu,%zu,%zu,%zu\n", scope, level, family,
                image.bytes(), t.pawns.size(), t.packages.size(), t.slots.size(),
                t.actions.size(), t.records.size());
}

void inventory(const Image& image) {
    const auto& t = image.data();
    for (const auto& package : t.packages) {
        const auto& key = t.assets[t.records[package.record].asset];
        std::map<std::string, unsigned> counts;
        for (Id i = package.slots.first; i < package.slots.first + package.slots.count; ++i) {
            auto slot = t.slots[i];
            const auto cls = slot == invalid_id ? "<null>" : image.text(t.records[t.actions[slot].record].type);
            ++counts[std::string(cls)];
        }
        std::printf("%.*s,%u,%.*s,%u", int(image.text(key.package).size()), image.text(key.package).data(),
                    key.export_number, int(image.text(package.name).size()), image.text(package.name).data(),
                    package.slots.count);
        for (const auto& [type, count] : counts) std::printf(",%s=%u", type.c_str(), count);
        std::putchar('\n');
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: amr_sphinx_compile PACKAGES [--inventory] [LEVEL ...]\n");
        return 2;
    }
    std::vector<std::string> levels;
    const bool dump = argc > 2 && std::string_view(argv[2]) == "--inventory";
    for (int i = dump ? 3 : 2; i < argc; ++i) levels.emplace_back(argv[i]);
    if (levels.empty()) levels = w1_levels;

    Linker linker;
    std::string error;
    if (!host::load(linker, argv[1], levels, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (dump) std::puts("package,export,name,slots,action_counts");
    else std::puts("scope,level,family,image_bytes,pawns,event_packages,slots,unique_actions,records");

    for (const auto& level : linker.packages()) {
        if (std::find(levels.begin(), levels.end(), level->name()) == levels.end()) continue;
        const auto result = compile_level(linker, *level);
        if (!result.image) {
            std::fprintf(stderr, "%s: %s\n", level->name().c_str(), result.error.c_str());
            return 1;
        }
        const auto& image = *result.image;
        if (dump) {
            inventory(image);
            continue;
        }
        row("level", level->name().c_str(), "", image);

        std::set<std::string> families;
        for (const auto& pawn : image.data().pawns) families.emplace(image.text(pawn.family));
        for (const auto& family : families) {
            const auto subset = compile_level(linker, *level, family);
            if (!subset.image) {
                std::fprintf(stderr, "%s: %s\n", level->name().c_str(), subset.error.c_str());
                return 1;
            }
            row("family", level->name().c_str(), family.c_str(), *subset.image);
        }
    }
}
