#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "core/animtree.h"
#include "core/alice_outfit.h"
#include "core/checkpoint.h"
#include "core/matinee.h"
#include "core/collision.h"
#include "core/config.h"
#include "core/detmath.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/native_retention.h"
#include "core/props.h"
#include "core/script.h"
#include "core/particle_source.h"

namespace fs = std::filesystem;
using namespace amr;
namespace {

const char* const scripts[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"};

void load(Linker& lk, const fs::path& dir, const std::string& name) {
    std::string error;
    auto p = Package::load_file((dir / (name + ".upk")).string(), Package::Mode::kStream, &error);
    if (!p) throw std::runtime_error(name + ": " + error);
    lk.add_package(std::move(p));
}

void instantiate(Linker& lk, const ConfigDb& config) {
    if (!lk.link() || !instantiate_all(lk, nullptr, [&] { apply_config(lk, config, config); }))
        throw std::runtime_error("link/instantiate failed");
}

std::vector<std::string> streaming_levels(const Linker& lk, const std::string& persistent) {
    const auto* cls = lk.find_class("Engine.WorldInfo");
    const Object* wi = nullptr;
    for (const Object* o : lk.objects()) {
        if (!o || !o->package || o->package->name() != persistent || !o->props ||
            !cls || !o->is_a(cls) || (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)))
            continue;
        if (wi) throw std::runtime_error("multiple WorldInfo exports in " + persistent);
        wi = o;
    }
    const auto levels = apt::property(wi, "StreamingLevels");
    if (!levels.data || !levels.property || levels.property->pk != PropKind::Array) throw std::runtime_error("no WorldInfo.StreamingLevels in " + persistent);
    std::set<std::string> names_seen{persistent};
    std::vector<std::string> result{persistent};
    for (int32_t i = 0; i < levels.array().num; ++i) {
        const auto* level = levels.element(i).object();
        const Name name = apt::property(level, "PackageName").as<Name>(PropKind::Name);
        if (name.none()) throw std::runtime_error("invalid StreamingLevels row in " + persistent);
        auto s = names().str(name);
        if (names_seen.insert(s).second) result.push_back(std::move(s));
    }
    return result;
}

const char* kind_name(RetainedKind k) {
    switch (k) {
        case RetainedKind::Sequence: return "AnimSequence";
        case RetainedKind::SkeletalMesh: return "SkeletalMesh";
        case RetainedKind::BreakableMesh: return "StaticMesh";
        case RetainedKind::Terrain: return "Terrain";
    }
    return "";
}

enum Evidence : unsigned { Legacy = 1, Reflected = 2, Literal = 4, NativeArg = 8, Breakable = 16, Terrain = 32 };
struct Selection {
    RetainedKind kind;
    unsigned evidence;
};
using Assets = std::unordered_map<Object*, Selection>;

void add(Assets& assets, Object* o, RetainedKind kind, unsigned evidence) {
    if (!o || !o->package || o->export_index < 0 || (o->flags & RF_ClassDefaultObject)) return;
    const auto& row = o->package->exports()[size_t(o->export_index)];
    if (row.serial_size <= 0 || o->package->index_name(row.class_index) != names().make(kind_name(kind)))
        return;
    assets.emplace(o, Selection{kind, 0}).first->second.evidence |= evidence;
}

class Closure {
public:
    explicit Closure(Linker& lk) : lk_(lk) {
        for (const char* s : {"Actor", "ActorFactory", "Prefab", "SequenceObject",
                              "SkeletalMeshComponent"})
            if (auto* c = lk_.find_class(std::string("Engine.") + s)) roots_.push_back(c);
        for (const char* s : {"Texture", "MaterialInterface", "ParticleSystem", "SoundCue",
                              "SoundNode", "StaticMesh", "Level", "World"})
            if (auto* c = lk_.find_class(std::string("Engine.") + s)) leaves_.push_back(c);
        type_set_ = lk_.find_class("Engine.AnimSet");
        type_terrain_ = lk_.find_class("Engine.Terrain");
        type_seq_ = lk_.find_class("Engine.AnimSequence");
        type_mesh_ = lk_.find_class("Engine.SkeletalMesh");
        type_static_ = lk_.find_class("Engine.StaticMesh");
        item_pickup_factory_ = lk_.find_class("AliceGame.AliceItemPickupFactory");
        static_component_ = lk_.find_class("Engine.StaticMeshComponent");
        interp_actor_ = lk_.find_class("Engine.InterpActor");
        anim_control_ = lk_.find_class("Engine.InterpTrackAnimControl");
        game_class_ = lk_.find_class("Engine.GameInfo");
        if (game_class_ && game_class_->cdo) {
            const auto path = apt::property(game_class_->cdo, "DefaultGameType").as<ScriptArray>(PropKind::Str);
            if (auto* configured = lk_.find_class(str_get(path))) game_class_ = configured;
        }
        auto* pawn = game_class_ ? apt::property(game_class_->cdo, "DefaultPawnClass").object() : nullptr;
        player_class_ = pawn && pawn->kind == ObjKind::Class
            ? static_cast<Class*>(pawn) : lk_.find_class("AliceGame.AlicePawn");
        wonderland_component_ = lk_.find(
            "CHAR_ArcheTypes.Archetype_AliceWonderland.AlicePawnSkeletalMeshComponent");
        player_component_ = player_class_ ? apt::property(player_class_->cdo, "Mesh").object() : nullptr;
        if (!player_component_)
            player_component_ = lk_.find("AliceGame.Default__AlicePawn.AlicePawnSkeletalMeshComponent");
        for (const char* name : {"SetAnim", "PlayCustomAnim", "PlayCustomAnimByDuration",
                                 "SetCustomAnim", "PlayConfigAnim", "PlayWeaponSlotAnim",
                                 "FindAnimSequence", "SetSkeletalMesh", "SetAnimTreeTemplate",
                                 "SetAnimSets", "SetStaticMesh", "DynamicLoadObject", "FindObject"})
            targets_.insert(names().make(name).index);
        for (auto* o : lk_.objects()) {
            if (!o) continue;
            if (o->outer && (o->kind == ObjKind::Function || o->kind == ObjKind::State))
                members_[o->outer].push_back(static_cast<Struct*>(o));
            if (o->kind == ObjKind::Function)
                implementations_[name_key(o->name)].push_back(static_cast<Function*>(o));
        }
    }

    Assets run(const std::vector<std::string>& levels) {
        london_ = levels.front() == chapter1_checkpoint().map &&
                  alice_archetype_is_london(kChapter1CheckpointArchetype);
        const std::unordered_set<std::string> source(levels.begin(), levels.end());
        // SwitchLand can replace the pawn using AliceCachedArcheType, even
        // when the initial spawn selects Wonderland. The explicit actions
        // in a ChapterPointLoaded graph are discoverable from reflected data.
        if (levels.front() != chapter1_checkpoint().map) {
            for (auto* op : lk_.objects())
                if (op && op->package && source.count(op->package->name()) && op->props &&
                    apt::is_a(op, "SeqAct_SwitchLand") && apt::property(op, "bSwitchToLondon").flag())
                    switched_outfits_.insert(kAliceArchetypeLondon);
        }
        std::unordered_map<std::string, std::vector<Object*>> roots;
        const std::set<std::string> shared(std::begin(scripts), std::end(scripts));
        for (auto* o : lk_.objects()) {
            if (!o || !o->package || o->kind != ObjKind::Object) continue;
            const auto& package = o->package->name();
            if (source.count(package) && is_any(o, roots_)) roots[package].push_back(o);
            if (shared.count(package)) collision(o);
        }
        // Scope the name/set join to each authored map. Cross-package graph
        // edges still follow the actual imported object, but a clip name
        // authored in one level cannot select a different level's local copy.
        for (const auto& map : levels) {
            objects_.clear();
            classes_.clear();
            defaults_.clear();
            scanned_.clear();
            sets_.clear();
            clip_names_.clear();
            dispatch_.clear();
            for (auto* o : roots[map]) visit(o, Reflected);
            // GameInfo supplies the default pawn for literal PlayerStart.
            // The chapter checkpoint replaces its movement component; London
            // also supports literal PlayerStart, without its optional W combat set.
            visit(game_class_, Reflected);
            if (london_) {
                visit(lk_.find("CHAR_ArcheTypes.Archetype_AliceLondon"), Reflected);
                visit(player_component_, Reflected);
            } else {
                visit(player_class_, Reflected);
                visit(lk_.find("CHAR_ArcheTypes.Archetype_AliceWonderland"), Reflected);
                visit(lk_.find("CH_Alice.AS_AliceW_Combat_MB"), Reflected);
            }
            close_dispatch();
            for (auto* set : sets_) {
                const auto sequences = apt::property(set, "Sequences");
                for (int32_t i = 0; i < sequences.array().num; ++i) {
                    auto* seq = sequences.element(i).object();
                    const auto n = apt::property(seq, "SequenceName").as<Name>(PropKind::Name);
                    const auto found = clip_names_.find(name_key(n));
                    if (found != clip_names_.end())
                        add(assets_, seq, RetainedKind::Sequence, found->second);
                }
            }
        }
        return std::move(assets_);
    }

private:
    static bool is_any(const Object* o, const std::vector<Class*>& classes) {
        return std::any_of(classes.begin(), classes.end(), [&](const Class* c) { return o->is_a(c); });
    }

    void clip_name(Name name, unsigned reason) {
        if (!name.none()) clip_names_[name_key(name)] |= reason;
    }

    void collision(Object* o) {
        if (type_terrain_ && o->is_a(type_terrain_) && !(o->flags & RF_ArchetypeObject))
            add(assets_, o, RetainedKind::Terrain, Terrain);
        visit_breakable_collision_meshes(o, [&](Object* mesh) {
            add(assets_, mesh, RetainedKind::BreakableMesh, Breakable);
        });
        if (interp_actor_ && o->is_a(interp_actor_)) {
            auto* component = apt::property(o, "StaticMeshComponent").object();
            if (!component) component = apt::property(o, "CollisionComponent").object();
            add(assets_, apt::property(component, "StaticMesh").object(), RetainedKind::BreakableMesh, Reflected);
        }
        // Dropped pickups can contribute a static component only after a pawn
        // dies, when the shared mesh package is already closed.
        if (item_pickup_factory_ && static_component_ && o->is_a(static_component_) &&
            o->outer && o->outer->is_a(item_pickup_factory_))
            add(assets_, apt::property(o, "StaticMesh").object(),
                RetainedKind::BreakableMesh, Reflected);
    }

    void visit(Object* o, unsigned reason) {
        if (!o) return;
        if (o->kind == ObjKind::Class) {
            auto* cls = static_cast<Class*>(o);
            visit_code(cls);
            if (!defaults_.insert(cls).second) return;
            visit(cls->super_class(), Reflected);
            visit(cls->cdo, Reflected);
            for (const auto& entry : cls->component_defaults) visit(entry.second, Reflected);
            return;
        }
        if (o->kind != ObjKind::Object) return;
        // The runtime reports but never registers these playback tracks.
        if (!kMatineeConsumesAnimControl && anim_control_ && o->is_a(anim_control_)) return;
        if (type_seq_ && o->is_a(type_seq_)) {
            add(assets_, o, RetainedKind::Sequence, reason);
            return;
        }
        if (type_mesh_ && o->is_a(type_mesh_)) {
            add(assets_, o, RetainedKind::SkeletalMesh, reason);
            return;
        }
        if (type_static_ && o->is_a(type_static_)) {
            if (reason & Literal) add(assets_, o, RetainedKind::BreakableMesh, reason);
            return;
        }
        if (type_set_ && o->is_a(type_set_)) {
            sets_.insert(o);
            return;
        }
        if (!o->props || !o->cls || is_any(o, leaves_) || !objects_.insert(o).second) return;
        collision(o);
        visit(o->cls, Reflected);
        visit(o->archetype, Reflected);
        fields(o->cls, o->props, london_ && (o == player_component_ || o == wonderland_component_));
    }

    bool startup_outfit(int32_t index) const {
        // SpawnDefaultPawnFor uses Wonderland. Retain the checkpoint form
        // and any additional forms selected by authored SwitchLand ops.
        return index == kAliceArchetypeWonderland ||
               (london_ && index == kChapter1CheckpointArchetype) ||
               switched_outfits_.count(index);
    }

    void field(const Property* p, const uint8_t* bytes, bool london_player = false) {
        if (p->name == names().make("AliceCachedArcheType") &&
            declaring_class(p->outer) == lk_.find_class("AliceGame.AliceGameInfo")) {
            if (p->pk == PropKind::Array) {
                const auto arr = apt::Value{p, bytes + p->offset};
                for (int32_t i = 0; i < arr.array().num; ++i)
                    if (startup_outfit(i)) visit(arr.element(i).object(), Reflected);
            } else {
                for (int32_t i = 0; i < p->array_dim; ++i)
                    if (startup_outfit(i)) value(p, bytes + p->offset + size_t(i) * p->elem_size);
            }
            return;
        }
        // On the London route the Wonderland component is used for the
        // literal startup spawn. Its movement set is still live, but do
        // not treat every combat set on that template as a London seed.
        // Authored and explicit bytecode references are walked separately.
        if (london_player && p->pk == PropKind::Array && p->name == names().make("AnimSets")) {
            const auto arr = apt::Value{p, bytes + p->offset};
            for (int32_t i = 0; i < arr.array().num; ++i) {
                auto* set = arr.element(i).object();
                if (set && set->name == names().make("AS_AliceW_Movement_MB")) visit(set, Reflected);
            }
            return;
        }
        for (int32_t i = 0; i < p->array_dim; ++i)
            value(p, bytes + p->offset + size_t(i) * p->elem_size);
    }

    void fields(const Struct* cls, const uint8_t* bytes, bool london_player = false) {
        for (const auto* p : cls->all_props) field(p, bytes, london_player);
    }

    void value(const Property* p, const uint8_t* bytes) {
        switch (p->pk) {
            case PropKind::Name:
                clip_name(mem_name(bytes), Reflected);
                break;
            case PropKind::Object:
            case PropKind::Class:
            case PropKind::Component:
            case PropKind::Interface: {
                Object* o = nullptr;
                std::memcpy(&o, bytes, sizeof o);
                visit(o, Reflected);
                break;
            }
            case PropKind::Delegate: {
                ScriptDelegate d;
                std::memcpy(&d, bytes, sizeof d);
                visit(d.object, Reflected);
                if (!d.function.none()) dispatch_.insert(name_key(d.function));
                break;
            }
            case PropKind::Str: {
                const auto& text = *reinterpret_cast<const ScriptArray*>(bytes);
                if (text.data && text.num > 1 && text.num <= 256) {
                    const auto path = str_get(text);
                    if (path.find('.') != std::string::npos) visit(lk_.find_class(path), Reflected);
                }
                break;
            }
            case PropKind::Struct:
                if (const auto* type = prop_struct_type(p)) fields(type, bytes);
                break;
            case PropKind::Array: {
                const auto& arr = *reinterpret_cast<const ScriptArray*>(bytes);
                const auto* inner = prop_inner(p);
                const auto stride = prop_element_stride(inner);
                if (!arr.data || stride <= 0) break;
                for (int32_t i = 0; i < arr.num; ++i)
                    value(inner, static_cast<const uint8_t*>(arr.data) + size_t(i) * stride);
                break;
            }
            default:
                break;
        }
    }

    void visit_code(Class* cls) {
        if (!cls || !classes_.insert(cls).second) return;
        visit_code(cls->super_class());
        scan(cls);
    }

    static Class* declaring_class(Object* o) {
        for (; o; o = o->outer)
            if (o->kind == ObjKind::Class) return static_cast<Class*>(o);
        return nullptr;
    }

    // Unknown receiver expressions are conservative over every reached class.
    // Typed context operands grow this set even when no instance was visited.
    void close_dispatch() {
        size_t scanned;
        do {
            scanned = scanned_.size();
            const auto names = dispatch_;
            for (const auto key : names) {
                const auto found = implementations_.find(key);
                if (found == implementations_.end()) continue;
                for (auto* fn : found->second)
                    if (classes_.count(declaring_class(fn))) scan(fn);
            }
        } while (scanned != scanned_.size());
    }

    Class* receiver_type(const uint8_t* code, int32_t size, int32_t at) const {
        while (at >= 0 && at < size) {
            switch (code[at]) {
                case EX_Context:
                case EX_ClassContext: {
                    const auto end = script_expr_end(code, size, at + 1);
                    if (end < 0 || size - end < 11) return nullptr;
                    at = end + 11;
                    continue;
                }
                case EX_DynamicCast: case EX_MetaCast: case EX_InterfaceCast:
                case EX_ObjectConst:
                case EX_LocalVariable: case EX_DefaultVariable: case EX_InstanceVariable:
                case EX_StateVariable: case EX_LocalOutVariable: {
                    if (size - at < 9) return nullptr;
                    auto* o = lk_.object(mem_u32(code + at + 1));
                    if (!o) return nullptr;
                    if (o->kind == ObjKind::Property) {
                        auto* p = static_cast<Property*>(o);
                        if (p->pk != PropKind::Object && p->pk != PropKind::Class &&
                            p->pk != PropKind::Component && p->pk != PropKind::Interface)
                            return nullptr;
                        o = p->ref;
                    } else if (code[at] == EX_ObjectConst && o->kind == ObjKind::Object) {
                        return o->cls;
                    }
                    return o && o->kind == ObjKind::Class ? static_cast<Class*>(o) : nullptr;
                }
                default: return nullptr;
            }
        }
        return nullptr;
    }

    void scan(Struct* s) {
        if (!s || !scanned_.insert(s).second) return;
        if (s->script_size_disk && s->script.empty())
            throw std::runtime_error("missing transcoded script: " + s->path());
        if (!s->script.empty()) {
            ScriptVisitor visitor;
            const auto* code = s->script.data();
            const auto size = int32_t(s->script.size());
            std::vector<int32_t> argument_ends;
            auto target = [&](int32_t call, Name name) {
                if (!targets_.count(name.index)) return;
                const auto end = script_expr_end(code, size, call);
                if (end > call) argument_ends.push_back(end);
            };
            visitor.on_function_ref = [&](int32_t operand, uint32_t id) {
                auto* fn = lk_.object(id);
                if (fn && fn->kind == ObjKind::Function) {
                    target(operand - 1, fn->name);
                    visit_code(declaring_class(fn));
                    scan(static_cast<Function*>(fn));
                }
            };
            auto dispatch = [&](int32_t call, Name name) {
                if (!name.none()) dispatch_.insert(name_key(name));
                target(call, name);
            };
            visitor.on_virtual_call = [&](int32_t operand, Name name) { dispatch(operand - 1, name); };
            visitor.on_context = [&](int32_t at, uint16_t, int32_t, int32_t, uint8_t sub) {
                if (sub == EX_VirtualFunction || sub == EX_FinalFunction ||
                    sub == EX_GlobalFunction || sub == EX_DelegateFunction)
                    visit_code(receiver_type(code, size, at + 1));
            };
            visitor.on_native = [&](int32_t at, int native) {
                const auto found = lk_.natives_by_index().find(native);
                if (found != lk_.natives_by_index().end()) target(at, found->second->name);
            };
            visitor.on_token = [&](int32_t at, uint8_t token) {
                while (!argument_ends.empty() && at >= argument_ends.back()) argument_ends.pop_back();
                const unsigned reason = Literal | (argument_ends.empty() ? 0u : unsigned(NativeArg));
                // Names assigned to locals, arrays and component properties can
                // flow into a native through a wrapper or virtual dispatch.
                // Keep all exact FName matches within the reachable AnimSets.
                if (token == EX_NameConst && size - at >= 9)
                    clip_name(mem_name(code + at + 1), reason);
                else if (token == EX_ObjectConst && size - at >= 9)
                    visit(lk_.object(mem_u32(code + at + 1)), reason);
                else if ((token == EX_DynamicCast || token == EX_MetaCast ||
                          token == EX_InterfaceCast) && size - at >= 9) {
                    auto* cls = lk_.object(mem_u32(code + at + 1));
                    if (cls && cls->kind == ObjKind::Class) visit_code(static_cast<Class*>(cls));
                }
                else if (token == EX_DelegateFunction && size - at >= 18)
                    dispatch(at, mem_name(code + at + 10));
                else if ((token == EX_DelegateProperty || token == EX_InstanceDelegate) &&
                         size - at >= 9)
                    dispatch_.insert(name_key(mem_name(code + at + 1)));
                else if (token == EX_DefaultVariable && size - at >= 9) {
                    const auto* prop = lk_.object(mem_u32(code + at + 1));
                    if (prop && prop->kind == ObjKind::Property && prop->outer &&
                        prop->outer->kind == ObjKind::Class) {
                        auto* cls = static_cast<Class*>(prop->outer);
                        const auto* p = static_cast<const Property*>(prop);
                        visit_code(cls);
                        if (cls->cdo && cls->cdo->props) field(p, cls->cdo->props);
                    }
                } else if (token == EX_StringConst) {
                    const char* text = reinterpret_cast<const char*>(code + at + 1);
                    const auto* end = static_cast<const char*>(std::memchr(text, 0, size - at - 1));
                    if (end && end - text < 256) {
                        const std::string value(text, end);
                        if (value.find('.') != std::string::npos) visit(lk_.find(value), reason);
                    }
                }
            };
            std::string error;
            if (!walk_script(s->script, visitor, &error))
                throw std::runtime_error(s->path() + ": " + error);
        }
        const auto found = members_.find(s);
        if (found != members_.end()) for (auto* child : found->second) scan(child);
    }

    Linker& lk_;
    Assets assets_;
    std::vector<Class*> roots_, leaves_;
    Class *type_seq_, *type_mesh_, *type_set_, *type_terrain_, *type_static_, *interp_actor_;
    Class *anim_control_ = nullptr, *game_class_ = nullptr, *player_class_ = nullptr;
    Class *item_pickup_factory_ = nullptr, *static_component_ = nullptr;
    Object *player_component_ = nullptr, *wonderland_component_ = nullptr;
    bool london_ = false;
    std::set<int32_t> switched_outfits_;
    std::unordered_set<Object*> objects_, classes_, defaults_, sets_, scanned_;
    std::unordered_set<uint32_t> targets_;
    std::unordered_set<uint64_t> dispatch_;
    std::unordered_map<uint64_t, std::vector<Function*>> implementations_;
    std::unordered_map<Object*, std::vector<Struct*>> members_;
    std::unordered_map<uint64_t, unsigned> clip_names_;
};

void cook(const fs::path& dir, const fs::path& output, const ConfigDb& config,
          const Sha256Digest& config_digest, const std::string& pack_id, const std::string& level) {
    std::vector<std::string> levels;
    {
        Linker lk;
        for (const auto* script : scripts) load(lk, dir, script);
        load(lk, dir, level);
        instantiate(lk, config);
        levels = streaming_levels(lk, level);
    }
    const auto declared = levels;
    levels.erase(std::remove_if(levels.begin() + 1, levels.end(), [&](const std::string& sublevel) {
        constexpr std::string_view physx = "_PhysX";
        const auto suffix = sublevel.rfind(physx);
        if (suffix == std::string::npos ||
            sublevel.find_first_not_of("0123456789", suffix + physx.size()) != std::string::npos ||
            fs::exists(dir / (sublevel + ".upk"))) return false;
        // The console cooks directory excludes the disabled PC PhysX maps.
        std::cout << "OMIT\t" << level << '\t' << sublevel << "\tno console PhysX package\n";
        return true;
    }), levels.end());
    Linker lk;
    for (const auto* script : scripts) load(lk, dir, script);
    for (const auto& sublevel : levels) load(lk, dir, sublevel);
    instantiate(lk, config);
    if (declared != streaming_levels(lk, level))
        throw std::runtime_error("streaming graph changed between discovery and full link");
    auto assets = Closure(lk).run(levels);
    for (auto* o : animtree_legacy_level_selection(lk, levels))
        if (const auto found = assets.find(o); found != assets.end()) found->second.evidence |= Legacy;

    NativeRetention manifest;
    manifest.level = level;
    manifest.pack_id = pack_id;
    manifest.config_digest = config_digest;
    for (const auto& p : lk.packages())
        manifest.packages.emplace(p->name(), RetentionPackage{p->file_size(), p->summary().guid,
                                                              uint32_t(p->exports().size()), {}});
    std::map<std::pair<std::string, uint32_t>, Object*> sorted;
    for (const auto& [o, row] : assets) sorted.emplace(std::make_pair(o->package->name(), o->export_index), o);
    std::cout << "LEVEL\t" << level << '\t' << levels.size() - 1 << " streamed sublevels\n";
    for (const auto& name : levels) std::cout << "MAP\t" << level << '\t' << name << '\n';
    for (const auto& [key, o] : sorted) {
        const auto& [package, index] = key;
        const auto& row = assets.at(o);
        manifest.packages.at(package).rows.push_back({index, row.kind});
        std::cout << "EXPORT\t" << level << '\t' << package << '\t' << index + 1 << '\t'
                  << kind_name(row.kind) << '\t' << o->package->exports()[index].serial_size << '\t'
                  << row.evidence << '\t' << o->path();
        if (row.kind == RetainedKind::Sequence)
            std::cout << '\t' << names().str(apt::property(o, "SequenceName").as<Name>(PropKind::Name));
        std::cout << '\n';
    }
    // Audit only: expose concrete cross-package references the old selector
    // can see once the late level is present, but not from the persistent map.
    const auto initial = animtree_legacy_level_selection(lk, {level});
    const std::unordered_set<Object*> initial_set(initial.begin(), initial.end());
    const std::set<std::string> shared(std::begin(scripts), std::end(scripts));
    for (size_t i = 1; i < levels.size(); ++i) {
        std::set<std::string> added;
        for (auto* o : animtree_legacy_level_selection(lk, {levels[i]})) {
            if (o && o->package && shared.count(o->package->name()) && !initial_set.count(o) && assets.count(o))
                added.insert(o->path());
        }
        for (const auto& path : added)
            std::cout << "STREAM_SHARED\t" << level << '\t' << levels[i] << '\t' << path << '\n';
    }
    const auto bytes = encode_native_retention(manifest);
    const auto path = output / (level + ".nrm");
    const auto tmp = path.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        out.close();
        if (!out) throw std::runtime_error("cannot write " + tmp);
    }
    NativeRetention check;
    std::string error;
    if (check.open(tmp, level, error) != NativeRetention::Open::Ready)
        throw std::runtime_error(error);
    for (const auto& p : lk.packages())
        if (!check.validate(*p, error)) throw std::runtime_error(error);
    fs::rename(tmp, path);
    std::cout << "IMAGE\t" << level << '\t' << sorted.size() << '\t' << bytes.size() << '\n';
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::cerr << "usage: amr_native_retention_cook PACKAGE_DIR COALESCED PACK_ID_FILE OUTPUT_DIR [PERSISTENT_LEVEL...]\n";
        return 2;
    }
    try {
        detmath::configure_fp();
        ConfigDb config;
        std::string error;
        Sha256Digest config_digest{};
        if (!load_coalesced(argv[2], &config, &error, &config_digest)) throw std::runtime_error(error);
        const auto pack_id = read_pack_stamp(argv[3]);
        if (pack_id.empty()) throw std::runtime_error("invalid target pack-id file");
        const fs::path output = argv[4];
        fs::create_directories(output);
        if (argc == 5) {
            for (const char* level : {"Chapter1_L1_P", "Chapter1_W1_P", "Chapter1_W2_P"})
                cook(argv[1], output, config, config_digest, pack_id, level);
        } else {
            for (int i = 5; i < argc; ++i) cook(argv[1], output, config, config_digest, pack_id, argv[i]);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "native retention cook: " << e.what() << '\n';
        return 1;
    }
}
