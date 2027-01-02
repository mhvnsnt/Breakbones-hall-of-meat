#include "scene_binding.h"
#include "object_path_match.h"
#include "host_checks.h"
#include "collision.h"
#include "linker.h"
#include "package.h"
#include "props.h"
#include "streaming.h"
#include "world.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unordered_map>
namespace amr {
namespace {
// Made in play: no package holds it, and it stands in the persistent level.
bool made(const Object* actor) { return actor && actor->export_index < 0; }
// What is made has no package of its own: that of its level counts.
bool of_this_game(const Object* component) {
    const auto* actor = component->outer;
    const auto* package = component->package ? component->package : made(actor) && actor->outer ? actor->outer->package : nullptr;
    return package && package->summary().is_me();
}
bool flag(Object* o, const char* n) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
    return p && o->props && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}
bool fixed_local_pose(Object* o, const char* name, const float expected[3]) {
    Property* p=o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (!p || !o->props) return true;
    if (p->pk!=PropKind::Struct || p->size()<12) return false;
    float v[3]; std::memcpy(v,o->props+p->offset,12);
    for(int k=0;k<3;++k) if(v[k]!=expected[k]) return false;
    return true;
}
bool supported_component(Object* c) {
    const float zero[3]={0,0,0}, one[3]={1,1,1};
    if (!fixed_local_pose(c,"Translation",zero) || !fixed_local_pose(c,"Rotation",zero) ||
        !fixed_local_pose(c,"Scale3D",one) || !fixed_local_pose(c->outer,"PrePivot",zero)) return false;
    Property* scale=c->cls->find_prop(names().make("Scale"));
    float value=1; if(scale && c->props) std::memcpy(&value,c->props+scale->offset,4);
    if(value!=1) return false;
    Property* base=c->outer->cls->find_prop(names().make("Base"));
    Object* parent=nullptr; if(base && c->outer->props) std::memcpy(&parent,c->outer->props+base->offset,sizeof parent);
    return !parent;
}
void actor_matrix(Object* o, float m[16]) {
    // The vertices already contain the pivot. Only the actor frame moves.
    float s[3]; collision_actor_transform(o, m, s, false);
    for (int c=0;c<3;++c) for(int row=0;row<3;++row) m[4*c+row] *= s[c];
}
// `slot` holds where the last one was found, the actors of a level stand together.
Object* resolve_actor(const SceneBinding& b, World& w, size_t* slot = nullptr) {
    const auto& actors = w.actors();
    if (w.linker().profile() == GameProfile::MirrorsEdge) {
        // The package path index can also contain templates or unloaded actors.
        auto* linked = w.linker().find(b.actor);
        const auto from = actors.begin() + std::ptrdiff_t(slot ? std::min(*slot, actors.size()) : 0);
        auto it = linked ? std::find(from, actors.end(), linked) : actors.end();
        if (linked && it == actors.end()) {
            it = std::find(actors.begin(), from, linked);
            if (it == from) it = actors.end();
        }
        if (linked && it != actors.end() && object_path_equals(linked, b.actor)) {
            if (slot) *slot = size_t(it - actors.begin());
            return linked;
        }
    }
    const auto short_name = b.actor.substr(b.actor.find_last_of('.') + 1);
    // A package can store "Foo_1" literally or as Foo with instance 2.
    // Filter on both possible indices before formatting any actor names.
    // Unloaded streaming levels can otherwise format the entire actor list
    // again on every spawn or despawn. Keep the final paths case-sensitive.
    const uint32_t literal = names().find(short_name);
    const auto suffix = short_name.rfind('_');
    const uint32_t numbered = suffix == std::string::npos ? UINT32_MAX
                                                        : names().find(short_name.substr(0, suffix));
    for (size_t i = 0; i < actors.size(); ++i) {
        Object* candidate = actors[i];
        if (!candidate || candidate->name.index != (candidate->name.number ? numbered : literal)) continue;
        if (names().str(candidate->name) == short_name && object_path_equals(candidate, b.actor)) {
            if (slot) *slot = i;
            return candidate;
        }
    }
    return nullptr;
}
Object* mesh_component(Object* a, int32_t bound = -1) {
    Object* c = nullptr;
    if (bound >= 0) {
        if (a->props) std::memcpy(&c, a->props + bound, sizeof c);
        return c;
    }
    Property* p = a && a->cls ? a->cls->find_prop(names().make("StaticMeshComponent")) : nullptr;
    if (p && a->props && (p->pk == PropKind::Component || p->pk == PropKind::Object))
        std::memcpy(&c, a->props + p->offset, sizeof c);
    return c;
}
bool matches_path(Object* o, const std::vector<Name>& path) {
    for (Name part : path) {
        if (!o || o->name != part) return false;
        o = o->outer;
    }
    return !o;
}
SceneBindingState binding_state(const SceneBinding& b, World& w, const StreamingState* stream,
                                Object* a, Object* c) {
    auto* level = a->outer;
    if (!level || !level->package || c->outer != a || !scene_binding_target(c) ||
        !w.is_live(a) || !c->props) return {};
    if (!level->package->summary().is_me() && !supported_component(c)) return {};
    float live[16];
    actor_matrix(a, live);
    SceneBindingState s;
    s.resolved = scene_binding_delta(b.baked_actor, live, s.delta);
    const auto& name = level->package->name();
    const bool level_visible = !stream || (made(a) && !stream->find(name)) || (stream->is_loaded(name) && stream->is_visible(name));
    s.visible = s.resolved && level_visible && !flag(a,"bHidden") && !flag(a,"bDeleteMe") &&
                !flag(c,"HiddenGame");
    return s;
}
// Appends a binding for each actor that wears a body of the scene, and tells the bodies where theirs are.
// Returns the actors whose cooked mesh must not show. One with a mesh that the scene does not hold (a scene cooked
// before the bodies) keeps its cooked mesh.
std::vector<const Object*> add_wearers(std::vector<SceneBinding>& bs, const World& w,
                                       std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
    const size_t placed = bs.size();
    std::vector<const Object*> swapped;
    ranges.assign(placed, {0, 0});
    const auto& swaps = w.mesh_swaps();
    if (swaps.empty()) return swapped;
    struct Look { const World::MeshSwap* swap; std::string mesh, level; };
    std::vector<Look> looks;
    for (const auto& s : swaps) {
        if (s.mesh == s.placed || !s.actor->outer) continue;
        if (s.mesh) looks.push_back({&s, s.mesh->path(), s.actor->outer->path()});
        else swapped.push_back(s.actor);
    }
    for (size_t i = 0; i < placed && !looks.empty(); ++i) {
        if (!bs[i].body()) continue;
        const uint32_t first = uint32_t(bs.size());
        for (auto it = looks.begin(); it != looks.end();) {
            if (it->mesh != bs[i].component || (it->level != bs[i].level && !made(it->swap->actor))) { ++it; continue; }
            SceneBinding b;
            b.actor = it->swap->actor->path();
            b.component = it->swap->component->path();
            b.level = it->level;
            std::memcpy(b.baked_actor, bs[i].baked_actor, sizeof b.baked_actor);
            bs.push_back(std::move(b));
            swapped.push_back(it->swap->actor);
            it = looks.erase(it);
        }
        ranges[i] = {first, uint32_t(bs.size()) - first};
    }
    std::sort(swapped.begin(), swapped.end());
    return swapped;
}
SceneBindingState body_state(std::pair<uint32_t, uint32_t> range) {
    SceneBindingState s;
    for (int k = 0; k < 4; ++k) s.delta[5*k] = 1.f;
    s.resolved = true;
    s.first = range.first;
    s.count = range.second;
    return s;
}
SceneBindingState late_state(const SceneBinding& b, const StreamingState* stream) {
    auto s = body_state({0, 0});
    s.visible = !stream || (stream->is_loaded(b.component) && stream->is_visible(b.component));
    return s;
}
bool is_swapped(const std::vector<const Object*>& swapped, const Object* actor) {
    return !swapped.empty() && std::binary_search(swapped.begin(), swapped.end(), actor);
}
}
const char* scene_door_path() {
    return "Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.InterpActor_0";
}
bool scene_binding_target(Object* c) {
    if (!c || !c->outer || !c->cls || !same_name(names().str(c->cls->name), "StaticMeshComponent")) return false;
    if (of_this_game(c))
        return c->outer->cls && (c->outer->cls->name == names().make("InterpActor") || made(c->outer));
    return c->outer->path() == scene_door_path();
}
bool capture_scene_binding(Object* c, SceneBinding* out) {
    if (!out || !scene_binding_target(c) || !c->outer->outer) return false;
    // PC vertices already include the component-local pose and PrePivot.
    // A world-space actor delta moves that entire baked pose together.
    if ((!c->package || !c->package->summary().is_me()) && !supported_component(c)) return false;
    out->actor = c->outer->path(); out->component = c->path();
    out->level = c->outer->outer->path(); actor_matrix(c->outer, out->baked_actor);
    return true;
}
void scene_matrix_multiply(const float a[16], const float b[16], float out[16]) {
    float t[16] = {};
    for(int c=0;c<4;++c) for(int r=0;r<4;++r)
        for(int k=0;k<4;++k) t[4*c+r] += a[4*k+r]*b[4*c+k];
    std::memcpy(out,t,sizeof t);
}
bool scene_binding_delta(const float b[16], const float live[16], float out[16]) {
    for(int i=0;i<16;++i) if(!std::isfinite(b[i]) || !std::isfinite(live[i])) return false;
    if (b[3]!=0 || b[7]!=0 || b[11]!=0 || b[15]!=1) return false;
    for(int a=0;a<3;++a) for(int c=a+1;c<3;++c) {
        float dot=0, na=0, nc=0;
        for(int r=0;r<3;++r) { dot+=b[4*a+r]*b[4*c+r]; na+=b[4*a+r]*b[4*a+r]; nc+=b[4*c+r]*b[4*c+r]; }
        if(std::fabs(dot)>1e-5f*std::sqrt(na*nc)) return false;
    }
    float inv[16] = {}; inv[15]=1;
    // Baked actor columns are orthogonal rotation axes times scale.
    for(int c=0;c<3;++c) {
        float norm=0; for(int r=0;r<3;++r) norm += b[4*c+r]*b[4*c+r];
        if(norm < 1e-12f) return false;
        for(int r=0;r<3;++r) inv[4*r+c]=b[4*c+r]/norm;
    }
    for(int r=0;r<3;++r) for(int c=0;c<3;++c) inv[12+r] -= inv[4*c+r]*b[12+c];
    scene_matrix_multiply(live, inv, out); return true;
}
std::vector<SceneBindingState> sync_scene_bindings(const std::vector<SceneBinding>& scene,
    World& w, const StreamingState* stream) {
    auto bs = scene;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    const auto swapped = add_wearers(bs, w, ranges);
    std::vector<SceneBindingState> states(bs.size());
    for(size_t i=0;i<bs.size();++i) {
        const auto& b=bs[i];
        if (b.body()) { states[i] = body_state(ranges[i]); continue; }
        if (b.late()) { states[i] = late_state(b, stream); continue; }
        auto* a = resolve_actor(b, w);
        auto* c = mesh_component(a);
        if (a && c && a->outer && c->path()==b.component && a->outer->path()==b.level)
            states[i] = binding_state(b, w, stream, a, c);
        if (i < scene.size() && is_swapped(swapped, a)) states[i].visible = false;
    }
    return states;
}

bool mover_bind_slow = std::getenv("ME_MOVER_BIND_SLOW") != nullptr;

SceneBindingPlan::SceneBindingPlan(const std::vector<SceneBinding>& bindings)
    : bindings_(bindings), targets_(bindings.size()), states_(bindings.size()), placed_(bindings.size()) {
    for (size_t i = 0; i < placed_; ++i) {
        targets_[i].late = bindings_[i].late();
        if (!bindings_[i].body()) continue;
        targets_[i].body = true;
        states_[i] = body_state({0, 0});
    }
}

size_t SceneBindingPlan::placed_actors() const {
    return size_t(std::count_if(targets_.begin(), targets_.begin() + std::ptrdiff_t(placed_), [](const Target& t) { return !t.body && !t.late; }));
}

// A mesh change is rare next to the frames, so the wearers are listed anew. Each keeps what is known of it.
void SceneBindingPlan::follow_swaps(World& w) {
    std::unordered_map<std::string, Target> known;
    if (!mover_bind_slow && generation_ == w.generation())
        for (size_t i = placed_; i < targets_.size(); ++i)
            if (targets_[i].actor) known.emplace(std::move(bindings_[i].component), std::move(targets_[i]));
    bindings_.resize(placed_);
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    swapped_ = add_wearers(bindings_, w, ranges);
    targets_.resize(placed_);
    targets_.resize(bindings_.size());
    states_.resize(placed_);
    states_.resize(bindings_.size());
    for (size_t i = 0; i < placed_; ++i) if (targets_[i].body) states_[i] = body_state(ranges[i]);
    for (size_t i = placed_; i < bindings_.size(); ++i) {
        const auto it = known.find(bindings_[i].component);
        if (it == known.end()) continue;
        targets_[i] = std::move(it->second);
        targets_[i].valid = false;  // the delta counts from the place of its body
    }
    swap_revision_ = w.mesh_swap_revision();
}

void SceneBindingPlan::replace(const std::vector<SceneBinding>& bindings) {
    SceneBindingPlan next(bindings);
    next.questions_ = questions_;
    if (!mover_bind_slow) {
        std::unordered_map<std::string_view, size_t> known;
        for (size_t i = 0; i < placed_; ++i)
            if (!targets_[i].component_path.empty()) known.emplace(bindings_[i].component, i);
        for (size_t i = 0; i < bindings.size(); ++i) {
            const auto& b = next.bindings_[i];
            const auto found = known.find(b.component);
            if (found == known.end()) continue;
            const auto& was = bindings_[found->second];
            if (was.actor != b.actor || was.level != b.level) continue;
            next.targets_[i] = targets_[found->second];
            next.states_[i] = states_[found->second];
            // The delta counts from the baked place.
            if (std::memcmp(was.baked_actor, b.baked_actor, sizeof b.baked_actor)) next.targets_[i].valid = false;
        }
        next.revision_ = revision_;
        next.generation_ = generation_;
    }
    *this = std::move(next);
}

#if ME_HOST_CHECKS
namespace {
struct BindingCheck {
    const bool on = std::getenv("ME_CHECK_MOVER_BIND") != nullptr;
    unsigned long long syncs = 0, bindings = 0, wrong = 0;
    ~BindingCheck() {
        if (on) std::printf("ME_CHECK_MOVER_BIND syncs=%llu bindings=%llu wrong=%llu\n", syncs, bindings, wrong);
    }
} binding_check;
}
void SceneBindingPlan::check(World& w, const StreamingState* stream) const {
    if (!binding_check.on) return;
    const std::vector<SceneBinding> scene(bindings_.begin(), bindings_.begin() + std::ptrdiff_t(placed_));
    const auto expected = sync_scene_bindings(scene, w, stream);
    ++binding_check.syncs;
    if (expected.size() != states_.size()) {
        if (!binding_check.wrong++) std::fprintf(stderr, "ME_CHECK_MOVER_BIND differs: %u states, not %u\n",
                                                 unsigned(states_.size()), unsigned(expected.size()));
        return;
    }
    for (size_t i = 0; i < states_.size(); ++i) {
        const auto &a = states_[i], &b = expected[i];
        ++binding_check.bindings;
        if (a.visible == b.visible && a.resolved == b.resolved && a.first == b.first &&
            a.count == b.count && !std::memcmp(a.delta, b.delta, sizeof a.delta)) continue;
        if (!binding_check.wrong++)
            std::fprintf(stderr, "ME_CHECK_MOVER_BIND differs: %s\n", bindings_[i].component.c_str());
    }
}
#endif

bool SceneBindingPlan::Flag::get(const Object* o) const {
    if (!mask) return false;
    uint32_t bits;
    std::memcpy(&bits, o->props + offset, sizeof bits);
    return (bits & mask) != 0;
}

void SceneBindingPlan::Target::bind(Object* a, Object* c, const Target* like) {
    mesh = -1;
    valid = false;
    level = size_t(-1);
    if (!a->outer->package || !a->outer->package->summary().is_me() ||
        !of_this_game(c) || !scene_binding_target(c)) return;
    if (like && like->actor_class == a->cls->id && like->component_class == c->cls->id) {
        location = like->location, rotation = like->rotation, scale = like->scale, scale3d = like->scale3d;
        hidden = like->hidden, deleted = like->deleted, hidden_game = like->hidden_game;
        actor_class = like->actor_class, component_class = like->component_class;
        mesh = like->mesh;
        level = like->level;
        return;
    }
    auto field = [&](const char* name) { return a->cls->find_prop(names().make(name)); };
    auto vector_offset = [&](const char* name) {
        auto* p = field(name);
        return p && p->pk == PropKind::Struct && p->size() >= 12 ? p->offset : -1;
    };
    location = vector_offset("Location");
    rotation = vector_offset("Rotation");
    scale3d = vector_offset("DrawScale3D");
    auto* ds = field("DrawScale");
    if (location < 0 || rotation < 0 || scale3d < 0 || !ds || ds->pk != PropKind::Float) return;
    scale = ds->offset;
    auto bits = [](Property* p) {
        return p && p->pk == PropKind::Bool ? Flag{p->offset, p->bool_mask} : Flag{};
    };
    hidden = bits(field("bHidden"));
    deleted = bits(field("bDeleteMe"));
    hidden_game = bits(c->cls->find_prop(names().make("HiddenGame")));
    actor_class = a->cls->id;
    component_class = c->cls->id;
    mesh = field("StaticMeshComponent")->offset;
}

void SceneBindingPlan::Target::update(const SceneBinding& binding, Object* a, Object* c,
                                      const StreamingState* stream, SceneBindingState& state) {
    struct Pose { Vec3 location; Rot3 rotation; float scale; Vec3 scale3d; } live;
    static_assert(sizeof live == sizeof transform);
    std::memcpy(&live.location, a->props + location, sizeof live.location);
    std::memcpy(&live.rotation, a->props + rotation, sizeof live.rotation);
    std::memcpy(&live.scale, a->props + scale, sizeof live.scale);
    std::memcpy(&live.scale3d, a->props + scale3d, sizeof live.scale3d);
    if (!valid || std::memcmp(&live, transform, sizeof live)) {
        std::memcpy(transform, &live, sizeof live);
        // Same columns and multiplication order as actor_matrix. Looking
        // up fields by name here would touch game-thread caches.
        float matrix[16] = {};
        const auto& rot = live.rotation;
        collision_rot_axes(rot.pitch, rot.yaw, rot.roll, matrix, matrix + 4, matrix + 8);
        const float scales[] = {live.scale * live.scale3d.x, live.scale * live.scale3d.y,
                                live.scale * live.scale3d.z};
        for (int col = 0; col < 3; ++col)
            for (int row = 0; row < 3; ++row) matrix[4 * col + row] *= scales[col];
        matrix[12] = live.location.x;
        matrix[13] = live.location.y;
        matrix[14] = live.location.z;
        matrix[15] = 1.f;
        state = {};
        state.resolved = scene_binding_delta(binding.baked_actor, matrix, state.delta);
        valid = true;
    }
    state.visible = state.resolved && !hidden.get(a) && !deleted.get(a) && !hidden_game.get(c);
    if (!stream || !state.visible) return;
    const auto& levels = stream->levels();
    const auto& name = a->outer->package->name();
    if (level >= levels.size() || levels[level].name != name) {
        const auto* found = stream->find(name);
        if (!found) {
            state.visible = made(a);
            return;
        }
        level = size_t(found - levels.data());
    }
    state.visible = levels[level].loaded && levels[level].visible;
}

const std::vector<SceneBindingState>& SceneBindingPlan::sync(World& w, const StreamingState* stream) {
    sync_impl(w, stream, false);
    return states_;
}

namespace {
// The package places an actor with this path, alive or not.
bool placed_by_package(const Linker& lk, const std::string& path) {
    const auto dot = path.find('.');
    if (dot == std::string::npos) return false;
    for (const auto& package : lk.packages()) {
        if (package->name() != path.substr(0, dot)) continue;
        const auto& exports = package->exports();
        const auto last = path.substr(path.rfind('.') + 1);
        for (const auto& e : exports) {
            if (names().str(e.name) != last) continue;
            std::string full = last;
            int32_t outer = e.outer;
            for (int depth = 0; outer > 0 && size_t(outer) <= exports.size() && depth < 16; ++depth) {
                full = names().str(exports[size_t(outer) - 1].name) + "." + full;
                outer = exports[size_t(outer) - 1].outer;
            }
            if (!outer && package->name() + "." + full == path) return true;
        }
    }
    return false;
}
}
size_t SceneBindingPlan::absent(World& w, const StreamingState& stream, const std::vector<std::string>& zone) const {
    size_t count = 0;
    for (size_t i = 0; i < bindings_.size(); ++i) {
        if (states_[i].resolved) continue;
        const auto name = bindings_[i].level.substr(0, bindings_[i].level.find('.'));
        const auto* level = stream.find(name);
        if (level && !level->loaded) {
            const bool late = std::any_of(bindings_.begin(), bindings_.end(), [&](const auto& b) { return b.late() && b.component == name; });
            if (!late && std::find(zone.begin(), zone.end(), name) == zone.end()) continue;
        } else {  // in memory; the persistent level has no streaming row
            auto* actor = resolve_actor(bindings_[i], w);
            if ((actor && w.is_live(actor)) || !placed_by_package(w.linker(), bindings_[i].actor)) continue;
        }
        ++count;
    }
    return count;
}

const std::vector<SceneBindingState>* SceneBindingPlan::sync_bound(World& w, const StreamingState* stream) {
    return sync_impl(w, stream, true) ? &states_ : nullptr;
}

bool SceneBindingPlan::sync_impl(World& w, const StreamingState* stream, bool bound_only) {
    const auto& actors = w.actors();
    const uint64_t actor_rev = w.actor_list_revision();
    const auto revision = w.linker().binding_revision();
    const bool same_world = generation_ == w.generation();
    const bool reuse = same_world && revision_ == revision;
    if (swap_revision_ != w.mesh_swap_revision() || (!same_world && (swap_revision_ || !swapped_.empty()))) {
        if (bound_only) return false;
        follow_swaps(w);
    }
    // A target that was bound in this sync, against the packages as they are now.
    const Target* like = nullptr;
    size_t near = 0;
    for (size_t i = 0; i < bindings_.size(); ++i) {
        const auto& b = bindings_[i];
        auto& target = targets_[i];
        if (target.body) continue;
        if (target.late) { states_[i] = late_state(b, stream); continue; }
        if (stream && same_world && target.component_path.empty() &&
            target.miss_revision == actor_rev) {
            continue;
        }
        Object* a = target.slot < actors.size() ? actors[target.slot] : nullptr;
        if (!mover_bind_slow && same_world && target.actor && a != target.actor) {
            // Actors join the list at its end, so one that is still there only moved down.
            for (size_t slot = std::min(target.slot, actors.size()); slot-- > 0;) {
                if (actors[slot] != target.actor) continue;
                target.slot = slot;
                a = actors[slot];
                break;
            }
        }
        Object* c = nullptr;
        if (reuse && target.mesh >= 0 && a && a->props && a->cls && a->cls->id == target.actor_class)
            std::memcpy(&c, a->props + target.mesh, sizeof c);
        if (bound_only && (!reuse || target.mesh < 0)) return false;
        if (reuse && target.mesh < 0) c = mesh_component(a);
        if (!mover_bind_slow && !reuse && same_world && a && a == target.actor && !target.component_path.empty() &&
            w.is_live(a) && a->cls && a->outer && a->outer->package) {
            // Other packages came or went. The actor is still in the list: read its class again and
            // spare the search. The names below prove that it is the same one.
            c = mesh_component(a, like && like->actor_class == a->cls->id ? like->mesh : -1);
            if (c && c->outer == a && c->cls && matches_path(c, target.component_path)) {
                const bool valid = target.valid;  // the matrix depends on the place alone
                const size_t level = target.level;  // read together with its name
                target.bind(a, c, like);
                target.valid = valid;
                target.level = level;
                if (target.mesh >= 0) like = &target;
            } else c = nullptr;
        }
        if (!c || c->outer != a || !matches_path(c, target.component_path) ||
            (target.mesh >= 0 && (!c->cls || c->cls->id != target.component_class ||
                                 !a->outer || !a->outer->package))) {
            if (bound_only) return false;
            target.mesh = -1;
            target.actor = nullptr;
            states_[i] = {};
            target.component_path.clear();
            ++questions_;
            target.slot = mover_bind_slow ? 0 : near;
            a = resolve_actor(b, w, &target.slot);
            c = mesh_component(a);
            if (!a || !c || c->outer != a || !a->outer || !object_path_equals(c, b.component) ||
                !object_path_equals(a->outer, b.level)) {
                target.miss_revision = actor_rev;
                continue;
            }
            size_t depth = 0;
            for (Object* o = c; o && depth < 64; o = o->outer) ++depth;
            target.component_path.reserve(depth);
            for (Object* o = c; o && target.component_path.size() < 64; o = o->outer)
                target.component_path.push_back(o->name);
            target.miss_revision = ~uint64_t(0);
            target.actor = a;
            near = target.slot;
            target.bind(a, c, mover_bind_slow ? nullptr : like);
            if (target.mesh >= 0) like = &target;
        }
        if (target.mesh < 0) {
            states_[i] = binding_state(b, w, stream, a, c);
        } else if (!w.is_live(a) || !c->props) {
            target.valid = false;
            states_[i] = {};
        } else {
            target.update(b, a, c, stream, states_[i]);
        }
        if (i < placed_ && is_swapped(swapped_, a)) states_[i].visible = false;
    }
    generation_ = w.generation();
    revision_ = revision;
    return true;
}
}
