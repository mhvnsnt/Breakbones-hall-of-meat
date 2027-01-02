#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <utility>

#include "../../tools/me_ad_material.h"
#include "../../tools/me_scene_writer.h"
#include "../../tools/me_sky.h"
#include "core/cache_hash.h"
#include "core/material.h"
#include "core/particle_source.h"
#include "core/mesh.h"
#include "core/me_runtime.h"
#include "core/me_title.h"
#include "core/native_retention.h"
#include "vita/me_title_city.h"
#include "core/me_sp01.h"
#include "core/texture.h"
#include "test.h"
#include "temp_dir.h"
#include "vita/me_scene_material.h"
#include "vita/post_lut.h"
#include "vita/scene_batch.h"
#include "vita/scene_materials.h"
#include "vita/scene_prefetch.h"
#include "vita/texture_pack.h"
#include "vita/frame_pipeline.h"

// Exercise the actual cooker, including material caching and vertex packing.
#define main me_cook_scene_cli_for_test
#include "../../tools/me_cook_scene.cpp"
#undef main
#define main me_sp01_cook_cli_for_test
#include "../../tools/me_sp01_cook.cpp"
#undef main
#define main me_pack_textures_cli_for_test
#include "../../tools/me_pack_textures.cpp"
#undef main

using namespace amr::vita;

TEST(me_scene_mover_neighbours_do_not_count_a_light_twice) {
    const std::vector<std::vector<std::string>> zones{
        {"Map", "Door", "Hall"}, {"Map", "Door", "Hall", "Window"}, {"Map", "Window", "Street"}};
    const std::set<std::string> expected{"Map", "Door", "Hall", "Window"};
    CHECK(amr::me::mover_levels(zones, "Door") == expected);
}

TEST(me_scene_flight_mover_vertices_match_across_zones) {
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) { amrtest::skip("ME_FLIGHT_STAGE is not set"); return; }
    std::map<std::string, std::vector<SceneVertex>> reference;
    size_t compared = 0;
    for (unsigned zone = 0; zone < amr::campaign::chapter_for_id("sp01b")->zones.size(); ++zone) {
        const auto path = std::string(stage) + "/E" + std::to_string(zone) + "/scene/Escape_p.vsc";
        if (!std::filesystem::exists(path)) continue;  // A release can omit zone-only restores.
        SceneData scene;
        std::string error;
        if (!load_scene_file(path, &scene, &error)) throw std::runtime_error(error);
        std::map<std::string, std::vector<SceneVertex>> current;
        for (const auto& d : scene.draws) {
            if (d.binding_index < 0 || !(scene.materials.at(d.material_index).flags & kMaterialVertexLight)) continue;
            const auto& binding = scene.bindings.at(d.binding_index);
            auto& out = current[binding.level + "/" + binding.component];
            const auto* start = scene.vertices.data() + d.first_vertex;
            out.insert(out.end(), start, start + d.vertex_count);
        }
        for (auto& [name, vertices] : current) {
            const auto [it, first] = reference.try_emplace(name, std::move(vertices));
            if (first) continue;
            const bool same = vertices.size() == it->second.size() &&
                !std::memcmp(vertices.data(), it->second.data(), vertices.size() * sizeof(SceneVertex));
            if (!same) std::printf("    %s changed %s\n", path.c_str(), name.c_str());
            CHECK(same);
            compared += vertices.size();
        }
    }
    CHECK(compared > 0);
    std::printf("    %zu repeated mover vertices compared\n", compared);
}

TEST(me_scene_beam_room_does_not_depend_on_the_zone) {
    // The lamp of `Lamp` lights a floor of its own. One zone adds the wall of `Hall` behind it, the other a mirrored
    // wall of `Yard` on the other side.
    using amr::me::story_cook::Cook;
    namespace beam = amr::me::beam;
    const auto sheet = [](float x, bool flipped) {
        std::vector<Vec3> at{{x, -500, -500}, {x, 500, -500}, {x, 0, 500}};
        if (flipped) std::swap(at[1], at[2]);
        return at;
    };
    amr::me::story_cook::ChapterLights chapter;
    const std::map<std::string, std::vector<Vec3>> walls{
        {"Lamp", {{-500, -500, -300}, {0, 500, -300}, {500, -500, -300}}},
        {"Hall", sheet(120, false)}, {"Yard", sheet(-90, true)}};
    const std::vector<std::vector<std::string>> zones{{"Lamp", "Hall"}, {"Yard", "Lamp"}};
    for (const auto& [name, at] : walls) {
        const bool mirrored = name == "Yard";
        chapter.maps[name].add(3, [&](size_t i) { return at[mirrored && i ? 3 - i : i]; }, false, mirrored);
        chapter.neighbours[name] = amr::me::mover_levels(zones, name);
    }
    const auto cook = [&](const std::vector<std::string>& levels, const amr::me::story_cook::ChapterLights* lights) {
        amr::Linker linker;
        Cook c(linker);
        c.chapter = lights;
        c.scene.materials.resize(2);
        c.scene.materials[1].flags = *beam::pack(beam::Light{}) | kMaterialAdditive | kMaterialVertexLight;
        const auto draw = [&](const std::string& level, const std::vector<Vec3>& at, uint32_t material) {
            SceneDraw d;
            d.first_vertex = uint32_t(c.scene.vertices.size());
            d.first_index = uint32_t(c.scene.indices.size());
            d.vertex_count = d.index_count = uint32_t(at.size());
            d.material_index = material;
            d.binding_index = -1;
            for (size_t i = 0; i < at.size(); ++i) {
                SceneVertex v{};
                v.x = at[i].x; v.y = at[i].y; v.z = at[i].z;
                const auto packed = beam::pack(beam::Corner{0, i ? 1.f : 0.f, {0, 0, 1}, {1, 0, 0}, {}});
                if (material) std::memcpy(reinterpret_cast<uint8_t*>(&v) + 12, packed.data(), packed.size());
                c.scene.vertices.push_back(v);
                c.scene.indices.push_back(uint16_t(i));
            }
            if (material) c.beam_draws.push_back(c.scene.draws.size());
            c.scene.draws.push_back(d);
            c.draw_levels.push_back(level);
        };
        draw("Lamp", {{0, 0, 100}, {20, 0, -200}, {-20, 10, -200}}, 1);
        for (const auto& level : levels) draw(level, walls.at(level), 0);
        c.fill_beam_rooms();
        std::vector<std::array<float, 6>> rooms;
        for (int i = 0; i < 3; ++i)
            rooms.push_back(beam::unpack(reinterpret_cast<const uint8_t*>(&c.scene.vertices[i]) + 12).room);
        return rooms;
    };
    const auto near = [](float a, float b) { return std::abs(a - b) <= beam::room_most / 64; };
    const auto alone = cook(zones[0], nullptr);
    CHECK(alone != cook(zones[1], nullptr));  // the walls of one zone only
    const auto first = cook(zones[0], &chapter);
    CHECK(first == cook(zones[1], &chapter));
    CHECK(near(first[0][0], 90) && near(first[0][1], 120) && near(first[0][4], 400));
}

TEST(me_scene_flight_beam_vertices_match_across_zones) {
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) { amrtest::skip("ME_FLIGHT_STAGE is not set"); return; }
    std::map<std::string, std::vector<SceneVertex>> reference;
    size_t compared = 0;
    for (unsigned zone = 0; zone < amr::campaign::chapter_for_id("sp01b")->zones.size(); ++zone) {
        const auto dir = std::string(stage) + "/E" + std::to_string(zone) + "/scene/";
        if (!std::filesystem::exists(dir + "Escape_p.vsc")) continue;
        SceneData scene;
        std::string error, line, level;
        if (!load_scene_file(dir + "Escape_p.vsc", &scene, &error)) throw std::runtime_error(error);
        std::ifstream owners(dir + "source-map.csv");
        std::getline(owners, line);
        std::map<std::string, std::vector<SceneVertex>> current;
        for (const auto& d : scene.draws) {
            if (!std::getline(owners, line)) throw std::runtime_error(dir + ": a draw without its level");
            if (!scene.materials.at(d.material_index).is_beam()) continue;
            auto& out = current[line.substr(line.rfind(',') + 1)];
            const auto* start = scene.vertices.data() + d.first_vertex;
            out.insert(out.end(), start, start + d.vertex_count);
        }
        for (auto& [name, vertices] : current) {
            const auto [it, first] = reference.try_emplace(name, std::move(vertices));
            if (first) continue;
            const bool same = vertices.size() == it->second.size() &&
                !std::memcmp(vertices.data(), it->second.data(), vertices.size() * sizeof(SceneVertex));
            if (!same) std::printf("    %s changed %s\n", dir.c_str(), name.c_str());
            CHECK(same);
            compared += vertices.size();
        }
    }
    CHECK(compared > 0);
    std::printf("    %zu repeated beam vertices compared\n", compared);
}

TEST(me_scene_campaign_sets_and_backdrops) {
    using amr::me::story_cook::Cook;
    CHECK(Cook::is_backdrop_texture("Escape_bac", "Other"));
    CHECK(Cook::is_backdrop_texture("Stormdrain_BAC", "Other"));
    CHECK(Cook::is_backdrop_texture("Edge_Pt1_Bac2", "Other"));
    CHECK(!Cook::is_backdrop_texture("Escape_bac", "M_Advertisement.Test"));
    CHECK(!Cook::is_backdrop_texture("Escape_Off", "Other"));
    const auto& spec = *amr::campaign::chapter_for_id("sp01b");
    const auto sets = selected_sets(spec, "E0,office");
    CHECK_EQ(sets.size(), 2u);
    CHECK(sets.at(0).checkpoint == "Start" && sets.at(1).checkpoint == "Office");
    const auto zone = selected_sets(*amr::campaign::chapter_for_id("sp02"), "E10");
    CHECK(zone.at(0).zone == 10 && zone.at(0).checkpoint.empty());
    for (const char* bad : {"E0,Start", "E9", "E2,", "../E2"}) {
        bool rejected = false;
        try { selected_sets(spec, bad); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
}

TEST(me_scene_campaign_catalog_shares_only_identical_vtx1_files) {
    using namespace amr;
    using me::story_cook::intern_texture;
    amrtest::TempDir tmp("me-catalog-XXXXXX");
    const fs::path root(tmp.path), a = root / "E0/scene", b = root / "E2/scene", catalog = root / "textures";
    fs::create_directories(a);
    fs::create_directories(b);
    TextureData sky;
    sky.name = "test";
    sky.width = sky.height = 4;
    sky.format = TextureFormat::RGB9E5;
    auto& mip = sky.mips.emplace_back();
    mip.width = mip.height = 4;
    mip.data.resize(64);
    std::string why;
    auto add = [&](const fs::path& dir, const char* name) {
        if (!write_vita_texture(sky, (dir / name).string(), &why)) throw std::runtime_error(why);
        return intern_texture(dir, name, catalog);
    };
    const auto first = add(a, "a.vtex");
    CHECK(first == add(b, "b.vtex"));
    CHECK(fs::is_regular_file(catalog / first));
    CHECK(!fs::exists(a / "a.vtex") && !fs::exists(b / "b.vtex"));
    sky.clamp_v = true;
    CHECK(first != add(b, "clamped.vtex"));
    sky.clamp_v = false;
    std::ofstream(catalog / first, std::ios::binary).put('x');
    bool rejected = false;
    try { add(b, "again.vtex"); } catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);
}

TEST(me_scene_campaign_duplicate_dome_slots_pack_once) {
    using namespace amr;
    amrtest::TempDir tmp("me-shared-XXXXXX");
    const fs::path root(tmp.path), dir = root / "E0/scene", catalog = root / "textures";
    fs::create_directories(dir);
    TextureData sky;
    sky.width = sky.height = 4;
    sky.format = TextureFormat::RGB9E5;
    auto& mip = sky.mips.emplace_back();
    mip.width = mip.height = 4;
    mip.data.assign(64, 42);
    std::string why;
    CHECK(write_vita_texture(sky, (dir / "Sky.vtex").string(), &why));
    SceneData scene, loaded;
    scene.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    scene.vertices.resize(3);
    scene.indices = {0, 1, 2};
    scene.draws = {{-1, 0, 3, 0, 3, 0}, {-1, 0, 3, 0, 3, 1}};
    scene.materials = {{0, 0, "Day"}, {1, 0, "Dawn"}};
    scene.textures = {"Sky.vtex", "Sky.vtex"};
    me::story_cook::intern_textures(dir, scene.textures, catalog);
    // The packer resolves loose files relative to its input scene.
    const auto path = catalog / "scene.vsc";
    me::write_scene(path, scene);
    CHECK(load_scene_file(path.string(), &loaded, &why));
    CHECK_EQ(loaded.textures.size(), 2u);
    const auto& name = loaded.textures.at(0);
    CHECK(name == loaded.textures.at(1));
    CHECK_EQ(loaded.materials.at(1).texture_index, 1);
    Sha256Digest digest{};
    uint64_t bytes;
    CHECK(sha256_file((catalog / name).string(), &bytes, &digest));
    CHECK(name == sha256_hex(digest) + ".vtex");
    CHECK(!fs::exists(dir / "Sky.vtex"));
    ::Cook(path).save();
    TexturePack pack;
    const auto file = (catalog / "textures.vtp").string();
    CHECK(pack.open(file, why) && pack.matches({name}));
    std::vector<uint8_t> payload(pack.spans[TexturePack::kLocal].bytes);
    CHECK(pack.upload(file, TexturePack::kLocal, payload.data(), payload.size(), nullptr, 0, why));
    CHECK(payload == mip.data);
}

// ME_FLIGHT_STAGE points at the sp01b directory of a shared E0,E2 cook.
TEST(me_scene_campaign_flight_shared_textures_and_live_bindings) {
    using namespace amr;
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    const auto& spec = *campaign::chapter_for_id("sp01b");
    for (unsigned zone : {0u, 2u}) {
        const auto set = fs::path(stage) / ("E" + std::to_string(zone));
        const auto dir = set / "scene";
        SceneData scene;
        std::string why, line;
        if (!load_scene_file((dir / "Escape_p.vsc").string(), &scene, &why))
            throw std::runtime_error(why);
        std::ifstream meta(dir / "scene.meta");
        CHECK(std::getline(meta, line) && line == "texture_dir=../../textures");
        CHECK(!scene.textures.empty());
        for (const auto& name : scene.textures) {
            Sha256Digest digest{};
            uint64_t bytes;
            CHECK(sha256_file((fs::path(stage) / "textures" / name).string(), &bytes, &digest));
            CHECK(name == sha256_hex(digest) + ".vtex");
        }
        std::ifstream materials(dir / "materials.tsv");
        CHECK(std::getline(materials, line));
        for (const auto& mat : scene.materials) {
            const auto name = mat.texture_index < 0 ? "-" : scene.textures.at(mat.texture_index);
            CHECK(std::getline(materials, line) &&
                  line.find(mat.name + "\t" + std::to_string(mat.flags) + "\t" + name + "\t") == 0);
        }
        MeRuntime rt;
        const auto& levels = spec.zones.at(zone);
        sp01::boot(rt, data, (set / "plain").string(), levels, "INT");
        World world(rt.linker, *rt.vm);
        instance_me_meshes(world);
        if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
        CHECK_EQ(scene.bindings.size(), zone == 0 ? 70u : 221u);
        SceneBindingPlan plan(scene.bindings);
        const auto& states = plan.sync(world, nullptr);
        for (size_t i = 0; i < scene.bindings.size(); ++i) {
            const auto& b = scene.bindings[i];
            SceneBinding captured;
            // Inherited meshes are instanced on the actor without a package export.
            CHECK(capture_scene_binding(me_primary_mesh(rt.linker.find(b.actor)), &captured));
            CHECK(captured.actor == b.actor && captured.component == b.component && captured.level == b.level);
            CHECK(!std::memcmp(captured.baked_actor, b.baked_actor, sizeof b.baked_actor));
            CHECK(states.at(i).resolved);
        }
        if (zone != 2) continue;
        std::set<int> hidden, shown;
        for (const auto& draw : scene.draws)
            (draw.flags & kSceneInitiallyHidden ? hidden : shown).insert(draw.binding_index);
        CHECK(!hidden.count(-1));
        // A mesh is hidden with all its draws. The one other hidden draw is the advertisement on the screen of the lift, over the
        // news that show: a SeqAct_SetMaterial of the maps puts it on later.
        CHECK_EQ(std::count_if(hidden.begin(), hidden.end(), [&](int i) { return !shown.count(i); }), 96);
        const auto worn_materials = amr::me::worn_materials(rt.linker);
        std::vector<std::string> waiting;
        for (const auto& draw : scene.draws) {
            if (!(draw.flags & kSceneInitiallyHidden) || !shown.count(draw.binding_index)) continue;
            WornMaterial worn;
            CHECK(worn.parse(scene.materials.at(draw.material_index).name));
            const auto& b = scene.bindings.at(draw.binding_index);
            bool asked = false;
            for (const auto& [surface, materials] : worn_materials) {
                const auto [mesh, section] = surface;
                if (mesh->path() != b.component || worn.where != mesh->package->name() + '|' + b.component + '|' + std::to_string(section)) continue;
                asked = std::any_of(materials.begin(), materials.end(), [&](const auto* m) { return m && m->path() == worn.asked; });
            }
            CHECK(asked);
            waiting.push_back(b.actor + " " + worn.asked);
        }
        CHECK(waiting == std::vector<std::string>{"Escape_Intro-Off_Spt.TheWorld.PersistentLevel.InterpActor_1 "
                                                  "M_LCDScreens.ElevatorAds.MI_SP01b_ElevatorAd_01"});
        for (const auto& one : waiting) std::printf("    waits for Kismet: %s\n", one.c_str());
        std::ifstream components(dir / "components.tsv");
        unsigned door_draws = 0;
        while (std::getline(components, line)) {
            if (line.find("\tEscape_Off.TheWorld.PersistentLevel.KActor_4\t") == std::string::npos) continue;
            const auto& draw = scene.draws.at(std::stoul(line));
            CHECK(draw.binding_index == -1 && !(draw.flags & kSceneInitiallyHidden));
            ++door_draws;
        }
        CHECK_EQ(door_draws, 2u);
    }
}

TEST(me_scene_airliner_scrolls_only_red_and_wraps) {
    SceneMaterial other;
    other.flags = kMaterialTranslucent;
    other.name = "VH_BackdropVehicles.Airliner_01.M_AirlinerFuselage";
    CHECK(!MeAirlinerTrail::matches(other));
    // Solid green BC1 except for the first four rows of yellow. The
    // green-only area has no coverage until the red sample scrolls in.
    std::vector<uint8_t> blocks(8192);
    for (unsigned i = 0; i < 1024; ++i) {
        uint32_t x, y;
        CHECK(amr::gxm_swizzle_element(i, 16, 64, &x, &y));
        blocks[i * 8] = 0xe0;
        blocks[i * 8 + 1] = y == 0 ? 0xff : 0x07;
    }
    MeAirlinerTrail trail;
    CHECK(!trail.prepare(blocks.data(), blocks.size() - 1, 1, true));
    CHECK(trail.prepare(blocks.data(), blocks.size(), 1, true));
    CHECK_EQ(trail.bytes(), 64u * 256);
    std::vector<uint8_t> alpha(trail.bytes());
    trail.update(alpha.data(), 0);
    CHECK_EQ(alpha.front(), 255);
    CHECK_EQ(alpha.back(), 0);
    trail.update(alpha.data(), 19532);  // half a row
    CHECK_EQ(alpha.back(), 128);
    CHECK_EQ(alpha[64 * 3], 128);
    CHECK_EQ(alpha[64 * 4], 0);
}

TEST(me_scene_airliner_bc1_mip_layouts) {
    // Independent offsets for 64x256 BC1. VTP pads each of the last three blocks.
    constexpr unsigned direct[] = {0, 8192, 10240, 10752, 10880, 10912, 10928, 10936, 10944};
    constexpr unsigned packed[] = {0, 8192, 10240, 10752, 10880, 10912, 10928, 10944, 10960};
    constexpr unsigned lengths[] = {8192, 2048, 512, 128, 32, 16, 8, 8, 8};
    for (int levels : {8, 9}) {
        for (bool vtp : {true, false}) {
            const auto* offsets = vtp ? packed : direct;
            std::vector<uint8_t> blocks((levels == 8 ? 10944u : 10960u) + (vtp ? 16u : 0u));
            for (int l = 0; l < levels; ++l) {
                for (unsigned i = 0; i < lengths[l]; i += 8) {
                    // RGB565 endpoint zero, green at full scale and red unique per mip.
                    blocks[offsets[l] + i] = 0xe0;
                    blocks[offsets[l] + i + 1] = uint8_t(7 | ((l + 1) << 3));
                }
            }
            MeAirlinerTrail trail;
            const bool ok = trail.prepare(blocks.data(), blocks.size(), levels, false);
            CHECK(ok);
            if (!ok) continue;
            std::vector<uint8_t> alpha(trail.bytes());
            trail.update(alpha.data(), 0);
            size_t pos = 0;
            for (int l = 0; l < levels; ++l) {
                CHECK_EQ(alpha.at(pos), (l + 1) * 255 / 31);
                pos += (l < 3 ? 64u >> l : 8u) * (256u >> l);
            }
            CHECK_EQ(pos, alpha.size());
        }
    }
}

TEST(me_scene_airliner_emission_and_panned_opacity) {
    using namespace amr;
    constexpr auto path = "VH_BackdropVehicles.Airliner_01.M_AirlinerTrail";
    if (const char* root = std::getenv("ME_DATA_ROOT")) {
        MeRuntime runtime;
        if (!runtime.boot(root, "INT", [](const auto&) {}, MeRuntime::Use::OfflineCook)) {
            CHECK(false);
            return;
        }
        auto* material = runtime.linker.find(path);
        CHECK(material);
        if (!material) return;
        const auto info = resolve_material(runtime.linker, material);
        CHECK(info.blend == MaterialBlend::Translucent);
        CHECK(info.texture_name == "T_AirlinerTrail_A");
        auto pin = [](Object* node, const char* key) {
            return apt::property(node, key).field("Expression").object();
        };
        auto* emission = pin(material, "EmissiveColor");
        CHECK_EQ(apt::property(emission, "R").as<float>(PropKind::Float), 1.f);
        auto* opacity = pin(material, "Opacity");
        CHECK(apt::is_a(opacity, "MaterialExpressionMultiply"));
        auto* a = pin(opacity, "A");
        auto* b = pin(opacity, "B");
        CHECK(apt::property(a, "Texture").object() == info.texture);
        CHECK(apt::property(b, "Texture").object() == info.texture);
        CHECK_EQ(apt::property(opacity, "A").field("MaskR").as<int>(PropKind::Int), 1);
        CHECK_EQ(apt::property(opacity, "B").field("MaskG").as<int>(PropKind::Int), 1);
        CHECK_EQ(apt::property(pin(a, "Coordinates"), "SpeedY").as<float>(PropKind::Float), .1f);
        CHECK(!pin(b, "Coordinates"));
    }

    auto verify = [&](std::string dir, const char* level, int planes) {
        SceneData scene;
        std::string error;
        if (!load_scene_file(dir + level, &scene, &error)) { CHECK(false); return; }
        const auto it = std::find_if(scene.materials.begin(), scene.materials.end(),
                                     [&](const auto& m) { return m.name == path; });
        CHECK(it != scene.materials.end());
        if (it == scene.materials.end()) return;
        CHECK_EQ(it->flags, uint32_t(kMaterialTranslucent));
        CHECK_EQ(std::count_if(scene.draws.begin(), scene.draws.end(), [&](const auto& d) {
            return d.material_index == it - scene.materials.begin() && d.index_count == 360 &&
                   d.binding_index >= 0 && d.lightmap_index < 0;
        }), planes);
        MeAirlinerTrail trail;
        CHECK(trail.matches(*it));
        const auto file = dir + "textures.vtp";
        if (std::ifstream(file).good()) {
            TexturePack pack;
            if (!pack.open(file, error) || !pack.matches(scene.textures)) { CHECK(false); return; }
            const auto& t = pack.entries.at(it->texture_index);
            CHECK(t.swizzled && t.format == 1 && t.width == 64 && t.height == 256 && t.levels == 9);
            std::vector<uint8_t> bytes(pack.spans[t.part].bytes);
            if (!pack.upload(file, t.part, bytes.data(), bytes.size(), nullptr, 0, error)) {
                CHECK(false);
                return;
            }
            CHECK(trail.prepare(bytes.data() + t.offset, t.bytes, t.levels, t.flags & 1));
        } else {
            TextureData tex;
            CHECK(read_vita_texture(dir + scene.textures.at(it->texture_index), &tex, &error));
            if (tex.mips.empty()) return;
            const auto& mip = tex.mips.front();
            CHECK(tex.format == TextureFormat::DXT1 && mip.width == 64 && mip.height == 256);
            std::vector<uint8_t> bytes;
            CHECK(gxm_swizzle_mip(mip.data.data(), mip.data.size(), 16, 64, 8, &bytes, &error));
            CHECK(trail.prepare(bytes.data(), bytes.size(), 1, tex.srgb));
        }
        std::vector<uint8_t> alpha(trail.bytes());
        if (alpha.empty()) return;
        // Texel (19,133) is (197,190,0,255) in the source BC1. RGB is
        // constant white via R111, coverage is linear R times linear G.
        trail.update(alpha.data(), 0);
        CHECK_EQ(alpha[32], 0);
        CHECK_NEAR(alpha[8531], 255 * std::pow(197. * 190. / 65025., 2.2), 1);
        CHECK_EQ(*std::max_element(alpha.begin(), alpha.end()), 76);
        trail.update(alpha.data(), 2500000);
        CHECK_NEAR(alpha[8531], 1, 1);
        CHECK_NEAR(alpha[4435], 8, 1);
        trail.update(alpha.data(), 10000000);
        CHECK_NEAR(alpha[8531], 76, 1);
    };
    if (const char* dir = std::getenv("ME_SCENE_DIR"))
        verify(std::string(dir) + "/", "SP00.vsc", 2);
    if (const char* dir = std::getenv("ME_SP01_SCENE_ROOT"))
        verify(std::string(dir) + "/sp01_z0/scene/", "Edge_p.vsc", 1);
}

TEST(me_sky_clamps_the_offset_clouds_and_preserves_distinct_poles) {
    using amr::me::dome_cloud_row;
    for (int y = 0; y < 16; ++y) {
        CHECK_EQ(dome_cloud_row(y, 4, -3, true), std::max(y - 12, 0));
        CHECK_EQ(dome_cloud_row(y, 4, -3, false), y % 4);
        CHECK_EQ(dome_cloud_row(y, 4, 0, true), std::min(y, 3));
    }
}

TEST(me_scene_sunrise_interpolates_uv_triangles_and_linear_clouds) {
    using namespace amr;
    RenderMesh mesh;
    mesh.vertices.resize(4);
    mesh.vertices[1].u = mesh.vertices[3].u = 1.f;
    mesh.vertices[2].v = mesh.vertices[3].v = 1.f;
    mesh.vertex_colors = {0, 0xff0000, 0x00ff00, 0x0000ff};
    mesh.indices = {0, 1, 2, 1, 3, 2};
    const auto rgb = me::dome::gradient(mesh, 4, 4);
    CHECK_NEAR(rgb[0][0], .125f, .00001f);
    CHECK_NEAR(rgb[0][1], .125f, .00001f);
    CHECK_NEAR(rgb[3][0], .875f, .00001f);
    CHECK_NEAR(rgb[15][2], .75f, .00001f);

    TextureData clouds;
    clouds.format = TextureFormat::A8R8G8B8;
    clouds.srgb = true;
    auto& mip = clouds.mips.emplace_back();
    mip.width = mip.height = 2;
    mip.data = {0,0,255,0, 0,0,255,0, 0,0,0,255, 0,0,0,255};
    const auto sky = me::dome::bake_sunrise("test", {1.2f, {.8f, .6f, .4f}, 1.f, 0.f, 1.f, 0.f}, mesh, clouds);
    std::string why;
    std::vector<float> pixels;
    CHECK(decode_texture_mip_float(sky.mips.front(), sky.format, &pixels, &why));
    CHECK_EQ(pixels.size(), 32u);
    if (pixels.size() != 32) return;
    CHECK_NEAR(pixels[0], 1.2f, .002f);  // clamped cloud, no vertex contribution
    // At (.25, .375), row fraction = alpha = .25. Filter in linear light.
    CHECK_NEAR(pixels[8], .75f * 1.2f * .75f + .25f * .8f * .25f, .002f);
    CHECK_NEAR(pixels[9], .25f * .6f * .375f, .002f);
    CHECK_NEAR(pixels[30], .4f * .625f, .002f);
}

TEST(me_scene_sunrise_fills_one_column_at_the_seam_and_no_more) {
    using namespace amr;
    // One strip from U .3 to 1 + end. In 8 columns the centres are at .0625 + n/8.
    auto strip = [](float end) {
        RenderMesh mesh;
        mesh.vertices.resize(4);
        mesh.vertices[0].u = mesh.vertices[2].u = .3f;
        mesh.vertices[1].u = mesh.vertices[3].u = 1.f + end;
        mesh.vertices[2].v = mesh.vertices[3].v = 1.f;
        mesh.vertex_colors = {0xff0000, 0x00ff00, 0xff0000, 0x00ff00};
        mesh.indices = {0, 1, 2, 1, 3, 2};
        return mesh;
    };
    const auto rgb = me::dome::gradient(strip(.08f), 8, 4);  // only .1875 has no surface
    for (int y = 0; y < 4; ++y)
        for (int k = 0; k < 3; ++k)
            CHECK_NEAR(rgb[y*8+1][k], (rgb[y*8][k] + rgb[y*8+2][k]) / 2.f, .00001f);
    CHECK_NEAR(rgb[0][1], (1.0625f - .3f) / .78f, .00001f);
    CHECK_NEAR(rgb[2][0], 1.f - (.3125f - .3f) / .78f, .00001f);
    bool rejected = false;
    try { me::dome::gradient(strip(.05f), 8, 4); }  // .0625 and .1875
    catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);
}

TEST(me_scene_sunrise_rejects_subpixel_uv_overlap) {
    amr::RenderMesh mesh;
    mesh.vertices.resize(7);
    mesh.vertices[1].u = mesh.vertices[3].u = 1.f;
    mesh.vertices[2].v = mesh.vertices[3].v = 1.f;
    mesh.vertices[5].u = mesh.vertices[6].v = .01f;
    mesh.vertex_colors.resize(7);
    mesh.indices = {0, 1, 2, 1, 3, 2, 4, 5, 6};
    bool rejected = false;
    try { amr::me::dome::gradient(mesh, 4, 4); }
    catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);
}

// Compare every surface independently. A UV-keyed reference would itself
// overwrite the sunrise with the pole cap (or vice versa).
static void check_sunrise_centroids(const amr::RenderMesh& original, const amr::RenderMesh& prepared,
                                     const amr::TextureData& clouds, const amr::TextureData& sky, bool steel,
                                     bool second) {
    using namespace amr;
    CHECK_EQ(sky.width, 2048);
    CHECK_EQ(sky.height, 256);
    CHECK_EQ(sky.mips.front().data.size(), 2u * 1024 * 1024);
    CHECK_EQ(clouds.mips.at(0).width, 4096);
    CHECK_EQ(clouds.mips.at(1).width, 2048);
    TextureData mip;
    mip.format = clouds.format;
    mip.srgb = clouds.srgb;
    mip.mips.push_back(clouds.mips[1]);
    const me::ads::Plane source(mip);
    std::vector<float> rgba;
    std::string why;
    CHECK(decode_texture_mip_float(sky.mips.front(), sky.format, &rgba, &why));
    CHECK(std::all_of(rgba.begin(), rgba.end(), [](float v) { return std::isfinite(v) && v >= 0.f; }));
    auto sample = [&](float u, float v, int channel) {
        const float x = u * sky.width - .5f, y = std::clamp(v * sky.height - .5f, 0.f, float(sky.height-1));
        const int ix = int(std::floor(x)), iy = int(y);
        auto row = [&](int j) {
            auto at = [&](int i) { return rgba.at(4*(j*sky.width + (i+sky.width)%sky.width) + channel); };
            return at(ix) + (x-ix) * (at(ix+1) - at(ix));
        };
        return row(iy) + (y-iy) * (row(std::min(iy+1, sky.height-1)) - row(iy));
    };
    if (!second) CHECK_NEAR(sample(.5f, .25f, 0), steel ? .2663f : .31543f, .002f);
    if (steel) {
        CHECK_NEAR(sample(.5f, .5f/256.f, 0), .0874f, .001f);
        CHECK_NEAR(sample(.5f, .5f/256.f, 2), .2495f, .001f);
    }
    if (!second) CHECK_NEAR(*std::max_element(rgba.begin(), rgba.end()), steel ? 1.167969f : 1.148438f, .002f);
    // The numbers of the three retail graphs, written here by hand.
    const float cloud_gain = second ? 1.5f : steel ? 1.3f : 1.2f;
    const std::array<float, 3> vertex_gain = second ? std::array<float, 3>{1.f, .9f, 1.3f}
        : steel ? std::array<float, 3>{.95f, .95f, .95f} : std::array<float, 3>{1.f, 1.f, 1.f};
    CHECK(original.indices == prepared.indices);
    size_t main_count = 0, cap_count = 0;
    float main_error = 0.f, cap_error = 0.f;
    for (size_t i = 0; i < original.indices.size(); i += 3) {
        float u = 0, v = 0, baked_v = 0;
        std::array<float, 3> color{};
        bool cap = steel;
        for (int j = 0; j < 3; ++j) {
            const auto idx = original.indices[i+j];
            const auto& p = original.vertices.at(idx);
            const auto& mapped = prepared.vertices.at(idx);
            cap &= p.pos.z > 138.48f;
            CHECK_EQ(p.u, mapped.u);
            u += p.u / 3.f;
            v += p.v / 3.f;
            baked_v += mapped.v / 3.f;
            for (int k = 0; k < 3; ++k)
                color[k] += float((original.vertex_colors[idx] >> (16-8*k)) & 255) / (3.f*255.f);
        }
        if (cap) {
            ++cap_count;
            CHECK(baked_v >= 0.f && baked_v < .0108f);
        } else {
            ++main_count;
            CHECK_EQ(v, baked_v);
        }
        // Evaluate the retail graph at the original UV, clamping V before
        // using the wrapped bilinear sampler. Only the baked lookup moves.
        const float tv = second ? (.95f*v - .25f)*3.f - 1.f
            : steel ? (.93f*v - .43f*.25f)*2.3f - 1.f : .9f*v*2.075f - 1.f;
        const float row = std::clamp(tv, .5f/source.h, 1.f - .5f/source.h);
        const float alpha = source.sample(u, row, 3);
        if (cap) CHECK_NEAR(alpha, 1.f, .00001f);
        for (int k = 0; k < 3; ++k) {
            const float cloud = source.sample(u, row, k) * cloud_gain;
            const float expected = cloud * (1.f-alpha) + color[k] * vertex_gain[k] * alpha;
            const float error = std::abs(sample(u, baked_v, k) - expected);
            auto& worst = cap ? cap_error : main_error;
            worst = std::max(worst, error);
            if (steel && !cap && tv <= 0.f) CHECK(error < .001f);
        }
    }
    std::printf("dome triangles=%zu cap=%zu worst=%.5f cap_worst=%.5f\n", main_count, cap_count, main_error, cap_error);
    CHECK_EQ(main_count, steel ? 4768u : 2310u);
    CHECK_EQ(cap_count, steel ? 160u : 0u);
    CHECK(main_error < .05f);  // resampling the blended clouds plus RGB9E5 rounding
    CHECK(cap_error < .006f);
}

// Opt in with unpacked v536 map exports under plain/ and retail texture
// owners under game/TdGame/CookedPC/. No scene cook or device is required.
TEST(me_scene_campaign_retail_billboards_and_domes) {
    using namespace amr;
    namespace fs = std::filesystem;
    const auto* dir = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    if (!dir) return;
    const fs::path root(dir);
    Linker lk;
    std::string why;
    for (auto name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "TdSharedContent",
                      "TdSpContent", "Escape_p", "Escape_Off-R1_Bac", "Stormdrain_Roof_Bac",
                      "Stormdrain_StdE_Roof_boss_Bac", "Stormdrain_Ext_Lgts", "Tutorial_p", "Mall_Mall_Art_Pt1", "Mall_p"}) {
        const auto path = root / "plain" / (std::string(name) + ".upk");
        auto pkg = Package::load_file(path.string(), Package::Mode::kStream, &why);
        if (!pkg) { std::printf("%s: %s\n", name, why.c_str()); CHECK(false); return; }
        lk.add_package(std::move(pkg));
    }
    InstanceStats stats;
    if (!lk.link() || !instantiate_all(lk, &stats)) { CHECK(false); return; }
    const auto cooked = root / "game/TdGame/CookedPC";
    TextureCacheSet owners(cooked.string(), TexturePlatform::GogPC);
    for (const auto& file : fs::recursive_directory_iterator(cooked))
        if (file.is_regular_file() && NameTable::lower(file.path().extension().string()) == ".upk")
            owners.add_pc_owner(file.path().stem().string(), file.path().string());
    auto source = [&](Object* t, int limit) {
        TextureData tex;
        if (!t || !load_texture(t, owners, limit, &tex, &why)) throw std::runtime_error(why);
        return tex;
    };

    auto billboard = [&](const char* path, const char* texture, int w, int h, int r, int g, bool mall = false) {
        auto* obj = lk.find(path);
        if (!obj) { CHECK(false); return; }
        const auto info = resolve_material(lk, obj);
        CHECK(info.texture_name == texture);
        const auto ad = me::ad_material(info);
        CHECK(ad.mask && !ad.old && ad.invert == mall);
        CHECK_EQ(ad.frame_dirt, mall ? 0.f : 1.f);
        CHECK_EQ(ad.metal_channel, 0);
        CHECK_EQ(ad.dirt_channel, 1);
        CHECK_NEAR(ad.color[1], mall ? .339223f : .20836f, .000001f);
        CHECK_NEAR(ad.emission, .25f, .000001f);
        const auto image = source(info.texture, 256);
        const auto baked = me::bake_ad(ad, image, [&](Object* t) { return source(t, 256); });
        CHECK(baked.format == TextureFormat::DXT1 && baked.srgb);
        CHECK_EQ(baked.width, w);
        CHECK_EQ(baked.height, h);
        std::vector<uint8_t> rgba;
        CHECK(decode_texture_mip(baked.mips.front(), baked.format, &rgba, &why));
        CHECK_EQ(rgba.size(), size_t(w*h*4));
        const int center = (w*h/2 + w/2)*4;
        CHECK_NEAR(rgba.at(center), r, 1);
        CHECK_NEAR(rgba.at(center+1), g, 1);
        CHECK_EQ(rgba.at(center+3), 255);
        if (mall) {
            // T_Ad_03_1-2 has a uniform grey block at (64,0). Frame&Dirt is off.
            // The inverted logo gives blue 0.02341858, in the first storage segment.
            CHECK(image.srgb);
            CHECK_NEAR(ad.color[2], .004116, 1.e-7);
            const me::ads::Plane input(image);
            for (int y = 0; y < 4; ++y)
                for (int x = w/2; x < w/2 + 4; ++x)
                    for (int c = 0; c < 3; ++c)
                        CHECK_EQ(input.pixels.at(4*(y*w+x)+c), 38);
            const double grey = std::pow((38. / 255. + .055) / 1.055, 2.4);
            const double blue = grey + (1. - grey) * ad.color[2];
            const int code = int(std::floor(1023 * blue));
            CHECK_EQ(code, 23);
            // BC1 uses the nearest RGB565 endpoint here. Expand B5 as in the PC decoder.
            const int b5 = int(std::lround(code * 31. / 255.));
            CHECK_EQ(b5, 3);
            CHECK_NEAR(rgba.at(center+2), 4, 2);
            CHECK_EQ(rgba.at(w*2), 255);
            CHECK_EQ(rgba.at(w*2+1), 153);
            CHECK_EQ(rgba.at(w*2+2), b5 * 255 / 31);  // 24
        } else {
            CHECK_EQ(rgba.at(center+2), 0);
            CHECK(rgba.at(w*2) < 200);  // metal border
        }
    };
    billboard("M_Advertisement.21.MI_Ad_21_2-1_ColA_invert", "T_Ad_21_2-1", 256, 128, 255, 117);
    billboard("P_SP02.ADS.MI_Ad_21_4-1_ColA_INST", "T_Ad_21_4-1", 256, 64, 252, 115);
    billboard("P_SP02.ADS.MI_Ad_BD_01_4-1_ColA", "T_NewstreamEnergy3_1-1", 256, 256, 252, 115);
    billboard("P_SP05.SP05_Advertisements.MI_Ad_03_1-2_ColB_Orange", "T_Ad_03_1-2", 128, 256, 255, 150, true);

    auto dome = [&](const char* path, const char* asset, const char* texture) {
        auto* mat = lk.find(path);
        auto* obj = lk.find(asset);
        RenderMesh mesh;
        if (!mat || !obj || !load_static_mesh(lk, obj, &mesh, &why)) throw std::runtime_error(asset);
        const auto info = resolve_material(lk, mat);
        CHECK(info.texture_name == texture);
        CHECK(me::is_baked_dome(path));
        const auto original = mesh;
        const auto clouds = source(info.texture, 0);
        auto sky = me::bake_dome(mat, mesh, info.texture, clouds);
        CHECK(sky.format == TextureFormat::RGB9E5 && sky.clamp_v && !sky.srgb);
        CHECK_EQ(sky.mips.size(), 1u);
        amrtest::TempDir tmp("me-dome-XXXXXX");
        const fs::path dir(tmp.path);
        if (info.texture_name == "T_morningClouds" || info.texture_name == "T_morningCloudsSD") {
            if (sky.name == "M_Skydome_Sunrise_pre") {
                CHECK(mat->package->name() == "Escape_p");
                CHECK_EQ(mat->export_index + 1, 1151);
            }
            const auto flight = dir / "campaign";
            fs::create_directories(flight);
            me::story_cook::Cook story(lk, flight, flight, cooked, 128, nullptr, "test", true);
            for (int repeat = 0; repeat < 2; ++repeat) {
                RenderMesh local;
                const auto& prepared = me::dome_section_mesh(mat, original, local);
                story.emit(asset, prepared.vertices, prepared.indices, 0, uint32_t(prepared.indices.size()),
                           mat, nullptr, nullptr, 0, &prepared);
                const auto& draw = story.scene.draws.back();
                for (size_t j = 0; j < draw.index_count; ++j) {
                    const auto& v = story.scene.vertices.at(draw.first_vertex + story.scene.indices.at(draw.first_index + j));
                    const auto& expected = mesh.vertices.at(mesh.indices.at(j));
                    CHECK_EQ(v.u, float_to_half(expected.u));
                    CHECK_EQ(v.v, float_to_half(expected.v));
                }
            }
            CHECK_EQ(story.scene.textures.size(), 1u);
            TextureData result;
            if (!read_vita_texture((flight / story.scene.textures.front()).string(), &result, &why))
                throw std::runtime_error(why);
            CHECK(result.format == TextureFormat::RGB9E5 && result.clamp_v);
            CHECK(result.mips.at(0).data == sky.mips.at(0).data);
        }
        CHECK(write_vita_texture(clouds, (dir / me::asset_name(info.texture)).string(), &why));
        me::Cook cook(lk, dir, dir);
        // The second placement reuses a material slot. It still needs the
        // prepared vertices, even though no texture is baked on that draw.
        const RenderSection section{mat, 0, uint32_t(original.indices.size())};
        for (int i = 0; i < 2; ++i)
            cook.emit_section(asset, original, section, mat, nullptr, nullptr, nullptr);
        me::write_scene(dir / "sky.vsc", cook.scene);
        SceneData scene;
        if (!load_scene_file((dir / "sky.vsc").string(), &scene, &why)) throw std::runtime_error(why);
        CHECK_EQ(scene.draws.size(), 2u);
        CHECK_EQ(scene.textures.size(), 1u);
        CHECK(scene.textures.at(0) == sky.name + ".vtex");
        TextureData baked;
        if (!read_vita_texture((dir / scene.textures.at(0)).string(), &baked, &why))
            throw std::runtime_error(why);
        CHECK(baked.format == sky.format && baked.clamp_v && !baked.srgb);
        CHECK(baked.mips.at(0).data == sky.mips.at(0).data);
        for (const auto& draw : scene.draws) {
            CHECK_EQ(scene.materials.at(draw.material_index).texture_index, 0);
            CHECK_EQ(draw.index_count, original.indices.size());
            for (size_t j = 0; j < draw.index_count; ++j) {
                const auto& v = scene.vertices.at(draw.first_vertex + scene.indices.at(draw.first_index + j));
                const auto& expected = mesh.vertices.at(original.indices.at(j));
                CHECK_EQ(v.u, float_to_half(expected.u));
                CHECK_EQ(v.v, float_to_half(expected.v));
            }
        }
        if (info.texture_name != "T_Augdemo_Clouds_Small") {
            CHECK_EQ(baked.width, 2048);
            CHECK_EQ(baked.height, 256);
            const bool steel = info.texture_name == "T_morningCloudsSD";
            check_sunrise_centroids(original, mesh, clouds, sky, steel, sky.name == "M_Skydome_Sunrise2");
            if (steel) {
                // A const cooker must prepare its mesh before handing it to the bake.
                bool rejected = false;
                try { me::bake_dome(mat, original, info.texture, clouds); }
                catch (const std::runtime_error&) { rejected = true; }
                CHECK(rejected);
            }
            me::prepare_dome_mesh(mat, mesh);
            const auto& prepared = mesh;
            CHECK(me::bake_dome(mat, prepared, info.texture, clouds).mips.front().data == sky.mips.front().data);
        }
        return sky;
    };
    const auto oscar = dome("L_Skydome.Materials.M_OscarSkyVert", "L_Skydome.Meshes.S_SkyDome_02",
                            "T_Augdemo_Clouds_Small");
    const auto& bytes = oscar.mips.front().data;
    Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    // T_Augdemo_Clouds_Small (1024x128), sRGB RGB and linear alpha, blended
    // with the vertex gradient and packed as 1024x512 little-endian RGB9E5.
    CHECK(sha256_hex(hash.digest()) == "693eca0f27e9d8b706b5e810091df5f77ddcd8bf77d80f98aa556df5d32dd357");

    dome("L_Skydome.Skydomes.M_Skydome_Sunrise_pre", "L_Skydome.Skydomes.S_Skydome_Sunrise_pre",
         "T_morningClouds");
    dome("L_Skydome.Skydomes.M_Skydome_Sunrise_Steel", "L_Skydome.Skydomes.S_Skydome_Sunrise_Steel",
         "T_morningCloudsSD");
    dome("L_Skydome.Skydomes.M_Skydome_Sunrise2", "L_Skydome.S_Skydome_Sunrise2", "T_morningClouds");
}

TEST(me_sp00_bsp_material_winding_and_lightmap_bindings) {
    using namespace amr;
    const char* root = std::getenv("ME_DATA_ROOT");
    if (!root) return;
    MeRuntime runtime;
    std::string error;
    const bool ready = runtime.boot(root, "INT", [](const auto&) {}, MeRuntime::Use::OfflineCook);
    CHECK(ready);
    if (!ready) return;
    auto& lk = runtime.linker;
    Object* model = nullptr;
    for (auto* object : lk.objects()) {
        if (object && object->package && object->package->name() == "Tutorial_p" &&
            object->export_index == 7113) model = object;
    }
    BspMesh render, body;
    std::vector<MeLightMap> lights;
    const bool loaded = model && load_bsp(lk, model, &render, &error) &&
        load_bsp(lk, model, &body, &error, BspUse::Collision) &&
        read_me_bsp_lightmaps(lk, model, render, &lights, &error);
    CHECK(loaded);
    if (!loaded) return;
    CHECK_EQ(render.triangles, size_t(113));
    CHECK_EQ(render.draws.size(), size_t(46));
    CHECK_EQ(lights.size(), render.nodes);
    CHECK(render.indices == body.indices);
    CHECK_EQ(render.vertices.size(), body.vertices.size());
    const auto& lm = lights.at(3);
    CHECK(lm.type == MeLightMap::Type::Atlas);
    for (int i = 0; i < 4; ++i) CHECK(lm.planes[i] == lk.resolve(model->package, 3762 + i));
    CHECK_NEAR(lm.uv_scale[0], .265625, 1.e-7);
    CHECK_NEAR(lm.uv_scale[1], .203125, 1.e-7);
    CHECK_NEAR(lm.uv_bias[0], .00048828125, 1.e-7);
    CHECK_NEAR(lm.uv_bias[1], .50048828125, 1.e-7);

    size_t lit = 0;
    for (const auto& draw : render.draws) {
        if (lights.at(draw.node).type == MeLightMap::Type::Atlas) ++lit;
    }
    CHECK_EQ(lit, size_t(18));
    // The native triangle fan winds opposite the plane for every tutorial face.
    // Physics keeps its plane-facing triangles, with identical positions.
    for (size_t t = 0; t < render.triangles; ++t) {
        for (size_t i = 0; i < 3; ++i) {
            const auto& a = render.vertices.at(3*t + i);
            const auto& b = body.vertices.at(3*t + (i == 0 ? 0 : 3-i));
            CHECK(a.pos.x == b.pos.x && a.pos.y == b.pos.y && a.pos.z == b.pos.z);
            CHECK(a.u2 == b.u2 && a.v2 == b.v2);
        }
    }
    // A material mismatch must not leak a partially reassigned atlas.
    render.draws.at(0).material = nullptr;
    CHECK(!read_me_bsp_lightmaps(lk, model, render, &lights, &error));
    CHECK(!error.empty());
    CHECK(lights.at(3).type == MeLightMap::Type::Atlas);
}

// Sample one point per 16x16 world units on the horizontal roof surfaces
// under the qualification cameras. This is not a visibility/frame histogram.
TEST(me_sp00_roof_irradiance_and_display_histogram) {
    using namespace amr;
    const char* root = std::getenv("ME_DATA_ROOT");
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!root || !dir) return;
    MeRuntime runtime;
    std::string error;
    MePost post;
    SceneData scene;
    const auto path = std::string(dir) + "/";
    const bool ready = runtime.boot(root, "INT", [](const auto&) {}) &&
        read_me_post(runtime.linker, "Tutorial_p", post, error) &&
        load_scene_file(path + "SP00.vsc", &scene, &error);
    CHECK(ready);
    if (!ready) return;
    CHECK(post.low == .5f && post.high == 1.5f);
    PostLut lut;
    lut.build_me(post, 2.2f);
    int roofs = 0;
    for (const auto& draw : scene.draws) {
        if (draw.lightmap_index < 0 || draw.material_index < 0) continue;
        const auto& mat = scene.materials.at(draw.material_index);
        if (mat.name != "M_Rooftops.M_C_RooftopsMat_01") continue;
        const auto& lm = scene.lightmaps.at(draw.lightmap_index);
        const bool start = lm.name.find("StaticMeshActor_162.") != std::string::npos;
        if (!start && lm.name.find("StaticMeshActor_172.") == std::string::npos) continue;
        TextureData color, light;
        std::vector<uint8_t> albedo;
        std::vector<float> hdr;
        const bool loaded = read_vita_texture(path + scene.textures.at(mat.texture_index), &color, &error) &&
            read_vita_texture(path + scene.textures.at(lm.texture_index), &light, &error) &&
            decode_texture_mip(color.mips.at(0), color.format, &albedo, &error) &&
            decode_texture_mip_float(light.mips.at(0), light.format, &hdr, &error);
        CHECK(loaded);
        if (!loaded) return;
        ++roofs;
        size_t samples = 0, saturated = 0, white = 0, bright = 0;
        int peak = 0;
        auto sample = [](const TextureMip& mip, const auto& rgba, float u, float v) {
            const float x = (u - std::floor(u))*mip.width - .5f, y = (v - std::floor(v))*mip.height - .5f;
            const int ix = int(std::floor(x)), iy = int(std::floor(y));
            const float fx = x - ix, fy = y - iy;
            std::array<float, 3> rgb{};
            for (int j = 0; j < 2; ++j) for (int i = 0; i < 2; ++i) {
                const int col = (ix+i+mip.width) % mip.width, row = (iy+j+mip.height) % mip.height;
                const float weight = (i ? fx : 1-fx) * (j ? fy : 1-fy);
                for (int k = 0; k < 3; ++k) rgb[k] += weight * rgba.at((row*mip.width+col)*4+k);
            }
            return rgb;
        };
        for (unsigned j = 0; j < draw.index_count; j += 3) {
            auto vertex = [&](unsigned k) {
                return scene.vertices.at(draw.first_vertex + scene.indices.at(draw.first_index + j + k));
            };
            const auto a = vertex(0), b = vertex(1), c = vertex(2);
            if (a.z != b.z || a.z != c.z || std::abs(a.z - (start ? 5760 : 4224)) > 1) continue;
            const float det = (b.x-a.x)*(c.y-a.y) - (c.x-a.x)*(b.y-a.y);
            if (std::abs(det) < 1) continue;
            for (float y = std::min({a.y,b.y,c.y}) + 8; y < std::max({a.y,b.y,c.y}); y += 16)
                for (float x = std::min({a.x,b.x,c.x}) + 8; x < std::max({a.x,b.x,c.x}); x += 16) {
                    const float s = ((x-a.x)*(c.y-a.y) - (y-a.y)*(c.x-a.x)) / det;
                    const float t = ((y-a.y)*(b.x-a.x) - (x-a.x)*(b.y-a.y)) / det;
                    if (s < 0 || t < 0 || s+t >= 1) continue;
                    auto uv = [&](uint16_t SceneVertex::*field) {
                        return (1-s-t)*half_to_float(a.*field) + s*half_to_float(b.*field) + t*half_to_float(c.*field);
                    };
                    const auto tex = sample(color.mips[0], albedo, uv(&SceneVertex::u), uv(&SceneVertex::v));
                    const auto lm_rgb = sample(light.mips[0], hdr, uv(&SceneVertex::u2)*lm.uv_scale[0]+lm.uv_bias[0],
                                               uv(&SceneVertex::v2)*lm.uv_scale[1]+lm.uv_bias[1]);
                    float target[3], display[3];
                    for (int k = 0; k < 3; ++k) {
                        float diffuse = tex[k] / 255.f;
                        if (color.srgb) diffuse = xbox_gamma_to_linear_fast(diffuse);
                        const float linear = diffuse * lm_rgb[k] * post.low * post.low;
                        target[k] = std::round(xbox_linear_to_gamma_fast(linear) * 255) / 255;
                    }
                    lut.apply(target, display);
                    saturated += *std::min_element(target, target+3) == 1;
                    const int minimum = int(std::round(*std::min_element(display, display+3) * 255));
                    white += minimum > 249;
                    bright += minimum > 225;
                    peak = std::max(peak, minimum);
                    ++samples;
                }
        }
        std::printf("SP00 roof %d: samples=%zu all-UNORM-max=%zu post-white=%zu bright=%zu peak=%d\n",
                    start ? 162 : 172, samples, saturated, white, bright, peak);
        CHECK(samples > 100);
        CHECK(white < samples / 100);
        CHECK(saturated == 0);
        // The unlayered UV0 cook produced 1496/11552 and 3440/16696.
        CHECK(bright > 0 && bright * (start ? 11552 : 16696) < samples * (start ? 1496 : 3440));
    }
    CHECK(roofs == 2);
}

TEST(me_scene_billboard_limit_applies_to_one_material_in_all_its_zones) {
    using amr::me::ads::picture_limit;
    const std::map<std::string, int> chosen{{"ad|M.Sign", 512}, {"M.Other|Mesh|0", 256}};
    CHECK_EQ(picture_limit(128, "M.Sign", chosen), 512);
    CHECK_EQ(picture_limit(128, "M.Other", chosen), 128);
    CHECK_EQ(picture_limit(128, "M.Sign", {}), 128);
    CHECK_EQ(picture_limit(512, "M.Sign", {{"ad|M.Sign", 256}}), 512);
}

TEST(me_scene_billboard_sampling_and_mips) {
    using namespace amr;
    using namespace amr::me;
    TextureData image;
    image.format = TextureFormat::B8G8R8A8;
    image.srgb = true;
    TextureMip mip;
    mip.width = mip.height = 8;
    for (int i = 0; i < 64; ++i)
        mip.data.insert(mip.data.end(), {128, uint8_t(i % 8 == 0 ? 255 : 0), 128, 0});
    image.mips.push_back(mip);
    const ads::Plane p(image);
    CHECK_NEAR(p.at(0, 0, 0), 1.f, .0001f);
    CHECK_NEAR(p.at(0, 0, 1), std::pow((128. / 255. + .055) / 1.055, 2.4), 1.e-7);
    CHECK_NEAR(p.at(0, 0, 3), 128.f / 255.f, .0001f);
    CHECK_NEAR(p.sample(0.f, 0.f, 0), .5f, .0001f);
    CHECK_NEAR(p.sample(1.f, 1.f, 0), .5f, .0001f);

    AdMaterial ad;
    ad.color = {.1f, .4f, .8f};
    ad.metal = {.09f, .09f, .09f};
    ad.dirt_factor = .7f;
    CHECK_NEAR(ads::diffuse(ad, 0, 0.f, 0.f, 1.f), .07f, .0001f);
    CHECK_NEAR(ads::diffuse(ad, 0, 1.f, 1.f, 0.f), .09f, .0001f);
    ad.invert = false;
    CHECK_NEAR(ads::diffuse(ad, 0, 1.f, 1.f, 1.f), .1f, .0001f);
    CHECK_NEAR(ads::diffuse(ad, 1, .25f, 0.f, 1.f), .85f * .7f, .0001f);
    ad.frame_dirt = 0.f;
    CHECK_NEAR(ads::diffuse(ad, 1, .25f, 0.f, 0.f), .85f, .0001f);
    ad.frame_dirt = 1.f;
    ad.invert = true;
    ad.old = true;
    CHECK_NEAR(ads::diffuse(ad, 0, 1.f, 1.f, 1.f), .1f, .0001f);
    CHECK_NEAR(ads::diffuse(ad, 0, 0.f, 1.f, 1.f), 1.f, .0001f);
    auto load = [&](Object*) { return image; };
    ad.metal_channel = ads::channel(4);
    const auto metal = bake_ad(ad, image, load);
    CHECK(metal.format == TextureFormat::DXT1 && metal.srgb);
    CHECK_EQ(metal.mips.size(), 2u);
    CHECK_EQ(metal.mips.front().data.size(), 32u);
    CHECK_EQ(metal.mips.back().data.size(), 8u);
    ad.metal_channel = ads::channel(1);
    const auto painted = bake_ad(ad, image, load);
    CHECK(painted.mips.front().data != metal.mips.front().data);
    CHECK(painted.mips.back().data != metal.mips.back().data);
}

TEST(me_runner_light_is_framed_by_the_material_and_actor) {
    SceneMaterial m;
    m.flags = kMaterialRunnerVision | (160u << 16) | (10u << 24);
    CHECK_NEAR(m.diffuse_gain(), 1.6f, .00001f);
    CHECK_EQ(m.emitted_light(false), 0.f);
    CHECK_NEAR(m.emitted_light(true), .1f, .00001f);
    m.runner_strength = .25f;
    CHECK_NEAR(m.emitted_light(false), .025f, .00001f);
    CHECK_EQ(m.opacity(), 1.f);
    m.flags &= ~kMaterialRunnerVision;
    CHECK_NEAR(m.diffuse_gain(), 1.6f, .00001f);
    CHECK_EQ(m.emitted_light(true), 0.f);
    m.flags = kMaterialRunnerVision;
    CHECK_EQ(m.diffuse_gain(), 1.f);
    CHECK_EQ(m.emitted_light(true), 0.f);
}

// A look is a material that no draw uses. The live parameters choose the one that is shown.
TEST(me_material_states_follow_the_parameters_and_the_paint) {
    using namespace amr::vita;
    const std::string button = "P_Generic.Elevators.MI_ElevatorButton_Single";
    SceneData scene;
    auto add = [&](const std::string& name) { scene.materials.emplace_back().name = name; };
    add("Wall");
    add(button);
    MeMaterialLook look;
    look.scalars = {{"lightsingle", 0, 1}};
    add(look.name(button, 1));
    look.runner = true;
    add(look.name(button, 1));
    look.scalars[0].value = 1;
    add(look.name(button, 1));
    CHECK(scene.materials[3].name == button + "@1:LOI,lightsingle=0/1");
    MeMaterialStates states(scene);
    amr::MeMaterialParams params;
    size_t shown = 1;
    auto capture = [&] {
        states.capture(params, 0, [&](size_t slot, size_t now) { CHECK_EQ(slot, 1u); shown = now; });
        return shown;
    };
    CHECK_EQ(capture(), 1u);
    CHECK(!states.runner(0, 1) && states.runner(1, 1));
    CHECK_EQ(capture(), 4u);
    params.set(button, "LightSingle", 0);
    CHECK_EQ(capture(), 3u);
    states.runner(1, 0);
    CHECK_EQ(capture(), 2u);
    params.set("P_Generic.Elevators.Other", "LightSingle", 1);
    CHECK_EQ(capture(), 2u);
    params.set(button, "LightSingle", 1);
    CHECK_EQ(capture(), 1u);
}

TEST(me_material_states_tint_with_the_colour_of_a_scene) {
    const std::string lamp = "Lifts.Lamp";
    SceneData scene;
    SceneMaterial m;
    m.name = lamp;
    m.flags = SceneMaterial::kBaseTint;
    m.loi_color[0] = .5f;
    scene.materials.push_back(m);
    MeMaterialLook look;
    look.tint = true;
    look.scalars = {{"lightcolour.r", 2, .25f}, {"lightcolour.g", 1, .5f}, {"lightcolour.b", 1, 1}};
    m.name = look.name(lamp, 0);
    CHECK(m.name == lamp + "@0:TINT,lightcolour.r=2/0.25,lightcolour.g=1/0.5,lightcolour.b=1/1");
    scene.materials.push_back(m);
    SceneTables tables;
    tables.publish(scene, {}, {});
    MeMaterialStates states(scene);
    amr::MeMaterialParams params;
    int looks = 0, tints = 0;
    const auto capture = [&] {
        states.capture(params, 0, [&](size_t, size_t) { ++looks; }, [&](size_t i, const float* rgb) { ++tints; tables.set_colour(i, rgb); });
        return std::array<float, 3>{tables.materials()[0].loi_color[0], tables.materials()[0].loi_color[1], tables.materials()[0].loi_color[2]};
    };
    CHECK(capture() == (std::array<float, 3>{.5f, .5f, 1}));
    const float orange[] = {1.5f, .25f, .125f};
    params.set_colour(lamp, "LightColour", orange);
    CHECK(capture() == (std::array<float, 3>{3, .25f, .125f}));
    capture();
    CHECK_EQ(tints, 2);  // nothing to do while the colour stays
    CHECK_EQ(looks, 0);
}

TEST(me_worn_materials_follow_kismet) {
    const std::string where = "Escape|TheWorld.PersistentLevel.InterpActor_5.StaticMeshComponent_9|4";
    SceneData scene;
    auto add = [&](std::string name) {
        SceneMaterial m;
        m.name = std::move(name);
        scene.materials.push_back(std::move(m));
        SceneDraw d;
        d.material_index = int32_t(scene.draws.size());
        scene.draws.push_back(d);
    };
    add("Walls.Wall");
    add(WornMaterial{"Lifts.News", where, ""}.name());
    add(WornMaterial{"Lifts.Ad", where, "Lifts.Ad"}.name());
    add(WornMaterial{"Lifts.Glass", where, "None"}.name());
    MeMaterialLook look;
    look.scalars = {{"lightup", 1, 0}};
    add(look.name(scene.materials[2].name, 2));

    WornMaterial worn;
    CHECK(!worn.parse("Walls.Wall") && !worn.parse(scene.materials[4].name));
    CHECK(worn.parse(scene.materials[2].name) && worn.where == where && worn.path == "Lifts.Ad" && worn.asked == "Lifts.Ad");

    SceneTables tables;
    tables.publish(scene, {}, {});
    const auto on = [&] {
        std::string out;
        for (size_t i = 0; i < 4; ++i) out += tables.off(scene.draws[i]) ? '-' : char('0' + i);
        return out;
    };
    CHECK(on() == "01--");  // before the first frame of the game too
    MeWornMaterials materials(scene);
    CHECK_EQ(materials.surfaces(), 1u);
    amr::MeMaterialParams params;
    const auto capture = [&] {
        materials.capture(params, [&](size_t i, bool shown) { tables.turn(i, shown); });
        return on();
    };
    CHECK(capture() == "01--");
    amr::Object lift, other;
    params.wear(&lift, where, "Lifts.Ad");
    CHECK(capture() == "0-2-");
    params.wear(&lift, where, "None");
    CHECK(capture() == "0--3");
    params.wear(&lift, where, "Lifts.News");  // the one of the level, by its own name
    CHECK(capture() == "01--");
    params.wear(&lift, where, "Lifts.Ad");
    params.remove(std::set<amr::Object*>{&other});
    CHECK(capture() == "0-2-");
    params.remove(std::set<amr::Object*>{&lift});  // the level leaves and comes back
    CHECK(capture() == "01--");

    // Kismet lights the parameter of the material, whoever wears it.
    MeMaterialStates states(scene);
    size_t shown = 2;
    params.set("Lifts.Ad", "LightUp", 1);
    states.capture(params, 0, [&](size_t, size_t now) { shown = now; });
    CHECK_EQ(shown, 4u);
}

TEST(me_scene_material_base_tint_keeps_old_fallback_and_runner_colours_separate) {
    SceneMaterial m{-1, SceneMaterial::kBaseTint, "constant", {.9f, .9f, .9f}};
    CHECK(m.has_base_tint());
    CHECK_EQ(m.base_color(0, false), .9f);
    CHECK_EQ(m.emitted_light(true), 0.f);
    CHECK_EQ(m.opacity(), 1.f);
    m.texture_index = 0;
    CHECK_EQ(m.base_color(0, true), .9f);
    CHECK_EQ(m.base_color(0, false), .1f);
    m.flags |= kMaterialRunnerVision;
    CHECK(!m.has_base_tint());
    CHECK_EQ(m.base_color(0, true), 1.f);
    CHECK_NEAR(m.emitted_light(true), 2.55f, .0001f);
    m.flags = 0;
    m.texture_index = -1;
    CHECK_EQ(m.base_color(0, false), .1f);
}

TEST(me_scene_stair_diffuse_matches_across_prologue_zones) {
    const char* dir = std::getenv("ME_SP01_SCENE_ROOT");
    if (!dir) return;
    for (const char* path : {"/sp01_z0/scene/Edge_p.vsc", "/sp01_z2/scene/Edge_Pt2.vsc"}) {
        SceneData scene;
        std::string error;
        if (!load_scene_file(std::string(dir) + path, &scene, &error)) {
            CHECK(false);
            return;
        }
        bool steps = false, brick = false, concrete = false;
        // A surface without a light map has its own slot. The vertex-light shader multiplies the
        // encoded texture, so the cook bakes the tint into the image and leaves the slot untinted.
        int red_ceiling = -1;
        const auto baked = [&](const SceneMaterial& m) {
            return m.texture_index >= 0 && scene.textures.at(size_t(m.texture_index)).rfind("Graph-", 0) == 0;
        };
        for (const auto& m : scene.materials)
            if (m.name == "i_Maintenance.BSPMaterials.MI_ConcreteCeiling_01_Red" && !(m.flags & kMaterialVertexLight))
                red_ceiling = m.texture_index;
        for (const auto& m : scene.materials) {
            if ((m.flags & kMaterialVertexLight) && m.name.rfind("i_Maintenance.BSPMaterials.", 0) == 0) {
                CHECK(m.texture_index >= 0);
                for (int k = 0; k < 3; ++k) CHECK_EQ(m.base_color(k, true), 1.f);
                // Its gain multiplies encoded colours, so it may need an image of its own.
                if (m.name == "i_Maintenance.BSPMaterials.MI_ConcreteCeiling_01_Red")
                    CHECK(m.texture_index == red_ceiling || (red_ceiling >= 0 && baked(m)));
                continue;
            }
            if (m.name == "i_Maintenance.MaintenanceStair_01.M_MaintenanceStair_01") {
                CHECK(m.texture_index >= 0);
                for (int k = 0; k < 3; ++k) CHECK_EQ(m.base_color(k, true), 1.5f);
                steps = true;
            } else if (m.name == "i_Maintenance.BSPMaterials.M_BricksLarge_01_Stripe") {
                CHECK_EQ(m.texture_index, -1);
                for (int k = 0; k < 3; ++k) CHECK_NEAR(m.base_color(k, false), .9f, .00001f);
                brick = true;
            } else if (m.name == "i_Maintenance.BSPMaterials.MI_ConcreteCeiling_01_Red") {
                // The PC adds a grey highlight to the red (SpecularColor, power 5): a red tint would take its green and
                // blue away, so the image holds both and the slot is white.
                CHECK(baked(m));
                for (int k = 0; k < 3; ++k) CHECK_EQ(m.base_color(k, true), 1.f);
                concrete = true;
            }
        }
        CHECK(steps && brick && concrete);
    }
}

TEST(me_sp00_graph_materials_and_pillar_uv) {
    using namespace amr;
    const char* data = std::getenv("ME_DATA_ROOT");
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!data || !dir) { amrtest::skip("requires ME_DATA_ROOT and ME_SCENE_DIR"); return; }
    const fs::path scene_dir(dir);
    SceneData scene;
    std::string error;
    if (!load_scene_file((scene_dir / "SP00.vsc").string(), &scene, &error)) throw std::runtime_error(error);
    std::ifstream manifest(scene_dir / "materials.tsv");
    std::string row;
    CHECK(bool(std::getline(manifest, row)));
    size_t rows = 0, uncompiled = 0;
    while (std::getline(manifest, row)) {
        const auto& m = scene.materials.at(rows++);
        CHECK(row.find(m.name + "\t") == 0);
        if (!(m.flags & (kMaterialMasked | kMaterialTranslucent | kMaterialAdditive | kMaterialModulate)) &&
            row.find("first texture sample") != std::string::npos) ++uncompiled;
    }
    CHECK_EQ(rows, scene.materials.size());
    CHECK_EQ(uncompiled, 0u);

    // Independent retail VTX1 exports, before graph evaluation and BC encoding.
    struct Sample { unsigned draw; const char *name, *source; };
    for (const Sample& s : {Sample{821,"M_BDR01_02","Tutorial_p-14133.vtex"},
                            Sample{820,"M_BDR01_03","Tutorial_p-14135.vtex"},
                            Sample{3056,"M_BDR05_01","Tutorial_Bac-5959.vtex"},
                            Sample{3055,"M_BDR05_03","Tutorial_Bac-5962.vtex"},
                            Sample{829,"M_BD_20_02","Tutorial_p-14127.vtex"}}) {
        const auto& m = scene.materials.at(scene.draws.at(s.draw).material_index);
        CHECK(m.name.substr(m.name.rfind('.') + 1) == s.name);
        TextureData raw, cooked;
        if (!read_vita_texture((fs::path(data) / "sp00-vtex" / s.source).string(), &raw, &error) ||
            !read_vita_texture((scene_dir / scene.textures.at(m.texture_index)).string(), &cooked, &error))
            throw std::runtime_error(error);
        const auto& top = cooked.mips.at(0);
        const auto src = std::find_if(raw.mips.begin(), raw.mips.end(), [&](const auto& mip) {
            return mip.width == top.width && mip.height == top.height;
        });
        CHECK(src != raw.mips.end());
        if (src == raw.mips.end()) continue;
        std::vector<uint8_t> in, out;
        if (!decode_texture_mip(*src, raw.format, &in, &error) ||
            !decode_texture_mip(top, cooked.format, &out, &error)) throw std::runtime_error(error);
        auto linear = [](uint8_t code) {
            const double x = code / 255.;
            return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
        };
        double diff[3]{};
        unsigned n = 0;
        for (size_t i = 0; i < in.size(); i += 4) {
            const double grey = .5 * (linear(in[i]) + linear(in[i+1]));
            if (linear(in[i+2]) >= .05 || grey <= .2) continue;
            ++n;
            for (int c = 0; c < 3; ++c) {
                const float v = xbox_gamma_to_linear_fast(out.at(i+c) / 255.f) * m.diffuse_gain();
                diff[c] += std::abs(v * (m.has_base_tint() ? m.loi_color[c] : 1.f) - grey);
            }
        }
        CHECK(n > 0);
        for (double d : diff) CHECK(d <= .03 * n);
        if (n) std::printf("%s paint %u MAE %.5f %.5f %.5f\n", s.name, n, diff[0]/n, diff[1]/n, diff[2]/n);
    }

    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::OfflineCook))
        throw std::runtime_error("tutorial boot");
    auto& lk = runtime.linker;
    auto* component = lk.find("Tutorial_p.TheWorld.PersistentLevel.StaticMeshActor_318.StaticMeshComponent_211",
                              "StaticMeshComponent");
    auto* asset = me::value<Object*>(component, "StaticMesh", PropKind::Object);
    RenderMesh mesh;
    if (!asset || !load_static_mesh(lk, asset, &mesh, &error)) throw std::runtime_error("pillar mesh " + error);
    for (unsigned k : {820u,821u}) {
        const auto& draw = scene.draws.at(k);
        // emit packs each source vertex on first use, before flipping winding.
        bool matches = false;
        for (const auto& section : mesh.sections) {
            if (section.index_count != draw.index_count) continue;
            std::set<unsigned> seen;
            bool same = true;
            for (unsigned i = 0; i < section.index_count; ++i) {
                const auto id = mesh.indices.at(section.first_index+i);
                if (!seen.insert(id).second) continue;
                const auto& v = scene.vertices.at(draw.first_vertex + seen.size()-1);
                const auto uv = mesh.uv(id, 1);
                same &= v.u == float_to_half(uv[0]) && v.v == float_to_half(uv[1]);
            }
            matches |= same && seen.size() == draw.vertex_count;
        }
        CHECK(matches);
    }
}

TEST(me_sp00_graph_repeats_highlight_and_emission) {
    using namespace amr;
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!dir) return amrtest::skip("requires ME_SCENE_DIR");
    SceneData scene;
    std::string error;
    if (!load_scene_file((fs::path(dir)/"SP00.vsc").string(), &scene, &error))
        throw std::runtime_error(error);
    // Retail UV1 spans two repeats on the stairs, 2.5 on the square,
    // seven on the asphalt. A lightmap island is smaller than one.
    for (unsigned id : {3142u,3143u,2890u}) {
        const auto& d = scene.draws.at(id);
        float lo=1e9f, hi=-1e9f;
        for (unsigned i=0;i<d.vertex_count;++i) {
            float u=half_to_float(scene.vertices.at(d.first_vertex+i).u);
            if (u < lo) lo=u;
            if (u > hi) hi=u;
        }
        CHECK(std::abs(hi-lo-(id==2890 ? 7.f : id==3142 ? 2.f : 2.5f)) < .01f);
    }
    // The white tread plus its Phong term exceeds one.
    CHECK(scene.materials.at(scene.draws.at(3142).material_index).diffuse_gain() > 1.f);
    // TURQ_HOT has nonzero EmissiveColor even on the darkest vertex.
    const auto& lamp=scene.draws.at(2326);
    CHECK(lamp.vertex_count > 0);
    for (unsigned i=0;i<lamp.vertex_count;++i) {
        uint16_t rgb[3];
        const auto& v=scene.vertices.at(lamp.first_vertex+i);
        std::memcpy(rgb,reinterpret_cast<const unsigned char*>(&v)+16,sizeof rgb);
        for (auto code : rgb) CHECK(half_to_float(code) > 2.f);
    }
}

namespace {
struct TutorialSurface {
    fs::path dir;
    amr::vita::SceneData scene;
    explicit TutorialSurface(const char* root) : dir(root) {
        std::string error;
        if (!load_scene_file((dir/"SP00.vsc").string(), &scene, &error)) throw std::runtime_error(error);
    }
    const auto& material(unsigned draw) const { return scene.materials.at(scene.draws.at(draw).material_index); }
    std::vector<uint8_t> pixels(unsigned draw) const {
        amr::TextureData image;
        std::string error;
        std::vector<uint8_t> rgba;
        if (!read_vita_texture((dir/scene.textures.at(material(draw).texture_index)).string(), &image, &error) ||
            !decode_texture_mip(image.mips.at(0), image.format, &rgba, &error)) throw std::runtime_error(error);
        return rgba;
    }
};
}

TEST(me_sp00_unlit_opacity_casts_black_shadows) {
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!dir) return amrtest::skip("requires ME_SCENE_DIR");
    TutorialSurface t(dir);
    unsigned count = 0;
    for (const auto& d : t.scene.draws)
        if (t.scene.materials.at(d.material_index).name == "VH_BackdropVehicles.Materials.M_DropShadow") ++count;
    CHECK_EQ(count,13u);
    for (unsigned id : {2857u,2883u}) {
        CHECK(t.material(id).name == "VH_BackdropVehicles.Materials.M_DropShadow");
        CHECK(t.material(id).flags & amr::vita::kMaterialTranslucent);
        const auto rgba = t.pixels(id);
        unsigned rgb = 0, dark = 0, clear = 0;
        for (size_t i=0;i<rgba.size();i+=4) {
            rgb |= rgba[i] | rgba[i+1] | rgba[i+2];
            dark += rgba[i+3] > 128;
            clear += rgba[i+3] == 0;
        }
        CHECK_EQ(rgb,0u);
        CHECK(dark && clear);
    }
}

TEST(me_sp00_section_colour_and_material_diagnostics) {
    using namespace amr;
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!dir) return amrtest::skip("requires ME_SCENE_DIR");
    TutorialSurface t(dir);
    CHECK(t.material(752).name == "EngineMaterials.DefaultMaterial");
    std::ifstream manifest(t.dir/"materials.tsv");
    std::string line;
    CHECK(bool(std::getline(manifest,line)));
    std::vector<std::string> rules;
    while (std::getline(manifest,line)) rules.push_back(line);
    for (unsigned id : {2890u,3129u}) {
        const auto slot = t.scene.draws.at(id).material_index;
        CHECK(rules.at(slot).find(" diagnostic=averaged-second-UV") != std::string::npos);
        // The section covers pale asphalt. Integrating unused black atlas space halves its mean.
        const auto rgba = t.pixels(id);
        double sum = 0;
        for (size_t i=0;i<rgba.size();i+=4)
            for (int c=0;c<3;++c) sum += xbox_gamma_to_linear_fast(rgba[i+c]/255.f);
        const double mean = sum * t.material(id).diffuse_gain() / (3*(rgba.size()/4));
        CHECK(mean > .60 && mean < .72);
    }
    for (unsigned id : {2872u,2876u}) {
        const auto& m = t.material(id);
        CHECK(m.diffuse_gain()*m.base_color(0,true) > 2.9f);
    }
    for (unsigned id : {2889u,3128u,3138u})
        CHECK(rules.at(t.scene.draws.at(id).material_index).find(" UV1 diagnostic=averaged-second-UV") != std::string::npos);
}

TEST(me_sp00_fan_motion_and_trail_binding) {
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!dir) return amrtest::skip("requires ME_SCENE_DIR");
    TutorialSurface t(dir);
    for (unsigned id : {264u,269u,536u}) {
        const auto& m = t.material(id);
        CHECK(m.surface && m.surface->motion.active());
        if (!m.surface) continue;
        const auto& motion = m.surface->motion;
        const double speed = id == 269 ? 10. : 7.;
        for (int tick=0;tick<=30;++tick) {
            const auto r = motion.rows(tick/30.);
            CHECK_NEAR(r[0],std::cos(speed*tick/30.),1e-6);
            CHECK_NEAR(r[4],std::sin(speed*tick/30.),1e-6);
            CHECK_NEAR(r[0]*motion.cx+r[1]*motion.cy+r[2],motion.cx,1e-6);
            CHECK_NEAR(r[4]*motion.cx+r[5]*motion.cy+r[6],motion.cy,1e-6);
        }
    }
    for (unsigned id : {2873u,2877u}) {
        const auto& m = t.material(id);
        CHECK(MeAirlinerTrail::matches(m));
        CHECK(!m.surface || !m.surface->motion.active());
        CHECK(t.scene.textures.at(m.texture_index) == "Tutorial_LW-895.vtex");
    }
}

TEST(me_sp00_graph_c36_flared_base) {
    // me_path_view, lesson a002, 640x360. Interior of draw 829 below the windows.
    const char* file = std::getenv("ME_SP00_C36_PPM");
    if (!file) { amrtest::skip("requires ME_SP00_C36_PPM"); return; }
    std::ifstream frame(file, std::ios::binary);
    std::string header;
    std::getline(frame, header);
    CHECK(header == "P6 640 360 255");
    std::vector<unsigned char> rgb(640*360*3);
    if (!frame.read(reinterpret_cast<char*>(rgb.data()), rgb.size())) throw std::runtime_error("C36 frame");
    int blue = 0, red = 0;
    for (int y = 158; y < 186; ++y) for (int x = 8; x < 128; ++x) {
        const int offset = 3*(y*640+x);
        red += rgb[offset];
        blue += rgb[offset+2];
    }
    CHECK(blue > red);
}


TEST(me_sp00_runner_lighting_excludes_the_plain_fence) {
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!dir) return;
    SceneData scene;
    std::string error;
    if (!load_scene_file(std::string(dir) + "/SP00.vsc", &scene, &error)) {
        CHECK(false);
        return;
    }
    int wood = 0, fence = 0;
    for (const auto& m : scene.materials) {
        if (m.name == "P_RunnerObjects.M_RunnerObjects_Wood_White") {
            ++wood;
            // Peak including the texture alpha highlight (SpecularPower 40).
            CHECK_NEAR(m.diffuse_gain(), 1.63f, .00001f);
            CHECK_NEAR(m.emitted_light(true), m.flags & kMaterialRunnerVision ? .1f : 0.f, .00001f);
        }
        if (m.name == "P_Generic.Fences.M_FenceMetal_01" && (m.flags & kMaterialRunnerVision)) {
            ++fence;
            CHECK_EQ(m.emitted_light(true), 0.f);
            // SpecularPower 50 raises the peak without adding runner emission.
            CHECK_NEAR(m.diffuse_gain(), 1.03f, .00001f);
        }
    }
    CHECK(wood && fence);
}

TEST(me_sp00_named_colour_coordinates_and_instance_overrides) {
    using namespace amr;
    const char* root = std::getenv("ME_DATA_ROOT");
    if (!root) return;
    MeRuntime runtime;
    const bool ready = runtime.boot(root, "INT", [](const auto&) {}, MeRuntime::Use::OfflineCook);
    CHECK(ready);
    if (!ready) return;
    bool tower = false, poster = false, old_poster = false, wood = false;
    for (size_t i = 0; i < runtime.linker.packages().size(); ++i) {
        for (auto* object : runtime.linker.package_exports(i)) {
            if (!object || !is_material_object(object)) continue;
            const auto path = object->path();
            if (path == "P_RunnerObjects.M_RunnerObjects_Wood_White") {
                const auto m = resolve_material(runtime.linker, object);
                CHECK(!m.unresolved && m.texture && !m.opacity_texture);
                // The colour expression multiplies an anonymous sample.
                // A missing second channel must never poison the next draw.
                CHECK_EQ(m.coordinates_for_mesh(1).channel, 0);
                CHECK_EQ(m.coordinates_for_mesh(2).channel, 1);
                CHECK_EQ(m.coordinates_for_mesh(0).channel, 0);
                CHECK_EQ(m.coordinates_for_mesh(3).channel, 1);
                CHECK_NEAR(m.coordinates_for_mesh(2).u, 1.f, .00001f);
                CHECK_NEAR(m.coordinates_for_mesh(2).v, 1.f, .00001f);
                wood = true;
                continue;
            }
            const bool facade = path == "B_C_06.M_C_06_02";
            const bool raposa = path == "M_Logos.Raposa.MI_logo_Raposa_2-1_ColC";
            const bool old = path == "M_ads.Ads_4x_3h.MI_Ad_41_3hB_ColB";
            if (!facade && !raposa && !old) continue;
            const auto m = resolve_material(runtime.linker, object);
            CHECK(!m.unresolved && m.texture);
            CHECK_EQ(m.uv_channel, 1);
            CHECK_NEAR(m.uv_scale[0], 1.f, .00001f);
            CHECK_NEAR(m.uv_scale[1], 1.f, .00001f);
            if (facade) CHECK(m.rule == "expression DiffuseTexture");
            if (raposa) CHECK(m.texture_name == "T_Raposa_2-1");
            if (old) CHECK(m.texture_name == "T_Ad_41_3hB_A");
            const auto ad = me::ad_material(m);
            if (facade) CHECK(!ad.mask);
            if (raposa || old) {
                CHECK(ad.old == old);
                CHECK(ad.mask && ad.dirt);
                CHECK_EQ(ad.metal_channel, 0);
                CHECK_EQ(ad.dirt_channel, 1);
                CHECK_NEAR(ad.color[0], old ? .027755f : 1.f, .00001f);
                CHECK_NEAR(ad.color[1], old ? .358654f : .573159f, .00001f);
                CHECK_NEAR(ad.color[2], old ? 1.f : .00456f, .00001f);
                CHECK_NEAR(ad.metal[0], .09f, .00001f);
                CHECK_NEAR(ad.emission, .25f, .00001f);
                CHECK_NEAR(ad.dirt_factor, .7f, .00001f);
            }
            tower |= facade;
            poster |= raposa;
            old_poster |= old;
        }
    }
    CHECK(tower && poster && old_poster && wood);
}

// Opt in with the external GOG root and/or the result of me_cook_scene.
TEST(me_sp00_wire_fence_uses_the_authored_opacity_input) {
    using namespace amr;
    if (const char* root = std::getenv("ME_DATA_ROOT")) {
        MeRuntime runtime;
        const bool booted = runtime.boot(root, "INT", [](const auto&) {}, MeRuntime::Use::OfflineCook);
        CHECK(booted);
        if (!booted) return;
        int fences = 0;
        for (size_t i = 0; i < runtime.linker.packages().size(); ++i) {
            for (auto* obj : runtime.linker.package_exports(i)) {
                if (!obj || obj->name != names().make("M_TestFence_01") || !is_material_object(obj)) continue;
                const auto m = resolve_material(runtime.linker, obj);
                CHECK(m.blend == MaterialBlend::Masked && m.two_sided);
                CHECK(m.texture_name == "T_WireFence_01_D");
                CHECK(m.opacity_texture && names().str(m.opacity_texture->name) == "T_WireFence_01_A");
                CHECK(m.opacity_channel == 1 && m.uv_channel == 0);
                CHECK(m.uv_scale[0] == 30 && m.uv_scale[1] == 30);
                CHECK(!m.diffuse_uv);
                CHECK_EQ(m.coordinates_for_mesh(2).channel, 0);
                CHECK_EQ(m.coordinates_for_mesh(2).u, 30.f);
                ++fences;
            }
        }
        CHECK(fences == 2);
    }
    if (const char* dir = std::getenv("ME_SCENE_DIR")) {
        SceneData scene;
        std::string error;
        const auto root = std::string(dir) + "/";
        CHECK(load_scene_file(root + "SP00.vsc", &scene, &error));
        int wires = 0;
        for (const auto& m : scene.materials) {
            if (m.name == "P_Generic.Fences.M_FenceMetal_01")
                CHECK(!(m.flags & (kMaterialMasked | kMaterialTranslucent)));
            if (m.name == "P_Generic.Fences.M_RazorWire_01")
                CHECK((m.flags & kMaterialMasked) && (m.flags & kMaterialTwoSided));
            if (m.name == "G_PlazaTemplates.M_PlazaWallDetails_01")
                CHECK(m.texture_index >= 0);
            if (m.name != "P_Generic.Fences.M_TestFence_01") continue;
            ++wires;
            CHECK((m.flags & kMaterialMasked) && (m.flags & kMaterialTwoSided));
            CHECK(!(m.flags & kMaterialTranslucent));
            TextureData tex;
            CHECK(m.texture_index >= 0);
            if (m.texture_index < 0) continue;
            CHECK(read_vita_texture(root + scene.textures.at(m.texture_index), &tex, &error));
            CHECK(tex.mips.size() >= 4);
            for (const auto& mip : tex.mips) {
                if (mip.width < 16) break;
                std::vector<uint8_t> rgba;
                CHECK(decode_texture_mip(mip, tex.format, &rgba, &error));
                size_t visible = 0;
                for (size_t i = 3; i < rgba.size(); i += 4) visible += rgba[i] >= 128;
                const size_t pixels = size_t(mip.width) * mip.height;
                CHECK(visible > pixels / 10 && visible < pixels / 3);
                // The raw alpha plane would keep 3426; the authored sRGB G
                // channel has different coverage even at the largest mip.
                if (mip.width == 128) CHECK(visible == 3263);
            }
        }
        CHECK(wires == 3);
    }
}

TEST(me_runner_vision_strict_distance_and_cone) {
    amr::MeRunnerVision::Proximity p;
    p.center = {10, 20, 30};
    p.direction = {0, 1, 0};
    CHECK(!p.contains(p.center));
    p.distance_squared = 25;
    CHECK(!p.contains({10, 25, 30}));
    CHECK(p.contains({10, 16, 30}));
    p.angle = .5f;
    CHECK(!p.contains({10, 16, 30}));
    CHECK(!p.contains(p.center));
    CHECK(p.contains({10, 24, 30}));
    CHECK(!p.contains({10, 24, 40}));
    p.xy = true;
    CHECK(p.contains({10, 24, 40}));
    CHECK(!p.contains({10, 25, 40}));
}

#ifdef AMR_TEST_SWITCHES
TEST(me_scene_title_menu_blobs_and_parallel_city) {
    const char* data = std::getenv("ME_TITLE_STAGE");
    if (!data) return amrtest::skip("ME_TITLE_STAGE not given");
    const auto folder = std::string(data) + "/menus";
    const auto map = folder + "/city/TdMainMenu";
    const auto path = map + ".vsc";
    const auto id = amr::read_pack_stamp(folder + "/me-boot.id");
    CHECK_EQ(id.size(), 64u);
    if (id.empty()) return;
    amrtest::TempDir tmp("title-city-XXXXXX");
    std::string why;
    ScenePrefetch pending;
    bool prepared = false;
    FramePipeline worker(true, amr::ThreadRole::GeometryRead);
    amr::MeTitle title(data, {folder + "/INT", folder, std::string(data) + "/plain"}, "INT", stdout, [&] {
        worker.submit([&] { prepared = pending.prepare(path, why, SceneFallback::Block); });
    });
    amr::MeProfile profile{};
    title.start(&profile, tmp.path);
    worker.wait();
    CHECK(prepared);
    if (!prepared) return;
    auto& linker = title.runtime().linker;
    unsigned expected = 0;
    for (const auto& package : linker.packages()) {
        if (!std::filesystem::exists(folder + "/" + package->name() + ".upk")) continue;
        ++expected;
        CHECK(package->has_body_blob());
    }
    CHECK(expected == amr::me_menu_packages(true).size() + 3); // map, IpDrv, Fp
    CHECK(title.timing().amb1 >= expected);
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        const auto font = entry.path() / "UI_Fonts_Final.upk";
        if (!entry.is_directory() || !std::filesystem::exists(font)) continue;
        CHECK_EQ(amr::read_pack_stamp((entry.path() / "me-boot.id").string()).size(), 64u);
        auto localized = amr::Package::load_file(font.string(), amr::Package::Mode::kStream, &why);
        CHECK(localized && localized->has_body_blob());
    }
    TitleCity parallel, serial;
    CHECK(parallel.read(map, linker, why, &pending));
    CHECK(serial.read(map, linker, why, nullptr));
    CHECK(!pending.bindings(path));
    SceneLods reference;
    CHECK(load_scene_lods(path + ".vsl", path, serial.scene(), &reference, &why, true));
    const auto& lods = parallel.lods();
    CHECK(lods.levels == reference.levels && lods.groups == reference.groups);
    CHECK(lods.exact_groups == reference.exact_groups);
    auto encoded = [&](const SceneData& scene, const SceneLods& side, const char* suffix) {
        const auto file = tmp.path + suffix;
        amr::me::write_scene(file, scene);
        SceneLods full = side;
        if (!full.relative.empty()) {
            // VSL2 can share the same offsets between draws with different vertex bases.
            for (auto& c : full.clusters) {
                for (int l = 0; l < 3; ++l) {
                    const auto first = c.first[l];
                    c.first[l] = uint32_t(full.indices.size());
                    for (size_t i = 0; i < c.count[l]; ++i)
                        full.indices.push_back(full.relative[first + i] + scene.draws[c.draw].first_vertex);
                }
            }
            full.relative.clear();
        }
        CHECK(write_scene_lods(file + ".vsl", file, full, &why, &scene.draws));
        std::string bytes;
        for (const auto& f : {file, file + ".vsl"}) {
            std::ifstream in(f, std::ios::binary);
            bytes.append(std::istreambuf_iterator<char>(in), {});
        }
        return bytes;
    };
    CHECK(encoded(parallel.scene(), lods, "/a") == encoded(serial.scene(), reference, "/b"));
}
#endif

TEST(me_scene_resume_prefetch_matches_sp01_story_order) {
    for (auto name : {"", "Unknown", "Edge_Start", "After_Intro", "Before_Balance_Walk", "After_Balance_Walk"})
        CHECK(!amr::sp01::is_pt2_checkpoint(name));
    for (auto name : {"News_Chopper", "Cops", "Rooftop_Action", "SWAT_Response", "SWAT_Response2"})
        CHECK(amr::sp01::is_pt2_checkpoint(name));
}

TEST(me_streaming_geometry_live_handoff_and_serial_fallback) {
    constexpr uint64_t mib = 1024 * 1024;
    constexpr auto minimum = 48 * mib + 30163785 + 20979099;
    CHECK(ScenePrefetch::fits_startup(132 * mib, 36 * mib, 40 * mib, 28 * mib));
    CHECK(!ScenePrefetch::fits_startup(132 * mib, 36 * mib - 1, 40 * mib, 28 * mib));
    CHECK(!ScenePrefetch::fits_startup(132 * mib - 1, 36 * mib, 40 * mib, 28 * mib));
    CHECK(!ScenePrefetch::fits_live(132 * mib, 36 * mib, 40 * mib, 28 * mib));
    CHECK(ScenePrefetch::fits_stage(80 * mib, 36 * mib, 32 * mib, false));
    CHECK(!ScenePrefetch::fits_stage(80 * mib - 1, 36 * mib, 32 * mib, false));
    CHECK(ScenePrefetch::fits_stage(72 * mib, 36 * mib, 24 * mib, true));
    CHECK(!ScenePrefetch::fits_stage(72 * mib - 1, 36 * mib, 24 * mib, true));
    CHECK(ScenePrefetch::fits_live(minimum, 36 * mib, 30163785, 20979099));
    CHECK(!ScenePrefetch::fits_live(minimum - 1, 37 * mib, 30163785, 20979099));
    for (auto free_mib : {10, 12, 16, 30}) {
        CHECK(ScenePrefetch::fits_live(minimum, free_mib * mib, 30163785, 20979099));
        CHECK(ScenePrefetch::fits_stage(80 * mib, free_mib * mib, 30163785, false));
        CHECK(ScenePrefetch::fits_stage(72 * mib, free_mib * mib, 20979099, true));
    }
    for (auto free_bytes : {8 * mib - 1, 10 * mib - 1}) {
        CHECK(!ScenePrefetch::fits_live(minimum, free_bytes, 30163785, 20979099));
        CHECK(!ScenePrefetch::fits_stage(80 * mib, free_bytes, 30163785, false));
        CHECK(!ScenePrefetch::fits_stage(72 * mib, free_bytes, 20979099, true));
    }
    CHECK(!ScenePrefetch::fits_live(UINT64_MAX, 37 * mib, UINT64_MAX, 1));
    CHECK(ScenePrefetch::fits(100 * mib, 30163785, 20979099));
    CHECK(!ScenePrefetch::fits(90 * mib, 30163785, 20979099));
    CHECK(!ScenePrefetch::fits(200 * mib, 0, 20979099));
    CHECK(!ScenePrefetch::fits(200 * mib, 30163785, 25 * mib));

    char path[] = "/tmp/me-streaming-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    const auto side = std::string(path) + ".vsl";
    SceneData source;
    source.flags = kScene16BitLocalIndices;
    source.vertices.resize(3);
    source.indices = {0, 1, 2};
    source.draws = {{-1, 0, 3, 0, 3, -1}};
    amr::me::write_scene(path, source);
    SceneLods data;
    data.levels = {"Level"};
    data.groups = {0};
    data.indices = {0, 1, 2};
    SceneLodCluster cluster;
    for (auto& count : cluster.count) count = 3;
    data.clusters.push_back(cluster);

    ScenePrefetch pending;
    SceneData scene;
    SceneLods lods;
    std::string error;
    CHECK(!pending.prepare(path, error));
    CHECK(!pending.finish_lods(error));
    CHECK(!pending.take(path, false, scene, lods));
    CHECK(write_scene_lods(side, path, data, &error));
    FramePipeline worker(true);
    bool ready = false;
    worker.submit([&] { ready = pending.prepare(path, error); });
    worker.wait();
    CHECK(ready);
    CHECK(!pending.bindings("other"));
    CHECK(pending.bindings(path));
    CHECK(!pending.take("other", false, scene, lods));
    CHECK(!pending.take(path, true, scene, lods));
    CHECK(scene.vertices.empty() && lods.indices.empty());
    CHECK(pending.take(path, false, scene, lods));
    CHECK(!pending.bindings(path));
    CHECK(!pending.take(path, false, scene, lods));
    CHECK(scene.indices == source.indices && lods.indices == data.indices);
    CHECK(pending.prepare_scene(path, error));
    CHECK(!pending.take(path, false, scene, lods));
    CHECK(!pending.bindings(path));
    CHECK(pending.finish_lods(error));
    CHECK(pending.take(path, false, scene, lods));
    CHECK(!pending.finish_lods(error));
    data.indices[0] = 3;
    CHECK(write_scene_lods(side, path, data, &error));
    CHECK(!pending.prepare(path, error));
    CHECK(!pending.take(path, false, scene, lods));
    CHECK(load_scene_file(path, &scene, &error));
    CHECK(!load_scene_lods(side, path, scene, &lods, &error, false));
    std::remove(side.c_str());
    std::remove(path);
}

namespace {
// A heap without a hole of `hole` bytes or more, and two finite kernel pools.
struct ScarceMemory {
    struct Block { void* base; size_t bytes; ScenePool pool; };
    static inline size_t hole = SIZE_MAX, room[2], low[2];
    static inline int live = 0, taken = 0;
    static inline std::array<Block, 32> blocks{};
    const SceneStorage::Hooks saved = SceneStorage::hooks();

    ScarceMemory(size_t largest_hole, size_t phycont, size_t user) {
        hole = largest_hole;
        room[0] = low[0] = phycont;
        room[1] = low[1] = user;
        live = taken = 0;
        SceneStorage::hooks() = {
            [](size_t bytes) -> void* { return bytes >= hole ? nullptr : ::operator new(bytes); },
            [](ScenePool pool, size_t bytes, int* id) -> void* {
                CHECK_EQ(bytes % (pool == ScenePool::Phycont ? 1u << 20 : 4096u), 0u);
                auto& left = room[size_t(pool)];
                if (bytes > left || taken == int(blocks.size())) return nullptr;
                left -= bytes;
                low[size_t(pool)] = std::min(low[size_t(pool)], left);
                *id = taken++;
                ++live;
                blocks[size_t(*id)] = {std::aligned_alloc(4096, bytes), bytes, pool};
                return blocks[size_t(*id)].base;
            },
            [](int id) {
                CHECK(id >= 0 && id < taken && blocks[size_t(id)].base);
                auto& block = blocks[size_t(id)];
                std::free(std::exchange(block.base, nullptr));
                room[size_t(block.pool)] += block.bytes;
                --live;
            }};
    }
    ~ScarceMemory() { SceneStorage::hooks() = saved; }
};

bool same_owner(const char* a, const char* b) { return std::strcmp(a, b) == 0; }
}  // namespace

TEST(me_scene_storage_moves_and_frees_with_the_right_owner) {
    ScarceMemory memory(4096, 2 << 20, 2 << 20);
    using Array = SceneArray<uint32_t>;
    Array small(16, 7u), large(2000, 9u);
    CHECK(same_owner(SceneStorage::owner(small), "heap"));
    CHECK(same_owner(SceneStorage::owner(large), "user"));  // too small for a whole MiB
    CHECK(same_owner(SceneStorage::owner(Array()), "none"));
    CHECK_EQ(memory.live, 1);

    // A move keeps the memory; a swap exchanges two different owners.
    const auto* at = large.data();
    Array moved = std::move(large);
    CHECK(moved.data() == at && large.empty() && memory.live == 1);
    small.swap(moved);
    CHECK(same_owner(SceneStorage::owner(small), "user"));
    CHECK(same_owner(SceneStorage::owner(moved), "heap"));
    CHECK(small.at(1999) == 9u && moved.at(15) == 7u);
    small = std::move(moved);
    CHECK_EQ(memory.live, 0);
    CHECK(same_owner(SceneStorage::owner(small), "heap"));

    // Growth passes from the heap to a block, then to a larger block.
    for (uint32_t i = 0; i < 5000; ++i) small.push_back(i);
    CHECK(small.at(0) == 7u && small.back() == 4999u);
    CHECK_EQ(memory.live, 1);

    // The unused pool comes first, then the user pool, then nothing is left.
    {
        Array first((1 << 20) / 4 + 1, 1u);
        CHECK(same_owner(SceneStorage::owner(first), "phycont"));
        CHECK_EQ(memory.room[0], 0u);
        Array second(1 << 18, 2u);
        CHECK(same_owner(SceneStorage::owner(second), "user"));
        CHECK_EQ(SceneStorage::active_blocks(), 3u);
        bool full = false;
        try { Array third(1 << 18, 3u); } catch (const std::bad_alloc&) { full = true; }
        CHECK(full && first.back() == 1u && second.back() == 2u);
    }

    // The read-ahead rule travels with the move and never takes a block.
    Array strict{SceneAllocator<uint32_t>(SceneFallback::None)};
    small = std::move(strict);
    CHECK_EQ(memory.live, 0);
    CHECK_EQ(SceneStorage::active_blocks(), 0u);
    bool refused = false;
    try { small.resize(2000); } catch (const std::bad_alloc&) { refused = true; }
    CHECK(refused && memory.live == 0);

    // The prefetch thread allocates, the owner frees.
    Array read;
    FramePipeline worker(true);
    worker.submit([&] { read = Array(3000, 5u); });
    worker.wait();
    CHECK_EQ(memory.live, 1);
    CHECK(read.back() == 5u);
    Array().swap(read);
    CHECK_EQ(memory.live, 0);

    // More arrays than table entries: refused, and nothing is lost.
    std::vector<Array> many;
    refused = false;
    try {
        while (many.size() < 20) many.emplace_back(2000, 1u);
    } catch (const std::bad_alloc&) { refused = true; }
    CHECK(refused);
    CHECK_EQ(many.size(), 16u);
    many.clear();
    CHECK_EQ(memory.live, 0);
    CHECK(Array(2000, 3u).at(1999) == 3u);
    CHECK_EQ(memory.live, 0);
}

// The LOD indices of a zone leave the heap while the 26 MiB pool is free.
TEST(me_scene_lod_indices_take_the_reserve_first) {
    using Array = SceneArray<uint32_t>;
    constexpr size_t mib = 1 << 20, words = mib / sizeof(uint32_t);
    const auto& count = SceneStorage::reserve_count();
    const unsigned taken = count.taken, full = count.full;
    {
        ScarceMemory memory(SIZE_MAX, 26 * mib, 64 * mib);  // the heap could hold them all
        const SceneAllocator<uint32_t> reserve(SceneFallback::Reserve);
        Array zone(17 * words + 1, 1u, reserve);
        CHECK(same_owner(SceneStorage::owner(zone), "phycont"));
        CHECK_EQ(memory.room[0], 8 * mib);
        Array next(17 * words, 2u, reserve);  // no room beside the first
        CHECK(same_owner(SceneStorage::owner(next), "heap"));
        Array small(1000, 3u, reserve);
        CHECK(same_owner(SceneStorage::owner(small), "heap"));
        Array vertices(words, 4u);  // the other arrays still start with the heap
        CHECK(same_owner(SceneStorage::owner(vertices), "heap"));
        CHECK_EQ(memory.room[1], 64 * mib);
        CHECK_EQ(count.taken - taken, 1u);
        CHECK_EQ(count.full - full, 1u);  // a small array never asks

        Array().swap(zone);
        CHECK_EQ(memory.live, 0);
        zone = Array(20 * words, 5u, reserve);
        CHECK(same_owner(SceneStorage::owner(zone), "phycont"));
        CHECK(zone.back() == 5u && next.back() == 2u);
    }
    // No pool, then no hole either: as before, down to the user pool.
    ScarceMemory memory(mib, 0, 64 * mib);
    Array last(2 * words, 6u, SceneAllocator<uint32_t>(SceneFallback::Reserve));
    CHECK(same_owner(SceneStorage::owner(last), "user"));
}

// scene_blocks.flag on the console. The host has no kernel blocks, so a big array fails.
TEST(me_scene_storage_can_refuse_the_heap_to_big_arrays) {
    const auto saved = SceneStorage::hooks();
    SceneStorage::refuse_heap();
    void* small = SceneStorage::allocate(1000, SceneFallback::Block);
    CHECK(small);
    SceneStorage::release(small);
    bool refused = false;
    try { SceneStorage::allocate(2 << 20, SceneFallback::Block); } catch (const std::bad_alloc&) { refused = true; }
    CHECK(refused);
    SceneStorage::hooks() = saved;
}

TEST(me_scene_load_survives_a_fragmented_heap) {
    char path[] = "/tmp/me-scarce-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    const auto side = std::string(path) + ".vsl";
    SceneData source;
    source.flags = kScene16BitLocalIndices;
    source.vertices.resize(3000);
    for (size_t i = 0; i < source.vertices.size(); ++i) source.vertices[i].x = float(i);
    for (int i = 0; i < 6000; ++i) source.indices.push_back(uint16_t(i % 3000));
    source.draws = {{-1, 0, 6000, 0, 3000, -1}};
    amr::me::write_scene(path, source);
    SceneLods data;
    data.levels = {"Level"};
    data.groups = {0};
    for (auto i : source.indices) data.indices.push_back(i);
    SceneLodCluster cluster;
    for (auto& count : cluster.count) count = 6000;
    data.clusters.push_back(cluster);
    std::string error;
    CHECK(write_scene_lods(side, path, data, &error));

    constexpr size_t hole = 12000;  // the smallest of the three arrays
    SceneData scene;
    SceneLods lods;
    {
        // The swap: the renderer has stopped, so kernel blocks are allowed.
        ScarceMemory memory(hole, 0, 1 << 20);
        ScenePrefetch late;
        FramePipeline worker(true);
        bool ready = false;
        worker.submit([&] { ready = late.prepare(path, error); });
        worker.wait();
        CHECK(ready);
        CHECK_EQ(memory.live, 3);
        CHECK(late.take(path, false, scene, lods));
        CHECK(scene.indices == source.indices && lods.indices == data.indices);
        CHECK(scene.vertices.size() == 3000 && scene.vertices.back().x == 2999.f);
        CHECK(same_owner(SceneStorage::owner(scene.vertices), "user"));
        SceneData batched;
        CHECK(batch_lit_scene(scene, &batched, nullptr, &error));
        batched = {};
        scene = {};
        lods = {};
        CHECK_EQ(memory.live, 0);

        // During play the same read gives up, whole or in two stages.
        memory.taken = 0;
        ScenePrefetch live;
        CHECK(!live.prepare(path, error, SceneFallback::None));
        CHECK(error == "out of memory for a scene array of 72000 B");
        CHECK(!live.finish_lods(error, SceneFallback::None));
        CHECK(!live.take(path, false, scene, lods));
        CHECK(live.prepare_scene(path, error));
        CHECK_EQ(memory.live, 2);
        CHECK(!live.finish_lods(error, SceneFallback::None));
        CHECK(error == "out of memory for a scene array of 24000 B");
        CHECK_EQ(memory.live, 0);
        CHECK_EQ(memory.taken, 2);
        // The swap then reads it alone.
        CHECK(load_scene_file(path, &scene, &error));
        CHECK(load_scene_lods(side, path, scene, &lods, &error, false));
        scene = {};
        lods = {};
        CHECK_EQ(memory.live, 0);
    }
    {
        // Neither owner has room: a reason, not an exception.
        ScarceMemory memory(hole, 0, 4096);
        error.clear();
        CHECK(!load_scene_file(path, &scene, &error));
        CHECK(error == "out of memory for a scene array of 72000 B");
        CHECK(scene.vertices.empty());
        CHECK_EQ(memory.live, 0);
        std::vector<amr::SceneBinding> bindings;
        CHECK(load_scene_bindings(path, &bindings, &error));
    }
    CHECK(load_scene_file(path, &scene, &error));
    CHECK(same_owner(SceneStorage::owner(scene.vertices), "heap"));
    std::remove(side.c_str());
    std::remove(path);
}

TEST(me_scene_failed_swap_load_goes_back_to_the_menu) {
    bool ready = false;
    std::string why;
    CHECK(run_swapped_scene(ready, why, [] { return 0; }) == SceneRun::Finished);
    CHECK(run_swapped_scene(ready, why, [] { return 1; }) == SceneRun::LoadFailed);
    CHECK(!why.empty());
    CHECK(run_swapped_scene(ready, why, []() -> int { throw std::bad_alloc(); }) == SceneRun::LoadFailed);
    CHECK(why == std::bad_alloc().what());
    // Once the scene runs, an error is not a load failure.
    CHECK(run_swapped_scene(ready, why, [&] { ready = true; return 1; }) == SceneRun::Failed);
    bool thrown = false;
    try {
        run_swapped_scene(ready, why, []() -> int { throw std::runtime_error("game"); });
    } catch (const std::runtime_error&) { thrown = true; }
    CHECK(thrown);
}

TEST(me_scene_largest_heap_block_is_measured) {
    static size_t hole, held;
    static int calls;
    held = 0;
    calls = 0;
    auto take = [](size_t bytes) -> void* {
        ++calls;
        if (bytes > hole) return nullptr;
        ++held;
        return &held;
    };
    auto give = [](void*) { --held; };
    constexpr size_t limit = 98075488, step = 64 * 1024;
    for (size_t bytes : {size_t(0), size_t(21569232), limit}) {
        hole = bytes;
        const auto found = largest_heap_block(limit, take, give);
        CHECK(found <= hole && hole - found <= step);
        CHECK_EQ(held, 0u);
    }
    CHECK(calls <= 3 * 12);
}

// The plastic strip doors of the campaign: found by their shape, never by a name. No other PhysX cloth passes.
namespace {
using StripDoors = std::map<std::string, std::vector<amr::me::strip::Box>>;
StripDoors strip_doors(const std::string& dir, const std::vector<std::string>& maps) {
    amr::Linker lk;
    std::string why;
    std::vector<std::string> packages{"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "TdSharedContent", "TdSpContent"};
    packages.insert(packages.end(), maps.begin(), maps.end());
    for (const auto& name : packages) {
        auto pkg = amr::Package::load_file(dir + "/" + name + ".upk", amr::Package::Mode::kStream, &why);
        if (!pkg) throw std::runtime_error(name + ": " + why);
        lk.add_package(std::move(pkg));
    }
    amr::InstanceStats stats;
    if (!lk.link() || !amr::instantiate_all(lk, &stats)) throw std::runtime_error("strip fixtures failed to link");
    amr::me::story_cook::Cook cook(lk);
    for (auto* o : lk.objects())
        if (o && o->cls && o->export_index >= 0 && amr::me_placed_actor(o) && amr::apt::is_a(o, "SkeletalMeshActor"))
            cook.hanging(o);
    StripDoors out;
    for (const auto& [level, entry] : cook.cloths)
        for (const auto& door : amr::me::strip::doors(entry.second)) {
            auto& box = out[level].emplace_back();
            for (const auto i : door) for (const auto& p : entry.second[i].at) box.add(p);
        }
    return out;
}
}  // namespace

TEST(me_scene_campaign_strip_doors) {
    const char* dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    const std::vector<std::pair<std::vector<std::string>, std::map<std::string, size_t>>> chapters{
        {{"Escape_p", "Escape_R1-St1_Spt", "Escape_R1_Spt", "Escape_Plaza_Spt", "Escape_Intro_Spt"},
         {{"Escape_R1-St1_Spt", 4}, {"Escape_R1_Spt", 4}}},
        {{"Edge_p", "Edge_Pt1", "Edge_Pt1_Spt", "Edge_Pt1-Pt2_Slc", "Edge_Pt2_Spt"}, {{"Edge_Pt1-Pt2_Slc", 1}}},
        {{"Factory_p", "Factory_Facto_Spt", "Factory_Facto-Arena_Spt", "Factory_Roof_Spt"}, {{"Factory_Facto_Spt", 3}}},
        {{"Mall_p", "Mall_R2-Mall_Slc_Spt", "Mall_HW_Spt", "Mall_Mall_Spt", "Mall_MallLoadingBay_Spt"},
         {{"Mall_R2-Mall_Slc_Spt", 1}}},
        {{"Stormdrain_p", "Stormdrain_All-std_Slc_Spt", "Stormdrain_All_SPT", "Stormdrain_StdE_Spt", "Stormdrain_boss_Spt"}, {}},
        {{"Subway_p", "Subway_Ren_Spt", "Subway_Stat_Spt", "Subway_Plat_Spt", "Subway_Roof_Spt", "Subway_MoPu_Spt"}, {}},
        {{"Cranes_p", "Cranes_Plaza_Spt", "Cranes_Off_Spt", "Cranes_Puzz-Off_Building"}, {}},
        {{"Convoy_p", "Convoy_Chase_Spt"}, {}},
        {{"Boat_p", "Boat_PDeck_Spt"}, {}}};
    for (const auto& [maps, expected] : chapters) {
        std::map<std::string, size_t> found;
        for (const auto& [level, doors] : strip_doors(dir, maps)) {
            if (doors.empty()) continue;
            found[level] = doors.size();
            std::printf("    %s doors=%zu\n", level.c_str(), doors.size());
        }
        CHECK(found == expected);
    }
}

// Each door of Flight is one draw of the cooked scene, where the game places it. A cook without the doors fails.
TEST(me_scene_flight_draws_the_strip_doors) {
    const char *stage = std::getenv("ME_FLIGHT_STAGE"), *dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!stage || !dir) { amrtest::skip("needs ME_FLIGHT_STAGE and ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    const auto doors = strip_doors(dir, {"Escape_p", "Escape_R1-St1_Spt", "Escape_R1_Spt"});
    size_t checked = 0;
    for (const auto& levels : amr::campaign::chapter_for_id("sp01b")->zones) {
        const auto zone = "E" + std::to_string(&levels - amr::campaign::chapter_for_id("sp01b")->zones.data());
        const auto path = std::string(stage) + "/" + zone + "/scene/Escape_p.vsc";
        size_t expected = 0, found = 0;
        for (const auto& [level, _] : doors) expected += std::count(levels.begin(), levels.end(), level);
        if (!expected || !std::filesystem::exists(path)) continue;
        SceneData scene;
        std::string error;
        if (!load_scene_file(path, &scene, &error)) throw std::runtime_error(error);
        expected = 0;
        for (const auto& [level, boxes] : doors) {
            if (std::find(levels.begin(), levels.end(), level) == levels.end()) continue;
            for (const auto& box : boxes) {
                ++expected;
                for (const auto& d : scene.draws) {
                    const auto near = [](float a, float b) { return std::abs(a - b) < .1f; };
                    const auto& v = scene.vertices[d.first_vertex];
                    if (v.x < box.lo.x - 1 || v.x > box.hi.x + 1 || v.y < box.lo.y - 1 || v.y > box.hi.y + 1) continue;
                    amr::me::strip::Box at;
                    for (uint32_t i = 0; i < d.vertex_count; ++i) {
                        const auto& p = scene.vertices[d.first_vertex + i];
                        at.add({p.x, p.y, p.z});
                    }
                    if (!near(at.lo.x, box.lo.x) || !near(at.lo.y, box.lo.y) || !near(at.lo.z, box.lo.z) ||
                        !near(at.hi.x, box.hi.x) || !near(at.hi.y, box.hi.y) || !near(at.hi.z, box.hi.z)) continue;
                    ++found;
                    const auto flags = scene.materials.at(d.material_index).flags;
                    CHECK(flags & kMaterialTwoSided);
                    CHECK(d.binding_index < 0);
                    // One looks through the strips at the lift. The office has white ones.
                    CHECK_EQ(bool(flags & kMaterialTranslucent), level == "Escape_R1-St1_Spt");
                }
            }
        }
        std::printf("    %s doors=%zu/%zu\n", zone.c_str(), found, expected);
        CHECK_EQ(found, expected);
        checked += expected;
    }
    CHECK(checked);
}

TEST(me_scene_flight_swaps_fit_without_a_heap_hole) {
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) { amrtest::skip("ME_FLIGHT_STAGE is not set"); return; }
    // Free pools at every swap of the owner's sessions of 2026-12-22. From
    // there to the end of its upload the renderer of E4, the largest one, took
    // 39,845,888 bytes, vertices included.
    constexpr size_t phycont = 27262976, user = 84934656, renderer = 39845888, renderer_vertices = 25445208;
    for (const char* zone : {"E3", "E4", "E5", "E6", "E7", "E8"}) {
        const auto path = std::string(stage) + "/" + zone + "/scene/Escape_p.vsc";
        std::string error;
        SceneData plain, scene;
        SceneLods plain_lods, lods;
        CHECK(load_scene_file(path, &plain, &error));
        CHECK(load_scene_lods(path + ".vsl", path, plain, &plain_lods, &error, false));
        // No hole of 1 MiB at all: every large array leaves the heap.
        ScarceMemory memory(1 << 20, phycont, user);
        ScenePrefetch late;
        CHECK(late.prepare(path, error));
        CHECK(late.take(path, false, scene, lods));
        CHECK_EQ(memory.live, 3);
        CHECK(same_owner(SceneStorage::owner(scene.vertices), "phycont"));
        CHECK(scene.vertices.size() == plain.vertices.size() &&
              !std::memcmp(scene.vertices.data(), plain.vertices.data(), plain.vertices.size() * sizeof(SceneVertex)));
        CHECK(scene.indices == plain.indices && lods.indices == plain_lods.indices &&
              lods.relative == plain_lods.relative);
        const size_t vertices = scene.vertices.size() * sizeof(SceneVertex);
        const size_t need = renderer - renderer_vertices + vertices;
        CHECK(memory.low[1] > need);
        std::printf("    %s vertices=%zu indices=%zu lod_indices=%zu user_left=%zu renderer=%zu margin=%lld B\n",
                    zone, vertices, scene.indices.size() * 2, lods.indices.size() * 4 + lods.relative.size() * 2, memory.low[1], need,
                    (long long)memory.low[1] - (long long)need);
        scene = {};
        lods = {};
        CHECK_EQ(memory.live, 0);
    }
    // With room in the heap, only the LOD indices leave it. A read during play leaves nothing.
    for (const char* zone : {"E0", "E2", "E3", "E4", "E5", "E6", "E7", "E8"}) {
        const auto path = std::string(stage) + "/" + zone + "/scene/Escape_p.vsc";
        std::string error;
        SceneData scene;
        SceneLods lods;
        ScarceMemory memory(SIZE_MAX, phycont, 0);
        ScenePrefetch late, live;
        CHECK(late.prepare(path, error));
        CHECK(late.take(path, false, scene, lods));
        CHECK_EQ(memory.live, 1);
        // VSL1 stores absolute words, VSL2 stores relative halfwords. Only the
        // array selected by the sidecar may own the reservation.
        CHECK(lods.indices.empty() != lods.relative.empty());
        const auto* owner = lods.relative.empty() ? SceneStorage::owner(lods.indices)
                                                  : SceneStorage::owner(lods.relative);
        CHECK(same_owner(owner, "phycont"));
        CHECK(same_owner(SceneStorage::owner(scene.vertices), "heap"));
        CHECK(same_owner(SceneStorage::owner(scene.indices), "heap"));
        const size_t bytes = lods.indices.size() * sizeof(uint32_t) + lods.relative.size() * sizeof(uint16_t);
        std::printf("    %s lod_indices=%zu in the reserve, %zu left\n", zone, bytes, memory.room[0]);
        lods = {};
        CHECK_EQ(memory.live, 0);
        CHECK(live.prepare(path, error, SceneFallback::None));
        CHECK_EQ(memory.live, 0);
    }
}

TEST(me_runner_vision_distinct_actors_and_legacy_scene) {
    SceneData scene, loaded;
    scene.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    scene.vertices.resize(3);
    scene.indices = {0, 1, 2};
    scene.draws = {{-1, 0, 3, 0, 3, 0}, {-1, 0, 3, 0, 3, 1}};
    scene.textures = {"Shared.vtex"};
    scene.materials = {{0, kMaterialRunnerVision, "M", {1.5f, 0, 0}},
                       {0, kMaterialRunnerVision, "M", {1.5f, 0, 0}}};
    char path[] = "/tmp/me-loi-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    std::string error;
    amr::me::write_scene(path, scene);
    CHECK(load_scene_file(path, &loaded, &error));
    CHECK(loaded.materials.at(0).runner_actor.empty());
    CHECK(loaded.materials.at(1).runner_actor.empty());

    scene.flags |= kSceneRunnerActors;
    scene.materials[0].runner_actor = "Roof.Actor_1";
    scene.materials[1].runner_actor = "Roof.Actor_2";
    scene.materials[0].runner_strength = .5f;
    amr::me::write_scene(path, scene);
    CHECK(load_scene_file(path, &loaded, &error));
    CHECK(loaded.materials.at(0).runner_actor == "Roof.Actor_1");
    CHECK(loaded.materials.at(1).runner_actor == "Roof.Actor_2");
    CHECK(loaded.materials[0].vision_amount(false) == 0);
    CHECK(loaded.materials[0].vision_amount(true) == 1);
    loaded.materials[0].runner_strength = .75f;
    CHECK(loaded.materials[0].vision_amount(false) == .75f);
    CHECK(loaded.materials[1].vision_amount(false) == 0);
    CHECK(loaded.bindings.empty());
    std::remove(path);
}

TEST(me_scene_literal_opacity_preserves_material_and_binding) {
    SceneData scene, loaded;
    scene.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    scene.vertices.resize(3);
    scene.indices = {0, 1, 2};
    scene.draws = {{0, 0, 3, 0, 3, 0}};
    auto& binding = scene.bindings.emplace_back();
    binding.actor = "Mover";
    binding.component = "Mover.Mesh";
    binding.level = "Level";
    for (int i = 0; i < 4; ++i) binding.baked_actor[5*i] = 1.f;
    scene.materials = {{-1, kMaterialTranslucent | kMaterialConstantOpacity, "Transparent"},
                       {-1, kMaterialTranslucent, "No literal"},
                       {0, kMaterialTranslucent | kMaterialConstantOpacity | (64u << 8), "Glass"}};
    scene.textures = {"Shared.vtex"};
    amr::vita::apply_me_opacity(scene.materials[1], nullptr);
    char path[] = "/tmp/me-opacity-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    std::string error;
    amr::me::write_scene(path, scene);
    CHECK(load_scene_file(path, &loaded, &error));
    if (loaded.materials.size() == 3 && loaded.draws.size() == 1) {
        CHECK(loaded.materials[0].opacity() == 0.f && loaded.draws[0].binding_index == 0);
        CHECK(loaded.materials[1].opacity() == 1.f);
        CHECK(loaded.materials[2].texture_index == 0);
        CHECK_NEAR(loaded.materials[2].opacity(), .25f, .002f);
    } else CHECK(false);
    scene.materials[0].flags = kMaterialConstantOpacity;  // never hide opaque geometry
    amr::me::write_scene(path, scene);
    CHECK(!load_scene_file(path, &loaded, &error));
    std::remove(path);
}

TEST(me_sp00_slide_preserves_the_duct_and_transparent_mover) {
    using namespace amr;
    const char* dir = std::getenv("ME_SCENE_DIR");
    if (!dir) return;
    SceneData scene;
    std::string error;
    CHECK(load_scene_file(std::string(dir) + "/SP00.vsc", &scene, &error));
    // The supplied route looks along +X. Intersect the actual draw triangles
    // at the sliding eye and at standing height, not just their bounds.
    auto hit = [&](const SceneDraw& d, float x, float y, float z) {
        auto vertex = [&](size_t i) -> const SceneVertex& {
            return scene.vertices.at(d.first_vertex + scene.indices.at(d.first_index + i));
        };
        for (size_t i = 0; i < d.index_count; i += 3) {
            const auto& a = vertex(i);
            const auto& b = vertex(i + 1);
            const auto& c = vertex(i + 2);
            const float det = (b.y-a.y)*(c.z-a.z) - (b.z-a.z)*(c.y-a.y);
            if (std::abs(det) < 1.e-6f) continue;
            const float u = ((y-a.y)*(c.z-a.z) - (z-a.z)*(c.y-a.y)) / det;
            const float v = ((z-a.z)*(b.y-a.y) - (y-a.y)*(b.z-a.z)) / det;
            const float at = a.x + u*(b.x-a.x) + v*(c.x-a.x);
            if (u >= 0 && v >= 0 && u+v <= 1 && x < at && at < 1450) return true;
        }
        return false;
    };
    int proxies = 0, slide = 0, standing = 0;
    for (const auto& d : scene.draws) {
        if (d.material_index < 0) continue;
        const auto& m = scene.materials.at(d.material_index);
        if (m.name == "PX_LightBlockMeshes.Materials.BlankBsp") {
            CHECK(d.binding_index >= 0 && (m.flags & kMaterialTranslucent));
            CHECK(m.opacity() == 0 && m.texture_index == -1);
            ++proxies;
        }
        if (hit(d, 979.22f, -7947.51f, 5843.04f)) {
            CHECK(m.opacity() == 0);
            ++slide;
        }
        if (hit(d, 390.03f, -7951.45f, 5914.22f)) {
            CHECK(m.opacity() == 1 && (m.flags & kMaterialRunnerVision));
            CHECK(m.loi_color[0] == 1.5f && m.loi_color[1] == 0 && m.loi_color[2] == 0);
            ++standing;
        }
        if (m.name == "VH_Stationary.S_Crane_01.M_Crane_Glass")
            CHECK_NEAR(m.opacity(), .25f, .002f);
    }
    CHECK(proxies == 2 && slide == 1 && standing == 1);

    if (const char* root = std::getenv("ME_DATA_ROOT")) {
        MeRuntime runtime;
        const bool ok = runtime.boot(root, "INT", [](const auto&) {}, MeRuntime::Use::Runtime);
        CHECK(ok);
        if (!ok) return;
        const auto cooked = scene.materials;
        for (auto& m : scene.materials) m.flags &= ~(kMaterialConstantOpacity | (255u << 8));
        restore_me_opacity(scene, runtime.linker);
        for (size_t i = 0; i < cooked.size(); ++i)
            CHECK(scene.materials[i].flags == cooked[i].flags);
    }
}

TEST(me_post_applies_authored_channels_after_gamma_without_london_desaturation) {
    amr::MePost post;
    for (int i = 0; i <= post.segments; ++i) {
        post.slope[i][0] = 1;
        post.slope[i][1] = .5f;
        post.intercept[i][2] = .25f;
    }
    post.intercept[15][2] = 1; // stored, but the PC never shows this pair
    CHECK(amr::MePostCurve(post).evaluate(1, 2) == .25f);
    CHECK(amr::MePostCurve(post).evaluate(.999f, 2) == .25f);
    PostLut lut;
    lut.build_me(post, 2.f);
    const float gray = xbox_linear_to_gamma_fast(.25f);
    const float sample[] = {gray, gray, gray};
    float out[3];
    lut.apply(sample, out);
    CHECK(std::abs(out[0] - .5f) < .005f);
    CHECK(std::abs(out[1] - .25f) < .005f);
    CHECK(out[2] == .25f);
    CHECK(lut.rebuild(2.f, PostVolume::London));
    CHECK(!lut.me_curves);
}

TEST(me_scene_roundtrip_multiple_actors_and_reject_invalid_tables) {
    SceneData source, loaded;
    source.flags = kScene16BitLocalIndices | kSceneBakedIrradiance;
    source.vertices.resize(6);
    source.indices = {0, 1, 2, 0, 1, 2};
    source.draws = {{0, 0, 3, 0, 3, -1}, {1, 3, 3, 3, 3, -1}};
    for (const char* actor : {"A", "B"}) {
        auto& b = source.bindings.emplace_back();
        b.level = "Level";
        b.actor = actor;
        b.component = b.actor + ".Mesh";
        for (int i = 0; i < 4; ++i) b.baked_actor[i * 5] = 1;
    }
    char path[] = "/tmp/me-scene-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    std::string error;
    amr::me::write_scene(path, source);
    const bool ok = load_scene_file(path, &loaded, &error);
    CHECK(ok);
    if (ok && loaded.bindings.size() == 2 && loaded.draws.size() == 2) {
        CHECK(loaded.bindings[1].component == "B.Mesh");
        CHECK(loaded.draws[1].binding_index == 1);
    } else CHECK(false);
    auto invalid = [&](size_t at, uint32_t word) {
        amr::me::write_scene(path, source);
        std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(at);
        f.write(reinterpret_cast<const char*>(&word), 4);
        f.close();
        return !load_scene_file(path, &loaded, &error);
    };
    constexpr size_t indices = 96 + 6 * 24, draws = indices + 12;
    CHECK(invalid(56, 4));
    CHECK(invalid(60, 96));
    CHECK(invalid(indices, 3));  // valid global vertex, invalid draw-local index
    CHECK(invalid(draws + 4, 2));
    CHECK(invalid(draws + 16, 0));
    CHECK(invalid(draws + 24, 0));
    CHECK(invalid(draws + 28, 3));
    std::remove(path);
}

TEST(me_vertex_irradiance_survives_upload_alongside_uv_lightmaps) {
    SceneData input, output;
    input.flags = kScene16BitLocalIndices | kSceneBakedIrradiance;
    input.materials = {{0, kMaterialVertexLight, "vertex"}, {0, 0, "atlas"}};
    input.vertices.resize(6);
    input.indices = {0, 1, 2, 0, 1, 2};
    input.draws = {{-1, 0, 3, 0, 3, 0}, {-1, 3, 3, 3, 3, 1}};
    // Half4 RGB + alpha, not a pair of half UVs.
    const uint16_t light[] = {0x3800, 0x3c00, 0x4000, 0x3c00};
    std::memcpy(reinterpret_cast<unsigned char*>(&input.vertices[0]) + 16, light, sizeof light);
    input.vertices[3].u2 = 0x3800;
    std::string error;
    CHECK(batch_irradiance_scene(input, &output, &error));
    CHECK(output.draws.size() == 2);
    if (output.vertices.size() != 6) return;
    CHECK(std::memcmp(reinterpret_cast<unsigned char*>(&output.vertices[0]) + 16, light, sizeof light) == 0);
    float u = 0, v = 0;
    irradiance_vertex_uv(output.vertices[3], &u, &v);
    CHECK(u == 0.5f && v == 0.0f);
}

TEST(me_qualification_keeps_material_identity_and_reuses_the_vertex_arena) {
    SceneData input, mapped, batched;
    input.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    input.materials = {{0, kMaterialRunnerVision, "A", {1, 0, 0}},
                       {0, kMaterialRunnerVision, "B", {1.5f, 0, 0}}};
    input.vertices.resize(6);
    input.indices = {0, 1, 2, 0, 1, 2};
    input.draws = {{-1, 0, 3, 0, 3, 0}, {-1, 3, 3, 3, 3, 1}};
    auto* arena = input.vertices.data();
    std::string error;
    CHECK(batch_irradiance_scene(std::move(input), &mapped, &error, true));
    CHECK(arena == mapped.vertices.data());
    CHECK(batch_lit_scene(mapped, &batched, nullptr, &error));
    CHECK(batched.draws.size() == 2);
    if (batched.draws.size() == 2)
        CHECK(batched.draws[0].material_index != batched.draws[1].material_index);
}

// The renderer of streamed levels replaces the materials again and again. A draw must find its own
// each time, and the audit must see it when it does not.
TEST(me_scene_materials_replaced_by_a_level_are_all_shown) {
    using namespace amr::vita;
    std::vector<SceneMaterial> few(2), many(5);
    few[0].name = "Wall";
    few[0].texture_index = 0;
    SceneMaterials materials;
    CHECK_EQ(materials.shown(0), -1);
    for (const auto* set : {&few, &many, &few}) {
        materials.reset(*set);
        CHECK_EQ(materials.size(), set->size());
        for (size_t i = 0; i < set->size(); ++i) CHECK_EQ(materials.shown(int(i)), int(i));
        CHECK_EQ(materials.shown(int(set->size())), -1);
        CHECK_EQ(materials.shown(-1), -1);
        materials.show(0, 1);
        CHECK_EQ(materials.shown(0), 1);
        materials.show(0, set->size());
        CHECK_EQ(materials.shown(0), 1);
    }
    SceneMaterialAudit audit;
    CHECK(!audit.draw(&few[0], 3, 0));
    CHECK(!audit.draw(&few[1], -1, 1));  // cooked without an image
    CHECK(!audit.lacks());
    CHECK(audit.draw(nullptr, -1, 7));
    CHECK(audit.first == "material 7");
    CHECK(!audit.draw(&few[0], -1, 0));
    CHECK_EQ(audit.no_material, 1u);
    CHECK_EQ(audit.no_texture, 1u);
    CHECK_EQ(audit.draws, 4u);
}

// The slot in the name of a look is only right in the scene of its own level.
TEST(me_material_states_refuse_a_look_of_another_material) {
    using namespace amr::vita;
    SceneData scene;
    auto add = [&](const std::string& name) { scene.materials.emplace_back().name = name; };
    MeMaterialLook look;
    look.runner = true;
    add("Wall");
    add("Button");
    add(look.name("Button", 0));
    MeMaterialStates states(scene);
    CHECK(!states.runner(0, 1) && !states.runner(1, 1));
}
