// A scene comes on screen as a whole zone or as streamed levels. Each draw must show the same thing both
// ways: material, look, image, light image and mover.
#include "core/me_campaign.h"
#include "vita/level_resident.h"
#include "vita/me_scene_material.h"
#include "vita/scene_batch.h"
#include "vita/scene_materials.h"
#include "vita/scene_draw_order.h"
#include "../../tools/packed_image.h"
#include "../../tools/scene_chunk_cook.h"
#include "test.h"
#include "temp_dir.h"
#include "../../tools/me_scene_writer.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

namespace {
using namespace amr::vita;

// The name of a material without the slot in the name of a look, which moves with the level.
std::string material_name(const SceneMaterial& m) {
    MeMaterialLook look;
    std::string path;
    size_t slot = 0;
    return look.parse(m.name, &path, &slot) ? look.name(path, 0) : m.name;
}

// What a draw shows, in names that do not depend on the way it came on screen.
struct Shown {
    std::string material, image, light, mover;
    uint32_t flags = 0;
    float strength = 0;
    auto tie() const { return std::tie(material, image, light, mover, flags, strength); }
    bool operator==(const Shown& o) const { return tie() == o.tie(); }
};
Shown shown(const SceneTables& tables, const SceneDraw& draw, const std::vector<std::string>& image_in_slot) {
    const auto picture = tables.picture(draw);
    const auto image = [&](int slot) { return slot < 0 ? std::string("none") : image_in_slot.at(size_t(slot)); };
    Shown out;
    if (picture.material) {
        out.material = material_name(*picture.material);
        out.flags = picture.material->flags;
        out.strength = picture.material->runner_strength;
    }
    out.image = image(picture.base);
    out.light = image(picture.light);
    if (draw.binding_index >= 0) {
        const auto& b = tables.bindings().at(size_t(draw.binding_index));
        out.mover = b.level + "/" + b.actor + "/" + b.component;
        CHECK_EQ(tables.movers().size(), tables.bindings().size());
    }
    return out;
}

SceneMaterial& add(SceneData& scene, const std::string& name, int image, uint32_t flags = 0) {
    auto& m = scene.materials.emplace_back();
    m.name = name;
    m.texture_index = image;
    m.flags = flags;
    return m;
}

TEST(me_scene_order_matches_stable_sort_for_ties_movers_and_all_key_bits) {
    uint64_t state = 17;
    for (size_t count : {0, 1, 2, 191, 192, 193, 257, 2048, 2049}) {
        for (uint64_t mask : {0ull, 1ull << 63, 0x7f00000000000000ull,
                              0x00f0000ffffffff0ull, ~0ull}) {
            std::vector<SceneDrawOrder> order;
            for (size_t i = 0; i < count; ++i) {
                if (i % 3 == 0) state = state * 6364136223846793005ull + 1;
                // Several wearers of one body. The next draw may have the
                // same material, but is never allowed to precede a wearer.
                order.push_back({state & mask, uint32_t(i / 3), int32_t(i % 3)});
            }
            auto expected = order;
            std::stable_sort(expected.begin(), expected.end(),
                             [](const auto& a, const auto& b) { return a.key < b.key; });
            sort_world_draws(order);
            CHECK_EQ(order.size(), expected.size());
            for (size_t i = 0; i < count; ++i) {
                CHECK_EQ(order[i].key, expected[i].key);
                CHECK_EQ(order[i].index, expected[i].index);
                CHECK_EQ(order[i].mover, expected[i].mover);
            }
        }
    }
}

TEST(me_scene_order_matches_stable_blending_for_decals_and_equal_depths) {
    std::vector<SceneBlendOrder> draws;
    for (uint32_t i = 0; i < 2048; ++i) {
        for (int32_t mover = -1; mover < 3; ++mover)
            draws.push_back({i % 5 == 0 ? INFINITY : float((i + mover) % 17), i, mover});
    }
    auto expected = draws;
    std::stable_sort(expected.begin(), expected.end(),
                     [](const auto& a, const auto& b) { return a.distance > b.distance; });
    sort_world_draws(draws);
    CHECK_EQ(draws.size(), expected.size());
    for (size_t i = 0; i < draws.size(); ++i) {
        CHECK_EQ(draws[i].distance, expected[i].distance);
        CHECK_EQ(draws[i].index, expected[i].index);
        CHECK_EQ(draws[i].mover, expected[i].mover);
    }
}

TEST(scene_tables_surface_data_survives_reload_and_off_restores_every_byte) {
    amrtest::TempDir tmp("surface-XXXXXX");
    const auto file=tmp.path+"/scene.vsc";
    auto bytes=[&] {
        std::ifstream in(file,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in),{});
    };
    SceneData zone;
    zone.flags=kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    zone.vertices.resize(3);
    zone.vertices[1].u=0x3c00;
    zone.vertices[2].v=0x3c00;
    zone.indices={0,1,2};
    zone.draws={{-1,0,3,0,3,0}};
    zone.textures={"Water.vtex"};
    auto& mat=add(zone,"Water",0,kMaterialTranslucent);
    amr::me::write_scene(file,zone);
    const auto still=bytes();
    auto effect=std::make_shared<SurfaceEffect>();
    effect->motion={.1f,-.5f};
    effect->field.assign(SurfaceEffect::bytes,192);
    effect->scale=.125f;
    mat.surface=effect;
    amr::me::write_scene(file,zone);
    const auto packed=bytes();
    CHECK(packed!=still);
    SceneData loaded;
    std::string why;
    if (!load_scene_file(file,&loaded,&why)) throw std::runtime_error(why);
    auto& m=loaded.materials.at(0);
    CHECK(m.name=="Water" && m.surface && m.surface->field==effect->field);
    const auto tag=surface_name(m.name,m.surface);
    CHECK(tag==surface_name(mat.name,mat.surface));
    levels::LevelTexts texts;
    texts.add(reinterpret_cast<const uint8_t*>(tag.data()),tag.size());
    texts.add(reinterpret_cast<const uint8_t*>(tag.data()),0);
    SceneData level;
    add(level,"",0,kMaterialTranslucent);
    for (int reload=0;reload<2;++reload) {
        SceneData streamed;
        levels::join_level(streamed,level,[](int slot){ return slot+1; },&texts);
        auto& copy=streamed.materials.at(0);
        CHECK_EQ(copy.texture_index,1);
        CHECK(copy.name=="Water" && surface_name(copy.name,copy.surface)==tag);
    }
    m.name=tag;
    m.surface.reset();
    CHECK(read_surface(m.name,m.surface,false,false));
    amr::me::write_scene(file,loaded);
    CHECK(bytes()==still);
}

TEST(scene_tables_show_the_same_for_a_zone_and_for_its_levels) {
    SceneData zone;
    zone.vertices.resize(3);
    zone.indices = {0, 1, 2};
    zone.textures = {"wall", "button", "lit button", "glass", "atlas 1", "atlas 2", "missing"};
    MeMaterialLook lit, painted;
    lit.scalars = {{"lightup", 1, 0}};
    painted.runner = true;
    add(zone, "Wall", 0);
    add(zone, "Button", 1);
    add(zone, "Glass", 3, kMaterialTranslucent | kMaterialConstantOpacity | (128u << 8));
    add(zone, lit.name("Button", 1), 2);
    add(zone, "Lamp", -1, kMaterialVertexLight);
    add(zone, painted.name("Wall", 0), 0, kMaterialRunnerVision).runner_actor = "Pipe";
    add(zone, "Gone", 6);
    for (int i = 0; i < 3; ++i) {
        auto& l = zone.lightmaps.emplace_back();
        l.texture_index = 4 + i % 2;
        auto& b = zone.bindings.emplace_back();
        b.level = "Level " + std::to_string(i % 2);
        b.actor = "Door " + std::to_string(i);
    }
    // Every material with every light and mover, and draws that have none of them.
    for (int m = -1; m < int(zone.materials.size()); ++m)
        for (int l = -1; l < 3; ++l)
            for (int b = -1; b < 3; ++b) {
                if (m == 3 || m == 5) continue;  // no draw names a look
                SceneDraw d;
                d.vertex_count = d.index_count = 3;
                d.material_index = m;
                d.lightmap_index = l;
                d.binding_index = b;
                zone.draws.push_back(d);
            }
    // The images in another order in memory, one of them absent.
    const std::vector<std::string> names = {"atlas 2", "glass", "wall", "unused", "lit button", "atlas 1", "button", "missing"};
    std::vector<int> slots(names.size());
    std::iota(slots.begin(), slots.end(), 0);
    slots.back() = -1;
    SceneTables whole;
    whole.publish(zone, names, slots);

    // One table object for all the scenes that follow each other, as in the renderer.
    SceneTables streamed;
    for (const std::vector<int>& order : {std::vector<int>{0, 1, 2}, {2, 0, 1}, {1}, {1, 2}, {0, 1, 2}}) {
        chunk::Extract level[3];
        for (size_t i = 0; i < zone.draws.size(); ++i) level[i % 3].append(zone, zone.draws[i]);
        for (auto& one : level)  // the cook gives the light images of a level their place later
            for (auto& l : one.chunk.scene.lightmaps) {
                one.chunk.scene.textures.push_back(zone.textures.at(size_t(l.texture_index)));
                l.texture_index = int(one.chunk.scene.textures.size()) - 1;
            }
        SceneData scene;
        std::vector<SceneDraw> draws;
        std::vector<size_t> source;
        for (int id : order) {
            const auto& one = level[id].chunk.scene;
            const auto at = levels::join_level(scene, one, [&](int local) {
                if (local < 0) return -1;
                const auto& name = one.textures.at(size_t(local));
                const auto it = std::find(scene.textures.begin(), scene.textures.end(), name);
                if (it == scene.textures.end()) scene.textures.push_back(name);
                return int(std::find(scene.textures.begin(), scene.textures.end(), name) - scene.textures.begin());
            });
            for (size_t i = 0; i < one.draws.size(); ++i) {
                auto d = one.draws[i];
                at.move(d);
                draws.push_back(d);
                source.push_back(size_t(id) + 3 * i);
            }
        }
        std::vector<int> places(scene.textures.size());
        for (size_t i = 0; i < places.size(); ++i) places[i] = scene.textures[i] == "missing" ? -1 : int(i);
        streamed.publish(scene, scene.textures, places);
        SceneMaterialAudit audit;
        const auto compare = [&] {
            for (size_t i = 0; i < draws.size(); ++i) {
                const auto want = shown(whole, zone.draws[source[i]], names);
                const auto got = shown(streamed, draws[i], scene.textures);
                CHECK(got == want);
                if (!(got == want))
                    std::printf("    draw %zu: %s | %s | %s | %s, zone %s | %s | %s | %s\n", source[i],
                                got.material.c_str(), got.image.c_str(), got.light.c_str(), got.mover.c_str(),
                                want.material.c_str(), want.image.c_str(), want.light.c_str(), want.mover.c_str());
                if (draws[i].material_index < 0) continue;
                const auto picture = streamed.picture(draws[i]);
                audit.draw(picture.material, picture.base, draws[i].material_index);
            }
        };
        compare();
        // What the renderer counts: here only the draws of the material whose image is missing.
        const auto gone = size_t(std::count_if(draws.begin(), draws.end(), [&](const SceneDraw& d) {
            return d.material_index >= 0 && scene.materials[size_t(d.material_index)].name == "Gone";
        }));
        CHECK_EQ(audit.no_material, 0u);
        CHECK_EQ(audit.no_texture, gone);
        // The game swaps the looks in, then paints. Both tables take the same orders, by name.
        const auto swap = [](SceneTables& tables, const SceneData& data) {
            for (size_t i = 0; i < data.materials.size(); ++i) {
                MeMaterialLook look;
                std::string path;
                size_t slot = 0;
                if (!look.parse(data.materials[i].name, &path, &slot)) continue;
                CHECK(data.materials.at(slot).name == path);
                tables.show(slot, i);
                tables.set_runner_strength(i, .5f);
            }
        };
        swap(whole, zone);
        swap(streamed, scene);
        SceneDraw button;
        button.material_index = 1;
        CHECK(shown(whole, button, names).image == "lit button");
        compare();
        whole.publish(zone, names, slots);
        streamed.publish(scene, scene.textures, places);
        compare();  // a new scene starts with the authored looks
        // The same levels again, by the number of each image. The missing one is not in memory.
        SceneTables numbered;
        auto taken = scene;
        const auto lost = std::find(scene.textures.begin(), scene.textures.end(), "missing") - scene.textures.begin();
        for (auto& m : taken.materials) if (m.texture_index == int(lost)) m.texture_index = int(scene.textures.size());
        const auto* text = taken.materials.data();
        numbered.publish_levels(std::move(taken), scene.textures.size());
        CHECK(&numbered.materials()[0] == text);  // no copy of the texts
        CHECK(numbered.movers().size() == streamed.movers().size() && numbered.bindings().size() == streamed.bindings().size());
        for (const auto& d : draws) CHECK(shown(numbered, d, scene.textures) == shown(streamed, d, scene.textures));
#ifdef AMR_TEST_SWITCHES
        // The fault that this file is for: a zone whose looks nobody filled. No draw has a material.
        streamed.lose_looks();
        SceneMaterialAudit bad;
        for (const auto& d : draws) {
            const auto picture = streamed.picture(d);
            bad.draw(picture.material, picture.base, d.material_index);
        }
        CHECK_EQ(bad.no_material, uint64_t(draws.size()));
#endif
    }
}

struct Memory : levels::Allocator {
    bool take(levels::Block& b) override {
        b.base = new uint8_t[b.reserved()];
        return true;
    }
    void give(levels::Block& b) override { delete[] b.base; }
};

TEST(scene_tables_of_a_pack_are_the_same_without_the_texts) {
    const char* pack = std::getenv("ME_LEVEL_PACK");
    if (!pack) {
        amrtest::skip("set ME_LEVEL_PACK to bind the levels of each zone both ways");
        return;
    }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    Memory memory;
    levels::Resident display(memory);
    SceneLodOptions options;
    options.enabled = options.index16 = options.index_cdram = true;
    std::string why;
    if (!display.open(pack, 80 * levels::MiB, true, options, nullptr, why)) throw std::runtime_error(why);
    struct Restore { bool prior = levels::bind_slow; ~Restore() { levels::bind_slow = prior; } } restore;
    SceneTables old, now;  // the same two all along, as in the renderer
    size_t looks = 0, compared = 0;
    for (const auto& zone : spec.zones) {
        const levels::Resident::Names names(zone.begin(), zone.end());
        if (!display.update(names, {}, [] {}, why)) throw std::runtime_error(why);
        SceneData scene, light;
        std::vector<unsigned> images, same_images;
        levels::bind_slow = true;
        display.assemble(scene, images);
        const auto* first = display.visible().back();
        const levels::LevelTables at = *first;
        std::vector<int> slots(images.size());
        std::iota(slots.begin(), slots.end(), 0);
        old.publish(scene, scene.textures, slots);
        levels::bind_slow = false;
        display.assemble(light, same_images);
        CHECK(images == same_images);
        CHECK(at.material == first->material && at.binding == first->binding && at.light == first->light);
        CHECK_EQ(MeMaterialStates(light).slots(), MeMaterialStates(scene).slots());
        now.publish_levels(std::move(light), same_images.size());
        CHECK(old.materials().size() == now.materials().size() && old.movers().size() == now.movers().size());
        for (size_t i = 0; i < std::min(old.materials().size(), now.materials().size()); ++i) {
            const auto &a = old.materials()[i], &b = now.materials()[i];
            CHECK(a.name == b.name && a.runner_actor == b.runner_actor && a.flags == b.flags &&
                  !std::memcmp(a.loi_color, b.loi_color, sizeof a.loi_color) && old.base(i) == now.base(i));
            MeMaterialLook look;
            std::string path;
            size_t slot = 0;
            looks += look.parse(b.name, &path, &slot);
        }
        for (const auto* chunk : display.visible())
            for (auto d : chunk->scene.draws) {
                chunk->move(d);
                const auto a = old.picture(d), b = now.picture(d);
                CHECK(a.base == b.base && a.light == b.light && !a.material == !b.material);
                if (d.binding_index >= 0) {
                    const auto &m = old.bindings().at(size_t(d.binding_index)), &n = now.bindings().at(size_t(d.binding_index));
                    CHECK(m.actor == n.actor && m.component == n.component && m.level == n.level &&
                          !std::memcmp(m.baked_actor, n.baked_actor, sizeof m.baked_actor));
                }
                ++compared;
            }
    }
    std::printf("    %zu draws, %zu looks\n", compared, looks);
    CHECK(compared > 0);
}

// display_apart: the levels read with one block of texts and one list of clusters, and as before. The same
// scene, and for a walk through each zone the same draws and the same bytes of indices.
TEST(scene_levels_read_in_blocks_are_the_same) {
    const char* pack = std::getenv("ME_LEVEL_PACK");
    if (!pack) {
        amrtest::skip("set ME_LEVEL_PACK to compare its levels read both ways");
        return;
    }
    struct Restore { bool prior = display_apart; ~Restore() { display_apart = prior; } } restore;
    struct Side {
        Memory memory;
        levels::Resident display{memory};
        SceneData scene;
        std::vector<unsigned> images;
        std::vector<SceneDraw> draws;
        std::vector<float> centers;
    } old, now;
    SceneLodOptions options;
    options.enabled = options.index16 = options.index_cdram = options.merge = true;
    options.cull_pixels = 14;
    std::string why;
    size_t texts = 0, draws = 0, bytes = 0;
    for (const auto& zone : amr::campaign::chapter_for_id("SP01b")->zones) {
        for (Side* s : {&old, &now}) {
            display_apart = s == &old;
            if (s->display.directory().levels.empty() && !s->display.open(pack, 80 * levels::MiB, true, options, nullptr, why))
                throw std::runtime_error(why);
            if (!s->display.update({zone.begin(), zone.end()}, {}, [] {}, why)) throw std::runtime_error(why);
            s->display.assemble(s->scene, s->images);
        }
        CHECK(old.images == now.images);
        const auto &a = old.scene, &b = now.scene;
        CHECK(a.materials.size() == b.materials.size() && a.bindings.size() == b.bindings.size() &&
              a.lightmaps.size() == b.lightmaps.size());
        for (size_t i = 0; i < std::min(a.materials.size(), b.materials.size()); ++i) {
            const auto &m = a.materials[i], &n = b.materials[i];
            CHECK(m.name == n.name && m.runner_actor == n.runner_actor && m.flags == n.flags &&
                  m.texture_index == n.texture_index && !std::memcmp(m.loi_color, n.loi_color, sizeof m.loi_color));
            texts += m.name.size() + m.runner_actor.size();
        }
        for (size_t i = 0; i < std::min(a.bindings.size(), b.bindings.size()); ++i) {
            const auto &m = a.bindings[i], &n = b.bindings[i];
            CHECK(m.actor == n.actor && m.component == n.component && m.level == n.level &&
                  !std::memcmp(m.baked_actor, n.baked_actor, sizeof m.baked_actor));
            texts += m.actor.size() + m.component.size() + m.level.size();
        }
        CHECK(old.display.visible().size() == now.display.visible().size());
        Camera camera;
        camera.fov_y = 1.2f;
        for (int step = 0; step < 24; ++step) {
            display_apart = false;
            if (step) {
                const auto& groups = old.centers;  // Stand near one thing that the zone draws, then near another.
                const size_t at = groups.empty() ? 0 : (size_t(step) * 7919 % (groups.size() / 3)) * 3;
                if (!groups.empty()) { camera.x = groups[at]; camera.y = groups[at + 1]; camera.z = groups[at + 2] + 100; }
                camera.yaw = float(step);
            }
            for (Side* s : {&old, &now}) {
                display_apart = s == &old;
                if (step) s->display.select(camera, 960, 16.f / 9, 0);
                s->display.upload(s->draws, s->centers);
            }
            CHECK(old.centers == now.centers);
            CHECK(old.draws.size() == now.draws.size() &&
                  !std::memcmp(old.draws.data(), now.draws.data(), std::min(old.draws.size(), now.draws.size()) * sizeof(SceneDraw)));
            draws += now.draws.size();
        }
        for (size_t c = 0; c < std::min(old.display.visible().size(), now.display.visible().size()); ++c) {
            const auto *x = old.display.visible()[c], *y = now.display.visible()[c];
            CHECK(x->texts.ends.empty() && y->texts.ends.size() == y->scene.materials.size()*2 + y->scene.bindings.size()*3);
            for (const auto& m : y->scene.materials) CHECK(m.name.empty() && m.runner_actor.empty());
            CHECK(x->stream.applied() == y->stream.applied() && x->stream.pending() == y->stream.pending());
            const size_t n = x->indices.bytes;
            CHECK(n == y->indices.bytes && !std::memcmp(old.display.pools().address(levels::Index, x->indices),
                                                        now.display.pools().address(levels::Index, y->indices), n));
            bytes += n;
        }
    }
    std::printf("    %zu bytes of text, %zu draws, %zu bytes of indices\n", texts, draws, bytes);
    CHECK(texts > 0 && draws > 0 && bytes > 0);
}

TEST(scene_tables_of_the_flight_levels_show_what_the_zones_show) {
    const char* pack = std::getenv("ME_LEVEL_PACK");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!pack || !stage) {
        amrtest::skip("set ME_LEVEL_PACK and ME_FLIGHT_STAGE to compare levels with zones");
        return;
    }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    Memory memory;
    levels::Resident display(memory);
    SceneLodOptions options;
    options.enabled = options.index16 = options.index_cdram = true;
    std::string why;
    if (!display.open(pack, 80 << 20, false, options, nullptr, why)) throw std::runtime_error(why);
    SceneTables whole, streamed;
    std::map<std::pair<std::string, std::string>, bool> known;
    // The pack has numbers where a zone has file names: compare the pixels.
    const auto same_image = [&](const std::string& name, const std::string& id) {
        if (name == "none" || id == "none") return name == id;
        const auto [it, fresh] = known.emplace(std::make_pair(name, id), false);
        if (fresh) {
            const auto source = packing::prepare(std::filesystem::path(stage) / "textures" / name, packing::Layout::Vtp);
            const auto& packed = display.directory().images.at(size_t(std::stoul(id)));
            it->second = packed.desc.format == source.texture.format && packed.desc.width == source.texture.width &&
                         packed.desc.height == source.texture.height && packed.span.bytes == source.bytes.size() &&
                         !std::memcmp(source.bytes.data(), display.image_data(unsigned(std::stoul(id))), source.bytes.size());
        }
        return it->second;
    };
    for (size_t z = 0; z < spec.zones.size(); ++z) {
        const auto file = std::filesystem::path(stage) / ("E" + std::to_string(z)) / "scene" /
                          (std::string(spec.persistent) + ".vsc");
        SceneData raw, zone, scene;
        if (!load_scene_file(file.string(), &raw, &why) ||
            !batch_irradiance_scene(std::move(raw), &zone, &why, true)) throw std::runtime_error(why);
        std::vector<int> slots(zone.textures.size());
        std::iota(slots.begin(), slots.end(), 0);
        whole.publish(zone, zone.textures, slots);
        const levels::Resident::Names names(spec.zones[z].begin(), spec.zones[z].end());
        std::vector<unsigned> images;
        if (!display.update(names, {}, [] {}, why)) throw std::runtime_error(why);
        display.assemble(scene, images);
        std::vector<std::string> places;
        for (const unsigned id : images) places.push_back(std::to_string(id));
        CHECK(scene.textures.empty());
        streamed.publish_levels(std::move(scene), images.size());

        // Batches differ, so compare the set of things that the draws show.
        using Row = std::tuple<std::string, uint32_t, std::string, bool>;
        std::map<Row, std::set<std::string>> want, got;
        SceneMaterialAudit audit;
        const auto note = [&](auto& rows, const SceneTables& tables, const SceneDraw& d, const auto& textures) {
            const auto s = shown(tables, d, textures);
            rows[{s.material, s.flags, s.mover, s.light != "none"}].insert(s.image);
            const auto picture = tables.picture(d);
            audit.draw(picture.material, picture.base, d.material_index);
        };
        for (const auto& d : zone.draws) note(want, whole, d, zone.textures);
        for (const auto* c : display.visible())
            for (auto d : c->scene.draws) {
                c->move(d);
                note(got, streamed, d, places);
            }
        size_t absent = 0, extra = 0, other_image = 0;
        for (const auto& [row, image] : want) {
            const auto it = got.find(row);
            if (it == got.end()) {
                if (!absent++) std::printf("    absent: %s\n", std::get<0>(row).c_str());
                continue;
            }
            const auto& packed = it->second;
            const bool same = image.size() == packed.size() && std::all_of(image.begin(), image.end(), [&](const auto& name) {
                return std::any_of(packed.begin(), packed.end(), [&](const auto& id) { return same_image(name, id); });
            });
            if (!same && !other_image++) std::printf("    another image: %s\n", std::get<0>(row).c_str());
        }
        for (const auto& row : got) extra += !want.count(row.first);
        std::printf("    E%zu: %zu things on screen, %zu absent, %zu extra, %zu with another image\n",
                    z, want.size(), absent, extra, other_image);
        CHECK_EQ(absent, 0u);
        CHECK_EQ(extra, 0u);
        CHECK_EQ(other_image, 0u);
        CHECK(want.size() > 100);
        CHECK(!audit.lacks());
    }
    std::printf("    %zu pairs of images compared\n", known.size());
    display.clear([] {});
}
} // namespace
