// Host tool: the level's skeletal actors (the orphanage children and every
// other SkeletalMeshActor the Vita does not draw), their components, meshes,
// materials, AnimTrees and AnimSets, and the converter that writes their
// meshes and animations as the same VSK1/VAN1 files `amr_skel` writes for
// Alice (`docs/SKELETAL.md`).
//
//   amr_npc --packages DIR --levels Pkg... [--tfc DIR] [--ps3] [--out DIR] [--convert]
//           [--combat | --cin121b] [--no-textures] [--find Substr]
//
// Census mode links the base packages and every level package, instantiates
// them and prints one block per skeletal actor. `--convert` also writes
// `amr-data/vita-npc/` (game data, never in git): one .vsk per unique mesh, a
// .van per actor animation, the .vtex its materials name, and npc.manifest.
// --convert --cin121b exports just the W1 meeting to its own --out directory.
// The two Cat meshes share both clips. Alice uses the existing Wonderland VSK.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/anim.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/mesh.h"
#include "core/package.h"
#include "core/props.h"
#include "core/skelmesh.h"
#include "core/texture.h"
#include "host/vsk_write.h"

using namespace amr;

namespace {

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};

struct Options {
    std::string packages = "../amr-data/packages";
    std::string tfc = "../mac-run/game/AliceGame/CookedXenon";
    std::string out = "../amr-data/vita-npc";
    std::vector<std::string> levels;
    std::vector<std::string> finds;
    std::vector<std::string> dumps;
    bool convert = false;
    bool combat = false;
    bool cin121b = false;
    bool ps3 = false;
    bool list_classes = false;
    bool textures = true;
    int cap = 512;
};

bool file_exists(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool class_is(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}

bool class_starts(const Object* o, const char* prefix) {
    if (!o || !o->cls) return false;
    const std::string n = names().str(o->cls->name);
    return n.rfind(prefix, 0) == 0;
}

bool reflection_texture(const std::string& rule, const Object* texture);

// Shipping shader caches sometimes strip the material expression objects.
// In that case accept a single conventionally named diffuse from the same
// cooked group. Never guess among multiple candidates, use a normal/specular
// texture or a reflection/environment map (even one named *_DM), or reach
// into an unrelated package.
Object* group_diffuse(const Linker& lk, const Object* material) {
    if (!material || !material->outer) return nullptr;
    Object* diffuse = nullptr;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || o->outer != material->outer || !class_is(o, "Texture2D"))
            continue;
        std::string name = names().str(o->name);
        for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        const auto ends = [&](const char* suffix) {
            const size_t n = std::strlen(suffix);
            return name.size() > n && name.compare(name.size() - n, n, suffix) == 0;
        };
        if (!ends("_dm") && !ends("_dma")) continue;
        if (reflection_texture(std::string(), o)) continue;
        if (diffuse && diffuse->name != o->name) return nullptr;
        diffuse = o;
    }
    return diffuse;
}

Property* find_prop(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

bool prop_bool(Object* o, const char* name, bool def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return def;
    return bool_get(p, o->props + p->offset);
}

float prop_float(Object* o, const char* name, float def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

int32_t prop_int(Object* o, const char* name, int32_t def) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return def;
    if (p->pk == PropKind::Int) {
        int32_t v;
        std::memcpy(&v, o->props + p->offset, 4);
        return v;
    }
    if (p->pk == PropKind::Byte) return int32_t(o->props[p->offset]);
    return def;
}

Name prop_name(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Name || !o->props) return Name{};
    Name n;
    std::memcpy(&n, o->props + p->offset, sizeof n);
    return n;
}

Object* prop_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class)
        return nullptr;
    Object* r = nullptr;
    std::memcpy(&r, o->props + p->offset, sizeof r);
    return r;
}

ScriptArray* prop_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !o->props) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}

Object* array_object(ScriptArray* a, int i) {
    if (!a || !a->data || i < 0 || i >= a->num) return nullptr;
    return reinterpret_cast<Object* const*>(a->data)[i];
}

bool struct_vec(Object* o, const char* name, float out[3]) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !o->props || p->size() < 12) return false;
    std::memcpy(out, o->props + p->offset, 12);
    return true;
}

bool struct_rot(Object* o, const char* name, int out[3]) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !o->props || p->size() < 12) return false;
    std::memcpy(out, o->props + p->offset, 12);
    return true;
}

std::string obj_path(const Object* o) { return o ? o->path() : std::string("None"); }

bool load_rigid_mesh(Linker& lk, Object* asset, SkelMesh* out, std::string* error) {
    RenderMesh mesh;
    if (!load_static_mesh(lk, asset, &mesh, error)) return false;
    if (mesh.vertices.size() > 65536) {
        *error = "static weapon exceeds VSK1's 16-bit vertex index range";
        return false;
    }
    out->name = mesh.name;
    out->bones.push_back({"Root", -1, {}});
    for (const auto& v : mesh.vertices) {
        SkelVertex rigid;
        rigid.pos = v.pos;
        rigid.normal = v.normal;
        rigid.tangent = v.tangent;
        rigid.u = v.u;
        rigid.v = v.v;
        rigid.weight[0] = 255;
        out->vertices.push_back(rigid);
    }
    out->indices.assign(mesh.indices.begin(), mesh.indices.end());
    for (const auto& section : mesh.sections) {
        const auto slot = int32_t(out->materials.size());
        out->materials.push_back(section.material);
        out->sections.push_back({section.material, slot, section.first_index, section.index_count});
    }
    out->ok = true;
    return true;
}

Object* component_asset(Object* component) {
    if (auto* mesh = prop_object(component, "SkeletalMesh")) return mesh;
    return prop_object(component, "StaticMesh");
}

// UE rotation order in the cooked level is (pitch, yaw, roll); only yaw is
// used for the NPC placement (the actors are upright).
struct ActorPose {
    float loc[3] = {0, 0, 0};
    int rot[3] = {0, 0, 0};
    float draw_scale = 1.0f;
    float scale3d[3] = {1, 1, 1};
};

ActorPose actor_pose(Object* a) {
    ActorPose p;
    struct_vec(a, "Location", p.loc);
    struct_rot(a, "Rotation", p.rot);
    p.draw_scale = prop_float(a, "DrawScale", 1.0f);
    struct_vec(a, "DrawScale3D", p.scale3d);
    return p;
}

Object* skeletal_component(Object* a) {
    Object* comp = prop_object(a, "SkeletalMeshComponent");
    if (comp) return comp;
    if (ScriptArray* comps = prop_array(a, "Components"))
        for (int i = 0; i < comps->num; ++i) {
            Object* c = array_object(comps, i);
            if (class_is(c, "SkeletalMeshComponent")) return c;
        }
    return nullptr;
}

// --- AnimTree walk ----------------------------------------------------------
struct TreeNode {
    Object* object = nullptr;
    std::string cls;
    std::string name;
    std::string seq;      // SeqName / AnimSeqName, may be empty
    bool playing = false;
    bool looping = false;
    float rate = 1.0f;
    int weight = 0;
};

struct TreeInventory {
    std::map<std::string, int> classes;
    std::vector<TreeNode> nodes;  // AnimNodeSequence-like nodes only
    int total = 0;
};

void collect_tree(Object* root, TreeInventory* inv) {
    std::vector<Object*> queue{root};
    std::unordered_set<Object*> seen;
    seen.insert(root);
    auto enqueue = [&](Object* o) {
        if (!o || seen.count(o)) return;
        seen.insert(o);
        if (class_starts(o, "AnimNode") || class_starts(o, "Skel") ||
            class_starts(o, "AliceGameAnimNode"))
            queue.push_back(o);
    };
    while (!queue.empty()) {
        Object* node = queue.back();
        queue.pop_back();
        if (node != root) {
            ++inv->total;
            const std::string cls = names().str(node->cls->name);
            inv->classes[cls] += 1;
            if (class_is(node, "AnimNodeSequence") || class_is(node, "AnimNodeSequenceBlendBase") ||
                class_is(node, "AnimNodeSequenceBlendByAim")) {
                TreeNode n;
                n.object = node;
                n.cls = cls;
                n.name = names().str(node->name);
                n.seq = names().str(prop_name(node, "SeqName"));
                if (n.seq.empty() || n.seq == "None")
                    n.seq = names().str(prop_name(node, "AnimSeqName"));
                n.playing = prop_bool(node, "bPlaying", false);
                n.looping = prop_bool(node, "bLooping", false);
                n.rate = prop_float(node, "Rate", 1.0f);
                n.weight = prop_float(node, "NodeTotalWeight", 1.0f) > 0.0f ? 1 : 0;
                inv->nodes.push_back(std::move(n));
            }
        }
        if (!node->props || !node->cls) continue;
        for (Property* p : node->cls->all_props) {
            if (!p) continue;
            const uint8_t* value = node->props + p->offset;
            if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
                Object* o = nullptr;
                std::memcpy(&o, value, sizeof o);
                enqueue(o);
            } else if (p->pk == PropKind::Array) {
                Property* inner = prop_inner(p);
                auto* a = reinterpret_cast<const ScriptArray*>(value);
                if (!inner || !a || !a->data) continue;
                const int32_t stride = prop_element_stride(inner);
                if (stride <= 0) continue;
                if (inner->pk == PropKind::Object || inner->pk == PropKind::Component) {
                    for (int32_t i = 0; i < a->num; ++i) {
                        Object* o = nullptr;
                        std::memcpy(&o,
                                    static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride),
                                    sizeof o);
                        enqueue(o);
                    }
                } else if (inner->pk == PropKind::Struct) {
                    Struct* ss = prop_struct_type(inner);
                    if (!ss) continue;
                    for (int32_t i = 0; i < a->num; ++i) {
                        const uint8_t* e =
                            static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
                        for (Property* q : ss->all_props) {
                            if (!q || (q->pk != PropKind::Object && q->pk != PropKind::Component))
                                continue;
                            Object* o = nullptr;
                            std::memcpy(&o, e + q->offset, sizeof o);
                            enqueue(o);
                        }
                    }
                }
            }
        }
    }
}

// --- textures ---------------------------------------------------------------
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

bool load_texture_image(Object* texture, TextureCacheSet& caches, int max_dim, Image* out,
                        std::string* error) {
    TextureData data;
    if (!load_texture(texture, caches, max_dim, &data, error)) return false;
    if (data.mips.empty()) {
        if (error) *error = "no mip";
        return false;
    }
    std::vector<uint8_t> rgba;
    for (const TextureMip& mip : data.mips) {
        if (!decode_texture_mip(mip, data.format, &rgba, error)) continue;
        out->w = mip.width;
        out->h = mip.height;
        out->rgba = std::move(rgba);
        return true;
    }
    return false;
}

std::string slug(const std::string& s) {
    std::string out;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9');
        out.push_back(ok ? c : '_');
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "mesh" : out;
}

// --- combat material and NPC component dressing ----------------------------

// A texture a reflection/environment expression samples is never the diffuse
// colour, even when it is the only 2D sample the cooked material keeps (the
// Doom grunt materials bind the Vorpal Blade's chrome EnvMap textures there).
bool reflection_texture(const std::string& rule, const Object* texture) {
    std::string key = rule + " " + (texture ? names().str(texture->name) : std::string());
    std::string flat;
    for (char c : key) {
        if (c == ' ' || c == '_') continue;
        flat.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    }
    for (const char* bad : {"envmap", "environmentmap", "reflect", "cube"})
        if (flat.find(bad) != std::string::npos) return true;
    return false;
}

// Rows of an array-of-struct property stored at `owner`.
struct StructRows {
    const Struct* type = nullptr;
    const uint8_t* data = nullptr;
    int32_t num = 0;
    int32_t stride = 0;
    const uint8_t* row(int32_t i) const { return data + size_t(i) * size_t(stride); }
    const Property* field(const char* name) const {
        return type ? type->find_prop(names().make(name)) : nullptr;
    }
    template <typename T>
    T get(int32_t i, const char* name, T def) const {
        const Property* p = field(name);
        if (!p || i < 0 || i >= num) return def;
        if constexpr (std::is_same_v<T, uint8_t>) {
            if (p->pk != PropKind::Byte) return def;
        } else if constexpr (std::is_same_v<T, Object*>) {
            if (p->pk != PropKind::Object && p->pk != PropKind::Component) return def;
        } else if constexpr (std::is_same_v<T, float>) {
            if (p->pk != PropKind::Float) return def;
        } else if constexpr (std::is_same_v<T, int32_t>) {
            if (p->pk != PropKind::Int) return def;
        } else if constexpr (std::is_same_v<T, Name>) {
            if (p->pk != PropKind::Name) return def;
        }
        T v;
        std::memcpy(&v, row(i) + p->offset, sizeof v);
        return v;
    }
    StructRows sub(int32_t i, const char* name) const;
};

StructRows struct_rows(const Property* array, const uint8_t* owner, int32_t owner_size) {
    StructRows r;
    if (!array || array->pk != PropKind::Array || !owner) return r;
    if (array->offset < 0 || owner_size < 0 ||
        size_t(array->offset) + sizeof(ScriptArray) > size_t(owner_size))
        return r;
    const Property* inner = prop_inner(array);
    r.type = inner ? prop_struct_type(inner) : nullptr;
    r.stride = inner ? prop_element_stride(inner) : 0;
    const auto* a = reinterpret_cast<const ScriptArray*>(owner + array->offset);
    if (!r.type || r.stride <= 0 || !a->data || a->num <= 0) return StructRows{};
    r.data = static_cast<const uint8_t*>(a->data);
    r.num = a->num;
    return r;
}

StructRows StructRows::sub(int32_t i, const char* name) const {
    if (i < 0 || i >= num) return StructRows{};
    return struct_rows(field(name), row(i), stride);
}

// Elements of an array-of-object property stored at `owner` (owner_size bytes).
// Only an array whose inner property is an Object/Component/Class reference
// with a pointer-sized stride is read; anything else yields no elements.
std::vector<Object*> object_array(const Property* array, const uint8_t* owner,
                                  int32_t owner_size) {
    std::vector<Object*> out;
    if (!array || array->pk != PropKind::Array || !owner) return out;
    if (array->offset < 0 || owner_size < 0 ||
        size_t(array->offset) + sizeof(ScriptArray) > size_t(owner_size))
        return out;
    const Property* inner = prop_inner(array);
    if (!inner || (inner->pk != PropKind::Object && inner->pk != PropKind::Component &&
                   inner->pk != PropKind::Class) ||
        prop_element_stride(inner) != int32_t(sizeof(Object*)))
        return out;
    const auto* a = reinterpret_cast<const ScriptArray*>(owner + array->offset);
    for (int32_t i = 0; a->data && i < a->num; ++i)
        out.push_back(static_cast<Object* const*>(a->data)[i]);
    return out;
}

// The parts AliceGameKynapsePawn.CustomNPC attaches to a pawn on every spawn:
// a chance-100 row with one mesh candidate (and at most one material list),
// attached by ParentAnimComponent. SkeletalMeshComponent.bTransformFromAnimParent
// defaults to 1, so the part is drawn with the body's transform and the body's
// bone matrices mapped by name: merging its geometry into the body mesh as
// another section is the same image. Random rows (several candidates or
// material lists, chance < 100, exclusive rows) and socket attachments are not
// merged.
struct NpcPart {
    Object* mesh = nullptr;
    std::vector<Object*> materials;  // component Materials override, None keeps the mesh's
    bool operator==(const NpcPart& o) const { return mesh == o.mesh && materials == o.materials; }
};
struct NpcDressing {
    std::vector<Object*> body_materials;
    std::vector<NpcPart> parts;
    std::vector<std::string> skipped;
    bool operator==(const NpcDressing& o) const {
        return body_materials == o.body_materials && parts == o.parts;
    }
};

// Body meshes whose CustomNPC dressing the combat cook applies. Each entry was
// checked against its retail parts in host previews (Wave 1j T4); extend the
// list only after the same check, since a merge changes the mesh's VSK.
bool dressed_combat_mesh(const std::string& path) {
    for (const char* mesh : {"CH_CommE_Grunt.SK_Grunt_Mini", "CH_CommE_Grunt.SK_Grunt_Body"})
        if (path == mesh) return true;
    return false;
}

// Returns the body mesh the pawn's CustomNPC selects (or null without a
// deterministic body row) and fills `out`.
Object* npc_dressing(Object* pawn, NpcDressing* out) {
    const StructRows rows = struct_rows(find_prop(pawn, "NPCAttachmentComponentsArray"),
                                        pawn ? pawn->props : nullptr,
                                        pawn ? pawn->props_size : 0);
    // The candidate each row selects on every spawn: an index, -1 for none
    // (the row's CurrentAttachmentMeshComponentIndex keeps its default), or
    // kRandom when the choice depends on a random draw.
    constexpr int32_t kRandom = -2;
    std::vector<int32_t> selected(size_t(std::max(rows.num, 0)), kRandom);
    Object* body = nullptr;
    for (int32_t i = 0; i < rows.num; ++i) {
        const uint8_t kind = rows.get<uint8_t>(i, "NPCAttachmentComponentType", 0);
        const uint8_t attach = rows.get<uint8_t>(i, "NPCAttachmentComponentAttachType", 0);
        const int32_t chance = rows.get<int32_t>(i, "ComponentChance", 0);
        const int32_t exclusive = rows.get<int32_t>(i, "ExclusiveArrayIndex", -1);
        const StructRows candidates = rows.sub(i, "ComponentSkeletalMeshArray");
        const std::string row_label = "row " + std::to_string(i) + " ";
        const std::string first = obj_path(candidates.get<Object*>(0, "ComponentSkeletalMesh", nullptr));
        if (chance < 100 || candidates.num <= 0) {
            out->skipped.push_back(row_label + first + " (chance " + std::to_string(chance) + ", " +
                                   std::to_string(candidates.num) + " meshes)");
            continue;
        }
        // Same selection as CustomNPC: one random candidate, restricted by an
        // earlier row (exclusive < i) to the candidates whose
        // ExclusiveSubArrayIndex equals that row's selection.
        std::vector<int32_t> matches;
        if (exclusive >= 0 && exclusive < i) {
            const int32_t previous = selected[size_t(exclusive)];
            if (previous == kRandom) {
                out->skipped.push_back(row_label + first + " (exclusive to random row " +
                                       std::to_string(exclusive) + ")");
                continue;
            }
            for (int32_t j = 0; j < candidates.num; ++j)
                if (candidates.get<int32_t>(j, "ExclusiveSubArrayIndex", -1) == previous)
                    matches.push_back(j);
            if (matches.empty()) {
                selected[size_t(i)] = -1;
                continue;
            }
        } else {
            for (int32_t j = 0; j < candidates.num; ++j) matches.push_back(j);
        }
        if (matches.size() != 1) {
            out->skipped.push_back(row_label + first + " (" + std::to_string(matches.size()) +
                                   " candidate meshes, random)");
            continue;
        }
        const int32_t index = matches.front();
        selected[size_t(i)] = index;
        Object* mesh = candidates.get<Object*>(index, "ComponentSkeletalMesh", nullptr);
        const StructRows alternatives = candidates.sub(index, "MaterialArray");
        const std::string label = row_label + obj_path(mesh);
        if (!mesh) continue;
        if (alternatives.num > 1) {
            out->skipped.push_back(label + " (" + std::to_string(alternatives.num) +
                                   " material lists, random)");
            continue;
        }
        std::vector<Object*> materials;
        if (alternatives.num == 1)
            materials = object_array(alternatives.field("Materails"), alternatives.row(0),
                                     alternatives.stride);
        if (kind == 1) {  // Body: CustomNPC writes Mesh.SkeletalMesh and its Materials.
            body = mesh;
            out->body_materials = materials;
        } else if (attach == 0) {  // ParentAttach
            out->parts.push_back({mesh, materials});
        } else {
            out->skipped.push_back(label + " (socket attachment)");
        }
    }
    return body;
}

// Bakes the diffuse of a reflective Doom material that has no diffuse map:
// the instance's authored AddDiffuseColor, SpecularColor and EdgeColor (and
// the reflection scalars) set the hemisphere-averaged colour a diffuse-only
// draw can show, and a tileable low-frequency sludge pattern with a faint
// oil-slick hue shift breaks the flat colour up. Values are linear and stored
// through the Xbox 360 PWL encode the character shader decodes (SRGB flag).
struct BakeParams {
    float add_diffuse[3] = {0.001f, 0.0015f, 0.0025f};
    float specular[3] = {0.315f, 0.413f, 0.527f};
    float edge[3] = {0.446f, 0.806f, 1.0f};
    float edge_alpha = 0.3f;
    float specular_tex = 0.3f;
    float cube_brightness = 0.1f;
    float reflection_scale = 0.27f;
    float rainbow = 0.7f;
    std::string source;
};

Object* material_parent(Object* m) { return prop_object(m, "Parent"); }

// A LinearColor struct field of at least 16 bytes lying inside a buffer of
// `extent` bytes: the only shape material_vector copies 16 bytes from.
bool color_field(const Property* p, int32_t extent) {
    if (!p || p->pk != PropKind::Struct || p->offset < 0 || extent < 0) return false;
    const Struct* type = prop_struct_type(p);
    if (!type || names().str(type->name) != "LinearColor") return false;
    if (prop_element_stride(p) < 16 || type->props_size < 16) return false;
    return size_t(p->offset) + 16 <= size_t(extent);
}

bool material_vector(Object* material, const char* name, float out[4]) {
    const Name want = names().make(name);
    for (Object* m = material; m; m = material_parent(m)) {
        const StructRows rows = struct_rows(find_prop(m, "VectorParameterValues"), m->props, m->props_size);
        for (int32_t i = 0; i < rows.num; ++i) {
            if (rows.get<Name>(i, "ParameterName", Name{}) != want) continue;
            const Property* v = rows.field("ParameterValue");
            if (!color_field(v, rows.stride)) continue;
            std::memcpy(out, rows.row(i) + v->offset, 16);
            return true;
        }
        if (class_is(m, "Material")) {
            for (Object* e : object_array(find_prop(m, "Expressions"), m->props, m->props_size)) {
                if (!class_is(e, "MaterialExpressionVectorParameter") ||
                    prop_name(e, "ParameterName") != want)
                    continue;
                const Property* d = find_prop(e, "DefaultValue");
                if (!e->props || !color_field(d, e->props_size)) continue;
                std::memcpy(out, e->props + d->offset, 16);
                return true;
            }
            break;
        }
    }
    return false;
}

bool material_scalar(Object* material, const char* name, float* out) {
    const Name want = names().make(name);
    for (Object* m = material; m; m = material_parent(m)) {
        const StructRows rows = struct_rows(find_prop(m, "ScalarParameterValues"), m->props, m->props_size);
        for (int32_t i = 0; i < rows.num; ++i) {
            if (rows.get<Name>(i, "ParameterName", Name{}) != want) continue;
            *out = rows.get<float>(i, "ParameterValue", *out);
            return true;
        }
        if (class_is(m, "Material")) {
            for (Object* e : object_array(find_prop(m, "Expressions"), m->props, m->props_size)) {
                if (!class_is(e, "MaterialExpressionScalarParameter") ||
                    prop_name(e, "ParameterName") != want)
                    continue;
                *out = prop_float(e, "DefaultValue", *out);
                return true;
            }
            break;
        }
    }
    return false;
}

BakeParams bake_params(Object* material) {
    BakeParams p;
    float v[4];
    std::string found;
    auto note = [&](const char* name, bool ok) {
        found += std::string(found.empty() ? "" : ", ") + name + (ok ? "" : " (default)");
    };
    bool ok = material_vector(material, "AddDiffuseColor", v);
    if (ok) for (int k = 0; k < 3; ++k) p.add_diffuse[k] = std::clamp(v[k], 0.0f, 1.0f);
    note("AddDiffuseColor", ok);
    ok = material_vector(material, "SpecularColor", v);
    if (ok) for (int k = 0; k < 3; ++k) p.specular[k] = std::clamp(v[k], 0.0f, 1.0f);
    note("SpecularColor", ok);
    ok = material_vector(material, "EdgeColor", v);
    if (ok) {
        for (int k = 0; k < 3; ++k) p.edge[k] = std::clamp(v[k], 0.0f, 1.0f);
        p.edge_alpha = std::clamp(v[3], 0.0f, 1.0f);
    }
    note("EdgeColor", ok);
    note("SpecularTexValue", material_scalar(material, "SpecularTexValue", &p.specular_tex));
    note("CubeMapBrightness", material_scalar(material, "CubeMapBrightness", &p.cube_brightness));
    note("ReflectionScale", material_scalar(material, "ReflectionScale", &p.reflection_scale));
    note("RainbowRefl_Blend", material_scalar(material, "RainbowRefl_Blend", &p.rainbow));
    p.source = found;
    return p;
}

uint32_t bake_hash(int32_t x, int32_t y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 0x8DA6B343u ^ uint32_t(y) * 0xD8163841u ^ seed * 0xCB1AB31Fu;
    h ^= h >> 13;
    h *= 0x85EBCA6Bu;
    h ^= h >> 16;
    return h;
}

// Tileable value noise in 0..1 on a `cells` x `cells` lattice over the unit square.
float bake_noise(float u, float v, int cells_u, int cells_v, uint32_t seed) {
    const float x = u * float(cells_u), y = v * float(cells_v);
    const int32_t x0 = int32_t(std::floor(x)), y0 = int32_t(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    const float sx = fx * fx * (3.0f - 2.0f * fx), sy = fy * fy * (3.0f - 2.0f * fy);
    auto at = [&](int32_t i, int32_t j) {
        const int32_t wi = ((i % cells_u) + cells_u) % cells_u;
        const int32_t wj = ((j % cells_v) + cells_v) % cells_v;
        return float(bake_hash(wi, wj, seed) & 0xFFFFu) / 65535.0f;
    };
    const float a = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * sx;
    const float b = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * sx;
    return a + (b - a) * sy;
}

float xbox_encode(float x) {
    const float a = x * (1023.0f / 255.0f);
    const float b = x * (511.5f / 255.0f) + 32.0f / 255.0f;
    const float c = x * (255.75f / 255.0f) + 64.0f / 255.0f;
    const float d = x * (127.875f / 255.0f) + 128.0f / 255.0f;
    return std::clamp(std::min(std::min(a, b), std::min(c, d)), 0.0f, 1.0f);
}

uint16_t rgb565(const uint8_t c[3]) {
    return uint16_t(((c[0] * 31 + 127) / 255) << 11 | ((c[1] * 63 + 127) / 255) << 5 |
                    ((c[2] * 31 + 127) / 255));
}

void unpack565(uint16_t v, int out[3]) {
    const int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    out[0] = (r << 3) | (r >> 2);
    out[1] = (g << 2) | (g >> 4);
    out[2] = (b << 3) | (b >> 2);
}

// Opaque DXT1 (4-colour mode) of an RGB888 image whose sides are multiples of 4.
std::vector<uint8_t> encode_dxt1(const std::vector<uint8_t>& rgb, int w, int h) {
    std::vector<uint8_t> out;
    for (int by = 0; by < h; by += 4)
        for (int bx = 0; bx < w; bx += 4) {
            uint8_t lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0};
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x)
                    for (int k = 0; k < 3; ++k) {
                        const uint8_t c = rgb[(size_t(by + y) * size_t(w) + size_t(bx + x)) * 3 + size_t(k)];
                        lo[k] = std::min(lo[k], c);
                        hi[k] = std::max(hi[k], c);
                    }
            uint16_t c0 = rgb565(hi), c1 = rgb565(lo);
            if (c0 < c1) std::swap(c0, c1);
            int p[4][3];
            unpack565(c0, p[0]);
            unpack565(c1, p[1]);
            for (int k = 0; k < 3; ++k) {
                p[2][k] = (2 * p[0][k] + p[1][k] + 1) / 3;
                p[3][k] = (p[0][k] + 2 * p[1][k] + 1) / 3;
            }
            uint32_t bits = 0;
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const uint8_t* c = &rgb[(size_t(by + y) * size_t(w) + size_t(bx + x)) * 3];
                    int best = 0, best_d = 1 << 30;
                    const int n = c0 == c1 ? 1 : 4;
                    for (int i = 0; i < n; ++i) {
                        int d = 0;
                        for (int k = 0; k < 3; ++k) d += (c[k] - p[i][k]) * (c[k] - p[i][k]);
                        if (d < best_d) { best_d = d; best = i; }
                    }
                    bits |= uint32_t(best) << (2 * (y * 4 + x));
                }
            out.push_back(uint8_t(c0 & 0xFF));
            out.push_back(uint8_t(c0 >> 8));
            out.push_back(uint8_t(c1 & 0xFF));
            out.push_back(uint8_t(c1 >> 8));
            for (int b = 0; b < 4; ++b) out.push_back(uint8_t(bits >> (8 * b)));
        }
    return out;
}

// Ruin tar is a glossy near-black liquid. A diffuse-only draw that stored the
// full hemisphere-averaged sheen read as flat grey-blue clay, so the bake keeps
// kTarSheen of it (obsidian-charcoal body, stored mean ~12/255) and spends the
// rest on contrast: deeper pools/drips and sparse wet glints, so the silhouette
// still separates from dark VoT roots. The real Fresnel/specular returns with
// the GXM shader of Wave 1.5.
constexpr float kTarSheen = 0.42f;
constexpr float kTarBase = 0.22f;
constexpr float kTarPool = 1.10f;
constexpr float kTarDrip = 0.55f;
constexpr float kTarGlint = 2.80f;
constexpr float kTarFloor = 0.08f;

TextureData bake_tar_texture(const std::string& name, const BakeParams& p, uint32_t seed) {
    constexpr int kSize = 128;
    // Hemisphere averages of the authored terms a diffuse-only draw keeps:
    // the Fresnel edge (1-N.V)^5 averages 1/21, a power-60 Phong lobe at the
    // instance's specular level about 0.12, and the cube reflection its
    // brightness x scale over a mid-grey environment.
    float sheen[3];
    for (int k = 0; k < 3; ++k)
        sheen[k] = p.edge[k] * p.edge_alpha * (1.0f / 21.0f) +
                   p.specular[k] * p.specular_tex * 0.12f +
                   p.cube_brightness * p.reflection_scale * 0.35f;
    std::vector<uint8_t> rgb(size_t(kSize) * kSize * 3);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const float u = (float(x) + 0.5f) / float(kSize), v = (float(y) + 0.5f) / float(kSize);
            // Sludge: broad blobs, vertical drip streaks and a fine grain.
            const float blob = bake_noise(u, v, 4, 4, seed) * 0.55f +
                               bake_noise(u, v, 8, 8, seed + 1) * 0.30f +
                               bake_noise(u, v, 16, 16, seed + 2) * 0.15f;
            const float drip = bake_noise(u, v, 24, 3, seed + 3);
            const float grain = bake_noise(u, v, 64, 64, seed + 4);
            const float pool = std::clamp((blob - 0.30f) * 2.2f, 0.0f, 1.0f);
            // Wet glints: the crests of the drip streaks, strongest across
            // the oil pools, stand in for the glossy highlights the Xbox
            // specular/cube terms draw on near-black tar.
            const float crest = std::clamp((drip - 0.70f) * 4.0f, 0.0f, 1.0f);
            const float glint = crest * crest * (0.35f + 0.65f * pool);
            const float level = std::max(kTarFloor, kTarBase + kTarPool * pool +
                                                         kTarDrip * (drip - 0.5f) +
                                                         0.10f * (grain - 0.5f) +
                                                         kTarGlint * glint);
            // Oil-slick hue drift between blue-violet and a dark red ink,
            // weighted by the authored rainbow blend. Both ends sit below the
            // cyan Fresnel edge in green so the sludge does not read teal.
            const float t = bake_noise(u, v, 6, 6, seed + 5);
            const float violet[3] = {0.85f, 0.75f, 1.25f}, ink[3] = {1.35f, 0.70f, 0.85f};
            const float iris[3] = {violet[0] + (ink[0] - violet[0]) * t,
                                   violet[1] + (ink[1] - violet[1]) * t,
                                   violet[2] + (ink[2] - violet[2]) * t};
            const float hue = 0.35f * p.rainbow;
            uint8_t* out = &rgb[(size_t(y) * kSize + size_t(x)) * 3];
            for (int k = 0; k < 3; ++k) {
                const float tint = 1.0f + hue * (iris[k] - 1.0f);
                const float lin = p.add_diffuse[k] + sheen[k] * kTarSheen * level * tint;
                out[k] = uint8_t(std::lround(xbox_encode(lin) * 255.0f));
            }
        }
    TextureData tex;
    tex.name = name;
    tex.path = name;
    tex.class_name = "Texture2D";
    tex.format = TextureFormat::DXT1;
    tex.width = tex.height = kSize;
    tex.srgb = true;
    tex.tfc_name = "None";
    int w = kSize;
    std::vector<uint8_t> level = rgb;
    while (true) {
        TextureMip mip;
        mip.width = mip.height = w;
        mip.data = encode_dxt1(level, w, w);
        mip.bulk_count = mip.bulk_size = int32_t(mip.data.size());
        tex.mips.push_back(std::move(mip));
        if (w <= 4) break;
        const int n = w / 2;
        std::vector<uint8_t> next(size_t(n) * n * 3);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                for (int k = 0; k < 3; ++k) {
                    const auto at = [&](int yy, int xx) {
                        return int(level[(size_t(yy) * size_t(w) + size_t(xx)) * 3 + size_t(k)]);
                    };
                    next[(size_t(y) * n + size_t(x)) * 3 + size_t(k)] = uint8_t(
                        (at(2 * y, 2 * x) + at(2 * y, 2 * x + 1) + at(2 * y + 1, 2 * x) +
                         at(2 * y + 1, 2 * x + 1) + 2) / 4);
                }
        level = std::move(next);
        w = n;
    }
    return tex;
}

// The part must carry the body's exact skeleton: the same bone count and, at
// every index, the same name, the same parent and a finite local bind
// transform equal within kBindPosTol / kBindRotTol. Bones are never mapped by
// name across different orders, skipped or rebound.
constexpr float kBindPosTol = 1e-3f;   // UU
constexpr float kBindRotTol = 1e-5f;   // 1 - |cos(half angle)|

bool finite_xform(const BoneXform& x) {
    return std::isfinite(x.pos.x) && std::isfinite(x.pos.y) && std::isfinite(x.pos.z) &&
           std::isfinite(x.rot.x) && std::isfinite(x.rot.y) && std::isfinite(x.rot.z) &&
           std::isfinite(x.rot.w);
}

bool same_skeleton(const SkelMesh& body, const SkelMesh& part, float* max_offset,
                   std::string* report) {
    *max_offset = 0.0f;
    if (part.bones.size() != body.bones.size()) {
        *report = "skeleton mismatch: part has " + std::to_string(part.bones.size()) +
                  " bones, body " + std::to_string(body.bones.size());
        return false;
    }
    for (size_t i = 0; i < part.bones.size(); ++i) {
        const SkelBone& a = body.bones[i];
        const SkelBone& b = part.bones[i];
        const std::string at = "skeleton mismatch at bone " + std::to_string(i) + ": ";
        if (a.name != b.name) {
            *report = at + "part " + b.name + ", body " + a.name;
            return false;
        }
        if (a.parent != b.parent) {
            *report = at + b.name + " parent " + std::to_string(b.parent) + ", body " +
                      std::to_string(a.parent);
            return false;
        }
        if (!finite_xform(a.ref) || !finite_xform(b.ref)) {
            *report = at + b.name + " has a non-finite bind transform";
            return false;
        }
        const float dx = a.ref.pos.x - b.ref.pos.x, dy = a.ref.pos.y - b.ref.pos.y,
                    dz = a.ref.pos.z - b.ref.pos.z;
        const float dp = std::sqrt(dx * dx + dy * dy + dz * dz);
        const float na = std::sqrt(a.ref.rot.x * a.ref.rot.x + a.ref.rot.y * a.ref.rot.y +
                                   a.ref.rot.z * a.ref.rot.z + a.ref.rot.w * a.ref.rot.w);
        const float nb = std::sqrt(b.ref.rot.x * b.ref.rot.x + b.ref.rot.y * b.ref.rot.y +
                                   b.ref.rot.z * b.ref.rot.z + b.ref.rot.w * b.ref.rot.w);
        if (!(na > 1e-6f) || !(nb > 1e-6f)) {
            *report = at + b.name + " has a degenerate bind rotation";
            return false;
        }
        const float dq = std::fabs(a.ref.rot.x * b.ref.rot.x + a.ref.rot.y * b.ref.rot.y +
                                   a.ref.rot.z * b.ref.rot.z + a.ref.rot.w * b.ref.rot.w) /
                         (na * nb);
        *max_offset = std::max(*max_offset, dp);
        if (!(dp <= kBindPosTol) || !(dq >= 1.0f - kBindRotTol)) {
            char line[200];
            std::snprintf(line, sizeof line,
                          "%s bind differs (offset %.5f, |q.q| %.7f)", b.name.c_str(),
                          double(dp), double(dq));
            *report = at + line;
            return false;
        }
    }
    return true;
}

// Appends `part` to `body` as more sections. The part must share the body's
// skeleton exactly (same_skeleton) and every vertex bone and every index must
// be in range; the body is left untouched when the merge is refused.
bool merge_part(SkelMesh* body, const SkelMesh& part, const std::vector<Object*>& materials,
                std::string* report) {
    float max_err = 0.0f;
    if (!same_skeleton(*body, part, &max_err, report)) return false;
    const size_t base_vertex = body->vertices.size();
    if (base_vertex + part.vertices.size() > 0xFFFF) {
        *report = "merged vertex count exceeds 16-bit indices";
        return false;
    }
    for (const SkelVertex& v : part.vertices)
        for (int k = 0; k < 4; ++k)
            if (v.weight[k] && size_t(v.bone[k]) >= part.bones.size()) {
                *report = "part vertex names bone " + std::to_string(v.bone[k]) + " of " +
                          std::to_string(part.bones.size());
                return false;
            }
    for (size_t i = 0; i < part.indices.size(); ++i) {
        const size_t idx = part.indices[i];
        if (idx >= part.vertices.size() || base_vertex + idx > 0xFFFF) {
            *report = "part index " + std::to_string(i) + " = " + std::to_string(idx) +
                      " is out of range (" + std::to_string(part.vertices.size()) +
                      " part vertices, base " + std::to_string(base_vertex) + ")";
            return false;
        }
    }
    for (const SkelVertex& v : part.vertices) body->vertices.push_back(v);
    const uint32_t base_index = uint32_t(body->indices.size());
    for (uint16_t i : part.indices) body->indices.push_back(uint16_t(size_t(i) + base_vertex));
    // Only the part materials its sections draw, with the component override.
    std::map<int32_t, int32_t> material_slot;
    for (SkelSection s : part.sections) {
        s.first_index += base_index;
        if (s.material_index >= 0 && size_t(s.material_index) < part.materials.size()) {
            const size_t i = size_t(s.material_index);
            auto [slot, fresh] = material_slot.emplace(s.material_index,
                                                       int32_t(body->materials.size()));
            if (fresh)
                body->materials.push_back(i < materials.size() && materials[i] ? materials[i]
                                                                               : part.materials[i]);
            s.material_index = slot->second;
            s.material = body->materials[size_t(slot->second)];
        } else {
            s.material_index = -1;
            s.material = nullptr;
        }
        body->sections.push_back(s);
    }
    // Header bounds: the body's box grown to hold the part's bind vertices.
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
    char line[256];
    std::snprintf(line, sizeof line,
                  "%zu/%zu bones equal by index (name, parent, bind), bind max offset %.4f, "
                  "rot origin part (%d %d %d) body (%d %d %d)",
                  part.bones.size(), body->bones.size(), double(max_err),
                  part.rot_origin[0], part.rot_origin[1], part.rot_origin[2],
                  body->rot_origin[0], body->rot_origin[1], body->rot_origin[2]);
    *report = line;
    return true;
}


// --- W1 Cheshire Cat meeting ------------------------------------------------
// The actor already moves on Matinee's PosTrack. RefBox, Refbox_Align and
// Bip01 are siblings under Root, so locking only RefBox would still advance
// the visible body another 242 units. Keep the pelvis sway relative to RefBox.
bool lock_meeting_walk(const AnimSet& set, AnimSequence& walk) {
    auto track = [&](const char* name) -> AnimTrack* {
        const auto it = std::find(set.bone_names.begin(), set.bone_names.end(), name);
        const size_t i = size_t(it - set.bone_names.begin());
        return i < walk.tracks.size() ? &walk.tracks[i] : nullptr;
    };
    AnimTrack* ref = track("RefBox");
    AnimTrack* align = track("Refbox_Align");
    AnimTrack* body = track("Bip01");
    if (!ref || !align || !body || ref->pos.empty() || align->pos.size() != ref->pos.size() ||
        body->pos.size() != ref->pos.size()) return false;
    const Vec3 first = ref->pos.front();
    for (size_t i = 0; i < ref->pos.size(); ++i) {
        const Vec3 p = ref->pos[i];
        for (AnimTrack* t : {body, align, ref}) {
            t->pos[i].x -= p.x - first.x;
            t->pos[i].y -= p.y - first.y;
            t->pos[i].z -= p.z - first.z;
        }
    }
    return true;
}

bool convert_cin121b(Linker& lk, const Options& opt) {
    auto fail = [](const std::string& detail) {
        std::fprintf(stderr, "cin121b: %s\n", detail.c_str());
        return false;
    };
    const auto platform = opt.ps3 ? SkelPlatform::PS3 : SkelPlatform::Xenon;
    std::string err;
    auto load_mesh = [&](const char* path, SkelMesh& mesh) {
        Object* asset = lk.find(path);
        if (!asset || !load_skeletal_mesh(lk, asset, &mesh, &err, platform))
            return fail(std::string(path) + ": " + (asset ? err : "missing mesh"));
        // VSK1 carries mesh-space vertices. The player adds this quarter
        // turn to the Matinee actor yaw for all three meshes.
        if (mesh.rot_origin[0] || mesh.rot_origin[1] != -16384 || mesh.rot_origin[2])
            return fail(std::string(path) + ": unexpected RotOrigin");
        return true;
    };
    SkelMesh cat, head, alice;
    if (!load_mesh("CH_CheshireCat.SK_CheshireCat", cat) ||
        !load_mesh("CH_CheshireCat.SK_CHCat_Head_Neutral", head) ||
        !load_mesh("CH_Alice_Graphic.AliceW.SK_AliceW", alice)) return false;
    float bind_error = 0;
    if (!same_skeleton(cat, head, &bind_error, &err)) return fail(err);
    std::printf("cin121b: shared Cat pose, %zu bones, maximum bind offset %.6f\n",
                cat.bones.size(), double(bind_error));

    // Generic resolution follows DisappearTexture to MagicLine on this
    // material. Use the character's own diffuse and eye maps. The cooked
    // alphas are opaque. Both VSKs reference the same namespaced body map.
    const VitaMeshMaterial fur{"CheshireCat_Mat_INST", "cin121b_cat"};
    const VitaMeshMaterial eyes{"CheshireCat_Eyes_Mat_INST", "cin121b_eyes"};
    std::vector<TextureData> maps;
    if (opt.textures) {
        TextureCacheSet caches(opt.tfc, opt.ps3 ? TexturePlatform::PS3 : TexturePlatform::Xenon);
        auto load_map = [&](const char* path, const VitaMeshMaterial& mat) {
            Object* asset = lk.find(path);
            TextureData texture;
            if (!asset || !load_texture(asset, caches, opt.cap, &texture, &err))
                return fail(std::string(path) + ": " + (asset ? err : "missing texture"));
            texture.name = mat.texture;
            maps.push_back(std::move(texture));
            return true;
        };
        if (!load_map("CH_CheshireCat.CheshireCat_DMA", fur) ||
            !load_map("CH_CheshireCat.CheshireCat_Eyes_DM", eyes)) return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(opt.out + (opt.textures ? "/textures" : ""), ec);
    if (ec) return fail(opt.out + ": " + ec.message());
    auto write_mesh = [&](const SkelMesh& mesh, const char* file) {
        std::vector<VitaMeshMaterial> table;
        for (const Object* material : mesh.materials) {
            const std::string name = material ? names().str(material->name) : "";
            if (name == fur.name) table.push_back(fur);
            else if (name == eyes.name) table.push_back(eyes);
            else return fail(mesh.name + ": unexpected material " + name);
        }
        return write_vita_mesh(mesh, table, opt.out + "/" + file, &err) || fail(err);
    };
    if (!write_mesh(cat, "cat.vsk") || !write_mesh(head, "head.vsk")) return false;
    for (const TextureData& texture : maps) {
        const std::string file = opt.out + "/textures/" + texture.name + ".vtex";
        if (!write_vita_texture(texture, file, &err)) return fail(err);
    }

    // Select the two cooked sets directly. The generic NPC converter picks
    // only a group's steady pose, and the head is a separate MAT actor.
    auto write_clips = [&](const char* path, const SkelMesh& mesh,
                           const std::map<std::string, std::string>& clips) {
        Object* asset = lk.find(path);
        AnimSet set;
        if (!asset || !load_anim_set(lk, asset, &set, &err))
            return fail(std::string(path) + ": " + (asset ? err : "missing animation set"));
        // The Cat's Bone_Eye tracks and Face_Eye bones also use different
        // local frames. The right eye needs a half turn about X, the left
        // about Y. Multiply on the left because cooked keys are inverse
        // local rotations. Renaming alone turns one pupil into the socket.
        for (size_t i = 0; i < set.bone_names.size(); ++i) {
            std::string& name = set.bone_names[i];
            const bool right = name == "Bone_Eye_Right";
            if (!right && name != "Bone_Eye_Left") continue;
            name = right ? "Face_Eye_Right" : "Face_Eye_Left";
            const Quat basis = right ? Quat{-1, 0, 0, 0} : Quat{0, 1, 0, 0};
            for (AnimSequence& seq : set.sequences) {
                if (i >= seq.tracks.size()) continue;
                for (size_t k = 0; k < seq.tracks[i].rot.size(); ++k)
                    seq.tracks[i].rot.set(k, quat_mul(basis, seq.tracks[i].rot[k]));
            }
        }
        // write_vita_anim skips unmatched tracks. Even the eye bones with
        // zero weight on the body are needed when the head uses this pose.
        std::set<std::string> missing;
        for (const SkelBone& bone : mesh.bones) missing.insert(bone.name);
        for (const std::string& name : set.bone_names) {
            if (!missing.erase(name)) return fail(set.name + ": unmatched track " + name);
        }
        if (!missing.empty()) return fail(set.name + ": missing track " + *missing.begin());
        for (const auto& clip : clips) {
            auto seq = std::find_if(set.sequences.begin(), set.sequences.end(),
                                    [&](const AnimSequence& q) { return q.name == clip.first; });
            if (seq == set.sequences.end()) return fail("missing sequence " + clip.first);
            if (!seq->ok || seq->tracks.size() != mesh.bones.size())
                return fail(clip.first + ": incomplete animation " + seq->error);
            if (seq->name == "Alice_CH1_Entry_Walk" && !lock_meeting_walk(set, *seq))
                return fail(clip.first + ": unexpected root motion tracks");
            if (!write_vita_anim(mesh, set, *seq, opt.out + "/" + clip.second, &err))
                return fail(err);
        }
        return true;
    };
    return write_clips("CH_CheshireCat.AS_CheshireCat", cat,
                       {{"CHCat_CH1_2_1K_Talk", "cat_talk.van"},
                        {"CHCat_Chap_Idle", "cat_idle.van"}}) &&
           write_clips("CH_Alice_Cinematic_AS.AS_Alice_1_2_1_Part2", alice,
                       {{"Alice_CH1_2_1b_CHCatMeeting", "alice_meet.van"},
                        {"Alice_CH1_Entry_Walk", "alice_walk.van"}});
}

// --- property dump ----------------------------------------------------------
std::string value_text(const Property* p, const uint8_t* v) {
    char b[96];
    switch (p->pk) {
    case PropKind::Byte:
        return std::to_string(int(*v));
    case PropKind::Int: {
        int32_t i = 0;
        std::memcpy(&i, v, 4);
        return std::to_string(i);
    }
    case PropKind::Float: {
        float f = 0;
        std::memcpy(&f, v, 4);
        std::snprintf(b, sizeof b, "%.6g", double(f));
        return b;
    }
    case PropKind::Bool:
        return bool_get(p, v) ? "true" : "false";
    case PropKind::Name: {
        Name n;
        std::memcpy(&n, v, sizeof n);
        return names().str(n);
    }
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component: {
        Object* o = nullptr;
        std::memcpy(&o, v, sizeof o);
        return o ? o->path() : "None";
    }
    case PropKind::Str:
        return "\"" + str_get(*reinterpret_cast<const ScriptArray*>(v)) + "\"";
    default:
        return "-";
    }
}

void dump_value(const char* label, const Property* p, const uint8_t* v, int indent,
                int max_elements, int depth) {
    std::string pad(size_t(indent), ' ');
    if (!p || !v) return;
    if (p->pk == PropKind::Struct) {
        std::printf("%s%s struct\n", pad.c_str(), label);
        if (Struct* st = prop_struct_type(p))
            for (Property* q : st->all_props)
                if (q)
                    dump_value(names().str(q->name).c_str(), q, v + q->offset, indent + 2,
                               max_elements, depth + 1);
        return;
    }
    if (p->pk == PropKind::Array) {
        Property* inner = prop_inner(p);
        const ScriptArray* a = reinterpret_cast<const ScriptArray*>(v);
        std::printf("%s%s array of %s [%d]\n", pad.c_str(), label,
                    inner ? prop_kind_name(inner->pk) : "?", a ? a->num : 0);
        if (!a || !a->data || !inner || depth > 3) return;
        const int32_t stride = prop_element_stride(inner);
        if (stride <= 0) return;
        const int n = std::min(a->num, max_elements);
        for (int i = 0; i < n; ++i) {
            const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
            char idx[24];
            std::snprintf(idx, sizeof idx, "[%d]", i);
            dump_value(idx, inner, e, indent + 2, max_elements, depth + 1);
        }
        return;
    }
    std::printf("%s%s %s %s\n", pad.c_str(), label, prop_kind_name(p->pk),
                value_text(p, v).c_str());
}

void dump_props(Object* o, int max_elements) {
    std::printf("== %s (%s)\n", o->path().c_str(), o->cls ? o->cls->path().c_str() : "?");
    if (!o->props || !o->cls) {
        std::printf("  no props\n");
        return;
    }
    for (Property* p : o->cls->all_props) {
        if (!p) continue;
        dump_value(names().str(p->name).c_str(), p, o->props + p->offset, 2, max_elements, 0);
    }
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--tfc") opt.tfc = next();
        else if (a == "--ps3") opt.ps3 = true;
        else if (a == "--out") opt.out = next();
        else if (a == "--levels") {
            std::string list = next();
            size_t at = 0;
            while (at <= list.size()) {
                const size_t comma = list.find(',', at);
                const std::string one = list.substr(at, comma == std::string::npos ? std::string::npos
                                                                                   : comma - at);
                if (!one.empty()) opt.levels.push_back(one);
                if (comma == std::string::npos) break;
                at = comma + 1;
            }
        } else if (a == "--convert") opt.convert = true;
        else if (a == "--combat") opt.combat = true;
        else if (a == "--cin121b") opt.cin121b = true;
        else if (a == "--classes") opt.list_classes = true;
        else if (a == "--no-textures") opt.textures = false;
        else if (a == "--cap") opt.cap = std::stoi(next());
        else if (a == "--find") opt.finds.push_back(next());
        else if (a == "--props") opt.dumps.push_back(next());
        else if (a.rfind("--", 0) == 0) {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        } else opt.levels.push_back(a);
    }
    if (opt.levels.empty()) {
        std::fprintf(stderr,
                     "usage: amr_npc --packages DIR --levels Pkg,... [--convert] [--combat | --cin121b] [--ps3] [--out DIR]\n");
        return 2;
    }
    if (opt.cin121b && (!opt.convert || opt.combat || opt.out.empty() || opt.cap < 4 ||
                        std::find(opt.levels.begin(), opt.levels.end(), "Chapter1_W1_Cin_121b")
                            == opt.levels.end())) {
        std::fprintf(stderr, "--cin121b requires --convert --levels Chapter1_W1_Cin_121b, "
                             "a non-empty --out, --cap >= 4 and no --combat\n");
        return 2;
    }
    if (opt.ps3 && opt.textures && !ps3_texture_support()) {
        std::fprintf(stderr, "--ps3 textures require a host build with zlib >= 1.2.9\n");
        return 2;
    }
    if (opt.combat) {
        if (opt.cap < 4) {
            std::fprintf(stderr, "invalid --cap %d for --combat (minimum is 4 for DXT1 mips)\n", opt.cap);
            return 2;
        }
        opt.cap = std::min(opt.cap, 256);
    }

    Linker lk;
    for (const char* name : kBasePackages) {
        const std::string path = opt.packages + "/" + name + ".upk";
        if (!file_exists(path)) continue;
        std::string err;
        auto p = Package::load_file(path, Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    for (const std::string& name : opt.levels) {
        std::string err;
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", Package::Mode::kWhole,
                                    &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);

    for (const std::string& d : opt.dumps) {
        Object* o = lk.find(d);
        if (!o) {
            std::printf("props: %s not found\n", d.c_str());
            continue;
        }
        dump_props(o, 8);
    }
    for (const std::string& f : opt.finds) {
        for (Object* o : lk.objects()) {
            if (!o || !o->package) continue;
            const std::string path = o->path();
            if (path.find(f) == std::string::npos) continue;
            std::printf("find %s: %s (%s)\n", f.c_str(), path.c_str(),
                        o->cls ? o->cls->path().c_str() : "?");
        }
    }

    if (opt.cin121b) return convert_cin121b(lk, opt) ? 0 : 1;

    // Placed actors of the level set, with a skeletal mesh component.
    struct SkeletalActor {
        Object* actor = nullptr;
        Object* component = nullptr;
        Object* mesh = nullptr;
    };
    std::vector<SkeletalActor> actors;
    for (Object* o : lk.objects()) {
        if (opt.combat || !o || !o->package || !o->props || !o->cls) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        if (!class_is(o, "Actor")) continue;
        Object* comp = skeletal_component(o);
        if (!comp) continue;
        SkeletalActor a;
        a.actor = o;
        a.component = comp;
        a.mesh = prop_object(comp, "SkeletalMesh");
        actors.push_back(a);
    }
    std::printf("skeletal actors: %zu\n", actors.size());
    if (opt.list_classes) {
        std::map<std::string, int> counts;
        for (Object* o : lk.objects()) {
            if (!o || !o->cls || !o->props) continue;
            if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
            if (!class_is(o, "Actor")) continue;
            ++counts[o->cls->path()];
        }
        for (const auto& kv : counts) std::printf("  class %-54s %d\n", kv.first.c_str(), kv.second);
    }

    std::unordered_map<Object*, MaterialInfo> material_cache;
    const auto platform = opt.ps3 ? SkelPlatform::PS3 : SkelPlatform::Xenon;
    TextureCacheSet caches(opt.tfc, opt.ps3 ? TexturePlatform::PS3 : TexturePlatform::Xenon);

    std::unordered_map<Object*, SkelMesh> mesh_cache;
    std::unordered_map<Object*, std::vector<MaterialInfo>> mesh_materials;
    std::unordered_map<Object*, std::string> mesh_file;
    std::set<std::string> written_textures;
    std::set<std::string> written_anims;
    // Combat: deterministic CustomNPC parts per body mesh, and baked diffuse
    // textures by export name.
    std::unordered_map<Object*, NpcDressing> dressings;
    std::unordered_set<Object*> dressing_conflicts;
    std::map<std::string, TextureData> baked_textures;
    // Vertices of the largest bare pawn template: the runtime sizes every
    // combat pawn skin slot by the largest pawn mesh, so merged parts must not
    // raise it.
    size_t pawn_vertex_budget = 0;
    std::vector<std::string> manifest;
    size_t total_vertices = 0, total_triangles = 0, total_bones = 0;
    size_t bytes_vertices = 0, bytes_indices = 0, bytes_textures = 0, bytes_anims = 0;

    auto material_info = [&](Object* m) -> MaterialInfo {
        if (!m) return MaterialInfo{};
        auto it = material_cache.find(m);
        if (it == material_cache.end())
            it = material_cache.emplace(m, resolve_material(lk, m)).first;
        return it->second;
    };

    // --- Matinee animation groups ---------------------------------------
    // The MAT actors' component AnimSets arrays are empty in the cook: the
    // level's Kismet Matinee supplies the AnimSets and the sequence through a
    // SeqAct_Interp -> InterpData -> InterpGroup -> InterpTrackAnimControl
    // chain. Each track keys sequence names over time; the last key is the
    // steady state the room settles in. The group is named by gender ("Boy",
    // "Girl", "Drawing_girl", "Boy2").
    struct AnimKey {
        float start = 0.0f;
        std::string seq;
        float rate = 1.0f;
        bool reverse = false;
    };
    struct MatineeGroup {
        std::string path;
        std::string name;
        int idata = 0;
        int gidx = 0;
        std::vector<AnimKey> keys;
        std::string steady() const {
            const AnimKey* best = nullptr;
            for (const AnimKey& k : keys)
                if (!best || k.start > best->start) best = &k;
            return best ? best->seq : std::string();
        }
        const AnimKey* steady_key() const {
            const AnimKey* best = nullptr;
            for (const AnimKey& k : keys)
                if (!best || k.start > best->start) best = &k;
            return best;
        }
    };
    auto trailing_index = [](const std::string& path, const char* prefix) -> int {
        const std::string p(prefix);
        int value = -1;
        size_t at = 0;
        while ((at = path.find(p, at)) != std::string::npos) {
            size_t i = at + p.size();
            int n = 0;
            bool any = false;
            while (i < path.size() && path[i] >= '0' && path[i] <= '9') {
                n = n * 10 + (path[i] - '0');
                any = true;
                ++i;
            }
            if (any) value = n;
            at = i;
        }
        return value;
    };
    auto key_field = [&](Struct* st, const char* field) -> Property* {
        const Name want = names().make(field);
        for (Property* q : st->all_props)
            if (q && q->name == want) return q;
        return nullptr;
    };

    std::vector<MatineeGroup> groups;
    for (Object* o : lk.objects()) {
        if (!o || !o->props || !class_is(o, "InterpTrackAnimControl")) continue;
        Object* group = o->outer;
        if (!group || !class_is(group, "InterpGroup")) continue;
        Property* seqs = find_prop(o, "AnimSeqs");
        if (!seqs || seqs->pk != PropKind::Array) continue;
        Property* inner = prop_inner(seqs);
        Struct* st = inner ? prop_struct_type(inner) : nullptr;
        if (!st) continue;
        const ScriptArray* a = reinterpret_cast<const ScriptArray*>(o->props + seqs->offset);
        if (!a || !a->data || a->num <= 0) continue;
        const int32_t stride = prop_element_stride(inner);
        if (stride <= 0) continue;
        Property* f_start = key_field(st, "StartTime");
        Property* f_name = key_field(st, "AnimSeqName");
        Property* f_rate = key_field(st, "AnimPlayRate");
        Property* f_rev = key_field(st, "bReverse");
        if (!f_name) continue;
        MatineeGroup g;
        g.path = group->path();
        g.name = names().str(prop_name(group, "GroupName"));
        g.idata = trailing_index(g.path, "InterpData_");
        g.gidx = trailing_index(g.path, "InterpGroup_");
        for (int i = 0; i < a->num; ++i) {
            const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
            AnimKey k;
            if (f_start) std::memcpy(&k.start, e + f_start->offset, 4);
            if (f_rate) std::memcpy(&k.rate, e + f_rate->offset, 4);
            if (f_rev) k.reverse = bool_get(f_rev, e + f_rev->offset);
            k.seq = value_text(f_name, e + f_name->offset);
            g.keys.push_back(std::move(k));
        }
        groups.push_back(std::move(g));
    }
    std::sort(groups.begin(), groups.end(), [](const MatineeGroup& a, const MatineeGroup& b) {
        if (a.idata != b.idata) return a.idata < b.idata;
        return a.gidx < b.gidx;
    });
    for (const MatineeGroup& g : groups) {
        std::printf("matinee group %s (%s): %zu keys, steady %s\n", g.path.c_str(),
                    g.name.c_str(), g.keys.size(), g.steady().c_str());
        for (const AnimKey& k : g.keys)
            std::printf("    key t %.2f %-30s rate %.2f%s\n", double(k.start), k.seq.c_str(),
                        double(k.rate), k.reverse ? " reverse" : "");
    }

    // Every AnimSet cooked into the level packages, indexed by sequence name.
    std::unordered_map<std::string, std::pair<Object*, AnimSet>> anim_sets;
    for (Object* o : lk.objects()) {
        if (!o || !o->props || (o->flags & RF_ClassDefaultObject)) continue;
        if (!class_is(o, "AnimSet")) continue;
        AnimSet set;
        std::string err;
        if (!load_anim_set(lk, o, &set, &err)) {
            std::printf("animset %s: %s\n", o->path().c_str(), err.c_str());
            continue;
        }
        for (const AnimSequence& q : set.sequences)
            anim_sets.emplace(q.name, std::make_pair(o, set));
        if (opt.list_classes) {
            std::printf("animset %s: %zu tracks, %zu sequences\n", o->path().c_str(),
                        set.bone_names.size(), set.sequences.size());
            for (const AnimSequence& q : set.sequences)
                std::printf("  %-34s %4d frames %6.3f s rate %.1f additive %d\n",
                            q.name.c_str(), q.num_frames, double(q.length), double(q.rate()),
                            q.additive ? 1 : 0);
        }
    }

    auto mesh_vertex_bounds = [](const SkelMesh& mesh, float lo[3], float hi[3]) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = 1e30f;
            hi[k] = -1e30f;
        }
        for (const SkelVertex& v : mesh.vertices) {
            const float p[3] = {v.pos.x, v.pos.y, v.pos.z};
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        }
    };

    auto ensure_mesh = [&](Object* mesh_obj) -> bool {
        if (!mesh_obj) return false;
        auto cached = mesh_cache.find(mesh_obj);
        if (cached != mesh_cache.end()) return !cached->second.vertices.empty();
        SkelMesh mesh;
        std::string err;
        const bool ok = class_is(mesh_obj, "StaticMesh") ? load_rigid_mesh(lk, mesh_obj, &mesh, &err)
                                                       : load_skeletal_mesh(lk, mesh_obj, &mesh, &err, platform);
        if (!ok || mesh.vertices.empty() || mesh.indices.empty()) {
            std::printf("  mesh decode failed: %s\n", err.c_str());
            mesh_cache.emplace(mesh_obj, std::move(mesh));
            return false;
        }
        auto dressing = opt.combat && !dressing_conflicts.count(mesh_obj) &&
                                dressed_combat_mesh(mesh_obj->path())
                            ? dressings.find(mesh_obj) : dressings.end();
        if (dressing != dressings.end()) {
            const NpcDressing& d = dressing->second;
            for (size_t i = 0; i < d.body_materials.size() && i < mesh.materials.size(); ++i) {
                if (!d.body_materials[i] || d.body_materials[i] == mesh.materials[i]) continue;
                std::printf("  CustomNPC body material %zu: %s -> %s\n", i,
                            obj_path(mesh.materials[i]).c_str(),
                            obj_path(d.body_materials[i]).c_str());
                mesh.materials[i] = d.body_materials[i];
                for (SkelSection& section : mesh.sections)
                    if (section.material_index == int32_t(i)) section.material = mesh.materials[i];
            }
            // All parts or none: a partly dressed pawn is not an image the
            // game ever draws.
            SkelMesh merged = mesh;
            std::vector<std::string> reports;
            bool complete = !d.parts.empty();
            for (const NpcPart& part : d.parts) {
                SkelMesh piece;
                std::string perr;
                if (!load_skeletal_mesh(lk, part.mesh, &piece, &perr, platform) || piece.vertices.empty()) {
                    reports.push_back(obj_path(part.mesh) + ": decode failed: " + perr);
                    complete = false;
                    break;
                }
                size_t piece_tris = 0;
                for (const SkelSection& sct : piece.sections) piece_tris += sct.index_count / 3;
                std::string report;
                if (!merge_part(&merged, piece, part.materials, &report)) {
                    reports.push_back(obj_path(part.mesh) + ": " + report);
                    complete = false;
                    break;
                }
                char line[160];
                std::snprintf(line, sizeof line,
                              ": %zu bones, %zu vertices, %zu triangles, %zu sections; ",
                              piece.bones.size(), piece.vertices.size(), piece_tris,
                              piece.sections.size());
                reports.push_back(obj_path(part.mesh) + line + report);
            }
            if (complete && merged.vertices.size() > pawn_vertex_budget) {
                reports.push_back(std::to_string(merged.vertices.size()) +
                                  " vertices exceed the " + std::to_string(pawn_vertex_budget) +
                                  "-vertex combat pawn slot");
                complete = false;
            }
            for (const std::string& r : reports)
                std::printf("  CustomNPC part %s\n", r.c_str());
            if (complete) {
                std::printf("  CustomNPC parts merged into %s: %zu -> %zu vertices, %zu -> %zu "
                            "indices\n", mesh.name.c_str(), mesh.vertices.size(),
                            merged.vertices.size(), mesh.indices.size(), merged.indices.size());
                mesh = std::move(merged);
            } else if (!d.parts.empty()) {
                std::printf("  CustomNPC parts not merged into %s\n", mesh.name.c_str());
            }
        }
        size_t tris = 0;
        for (const SkelSection& s : mesh.sections) tris += s.index_count / 3;
        float lo[3], hi[3];
        mesh_vertex_bounds(mesh, lo, hi);
        std::printf("  mesh %s: %zu bones, %zu vertices, %zu indices (%zu triangles), "
                    "%zu sections, %zu materials, bounds (%.1f %.1f %.1f) +- "
                    "(%.1f %.1f %.1f), vertex z %.1f..%.1f, y %.1f..%.1f\n",
                    mesh.name.c_str(), mesh.bones.size(), mesh.vertices.size(),
                    mesh.indices.size(), tris, mesh.sections.size(), mesh.materials.size(),
                    double(mesh.bounds_origin.x), double(mesh.bounds_origin.y),
                    double(mesh.bounds_origin.z), double(mesh.bounds_extent.x),
                    double(mesh.bounds_extent.y), double(mesh.bounds_extent.z), double(lo[2]),
                    double(hi[2]), double(lo[1]), double(hi[1]));
        std::vector<MaterialInfo> mats;
        for (Object* m : mesh.materials) {
            MaterialInfo info = material_info(m);
            std::string rejected;
            if (opt.combat && info.texture && reflection_texture(info.rule, info.texture)) {
                rejected = info.texture_name + " (" + info.rule + ")";
                info.texture = nullptr;
                info.texture_name.clear();
                info.rule = "no diffuse";
                info.unresolved = true;
            }
            if (opt.combat && !info.texture) {
                Object* texture = group_diffuse(lk, m);
                // After a rejected reflection map, the group's lone diffuse is
                // not this material's when another material of the mesh binds
                // it explicitly (the grunt body's group holds only the armour
                // DiffuseMap).
                if (texture && !rejected.empty())
                    for (Object* other : mesh.materials) {
                        if (other == m || !other) continue;
                        const MaterialInfo o = material_info(other);
                        if (o.texture == texture && o.rule.rfind("parameter ", 0) == 0) {
                            std::printf("    material %s skips group diffuse %s: bound by %s\n",
                                        obj_path(m).c_str(), obj_path(texture).c_str(),
                                        obj_path(other).c_str());
                            texture = nullptr;
                            break;
                        }
                    }
                if (texture) {
                    info.texture = texture;
                    info.rule = "unique diffuse in material group";
                    info.unresolved = false;
                }
            }
            if (opt.combat && info.texture)
                info.texture_name = "combat_" + slug(info.texture->path());
            if (opt.combat && !info.texture && !rejected.empty() && m) {
                // No diffuse map anywhere: bake the authored colour instead
                // of drawing a reflection map as albedo.
                info.texture_name = "combat_" + slug(m->path()) + "_BakedDM";
                if (!baked_textures.count(info.texture_name)) {
                    const BakeParams params = bake_params(m);
                    uint32_t seed = 2166136261u;
                    for (char c : m->path()) seed = (seed ^ uint8_t(c)) * 16777619u;
                    baked_textures.emplace(info.texture_name,
                                           bake_tar_texture(info.texture_name, params, seed));
                    std::printf("    bake %s from %s: AddDiffuseColor (%.4f %.4f %.4f) "
                                "SpecularColor (%.3f %.3f %.3f) EdgeColor (%.3f %.3f %.3f) "
                                "a %.2f SpecularTexValue %.2f CubeMapBrightness %.2f "
                                "ReflectionScale %.2f RainbowRefl_Blend %.2f [%s]\n",
                                info.texture_name.c_str(), m->path().c_str(),
                                double(params.add_diffuse[0]), double(params.add_diffuse[1]),
                                double(params.add_diffuse[2]), double(params.specular[0]),
                                double(params.specular[1]), double(params.specular[2]),
                                double(params.edge[0]), double(params.edge[1]),
                                double(params.edge[2]), double(params.edge_alpha),
                                double(params.specular_tex), double(params.cube_brightness),
                                double(params.reflection_scale), double(params.rainbow),
                                params.source.c_str());
                }
                info.rule = "baked from material parameters";
                info.unresolved = false;
            }
            if (!rejected.empty())
                std::printf("    material %s rejects reflection texture %s\n",
                            obj_path(m).c_str(), rejected.c_str());
            mats.push_back(info);
            std::printf("    material %s -> %s (%s, %s, two-sided %d)\n", info.name.c_str(),
                        info.texture_name.empty() ? "no texture" : info.texture_name.c_str(),
                        info.rule.c_str(), material_blend_name(info.blend),
                        info.two_sided ? 1 : 0);
        }
        total_vertices += mesh.vertices.size();
        total_triangles += tris;
        total_bones += mesh.bones.size();
        mesh_materials[mesh_obj] = mats;
        mesh_cache.emplace(mesh_obj, std::move(mesh));

        if (opt.convert) {
            SkelMesh& stored = mesh_cache[mesh_obj];
            std::vector<VitaMeshMaterial> table;
            for (const MaterialInfo& info : mats) {
                VitaMeshMaterial v;
                v.name = info.name;
                v.texture = info.texture_name;
                v.two_sided = info.two_sided;
                v.masked = info.blend == MaterialBlend::Masked;
                v.translucent = info.blend == MaterialBlend::Translucent;
                table.push_back(std::move(v));
            }
            std::error_code ec;
            std::filesystem::create_directories(opt.out, ec);
            const std::string file = slug(opt.combat ? mesh_obj->path() : stored.name) + ".vsk";
            const std::string path = opt.out + "/" + file;
            std::string werr;
            if (write_vita_mesh(stored, table, path, &werr)) {
                mesh_file[mesh_obj] = file;
                bytes_vertices += stored.vertices.size() * 24;
                bytes_indices += stored.indices.size() * 2;
            } else {
                std::printf("  write %s: %s\n", path.c_str(), werr.c_str());
            }
            // Diffuse textures the mesh's materials name.
            if (opt.textures) {
                std::filesystem::create_directories(opt.out + "/textures", ec);
                for (const MaterialInfo& info : mats) {
                    const auto baked = baked_textures.find(info.texture_name);
                    if ((!info.texture && baked == baked_textures.end()) ||
                        info.texture_name.empty())
                        continue;
                    if (!written_textures.insert(info.texture_name).second) continue;
                    TextureData tex;
                    std::string terr;
                    if (baked != baked_textures.end()) {
                        tex = baked->second;
                        // --cap: start the chain at the first level that fits.
                        size_t first = 0;
                        while (first < tex.mips.size() &&
                               std::max(tex.mips[first].width, tex.mips[first].height) >
                                   opt.cap)
                            ++first;
                        if (first == tex.mips.size()) {
                            std::printf("  texture %s: no baked level fits --cap %d\n",
                                        info.texture_name.c_str(), opt.cap);
                            continue;
                        }
                        tex.mips.erase(tex.mips.begin(), tex.mips.begin() + long(first));
                        tex.first_mip += int(first);
                    } else if (!load_texture(info.texture, caches, opt.cap, &tex, &terr)) {
                        std::printf("  texture %s: %s\n", info.texture_name.c_str(),
                                    terr.c_str());
                        continue;
                    }
                    const std::string tpath =
                        opt.out + "/textures/" + info.texture_name + ".vtex";
                    if (!write_vita_texture(tex, tpath, &terr))
                        std::printf("  write %s: %s\n", tpath.c_str(), terr.c_str());
                    else {
                        VitaTextureChain chain;
                        if (!scan_vita_texture_chain(tpath, &chain, &terr)) continue;
                        bytes_textures += chain.payload_bytes;
                        std::printf("  texture %s %dx%d %s -> %s (%llu B, %zu mips)\n",
                                    info.texture_name.c_str(), chain.levels.front().width,
                                    chain.levels.front().height,
                                    texture_format_name(tex.format), tpath.c_str(),
                                    (unsigned long long)chain.payload_bytes, chain.levels.size());
                    }
                }
            }
        }
        return true;
    };

    // Export templates from the actual cooked pawn/weapon references, not from
    // spawn instance names. World packages can contain copies of the same
    // asset, so deduplicate by canonical UE path and sort the output.
    bool combat_failed = false;
    if (opt.combat) {
        std::map<std::pair<std::string, bool>, Object*> templates;
        auto add = [&](Object* mesh, bool weapon, Object* source) {
            if (!mesh || !mesh->package) return;
            if (!class_is(mesh, "SkeletalMesh") && !(weapon && class_is(mesh, "StaticMesh"))) return;
            if (!templates.emplace(std::make_pair(mesh->path(), weapon), mesh).second) return;
            std::printf("  %s template %s via %s\n", weapon ? "weapon" : "pawn",
                        mesh->path().c_str(), source->path().c_str());
        };
        for (Object* o : lk.objects()) {
            if (!o || !o->package || !o->props || !o->cls) continue;
            if (class_is(o, "AliceGameWeapon")) {
                add(component_asset(prop_object(o, "Mesh")), true, o);
                // Weapon upgrades replace Mesh.SkeletalMesh at runtime.
                const Property* levels = find_prop(o, "WeaponLevelData");
                const Property* element = levels && levels->pk == PropKind::Array ? prop_inner(levels) : nullptr;
                const Struct* type = element ? prop_struct_type(element) : nullptr;
                const Property* asset = type ? type->find_prop(names().make("WLDP_SkeletalMesh")) : nullptr;
                if (!asset || asset->pk != PropKind::Object) continue;
                const auto& array = *reinterpret_cast<const ScriptArray*>(o->props + levels->offset);
                const auto* data = static_cast<const uint8_t*>(array.data);
                if (!data) continue;
                for (int i = 0; i < array.num; ++i) {
                    Object* mesh = nullptr;
                    std::memcpy(&mesh, data + size_t(i) * prop_element_stride(element) + asset->offset, sizeof mesh);
                    add(mesh, true, o);
                }
            } else if (!(o->flags & RF_ClassDefaultObject) && class_is(o, "Pawn") &&
                       !class_is(o, "AlicePawn")) {
                Object* component = prop_object(o, "Mesh");
                if (!component) component = skeletal_component(o);
                Object* mesh = prop_object(component, "SkeletalMesh");
                add(mesh, false, o);
                NpcDressing d;
                Object* body = npc_dressing(o, &d);
                if (!body) body = mesh;
                if (!body) continue;
                // A pawn without CustomNPC rows draws the bare mesh: it still
                // takes part in the agreement check below.
                if (!d.parts.empty() || !d.body_materials.empty() || !d.skipped.empty())
                    std::printf("  CustomNPC %s: body %s, %zu parts, %zu body materials\n",
                                o->path().c_str(), obj_path(body).c_str(), d.parts.size(),
                                d.body_materials.size());
                for (const NpcPart& part : d.parts)
                    std::printf("    part %s (%zu materials%s%s)\n", obj_path(part.mesh).c_str(),
                                part.materials.size(), part.materials.empty() ? "" : ": ",
                                part.materials.empty() ? "" : obj_path(part.materials[0]).c_str());
                for (const std::string& skip : d.skipped)
                    std::printf("    random/socket part not merged: %s\n", skip.c_str());
                auto [it, fresh] = dressings.emplace(body, d);
                if (!fresh && !(it->second == d) && dressing_conflicts.insert(body).second)
                    std::printf("    conflicting CustomNPC parts for %s: not merged\n",
                                obj_path(body).c_str());
            }
        }
        for (const auto& [key, asset] : templates) {
            if (key.second || !class_is(asset, "SkeletalMesh")) continue;
            SkelMesh bare;
            std::string berr;
            if (load_skeletal_mesh(lk, asset, &bare, &berr, platform))
                pawn_vertex_budget = std::max(pawn_vertex_budget, bare.vertices.size());
        }
        std::printf("  combat pawn slot budget: %zu vertices\n", pawn_vertex_budget);
        for (const auto& [key, asset] : templates) {
            if (!ensure_mesh(asset) || (opt.convert && !mesh_file.count(asset))) {
                combat_failed = true;
                continue;
            }
            if (!opt.convert) continue;
            const auto& mesh = mesh_cache.at(asset);
            manifest.push_back(std::string(key.second ? "weapon|" : "mesh|") + mesh_file.at(asset) +
                               "|" + key.first + "|" + std::to_string(mesh.rot_origin[0]) +
                               "|" + std::to_string(mesh.rot_origin[1]) + "|" +
                               std::to_string(mesh.rot_origin[2]));
        }
        if (templates.empty()) combat_failed = true;
    }

    // --- grid the actors and pick their Matinee group --------------------
    std::vector<size_t> order(actors.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return actors[a].actor->path() < actors[b].actor->path();
    });
    auto is_girl = [](const std::string& name) {
        std::string lower;
        for (char c : name) lower.push_back(char(std::tolower(int(c))));
        return lower.find("girl") != std::string::npos;
    };
    std::vector<size_t> boys_actors, girls_actors, boys_groups, girls_groups;
    for (size_t k : order) {
        Object* mesh_obj = actors[k].mesh;
        const Name n = mesh_obj ? mesh_obj->name : Name{};
        (is_girl(names().str(n)) ? girls_actors : boys_actors).push_back(k);
    }
    for (size_t g = 0; g < groups.size(); ++g)
        (is_girl(groups[g].name) ? girls_groups : boys_groups).push_back(g);
    std::vector<int> actor_group(actors.size(), -1);
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<size_t>& as = pass ? girls_actors : boys_actors;
        const std::vector<size_t>& gs = pass ? girls_groups : boys_groups;
        const size_t n = std::min(as.size(), gs.size());
        for (size_t i = 0; i < n; ++i) actor_group[as[i]] = int(gs[i]);
        if (as.size() != gs.size())
            std::printf("binding %s: %zu actors, %zu matinee groups (paired %zu by name order)\n",
                        pass ? "girls" : "boys", as.size(), gs.size(), n);
    }

    size_t instance_index = 0;
    for (size_t k : order) {
        const SkeletalActor& a = actors[k];
        const ActorPose pose = actor_pose(a.actor);
        std::printf("actor %s (%s)\n", a.actor->path().c_str(),
                    a.actor->cls ? a.actor->cls->path().c_str() : "?");
        std::printf("  component %s\n", obj_path(a.component).c_str());
        std::printf("  mesh %s\n", obj_path(a.mesh).c_str());
        std::printf("  location (%.2f %.2f %.2f) yaw %d DrawScale %.3f DrawScale3D "
                    "(%.2f %.2f %.2f) bHidden %d bHiddenGame %d\n",
                    double(pose.loc[0]), double(pose.loc[1]), double(pose.loc[2]), pose.rot[1],
                    double(pose.draw_scale), double(pose.scale3d[0]), double(pose.scale3d[1]),
                    double(pose.scale3d[2]), prop_bool(a.actor, "bHidden", false) ? 1 : 0,
                    prop_bool(a.actor, "bHiddenGame", false) ? 1 : 0);
        const bool ok = ensure_mesh(a.mesh);
        // AnimTree inventory (the level's tree names no sequence: Matinee does).
        if (Object* tree = prop_object(a.component, "AnimTreeTemplate")) {
            TreeInventory inv;
            collect_tree(tree, &inv);
            std::printf("  AnimTree %s: %d nodes", tree->path().c_str(), inv.total);
            for (const auto& kv : inv.classes)
                std::printf(", %s %d", kv.first.c_str(), kv.second);
            std::printf("\n");
        }
        std::string van;
        float phase = 0.0f, rate = 1.0f;
        const int g = actor_group[k];
        if (g >= 0) {
            const MatineeGroup& group = groups[size_t(g)];
            const std::string seq = group.steady();
            const AnimKey* key = group.steady_key();
            std::printf("  matinee %s (%s) steady sequence %s\n", group.path.c_str(),
                        group.name.c_str(), seq.c_str());
            auto it = anim_sets.find(seq);
            if (it == anim_sets.end()) {
                std::printf("  sequence %s not found in the level's AnimSets\n", seq.c_str());
            } else if (ok && opt.convert) {
                auto mf = mesh_file.find(a.mesh);
                if (mf != mesh_file.end()) {
                    const AnimSequence* found = nullptr;
                    for (const AnimSequence& q : it->second.second.sequences)
                        if (q.name == seq) found = &q;
                    if (found) {
                        van = slug(mesh_cache[a.mesh].name) + "_" + slug(seq) + ".van";
                        if (written_anims.insert(van).second) {
                            std::string aerr;
                            const std::string apath = opt.out + "/" + van;
                            if (write_vita_anim(mesh_cache[a.mesh], it->second.second, *found,
                                                apath, &aerr)) {
                                std::ifstream in(apath, std::ios::binary | std::ios::ate);
                                if (in) bytes_anims += size_t(in.tellg());
                            } else {
                                std::printf("  write %s: %s\n", apath.c_str(), aerr.c_str());
                                van.clear();
                            }
                        }
                        rate = key && key->rate > 0.01f ? key->rate : 1.0f;
                    } else {
                        std::printf("  sequence %s missing from %s\n", seq.c_str(),
                                    it->second.first->path().c_str());
                    }
                }
            }
        } else {
            std::printf("  no matinee group bound: bind pose only\n");
        }
        // Deterministic phase per actor so identical clips do not march in step.
        phase = std::fmod(0.29f * float(instance_index + 1) + 0.13f, 1.0f);
        if (opt.convert) {
            auto mf = mesh_file.find(a.mesh);
            if (mf != mesh_file.end()) {
                char line[640];
                std::snprintf(line, sizeof line,
                              "npc|%s|%s|%.3f|%.3f|%.3f|%.3f|%.3f|%.3f|%d|%s|%s",
                              mf->second.c_str(), van.empty() ? "-" : van.c_str(), double(phase),
                              double(rate), double(pose.draw_scale), double(pose.loc[0]),
                              double(pose.loc[1]), double(pose.loc[2]), pose.rot[1],
                              a.actor->path().c_str(), obj_path(a.mesh).c_str());
                manifest.push_back(line);
                std::printf("  manifest %s\n", line);
            }
        }
        ++instance_index;
    }

    std::printf("totals: %zu unique meshes, %zu vertices, %zu triangles, %zu bones\n",
                mesh_cache.size(), total_vertices, total_triangles, total_bones);
    if (opt.convert) {
        std::printf("converted: %zu meshes, %zu animations, %zu textures; %zu B vertices, "
                    "%zu B indices, %zu B textures, %zu B animations\n",
                    mesh_file.size(), written_anims.size(), written_textures.size(),
                    bytes_vertices, bytes_indices, bytes_textures, bytes_anims);
        std::error_code ec;
        std::filesystem::create_directories(opt.out, ec);
        const std::string path = opt.out + "/npc.manifest";
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "cannot write %s\n", path.c_str());
            return 1;
        }
        std::fprintf(f, "# amr npc manifest 1\n");
        std::fprintf(f, "# npc|vsk|van|phase|rate|scale|x|y|z|yaw|actor|mesh\n");
        if (opt.combat) std::fprintf(f, "# mesh/weapon|vsk|mesh|pitch|yaw|roll\n");
        for (const std::string& line : manifest) std::fprintf(f, "%s\n", line.c_str());
        std::fclose(f);
        std::printf("manifest %s: %zu %s\n", path.c_str(), manifest.size(),
                    opt.combat ? "combat templates" : "actors");
    }
    return combat_failed ? 1 : 0;
}
