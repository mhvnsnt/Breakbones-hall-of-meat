// The decode of kept clips and meshes on the reader thread: every asset of the first two chapters, bit for bit,
// and what happens when the thread is late.
#include "test.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "core/animtree.h"
#include "core/decode_ahead.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_matinee.h"
#include "core/me_placement.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/object_set.h"
#include "core/world.h"

using namespace amr;

namespace {
template<class T> struct Set {
    Set(T& place, T value) : place_(place), before_(place) { place = value; }
    ~Set() { place_ = before_; }
    T& place_;
    const T before_;
};

struct Assets { std::vector<Object*> clips, meshes; };

// The assets of the packages in memory that `seen` does not have yet. Their bytes are kept, and the packages closed.
Assets keep_all(Linker& lk, std::set<std::string>& seen) {
    Assets assets;
    std::vector<Object*> all;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        for (auto* object : lk.package_exports(i)) {
            if (!object || !object->cls || !object->props || object->export_index < 0 || !object->package ||
                (object->flags & RF_ClassDefaultObject)) continue;
            const bool clip = object->cls->name == names().make("AnimSequence");
            if (!clip && object->cls->name != names().make("SkeletalMesh")) continue;
            if (!seen.insert(object->package->name() + "." + std::to_string(object->export_index)).second) continue;
            (clip ? assets.clips : assets.meshes).push_back(object);
            all.push_back(object);
        }
    animtree_retain_native_assets(lk, all, "test", true);
    for (const auto& package : lk.packages()) package->release_bytes();
    CHECK(take_native_export_errors().empty());
    return assets;
}

// Asks for all of them and takes them. With decode_ahead_check the cache decodes each one twice and compares.
void take_all(Linker& lk, const Assets& assets, bool late) {
    const auto before = animtree_ahead_work(lk);
    size_t bad = 0;
    for (const auto* list : {&assets.clips, &assets.meshes})
        for (size_t i = 0; i < list->size(); i += 32) {
            const std::vector<Object*> some(list->begin() + ptrdiff_t(i),
                                            list->begin() + ptrdiff_t(std::min(i + 32, list->size())));
            animtree_decode_ahead(lk, some, true);
            CHECK_EQ(animtree_decoded_ahead(lk, true), !late);
            for (auto* object : some) {
                std::string error;
                const bool ok = list == &assets.clips ? animtree_cached_sequence(lk, object, error) != nullptr
                                                      : animtree_cached_mesh(lk, object) != nullptr;
                if (!ok && bad++ < 5) std::printf("    %s: %s\n", object->path().c_str(), error.c_str());
                CHECK(ok);
                CHECK_EQ(object->package->retained_native_export_bytes(size_t(object->export_index)), 0u);
            }
        }
    const auto after = animtree_ahead_work(lk);
    const auto count = assets.clips.size() + assets.meshes.size();
    CHECK_EQ(after.asked - before.asked, count);
    CHECK_EQ(after.taken - before.taken, late ? 0u : count);
    CHECK_EQ(after.late - before.late, late ? count : 0u);
    CHECK_EQ(after.waiting_bytes, 0u);
}

std::string packages_with(const std::string& map) {
    for (const char* name : {"ME_CAMPAIGN_PLAIN", "ME_PLAZA_PLAIN", "ME_MATERIAL_PLAIN"})
        if (const char* folder = std::getenv(name); folder &&
            std::filesystem::exists(std::filesystem::path(folder) / (map + ".upk"))) return folder;
    return {};
}

void every_asset(const char* map) {
    const char* data = std::getenv("ME_SP01_DATA");
    const auto plain = packages_with(map);
    if (!data || plain.empty()) {
        amrtest::skip("set ME_SP01_DATA to the staged data and ME_CAMPAIGN_PLAIN or ME_PLAZA_PLAIN to the packages");
        return;
    }
    Set check(decode_ahead_check, true);
    Set whole(full_skel_mesh, true);  // else no tree waits for a mesh
    Set slow(decode_ahead_slow, false);
    std::set<std::string> seen;
    size_t clips = 0, meshes = 0;
    for (const auto& zone : campaign::chapter_for_map(map)->zones) {
        MeRuntime rt;
        sp01::boot(rt, data, plain, zone, "INT");
        World world(rt.linker, *rt.vm);
        const auto assets = keep_all(rt.linker, seen);
        take_all(rt.linker, assets, false);
        clips += assets.clips.size();
        meshes += assets.meshes.size();
    }
    std::printf("    %s: %zu clips and %zu meshes, the same bits\n", map, clips, meshes);
    CHECK(clips && meshes);
}
}  // namespace

TEST(decode_ahead_every_asset_of_edge) { every_asset("Edge_p"); }
TEST(decode_ahead_every_asset_of_flight) { every_asset("Escape_p"); }

// The one mesh of the game that a shot meets triangle by triangle. No chapter above has it. Its package is closed when
// the policeman comes, and the reader has it or not.
// ME_RIOT_PACKAGES as in test_me_riot_shield.cpp.
TEST(decode_ahead_keeps_the_triangles_of_the_riot_shield) {
    const char* folder = std::getenv("ME_RIOT_PACKAGES");
    if (!folder) {
        amrtest::skip("ME_RIOT_PACKAGES unset");
        return;
    }
    for (const bool at_once : {true, false}) {
        Set check(decode_ahead_check, true);
        Set whole(full_skel_mesh, true);
        Set slow(decode_ahead_slow, at_once);
        Linker lk;
        std::string error;
        for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "WP_RiotShield"}) {
            auto package = Package::load_file(std::string(folder) + "/" + name + ".upk", Package::Mode::kStream, &error);
            if (!package) throw std::runtime_error(name + (": " + error));
            lk.add_package(std::move(package));
        }
        InstanceStats instances;
        lk.link();
        instantiate_all(lk, &instances);
        Vm vm(lk);
        World world(lk, vm);
        std::set<std::string> seen;
        const auto assets = keep_all(lk, seen);
        if (!at_once) take_all(lk, assets, false);
        size_t plates = 0;  // TdGame has a copy of the mesh
        for (auto* mesh : assets.meshes)
            for (const auto& bone : animtree_cached_mesh(lk, mesh)->bone_triangles) {
                ++plates;
                CHECK_EQ(bone.triangles.size(), 1086u);
            }
        CHECK_EQ(plates, 2u);
    }
}

TEST(decode_ahead_every_asset_of_the_tutorial) {
    const char* root = std::getenv("D");
    if (!root) {
        amrtest::skip("set D to the expanded GOG data root");
        return;
    }
    Set check(decode_ahead_check, true);
    Set whole(full_skel_mesh, true);  // else no tree waits for a mesh
    Set slow(decode_ahead_slow, false);
    MeRuntime rt;
    if (!rt.boot(root, "INT", [](const std::string&) {}, MeRuntime::Use::OfflineCook)) {
        amrtest::skip("no tutorial in D");
        return;
    }
    World world(rt.linker, *rt.vm);
    std::set<std::string> seen;
    const auto assets = keep_all(rt.linker, seen);
    CHECK(assets.clips.size() > 1000 && assets.meshes.size() > 10);
    std::printf("    %zu clips and %zu meshes\n", assets.clips.size(), assets.meshes.size());

    // What nobody asks for any more: the level left, before or after the decode.
    ObjectSet leaving;
    std::vector<Object*> some(assets.meshes.begin(), assets.meshes.begin() + 4);
    for (auto* mesh : some) leaving.insert(mesh);
    animtree_decode_ahead(rt.linker, some, false);
    animtree_decode_ahead(rt.linker, some, false);
    CHECK_EQ(animtree_ahead_work(rt.linker).asked, 4u);
    animtree_decode_ahead(rt.linker, {assets.clips.front()}, true);
    animtree_remove_level(world, leaving);
    CHECK_EQ(animtree_ahead_work(rt.linker).dropped, 4u);
    std::string error;
    CHECK(animtree_decoded_ahead(rt.linker, true));
    CHECK(animtree_ahead_work(rt.linker).waiting_bytes > 0);
    CHECK(animtree_cached_sequence(rt.linker, assets.clips.front(), error));
    CHECK_EQ(animtree_ahead_work(rt.linker).waiting_bytes, 0u);

    // The thread is too late for the first half, and in time for the second.
    Assets first, second;
    for (size_t i = 1; i < assets.clips.size(); ++i) (i % 2 ? first : second).clips.push_back(assets.clips[i]);
    for (size_t i = 0; i < assets.meshes.size(); ++i) (i % 2 ? first : second).meshes.push_back(assets.meshes[i]);
    {
        Set late(decode_ahead_late, true);
        take_all(rt.linker, first, true);
    }
    take_all(rt.linker, second, false);
}

// A bind that leaves no time: the questions about the level come in steps, one scene, track or mesh each, and in the
// end the thread knows as much as when they come at once.
TEST(decode_ahead_asks_about_a_level_in_steps) {
    const char* data = std::getenv("ME_SP01_DATA");
    const std::string name = "Escape_St1_Spt";
    const auto plain = packages_with(name);
    if (!data || plain.empty()) {
        amrtest::skip("set ME_SP01_DATA to the staged data and ME_CAMPAIGN_PLAIN or ME_PLAZA_PLAIN to the packages");
        return;
    }
    Set slow(decode_ahead_slow, false);
    const auto& zones = campaign::chapter_for_map("Escape_p")->zones;
    const auto zone = std::find_if(zones.begin(), zones.end(), [&](const auto& levels) {
        return std::find(levels.begin(), levels.end(), name) != levels.end();
    });
    CHECK(zone != zones.end());
    size_t asked[2] = {}, steps[2] = {}, least = 0;
    for (const bool hurry : {false, true}) {
        MeRuntime rt;
        sp01::boot(rt, data, plain, *zone, "INT");
        World world(rt.linker, *rt.vm);
        instance_me_meshes(world);
        register_kismet_natives(*rt.vm, world);
        std::string why;
        CHECK(world.adopt_levels(*zone, &why));
        sp01::StoryTemplates templates;
        sp01::retain_story_animations(rt.linker, {}, &templates);
        for (const auto& package : rt.linker.packages()) package->release_bytes();
        auto& ahead = templates.ahead;
        least = ahead.scenes.size() + ahead.meshes.size();
        CHECK(!ahead.scenes.empty() && !ahead.meshes.empty());
        do ++steps[hurry];
        while (!sp01::ask_ahead(world, ahead, [&] { return hurry; }));
        CHECK(ahead.scenes.empty() && ahead.cast.empty() && ahead.meshes.empty());
        asked[hurry] = animtree_ahead_work(rt.linker).asked;
    }
    std::printf("    %zu clips and meshes in %zu steps\n", asked[1], steps[1]);
    CHECK_EQ(steps[0], size_t(1));
    CHECK(steps[1] > least);
    CHECK(asked[0] > 0);
    CHECK_EQ(asked[1], asked[0]);
}

TEST(decode_ahead_comparison_sees_one_bit) {
    AnimSequence clip;
    clip.tracks.resize(2);
    clip.tracks[1].pos.push_back({1, 2, 3});
    clip.tracks[1].rot.push_back({0, 0, 0, 1});
    auto other = clip;
    CHECK(same_decode(clip, other));
    other.tracks[1].rot.set(0, {-0.f, 0, 0, 1});
    CHECK(!same_decode(clip, other));
    // The turns stay in the short form of the package: one bit of it, and the form itself.
    const uint16_t words[] = {40000, 32767, 30000}, one_bit[] = {40001, 32767, 30000};
    clip.tracks[1].rot.pack(words, 1, 3);
    other = clip;
    CHECK(same_decode(clip, other));
    other.tracks[1].rot.pack(one_bit, 1, 3);
    CHECK(!same_decode(clip, other));
    other = clip;
    other.tracks[1].rot.set(0, clip.tracks[1].rot[0]);  // the same turn as four floats
    CHECK(!same_decode(clip, other));
    SkelMesh mesh;
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    auto copy = mesh;
    CHECK(same_decode(mesh, copy));
    copy.vertices[2].weight[3] = 1;
    CHECK(!same_decode(mesh, copy));
    copy = mesh;
    copy.indices[1] = 2;
    CHECK(!same_decode(mesh, copy));
    copy = mesh;
    copy.bone_triangles.resize(1);
    CHECK(!same_decode(mesh, copy));
}
