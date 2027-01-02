// Canonical binary boot records for comparison between builds on one host.
#include "core/instance.h"
#include "core/me_campaign.h"
#include "core/me_sp01.h"
#include "core/streaming.h"
#include "core/world.h"
#include <fstream>

using namespace amr;
int main(int argc, char** argv) {
    if (argc != 3) return 1;
    std::ofstream out(argv[2], std::ios::binary);
    auto put = [&](const auto& x) { out.write(reinterpret_cast<const char*>(&x), sizeof(x)); };
    auto text = [&](const std::string& s) { put(uint32_t(s.size())); out.write(s.data(), s.size()); };
    auto id = [&](const Object* o) { put(o ? o->id : UINT32_MAX); };
    for (auto map : {"Escape_p", "Stormdrain_p"}) {
        const auto& levels = campaign::chapter_for_map(map)->zones.at(0);
        auto files = sp01::packages({"FX_TextureGeneric", "A_VO_SP_Static"});
        files.insert(files.end(), levels.begin(), levels.end());
        std::string error;
        Linker lk;
        for (auto& f : files) {
            auto p = Package::load_file(std::string(argv[1]) + "/" + f + ".upk", &error);
            if (!p) return 2;
            lk.add_package(std::move(p));
        }
        InstanceStats stats;
        if (!lk.link() || !lk.errors().empty() || !instantiate_all(lk, &stats) ||
            stats.tags_failed || stats.failures) return 3;
        Vm vm(lk);
        World world(lk, vm);
        if (!world.adopt_levels(levels, &error) || !world.world_info()) return 4;
        Streaming stream(lk, vm, world);
        if (!stream.initialize({}, &error)) return 5;
        text(map);
        id(world.world_info());
        put(uint32_t(world.actors().size()));
        for (auto* o : world.actors()) {
            id(o);
            if (!o) continue;
            text(o->path());
            id(o->cls); id(o->outer); id(o->archetype);
            put(world.get_vec(o, "Location"));
            put(world.get_rot(o, "Rotation"));
            put(world.get_vec(o, "DrawScale3D"));
            put(world.get_float(o, "DrawScale"));
            put(world.get_bool(o, "bHidden"));
        }
        put(uint32_t(stream.state().size()));
        for (const auto& row : stream.state().levels()) {
            text(row.name); text(row.package);
            put(row.loaded); put(row.visible); put(row.pending); put(row.failed);
        }
        std::fprintf(stderr,"%s %u actors %u levels\n", map, unsigned(world.actors().size()),
                     unsigned(stream.state().size()));
    }
    out.close();
    return out ? 0 : 6;
}
