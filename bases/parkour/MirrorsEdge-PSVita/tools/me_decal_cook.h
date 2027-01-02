// Signs, stripes and dirt. Use cached receivers when present, otherwise project onto the level at cook time.
// docs/engine/rule-decals-from-stored-pieces.md
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include "core/material.h"
#include "core/me_decal_marks.h"
#include "core/me_placement.h"
#include "core/mesh.h"
#include "core/props.h"
#include "me_ad_material.h"
#include "me_diffuse_material.h"
#include "vita/scene_file.h"

namespace amr::me {

inline Vec3 decal_vector(Object* obj, const char* name) {
    const auto p = apt::property(obj, name);
    return p.data ? p.as<Vec3>(PropKind::Struct) : Vec3{};
}
inline bool decal_flag(Object* obj, const char* name) {
    const auto* p = obj && obj->cls && obj->props ? obj->cls->find_prop(names().make(name)) : nullptr;
    return p && p->pk == PropKind::Bool && bool_get(p, obj->props + p->offset);
}

// The picture of a decal that multiplies the frame holds the root of its factor, see vita/decal.h. A factor above one: no
// picture holds that. The part that all colours share then goes to the alpha, up to one, and the rest to the colour. So
// "leave the frame alone" stays exact, and the largest root is two.
// It starts from the values before compression: the steps of BC1 would tint what the decal leaves alone.
inline void write_roots(TextureData& image, std::vector<float> linear, bool brightens) {
    for (auto& m : image.mips) {
        const int w = m.width, h = m.height;
        const auto at = [&](int x, int y, int k) {
            return linear.at((size_t(std::min(h - 1, y)) * w + std::min(w - 1, x)) * 3 + k);
        };
        const size_t step = brightens ? 16 : 8;
        std::vector<uint8_t> data;
        for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 4) {
            uint8_t colour[16][3], shared[16];
            for (int i = 0; i < 16; ++i) {
                float root[3];
                for (int k = 0; k < 3; ++k) root[k] = std::sqrt(at(bx + i%4, by + i/4, k));
                const float a = brightens ? std::min({root[0], root[1], root[2], 1.f}) : 0;
                shared[i] = uint8_t(std::lround(255 * a));
                for (int k = 0; k < 3; ++k) colour[i][k] = uint8_t(std::lround(255 * std::min(root[k] - a, 1.f)));
            }
            data.resize(data.size() + step);
            if (brightens) encode_bc3_alpha(shared, &data[data.size() - step]);
            encode_bc1_block(colour, &data[data.size() - 8]);
        }
        m.data = std::move(data);
        m.bulk_count = m.bulk_size = int(m.data.size());
        std::vector<float> next;
        for (int y = 0; y < h / 2; ++y) for (int x = 0; x < w / 2; ++x) for (int k = 0; k < 3; ++k)
            next.push_back((at(2*x, 2*y, k) + at(2*x + 1, 2*y, k) + at(2*x, 2*y + 1, k) + at(2*x + 1, 2*y + 1, k)) / 4);
        linear = std::move(next);
    }
    image.format = brightens ? TextureFormat::DXT5 : TextureFormat::DXT1;
}

struct DecalFactor {
    bool valid = false, brightens = false;
    TextureData image;
    MaterialCoordinates uv;
};
template<class Load>
DecalFactor bake_decal_factor(const graph::Program& p, const Load& load, int limit, const RenderMesh* mesh,
                              unsigned first, unsigned count, std::string& rule) {
    if (!p.complete() || p.color < 0 || p.emitter || (graph::streams(p,4) & graph::view_input)) {
        rule += " diagnostic=" + (p.error.empty() ? "decal-colour" : p.error);
        return {};
    }
    std::vector<float> linear;
    auto out = graph::bake(p, load, limit, mesh, first, count, graph::scalar(1), false, true, 0, .5f, &linear);
    const float most = std::max({out.peak[0], out.peak[1], out.peak[2]});
    const bool brightens = out.valid && most > 1.001f;
    // A painted line is one colour: no texture, no coordinate, so the bake leaves no picture. It gets the smallest one.
    if (out.valid && out.image.mips.empty()) {
        linear.clear();
        for (int i = 0; i < 16; ++i) linear.insert(linear.end(), out.solid.begin(), out.solid.begin() + 3);
        out.image = encode_linear_bc1("Graph", linear, 4, 4);
    }
    if (out.valid) write_roots(out.image, std::move(linear), brightens);
    if (!out.valid) {
        rule += " diagnostic=decal-picture";
        return {};
    }
    rule += " decal-factor";
    if (brightens) {
        char text[48];
        std::snprintf(text, sizeof text, " brightens=%.3g", most);
        rule += text;
    }
    return {true, brightens, std::move(out.image), out.uv};
}
inline void decal_look(vita::SceneMaterial& mat) {
    mat.flags = vita::SceneMaterial::kBaseTint | vita::kMaterialVertexLight;
    std::fill_n(mat.loi_color, 3, 1.f);
}

// `Cook` has lk, scene, emit() and look_of(material). `Pose` is the place of a component in the level.
template<class Cook, class Pose>
struct LevelDecals {
    struct Decal {
        Object *component, *material;
        MeDecalPiece piece;
        bool world_space = false;
        int lightmap = -1;
        std::vector<std::array<float,2>> light_uv;
    };
    Cook& cook;
    std::map<Object*, std::vector<Decal>> on;  // by the surface that they lie on
    std::list<RenderMesh> meshes;
    std::ofstream list;
    std::function<void(const std::vector<Object*>&)> drawn;  // after a draw, with the surfaces that it lies on
    bool drawing = false;  // the material is for a decal
    std::map<Object*, int> limits;
    std::set<int> brightening;  // materials
    int draws = 0, left = 0;
    size_t triangles = 0;
    float worst_uv = 0;
    int sides[2][2]{};  // triangles by surface and by the side they face

    explicit LevelDecals(Cook& c) : cook(c) {}
    template<class Path> void open(const Path& path) {
        list.exceptions(std::ios::failbit | std::ios::badbit);
        list.open(path);
        list << "level\texport\tmaterial\tx\ty\tz\ttriangles\twhere\n";
    }

    static float number(Object* obj, const char* name, float fallback) {
        const auto p = apt::property(obj, name);
        return p.data ? p.as<float>(PropKind::Float) : fallback;
    }

    void leave(Object* component, const std::string& why) {
        ++left;
        const auto* mat = apt::property(component, "DecalMaterial").object();
        const auto at = decal_vector(component, "HitLocation");
        list << component->package->name() << '\t' << component->export_index + 1 << '\t'
                   << (mat ? mat->path() : "-") << '\t' << at.x << '\t' << at.y << '\t' << at.z << "\t0\t" << why << '\n';
    }

    // With no cached receiver the PC searches the decal's level at attach time (0x00fc73f0).
    // Visit the triangles while the scene cook already has each receiver's render geometry.
    struct Projection {
        Object *component, *material;
        DecalFrame frame;
        Vec3 span;
        float angle, tile_x, tile_y, offset_x, offset_y;
        bool meshes, bsp, both, lit, placed = false;
        Object* target = nullptr;

        bool near(const Vec3 p[3]) const {
            for (auto k : {&Vec3::x, &Vec3::y, &Vec3::z}) {
                const float a = frame.location.*k, r = span.*k;
                if (std::min({p[0].*k,p[1].*k,p[2].*k}) > a+r ||
                    std::max({p[0].*k,p[1].*k,p[2].*k}) < a-r) return false;
            }
            return true;
        }
    };
    std::map<Package*, std::vector<Projection>> pending;

    void project_later(Object* c, Object* mat, bool lit) {
        const DecalFrame f{decal_vector(c,"HitLocation"), decal_vector(c,"HitNormal"),
                           decal_vector(c,"HitTangent"), decal_vector(c,"HitBinormal"),
                           number(c,"Width",200), number(c,"Height",200), number(c,"NearPlane",0), number(c,"FarPlane",0)};
        if (!(f.width > 0 && f.height > 0 && f.far_plane > f.near_plane))
            return leave(c, "invalid projection frame");
        if (!decal_flag(c,"bStaticDecal") || apt::property(c,"FilterMode").as<uint8_t>(PropKind::Byte) != 0)
            return leave(c, "dynamic or filtered projector");
        const auto reach = [&](float Vec3::*k) {
            return std::abs(f.tangent.*k)*f.width*.5f + std::abs(f.binormal.*k)*f.height*.5f +
                   std::abs(f.normal.*k)*std::max(std::abs(f.near_plane),std::abs(f.far_plane)) + .25f;
        };
        pending[c->package].push_back({c, mat, f, {reach(&Vec3::x),reach(&Vec3::y),reach(&Vec3::z)},
            number(c,"BackfaceAngle",0), number(c,"TileX",1), number(c,"TileY",1),
            number(c,"OffsetX",0), number(c,"OffsetY",0), decal_flag(c,"bProjectOnStaticMeshes"),
            decal_flag(c,"bProjectOnBSP"), decal_flag(c,"bProjectOnBackfaces"), lit, false,
            apt::property(c,"HitComponent").object()});
    }

    // A clipped BSP corner still samples the same point on the receiver's baked light chart.
    static std::array<float,2> chart_at(const Vec3& p, const RenderVertex& a, const RenderVertex& b, const RenderVertex& c) {
        const auto sub = [](Vec3 u, Vec3 v) { return Vec3{u.x-v.x,u.y-v.y,u.z-v.z}; };
        const auto dot = [](Vec3 u, Vec3 v) { return double(u.x)*v.x + double(u.y)*v.y + double(u.z)*v.z; };
        const auto u = sub(b.pos,a.pos), v = sub(c.pos,a.pos), q = sub(p,a.pos);
        const double uu = dot(u,u), uv = dot(u,v), vv = dot(v,v), den = uu*vv - uv*uv;
        if (!(den > 0)) throw std::runtime_error("degenerate BSP receiver");
        const float x = float((vv*dot(q,u) - uv*dot(q,v))/den), y = float((uu*dot(q,v) - uv*dot(q,u))/den);
        return {a.u2 + x*(b.u2-a.u2) + y*(c.u2-a.u2), a.v2 + x*(b.v2-a.v2) + y*(c.v2-a.v2)};
    }

    void project(Object* receiver, const std::vector<RenderVertex>& vertices, const std::vector<uint32_t>& indices,
                 size_t first, size_t count, const Pose* pose, int chart = -1) {
        if (!receiver || pending.empty()) return;
        auto found = pending.find(receiver->package);
        if (found == pending.end() || !decal_flag(receiver,"bAcceptsDecals") ||
            !decal_flag(receiver,"bAcceptsDecalsDuringGameplay")) return;
        const bool hidden = decal_flag(receiver,"HiddenGame") || decal_flag(receiver->outer,"bHidden");
        std::vector<DecalCorner> cut;
        for (size_t i = first; i+2 < first+count; i+=3) {
            Vec3 p[3];
            for (int j=0; j<3; ++j) {
                const auto& v = vertices.at(indices.at(i+j));
                p[j] = pose ? pose->point(v.pos) : v.pos;
            }
            // PC static meshes have inward winding. BSP stores its plane normal separately.
            if (pose && pose->mirrored) std::swap(p[1],p[2]);
            for (auto& d : found->second) {
                if ((d.target && d.target != receiver) || !(pose ? d.meshes : d.bsp) ||
                    (d.lit && chart < 0) || !d.near(p) ||
                    (hidden && !decal_flag(d.component,"bProjectOnHidden"))) continue;
                Vec3 normal = vertices[indices[i]].normal;
                if (pose) {
                    const Vec3 a{p[2].x-p[0].x,p[2].y-p[0].y,p[2].z-p[0].z};
                    const Vec3 b{p[1].x-p[0].x,p[1].y-p[0].y,p[1].z-p[0].z};
                    normal = {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
                    const float length = std::sqrt(normal.x*normal.x+normal.y*normal.y+normal.z*normal.z);
                    if (!(length > 0)) continue;
                    normal = {normal.x/length,normal.y/length,normal.z/length};
                }
                if (!me_decal_faces(d.frame,normal,d.angle,d.both) || !me_decal_meets(d.frame,p)) continue;
                cut.clear();
                me_decal_cut(d.frame,p,cut);
                if (cut.empty()) continue;
                const int lightmap = d.lit ? chart : -1;
                auto& parts = on[receiver];
                auto part = std::find_if(parts.begin(),parts.end(),[&](const Decal& a) {
                    return a.component == d.component && a.lightmap == lightmap;
                });
                if (part == parts.end()) {
                    parts.push_back({d.component,d.material,{},true,lightmap,{}});
                    part = std::prev(parts.end());
                    part->piece.receiver = receiver;
                }
                auto& mesh = part->piece;
                if (mesh.points.size()+cut.size() > 65535) throw std::runtime_error("decal exceeds local index limit");
                for (const auto& v : cut) {
                    mesh.indices.push_back(uint16_t(mesh.points.size()));
                    mesh.points.push_back(v.at);
                    if (d.lit) part->light_uv.push_back(chart_at(v.at,vertices[indices[i]],vertices[indices[i+1]],vertices[indices[i+2]]));
                    mesh.uvs.push_back({.5f+d.offset_x+(v.u-.5f)*d.tile_x,.5f+d.offset_y+(v.v-.5f)*d.tile_y});
                }
                d.placed = true;
            }
        }
    }

    // Reads the decals of the level before its surfaces, so that a decal on glass can follow the glass.
    void find(Object* component) {
        if (!component || !component->cls || component->export_index < 0 || !me_placed_actor(component->outer) ||
            !apt::is_a(component, "DecalComponent") || !apt::is_a(component->outer, "DecalActor")) return;
        if (decal_flag(component->outer, "bHidden") || decal_flag(component, "HiddenGame")) return leave(component, "hidden");
        auto* mat = apt::property(component, "DecalMaterial").object();
        if (!mat) return leave(component, "no material");
        std::vector<MeDecalPiece> pieces;
        std::string why;
        if (!read_me_decal(cook.lk, component, &pieces, &why)) throw std::runtime_error(component->path() + ": " + why);
        // Attach (0x00fc79ea) tests the number of receivers, even when a cached receiver has no indices.
        if (!pieces.empty()) {
            pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [](const auto& p) { return p.indices.empty(); }), pieces.end());
            if (pieces.empty()) return leave(component, "cached receivers have no triangles");
        }
        const auto blend = cook.look_of(mat).blend;
        const auto model = apt::property(base_of(mat), "LightingModel");
        const bool unlit = model.data && model.as<uint8_t>(PropKind::Byte) == 2;
        // Opaque and masked decals use the receiver's lightmap. Only BSP supplies its chart here.
        if (pieces.empty() && !unlit && (blend == MaterialBlend::Opaque || blend == MaterialBlend::Masked) &&
            decal_flag(component,"bProjectOnBSP") && !decal_flag(component,"bProjectOnStaticMeshes"))
            return project_later(component, mat, true);
        if ((blend != MaterialBlend::Modulate && blend != MaterialBlend::Translucent) || !unlit)
            return leave(component, "takes light or is solid");
        if (pieces.empty()) return project_later(component, mat, false);
        for (auto& p : pieces) on[p.receiver].push_back({component, mat, std::move(p), false, -1, {}});
    }

    // The material at the end of a chain of instances.
    static Object* base_of(Object* mat) {
        for (int i = 0; i < 16 && mat && !apt::is_a(mat, "Material"); ++i) mat = apt::property(mat, "Parent").object();
        return mat;
    }

    // The usual limit counts the long side. A line of letters, eight times as long as high, would keep 16 texels of
    // height: its strokes are then one texel wide and fade away. Such a picture keeps 64 texels on its short side, and 512
    // at most on the long one, but only when it loses by the usual size: a long stain does not.
    int limit_of(Object* mat) {
        const int usual = cook.max_diffuse;
        auto [it, fresh] = limits.emplace(mat, usual);
        if (!fresh) return it->second;
        for (auto* layer : graph::Compiler(mat, graph::Settings{}).compile(cook.look_of(mat).blend).textures) {
            const ads::Plane small(cook.source(layer, usual));
            const int side = std::min(small.w, small.h);
            if (side >= 64 || std::max(small.w, small.h) < usual) continue;
            const int want = std::min(512, usual * 64 / side);
            const ads::Plane large(cook.source(layer, want));
            double sum = 0;
            for (int y = 0; y < large.h; ++y) for (int x = 0; x < large.w; ++x) {
                float most = 0;
                for (int k = 0; k < 4; ++k)
                    most = std::max(most, std::abs(large.at(x, y, k) - small.sample((x + .5f) / large.w, (y + .5f) / large.h, k)));
                sum += most * most;
            }
            const double loss = std::sqrt(sum / (double(large.w) * large.h));
            std::printf("decal picture %s %dx%d or %dx%d loss %.3f\n", layer->path().c_str(), small.w, small.h, large.w, large.h, loss);
            if (loss > .1) it->second = std::max(it->second, want);
        }
        return it->second;
    }

    // One draw for the pieces of a decal. `binding` is the moving thing they go with.
    void emit(const std::vector<const Decal*>& parts, uint32_t flags, int32_t binding) {
        auto& mesh = meshes.emplace_back();
        const int lightmap = parts.front()->lightmap;
        mesh.num_tex_coords = lightmap >= 0 ? 2 : 1;
        auto* component = parts.front()->component;
        const auto vec = [&](const char* name) { return decal_vector(component, name); };
        const auto at = vec("HitLocation"), n = vec("HitNormal"), t = vec("HitTangent"), b = vec("HitBinormal");
        const auto dot = [](const Vec3& p, const Vec3& q) { return p.x*q.x + p.y*q.y + p.z*q.z; };
        const float scale[2] = {number(component,"TileX",1) / number(component,"Width",200), number(component,"TileY",1) / number(component,"Height",200)};
        const float shift[2] = {number(component,"OffsetX",0) + .5f, number(component,"OffsetY",0) + .5f};
        for (const auto* part : parts) {
            const bool bsp = part->piece.receiver->cls->name == names().make("ModelComponent");
            const auto pose = bsp || part->world_space ? nullptr : std::make_unique<Pose>(part->piece.receiver);
            const auto first = uint32_t(mesh.vertices.size());
            for (size_t i = 0; i < part->piece.points.size(); ++i) {
                const auto& p = part->piece.points[i];
                RenderVertex v;
                v.pos = part->world_space ? p : bsp ? Vec3{at.x - p.x*n.x + p.y*t.x + p.z*b.x, at.y - p.x*n.y + p.y*t.y + p.z*b.y,
                                   at.z - p.x*n.z + p.y*t.z + p.z*b.z} : pose->point(p);
                v.u = part->piece.uvs[i][0];
                v.v = part->piece.uvs[i][1];
                if (lightmap >= 0) {
                    v.u2 = part->light_uv.at(i)[0];
                    v.v2 = part->light_uv.at(i)[1];
                }
                // The file holds each corner twice: its place, and its place in the picture. They must agree.
                const Vec3 d{v.pos.x - at.x, v.pos.y - at.y, v.pos.z - at.z};
                worst_uv = std::max({worst_uv, std::fabs(shift[0] - dot(d,t)*scale[0] - v.u),
                                           std::fabs(shift[1] - dot(d,b)*scale[1] - v.v)});
                mesh.vertices.push_back(v);
            }
            for (size_t i = 0; i + 2 < part->piece.indices.size(); i += 3) {
                uint32_t c[3];
                for (int k = 0; k < 3; ++k) c[k] = first + part->piece.indices[i + k];
                if (pose && pose->mirrored) std::swap(c[1], c[2]);
                const auto &p = mesh.vertices[c[0]].pos, &q = mesh.vertices[c[1]].pos, &r = mesh.vertices[c[2]].pos;
                const Vec3 e{q.x-p.x, q.y-p.y, q.z-p.z}, f{r.x-p.x, r.y-p.y, r.z-p.z};
                const float side = dot({e.y*f.z - e.z*f.y, e.z*f.x - e.x*f.z, e.x*f.y - e.y*f.x}, n);
                ++sides[bsp][side > 0];
                mesh.indices.insert(mesh.indices.end(), {c[0], c[1], c[2]});
            }
        }
        const auto count = uint32_t(mesh.indices.size());
        const auto level = component->package->name();
        auto& scene = cook.scene;
        const auto first_vertex = scene.vertices.size();
        drawing = true;
        const int usual = std::exchange(cook.max_diffuse, limit_of(parts.front()->material));
        MeLightMap chart;
        chart.type = MeLightMap::Type::Atlas;
        cook.emit(level, mesh.vertices, mesh.indices, 0, count, parts.front()->material, nullptr,
                  lightmap >= 0 ? &chart : nullptr, 1, &mesh);
        cook.max_diffuse = usual;
        drawing = false;
        auto& draw = scene.draws.back();
        draw.flags = vita::kSceneDecal | flags | (brightening.count(draw.material_index) ? vita::kSceneDecalBrightens : 0);
        draw.binding_index = binding;
        if (lightmap >= 0) draw.lightmap_index = lightmap;
        if (scene.materials.at(draw.material_index).flags & vita::kMaterialVertexLight) {
            const auto one = float_to_half(1.f);
            const uint16_t white[4] = {one, one, one, one};
            for (size_t i = first_vertex; i < scene.vertices.size(); ++i)
                std::memcpy(reinterpret_cast<uint8_t*>(&scene.vertices[i]) + 16, white, sizeof white);
        }
        if (drawn) {
            std::vector<Object*> surfaces;
            for (const auto* part : parts) surfaces.push_back(part->piece.receiver);
            drawn(surfaces);
        }
        ++draws;
        triangles += count / 3;
        const auto p = vec("HitLocation");
        list << level << '\t' << component->export_index + 1 << '\t' << parts.front()->material->path() << '\t'
                   << p.x << '\t' << p.y << '\t' << p.z << '\t' << count / 3 << '\t'
                   << (binding >= 0 ? "moves with " + scene.bindings[binding].actor :
                       flags & vita::kSceneDecalOnGlass ? "on glass " + parts.front()->piece.receiver->path() : "on a wall") << '\n';
    }

    // The decals on a mesh that moves, or that is glass, follow its draws. The others wait for rest().
    void follow(Object* receiver, size_t first_draw, int32_t binding) {
        const auto it = on.find(receiver);
        if (it == on.end()) return;
        auto& scene = cook.scene;
        const bool glass = std::any_of(scene.draws.begin() + first_draw, scene.draws.end(), [&](const auto& d) {
            return scene.materials.at(d.material_index).flags &
                (vita::kMaterialTranslucent | vita::kMaterialAdditive | vita::kMaterialModulate);
        });
        if (binding < 0 && !glass) return;
        const uint32_t hidden = scene.draws.back().flags & vita::kSceneInitiallyHidden;
        const auto parts = std::move(it->second);
        on.erase(it);
        for (const auto& part : parts) emit({&part}, (glass ? vita::kSceneDecalOnGlass : 0) | hidden, binding);
    }

    void rest() {
        for (const auto& entry : pending) for (const auto& d : entry.second)
            if (!d.placed) leave(d.component, "no receiving triangles");
        std::map<std::tuple<std::string, int, int>, std::vector<const Decal*>> solid;
        for (const auto& [receiver, parts] : on) for (const auto& part : parts) {
            if (!receiver) { leave(part.component, "its surface is not in the file"); continue; }
            solid[{part.component->package->name(), part.component->export_index, part.lightmap}].push_back(&part);
        }
        for (auto& [key, parts] : solid) {
            std::sort(parts.begin(), parts.end(), [](const Decal* a, const Decal* b) {
                return a->piece.receiver->export_index < b->piece.receiver->export_index;
            });
            emit(parts, 0, -1);
        }
        list.close();
        std::printf("decals draws=%d triangles=%zu left=%d worst_uv=%.4f sides mesh %d/%d bsp %d/%d\n", draws,
                    triangles, left, worst_uv, sides[0][0], sides[0][1],
                    sides[1][0], sides[1][1]);
        if (worst_uv > .02f) throw std::runtime_error("a decal is not where its picture says");
    }
};
}  // namespace amr::me
