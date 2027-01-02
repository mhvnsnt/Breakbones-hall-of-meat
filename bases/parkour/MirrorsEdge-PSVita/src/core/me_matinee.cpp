#include "me_matinee.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

#include "animtree.h"
#include "audio_runtime.h"
#include "detmath.h"
#include "engine_events.h"
#include "face_anim.h"
#include "field_row.h"
#include "kismet.h"
#include "matinee.h"
#include "particle_source.h"
#include "pose_plan.h"
#include "stream.h"
#include "world.h"

namespace amr {
static Object* clip_of_set(Object* group, int set, Name name) {
    const auto sets = apt::property(group, "GroupAnimSets");
    if (set >= sets.array().num) return nullptr;
    const auto clips = apt::property(sets.element(set).object(), "Sequences");
    for (int i = 0; i < clips.array().num; ++i) {
        auto* clip = clips.element(i).object();
        if (clip && apt::property(clip, "SequenceName").as<Name>(PropKind::Name) == name) return clip;
    }
    return nullptr;
}

static MeClipEvents clip_events(Object* clip) {
    MeClipEvents events;
    if (!clip) return events;
    events.length = apt::property(clip, "SequenceLength").as<float>(PropKind::Float);
    const auto list = apt::property(clip, "Notifies");
    for (int i = 0; i < list.array().num; ++i)
        events.list.push_back({list.element(i).field("Time").as<float>(PropKind::Float), list.element(i).field("Notify").object()});
    return events;
}

Object* me_matinee_clip(Object* group, Name name, const Object* mesh) {
    const bool first_person = me_first_person_rig(mesh);
    const auto sets = apt::property(group, "GroupAnimSets");
    // BeginAnimControl installs set zero in Mesh1p, set one in Mesh3p.
    // The clips can share a name and have different root orientations.
    for (int i = first_person ? std::min(1, sets.array().num) - 1 : sets.array().num - 1; i >= 0; --i)
        if (auto* clip = clip_of_set(group, i, name)) return clip;
    return nullptr;
}

// The clip that a key of `track` names, for the rig with this mesh.
static Object* track_clip(Object* track, Name name, const Object* mesh, const std::vector<Object*>& channels) {
    auto* clip = me_matinee_clip(track->outer, name, mesh);
    // Scraper's follow-up references the preceding group's player clip.
    // Never search unrelated rigs or fall through to the third-person set.
    if (!clip && me_first_person_rig(mesh)) {
        for (auto* other : channels) {
            if (other == track) continue;
            clip = me_matinee_clip(other->outer, name, mesh);
            if (clip) break;
        }
    }
    return clip;
}

MeGroupActors me_group_actors(Object* op) {
    MeGroupActors groups;
    const auto links = apt::property(op, "VariableLinks");
    for (int i = 0; i < links.array().num; ++i) {
        const auto link = links.element(i);
        const auto desc = NameTable::lower(str_get(link.field("LinkDesc").as<ScriptArray>(PropKind::Str)));
        if (desc.empty()) continue;
        const auto vars = link.field("LinkedVariables");
        for (int j = 0; j < vars.array().num; ++j) {
            auto* var = vars.element(j).object();
            auto* actor = apt::is_a(var, "Actor") ? var : apt::property(var, "ObjValue").object();
            if (!apt::is_a(actor, "Actor")) continue;
            auto& actors = groups[desc];
            if (std::find(actors.begin(), actors.end(), actor) != actors.end()) continue;
            // A group has one instance for each of its actors (0x00e4f688). Player
            // variables resolve separately at activation and never replace a rig.
            if (actors.empty()) actors.push_back(actor);
            else if (apt::is_a(actor, "SkeletalMeshActor") && !apt::is_a(actors.front(), "SkeletalMeshActor"))
                actors.front() = actor;
            else if (apt::is_a(actor, "SkeletalMeshActorMAT")) actors.insert(actors.begin(), actor);
            else if (apt::is_a(actor, "SkeletalMeshActor") || !apt::is_a(actors.front(), "SkeletalMeshActor")) actors.push_back(actor);
        }
    }
    return groups;
}

Object* me_bone_parent(Object* actor) {
    auto* parent = apt::property(actor, "BaseSkelComponent").object();
    return parent && parent->outer == apt::property(actor, "Base").object() ? parent->outer : nullptr;
}

Object* me_cast_mesh(Object* component) {
    for (auto* c = component; c; c = c->archetype) {
        if (auto* mesh = apt::property(c, "SkeletalMesh").object()) return mesh;
        if (c == c->archetype) break;
    }
    return apt::property(component ? component->outer : nullptr, "ReplicatedMesh").object();
}

bool me_first_person_rig(const Object* mesh) {
    Name cine;
    return mesh && apt::existing_name("CINE_Female1p", &cine) && mesh->name == cine;
}

bool me_transparent_rig(Object* component, size_t material_count) {
    const auto overrides = apt::property(component, "Materials");
    Name transparent;
    if (!material_count || overrides.array().num < int(material_count) ||
        !apt::existing_name("M_Transparent", &transparent)) return false;
    for (size_t i = 0; i < material_count; ++i) {
        auto* material = overrides.element(int(i)).object();
        if (!material || material->name != transparent) return false;
    }
    return true;
}

bool MeMatineeCast::prepare(World& w, std::string& error) {
    if (!prepare_level(w, "Tutorial_p", error)) return false;
    if (!celeste_) {
        error = "SP00 Celeste has no bound Matinee tracks";
        return false;
    }
    return true;
}

bool MeMatineeCast::prepare_level(World& w, const std::string& name, std::string& error) {
    auto* runner = name == "Tutorial_p" ? w.linker().find("CH_Celeste.SK_Celeste") : nullptr;
    auto* matinee = w.kismet()->matinee();
    std::map<Object*, std::vector<Object*>> channels;
    // A movement-only target can be bound before it appears in the world
    // actor list. Keep the first authored reference, including those rigs.
    std::vector<Object*> order;
    auto add_channel = [&](Object* actor) -> std::vector<Object*>& {
        auto [it, added] = channels.try_emplace(actor);
        if (added) order.push_back(actor);
        return it->second;
    };
    for (const auto& target : matinee->skeletal_targets(name)) {
        auto& tracks = add_channel(target.actor);
        if (!target.movement) tracks.push_back(target.track);
    }
    if (channels.empty()) return true;
    std::vector<Object*> children;
    for (auto* actor : w.actors()) {
        if (!actor || !actor->package || actor->package->name() != name) continue;
        if (me_bone_parent(actor)) children.push_back(actor);
    }
    // A visible skeletal child can ride an invisible track-driven carrier.
    // Only follow real Base links, never an orphaned BaseSkelComponent.
    for (auto* child : children)
        if (channels.count(w.get_object(child, "Base")) && apt::is_a(child, "SkeletalMeshActor"))
            add_channel(child);

    for (auto* actor : order) {
        const auto& tracks = channels.at(actor);
        if (!actor->package || actor->package->name() != name || !w.is_live(actor)) continue;
        auto* component = apt::property(actor, "SkeletalMeshComponent").object();
        if (!component || component->outer != actor || actors_.count(component)) continue;
        // Some authored connectors are empty anchors (e.g. the crow
        // flight in Cranes). Their movement remains owned by Matinee.
        if (!me_cast_mesh(component)) continue;
        MeMatineeActor binding;
        if (!binding.prepare(w, actor, component, tracks, error)) return false;
        if (!binding.component()) continue;
        auto& live = actors_.emplace(component, std::move(binding)).first->second;
        cast_order_.push_back(&live);
        if (!tracks.empty()) matinee->register_anim_channel(actor);
        if (runner && live.mesh_asset_ == runner) celeste_ = &live;
    }
    for (auto* child : children) {
        auto* base = apt::property(child, "BaseSkelComponent").object();
        auto it = actors_.find(base);
        if (it == actors_.end() || it->second.level_ != name) continue;
        auto& links = it->second.bone_children_;
        if (std::find(links.begin(), links.end(), child) == links.end()) links.push_back(child);
    }
    // Resolve each attachment chain once, while level objects are valid.
    // A child may have animation tracks of its own (Scraper's helicopter).
    placement_order_.clear();
    std::unordered_set<Object*> visited;
    std::vector<MeMatineeActor*> chain;
    for (auto* rig : cast_order_) {
        if (rig->bone_children_.empty()) continue;
        chain.clear();
        while (visited.insert(rig->component_).second) {
            chain.push_back(rig);
            auto* actor = rig->component_->outer;
            if (!me_bone_parent(actor)) break;
            auto parent = actors_.find(apt::property(actor, "BaseSkelComponent").object());
            if (parent == actors_.end() || parent->second.level_ != rig->level_) break;
            rig = &parent->second;
        }
        placement_order_.insert(placement_order_.end(), chain.rbegin(), chain.rend());
    }
    return true;
}

std::vector<Object*> MeMatineeCast::clips(Object* actor, Object* track, const std::vector<Object*>& tracks) {
    std::vector<Object*> found;
    auto* component = apt::property(actor, "SkeletalMeshComponent").object();
    const auto* mesh = component ? me_cast_mesh(component) : nullptr;
    // Socket parents can acquire children after streaming, through SeqAct_AttachToActor.
    const auto materials = size_t(std::max(0, apt::property(component, "Materials").array().num));
    if (!mesh || (me_transparent_rig(component, materials) && !me_first_person_rig(mesh) &&
                  !apt::property(mesh, "Sockets").array().num)) return found;
    const auto keys = apt::property(track, "AnimSeqs");
    for (int i = 0; i < keys.array().num; ++i)
        if (auto* clip = track_clip(track, keys.element(i).field("AnimSeqName").as<Name>(PropKind::Name), mesh, tracks))
            found.push_back(clip);
    return found;
}

void MeMatineeCast::drop(const std::string& name) {
    // Streaming sends this event after freeing the level's objects.
    cast_order_.erase(std::remove_if(cast_order_.begin(), cast_order_.end(),
        [&](const MeMatineeActor* rig) { return rig->level() == name; }), cast_order_.end());
    placement_order_.erase(std::remove_if(placement_order_.begin(), placement_order_.end(),
        [&](const MeMatineeActor* rig) { return rig->level() == name; }), placement_order_.end());
    for (auto it = actors_.begin(); it != actors_.end();) {
        if (it->second.level() != name) { ++it; continue; }
        if (&it->second == celeste_) celeste_ = nullptr;
        if (&it->second == player_track_) end_player();
        it = actors_.erase(it);
    }
}

void MeMatineeCast::begin_player(Object* rig, Object* pawn) {
    player_track_ = find(apt::property(rig, "SkeletalMeshComponent").object());
    player_mesh_ = apt::property(pawn, "Mesh1p").object();
}

Object* MeMatineeCast::player_of(Object* rig) const {
    if (!player_track_ || !player_mesh_ || find(apt::property(rig, "SkeletalMeshComponent").object()) != player_track_) return nullptr;
    return player_mesh_->outer;
}

void MeMatineeCast::end_player() {
    player_track_ = nullptr;
    player_mesh_ = nullptr;
}

void MeMatineeCast::update(World& world) {
    for (auto* actor : cast_order_) actor->update(world);
    // All poses first: the order of the rigs must not leave what hangs on them one frame behind.
    for (auto* rig : placement_order_) rig->place_children(world);
    for (auto* rig : cast_order_) {
        auto* actor = rig->component_->outer;
        if (!world.is_live(actor)) continue;
        const auto& attached = *reinterpret_cast<const ScriptArray*>(actor->props + rig->attached_->offset);
        if (attached.num) me_place_attached(world, attached, rig->component_);
    }
}

void MeMatineeCast::play_events(World& world, Object* actor, Object* track, float from, float to) {
    const auto* rig = find(apt::property(actor, "SkeletalMeshComponent").object());
    if (!rig) return;
    rig->play_events(world, track, from, to, nullptr);
    // The rig of the player and the player herself are on one connector, and the scene plays the clip on both. So each of
    // her sounds is called twice. TdPlayerPawn.SetAnimPosition listens in cinematic mode only.
    if (rig != player_track_ || !player_mesh_ || !world.is_live(player_mesh_->outer)) return;
    auto* controller = world.get_object(player_mesh_->outer, "Controller");
    if (controller && world.get_bool(controller, "bCinematicMode"))
        rig->play_events(world, track, from, to, player_mesh_->outer);
}

const MeMatineeActor* MeMatineeCast::find(Object* component) const {
    const auto actor = actors_.find(component);
    return actor == actors_.end() ? nullptr : &actor->second;
}

const SkelMesh* MeMatineeCast::bind_mesh(const Object* asset) const {
    if (!asset) return nullptr;
    for (auto* actor : cast_order_)
        if (actor->mesh_asset_ == asset) return &actor->mesh();
    return nullptr;
}

// The nodes of an animation tree that a scene writes its clips in. An actor without a tree has a single clip.
static int scene_slots(Object* node, Name slot) {
    if (!node) return 0;
    if (apt::is_a(node, "AnimNodeSlot")) return apt::property(node, "NodeName").as<Name>(PropKind::Name) == slot;
    if (apt::is_a(node, "AnimNodeSequence")) return 0;
    int count = 0;
    const auto children = apt::property(node, "Children");
    for (int i = 0; i < children.array().num; ++i) count += scene_slots(children.element(i).field("Anim").object(), slot);
    return count;
}

bool MeMatineeActor::prepare(World& w, Object* actor, Object* component,
                             const std::vector<Object*>& tracks, std::string& error) {
    if (!actor || !actor->package || !component || component->outer != actor) {
        error = "invalid Matinee actor or component owner";
        return false;
    }
    auto* mesh = me_cast_mesh(component);
    if (!animtree_bind_pose(w.linker(), mesh, &mesh_, &error)) return false;
    pose_only_ = me_transparent_rig(component, mesh_.materials.size()) && !me_first_person_rig(mesh);
    if (pose_only_ && !apt::property(mesh, "Sockets").array().num) return true;
    component_ = component;
    level_ = actor->package->name();
    mesh_asset_ = mesh;
    if (Mat4 frame; !mesh_matrix(w, frame)) {
        error = component->path() + ": invalid Matinee mesh frame";
        return false;
    }
    attached_ = actor->cls->find_prop(names().make("Attached"));
    if (auto* node = apt::property(component, "Animations").object(); node && apt::is_a(node, "AnimNodeSequence"))
        rules_ = {w.get_bool(node, "bIgnoreRootOffset"), w.get_bool(node, "bZeroRootRotation"), w.get_bool(node, "bZeroRootTranslation")};
    for (const auto& bone : mesh_.bones) {
        pose_.push_back(bone.ref);
        bone_names_.push_back(names().make(bone.name));
    }
    for (auto* track : tracks) {
        if (!prepare_track(w.linker(), track, tracks, error)) {
            error = track->path() + ": " + error;
            return false;
        }
        auto* tree = apt::property(component, "Animations").object();
        if (!tree) tree = apt::property(component, "AnimTreeTemplate").object();
        if (apt::is_a(actor, "SkeletalMeshActorMAT") &&
            scene_slots(tree, apt::property(track, "SlotName").as<Name>(PropKind::Name)))
            weighted_.push_back(track);
    }
    return true;
}

bool MeMatineeActor::prepare_track(Linker& lk, Object* track, const std::vector<Object*>& channels,
                                   std::string& error) {
    const auto keys = apt::property(track, "AnimSeqs");
    auto& out = tracks_[track];
    if (!out.empty()) return true;
    for (int i = 0; i < keys.array().num; ++i) {
        auto entry = keys.element(i);
        const auto name = entry.field("AnimSeqName").as<Name>(PropKind::Name);
        auto* clip = track_clip(track, name, mesh_asset_, channels);
        if (!clip) {
            error = "missing sequence " + names().str(name);
            return false;
        }
        const AnimSequence* decoded = animtree_cached_sequence(lk, clip, error);
        if (!decoded) return false;
        const auto& sequence = *decoded;
        const auto bones = apt::property(clip->outer, "TrackBoneNames");
        if (bones.array().num != int(sequence.tracks.size())) {
            error = "incompatible track names for " + sequence.name;
            return false;
        }
        Key key;
        key.sequence = decoded;
        key.name = name;
        key.bone_tracks.resize(mesh_.bones.size(), -1);
        for (int j = 0; j < bones.array().num; ++j) {
            const int bone = bone_index(bones.element(j).as<Name>(PropKind::Name));
            if (bone >= 0) key.bone_tracks[size_t(bone)] = j;
        }
        key.start = entry.field("StartTime").as<float>(PropKind::Float);
        key.first = entry.field("AnimStartOffset").as<float>(PropKind::Float);
        key.last = sequence.length - entry.field("AnimEndOffset").as<float>(PropKind::Float);
        key.trim = entry.field("AnimEndOffset").as<float>(PropKind::Float);
        key.events = clip_events(clip);
        if (me_first_person_rig(mesh_asset_)) key.body_events = clip_events(clip_of_set(track->outer, 1, name));
        key.rate = entry.field("AnimPlayRate").as<float>(PropKind::Float, 1.f);
        key.looping = entry.field("bLooping").flag();
        key.reverse = entry.field("bReverse").flag();
        if (!std::isfinite(key.start) || !std::isfinite(key.last) || !std::isfinite(key.rate) ||
            !(key.first >= 0 && key.first <= sequence.length) || !(key.rate > 0) ||
            (!out.empty() && key.start < out.back().start)) {
            error = "invalid Matinee key for " + sequence.name;
            return false;
        }
        out.push_back(std::move(key));
    }
    return true;
}

int MeMatineeActor::bone_index(Name name) const {
    const auto it = std::find(bone_names_.begin(), bone_names_.end(), name);
    return it == bone_names_.end() ? -1 : int(it - bone_names_.begin());
}

bool MeMatineeActor::mesh_matrix(World& w, Mat4& out) const {
    const auto* r = mesh_.rot_origin;
    return animtree_mesh_matrix(w, component_, mesh_.mesh_origin, {r[0],r[1],r[2]}, out);
}

// Links that the level itself has. SetBase adds to them while the game runs (me_place_attached).
void MeMatineeActor::place_children(World& w) const {
    auto* actor = component_->outer;
    if (!w.is_live(actor)) return;
    for (auto* child : bone_children_)
        if (w.is_live(child) && w.get_object(child, "Base") == actor) me_place_on_bone(w, child, component_);
}

bool MeMatineeActor::bone_transform(World& w, Name name, int space, BoneXform& out) const {
    int bone = bone_index(name);
    if (bone < 0) return false;
    out = pose_[size_t(bone)];
    if (space >= 2) return true;
    while ((bone = mesh_.bones[size_t(bone)].parent) >= 0)
        out = xform_mul(pose_[size_t(bone)], out);
    if (space == 0) {
        const auto& o = mesh_.mesh_origin;
        const auto* r = mesh_.rot_origin;
        const Quat basis = quat_from_rot({r[0], r[1], r[2]});
        out.pos = quat_rotate(basis, {out.pos.x + o.x, out.pos.y + o.y, out.pos.z + o.z});
        auto* actor = component_->outer;
        if (!animtree_component_to_world(w, component_, actor, &out.pos, false)) return false;
        const auto base = quat_mul(quat_from_rot(w.get_rot(actor, "Rotation")),
                                   quat_from_rot(w.get_rot(component_, "Rotation")));
        out.rot = quat_mul(base, quat_mul(basis, out.rot));
    }
    return true;
}

float me_clip_time(float first, float last, float elapsed, bool reverse, bool& looping) {
    // Office Kate's over-trimmed lead-in holds the first pose until the next key.
    if (last <= first) {
        looping = false;
        return first;
    }
    const float span = last - first;
    const float offset = looping ? detmath::fmod(elapsed, span) : std::min(elapsed, span);
    return reverse ? last - offset : first + offset;
}

void MeClipEvents::between(float now, float to, bool looping, std::vector<int>& out) const {
    to = std::min(std::max(to, 0.f), length + 1e-4f);
    float left = to - now;
    if (!(left > 0.f) || !(length > 0.f)) return;
    // The nearest event ahead, then the others in their order. Of two that are as near, the first of the list.
    size_t at = list.size();
    float gap = 3.4e38f;
    for (size_t i = 0; i < list.size(); ++i) {
        float ahead = list[i].first - now;
        if (ahead < 0.f) {
            if (!looping) continue;
            ahead += length;
        }
        if (ahead < gap) gap = ahead, at = i;
    }
    if (at == list.size()) return;
    // An event at the exact end of the step waits for the next one.
    for (double rest; (rest = double(left) - gap) > 1e-8;) {
        left = float(rest);
        out.push_back(int(at));
        const float here = list[at].first;
        at = (at + 1) % list.size();
        gap = list[at].first - here;
        if (at) continue;
        if (!looping) return;
        gap += length;
    }
}

void MeSceneClip::between(const MeClipEvents& events, float from, float to, std::vector<int>& out) const {
    if (reverse || events.list.empty()) return;  // the clock of a reversed clip goes back, which calls nothing
    const float end = events.length - trim;
    const auto played = [&](float time) { return (time - start) * rate; };
    if (!looping) {
        const auto at = [&](float time) { return std::min(std::max(played(time) + first, 0.f), end + 1e-4f); };
        events.between(at(from), at(to), false, out);
        return;
    }
    const float span = std::max(end - first, .01f);
    // In double, as on the PC: a step may begin or end at an event to the last digit.
    const auto place = [&](float time) { return float(std::fmod((double(time) - start) * rate, double(span)) + first); };
    const float per = 1.f / span;
    const auto turn = [&](float time) { return int(std::floor((played(time) + first) * per)); };
    float now = place(from);
    for (int turns = turn(to) - turn(from); turns > 0; --turns) {
        events.between(now, end + 1e-4f, true, out);
        now = first;
    }
    events.between(now, place(to), true, out);
}

// TdPlayerPawn.SetAnimPosition and SetAnimWeights listen in cinematic mode only. 0x012be6d0 lists the slots of Mesh1p
// and Mesh3p, 0x012be9a0 and 0x012b9fd0 write in those that have the name of the track.
void MeMatineeCast::pose_player(World& world, Object* actor, Object* track, float time) {
    if (!player_track_ || !player_mesh_ || !world.is_live(player_mesh_->outer) ||
        find(apt::property(actor, "SkeletalMeshComponent").object()) != player_track_) return;
    const auto keys = player_track_->tracks_.find(track);
    if (keys == player_track_->tracks_.end() || keys->second.empty()) return;
    auto* pawn = player_mesh_->outer;
    auto* controller = world.get_object(pawn, "Controller");
    if (!controller || !world.get_bool(controller, "bCinematicMode")) return;
    const auto& key = MeMatineeActor::key_at(keys->second, time);
    bool looping = false;
    const float place = MeMatineeActor::clock(key, time, looping);
    const float weight = world.kismet()->matinee()->eval_float_curve(track, "FloatTrack", time);
    const Name name = apt::property(track, "SlotName").as<Name>(PropKind::Name);
    for (const char* mesh : {"Mesh1p", "Mesh3p"}) {
        auto* tree = animtree_runtime(world, world.get_object(pawn, mesh));
        if (!tree) continue;
        if (!scene_slots_slow) {
            static FieldRows<1> rows{{{{"NodeName", PropKind::Name}}}};
            for (auto* node : tree->slot_nodes()) {
                const auto* called = rows.of(world, node, scene_slots_slow);
                if ((called ? called->read<Name>(node) : apt::property(node, "NodeName").as<Name>(PropKind::Name)) != name) continue;
                tree->scene_clip(node, 0, key.name, place, looping);
                tree->scene_weights(node, {weight});
            }
            continue;
        }
        for (auto* node : tree->nodes()) {
            if (!apt::is_a(node, "AnimNodeSlot") || apt::property(node, "NodeName").as<Name>(PropKind::Name) != name) continue;
            tree->scene_clip(node, 0, key.name, place, looping);
            tree->scene_weights(node, {weight});
        }
    }
}

void MeMatineeActor::play_events(World& w, Object* track, float from, float to, Object* pawn) const {
    const auto found = tracks_.find(track);
    if (found == tracks_.end()) return;
    struct Call { Object *owner, *component, *event; int key; };
    std::vector<Call> calls;
    std::vector<int> passed;
    const Name slot = apt::property(track, "SlotName").as<Name>(PropKind::Name);
    const auto add = [&](const MeSceneClip& clip, const MeClipEvents& events, float begin, float end, Object* owner, Object* component) {
        passed.clear();
        clip.between(events, begin, end, passed);
        if (passed.empty() || !component) return;
        auto* tree = apt::property(component, "Animations").object();
        if (!tree) tree = apt::property(component, "AnimTreeTemplate").object();
        const int slots = apt::is_a(owner, "Pawn") || apt::is_a(owner, "SkeletalMeshActorMAT") ? scene_slots(tree, slot) : 1;
        for (int i = 0; i < slots; ++i)
            for (int event : passed) calls.push_back({owner, component, events.list[size_t(event)].second, event});
    };
    const auto& keys = found->second;
    for (size_t i = 0; i < keys.size(); ++i) {
        const auto& key = keys[i];
        const float begin = std::max(from, key.start), end = i + 1 < keys.size() ? std::min(to, keys[i + 1].start) : to;
        if (end <= begin) continue;
        const MeSceneClip clip{key.start, key.first, key.trim, key.rate, key.looping, key.reverse};
        if (!pawn) add(clip, key.events, begin, end, component_->outer, component_);
        else {  // her arms, and her whole body when the scene has a clip for it (012BE6D0, TdPlayerPawn.BeginAnimControl)
            add(clip, key.events, begin, end, pawn, w.get_object(pawn, "Mesh1p"));
            add(clip, key.body_events, begin, end, pawn, w.get_object(pawn, "Mesh3p"));
        }
    }
    for (const auto& call : calls) {
        if (!w.is_live(call.owner)) return;
        engine_event("scene_clip_event", call.event);
        if (call.event && !audio_anim_notify(w, call.owner, call.component, call.event, nullptr, call.key))
            w.note_once("Matinee: an event of a scene clip is not a sound; it is dropped");
    }
}

const MeMatineeActor::Key& MeMatineeActor::key_at(const std::vector<Key>& keys, float position) {
    const auto* key = &keys.front();
    for (const auto& next : keys) {
        if (next.start > position) break;
        key = &next;
    }
    return *key;
}

float MeMatineeActor::clock(const Key& key, float position, bool& looping) {
    looping = key.looping;
    return me_clip_time(key.first, key.last, std::max(0.f, position - key.start) * key.rate, key.reverse, looping);
}

// The face goes on when no track of the body is active, and leaves nothing behind.
void MeMatineeActor::update(World& w) {
    if (!w.is_live(component_->outer)) return;
    for (const auto& [bone, local] : under_face_) pose_[bone] = local;
    under_face_.clear();
    pose_body(w);
    if (pose_only_) return;
    const auto* face = animtree_faces(w.linker()).moves(w, component_, mesh_);
    if (!face || pose_.empty()) return;
    for (const auto& move : *face) {
        under_face_.emplace_back(move.bone, pose_[move.bone]);
        move.apply(pose_[move.bone]);
    }
}

void MeMatineeActor::pose_body(World& w) {
    auto* actor = component_->outer;
    if (tracks_.empty()) return;
    float position = 0;
    const auto active = tracks_.find(w.kismet()->matinee()->anim_control(actor, position));
    if (active == tracks_.end() || active->second.empty()) return;
    const auto& keys = active->second;
    const auto* key = &key_at(keys, position);
    sequence_ = key->sequence;
    time_ = clock(*key, position, looping_);
    for (size_t i = 0; i < pose_.size(); ++i) {
        auto& pose = pose_[i];
        pose = mesh_.bones[i].ref;
        const int track = key->bone_tracks[i];
        if (track >= 0)
            sample_track(sequence_->tracks[size_t(track)], time_, sequence_->length, looping_,
                         &pose.pos, &pose.rot, sequence_->basis(i));
        if (i || track < 0) continue;
        if (rules_.from_first) {  // as ClipPose::clip_bone
            BoneXform first;
            sample_track(sequence_->tracks[size_t(track)], 0.f, sequence_->length, looping_, &first.pos, &first.rot, sequence_->basis(0));
            pose.pos = {pose.pos.x - first.pos.x, pose.pos.y - first.pos.y, pose.pos.z - first.pos.z};
        }
        rules_.finish(pose);
    }
    // 0x00e501a0, 0x00d27140: the slot takes the curve of the track as its weight. The rest is the pose of the mesh, since
    // nothing plays behind the slot. 0x00cefc10: whole from .99999, nothing under .00001.
    if (std::find(weighted_.begin(), weighted_.end(), active->first) == weighted_.end()) return;
    const float weight = w.kismet()->matinee()->eval_float_curve(active->first, "FloatTrack", position);
    if (weight >= .99999f) return;
    PoseAcc blend;
    blend.reset(pose_.size());
    for (size_t i = 0; i < pose_.size(); ++i) {
        const auto& ref = mesh_.bones[i].ref;
        blend.add_bone(i, ref.pos, ref.rot, 1.f - std::max(weight, 0.f));
        if (weight >= .00001f) blend.add_bone(i, pose_[i].pos, pose_[i].rot, weight);
        pose_[i] = blend.bone(i, ref);
    }
}
}  // namespace amr
