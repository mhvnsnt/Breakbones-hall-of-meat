// Host-only closure probe. One process per manifest: no cross-zone object cache.
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/collision.h"
#include "core/material.h"
#include "core/me_placement.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/props.h"
#include "core/scene_binding.h"
#include "core/script.h"
#include "me_lightmaps.h"
#include "me_sky.h"

namespace fs = std::filesystem;
namespace {
using namespace amr;

std::ofstream output(const fs::path& path) {
    std::ofstream stream;
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.open(path);
    return stream;
}

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

// MeRuntime::boot currently chooses Tutorial_* internally. Exercise the same
// public building blocks, without renaming files or spoofing the SP00 census.
void load(MeRuntime& rt, const fs::path& data, const fs::path& plain,
          const std::vector<std::string>& levels) {
    auto& lk = rt.linker;
    std::string why;
    if (!load_pc_config((data / "game").string(), "INT", &rt.config, &why))
        throw std::runtime_error(why);
    std::vector<std::string> packages{"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"};
    // R1 imports a flare from a loose package rather than exporting the
    // texture alongside the level. It must not join the adopted actor list.
    if (std::find(levels.begin(), levels.end(), "Escape_R1_Spt") != levels.end())
        packages.emplace_back("FX_TextureGeneric");
    packages.insert(packages.end(), levels.begin(), levels.end());
    for (const auto& name : packages) {
        auto pkg = Package::load_file((plain / (name + ".upk")).string(), Package::Mode::kStream, &why);
        require(pkg && pkg->summary().is_me(), name + ": expected GOG v536/43: " + why);
        lk.add_package(std::move(pkg));
    }
    const bool linked = lk.link();
    const auto& s = lk.stats();
    std::cout << "packages=" << packages.size() << " exports=" << s.exports << " imports=" << s.imports
              << " shells=" << s.imports_synthesized << " unresolved=" << s.imports_unresolved
              << " scripts=" << s.scripts_ok << "/" << s.scripts << '\n';
    // Preserve the failure (exit 3), but collect lower bounds for SP01b if
    // its only unresolved reference is the loose package's effect texture.
    const bool flare = levels.front() == "Escape_p" && s.imports_unresolved == 1 &&
        lk.errors().size() == 1 && lk.errors().front() ==
        "Escape_R1_Spt: unresolved import FX_TextureGeneric.Light.T_FX_BoatFlare_01_D (Texture2D)" &&
        lk.find("Light.T_FX_BoatFlare_01_D", "Texture2D");
    if (flare) std::cout << "INCOMPLETE " << lk.errors().front() << " (found without file prefix)\n";
    else if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
    require(linked && lk.profile() == GameProfile::MirrorsEdge && (!s.imports_unresolved || flare) &&
            !s.fields_failed && s.scripts_ok == s.scripts && !s.scripts_failed, "link incomplete");
    auto& st = rt.instances;
    const bool built = instantiate_all(lk, &st, [&] { rt.applied = apply_config(lk, rt.config, rt.config); });
    std::cout << "instances=" << st.objects << " CDOs=" << st.cdos << " tags=" << st.tags_parsed
              << " failures=" << st.failures << " unknown=" << st.unknown_props
              << " size_mismatch=" << st.size_mismatch << " failed_tags=" << st.tags_failed << '\n';
    if (!st.errors.empty()) throw std::runtime_error(st.errors.front());
    require(built && !st.failures && st.cdos == s.classes && !st.tags_failed && !st.size_mismatch &&
            !st.unknown_props && !st.bad_array_index && !st.unsupported_props && !st.enum_value_missing &&
            !rt.applied.import_failed && !rt.applied.objects_missing, "instance/config incomplete");
    for (const auto& pkg : lk.packages()) {
        require(pkg->io_error().empty(), pkg->io_error());
        pkg->release_bodies();
    }
    rt.vm = std::make_unique<Vm>(lk);
    rt.vm->register_core_natives();
    register_me_player_natives(*rt.vm);
    MePost post;
    if (!read_me_post(lk, levels.front(), post, why)) throw std::runtime_error(why);
    std::cout << "exposure=" << post.low << ".." << post.high << '\n';
}

// An owner in the closure is evidence of a potential call, not proof of
// execution. Keep unrooted sites too (dynamic spawns, virtual dispatch).
void natives(MeRuntime& rt, std::set<Class*> roots, const fs::path& dir) {
    auto& lk = rt.linker;
    for (const auto* name : {"TdSpStoryGame", "TdCheckpointManager", "TdPlayerController",
                             "TdPlayerPawn", "TdAIManager", "TdHUD"}) {
        if (auto* cls = lk.find_class(std::string("TdGame.") + name)) roots.insert(cls);
    }
    // Move objects are constructed from the pawn defaults, not level actors.
    for (auto* c : std::vector<Class*>(roots.begin(), roots.end())) {
        auto* p = c->find_prop(names().make("MoveClasses"));
        if (!p || !c->cdo || !c->cdo->props || p->pk != PropKind::Array ||
            !prop_inner(p) || prop_inner(p)->pk != PropKind::Class) continue;
        ScriptArray moves;
        std::memcpy(&moves, c->cdo->props + p->offset, sizeof moves);
        for (int i = 0; i < moves.num; ++i) {
            auto* move = static_cast<Object**>(moves.data)[i];
            if (move && move->kind == ObjKind::Class) roots.insert(static_cast<Class*>(move));
        }
    }
    for (auto* c : std::vector<Class*>(roots.begin(), roots.end()))
        for (; c; c = c->super_class()) roots.insert(c);
    auto classes = output(dir / "roots.txt");
    std::set<std::string> paths;
    for (const auto* c : roots) paths.insert(c->path());
    for (const auto& path : paths) classes << path << '\n';
    std::map<uint64_t, std::vector<Function*>> by_name;
    auto bindings = output(dir / "natives.tsv");
    bindings << "function\tplayer_bound\troot_owner\n";
    for (auto* obj : lk.objects()) {
        if (!obj || obj->kind != ObjKind::Function || !obj->package || obj->package->name() != "TdGame")
            continue;
        auto* fn = static_cast<Function*>(obj);
        if (!(fn->func_flags & FUNC_Native)) continue;
        by_name[name_key(fn->name)].push_back(fn);
        bindings << fn->path() << '\t' << bool(rt.vm->native_of(fn)) << '\t'
                 << (fn->outer->kind == ObjKind::Class && roots.count(static_cast<Class*>(fn->outer))) << '\n';
    }
    auto sites = output(dir / "sites.tsv");
    sites << "function\tkind\tcaller\toffset\troot_caller\n";
    for (auto* obj : lk.objects()) {
        if (!obj || (obj->kind != ObjKind::Function && obj->kind != ObjKind::State &&
                     obj->kind != ObjKind::Class && obj->kind != ObjKind::ScriptStruct)) continue;
        auto* node = static_cast<Struct*>(obj);
        if (node->script.empty()) continue;
        auto* owner = obj;
        while (owner && owner->kind != ObjKind::Class) owner = owner->outer;
        const bool root = owner && roots.count(static_cast<Class*>(owner));
        auto record = [&](Object* target, const char* kind, int32_t offset) {
            if (!target || target->kind != ObjKind::Function || !target->package ||
                target->package->name() != "TdGame" ||
                !(static_cast<Function*>(target)->func_flags & FUNC_Native)) return;
            sites << target->path() << '\t' << kind << '\t' << node->path() << '\t' << offset
                  << '\t' << root << '\n';
        };
        ScriptVisitor visitor;
        visitor.on_function_ref = [&](int32_t at, uint32_t id) { record(lk.object(id), "final", at); };
        visitor.on_native = [&](int32_t at, int index) {
            auto it = lk.natives_by_index().find(index);
            if (it != lk.natives_by_index().end()) record(it->second, "index", at);
        };
        visitor.on_virtual_call = [&](int32_t at, Name name) {
            auto it = by_name.find(name_key(name));
            if (it != by_name.end()) for (auto* fn : it->second) record(fn, "name", at);
        };
        std::string why;
        if (!walk_script(*node, visitor, &why)) throw std::runtime_error(node->path() + ": " + why);
    }
}

struct Counts {
    size_t actors = 0, sequences = 0, kismet = 0, meshes = 0, lod0 = 0, placed = 0;
    size_t vertices = 0, triangles = 0, textures = 0, skel = 0, waves = 0, bsp = 0;
    size_t blockers = 0, instances = 0, triggers = 0, alc_disk = 0, alc_ram = 0;
};

// Measure section-local VSC topology, without making another scene writer.
// Only the lightmap UVs need to survive long enough to pack a chart.
struct Graphics {
    World& world;
    fs::path dir;
    TextureCacheSet cache;
    me::LightPages pages;
    vita::SceneData charts;
    std::map<Object*, RenderMesh> meshes;
    std::map<Object*, MaterialInfo> materials;
    std::set<Object*> sampled, planes;
    size_t untextured = 0, movers = 0, draws = 0, vertex_lit = 0, omitted = 0;
    std::string why;

    Graphics(World& w, const fs::path& cooked, const fs::path& dest)
        : world(w), dir(dest), cache(cooked.string(), TexturePlatform::GogPC), pages(dest / "planes") {
        fs::create_directories(dir / "planes");
        for (const auto& file : fs::recursive_directory_iterator(cooked))
            if (file.is_regular_file() && NameTable::lower(file.path().extension().string()) == ".upk")
                cache.add_pc_owner(file.path().stem().string(), file.path().string());
    }

    RenderMesh& mesh(Object* o) {
        auto [entry, added] = meshes.try_emplace(o);
        auto& result = entry->second;
        if (added && !load_static_mesh(world.linker(), o, &result, &why)) {
            if (o->package->name() != "Escape_Plaza" || (why.find("non-finite PC UV") != 0 &&
                                                        why.find("unexpected PC LOD header") != 0))
                throw std::runtime_error(o->path() + ": " + why);
            std::cout << "INCOMPLETE " << o->package->name() << '#' << o->export_index + 1
                      << " " << o->path() << ": " << why << '\n';
            result = {};
            ++omitted;
        }
        return result;
    }

    TextureData texture(Object* o, int limit) {
        TextureData data;
        if (!load_texture(o, cache, limit, &data, &why)) throw std::runtime_error(o->path() + ": " + why);
        return data;
    }

    void save(const TextureData& data, const fs::path& path) {
        if (!write_vita_texture(data, path.string(), &why)) throw std::runtime_error(path.string() + ": " + why);
    }

    void material(Object* mat, const RenderMesh* mesh) {
        auto [entry, added] = materials.try_emplace(mat);
        if (added) entry->second = resolve_material(world.linker(), mat);
        auto* tex = entry->second.texture;
        if (!tex || !tex->package || tex->export_index < 0) { ++untextured; return; }
        if (mat && mat->path() == "L_Skydome.Materials.M_OscarSkyVert") {
            if (!added) return;
            require(mesh, "missing sky mesh");
            const auto sky = me::bake_dome(mat, *mesh, tex, texture(tex, 0));
            charts.textures.push_back(sky.name + ".vtex");
            save(sky, dir / charts.textures.back());
        } else if (sampled.insert(tex).second) {
            charts.textures.push_back(me::asset_name(tex));
            save(texture(tex, 256), dir / charts.textures.back());
        }
    }

    void section(Counts& n, const std::vector<uint32_t>& indices, uint32_t first, uint32_t count,
                 Object* mat, const RenderMesh* mesh, bool atlas) {
        if (!count) return;
        ++draws;
        material(mat, mesh);
        std::set<uint32_t> local;
        for (size_t j = first; j < size_t(first) + count; ++j) local.insert(indices.at(j));
        require(local.size() <= 65535 && !(count % 3), "invalid VSC section");
        n.vertices += local.size();
        n.triangles += count / 3;
        if (!atlas) return;
        for (auto id : local) {
            auto& dst = charts.vertices.emplace_back();
            const auto uv = mesh->uv(id, mesh->lightmap_channel);
            dst.u2 = float_to_half(uv[0]);
            dst.v2 = float_to_half(uv[1]);
        }
    }

    void component(Object* obj, Counts& n) {
        auto* asset = world.get_object(obj, "StaticMesh");
        if (!asset || !obj->outer || !obj->outer->cls) return;
        const auto owner = obj->outer->cls->name;
        if (owner == names().make("InterpActor")) {
            SceneBinding binding;
            require(capture_scene_binding(obj, &binding), obj->path() + ": unsupported binding");
            ++movers;
        } else if (world.get_bool(obj, "HiddenGame") || world.get_bool(obj->outer, "bHidden") ||
                   owner == names().make("CameraActor")) return;
        auto& m = mesh(asset);
        if (!m.ok) return;
        std::vector<MeLightMap> lods;
        auto* source = obj->export_index < 0 ? obj->archetype : obj;
        if (!read_me_lightmaps(world.linker(), source, &lods, &why))
            throw std::runtime_error(obj->path() + ": " + why);
        const bool atlas = !lods.empty() && lods[0].type == MeLightMap::Type::Atlas;
        if (atlas) {
            require(m.lightmap_channel >= 0 && uint32_t(m.lightmap_channel) < m.num_tex_coords,
                    asset->path() + ": missing atlas UV");
            prepare_planes(obj, lods[0]);
        } else if (!lods.empty() && lods[0].type == MeLightMap::Type::Vertex) {
            require(lods[0].directional.size() == m.vertices.size(), obj->path() + ": bad vertex light");
            ++vertex_lit;
        }
        ScriptArray overrides{};
        auto* p = world.prop_of(obj, "Materials");
        if (p && p->pk == PropKind::Array) std::memcpy(&overrides, obj->props + p->offset, sizeof overrides);
        charts.vertices.clear();
        for (const auto& s : m.sections) {
            auto* mat = s.material;
            if (s.source_index >= 0 && s.source_index < overrides.num) {
                auto* alt = static_cast<Object**>(overrides.data)[s.source_index];
                if (alt) mat = alt;
            }
            section(n, m.indices, s.first_index, s.index_count, mat, &m, atlas);
        }
        if (atlas) pages.append(charts, lods[0], obj->path(), 0);
        ++n.placed;
    }

    void prepare_planes(Object* obj, const MeLightMap& light) {
        for (int i = 0; i < 3; ++i) {
            auto* plane = light.planes[i];
            require(plane, obj->path() + ": missing directional plane");
            if (planes.insert(plane).second)
                save(texture(plane, 0), dir / "planes" / me::asset_name(plane));
        }
    }

    void collect(Object* o, Counts& n) {
        if (!o || !o->cls || !o->package || o->export_index < 0) return;
        const auto kind = o->cls->name;
        if (kind == names().make("StaticMesh")) {
            ++n.meshes;
            n.lod0 += mesh(o).indices.size() / 3;
        }
        if (kind == names().make("StaticMeshComponent") && me_placed_actor(o->outer) &&
            !(o->flags & RF_ArchetypeObject)) component(o, n);
        if (auto* inherited = me_inherited_mesh(o)) component(inherited, n);
        if (kind == names().make("Model") && o->outer && o->outer->cls &&
            o->outer->cls->name == names().make("Level")) {
            BspMesh bsp;
            if (!load_bsp(world.linker(), o, &bsp, &why)) throw std::runtime_error(o->path() + ": " + why);
            me::BspLighting lighting(world.linker(), o, bsp,
                                     [&](const MeLightMap& light) { prepare_planes(o, light); });
            for (const auto& d : bsp.draws) {
                lighting.binding(pages, charts, d.node);
                section(n, bsp.indices, d.first_index, d.index_count, d.material, nullptr, false);
            }
            n.bsp += bsp.triangles;
        }
    }

    void finish() {
        const auto sampled_count = charts.textures.size();
        pages.bake(charts, dir);
        auto files = output(dir / "textures.tsv");
        files << "file\tbytes\tarena\n";
        size_t bytes = 0, arena = 0;
        for (const auto& file : charts.textures) {
            VitaTextureChain chain;
            if (!scan_vita_texture_chain((dir / file).string(), &chain, &why))
                throw std::runtime_error(file + ": " + why);
            const auto size = vita_texture_scene_arena_bytes(chain, true);
            files << file << '\t' << chain.file_bytes << '\t' << size << '\n';
            bytes += chain.file_bytes;
            arena += size;
        }
        std::cout << "draws=" << draws << " no_texture=" << untextured << " movers=" << movers
                  << " vertex_lit=" << vertex_lit << " charts=" << charts.lightmaps.size()
                  << " pages=" << charts.textures.size() - sampled_count
                  << " VTX1=" << charts.textures.size() << " file_bytes=" << bytes << " arena=" << arena << '\n';
    }
};

void collision(Linker& lk, const std::string& level, const fs::path& dir,
               LevelCollisionSourceHashes& hashes, Counts& n, bool& incomplete) {
    LevelCollisionIdentity id;
    std::string why;
    if (!level_collision_identity(lk, level, "", &id, &why, &hashes, 3))
        throw std::runtime_error(level + ": " + why);
    auto verify = [&](const fs::path& file, const CollisionGeometry& source) {
        CollisionGeometry loaded;
        uint64_t stored = 0, computed = 0;
        bool enclosed = false;
        if (!loaded.load_level_cooked(file.string(), lk, id.key, id.sources, &why, 3) ||
            !loaded.instanced_corner_hash(stored, computed, enclosed, &why) ||
            !enclosed || stored != computed || !source.same_triangles(loaded, &why))
            throw std::runtime_error(file.string() + ": ALC3 mismatch: " + why);
        n.alc_disk += fs::file_size(file);
        n.alc_ram += loaded.stats().bytes;
    };
    CollisionGeometry world;
    auto file = dir / (level + ".alc");
    if (!world.cook_level_instanced(file.string(), lk, level, id.key, id.sources, &why))
        throw std::runtime_error(level + ": " + why);
    const auto& s = world.stats();
    if (s.bad_exports || s.missing_meshes) {
        std::string detail = level + ": bad_exports=" + std::to_string(s.bad_exports) +
                             " missing_meshes=" + std::to_string(s.missing_meshes);
        if (s.missing_meshes) {
            for (auto* o : lk.objects()) {
                if (!o || !o->package || o->package->name() != level || !o->cls ||
                    o->cls->name != names().make("StaticMeshComponent") || !me_placed_actor(o->outer)) continue;
                CollisionGeometry probe;
                if (!probe.replace_static_mesh(lk, o)) detail += " " + o->path();
            }
        }
        if (level != "Escape_Plaza" || s.bad_exports) throw std::runtime_error(detail);
        std::cout << "INCOMPLETE " << detail << '\n';
        incomplete = true;
    }
    n.blockers = s.brush_models;
    n.instances = s.mesh_instances;
    verify(file, world);
    CollisionGeometry volumes;
    if (!volumes.build_me_volumes(lk, level, &why)) throw std::runtime_error(level + ": " + why);
    n.triggers = volumes.stats().brush_models;
    if (!volumes.triangle_count()) return;
    me_volume_key(id.key);
    file = dir / (level + ".volumes.alc");
    if (!volumes.save_level_instanced(file.string(), lk, id.key, id.sources, &why))
        throw std::runtime_error(level + ": " + why);
    verify(file, volumes);
}

bool audit(MeRuntime& rt, const fs::path& data, const fs::path& dir,
           const std::vector<std::string>& levels) {
    auto& lk = rt.linker;
    World world(lk, *rt.vm);
    instance_me_meshes(world);
    std::string why;
    if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
    std::cout << "adopted=" << world.actors().size() << " graph_bytes=" << lk.memory_report().accounted() << '\n';
    std::map<std::string, Counts> census;
    std::set<Class*> roots;
    auto classes = output(dir / "classes.tsv");
    classes << "package\tkind\tclass\tcount\n";
    std::map<std::pair<std::string, std::string>, size_t> actors;
    for (auto* actor : world.actors()) {
        const auto& pkg = actor->package->name();
        ++census[pkg].actors;
        ++actors[{pkg, actor->cls->path()}];
        roots.insert(actor->cls);
    }
    for (const auto& row : actors)
        classes << row.first.first << "\tactor\t" << row.first.second << '\t' << row.second << '\n';
    auto objects = output(dir / "objects.tsv");
    objects << "package\texport\tclass\tpath\n";
    const auto* seq = lk.find_class("Engine.SequenceObject");
    const auto* level = lk.find_class("Engine.Level");
    require(seq && level, "no SequenceObject or Level class");
    const size_t first = lk.packages().size() - levels.size();
    for (size_t i = first; i < lk.packages().size(); ++i) {
        auto& pkg = *lk.packages()[i];
        auto& n = census[pkg.name()];
        std::map<std::string, size_t> counts;
        for (auto* o : lk.package_exports(i)) {
            if (!o || !o->cls) continue;
            const auto kind = names().str(o->cls->name);
            ++counts[kind];
            if (kind == "TdActorFactoryAI" || kind == "TdActorFactoryHelicopter" ||
                kind.find("TdBotPawn") == 0) roots.insert(o->cls);
            auto* parent = o->outer;
            while (parent && parent->is_a(seq)) parent = parent->outer;
            if (o->is_a(seq) && parent && parent->is_a(level)) {
                ++n.kismet;
                roots.insert(o->cls);
                if (kind == "Sequence") ++n.sequences;
            }
            if (kind == "TdActorFactoryAI" || kind == "TdActorFactoryHelicopter") {
                auto* controller = lk.find_class(kind == "TdActorFactoryAI" ?
                                                 "TdGame.TdAIController" : "TdGame.TdAI_HeliController");
                if (controller) roots.insert(controller);
            }
            if (kind == "SkeletalMesh") ++n.skel;
            if (kind == "SoundNodeWave") ++n.waves;
            if (kind == "Texture2D" || kind == "LightMapTexture2D") ++n.textures;
            if (o->is_a(seq) || kind == "SkeletalMesh" || kind == "TdCheckpoint" ||
                kind == "SoundNodeWave" || kind == "StaticMesh" || kind == "Trigger" ||
                kind == "TdTriggerVolume" || kind == "Texture2D" || kind == "LightMapTexture2D" ||
                kind == "LevelStreamingKismet" || kind == "LevelStreamingVolume" ||
                kind.find("TdBotPawn") == 0 || kind.find("TdActorFactory") == 0)
                objects << pkg.name() << '\t' << o->export_index + 1 << '\t' << kind << '\t' << o->path() << '\n';
        }
        for (const auto& row : counts)
            classes << pkg.name() << "\texport\t" << row.first << '\t' << row.second << '\n';
    }
    natives(rt, roots, dir);
    auto report = output(dir / "levels.tsv");
    report << "level\tactors\tsequences\tkismet\tmeshes\tlod0\tplaced\tvertices\ttriangles\tbsp"
              "\ttextures\tskeletal\twaves\tblockers\tinstances\ttriggers\talc_disk\talc_ram\n";
    LevelCollisionSourceHashes hashes;
    Graphics gpu(world, data / "game/TdGame/CookedPC", dir);
    bool incomplete = lk.stats().imports_unresolved != 0;
    for (size_t i = first; i < lk.packages().size(); ++i) {
        const auto& level = lk.packages()[i]->name();
        auto& n = census[level];
        collision(lk, level, dir, hashes, n, incomplete);
        for (auto* o : lk.package_exports(i)) gpu.collect(o, n);
        report << level << '\t' << n.actors << '\t' << n.sequences << '\t' << n.kismet << '\t'
               << n.meshes << '\t' << n.lod0 << '\t' << n.placed << '\t' << n.vertices << '\t'
               << n.triangles << '\t' << n.bsp << '\t' << n.textures << '\t' << n.skel << '\t'
               << n.waves << '\t' << n.blockers << '\t' << n.instances << '\t' << n.triggers
               << '\t' << n.alc_disk << '\t' << n.alc_ram << '\n';
    }
    gpu.finish();
    return !incomplete && !gpu.omitted;
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 4) {
        std::cerr << "usage: me_sp01_audit <GOG data root> <graph output> <zone0|...>\n";
        return 2;
    }
    std::cout << std::unitbuf;
    const fs::path root(argv[2]);
    const std::string zone(argv[3]);
    require(!zone.empty() && zone.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") == std::string::npos,
            "invalid zone name");
    std::ifstream manifest(root / (zone + ".levels"));
    std::vector<std::string> levels;
    for (std::string name; manifest >> name; ) {
        require(name.find_first_of("./\\:") == std::string::npos &&
                std::find(levels.begin(), levels.end(), name) == levels.end(), "invalid level: " + name);
        levels.push_back(name);
    }
    require(!levels.empty() && (levels.front() == "Edge_p" || levels.front() == "Escape_p"),
            "expected a persistent-first SP01 manifest");
    const auto dir = root / zone;
    fs::create_directories(dir);
    MeRuntime rt;
    load(rt, argv[1], root / "plain", levels);
    return audit(rt, argv[1], dir, levels) ? 0 : 3;
} catch (const std::exception& e) {
    std::cerr << "me_sp01_audit: " << e.what() << '\n';
    return 1;
}
