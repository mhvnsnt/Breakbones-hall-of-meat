// SP00 host cook. Only the VSK1/VAN1/VTX1 readers are needed on the target.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/cache_hash.h"
#include "core/kismet.h"
#include "core/material.h"
#include "core/matinee.h"
#include "core/me_level_factories.h"
#include "core/me_matinee.h"
#include "core/particle_source.h"
#include "host/me_aircraft.h"
#include "host/me_view_material.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/texture.h"
#include "chapter_argument.h"
#include "host/bc3_alpha.h"
#include "host/vsk_write.h"
#include "me_cast_clip.h"
#include "me_cast_rows.h"
#include "me_mark_cook.h"
#include "vita/alice_file.h"
#include "vita/me_characters.h"
#include "vita/skin_neon.h"

// Compiled in this tool, not named in CMakeLists.txt: a package on top of a release keeps the build files of its program.
#include "../third_party/meshoptimizer/allocator.cpp"
#include "../third_party/meshoptimizer/simplifier.cpp"

namespace fs = std::filesystem;
using namespace amr;

namespace {

struct Part {
    std::string file;
    Object* object = nullptr;
    std::vector<Object*> attachments;
    SkelMesh source;
    vita::AliceMesh runtime;
};

struct Actor {
    std::string name;
    std::vector<Part> parts;
    std::vector<Object*> sets;
    std::set<std::string> clip_names;
    std::map<std::string, std::string> clip_files;
    bool require_locomotion = true;
    float verification_radius = 400.f;
};

std::string asset_id(Object* obj) {
    return obj->package->name() + "-" + std::to_string(obj->export_index + 1);
}

void discover(Linker& lk, Actor& faith, Actor& celeste, bool sp01 = false) {
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        const auto& package = lk.packages()[i]->name();
        if (!sp01 && package != "TdGame" && package != "Tutorial_p") continue;
        for (auto* obj : lk.package_exports(i)) {
            if (!obj || !obj->cls || (obj->flags & RF_ClassDefaultObject)) continue;
            if (obj->cls->name == names().make("SkeletalMesh")) {
                if (obj->name == names().make("SK_UpperBody")) faith.parts[0].object = obj;
                if (obj->name == names().make("SK_LowerBody")) faith.parts[1].object = obj;
                if (obj->name == names().make("SK_Celeste")) celeste.parts[0].object = obj;
            }
            if (obj->cls->name != names().make("TdAnimSet")) continue;
            const auto name = NameTable::lower(names().str(obj->name));
            // PreviewSkelMeshName points the SP00 Character1p set at the
            // upper body. The similarly named *_Faith set is third person.
            if (name.rfind("as_c1p_", 0) == 0 || name == "as_bf_sp00_celeste_character1p" ||
                name == "as_cs_sp03_intro_faith1p") faith.sets.push_back(obj);
            if (name.rfind("as_ai_celeste_unarmed", 0) == 0 ||
                (sp01 && name == "as_cs_sp01_baghandoff_celeste")) celeste.sets.push_back(obj);
        }
    }
}

Object* object_property(Object* obj, const char* name) {
    if (!obj || !obj->cls || !obj->props) return nullptr;
    Property* p = obj->cls->find_prop(names().make(name));
    if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class))
        return nullptr;
    Object* out = nullptr;
    std::memcpy(&out, obj->props + p->offset, sizeof out);
    return out;
}

std::string string_property(Object* obj, const char* name) {
    if (!obj || !obj->cls || !obj->props) return {};
    Property* p = obj->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Str) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(obj->props + p->offset));
}

bool exported_asset(Object* obj) {
    return obj && obj->package && obj->export_index >= 0;
}

// Names have no case: the sniper template says SK_TKY_Cop_Swat_Sniper, its package SK_TKY_Cop_SWAT_Sniper.
Object* export_by_path(Linker& lk, const std::string& path) {
    if (path.empty()) return nullptr;
    const auto wanted = NameTable::lower(path);
    for (Object* obj : lk.objects())
        if (exported_asset(obj) && NameTable::lower(obj->path()) == wanted) return obj;
    return nullptr;
}

Object* asset_property(Linker& lk, Object* obj, const char* name) {
    if (Object* direct = object_property(obj, name)) {
        const std::string path = direct->path();
        if (Object* resolved = export_by_path(lk, path)) return resolved;
        return direct;
    }
    return export_by_path(lk, string_property(obj, name));
}

struct Sp01FactoryAssets {
    Object* patrol_body = nullptr;
    Object* patrol_head2 = nullptr;
    Object* patrol_head4 = nullptr;
    Object* patrol_head5 = nullptr;
    Object* swat_body = nullptr;
    Object* helicopter = nullptr;
    Object* patrol_set = nullptr;
    Object* swat_set = nullptr;
    int patrol_head2_count = 0;
    int patrol_head4_count = 0;
    int patrol_head5_count = 0;
    int swat_count = 0;
    int helicopter_count = 0;
    int unexpected = 0;
};

Class* class_value(Object* obj) {
    return obj && obj->kind == ObjKind::Class ? static_cast<Class*>(obj) : nullptr;
}

Object* template_asset(Linker& lk, Class* tmpl, const char* name) {
    return tmpl && tmpl->cdo ? asset_property(lk, tmpl->cdo, name) : nullptr;
}

Object* canonical_export(Linker& lk, Object* obj) {
    if (!obj || exported_asset(obj)) return obj;
    const std::string path = obj->path();
    for (Object* candidate : lk.objects())
        if (candidate != obj && exported_asset(candidate) && candidate->path() == path)
            return candidate;
    return obj;
}

void record_patrol(Sp01FactoryAssets& out, Linker& lk, Class* tmpl, int head) {
    Object* mesh = template_asset(lk, tmpl, "SkeletalMesh");
    Object* additional = template_asset(lk, tmpl, "AdditionalSkeletalMesh");
    Object* sets = template_asset(lk, tmpl, "AnimationSets");
    if (!out.patrol_body) out.patrol_body = mesh;
    if (!out.patrol_set) out.patrol_set = sets;
    Object** slot = head == 2 ? &out.patrol_head2 : head == 4 ? &out.patrol_head4 : &out.patrol_head5;
    if (!*slot) *slot = additional;
    int* count = head == 2 ? &out.patrol_head2_count : head == 4 ? &out.patrol_head4_count : &out.patrol_head5_count;
    ++*count;
    if (mesh != out.patrol_body || additional != *slot || sets != out.patrol_set) ++out.unexpected;
}

Sp01FactoryAssets inspect_sp01_factories(Linker& lk) {
    Sp01FactoryAssets out;
    auto* bot_factory = lk.find_class("TdGame.SeqAct_TdActorFactory");
    auto* helicopter_factory = lk.find_class("TdGame.TdActorFactoryHelicopter");
    if (!bot_factory || !helicopter_factory) throw std::runtime_error("SP01 factory classes are not linked");
    for (Object* obj : lk.objects()) {
        if (!obj || !obj->package || obj->export_index < 0) continue;
        if (obj->package->name() == "Edge_Pt2_Spt" && obj->is_a(bot_factory)) {
            Class* tmpl = class_value(object_property(obj, "BotTemplate"));
            if (tmpl)
                if (Class* canonical = lk.find_class(tmpl->path())) tmpl = canonical;
            const std::string path = tmpl ? tmpl->path() : std::string();
            if (path == "TdGame.AITemplate_PatrolCop") record_patrol(out, lk, tmpl, 2);
            else if (path == "TdGame.AITemplate_PatrolCop2") record_patrol(out, lk, tmpl, 4);
            else if (path == "TdGame.AITemplate_PatrolCop3") record_patrol(out, lk, tmpl, 5);
            else if (path == "TdGame.AITemplate_Assault") {
                Object* mesh = template_asset(lk, tmpl, "SkeletalMesh");
                Object* sets = template_asset(lk, tmpl, "AnimationSets");
                if (!out.swat_body) out.swat_body = mesh;
                if (!out.swat_set) out.swat_set = sets;
                ++out.swat_count;
                if (mesh != out.swat_body || sets != out.swat_set) ++out.unexpected;
            } else {
                ++out.unexpected;
            }
        }
        if (obj->package->name() == "Edge_Pt2_Spt" && obj->is_a(helicopter_factory)) {
            Object* mesh = asset_property(lk, obj, "HelicopterSkeletalMesh");
            if (!out.helicopter) out.helicopter = mesh;
            ++out.helicopter_count;
            if (mesh != out.helicopter) ++out.unexpected;
        }
    }
    if (out.patrol_head2_count != 10 || out.patrol_head4_count != 6 || out.patrol_head5_count != 4 ||
        out.swat_count != 1 || out.helicopter_count != 1 || out.unexpected)
        throw std::runtime_error("unexpected SP01 factory template census");
    out.patrol_body = canonical_export(lk, out.patrol_body);
    out.patrol_head2 = canonical_export(lk, out.patrol_head2);
    out.patrol_head4 = canonical_export(lk, out.patrol_head4);
    out.patrol_head5 = canonical_export(lk, out.patrol_head5);
    out.swat_body = canonical_export(lk, out.swat_body);
    out.helicopter = canonical_export(lk, out.helicopter);
    out.patrol_set = canonical_export(lk, out.patrol_set);
    out.swat_set = canonical_export(lk, out.swat_set);
    const std::pair<const char*, Object*> refs[] = {
        {"patrol_body", out.patrol_body}, {"patrol_head2", out.patrol_head2},
        {"patrol_head4", out.patrol_head4}, {"patrol_head5", out.patrol_head5},
        {"swat_body", out.swat_body}, {"helicopter", out.helicopter},
        {"patrol_set", out.patrol_set}, {"swat_set", out.swat_set},
    };
    for (const auto& [label, obj] : refs) {
        if (!obj) throw std::runtime_error(std::string("SP01 factory reference missing: ") + label);
        if (!exported_asset(obj))
            throw std::runtime_error(std::string("SP01 factory reference is not an export: ") + label +
                                     " path=" + obj->path() +
                                     " package=" + (obj->package ? obj->package->name() : std::string("none")) +
                                     " export_index=" + std::to_string(obj->export_index));
    }
    return out;
}

constexpr float kBindPosTol = 1e-3f;
constexpr float kBindRotTol = 1e-5f;

bool finite_xform(const BoneXform& x) {
    return std::isfinite(x.pos.x) && std::isfinite(x.pos.y) && std::isfinite(x.pos.z) &&
           std::isfinite(x.rot.x) && std::isfinite(x.rot.y) && std::isfinite(x.rot.z) &&
           std::isfinite(x.rot.w);
}

bool same_skeleton(const SkelMesh& body, const SkelMesh& part, std::string* report) {
    if (part.bones.size() != body.bones.size()) {
        *report = "skeleton mismatch: part has " + std::to_string(part.bones.size()) +
                  " bones, body " + std::to_string(body.bones.size());
        return false;
    }
    for (size_t i = 0; i < part.bones.size(); ++i) {
        const SkelBone& a = body.bones[i];
        const SkelBone& b = part.bones[i];
        const std::string at = "skeleton mismatch at bone " + std::to_string(i) + ": ";
        if (a.name != b.name || a.parent != b.parent || !finite_xform(a.ref) || !finite_xform(b.ref)) {
            *report = at + b.name;
            return false;
        }
        const float dx = a.ref.pos.x - b.ref.pos.x, dy = a.ref.pos.y - b.ref.pos.y,
                    dz = a.ref.pos.z - b.ref.pos.z;
        const float dp = std::sqrt(dx * dx + dy * dy + dz * dz);
        const float dq = std::fabs(a.ref.rot.x * b.ref.rot.x + a.ref.rot.y * b.ref.rot.y +
                                   a.ref.rot.z * b.ref.rot.z + a.ref.rot.w * b.ref.rot.w);
        if (!(dp <= kBindPosTol) || !(dq >= 1.0f - kBindRotTol)) {
            *report = at + b.name + " bind differs";
            return false;
        }
    }
    return true;
}

void merge_part(SkelMesh* body, const SkelMesh& part) {
    std::string error;
    if (!same_skeleton(*body, part, &error)) throw std::runtime_error(error);
    const size_t base_vertex = body->vertices.size();
    if (base_vertex + part.vertices.size() > 0xFFFF)
        throw std::runtime_error("merged vertex count exceeds 16-bit indices");
    for (const SkelVertex& v : part.vertices) body->vertices.push_back(v);
    const uint32_t base_index = uint32_t(body->indices.size());
    for (uint16_t i : part.indices) body->indices.push_back(uint16_t(size_t(i) + base_vertex));
    std::map<int32_t, int32_t> material_slot;
    for (SkelSection s : part.sections) {
        s.first_index += base_index;
        if (s.material_index >= 0 && size_t(s.material_index) < part.materials.size()) {
            auto [slot, fresh] = material_slot.emplace(s.material_index, int32_t(body->materials.size()));
            if (fresh) body->materials.push_back(part.materials[size_t(s.material_index)]);
            s.material_index = slot->second;
            s.material = body->materials[size_t(slot->second)];
        } else {
            s.material_index = -1;
            s.material = nullptr;
        }
        body->sections.push_back(s);
    }
    const Vec3 o = body->bounds_origin, e = body->bounds_extent;
    float lo[3] = {o.x - e.x, o.y - e.y, o.z - e.z};
    float hi[3] = {o.x + e.x, o.y + e.y, o.z + e.z};
    for (size_t i = base_vertex; i < body->vertices.size(); ++i) {
        const Vec3& p = body->vertices[i].pos;
        const float c[3] = {p.x, p.y, p.z};
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], c[k]);
            hi[k] = std::max(hi[k], c[k]);
        }
    }
    body->bounds_origin = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.5f * (lo[2] + hi[2])};
    body->bounds_extent = {0.5f * (hi[0] - lo[0]), 0.5f * (hi[1] - lo[1]), 0.5f * (hi[2] - lo[2])};
}

// The upper/lower body share one VAN1 only if bone indices mean exactly the
// same thing on both meshes. A matching bone count alone is insufficient.
void check_skeleton(const SkelMesh& a, const SkelMesh& b) {
    if (a.bones.size() != b.bones.size()) throw std::runtime_error("different skeleton sizes");
    for (size_t i = 0; i < a.bones.size(); ++i) {
        const auto& x = a.bones[i];
        const auto& y = b.bones[i];
        if (x.name != y.name || x.parent != y.parent ||
            x.ref.pos.x != y.ref.pos.x || x.ref.pos.y != y.ref.pos.y || x.ref.pos.z != y.ref.pos.z ||
            x.ref.rot.x != y.ref.rot.x || x.ref.rot.y != y.ref.rot.y ||
            x.ref.rot.z != y.ref.rot.z || x.ref.rot.w != y.ref.rot.w)
            throw std::runtime_error("incompatible bind pose: " + x.name);
    }
}

Object* find_export_path(Linker&, const std::string&, const std::string&);

struct Cook {
    Linker& lk;
    fs::path dst;
    TextureCacheSet owners;
    std::set<std::string> textures;
    std::ostringstream report;
    std::ofstream manifest;
    size_t mesh_bytes = 0, anim_bytes = 0, texture_bytes = 0, meshes = 0, clips = 0;
    size_t sp01_enemy_mesh_bytes = 0, sp01_enemy_texture_bytes = 0;
    int texture_cap = 512;
    int active_texture_cap = 512;
    bool allow_missing_diffuse = false;
    bool lighter_levels = false;  // only the story characters choose a level
    bool loi_light = false;       // only a weapon turns red
    bool graph_glass = false;     // the men and shields of --bots
    std::string title;
    float max_delta = 0, max_quantization = 0, max_vertex_error = 0;

    Cook(Linker& linker, const fs::path& pc, const fs::path& output, int cap = 512,
         std::string title_text = "SP00 GOG 41238 v536/43 LOD0 (host)", bool write_manifest = true)
        : lk(linker), dst(output), owners(pc.string(), TexturePlatform::GogPC), texture_cap(cap),
          active_texture_cap(cap), title(std::move(title_text)) {
        for (const auto& file : fs::recursive_directory_iterator(pc)) {
            if (file.is_regular_file() && NameTable::lower(file.path().extension().string()) == ".upk")
                owners.add_pc_owner(file.path().stem().string(), file.path().string());
        }
        fs::create_directories(dst);
        if (write_manifest) {
            manifest.exceptions(std::ios::badbit | std::ios::failbit);
            manifest.open(dst / "clips.tsv");
            manifest << "actor\tset\tsequence\tfile\tframes\tseconds\ttracks\tbytes\n";
        }
        report << title << '\n';
    }

    MeCubeImage cube_image(const std::string& path) {
        auto* cube = find_export_path(lk, path, "TdGame");
        if (!cube) throw std::runtime_error("missing cube " + path);
        MeCubeImage result;
        const char* attrs[] = {"FacePosX","FaceNegX","FacePosY","FaceNegY","FacePosZ","FaceNegZ"};
        for (size_t i = 0; i < 6; ++i) {
            Object* tex = apt::property(cube, attrs[i]).object();
            TextureData data;
            std::string why;
            std::vector<uint8_t> pixels;
            if (!tex || !load_texture(tex, owners, 0, &data, &why) || data.mips.empty() ||
                !decode_texture_mip(data.mips.front(), data.format, &pixels, &why))
                throw std::runtime_error(path + "." + attrs[i] + ": " + why);
            auto& face = result.faces[i];
            face.side = data.mips.front().width;
            if (face.side <= 0 || data.mips.front().height != face.side)
                throw std::runtime_error("non-square cube face");
            face.pixels.resize(size_t(face.side) * face.side);
            for (size_t j = 0; j < face.pixels.size(); ++j)
                for (int c = 0; c < 3; ++c) {
                    const float value = pixels[4*j+c] / 255.f;
                    face.pixels[j][c] = data.srgb ? std::pow(value, 2.2f) : value;
                }
            if (!i) report << "    " << path << " side=" << face.side << " sRGB=" << data.srgb << '\n';
        }
        return result;
    }

    MeFlatImage flat_image(Object* texture) {
        TextureData data;
        std::string why;
        std::vector<uint8_t> pixels;
        if (!load_texture(texture, owners, 256, &data, &why) || data.mips.empty() ||
            !decode_texture_mip(data.mips.front(), data.format, &pixels, &why)) throw std::runtime_error(texture->path() + ": " + why);
        MeFlatImage out{data.mips.front().width, data.mips.front().height, {}};
        out.pixels.resize(size_t(out.width) * out.height);
        for (size_t i = 0; i < out.pixels.size(); ++i)
            for (int c = 0; c < 4; ++c) {
                const float value = pixels[4 * i + size_t(c)] / 255.f;
                out.pixels[i][size_t(c)] = data.srgb && c < 3 ? std::pow(value, 2.2f) : value;
            }
        return out;
    }

    // A material without a picture for its diffuse colour: glass, a lens. The mean of what it shows.
    VitaMeshMaterial seen_material(Object* obj, bool two_sided) {
        std::map<Object*, MeCubeImage> cubes;
        std::map<Object*, MeFlatImage> flats;
        MeViewMaterial graph;
        graph.cube = [&](Object* o) {
            auto& image = cubes[o];
            if (!image.faces[0].side) image = cube_image(o->path());
            return &image;
        };
        graph.flat = [&](Object* o) {
            auto* texture = canonical_export(lk, o);
            auto& image = flats[texture];
            if (!image.width) image = flat_image(texture);
            return &image;
        };
        graph.read(obj);
        const std::string id = "seen-" + NameTable::lower(obj->path());
        if (textures.insert(id).second) {
            const auto made = graph.picture(id);
            made_texture(id, made);
            report << "  " << obj->path() << " -> its graph, " << made.width << 'x' << made.height << " " << id << ".vtex\n";
        }
        return {obj->path(), id, two_sided, false, graph.translucent()};
    }

    // A picture that the cook computes from a material graph.
    void made_texture(const std::string& id, const TextureData& map) {
        const auto path = (dst / (id + ".vtex")).string();
        std::string why;
        TextureData check;
        if (!write_vita_texture(map, path, &why) || !read_vita_texture(path, &check, &why) ||
            map.mips.size() != check.mips.size() || map.mips[0].data != check.mips[0].data)
            throw std::runtime_error(id + ": texture round trip failed: " + why);
        texture_bytes += fs::file_size(path);
    }

    VitaMeshMaterial material(Object* obj) {
        if (!obj) throw std::runtime_error("missing material");
        const auto info = resolve_material(lk, obj);
        if (const auto* glass = me_aircraft_glass(obj->path())) {
            const std::string id = glass->texture;
            if (textures.insert(id).second) {
                const auto outdoors = cube_image("M_GenericCubemaps.Outdoors.CM_GenericOutdoors");
                const auto highlights = cube_image("M_GenericCubemaps.Materials.CM_GenericHighlights_01");
                made_texture(id, me_glass_map(*glass, outdoors, highlights));
            }
            return {obj->path(), id, false, false, true, vita::kMeAircraftGlass};
        }
        // The only picture of a glass can be a part of its light, not its colour.
        if (graph_glass && info.blend == MaterialBlend::Translucent && apt::is_a(obj, "Material") &&
            !apt::property(obj, "DiffuseColor").field("Expression").object()) return seen_material(obj, info.two_sided);
        auto* tex = info.texture;
        if (!tex || !tex->package || tex->export_index < 0) {
            if (!allow_missing_diffuse) return seen_material(obj, info.two_sided);
            report << "  " << obj->path() << " -> untextured (" << info.rule << ")\n";
            return {obj->path(), {}, info.two_sided, info.blend == MaterialBlend::Masked,
                    info.blend == MaterialBlend::Translucent};
        }
        // The rotor's direction comes from its authored coordinate node.
        // Pin these two effects to their graph, not to a material slot.
        const bool pan = obj->path() == "VH_Helicopter_01.M_Helicopter_RotorBlur_2";
        const bool spin = obj->path() == "VH_Helicopter_01.M_Helicopter_RotorBlur" ||
                          obj->path() == "SWAT_Blackhawk.Materials.M_UH_60_RotorBlur";
        uint32_t flags = pan ? vita::kMeRotorPan : spin ? vita::kMeRotorSpin : 0u;
        Object* mask = nullptr;
        if (pan || spin) {
            auto* sample = apt::property(obj, "Opacity").field("Expression").object();
            auto* uv = apt::property(sample, "Coordinates").field("Expression").object();
            mask = apt::property(sample, "Texture").object();
            if (!mask || !apt::is_a(uv, pan ? "MaterialExpressionPanner" : "MaterialExpressionRotator"))
                throw std::runtime_error(obj->path() + ": unsupported rotor coordinates or opacity");
            if (spin) {
                const auto speed = apt::property(uv, "Speed").as<float>(PropKind::Float);
                if (speed == 2.f) flags |= vita::kMeRotorSpeedTwo;
                else if (speed != 3.f) throw std::runtime_error(obj->path() + ": unsupported rotor speed");
            }
        }
        const auto id = asset_id(tex) + (pan || spin ? "-blur" : "");
        report << "  " << obj->path() << " -> " << tex->path() << " " << id << ".vtex\n";
        if (textures.insert(id).second) {
            const auto path = (dst / (id + ".vtex")).string();
            TextureData data, check;
            std::string error;
            if (!load_texture(tex, owners, active_texture_cap, &data, &error))
                throw std::runtime_error(tex->path() + ": " + error);
            if (mask) {
                TextureData alpha;
                if (!load_texture(mask, owners, active_texture_cap, &alpha, &error))
                    throw std::runtime_error(mask->path() + ": " + error);
                report << "    continuous opacity " << mask->path() << " R sRGB=" << alpha.srgb << '\n';
                me_rotor_coverage(data, alpha, pan);
            }
            if (!write_vita_texture(data, path, &error) || !read_vita_texture(path, &check, &error))
                throw std::runtime_error(tex->path() + ": " + error);
            if (check.format != data.format || check.mips.empty() || check.mips.size() != data.mips.size())
                throw std::runtime_error("bad texture round trip: " + path);
            for (size_t i = 0; i < check.mips.size(); ++i)
                if (check.mips[i].data != data.mips[i].data)
                    throw std::runtime_error("mip mismatch: " + path);
            texture_bytes += fs::file_size(path);
        }
        const auto tint = me_loi_tint(info);
        if (tint.on && !flags) {
            flags = vita::kMeLoiTint;
            for (int k = 0; k < 3; ++k) flags |= uint32_t(std::clamp(tint.colour[k], 0.f, 1.f) * 255.f + .5f) << (8 + 8 * k);
            report << "    LOI tint " << tint.colour[0] << ',' << tint.colour[1] << ',' << tint.colour[2] << '\n';
        }
        return {obj->path(), id, info.two_sided, info.blend == MaterialBlend::Masked,
                info.blend == MaterialBlend::Translucent, flags};
    }

    // RefShaderCache 615960a7... (GPU skin, no light map). Keep the
    // normal, specular mask and the six faces, in D3D cube order. Only
    // the original master has this permutation, not its white replacement.
    void reflective_paint(const SkelMesh& source, std::vector<VitaMeshMaterial>& table) {
        if (table.size() != 1 || table[0].name != "P_Pipes.Valve_01.M_Valve_01_SK") return;
        auto* obj = source.materials.front();
        const auto info = resolve_material(lk,obj);
        auto pin = [](Object* node, const char* field) {
            return apt::property(node,field).field("Expression").object();
        };
        auto* mix = pin(obj,"DiffuseColor");
        auto* base = pin(mix,"A");
        auto* reflection = pin(base,"B");
        auto* cube = apt::property(pin(reflection,"A"),"Texture").object();
        auto* spec = apt::property(pin(pin(reflection,"B"),"B"),"Texture").object();
        auto* normal = apt::property(pin(obj,"Normal"),"Texture").object();
        if (!info.has_loi_color || !info.has_loi_strength || !cube || !normal || !spec ||
            apt::property(pin(base,"A"),"Texture").object() != info.texture ||
            pin(pin(obj,"EmissiveColor"),"A") != pin(mix,"Alpha"))
            throw std::runtime_error(obj->path() + ": unexpected reflective paint inputs");
        uint32_t flags = vita::kMeLoiTint;
        for (int k = 0; k < 3; ++k) {
            const float channel = 255 * info.loi_color[k];
            if (!(channel >= 0 && channel <= 255 && channel == std::round(channel)))
                throw std::runtime_error(obj->path() + ": paint channel does not fit");
            flags |= uint32_t(channel) << (8 + 8*k);
        }
        table[0].surface_flags = flags;
        table[0].tangent_space = true;
        const auto add = [&](Object* tex, bool srgb) {
            TextureData data;
            std::string why;
            if (!tex || !load_texture(tex,owners,active_texture_cap,&data,&why) ||
                data.srgb != srgb || data.mips.empty()) throw std::runtime_error(obj->path()+": bad paint texture "+why);
            const auto id = asset_id(tex);
            if (textures.insert(id).second) made_texture(id,data);
            table.push_back({tex->path(),id});
            report << "    paint " << table.size()-1 << " " << id << " " << tex->path() << " sRGB=" << data.srgb << '\n';
        };
        add(normal,false);
        add(spec,true);
        for (const char* face : {"FacePosX","FaceNegX","FacePosY","FaceNegY","FacePosZ","FaceNegZ"})
            add(apt::property(cube,face).object(),true);
    }

    // A row for the second light of a material, for the guards and the first person body.
    void second_rows(const std::vector<Object*>& materials, std::vector<VitaMeshMaterial>& table) {
        std::set<Object*> done;
        for (auto* obj : materials) {
            if (!obj || !done.insert(obj).second) continue;
            const auto light = me_second_light(obj);
            if (!(light.share > 0)) continue;
            const uint32_t flags = vita::second_light_flags(light);
            if (!flags) throw std::runtime_error(obj->path() + ": the second light does not fit in its row");
            table.push_back({obj->path(), "", false, false, false, flags});
            report << "  " << obj->path() << " second light: edge " << light.edge << " share " << light.share << " down " << light.down
                   << " up " << light.up << '\n';
        }
    }

    // The row with the light that LOI_Strength adds to a material, for the materials that have it.
    void loi_rows(const std::vector<Object*>& materials, std::vector<VitaMeshMaterial>& table) {
        std::set<Object*> done;
        for (auto* obj : materials) {
            if (!obj || !done.insert(obj).second) continue;
            const auto glow = me_loi_glow(resolve_material(lk, obj));
            if (!glow.texture) {
                report << "  " << obj->path() << " has no LOI light\n";
                continue;
            }
            uint32_t flags = vita::kMeLoiGlow;
            for (int k = 0; k < 3; ++k) {
                const float eighths = glow.colour[k] * 8.f;
                if (!(eighths >= 0.f && eighths <= 255.f && eighths == std::floor(eighths)))
                    throw std::runtime_error(obj->path() + ": the LOI light does not fit in its row");
                flags |= uint32_t(eighths) << (8 + 8 * k);
            }
            const auto id = asset_id(glow.texture) + "-loi";
            if (textures.insert(id).second) {
                const auto path = (dst / (id + ".vtex")).string();
                TextureData data, check;
                std::string error;
                // A sign for a second, on a small thing: half the size of its paint.
                if (!load_texture(glow.texture, owners, active_texture_cap / 2, &data, &error) ||
                    !write_vita_texture(data, path, &error) || !read_vita_texture(path, &check, &error) ||
                    check.mips.size() != data.mips.size() || check.mips.at(0).data != data.mips.at(0).data)
                    throw std::runtime_error(glow.texture->path() + ": " + error);
                texture_bytes += fs::file_size(path);
                report << "  LOI light " << id << ".vtex " << data.mips[0].width << 'x' << data.mips[0].height
                       << " sRGB=" << data.srgb << " bytes=" << fs::file_size(path) << '\n';
            }
            table.push_back({obj->path(), id, false, false, false, flags});
        }
    }

    // VSK stores one diffuse pair per vertex. Resolve it in the source
    // vertex buffer, before any attachments with different layouts merge.
    void bake_coordinates(SkelMesh& mesh) {
        std::vector<int> assigned(mesh.vertices.size(), -1);
        std::vector<MaterialCoordinates> coordinates(mesh.materials.size());
        std::vector<uint8_t> window(mesh.materials.size(), 0);
        for (size_t i = 0; i < mesh.materials.size(); ++i) {
            if (!mesh.materials[i]) continue;
            window[i] = me_aircraft_glass(mesh.materials[i]->path()) != nullptr;
            const auto info = resolve_material(lk, mesh.materials[i]);
            if (info.texture) coordinates[i] = info.coordinates_for_mesh(mesh.num_uv_sets);
        }
        for (const auto& section : mesh.sections) {
            const auto& c = coordinates.at(section.material_index);
            const bool glass = window[section.material_index];
            if (uint32_t(c.channel) >= mesh.num_uv_sets)
                throw std::runtime_error(mesh.name + ": invalid diffuse coordinate");
            if (c.channel || c.u != 1.f || c.v != 1.f)
                report << "  " << mesh.name << " section " << section.material_index
                       << " UV" << c.channel << " scale " << c.u << "," << c.v << '\n';
            for (uint32_t i = 0; i < section.index_count; ++i) {
                const size_t j = mesh.indices[section.first_index + i];
                if (assigned[j] >= 0) {
                    const auto& prev = coordinates[assigned[j]];
                    if (glass != window[assigned[j]] ||
                        prev.channel != c.channel || prev.u != c.u || prev.v != c.v)
                        throw std::runtime_error(mesh.name + ": shared vertex needs two UV pairs");
                    continue;
                }
                assigned[j] = section.material_index;
                auto& v = mesh.vertices[j];
                if (glass) {
                    // This section is rigidly skinned. No diffuse sampler
                    // reads UV0, so it can carry the real tangent instead.
                    if (v.weight[0] != 255 || v.bone[0] != mesh.vertices[mesh.indices[section.first_index]].bone[0])
                        throw std::runtime_error("aircraft glass needs a single bone");
                    const auto t = me_oct_encode(v.tangent);
                    v.u = t[0];
                    v.v = t[1];
                    continue;
                }
                if (c.channel) {
                    const auto& uv = mesh.extra_uvs.at(j * (mesh.num_uv_sets - 1) + c.channel - 1);
                    v.u = uv[0];
                    v.v = uv[1];
                }
                v.u *= c.u;
                v.v *= c.v;
                if (!std::isfinite(v.u) || !std::isfinite(v.v))
                    throw std::runtime_error(mesh.name + ": invalid UV");
            }
        }
    }

    // The sections of a lighter level name their material through a table.
    static void map_materials(Object* object, uint32_t level, SkelMesh& mesh) {
        const auto map = apt::property(object, "LODInfo").element(int(level)).field("LODMaterialMap");
        if (!map.array().num) return;
        for (auto& section : mesh.sections) {
            section.material_index = map.element(section.material_index).as<int32_t>(PropKind::Int, -1);
            if (section.material_index < 0 || size_t(section.material_index) >= mesh.materials.size())
                throw std::runtime_error(object->path() + ": bad material of a level");
            section.material = mesh.materials[size_t(section.material_index)];
        }
    }

    // The geometry of one level with its attachments merged. An attachment is
    // drawn at the level of its body (PC 0x00d1db79), or at its own last one.
    SkelMesh geometry(const Part& part, Object* component, uint32_t level) {
        std::string error;
        auto load = [&](Object* object, SkelMesh& out) {
            if (!load_skeletal_mesh(lk, object, &out, &error)) return false;
            const uint32_t own = std::min(level, out.levels - 1);
            if (!own) return true;
            if (!load_skeletal_mesh(lk, object, &out, &error, SkelPlatform::Xenon, own)) return false;
            map_materials(object, own, out);
            return true;
        };
        SkelMesh source;
        if (!part.object) throw std::runtime_error(part.file + ": missing skeletal mesh object");
        if (!load(part.object, source)) throw std::runtime_error(part.file + ": " + error);
        // The proxy replaces only non-null component slots. Resolve before
        // choosing UV sets as well as before writing the material table.
        const auto overrides = apt::property(component, "Materials");
        for (size_t i = 0; i < source.materials.size(); ++i)
            if (auto* material = overrides.element(int(i)).object()) source.materials[i] = material;
        bake_coordinates(source);
        for (Object* attachment_object : part.attachments) {
            if (!attachment_object) throw std::runtime_error(part.file + ": missing attachment mesh object");
            SkelMesh attachment;
            if (!load(attachment_object, attachment))
                throw std::runtime_error(part.file + " attachment " + attachment_object->path() + ": " + error);
            bake_coordinates(attachment);
            bool same_frame = attachment.rot_origin[0] == source.rot_origin[0] &&
                              attachment.rot_origin[1] == source.rot_origin[1] &&
                              attachment.rot_origin[2] == source.rot_origin[2] &&
                              attachment.mesh_origin.x == source.mesh_origin.x &&
                              attachment.mesh_origin.y == source.mesh_origin.y &&
                              attachment.mesh_origin.z == source.mesh_origin.z;
            if (!same_frame)
                throw std::runtime_error(part.file + " attachment frame mismatch: " + attachment_object->path());
            const size_t before_vertices = source.vertices.size();
            merge_part(&source, attachment);
            report << "  merged attachment " << attachment_object->path() << " vertices="
                   << attachment.vertices.size() << " triangles=" << attachment.indices.size() / 3
                   << " merged_vertices=" << source.vertices.size() - before_vertices << '\n';
        }
        return source;
    }

    void write(const SkelMesh& source, const Object* object, Object* default_material, const std::string& file,
               const VitaMeshLevel& level, vita::AliceMesh& runtime) {
        std::string error;
        std::vector<VitaMeshMaterial> table;
        // The PC skeletal proxy substitutes Engine.DefaultMaterial in an
        // empty slot. Keep both the slot and the triangles that use it.
        for (auto* obj : source.materials)
            table.push_back(material(obj ? obj : default_material));
        reflective_paint(source, table);
        if (loi_light) loi_rows(source.materials, table);
        second_rows(source.materials, table);
        const auto path = (dst / file).string();
        if (!write_vita_mesh(source, table, path, &error, level) ||
            !vita::load_alice_mesh(path, &runtime, &error, vita::BindNormals::Authored)) throw std::runtime_error(error);
        if (runtime.bones.size() != source.bones.size() || runtime.indices != source.indices ||
            runtime.skin_stream.size() != source.vertices.size() || runtime.sections.size() != source.sections.size() ||
            runtime.level != level.level || runtime.levels != level.levels || runtime.rule.factor != level.factor)
            throw std::runtime_error("bad mesh round trip: " + path);
        for (size_t i = 0; i < source.vertices.size(); ++i) {
            const auto& a = source.vertices[i].normal;
            const auto& b = runtime.vertices[i].normal;
            if (std::abs(a.x-b.x) > .004f || std::abs(a.y-b.y) > .004f || std::abs(a.z-b.z) > .004f)
                throw std::runtime_error(file + ": normal mismatch at vertex " + std::to_string(i));
        }
        mesh_bytes += runtime.file_bytes;
        report << file << " source=" << object->path() << " bones=" << source.bones.size() << " vertices=" << source.vertices.size()
               << " triangles=" << source.indices.size()/3 << " sections=" << source.sections.size()
               << " bytes=" << runtime.file_bytes;
        if (level.level) report << " level=" << level.level << " below=" << level.factor << " hysteresis=" << level.hysteresis;
        report << '\n';
    }

    // Take vertices away until `most` are left. Each part keeps its share of the triangles.
    // False, and the mesh as it was, when that would leave too little of it.
    bool lighten(SkelMesh& mesh, size_t most) {
        const size_t from = mesh.vertices.size();
        // Vertices that differ by a small crease of the light only become one, else each of them would keep its triangles.
        std::map<std::array<float, 5>, std::vector<uint16_t>> places;
        std::vector<uint16_t> one(from);
        for (size_t i = 0; i < from; ++i) {
            const auto& v = mesh.vertices[i];
            auto& group = places[{v.pos.x, v.pos.y, v.pos.z, v.u, v.v}];
            const auto found = std::find_if(group.begin(), group.end(), [&](uint16_t j) {
                const auto& w = mesh.vertices[j];
                return v.normal.x * w.normal.x + v.normal.y * w.normal.y + v.normal.z * w.normal.z > .5f &&
                       std::equal(v.bone, v.bone + 4, w.bone) && std::equal(v.weight, v.weight + 4, w.weight);
            });
            one[i] = found == group.end() ? uint16_t(i) : *found;
            if (found == group.end()) group.push_back(uint16_t(i));
        }
        const auto authored = mesh.indices;
        for (auto& index : mesh.indices) index = one[index];
        const auto indices = mesh.indices;
        const auto sections = mesh.sections;
        for (float share = float(most) / float(from); mesh.vertices.size() > most; share *= .9f) {
            if (share < .05f) {
                mesh.indices = authored;
                mesh.sections = sections;
                return false;
            }
            std::vector<uint32_t> kept;
            mesh.sections = sections;
            for (auto& section : mesh.sections) {
                const std::vector<uint32_t> all(indices.begin() + section.first_index,
                                                indices.begin() + section.first_index + section.index_count);
                std::vector<uint32_t> part(all.size());
                part.resize(meshopt_simplify(part.data(), all.data(), all.size(), &mesh_positions(mesh)[0].x,
                                             from, sizeof(Vec3), std::max<size_t>(size_t(float(all.size()) * share) / 3 * 3, 12), 1.f));
                section.first_index = uint32_t(kept.size());
                section.index_count = uint32_t(part.size());
                kept.insert(kept.end(), part.begin(), part.end());
            }
            std::set<uint32_t> used(kept.begin(), kept.end());
            if (used.size() > most) continue;
            std::map<uint32_t, uint16_t> place;
            std::vector<SkelVertex> vertices;
            for (const uint32_t v : used) {
                place[v] = uint16_t(vertices.size());
                vertices.push_back(mesh.vertices[v]);
            }
            mesh.vertices = std::move(vertices);
            mesh.extra_uvs.clear();  // bake_coordinates has used them
            mesh.indices.clear();
            for (const uint32_t v : kept) mesh.indices.push_back(place[v]);
        }
        report << "  " << mesh.name << " lighter: " << from << " to " << mesh.vertices.size() << " vertices, "
               << indices.size() / 3 << " to " << mesh.indices.size() / 3 << " triangles\n";
        return true;
    }
    static std::vector<Vec3> mesh_positions(const SkelMesh& mesh) {
        std::vector<Vec3> out;
        for (const auto& v : mesh.vertices) out.push_back(v.pos);
        return out;
    }

    // False, and nothing is written, when it does not fit in `most_vertices`.
    bool mesh(Part& part, Object* default_material = nullptr, Object* component = nullptr, size_t most_vertices = 0) {
        part.source = geometry(part, component, 0);
        if (most_vertices && part.source.vertices.size() > most_vertices) {
            if (!lighten(part.source, most_vertices)) return false;
            part.source.levels = 1;  // the levels of the package are larger than this one
        }
        const uint32_t count = lighter_levels ? part.source.levels : 1;
        write(part.source, part.object, default_material, part.file, {0, uint16_t(count > 1 ? count : 0)}, part.runtime);
        ++meshes;
        // The lighter meshes that the package ships for a distant character.
        const auto info = apt::property(part.object, "LODInfo");
        for (uint32_t level = 1; level < count; ++level) {
            const auto rule = info.element(int(level));
            const auto factor = rule.field("DisplayFactor"), hysteresis = rule.field("LODHysteresis");
            if (!factor.data || !hysteresis.data) throw std::runtime_error(part.object->path() + ": a level without LODInfo");
            const auto light = geometry(part, component, level);
            check_skeleton(part.source, light);
            vita::AliceMesh runtime;
            write(light, part.object, default_material, vita::alice_level_file(part.file, int(level)),
                  {uint16_t(level), uint16_t(count), factor.as<float>(PropKind::Float), hysteresis.as<float>(PropKind::Float)}, runtime);
        }
        return true;
    }

    static std::string weapon_file(Object* asset) { return "weapon-" + asset_id(asset) + ".vsk"; }

    // By the path, not by the export: every zone can carry its own copy of one body.
    static std::string body_file(Object* body, Object* head) {
        auto name = "body-" + lower_path(body) + (head ? "-with-" + lower_path(head) : "");
        std::replace(name.begin(), name.end(), '.', '-');
        return name + ".vsk";
    }
    static std::string lower_path(Object* asset) { return asset ? NameTable::lower(asset->path()) : "-"; }

    // A chapter is cooked one zone at a time. Keep all providers: their
    // material textures can differ even when the mesh has the same path.
    void note_weapon_paths(const std::set<Object*>& written) {
        const auto file = dst / vita::kMeWeaponPaths;
        std::map<std::string, std::string> paths;
        if (fs::exists(file)) {
            std::ifstream in(file);
            if (!in) throw std::runtime_error("cannot read " + file.string());
            for (std::string key, path; in >> key >> path;) paths[key] = path;
        }
        for (auto* mesh : written) paths[weapon_file(mesh)] = lower_path(mesh);
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        for (const auto& [key, path] : paths) out << key << '\t' << path << '\n';
    }

    // The mesh of both views. Several weapons can use a single export.
    void weapon(const sp01::GivenWeapon& gun, std::set<Object*>& seen) {
        for (const bool local : {true, false}) {
            auto* asset = sp01::weapon_class_mesh(lk, gun.weapon, local);
            if (!asset) throw std::runtime_error("no weapon mesh: " + (gun.from ? gun.from->path() + ": " : "") + gun.name);
            if (!seen.insert(asset).second) continue;
            Part part{weapon_file(asset), asset};
            loi_light = true;
            mesh(part);
            loi_light = false;
        }
    }

    template<size_t N>
    void weapons(const char* const (&templates)[N]) {
        std::set<Object*> seen;
        for (const auto* name : templates) {
            std::vector<sp01::GivenWeapon> guns;
            sp01::template_weapons(lk, lk.find_class(name), guns);
            if (guns.empty()) throw std::runtime_error(std::string("missing weapon on ") + name);
            for (const auto& gun : guns) weapon(gun, seen);
        }
        note_weapon_paths(seen);
    }

    void verify_pose(const Actor& actor, const AnimSequence& seq, const std::vector<size_t>& tracks,
                     const vita::AliceAnim& anim) {
        const auto& base = actor.parts.front().runtime;
        std::vector<BoneXform> pose, reference;
        std::vector<Mat4> palette, original;
        std::vector<BoneXform> mapped(tracks.size());
        // Half a VAN1 quantization step per axis, plus float arithmetic.
        // Long SP00 route clips span thousands of units on some helper bones.
        std::vector<float> tolerance(tracks.size());
        for (size_t i = 0; i < tracks.size(); ++i) {
            const auto& keys = seq.tracks[tracks[i]].pos;
            for (auto axis : {&Vec3::x, &Vec3::y, &Vec3::z}) {
                float lo = keys.front().*axis, hi = lo;
                for (const auto& key : keys) {
                    lo = std::min(lo, key.*axis);
                    hi = std::max(hi, key.*axis);
                }
                tolerance[i] += (hi - lo) / (2.f * 65535) + 8 * std::numeric_limits<float>::epsilon() *
                                std::max({1.f, std::abs(lo), std::abs(hi)});
            }
        }
        for (float fraction : {0.f, 0.5f, 1.f}) {
            const float time = fraction * anim.duration;
            vita::alice_pose(base, anim, time, false, false, &pose);
            if (!sample_sequence(seq, time, false, &reference)) throw std::runtime_error(seq.name);
            for (size_t i = 0; i < pose.size(); ++i) {
                const auto& a = pose[i];
                const auto& b = reference.at(tracks[i]);
                mapped[i] = b;
                const float delta = std::abs(a.pos.x - b.pos.x) + std::abs(a.pos.y - b.pos.y) +
                                    std::abs(a.pos.z - b.pos.z);
                const float dot = a.rot.x*b.rot.x + a.rot.y*b.rot.y + a.rot.z*b.rot.z + a.rot.w*b.rot.w;
                if (!(delta <= tolerance[i] && std::abs(dot) > 0.99999f))
                    throw std::runtime_error("VAN1 pose mismatch: " + anim.name + "/" + base.bones[i].name);
                max_quantization = std::max(max_quantization, delta);
            }
            vita::alice_skin_palette(base, pose, Mat4{}, &palette);
            vita::alice_skin_palette(base, mapped, Mat4{}, &original);
            for (const auto& m : palette)
                for (float x : m.m)
                    if (!std::isfinite(x)) throw std::runtime_error("nonfinite matrix: " + anim.name);
            const Vec3 root = pose.front().pos;
            for (const auto& part : actor.parts) {
                for (size_t i = 0; i < part.source.vertices.size(); ++i) {
                    const auto p = skin_vertex_position(part.source.vertices[i], palette);
                    const auto q = vita::skin_position_neon(part.runtime.skin_stream[i], palette);
                    const auto src = skin_vertex_position(part.source.vertices[i], original);
                    if (!(std::abs(p.x - root.x) < actor.verification_radius && std::abs(p.y - root.y) < actor.verification_radius &&
                          std::abs(p.z - root.z) < actor.verification_radius)) throw std::runtime_error("bad bounds: " + anim.name);
                    const float delta = std::abs(p.x - q.x) + std::abs(p.y - q.y) + std::abs(p.z - q.z);
                    if (!(delta < 0.005f)) throw std::runtime_error("skinning mismatch: " + anim.name);
                    max_delta = std::max(max_delta, delta);
                    const float loss = std::abs(src.x - q.x) + std::abs(src.y - q.y) + std::abs(src.z - q.z);
                    if (!(loss < 1.f)) throw std::runtime_error("VAN1 skinning loss: " + anim.name);
                    max_vertex_error = std::max(max_vertex_error, loss);
                }
            }
        }
    }

    void actor(Actor& actor) {
        report << "\n" << actor.name << '\n';
        const auto& skeleton = actor.parts.front().source;
        const size_t vsk = mesh_bytes, vtx = texture_bytes;
        size_t vertices = 0, triangles = 0;
        for (auto& part : actor.parts) {
            mesh(part);
            if (&part != &actor.parts.front()) check_skeleton(skeleton, part.source);
            vertices += part.source.vertices.size();
            triangles += part.source.indices.size() / 3;
        }
        bool stand = false, run = false;
        std::set<std::string> cooked_names;
        const size_t before = clips, bytes = anim_bytes;
        for (auto* obj : actor.sets) {
            if (actor.clip_names.empty() && !actor.require_locomotion) break;
            AnimSet set;
            std::string error;
            if (!load_anim_set(lk, obj, &set, &error))
                throw std::runtime_error(obj->path() + ": " + error);
            std::vector<size_t> tracks;
            for (const auto& bone : skeleton.bones) {
                const auto it = std::find(set.bone_names.begin(), set.bone_names.end(), bone.name);
                if (it == set.bone_names.end()) throw std::runtime_error(set.name + ": missing " + bone.name);
                tracks.push_back(size_t(it - set.bone_names.begin()));
            }
            report << set.name << " tracks=" << set.bone_names.size()
                   << " sequences=" << set.sequences.size() << '\n';
            for (const auto& seq : set.sequences) {
                const auto sequence_name = NameTable::lower(seq.name);
                if (!actor.clip_names.empty() && !actor.clip_names.count(sequence_name)) continue;
                if (seq.tracks.size() != set.bone_names.size())
                    throw std::runtime_error("track count mismatch: " + seq.name);
                std::string file;
                const auto fixed = actor.clip_files.find(sequence_name);
                if (fixed != actor.clip_files.end()) file = fixed->second;
                else file = actor.name + "-" + asset_id(seq.object) + ".van";
                const auto path = (dst / file).string();
                vita::AliceAnim anim;
                if (!write_vita_anim(skeleton, set, seq, path, &error) ||
                    !vita::load_alice_anim(path, &anim, &error)) throw std::runtime_error(error);
                if (anim.tracks.size() != skeleton.bones.size() || anim.name != seq.name ||
                    anim.frames != uint32_t(seq.num_frames) || anim.duration != seq.length)
                    throw std::runtime_error("incomplete bone mapping: " + obj->path() + "." + seq.name);
                verify_pose(actor, seq, tracks, anim);
                manifest << actor.name << '\t' << set.name << '\t' << seq.name << '\t' << file
                         << '\t' << anim.frames << '\t' << anim.duration << '\t' << anim.tracks.size()
                         << '\t' << anim.file_bytes << '\n';
                stand |= sequence_name == "stand";
                run |= sequence_name == "runfwd";
                cooked_names.insert(sequence_name);
                anim_bytes += anim.file_bytes;
                ++clips;
            }
        }
        if (actor.require_locomotion && (!stand || !run)) throw std::runtime_error(actor.name + ": missing locomotion");
        for (const auto& wanted : actor.clip_names)
            if (!cooked_names.count(wanted)) throw std::runtime_error(actor.name + ": missing clip " + wanted);
        report << actor.name << " meshes=" << actor.parts.size() << " bones=" << skeleton.bones.size()
               << " vertices=" << vertices << " triangles=" << triangles
               << " sets=" << actor.sets.size() << " sequences=" << clips - before
               << " mesh_bytes=" << mesh_bytes - vsk << " animation_bytes=" << anim_bytes - bytes
               << " texture_bytes=" << texture_bytes - vtx << '\n';
    }

    void finish(bool sp01 = false) {
        manifest.close();
        report << "\nmeshes=" << meshes << " sequences=" << clips << " textures=" << textures.size()
               << "\nVSK1=" << mesh_bytes << " VAN1=" << anim_bytes << " VTX1=" << texture_bytes
               << " binary_bytes=" << mesh_bytes + anim_bytes + texture_bytes
               << "\nverified=3 poses per clip per mesh, max local translation L1=" << max_quantization
               << ", max source vs VAN1 vertex L1=" << max_vertex_error
               << ", max CPU vs portable NEON L1=" << max_delta << '\n';
        constexpr size_t enemy_budget = 8ull * 1024ull * 1024ull;
        const size_t enemy_total = sp01_enemy_mesh_bytes + sp01_enemy_texture_bytes;
        const bool over_budget = sp01 && enemy_total > enemy_budget;
        if (sp01) {
            report << "SP01 enemy+helicopter VSK1=" << sp01_enemy_mesh_bytes
                   << " VTX1=" << sp01_enemy_texture_bytes
                   << " CDRAM_bytes=" << enemy_total
                   << " budget=" << enemy_budget
                   << " budget_result=" << (over_budget ? "FAIL" : "PASS") << '\n';
        }
        std::ofstream file;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(dst / "report.txt");
        file << report.str();
        file.close();
        if (sp01) {
            file.open(dst / "sp01-characters.txt");
            file << "SP01 enemy and helicopter character manifest\n"
                 << "enemy_helicopter_vsk1_bytes=" << sp01_enemy_mesh_bytes << '\n'
                 << "enemy_helicopter_vtx1_bytes=" << sp01_enemy_texture_bytes << '\n'
                 << "enemy_helicopter_cdram_bytes=" << enemy_total << '\n'
                 << "enemy_helicopter_budget_bytes=" << enemy_budget << '\n'
                 << "budget_result=" << (over_budget ? "FAIL" : "PASS") << '\n'
                 << "texture_cap=" << texture_cap << "\n\n"
                 << report.str();
            file.close();
        }
        std::puts(report.str().c_str());
        if (over_budget) throw std::runtime_error("SP01 enemy/helicopter CDRAM budget exceeded");
    }
};

Object* find_export_path(Linker& lk, const std::string& path, const std::string& preferred_package) {
    Object* fallback = nullptr;
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        for (Object* obj : lk.package_exports(i)) {
            if (!obj || obj->path() != path) continue;
            if (!preferred_package.empty() && lk.packages()[i]->name() == preferred_package) return obj;
            if (!fallback) fallback = obj;
        }
    }
    return fallback;
}

// A self-contained plain directory also works for chapters without a
// registered gameplay session. Link its providers together, never by leaf name.
void boot_cast(MeRuntime& runtime, const fs::path& data, const fs::path& zone) {
    const auto plain = zone / "plain";
    const auto manifest = zone / "zone.levels";
    if (fs::exists(manifest)) {
        std::ifstream input(manifest);
        std::string root;
        if (!(input >> root)) throw std::runtime_error("empty " + manifest.string());
        // A game starts in a zone. Nobody starts in a live set, so its packages open like those of a chapter without a session.
        const auto* chapter = campaign::chapter_for_map(root);
        if (chapter && std::any_of(chapter->zones.begin(), chapter->zones.end(),
                                   [&](const auto& levels) { return campaign::holds_levels(manifest.string(), levels); })) {
            sp01::boot(runtime, data.string(), plain.string(),
                       campaign::read_chapter_levels(manifest.string()), "INT");
            return;
        }
    }
    auto& lk = runtime.linker;
    std::vector<fs::path> paths;
    for (const auto& file : fs::directory_iterator(plain))
        if (NameTable::lower(file.path().extension().string()) == ".upk") paths.push_back(file.path());
    std::sort(paths.begin(), paths.end());
    std::string why;
    for (const auto& path : paths) {
        auto package = Package::load_file(path.string(), Package::Mode::kStream, &why);
        if (!package || !package->summary().is_me()) throw std::runtime_error(path.string() + ": " + why);
        lk.add_package(std::move(package));
    }
    if (paths.empty() || !lk.link() || !lk.errors().empty() || lk.stats().imports_unresolved)
        throw std::runtime_error(lk.errors().empty() ? "incomplete cast package set" : lk.errors().front());
    if (!instantiate_all(lk, &runtime.instances) || runtime.instances.failures)
        throw std::runtime_error("incomplete cast instances");
    runtime.vm = std::make_unique<Vm>(lk);
    runtime.vm->register_core_natives();
}

std::string skeleton_id(const SkelMesh& mesh) {
    Sha256 hash;
    for (const auto& bone : mesh.bones) {
        const auto entry = bone.name + ":" + std::to_string(bone.parent) + "\n";
        hash.update(entry.data(), entry.size());
    }
    return sha256_hex(hash.digest());
}

void cook_cast(const fs::path& data, const fs::path& zone, const fs::path& output) {
    MeRuntime runtime;
    boot_cast(runtime, data, zone);
    auto& lk = runtime.linker;
    World world(lk, *runtime.vm);
    Kismet kismet(lk, *runtime.vm, world);
    Cook cook(lk, data / "game/TdGame/CookedPC", output, 256, "Matinee cast " + zone.string(), false);
    cook.allow_missing_diffuse = true;
    cook.lighter_levels = true;
    auto* fallback = find_export_path(lk, "EngineMaterials.DefaultMaterial", "Engine");
    std::ofstream rows;
    rows.exceptions(std::ios::badbit | std::ios::failbit);
    rows.open(output / "cast.tsv");
    rows << "level\taction\tgroup\ttrack\ttype\tactor\tcomponent\thidden\trole\tmesh\tfile\tskeleton\tclip\trate\torigin\trotation\n";
    struct Rig { std::string role, file, signature, basis; };
    std::map<std::string, Rig> rigs;
    std::set<std::string> files;
    std::map<Object*, const Rig*> actors;
    std::set<Object*> placed;
    // Common rows of the console (Sp01VitaCharacters::kPropVertices). A placed actor
    // that cannot share one keeps its authored mesh and gets a row of its own.
    constexpr size_t kPlacedVertices = 1200;
    size_t prepared = 0;
    auto prepare_rig = [&](Object* actor, Object* component, Object* mesh,
                           const std::vector<Object*>& tracks) -> const Rig& {
        if (!mesh) {
            auto& empty = rigs["empty"];
            empty.role = "empty-helper";
            empty.basis = "0 0 0\t0 0 0";
            return empty;
        }
        // Validate each actor's channels once, even when actors share a VSK.
        // What a factory makes has its mesh as it is: no component, no channel.
        MeMatineeActor binding;
        SkelMesh made;
        std::string why;
        if (component ? !binding.prepare(world, actor, component, tracks, why) : !load_skeletal_bind_pose(lk, mesh, &made, &why))
            throw std::runtime_error(actor->path() + ": " + why);
        ++prepared;
        const auto& bind = component ? binding.mesh() : made;
        const auto overrides = component ? apt::property(component, "Materials") : apt::Value{};
        const auto slots = component ? std::min<size_t>(overrides.array().num, bind.materials.size()) : 0;
        std::string key = asset_id(mesh);
        for (size_t i = 0; i < slots; ++i) {
            auto* mat = overrides.element(int(i)).object();
            if (!mat) continue;
            if (!exported_asset(mat))
                throw std::runtime_error(actor->path() + ": unresolved cast material override");
            key += "/" + std::to_string(i) + "=" + asset_id(mat);
        }
        // The light form of a large body is for those who stand in the level. A scene that moves the same body takes all of it.
        // What a factory makes takes the same row of the console.
        const bool stands = !component || placed.count(actor) != 0;
        if (stands && !me_first_person_rig(mesh) && (!component || (binding.component() && !binding.pose_only())) &&
            cook.geometry(Part{"", mesh}, component, 0).vertices.size() > kPlacedVertices) key += "/placed";
        auto& rig = rigs[key];
        if (rig.role.empty()) {
            rig.signature = skeleton_id(bind);
            std::ostringstream basis;
            basis << std::setprecision(9) << bind.mesh_origin.x << ' ' << bind.mesh_origin.y << ' ' << bind.mesh_origin.z
                  << '\t' << bind.rot_origin[0] << ' ' << bind.rot_origin[1] << ' ' << bind.rot_origin[2];
            rig.basis = basis.str();
            if (me_first_person_rig(mesh)) rig.role = "1p-driver";
            else if (component && (!binding.component() || binding.pose_only())) rig.role = "transparent";
            else {
                rig.role = "mesh";
                auto* skin = slots > 3 ? overrides.element(3).object() : nullptr;
                const bool office = skin && skin->name == names().make("MI_Kate_Skin_CSOffice");
                const bool kate = NameTable::lower(mesh->path()) == "ch_tky_cop_patrol_female.sk_tky_cop_patrol_female";
                // Keep the Office material variant in the adapter's canonical
                // slot. All other variants retain their export identities.
                rig.file = kate && office ? "kate.vsk" : "cast-" + asset_id(actor) + ".vsk";
                if (!files.insert(rig.file).second)
                    throw std::runtime_error("conflicting cast variants for " + rig.file);
                Part part{rig.file, mesh};
                if (!cook.mesh(part, fallback, component, stands ? kPlacedVertices : 0)) {
                    // bHidden is only the initial state. A later action can show this actor.
                    // A factory has no fixed number of instances to size rows for.
                    if (!component)
                        throw std::runtime_error(actor->path() + ": " + mesh->path() + " cannot be made light enough");
                    cook.report << "  dedicated prop row: " << actor->path() << " " << mesh->path() << '\n';
                    cook.mesh(part, fallback, component);
                }
                if (skeleton_id(part.source) != rig.signature || part.runtime.bones.size() != bind.bones.size())
                    throw std::runtime_error(rig.file + ": skeleton mismatch");
                for (size_t i = 0; i < bind.bones.size(); ++i)
                    if (part.runtime.bones[i].name != bind.bones[i].name ||
                        part.runtime.bones[i].parent != bind.bones[i].parent)
                        throw std::runtime_error(rig.file + ": cooked bone mismatch");
                if (kate && office && (part.runtime.materials.size() <= 3 || part.runtime.materials[3].texture < 0))
                    throw std::runtime_error(rig.file + ": missing Office skin texture");
                cook.report << "  materials=" << bind.materials.size() << " skeleton=" << rig.signature << '\n';
            }
        }
        return rig;
    };
    // The looping clip a placed actor starts with, as file and rate.
    std::set<std::string> written;
    auto idle_clip = [&](Object* actor) {
        auto* component = object_property(actor, "SkeletalMeshComponent");
        auto* node = object_property(component, "Animations");
        const auto name = node ? apt::property(node, "AnimSeqName").as<Name>(PropKind::Name) : Name{};
        if (!node || !apt::is_a(node, "AnimNodeSequence") || name.none()) return std::string("\t1");
        std::string why;
        SkelMesh bind;
        if (!load_skeletal_bind_pose(lk, me_cast_mesh(component), &bind, &why)) throw std::runtime_error(why);
        const auto sets = apt::property(component, "AnimSets");
        for (int i = sets.array().num - 1; i >= 0; --i) {
            AnimSet set;
            auto* asset = sets.element(i).object();
            if (!asset) continue;
            if (!load_anim_set(lk, asset, &set, &why)) throw std::runtime_error(asset->path() + ": " + why);
            if (const auto* found = me_cast_clip(set, name)) {
                const auto& clip = *found;
                const auto file = "cast-" + asset_id(clip.object) + ".van";
                vita::AliceAnim check;
                if (written.insert(file).second &&
                    (!write_vita_anim(bind, set, clip, (output / file).string(), &why) ||
                     !vita::load_alice_anim((output / file).string(), &check, &why)))
                    throw std::runtime_error(actor->path() + ": " + why);
                return file + '\t' + std::to_string(apt::property(node, "Rate").as<float>(PropKind::Float));
            }
        }
        // The PC game leaves an actor in the bind pose when none of its sets holds the clip.
        cook.report << "  " << actor->path() << ": no sequence " << names().str(name) << " in its sets\n";
        return std::string("\t1");
    };
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        const auto& package = lk.packages()[i];
        auto targets = kismet.matinee()->skeletal_targets(package->name());
        std::map<Object*, std::vector<Object*>> channels;
        for (const auto& target : targets) {
            auto& tracks = channels[target.actor];
            if (!target.movement) tracks.push_back(target.track);
        }
        // Include visible props carried on a driven rig even without a track.
        for (auto* child : lk.package_exports(i)) {
            if (!apt::is_a(child, "SkeletalMeshActor") || channels.count(child) ||
                !channels.count(me_bone_parent(child))) continue;
            channels.try_emplace(child);
            targets.push_back({nullptr, nullptr, child, nullptr, false});
        }
        // And those no Matinee moves, like the flags on a distant roof, and the loose ones of the physics, like a dead rat.
        for (auto* actor : lk.package_exports(i)) {
            const auto stand = cast_stand(actor);
            if (stand == CastStand::none || channels.count(actor)) continue;
            if (stand == CastStand::empty) {
                const auto* component = object_property(actor, "SkeletalMeshComponent");
                rows << package->name() << "\t0\t0\t0\tplaced\t" << actor->export_index + 1 << '\t' << (component ? component->export_index + 1 : 0)
                     << '\t' << apt::property(actor, "bHidden").flag() << "\tempty-helper\t\t\t\t\t1\t0 0 0\t0 0 0\n";
                continue;
            }
            channels.try_emplace(actor);
            placed.insert(actor);
            targets.push_back({nullptr, nullptr, actor, nullptr, false});
        }
        for (const auto& target : targets) {
            auto* actor = target.actor;
            if (!actor || !actor->package) throw std::runtime_error("invalid cast actor");
            auto* component = object_property(actor, "SkeletalMeshComponent");
            if (!component || component->outer != actor)
                throw std::runtime_error(actor->path() + ": invalid cast component owner");
            auto* mesh = me_cast_mesh(component);
            if (mesh && !exported_asset(mesh))
                throw std::runtime_error(actor->path() + ": unresolved cast mesh");
            auto& cached = actors[actor];
            if (!cached) cached = &prepare_rig(actor, component, mesh, channels.at(actor));
            const auto& rig = *cached;
            auto id = [](Object* obj) { return obj ? obj->export_index + 1 : 0; };
            const char* type = placed.count(actor) ? "placed" : !target.track ? "child" : (target.movement ? "move" : "anim");
            rows << package->name() << '\t' << id(target.op) << '\t' << id(target.group)
                 << '\t' << id(target.track) << '\t' << type << '\t'
                 << actor->export_index+1 << '\t'
                 << component->export_index+1 << '\t' << apt::property(actor, "bHidden").flag() << '\t'
                 << rig.role << '\t' << (mesh ? mesh->path() : "") << '\t' << rig.file << '\t' << rig.signature << '\t'
                 << (placed.count(actor) && rig.role == "mesh" ? idle_clip(actor) : "\t1") << '\t' << rig.basis << '\n';
        }
        // What the factories of the level can make. The game knows such an actor by its mesh: it has no place in the package.
        std::set<Object*> made;
        for (const auto& [action, factory, mesh] : me_level_factories(lk, i)) {
            if (!apt::property(factory, "SkeletalMesh").object() || !made.insert(factory).second) continue;
            if (!exported_asset(mesh)) throw std::runtime_error(factory->path() + ": unresolved mesh");
            const auto& rig = prepare_rig(factory, nullptr, mesh, {});
            rows << package->name() << "\t0\t0\t0\tfactory\t" << factory->export_index + 1 << "\t0\t0\t" << rig.role << '\t' << mesh->path()
                 << '\t' << rig.file << '\t' << rig.signature << "\t\t1\t" << rig.basis << '\n';
        }
    }
    rows.close();
    cook.report << "actors=" << actors.size() << " prepared=" << prepared
                << " meshes=" << cook.meshes << " textures=" << cook.textures.size() << '\n';
    std::ofstream report(output / "cast-report.txt");
    report.exceptions(std::ios::badbit | std::ios::failbit);
    report << cook.report.str();
    std::puts(cook.report.str().c_str());
}

// The meshes of the weapons that the levels of one zone give, and how many
// policemen can hold each one at the same time: those of all the actions together.
struct ZoneWeapons {
    std::vector<sp01::GivenWeapon> given;
    std::map<Object*, int> bots;

    explicit ZoneWeapons(Linker& lk) {
        for (size_t i = 0; i < lk.packages().size(); ++i)
            for (auto& gun : sp01::given_weapons(lk, i)) given.push_back(std::move(gun));
        for (const auto& gun : given) {
            std::set<Object*> meshes;
            for (const bool local : {true, false}) {
                auto* mesh = sp01::weapon_class_mesh(lk, gun.weapon, local);
                if (!mesh) throw std::runtime_error("no weapon mesh: " + gun.from->path() + ": " + gun.name);
                meshes.insert(mesh);
            }
            for (auto* mesh : meshes) bots[mesh] += gun.bots;
        }
    }
};

// The men that the factories of one zone can make, by what they look like.
struct ZoneBodies {
    struct Man {
        sp01::BotLook look;
        Class* type = nullptr;  // one of the templates
        std::string from;
        int men = 0;
    };
    std::map<std::pair<std::string, std::string>, Man> men;

    explicit ZoneBodies(Linker& lk) {
        for (Object* op : lk.objects()) {
            if (!exported_asset(op) || (op->flags & RF_ClassDefaultObject) || !apt::is_a(op, "SeqAct_ActorFactory")) continue;
            Object* factory = object_property(op, "Factory");
            if (!factory || !apt::is_a(factory, "TdActorFactoryAI")) continue;
            Class* type = td_factory_template(lk, op, factory);
            const auto look = sp01::template_look(lk, type);
            if (!look.body || !look.complete)
                throw std::runtime_error(op->path() + ": no " + (look.body ? "head or shield" : "body") + " for " + (type ? type->path() : "null"));
            auto& man = men[{Cook::lower_path(look.body), Cook::lower_path(look.head)}];
            if (!man.type) man = {look, type, op->package->name() + "." + op->path(), 0};
            if (look.shield) man.look.shield = look.shield;
            man.men += std::max(1, apt::property(op, "SpawnCount").as<int32_t>(PropKind::Int));
        }
    }
};

// Every man that a level of the zone makes must have his body, and his shield, in the characters directory.
int check_bodies(Linker& lk, const fs::path& zone, const fs::path& dir) {
    const auto cooked = vita::me_cooked_bodies(dir.string());
    const ZoneBodies zone_bodies(lk);
    int missing = 0;
    for (const auto& [key, man] : zone_bodies.men) {
        const auto row = std::find_if(cooked.begin(), cooked.end(), [&](const auto& r) { return r.body == key.first && r.head == key.second; });
        const bool body = row != cooked.end() && fs::is_regular_file(dir / row->file);
        const bool shield = !man.look.shield || (body && row->shield == Cook::weapon_file(man.look.shield) && fs::is_regular_file(dir / row->shield));
        missing += !body || !shield;
        std::printf("%s body=%s head=%s shield=%s men=%d template=%s from=%s\n", !body ? "MISSING" : !shield ? "NO-SHIELD" : "ok",
                    key.first.c_str(), key.second.c_str(), Cook::lower_path(man.look.shield).c_str(), man.men,
                    man.type->path().c_str(), man.from.c_str());
    }
    std::printf("%s: bodies=%zu missing=%d\n", zone.string().c_str(), zone_bodies.men.size(), missing);
    return missing;
}

// weapons.list of a characters directory: how many policemen of one zone can hold a weapon, the most of all the zones.
void note_weapon_holders(const fs::path& dir, const std::map<std::string, int>& bots) {
    auto most = vita::me_weapon_holders(dir.string());
    for (const auto& [file, count] : bots) {
        auto& known = most[file];
        known = std::max(known, count);
    }
    std::ofstream out(dir / vita::kMeWeaponList, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    for (const auto& [file, count] : most) out << file << '\t' << count << '\n';
}

// Every weapon that a level of the zone gives must be in the characters directory. One line each.
int check_weapons(const fs::path& data, const fs::path& zone, const fs::path& dir) {
    MeRuntime runtime;
    boot_cast(runtime, data, zone);
    const ZoneWeapons weapons(runtime.linker);
    const auto holders = vita::me_weapon_holders(dir.string());
    const auto files = vita::me_cooked_weapons(dir.string());
    std::map<std::string, std::string> from;
    for (const auto& gun : weapons.given)
        for (const bool local : {true, false})
            from.emplace(Cook::weapon_file(sp01::weapon_class_mesh(runtime.linker, gun.weapon, local)),
                         gun.name + " " + gun.from->package->name() + "." + gun.from->path());
    int missing = 0;
    for (const auto& [mesh, bots] : weapons.bots) {
        const auto file = Cook::weapon_file(mesh);
        const auto* indexed = vita::me_find_weapon(files, mesh);
        const bool present = indexed && !indexed->path.empty() && indexed->file() == file && fs::is_regular_file(dir / file);
        const auto known = holders.find(file);
        const bool room = known == holders.end() || known->second >= bots;  // a weapon without a line has every row
        missing += !present || !room;
        SkelMesh shape;
        std::string why, vertices;
        for (uint32_t level = 0; !level || level < shape.levels; ++level) {
            if (!load_skeletal_mesh(runtime.linker, mesh, &shape, &why, SkelPlatform::Xenon, level)) throw std::runtime_error(mesh->path() + ": " + why);
            vertices += (level ? "," : "") + std::to_string(shape.vertices.size());
        }
        std::printf("%s %s mesh=%s vertices=%s bots=%d from=%s\n", !present ? "MISSING" : !room ? "NO-ROOM" : "ok", file.c_str(),
                    mesh->path().c_str(), vertices.c_str(), bots, from.at(file).c_str());
    }
    std::printf("%s: weapons=%zu missing=%d\n", zone.string().c_str(), weapons.bots.size(), missing);
    missing += check_bodies(runtime.linker, zone, dir);
    return missing ? 1 : 0;
}

// What the factories of one zone can create and that the --sp01 cook, which only
// sees the packages of Edge, does not write: bodies, aircraft and every weapon that
// the zone gives. Who appears and what he looks like comes from the templates (template_look), so there is no list of
// names here: bodies.list says which bodies the directory has. A body or a weapon can be in the package of that zone alone.
void cook_bots(const fs::path& data, const fs::path& zone, const fs::path& output) {
    const std::map<std::string, std::string> aircraft = {
        {"VH_Helicopter_01.SK_VH_Helicopter_01", ""},  // the --sp01 cook writes it
        {"SWAT_Blackhawk.SK_SWAT_Blackhawk_01", "helicopter-swat.vsk"},
    };
    MeRuntime runtime;
    boot_cast(runtime, data, zone);
    auto& lk = runtime.linker;
    Cook cook(lk, data / "game/TdGame/CookedPC", output, 256, "Flight bots " + zone.string(), false);
    cook.lighter_levels = true;
    std::set<Object*> flown;
    for (Object* op : lk.objects()) {
        if (!exported_asset(op) || (op->flags & RF_ClassDefaultObject) || !apt::is_a(op, "SeqAct_ActorFactory")) continue;
        Object* factory = object_property(op, "Factory");
        if (factory && apt::is_a(factory, "TdActorFactoryHelicopter")) {
            Object* mesh = asset_property(lk, factory, "HelicopterSkeletalMesh");
            const auto entry = aircraft.find(mesh ? mesh->path() : "");
            if (entry == aircraft.end())
                throw std::runtime_error(op->path() + ": no aircraft for " + (mesh ? mesh->path() : "null"));
            if (entry->second.empty() || !flown.insert(mesh).second) continue;
            Part body{entry->second, mesh};
            cook.report << '\n' << entry->first << '\n';
            cook.mesh(body);
        }
    }
    cook.graph_glass = true;
    auto bodies = vita::me_cooked_bodies(output.string());
    const ZoneBodies men(lk);
    for (const auto& [key, man] : men.men) {
        cook.report << '\n' << man.type->path() << " x" << man.men << '\n';
        auto row = std::find_if(bodies.begin(), bodies.end(), [&](const auto& r) { return r.body == key.first && r.head == key.second; });
        if (row == bodies.end()) {
            Part body{Cook::body_file(man.look.body, man.look.head), man.look.body};
            if (man.look.head) body.attachments.push_back(man.look.head);
            cook.mesh(body);
            row = bodies.insert(bodies.end(), {key.first, key.second, body.file, "-", 0});
        } else {
            cook.report << "body " << row->file << " is there\n";
        }
        row->men = std::max(row->men, man.men);
        if (!man.look.shield) continue;
        row->shield = Cook::weapon_file(man.look.shield);
        if (fs::is_regular_file(output / row->shield)) continue;
        Part shield{row->shield, man.look.shield};
        cook.mesh(shield);
    }
    vita::write_me_cooked_bodies(output.string(), bodies);
    cook.graph_glass = false;
    // The weapons of --sp01 stay as it wrote them, and any guard can hold them.
    std::set<Object*> written;
    for (const auto* name : sp01::kArmedTemplates)
        for (const bool local : {true, false}) {
            auto* mesh = sp01::weapon_mesh(lk, lk.find_class(name), local);
            if (mesh && fs::is_regular_file(output / Cook::weapon_file(mesh))) written.insert(mesh);
        }
    const ZoneWeapons weapons(lk);
    std::map<std::string, int> holders;
    for (const auto& [mesh, bots] : weapons.bots)
        if (!written.count(mesh)) holders[Cook::weapon_file(mesh)] = bots;
    cook.active_texture_cap = 512;  // as the other weapons
    const size_t weapon_mesh = cook.mesh_bytes, weapon_texture = cook.texture_bytes;
    cook.report << "\nweapons\n";
    for (const auto& gun : weapons.given) cook.weapon(gun, written);
    for (const auto& [file, bots] : holders) cook.report << file << " bots=" << bots << '\n';
    cook.report << "weapons VSK1=" << cook.mesh_bytes - weapon_mesh << " VTX1=" << cook.texture_bytes - weapon_texture << '\n';
    note_weapon_holders(output, holders);
    for (const auto& [key, man] : men.men)
        if (man.look.shield) written.insert(man.look.shield);
    cook.note_weapon_paths(written);
    cook.report << "\nmeshes=" << cook.meshes << " textures=" << cook.textures.size() << " VSK1=" << cook.mesh_bytes
                << " VTX1=" << cook.texture_bytes << '\n';
    std::ofstream report(output / "bots-report.txt");
    report.exceptions(std::ios::badbit | std::ios::failbit);
    report << cook.report.str();
    std::puts(cook.report.str().c_str());
}

// What the men and aircraft of one zone need, in lines for a table: who can appear, body, head, weapons, and the size of
// each body as the cook writes it. The files go to a scratch directory. A body that the cook refuses is a line too.
int body_census(const fs::path& data, const fs::path& zone, const fs::path& scratch) {
    fs::create_directories(scratch);
    MeRuntime runtime;
    boot_cast(runtime, data, zone);
    auto& lk = runtime.linker;
    Cook cook(lk, data / "game/TdGame/CookedPC", scratch, 256, "census " + zone.string(), false);
    cook.lighter_levels = true;
    const auto path = [](Object* o) { return o ? o->path() : std::string("-"); };
    const auto text = [](Object* o, const char* field) {
        const auto value = apt::property(o, field).as<ScriptArray>(PropKind::Str);
        return value.data && value.num > 1 ? str_get(value) : std::string("-");
    };
    std::map<Class*, int> men;
    std::map<Object*, int> flown;
    std::set<std::string> placed;
    for (Object* op : lk.objects()) {
        if (!exported_asset(op) || (op->flags & RF_ClassDefaultObject) || !op->cls) continue;
        if (apt::is_a(op, "TdBotPawn") && op->outer && op->outer->name == names().make("PersistentLevel")) placed.insert(op->cls->path() + " " + op->path());
        if (!apt::is_a(op, "SeqAct_ActorFactory")) continue;
        Object* factory = object_property(op, "Factory");
        const int count = std::max(1, apt::property(op, "SpawnCount").as<int32_t>(PropKind::Int));
        if (factory && apt::is_a(factory, "TdActorFactoryHelicopter")) flown[asset_property(lk, factory, "HelicopterSkeletalMesh")] += count;
        if (factory && apt::is_a(factory, "TdActorFactoryAI")) men[td_factory_template(lk, op, factory)] += count;
    }
    std::set<std::pair<Object*, Object*>> seen;
    const auto size = [&](Object* mesh, Object* head) {
        if (!mesh || !seen.insert({mesh, head}).second) return;
        const size_t vsk = cook.mesh_bytes, vtx = cook.texture_bytes;
        std::string why = "ok", vertices;
        try {
            SkelMesh shape;
            for (uint32_t level = 0; !level || level < shape.levels; ++level) {
                if (!load_skeletal_mesh(lk, mesh, &shape, &why, SkelPlatform::Xenon, level)) throw std::runtime_error(why);
                vertices += (level ? "," : "") + std::to_string(shape.vertices.size());
            }
            Part body{"census-" + std::to_string(seen.size()) + ".vsk", mesh};
            if (head) body.attachments.push_back(head);
            cook.mesh(body);
            why = "ok";
        } catch (const std::exception& e) { why = e.what(); }
        std::printf("BODY\t%s\t%s\t%s\t%zu\t%zu\t%s\n", path(mesh).c_str(), path(head).c_str(), vertices.c_str(), cook.mesh_bytes - vsk,
                    cook.texture_bytes - vtx, why.c_str());
    };
    for (const auto& [type, count] : men) {
        if (!type || !type->cdo) { std::printf("MAN\tno template\t%d\n", count); continue; }
        Object *body = template_asset(lk, type, "SkeletalMesh"), *head = template_asset(lk, type, "AdditionalSkeletalMesh");
        std::string weapons;
        const auto more = apt::property(type->cdo, "OtherWeaponClasses");
        weapons = text(type->cdo, "MainWeaponClass") + (more.property && more.array().num ? " +" + std::to_string(more.array().num) : "");
        std::printf("MAN\t%s\t%d\t%s\t%s\t%s\t%s\t%s\n", type->path().c_str(), count, text(type->cdo, "SkeletalMesh").c_str(), path(body).c_str(),
                    path(head).c_str(), text(type->cdo, "PawnClass").c_str(), weapons.c_str());
        size(body, head);
    }
    for (const auto& [mesh, count] : flown) {
        std::printf("AIRCRAFT\t%s\t%d\n", path(mesh).c_str(), count);
        size(mesh, nullptr);
    }
    for (const auto& line : placed) std::printf("PLACED\t%s\n", line.c_str());
    return 0;
}

// The pedestrians of the crowd spawners of some zones: their bodies with the lighter level, the picture of the
// clothes at half its size, the flat shadow at their feet, and crowd.list. The clothes are one square of the
// picture each: M_PedsMaterial reads it at UV / 4 + (UV_V, meshType) and multiplies it by .35.
void cook_crowd(const fs::path& data, const fs::path& output, const std::vector<fs::path>& zones) {
    fs::create_directories(output);
    std::map<std::string, std::string> meshes;  // path, file
    std::map<std::string, std::array<float, 2>> clothes;
    std::map<std::string, std::set<std::string>> worn;  // clothes, the bodies that wear them
    std::set<std::string> textures;
    std::ostringstream report;
    const auto short_name = [](Object* o) { return "crowd-" + NameTable::lower(names().str(o->name)); };
    size_t bytes = 0, spawners = 0;
    for (const auto& zone : zones) {
        MeRuntime runtime;
        boot_cast(runtime, data, zone);
        auto& lk = runtime.linker;
        Cook cook(lk, data / "game/TdGame/CookedPC", output, 512, "Pedestrians " + zone.string(), false);
        std::string why;
        const auto save = [&](Object* texture, const std::string& id, bool shadow) {
            if (!textures.insert(id).second) return;
            TextureData image, check;
            if (!load_texture(texture, cook.owners, 512, &image, &why)) throw std::runtime_error(texture->path() + ": " + why);
            if (shadow) {
                // Black over the picture, with R * .55 of cover. The PC covers linear light and the console the encoded
                // picture: over black the two are the same with the power of the encoding on what is left.
                std::array<uint8_t, 256> curve{};
                for (size_t i = 0; i < curve.size(); ++i) {
                    const double r = image.srgb ? std::pow(double(i) / 255., 2.2) : double(i) / 255.;
                    curve[i] = uint8_t(std::lround(255. * (1. - std::pow(1. - .55 * r, 1. / 2.2))));
                }
                for (auto& mip : image.mips) {
                    std::vector<uint8_t> pixels;
                    if (!decode_texture_mip(mip, image.format, &pixels, &why)) throw std::runtime_error(why);
                    const int bw = (mip.width + 3) / 4, bh = (mip.height + 3) / 4;
                    mip.data.assign(size_t(bw * bh) * 16, 0);
                    for (int b = 0; b < bw * bh; ++b) {
                        uint8_t alpha[16];
                        for (int i = 0; i < 16; ++i) {
                            const int x = std::min(mip.width - 1, (b % bw) * 4 + i % 4), y = std::min(mip.height - 1, (b / bw) * 4 + i / 4);
                            alpha[i] = curve[pixels[size_t(y * mip.width + x) * 4]];
                        }
                        encode_bc3_alpha(alpha, mip.data.data() + b * 16);
                    }
                }
                image.format = TextureFormat::DXT5;
            }
            const auto path = (output / (id + ".vtex")).string();
            if (!write_vita_texture(image, path, &why) || !read_vita_texture(path, &check, &why) || check.format != image.format ||
                check.mips.empty() || check.mips.front().data != image.mips.front().data) throw std::runtime_error(id + ": " + why);
            bytes += fs::file_size(path);
            report << id << " " << check.mips.front().width << 'x' << check.mips.front().height << " levels=" << check.mips.size()
                   << " bytes=" << fs::file_size(path) << '\n';
        };
        const auto body = [&](Object* mesh) {
            if (!mesh || meshes.count(mesh->path())) return;
            const auto file = short_name(mesh) + ".vsk";
            SkelMesh detailed;
            if (!load_skeletal_mesh(lk, mesh, &detailed, &why)) throw std::runtime_error(mesh->path() + ": " + why);
            for (uint32_t level = 0; level < detailed.levels; ++level) {
                SkelMesh part;
                if (!load_skeletal_mesh(lk, mesh, &part, &why, SkelPlatform::Xenon, level)) throw std::runtime_error(mesh->path() + ": " + why);
                if (level) Cook::map_materials(mesh, level, part);
                check_skeleton(detailed, part);
                std::vector<VitaMeshMaterial> table;
                for (auto* material : part.materials) {
                    const auto info = resolve_material(lk, material);
                    const bool shadow = info.blend == MaterialBlend::Translucent;
                    auto* texture = shadow ? apt::property(material, "ReferencedTextures").element(0).object() : info.texture;
                    if (!texture) throw std::runtime_error(mesh->path() + ": a material without a picture");
                    save(texture, short_name(texture), shadow);
                    table.push_back({material->path(), short_name(texture), info.two_sided, false, shadow});
                }
                // The draw takes the skinning of the guards, so a vertex can follow several bones.
                const auto blended = std::count_if(part.vertices.begin(), part.vertices.end(), [](const auto& v) { return v.weight[0] != 255; });
                VitaMeshLevel rule{uint16_t(level), uint16_t(detailed.levels > 1 ? detailed.levels : 0)};
                if (level) {
                    const auto info = apt::property(mesh, "LODInfo").element(int(level));
                    rule.factor = info.field("DisplayFactor").as<float>(PropKind::Float);
                    rule.hysteresis = info.field("LODHysteresis").as<float>(PropKind::Float);
                }
                const auto name = level ? vita::alice_level_file(file, int(level)) : file;
                vita::AliceMesh check;
                if (!write_vita_mesh(part, table, (output / name).string(), &why, rule) ||
                    !vita::load_alice_mesh((output / name).string(), &check, &why, vita::BindNormals::Authored, vita::SkinLayout::Lines) ||
                    check.indices != part.indices || check.vertices.size() != part.vertices.size())
                    throw std::runtime_error(name + ": " + why);
                bytes += check.file_bytes;
                report << name << " source=" << mesh->path() << " bones=" << part.bones.size() << " vertices=" << part.vertices.size()
                       << " blended=" << blended << " triangles=" << part.indices.size() / 3 << " below=" << rule.factor << " bytes=" << check.file_bytes << " sections";
                for (const auto& section : check.sections) report << ' ' << table.at(size_t(section.material)).texture << ':' << section.index_count / 3;
                report << '\n';
            }
            meshes.emplace(mesh->path(), file);
        };
        const auto wear = [&](Object* material, Object* mesh) {
            if (material && mesh) worn[material->path()].insert(mesh->path());
            if (!material || clothes.count(material->path())) return;
            auto* parent = apt::property(material, "Parent").object();
            if (!parent || parent->path() != "CH_Materials.M_PedsMaterial") throw std::runtime_error(material->path() + ": not the material of the pedestrians");
            std::array<float, 2> corner{};  // UV_V goes to U and meshType to V
            const auto values = apt::property(material, "ScalarParameterValues");
            for (int i = 0; i < values.array().num; ++i) {
                const auto name = names().str(values.element(i).field("ParameterName").as<Name>(PropKind::Name));
                const float value = values.element(i).field("ParameterValue").as<float>(PropKind::Float);
                if (name == "UV_V") corner[0] = value;
                else if (name == "meshType") corner[1] = value;
                else throw std::runtime_error(material->path() + ": unknown value " + name);
            }
            const auto pictures = apt::property(material, "TextureParameterValues");
            auto* picture = pictures.array().num ? pictures.element(0).field("ParameterValue").object() : nullptr;
            if (!picture || !textures.count(short_name(picture))) throw std::runtime_error(material->path() + ": another picture");
            clothes.emplace(material->path(), corner);
        };
        for (auto* op : lk.objects()) {
            if (!exported_asset(op) || (op->flags & RF_ClassDefaultObject) || !apt::is_a(op, "SeqAct_CrowdSpawner")) continue;
            ++spawners;
            const auto kinds = apt::property(op, "RandomAgents");
            for (int i = 0; i < kinds.array().num; ++i) {
                body(kinds.element(i).field("FlockMesh").object());
                const auto materials = kinds.element(i).field("RandomMaterials");
                for (int k = 0; k < materials.array().num; ++k) wear(materials.element(k).object(), kinds.element(i).field("FlockMesh").object());
            }
            const auto bodies = apt::property(op, "FlockMeshes"), materials = apt::property(op, "RandomMaterials");
            for (int i = 0; i < bodies.array().num; ++i) body(bodies.element(i).object());
            auto* single = apt::property(op, "FlockMesh").object();
            body(single);
            for (int i = 0; i < materials.array().num; ++i) {
                wear(materials.element(i).object(), single);
                for (int k = 0; k < bodies.array().num; ++k) wear(materials.element(i).object(), bodies.element(k).object());
            }
        }
    }
    if (empty_street(meshes.size(), spawners)) report << "no spawner of pedestrians in these zones\n";  // the list stays empty: the cook looked
    std::ofstream list(output / "crowd.list");
    list.exceptions(std::ios::badbit | std::ios::failbit);
    list << std::setprecision(9);
    for (const auto& [path, file] : meshes) list << "mesh\t" << path << '\t' << file << '\n';
    for (const auto& [path, corner] : clothes) {
        list << "clothes\t" << path << '\t' << corner[0] << '\t' << corner[1];
        for (const auto& mesh : worn[path]) list << '\t' << mesh;
        list << '\n';
    }
    report << "meshes=" << meshes.size() << " clothes=" << clothes.size() << " bytes=" << bytes << '\n';
    std::ofstream(output / "crowd-report.txt") << report.str();
    std::puts(report.str().c_str());
}

// Joins the cast-*.tsv tables of a characters directory into the cast.list the
// game reads. Fails when an actor needs a mesh that was not cooked.
void write_cast_list(const fs::path& dir) {
    std::set<std::string> rows;
    std::map<std::string, std::string> owners;
    std::set<fs::path> tables;
    for (const auto& entry : fs::directory_iterator(dir))
        if (entry.path().filename().string().rfind("cast-", 0) == 0 && entry.path().extension() == ".tsv") tables.insert(entry.path());
    for (const auto& table : tables) {
        const auto name = table.filename().string();
        std::ifstream in(table);
        std::string line;
        std::getline(in, line);
        while (std::getline(in, line)) {
            std::vector<std::string> cell;
            std::istringstream row(line);
            for (std::string v; std::getline(row, v, '\t');) cell.push_back(v);
            if (cell.size() != 16) throw std::runtime_error(name + ": malformed row: " + line);
            if (cell[8] != "mesh") continue;
            if (!fs::is_regular_file(dir / cell[10]))
                throw std::runtime_error(name + ": " + cell[9] + " has no mesh file " + cell[10]);
            const auto owner = cell[0] + '\t' + cell[5];
            if (!cell[12].empty() && !fs::is_regular_file(dir / cell[12]))
                throw std::runtime_error(name + ": no clip file " + cell[12]);
            const auto type = cell[9] + '\t' + (cell[4] == "placed" || cell[4] == "factory" ? cell[4] : "matinee") + '\t';
            const auto rest = '\t' + cell[13] + '\t' + cell[14] + '\t' + cell[15];
            // A file has the name of the first actor or package of its zone, so two zones can name one mesh or clip
            // differently. The first zone is kept.
            const auto known = owners.emplace(owner, type + cell[11] + (cell[12].empty() ? "" : "+clip") + rest);
            if (known.first->second != type + cell[11] + (cell[12].empty() ? "" : "+clip") + rest)
                throw std::runtime_error("two meshes for actor " + owner);
            if (!known.second) continue;
            const auto value = cell[10] + '\t' + type + cell[12] + rest;
            rows.insert(owner + '\t' + value + '\n');
        }
    }
    if (tables.empty()) throw std::runtime_error("no cast-*.tsv in " + dir.string());
    std::ofstream out(dir / "cast.list", std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    for (const auto& row : rows) out << row;
    std::printf("cast.list tables=%zu actors=%zu\n", tables.size(), rows.size());
}

void configure_enemy_clips(Actor& actor) {
    actor.clip_names = {"stand", "walkfwd", "runfwd", "standfire", "hitheavyhead"};
    actor.clip_files = {
        {"stand", actor.name + "-stand.van"},
        {"walkfwd", actor.name + "-walk.van"},
        {"runfwd", actor.name + "-run.van"},
        {"standfire", actor.name + "-fire.van"},
        {"hitheavyhead", actor.name + "-hit.van"},
    };
}

}  // namespace

// The sheet of the marks of a chapter: marks.vtex, and marks.tsv with the cell of each material.
void cook_marks(const fs::path& data, const fs::path& output, const std::vector<fs::path>& zones) {
    fs::create_directories(output);
    std::map<std::string, me::MarkPicture> found;
    std::map<std::string, std::string> left;
    for (const auto& zone : zones) {
        MeRuntime runtime;
        boot_cast(runtime, data, zone);
        auto& lk = runtime.linker;
        Cook cook(lk, data / "game/TdGame/CookedPC", output, 512, "Marks " + zone.string(), false);
        const auto load = [&](Object* tex) {
            TextureData image;
            std::string why;
            if (!tex || !load_texture(tex, cook.owners, 256, &image, &why)) throw std::runtime_error((tex ? tex->path() : "no picture") + ": " + why);
            return image;
        };
        for (size_t i = 0; i < lk.packages().size(); ++i)
            for (auto* o : lk.package_exports(i)) {
                if (!me::script_decal(o)) continue;
                auto* material = apt::property(o, "DecalMaterial").object();
                if (!material || found.count(material->path())) continue;
                me::MarkPicture picture;
                std::string why;
                if (me::mark_picture(lk, o, material, load, picture, why)) found.emplace(material->path(), std::move(picture));
                else left[material->path()] = why;
            }
    }
    for (const auto& one : found) left.erase(one.first);
    std::vector<me::MarkPicture> all, shines;
    std::ostringstream list;
    const auto cells = [](size_t count) { int across = 1; while (size_t(across) * across < count) across *= 2; return across; };
    for (auto& [path, picture] : found) {
        std::printf("mark %s %s %.3f to %.3f\n", path.c_str(), picture.shines ? "adds" : "factor", picture.least, picture.most);
        // One that leaves the wall as it is has no cell.
        const bool nothing = picture.shines ? picture.most < .002f : picture.least > .998f && picture.most < 1.002f;
        auto& sheet = picture.shines ? shines : all;
        list << path << '\t' << (nothing ? -1 : int(sheet.size()));
        if (picture.shines && !nothing) list << '\t' << picture.power;
        list << '\n';
        if (!nothing) sheet.push_back(std::move(picture));
    }
    for (const auto& [path, why] : left) std::printf("left %s: %s\n", path.c_str(), why.c_str());
    const int across = cells(all.size());
    bool brightens = false;
    float gain = 0;
    std::string why;
    const auto sheet = me::mark_sheet(all, across, &brightens);
    if (!write_vita_texture(sheet, (output / "marks.vtex").string(), &why)) throw std::runtime_error("marks.vtex: " + why);
    std::ostringstream head;
    head << "sheet\t" << across << '\t' << brightens << '\n';
    if (!shines.empty()) {
        const auto light = me::shine_sheet(shines, cells(shines.size()), &gain);
        if (!write_vita_texture(light, (output / "shines.vtex").string(), &why)) throw std::runtime_error("shines.vtex: " + why);
        head << "shines\t" << cells(shines.size()) << '\t' << gain << '\n';
    }
    std::ofstream(output / "marks.tsv", std::ios::binary) << head.str() << list.str();
    std::printf("marks %zu that shine, up to %.3f\n", shines.size(), gain);
    std::printf("marks %zu on a sheet of %d cells a row, %d a side, %s\n", all.size(), across, across * me::kMarkCell, brightens ? "brightens" : "darkens");
}

int main(int argc, char** argv) try {
    campaign::take_chapter_table(argc, argv);
    if (argc >= 5 && std::string(argv[1]) == "--marks") {
        cook_marks(argv[2], argv[3], {argv + 4, argv + argc});
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "--cast") {
        cook_cast(argv[2], argv[3], argv[4]);
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "--body-census") return body_census(argv[2], argv[3], argv[4]);
    if (argc == 5 && std::string(argv[1]) == "--bots") {
        cook_bots(argv[2], argv[3], argv[4]);
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "--check-weapons") return check_weapons(argv[2], argv[3], argv[4]);
    if (argc >= 5 && std::string(argv[1]) == "--crowd") {
        cook_crowd(argv[2], argv[3], {argv + 4, argv + argc});
        return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "--cast-list") {
        write_cast_list(argv[2]);
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "--sp01") {
        const std::string data = argv[2], stage = argv[3], output = argv[4];
        const auto levels = sp01::read_levels(stage + "/zone0.levels");
        MeRuntime runtime;
        sp01::boot(runtime, data, stage + "/plain", levels, "INT");

        Actor faith{"faith", {{"faith-upper.vsk"}, {"faith-lower.vsk"}}};
        Actor celeste{"celeste", {{"celeste.vsk"}}};
        discover(runtime.linker, faith, celeste, true);
        faith.require_locomotion = false;
        celeste.require_locomotion = false;
        celeste.clip_names = {"sp01_celeste01_loop"};
        celeste.clip_files["sp01_celeste01_loop"] = "celeste-stand.van";

        const Sp01FactoryAssets assets = inspect_sp01_factories(runtime.linker);
        Actor patrol{"cop-patrol",
                     {{"cop-patrol.vsk", assets.patrol_body, {assets.patrol_head2}},
                      {"cop-patrol-head4.vsk", assets.patrol_body, {assets.patrol_head4}},
                      {"cop-patrol-head5.vsk", assets.patrol_body, {assets.patrol_head5}}},
                     {assets.patrol_set}};
        configure_enemy_clips(patrol);
        Actor swat{"cop-swat", {{"cop-swat.vsk", assets.swat_body}}, {assets.swat_set}};
        configure_enemy_clips(swat);
        Object* helicopter_set = find_export_path(runtime.linker, "AS_SP01_Helicopter.AS_SP01_Helicopter01",
                                                  "Edge_Pt2_Spt");
        if (!exported_asset(helicopter_set)) throw std::runtime_error("missing AS_SP01_Helicopter01 export");
        Actor helicopter{"helicopter", {{"helicopter.vsk", assets.helicopter}}, {helicopter_set}};
        helicopter.require_locomotion = false;
        helicopter.verification_radius = 20000.f;
        helicopter.clip_names = {"sp01_helicopter01_end", "sp01_helicopter01_loop", "sp01_helicopter01_start",
                                 "sp01_helicopter02_end", "sp01_helicopter02_loop", "sp01_helicopter02_start"};
        helicopter.clip_files["sp01_helicopter01_loop"] = "helicopter-hover.van";

        Cook cook(runtime.linker, fs::path(data) / "game/TdGame/CookedPC", output, 256,
                  "SP01 GOG 41238 v536/43 LOD0 (host)");
        cook.lighter_levels = true;
        cook.active_texture_cap = 512;
        cook.actor(faith);
        cook.actor(celeste);
        cook.active_texture_cap = 256;
        const size_t before_mesh = cook.mesh_bytes, before_texture = cook.texture_bytes;
        cook.actor(patrol);
        cook.actor(swat);
        cook.allow_missing_diffuse = true;
        cook.actor(helicopter);
        // Their poses are supplied by the active AnimControl track in
        // Edge_Pt2_Spt, including the bag's two tracks on the player clip.
        Part bag{"bag.vsk", find_export_path(runtime.linker, "Bag.SK_Bag", "Edge_Pt2_Spt")};
        Part pigeon{"pigeon.vsk", find_export_path(runtime.linker, "CH_Pigeon.SK_Pigeon", "Edge_Pt2_Spt")};
        cook.allow_missing_diffuse = false;
        // The bag has a separate 28-triangle section with a null slot.
        cook.mesh(bag, find_export_path(runtime.linker, "EngineMaterials.DefaultMaterial", "Engine"));
        cook.mesh(pigeon);
        cook.active_texture_cap = 512;
        cook.weapons(sp01::kArmedTemplates);
        cook.sp01_enemy_mesh_bytes = cook.mesh_bytes - before_mesh;
        cook.sp01_enemy_texture_bytes = cook.texture_bytes - before_texture;
        cook.report << "\nSP01 factory census patrol_head2=" << assets.patrol_head2_count
                    << " patrol_head4=" << assets.patrol_head4_count
                    << " patrol_head5=" << assets.patrol_head5_count
                    << " swat=" << assets.swat_count
                    << " helicopter=" << assets.helicopter_count
                    << "\npatrol_body=" << assets.patrol_body->path()
                    << "\npatrol_head2=" << assets.patrol_head2->path()
                    << "\npatrol_head4=" << assets.patrol_head4->path()
                    << "\npatrol_head5=" << assets.patrol_head5->path()
                    << "\nswat_body=" << assets.swat_body->path()
                    << "\nhelicopter=" << assets.helicopter->path()
                    << "\npatrol_animset=" << assets.patrol_set->path()
                    << "\nswat_animset=" << assets.swat_set->path()
                    << "\nhelicopter_animset=" << helicopter_set->path() << '\n';
        // The start of bodies.list. How many men each zone makes comes from --bots.
        std::vector<vita::MeCookedBody> bodies;
        for (const auto* actor : {&patrol, &swat})
            for (const auto& part : actor->parts)
                bodies.push_back({Cook::lower_path(part.object), Cook::lower_path(part.attachments.empty() ? nullptr : part.attachments[0]),
                                  part.file, "-", 0});
        vita::write_me_cooked_bodies(output, bodies);
        cook.finish(true);
        return 0;
    }
    const bool weapons_only = argc == 4 && std::string(argv[1]) == "--sp00-weapons";
    if ((argc != 3 && !weapons_only) || (argc == 3 && std::string(argv[1]) == "--cast")) {
        std::fprintf(stderr, "usage: me_cook_characters <data root> <output directory>\n"
                             "       me_cook_characters --sp00-weapons <data root> <output directory>\n"
                             "       me_cook_characters --cast <data root> <zone with plain/> <characters directory>\n"
                             "       me_cook_characters --bots <data root> <zone with plain/> <characters directory>\n"
                             "       me_cook_characters --check-weapons <data root> <zone with plain/> <characters directory>\n"
                             "       me_cook_characters --cast-list <characters directory with cast-*.tsv>\n"
                             "       me_cook_characters --marks <data root> <characters directory> <zones with plain/>\n"
                             "       me_cook_characters --sp01 <data root> <sp01 stage> <output directory>\n");
        return 2;
    }
    MeRuntime runtime;
    auto log = [](const std::string& s) { std::puts(s.c_str()); };
    const auto* data = argv[weapons_only ? 2 : 1];
    if (!runtime.boot(data, "INT", log, MeRuntime::Use::OfflineCook)) return 1;
    if (weapons_only) {
        Cook cook(runtime.linker, fs::path(data) / "game/TdGame/CookedPC", argv[3],
                  512, "SP00 tutorial weapons", false);
        cook.weapons({"TdGame.AITemplate_Tutorial"});
        std::puts(cook.report.str().c_str());
        return 0;
    }
    Actor faith{"faith", {{"faith-upper.vsk"}, {"faith-lower.vsk"}}};
    Actor celeste{"celeste", {{"celeste.vsk"}}};
    discover(runtime.linker, faith, celeste);
    Cook cook(runtime.linker, fs::path(data) / "game/TdGame/CookedPC", argv[2]);
    cook.actor(faith);
    cook.actor(celeste);
    cook.weapons({"TdGame.AITemplate_Tutorial"});
    cook.finish();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_cook_characters: %s\n", e.what());
    return 1;
}
