#include "core/vfs.h"
#include "vita/me_sp01_vita.h"
#include "vita/second_view.h"
#include "core/host_checks.h"
#include "vita/frame_probe.h"
#include "vita/frame_pipeline.h"
#include "core/me_audio_start.h"
#include "core/perf.h"
#include "vita/me_skin.h"
#include "vita/npc_cull.h"
#include "vita/scene_file.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <map>
#include <optional>
#include <sstream>
#include <set>
#include <stdexcept>
#include <utility>

#include "core/animtree.h"
#include "core/engine_clock.h"
#include "core/exit_step.h"
#include "core/kismet.h"
#include "core/live_camera.h"
#include "core/me_helicopter.h"
#include "core/particle_source.h"
#include "core/me_matinee.h"
#include "core/me_trace.h"
#include "core/player.h"
#include "core/world.h"
#include "core/zone_ambience.h"

namespace amr::vita {
bool zone_commit_slow = std::getenv("ME_ZONE_COMMIT_SLOW") != nullptr;
namespace {

bool file_present(const std::string& path) {
    return vfs::exists(path);
}

Object* object_or_component(World& w, Object* obj, const char* name) {
    Property* p = w.prop_of(obj, name);
    if (!obj || !obj->props || !p ||
        (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class))
        return nullptr;
    Object* out = nullptr;
    std::memcpy(&out, obj->props + p->offset, sizeof out);
    return out;
}

Object* first_person(World& w) {
    auto* player = w.local_player();
    auto* pawn = player ? w.get_object(player->controller(), "Pawn") : nullptr;
    if (!w.is_live(pawn)) return nullptr;
    Object* mesh = object_or_component(w, pawn, "Mesh1p");
    return mesh && mesh->outer == pawn ? mesh : nullptr;
}

Object* skeletal_component(World& w, Object* actor) {
    for (const char* field : {"SkeletalMeshComponent", "Mesh"}) {
        auto* component = object_or_component(w, actor, field);
        if (component && component->outer == actor) return component;
    }
    return nullptr;
}

Object* component_mesh(World& w, Object* component) {
    return component ? object_or_component(w, component, "SkeletalMesh") : nullptr;
}

std::string lower_path(const Object* obj);

Object* npc_mesh_component(World& w, NpcScan& scan, Object* actor, bool helicopter) {
    if (!actor) return nullptr;
    if (helicopter) {
        // The visible chassis attachment is distinct from the hidden
        // SVehicleMesh used by the vehicle controller.
        Object* skeletal = object_or_component(w, actor, "HelicopterSkeletalMesh");
        if (skeletal && skeletal->outer == actor) return skeletal;
        for (const char* field : {"SVehicleMesh", "Mesh"}) {
            Object* component = object_or_component(w, actor, field);
            Object* mesh = component_mesh(w, component);
            if (component && component->outer == actor && mesh &&
                scan.path(mesh).find("placeholder") == std::string::npos)
                return component;
        }
        return nullptr;
    }
    for (const char* field : {"Mesh3p", "Mesh", "SkeletalMeshComponent"}) {
        Object* component = object_or_component(w, actor, field);
        if (component && component->outer == actor && component_mesh(w, component)) return component;
    }
    Object* fallback = skeletal_component(w, actor);
    return fallback && component_mesh(w, fallback) ? fallback : nullptr;
}

std::string lower_path(const Object* obj) {
    return obj ? NameTable::lower(obj->path()) : std::string();
}

Object* patrol_head_component(World& w, NpcScan& scan, Object* actor, Object* primary) {
    if (!actor || !actor->props) return nullptr;
    Property* p = w.prop_of(actor, "Components");
    if (!p || p->pk != PropKind::Array) return nullptr;
    Property* inner = prop_inner(p);
    const int32_t stride = inner ? prop_element_stride(inner) : 0;
    if (!inner || (inner->pk != PropKind::Component && inner->pk != PropKind::Object) ||
        stride < int32_t(sizeof(Object*))) return nullptr;
    const auto* components = reinterpret_cast<const ScriptArray*>(actor->props + p->offset);
    for (int32_t i = 0; components->data && i < components->num; ++i) {
        Object* component = nullptr;
        std::memcpy(&component, static_cast<const uint8_t*>(components->data) + size_t(i) * size_t(stride),
                    sizeof component);
        if (!component || component == primary) continue;
        const std::string& mesh = scan.path(component_mesh(w, component));
        if (mesh.find("sk_tky_cop_patrol_head") != std::string::npos) return component;
    }
    return nullptr;
}

bool hidden_npc(World& w, Object* actor, Object* component) {
    return !actor || !w.actor_render_visible(actor) || w.get_bool(actor, "bHidden") ||
           (component && w.get_bool(component, "HiddenGame"));
}

bool pt1_only_map(const std::string& name) {
    static const char* const names[] = {
        "Edge_Pt1_CS", "Edge_Pt1", "Edge_Pt1_Art", "Edge_Pt1_Lw",
        "Edge_Pt1_Bac", "Edge_Pt1_Bac2", "Edge_Pt1_Bac3", "Edge_Pt1_Spt", "Edge_Pt1_Aud",
    };
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

// Envelopes in UE units about the animated root (pawn centre for cops).
// Include the full rotor span, the furthest wing beat and the reach of
// the handoff animation. The actors themselves still tick when off screen.
float cast_radius(Sp01NpcMeshKind kind) {
    switch (kind) {
        case Sp01NpcMeshKind::Helicopter: return 1200.f;
        case Sp01NpcMeshKind::Pigeon: return 420.f;
        case Sp01NpcMeshKind::Celeste: return 280.f;
        case Sp01NpcMeshKind::Bag: return 110.f;
        default: return 220.f;
    }
}

// The people of a scene that have a rig of their own in some packs. A pack without that rig, and any other
// cinematic mesh, take the file of cast.list.
bool cinematic_kind(const std::string& path, Sp01NpcMeshKind* kind) {
    if (path == "ch_celeste.sk_celeste") *kind = Sp01NpcMeshKind::Celeste;
    else if (path == "ch_tky_cop_patrol_female.sk_tky_cop_patrol_female" ||
             path == "ch_kate.sk_kate") *kind = Sp01NpcMeshKind::Kate;
    else if (path == "ch_tky_cop_patrol.sk_tky_cop_patrol") *kind = Sp01NpcMeshKind::PatrolCop;
    else if (path == "ch_tky_cop_swat.ch_tky_cop_swat") *kind = Sp01NpcMeshKind::Swat;
    else if (path == "vh_helicopter_01.sk_vh_helicopter_01") *kind = Sp01NpcMeshKind::Helicopter;
    else if (path == "bag.sk_bag") *kind = Sp01NpcMeshKind::Bag;
    else if (path == "ch_pigeon.sk_pigeon") *kind = Sp01NpcMeshKind::Pigeon;
    else return false;
    return true;
}

bool pt2_arrival(const std::string& name) {
    static const char* const names[] = {
        "Edge_Pt2", "Edge_Pt2_Art", "Edge_Pt2_Lw", "Edge_Pt2_Bac", "Edge_Pt2_Aud",
    };
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

#if ME_HOST_CHECKS
struct ScanCheck {
    const bool on = std::getenv("ME_CHECK_NPC_SCAN") != nullptr;
    unsigned long long answers = 0, wrong = 0;
    ~ScanCheck() { if (on) std::printf("ME_CHECK_NPC_SCAN answers=%llu wrong=%llu\n", answers, wrong); }
} scan_check;
struct ClipCheck {
    const bool on = std::getenv("ME_CHECK_PROP_CLIPS") != nullptr;
    unsigned long long in_view = 0, posed_for_nothing = 0, passed_over = 0, wrong = 0;
    ~ClipCheck() {
        if (on) std::printf("ME_CHECK_PROP_CLIPS in_view=%llu posed_out_of_view=%llu passed_over=%llu wrong=%llu\n",
                            in_view, posed_for_nothing, passed_over, wrong);
    }
} clip_check;
bool checking_prop_clips() { return clip_check.on; }
void note_prop_clip(bool seen, bool skipped) {
    ++(seen ? clip_check.in_view : skipped ? clip_check.passed_over : clip_check.posed_for_nothing);
    clip_check.wrong += seen && skipped;
}
#else
bool checking_prop_clips() { return false; }
void note_prop_clip(bool, bool) {}
#endif

}  // namespace

bool npc_scan_slow = std::getenv("ME_NPC_SCAN_SLOW") != nullptr;
bool distant_levels = std::getenv("ME_DISTANT_LEVELS") != nullptr;
bool prop_clips_slow = std::getenv("ME_PROP_CLIPS_SLOW") != nullptr;

#if !ME_HOST_CHECKS
void NpcScan::check(bool) {}
#else
const bool NpcScan::kChecking = scan_check.on;
void NpcScan::check(bool same) {
    ++scan_check.answers;
    scan_check.wrong += !same;
}
#endif

void NpcScan::begin(uint64_t binding_revision) {
    if (revision_ == binding_revision) return;
    revision_ = binding_revision;
    std::fill(classes_.begin(), classes_.end(), Row{});
    last_ = {};
    used_ = 0;
    paths_.clear();
}

size_t NpcScan::slot(const Class* cls) const {
    size_t at = reinterpret_cast<uintptr_t>(cls) / 16 * 0x9e3779b1u;
    for (at ^= at >> 15;; ++at) {
        const auto& row = classes_[at &= classes_.size() - 1];
        if (!row.cls || row.cls == cls) return at;
    }
}

void NpcScan::add(const Row& added) {
    if (2 * ++used_ > classes_.size()) {
        auto old = std::move(classes_);
        classes_.assign(old.size() * 2, {});
        for (const auto& row : old) if (row.cls) classes_[slot(row.cls)] = row;
    }
    classes_[slot(added.cls)] = added;
}

const std::string& NpcScan::path(const Object* mesh) {
    static const std::string none;
    if (!mesh) return none;
    auto& known = paths_[mesh];
    const Object* o = mesh;
    size_t i = 0;
    for (; o && i < known.names.size() && o->name == known.names[i]; ++i) o = o->outer;
    if (npc_scan_slow || o || i != known.names.size() || known.names.empty()) {
        known.names.clear();
        for (o = mesh; o; o = o->outer) known.names.push_back(o->name);
        known.lower = lower_path(mesh);
    } else if (kChecking) check(known.lower == lower_path(mesh));
    return known.lower;
}

void Sp01SkinBatch::run_lane() {
    // The second half of a patrol mesh has almost twice as many bone
    // influences as the first. Claim contiguous chunks across all segments.
    // Worker wake/join publishes the inputs and results. The counter only
    // assigns disjoint ranges, even when the worker thread is unavailable.
    constexpr size_t chunk = 256;
    size_t base = 0;
    size_t ticket = next.fetch_add(chunk, std::memory_order_relaxed);
    for (size_t i = 0; i < count; ++i) {
        const auto& s = segments[i];
        const size_t n = s.mesh->vertices.size();
        while (ticket < base + n) {
            const size_t begin = ticket - base;
            const size_t end = std::min(n, begin + chunk);
            if (s.bones) skin_lines_range(*s.mesh, *s.bones, s.out, begin, end);
            else if (s.palette)
                me_skin::skin_split_range(*s.mesh, *s.palette, *s.normals, s.cache ? s.cache : s.out, begin, end);
            if (s.cache)
                std::memcpy(s.out + begin, s.cache + begin, (end - begin) * sizeof(AliceDrawVertex));
            ticket = next.fetch_add(chunk, std::memory_order_relaxed);
        }
        base += (n + chunk - 1) / chunk * chunk;
    }
}

void Sp01SkinBatch::run(SkinWorkers& workers, const std::function<void()>* beside, MeCrowdDraw* people) {
    std::atomic<bool> taken{!beside};
    const auto once = [&] { if (!taken.exchange(true, std::memory_order_relaxed)) (*beside)(); };
    const auto street = [&] { if (people) people->run_lane(); };
    // run_auxiliary joins both lanes before returning, including on failure.
    const auto main = [&] { run_lane(); once(); street(); };
    const auto worker = [&] { once(); run_lane(); street(); };
    workers.run_auxiliary(std::cref(main), std::cref(worker));
}

bool chapter_live_flag_present(const std::string& root, const std::string& chapter) {
    const auto* spec = campaign::chapter_for_id(chapter);
    if (!spec) return false;
    const auto dir = spec->id == "SP01a" ? "sp01_z0" : NameTable::lower(spec->id);
    return file_present(root + "/" + dir + "/live.flag");
}

bool sp01_live_flag_present(const std::string& root) {
    return chapter_live_flag_present(root, "SP01a");
}

constexpr float kSp01NpcNearSq = 1200.f * 1200.f;
constexpr float kSp01NpcMidSq = 4000.f * 4000.f;

bool cooked_skeleton_matches(const AliceMesh& cooked, const SkelMesh& live) {
    if (cooked.bones.size() != live.bones.size()) return false;
    for (size_t i = 0; i < cooked.bones.size(); ++i)
        if (!same_name(cooked.bones[i].name, live.bones[i].name) || cooked.bones[i].parent != live.bones[i].parent)
            return false;
    return true;
}

Mat4 fallback_actor_matrix(World& w, Object* actor) {
    BoneXform x;
    x.rot = quat_from_rot(w.get_rot(actor, "Rotation"));
    x.pos = w.get_vec(actor, "Location");
    Mat4 out = mat4_from_xform(x);
    const Vec3 axes = w.get_vec(actor, "DrawScale3D");
    const float uniform = w.get_float(actor, "DrawScale");
    const float scale[] = {axes.x * uniform, axes.y * uniform, axes.z * uniform};
    for (int column = 0; column < 3; ++column)
        for (int row = 0; row < 3; ++row)
            out.m[column * 4 + row] *= scale[column];
    const Vec3 pivot = w.get_vec(actor, "PrePivot");
    const Vec3 origin = mat4_point(out, {-pivot.x, -pivot.y, -pivot.z});
    out.m[12] = origin.x;
    out.m[13] = origin.y;
    out.m[14] = origin.z;
    return out;
}

Sp01NpcMeshKind Sp01VitaCharacters::npc_mesh_kind(size_t mesh) const {
    return mesh < npc_rigs_.size() ? npc_rigs_[mesh].kind : Sp01NpcMeshKind::Celeste;
}

const std::string& Sp01VitaCharacters::npc_mesh_name(size_t mesh) const {
    static const std::string empty;
    return mesh < npc_rigs_.size() ? npc_rigs_[mesh].mesh_file : empty;
}

// The aircraft of the news (Edge) and that of the police (Flight) are two bodies of one kind.
int Sp01VitaCharacters::helicopter_rig(const std::string& body) const {
    const char* file = body == "swat_blackhawk.sk_swat_blackhawk_01" ? "helicopter-swat.vsk" : "helicopter.vsk";
    for (size_t i = 0; i < npc_rigs_.size(); ++i)
        if (npc_rigs_[i].kind == Sp01NpcMeshKind::Helicopter && npc_rigs_[i].mesh_file == file) return int(i);
    return -1;
}

// The cooked rig of a bot, from its body and separate head, in lower case.
// -1 when this pack has no mesh for it.
int Sp01VitaCharacters::bot_rig(const std::string& body, const std::string& head) const {
    auto rig = [&](Sp01NpcMeshKind kind) {
        for (size_t i = 0; i < npc_rigs_.size(); ++i)
            if (npc_rigs_[i].kind == kind) return int(i);
        return -1;
    };
    // What the cook wrote for the men of this chapter. A man without a separate head on the PC has none here either.
    for (const auto* wanted : {&head, static_cast<const std::string*>(nullptr)})
        for (const auto& row : bodies_) {
            if (row.body != body || (wanted ? row.head != (wanted->empty() ? "-" : *wanted) : false)) continue;
            for (size_t i = 0; i < npc_rigs_.size(); ++i)
                if (npc_rigs_[i].mesh_file == row.file) return int(i);
        }
    // Packs from before the list.
    // Kate shares a package prefix with male patrols.
    if (body == "ch_tky_cop_patrol_female.sk_tky_cop_patrol_female") return rig(Sp01NpcMeshKind::Kate);
    // Same bones as the other patrol body in another order, and another geometry.
    if (body == "ch_tky_cop_patrol.sk_tky_cop_patrol_pk") return rig(Sp01NpcMeshKind::PatrolCopRiot);
    if (body == "ch_tky_cop_support.sk_tky_cop_support_lowpoly") return rig(Sp01NpcMeshKind::HelicopterGunner);
    if (body == "ch_tky_cop_patrol.sk_tky_cop_patrol")
        return rig(head.find("head_4") != std::string::npos ? Sp01NpcMeshKind::PatrolCopHead4 :
                   head.find("head_5") != std::string::npos ? Sp01NpcMeshKind::PatrolCopHead5 :
                                                              Sp01NpcMeshKind::PatrolCop);
    if (body == "ch_tky_cop_swat.ch_tky_cop_swat") return rig(Sp01NpcMeshKind::Swat);
    if (body.find("helicopter") != std::string::npos) return rig(Sp01NpcMeshKind::Helicopter);
    return -1;
}

std::vector<size_t> choose_rows(const std::vector<RowClaim>& claims, size_t rows) {
    std::vector<size_t> order(claims.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    const auto before = [&](size_t a, size_t b) {
        const auto &x = claims[a], &y = claims[b];
        if (x.in_picture != y.in_picture) return x.in_picture;
        if (x.in_picture) {
            const float far_x = x.distance_sq * (x.holds ? 1.f : 1.2f * 1.2f), far_y = y.distance_sq * (y.holds ? 1.f : 1.2f * 1.2f);
            if (far_x != far_y) return far_x < far_y;
            return a < b;
        }
        if (x.holds != y.holds) return x.holds;
        if (x.shown != y.shown) return x.shown;
        if (x.distance_sq != y.distance_sq) return x.distance_sq < y.distance_sq;
        return a < b;
    };
    std::sort(order.begin(), order.end(), before);
    order.resize(std::min(rows, order.size()));
    std::sort(order.begin(), order.end());
    return order;
}

bool Sp01VitaCharacters::in_frustum(World& w, const Sp01LiveNpc& row, Vec3 at, float distance_sq, const Mat4* frame) const {
    // Preserve close interactions even when a scripted camera
    // separates from the pawn. Use the same rolled view as GXM.
    if (!picture_.camera || distance_sq <= 300.f * 300.f) return true;
    float radius = cast_radius(row.kind);
    if (frame) {
        radius = npc_world_sphere({{}, radius}, *frame).radius;
    } else {
        const auto axes = w.get_vec(row.actor, "DrawScale3D");
        radius *= std::abs(w.get_float(row.actor, "DrawScale")) *
                  std::max({std::abs(axes.x), std::abs(axes.y), std::abs(axes.z)});
    }
    return sphere_in_frustum(picture_.frustum, at, radius);
}

RowClaim Sp01VitaCharacters::claim_row(World& w, Sp01LiveNpc& guard, bool holds) const {
    RowClaim claim;
    const Vec3 at = w.get_vec(guard.actor, "Location");
    const float x = at.x - picture_.anchor.x, y = at.y - picture_.anchor.y, z = at.z - picture_.anchor.z;
    claim.distance_sq = guard.distance_sq = x*x + y*y + z*z;
    claim.holds = holds;
    claim.shown = !hidden_npc(w, guard.actor, guard.component);
    claim.in_picture = claim.shown && in_frustum(w, guard, at, claim.distance_sq, nullptr);
    return claim;
}

std::vector<size_t> Sp01VitaCharacters::choose_guards(World& w, std::vector<Sp01LiveNpc>& guards,
                                                      const std::vector<Sp01LiveNpc>& holders, size_t rows) const {
    std::vector<RowClaim> claims;
    for (auto& guard : guards)
        claims.push_back(claim_row(w, guard, std::any_of(holders.begin(), holders.end(), [&](const auto& row) {
            return row.actor == guard.actor && row.component == guard.component && row.mesh == guard.mesh && !row.matinee; })));
    return choose_rows(claims, rows);
}

// Between two searches for the actors, when a guard without a row comes into the picture. On most
// captures only the guards without a row are looked at.
void Sp01VitaCharacters::share_guard_rows(World& w) {
    const auto first = live_npcs_.begin() + first_guard_, last = first + guard_rows_;
    const auto has_row = [&](const Sp01LiveNpc& guard) {
        return std::any_of(first, last, [&](const auto& row) { return row.actor == guard.actor; }); };
    if (std::none_of(guards_.begin(), guards_.end(), [&](auto& guard) {
            return !has_row(guard) && claim_row(w, guard, false).in_picture; })) return;
    const auto chosen = choose_guards(w, guards_, live_npcs_, guard_rows_);
    std::vector<size_t> waiting, free;
    for (const size_t i : chosen)
        if (!has_row(guards_[i])) waiting.push_back(i);
    for (size_t row = first_guard_; row < first_guard_ + guard_rows_; ++row)
        if (std::none_of(chosen.begin(), chosen.end(), [&](size_t i) { return live_npcs_[row].actor == guards_[i].actor; }))
            free.push_back(row);
    for (size_t i = 0; i < std::min(waiting.size(), free.size()); ++i) {
        live_npcs_[free[i]] = guards_[waiting[i]];
        npc_runtime_[free[i]] = NpcRuntime{};
    }
}

void Sp01VitaCharacters::bind_npcs(World& w, bool force) {
    if (!force && revision_ == w.actor_list_revision()) {
        // Visibility events switch the cast without spawning an actor. A
        // change to a placed rig can temporarily displace a distant patrol.
        bool changed = false;
        for (const auto& entry : stage_visibility_) {
            if (hidden_npc(w, entry.component->outer, entry.component) != entry.hidden) {
                changed = true;
                break;
            }
        }
        if (!changed && (npc_rescan_frames_ <= 0 || --npc_rescan_frames_ > 0)) return;
    }
    drawn_.settle();  // the rows move
    revision_ = w.actor_list_revision();
    stage_visibility_.clear();
    props_.clear();
    auto previous = std::move(live_npcs_);
    live_npcs_.clear();
    guards_.clear();
    live_npcs_.reserve(kMaxLiveNpcs);
    if (npcs.empty()) {
        npc_runtime_.clear();
        visible.assign(1, 0);
        return;
    }

    auto slot_for = [&](Sp01NpcMeshKind kind) -> int {
        for (size_t i = 0; i < npc_rigs_.size(); ++i)
            if (npc_rigs_[i].kind == kind) return int(i);
        return -1;
    };
    Vec3 anchor{0, 0, 0};
    if (auto* player = w.local_player()) {
        if (Object* pawn = w.get_object(player->controller(), "Pawn")) anchor = w.get_vec(pawn, "Location");
    }
    auto distance = [&](Object* actor) {
        const Vec3 p = w.get_vec(actor, "Location");
        const float x = p.x - anchor.x, y = p.y - anchor.y, z = p.z - anchor.z;
        return x*x + y*y + z*z;
    };

    std::vector<Sp01LiveNpc> bots, helicopters, staged;
    Sp01LiveNpc celeste;
    bool stage_helicopter = false;
    const auto* cast = w.vm().me_state ? w.vm().me_state->matinee_cast : nullptr;
    size_t potential_bots = 0, potential_helicopters = 0;
    auto* bot_class = w.linker().find_class("TdGame.TdBotPawn");
    auto* skeletal_class = w.linker().find_class("Engine.SkeletalMeshActor");
    auto* loose_class = w.linker().find_class("Engine.KAsset");
    auto* helicopter_class = w.linker().find_class("TdGame.TdVehicle_Helicopter");
    // Most actors have none of the fields read by npc_mesh_component.
    // Check their classes in the contiguous index before reading thousands
    // of unrelated property blocks on each transient actor spawn. Keep the
    // class capabilities, never the live mesh or flags.
    struct Eligibility { const Class* cls; bool possible; };
    std::array<Eligibility, 64> cache{};
    scan_.begin(w.linker().binding_revision());
    const Name third = names().make("Mesh3p"), mesh = names().make("Mesh");
    const Name skeletal = names().make("SkeletalMeshComponent");
    const auto& classes = w.actor_classes();
    for (size_t i = 0; i < classes.size(); ++i) {
        auto* cls = classes[i];
        if (!cls) continue;
        const auto possible = [&] {
            return cls->find_prop(third) || cls->find_prop(mesh) || cls->find_prop(skeletal) ||
                   class_is_a(cls, bot_class) || class_is_a(cls, helicopter_class);
        };
        if (npc_scan_slow) {
            auto& entry = cache[(reinterpret_cast<uintptr_t>(cls) >> 4) % cache.size()];
            if (entry.cls != cls) entry = {cls, possible()};
            if (!entry.possible) continue;
        } else if (!scan_.possible(cls, possible)) continue;
        Object* actor = w.actors()[i];
        if (!w.is_live(actor)) continue;
        Object* any_component = npc_mesh_component(w, scan_, actor, false);
        const auto* binding = cast ? cast->find(any_component) : nullptr;
        if (binding && binding->pose_only()) continue;
        const auto* any_mesh = component_mesh(w, any_component);
        const auto& path = scan_.path(any_mesh);
        const CastActor* listed = nullptr;
        if (any_mesh && has_cast_rows_ && ((skeletal_class && actor->is_a(skeletal_class)) || (loose_class && actor->is_a(loose_class)))) {
            // One that a factory made has no place in a package: its mesh names it.
            const auto made = actor->export_index < 0 ? made_.find(path) : made_.end();
            const auto found = actor->export_index < 0 ? cast_.end() : cast_.find({actor->package->name(), actor->export_index + 1});
            if (found != cast_.end()) listed = &found->second;
            else if (made != made_.end()) listed = &made->second;
            else if (!binding && !me_transparent_rig(any_component, 1) && !hidden_npc(w, actor, any_component))
                note_undrawn(actor, any_mesh, "not in cast.list");
        }
        if (!binding && listed && listed->placed) {
            if (listed->rig >= 0 && npc_rigs_[size_t(listed->rig)].kind == Sp01NpcMeshKind::Prop)
                props_.push_back({actor, any_component, listed->rig, listed, {}, {}, {}});
            else
                note_undrawn(actor, any_mesh, "too large for a prop row");
            continue;
        }
        if (binding || path == "ch_celeste.sk_celeste") {
            Sp01NpcMeshKind kind = Sp01NpcMeshKind::Cast;
            int slot = cinematic_kind(path, &kind) ? slot_for(kind) : -1;
            if (slot < 0) {
                // Faith's own body plays through the first-person view.
                if (me_first_person_rig(any_mesh)) continue;
                if (listed) slot = listed->rig;
                if (slot >= 0) kind = npc_rigs_[size_t(slot)].kind;
            }
            if (slot < 0) {
                note_undrawn(actor, any_mesh, "no cooked mesh");
                continue;
            }
            if (binding && !cooked_skeleton_matches(npcs[slot], binding->mesh())) {
                note_undrawn(actor, any_mesh, "another skeleton");
                continue;
            }
            if (kind == Sp01NpcMeshKind::Prop) {
                props_.push_back({actor, any_component, slot, nullptr, {}, {}, {}});
                continue;
            }
            Sp01LiveNpc row{actor, any_component, slot, kind, Mat4{}, distance(actor)};
            row.matinee = binding != nullptr;
            const bool hidden = hidden_npc(w, actor, any_component);
            if (binding) stage_visibility_.push_back({any_component, hidden});
            if (kind == Sp01NpcMeshKind::Celeste) celeste = row;
            else if (!hidden) {
                staged.push_back(row);
                if (kind == Sp01NpcMeshKind::Helicopter) stage_helicopter = true;
            }
            continue;
        }
        const bool heli_actor = helicopter_class && actor->is_a(helicopter_class);
        const bool bot_actor = !heli_actor && bot_class && actor->is_a(bot_class);
        if (bot_actor) ++potential_bots;
        if (heli_actor) ++potential_helicopters;
        if (!bot_actor && !heli_actor) continue;

        Object* component = npc_mesh_component(w, scan_, actor, heli_actor);
        Object* mesh_object = component_mesh(w, component);
        if (!component || (!mesh_object && !heli_actor)) continue;
        const std::string& mesh_path = mesh_object == any_mesh ? path : scan_.path(mesh_object);
        Sp01NpcMeshKind kind = Sp01NpcMeshKind::Helicopter;
        int slot = -1;
        if (heli_actor) {
            slot = helicopter_rig(mesh_path);
        } else {
            auto* head = mesh_path.rfind("ch_tky_cop_patrol.", 0) ? nullptr : patrol_head_component(w, scan_, actor, component);
            slot = bot_rig(mesh_path, scan_.path(component_mesh(w, head)));
            if (slot >= 0) kind = npc_rigs_[size_t(slot)].kind;
        }
        if (slot < 0) {
            // Its collision still holds the player: never drop it in silence.
            if (!hidden_npc(w, actor, component)) note_undrawn(actor, mesh_object, "no cooked mesh");
            continue;
        }
        (heli_actor ? helicopters : bots).push_back({actor, component, slot, kind, Mat4{}, distance(actor)});
    }

    auto by_distance = [](const Sp01LiveNpc& a, const Sp01LiveNpc& b) { return a.distance_sq < b.distance_sq; };
    std::sort(bots.begin(), bots.end(), by_distance);
    std::sort(helicopters.begin(), helicopters.end(), by_distance);
    // Keep eight patrol slots available until the visible cinematic cast
    // needs them. Never draw the live and scripted aircraft in one slot.
    if (celeste.component && (staged.empty() || !hidden_npc(w, celeste.actor, celeste.component)))
        live_npcs_.push_back(celeste);
    const bool live_helicopter = !stage_helicopter && !helicopters.empty();
    const size_t capacity = kMaxLiveNpcs - size_t(live_helicopter);
    for (const auto& c : staged)
        if (c.kind != Sp01NpcMeshKind::Pigeon && live_npcs_.size() < capacity)
            live_npcs_.push_back(c);
    const size_t bot_capacity = std::min(kMaxLiveBots, capacity - live_npcs_.size());
    const size_t found_bots = bots.size(), bound_bots = std::min(bot_capacity, found_bots);
    first_guard_ = live_npcs_.size();
    guard_rows_ = bound_bots;
    if (bots.size() > bot_capacity) {
        for (const size_t i : choose_guards(w, bots, previous, bot_capacity)) live_npcs_.push_back(bots[i]);
        guards_ = std::move(bots);
    } else {
        live_npcs_.insert(live_npcs_.end(), bots.begin(), bots.end());
    }
    // The flyover level also holds a flock. Keep its extra actors
    // from evicting interactive patrols when both levels are resident.
    for (const auto& c : staged)
        if (c.kind == Sp01NpcMeshKind::Pigeon && live_npcs_.size() < capacity)
            live_npcs_.push_back(c);
    if (live_helicopter) live_npcs_.push_back(helicopters.front());

    const size_t wanted_bots = std::min(potential_bots, bot_capacity);
    const bool helicopter_missing = potential_helicopters != 0 && helicopters.empty() && !stage_helicopter;
    if (bound_bots < wanted_bots || helicopter_missing) npc_rescan_frames_ = 30;
    else npc_rescan_frames_ = potential_bots > found_bots ? 300 : 0;
    // Actor-list revisions can be unrelated to this cast. Preserve poses and
    // world-space vertices across distance reordering, never across rig swaps.
    auto old_runtime = std::move(npc_runtime_);
    npc_runtime_.clear();
    npc_runtime_.resize(live_npcs_.size());
    for (size_t i = 0; i < live_npcs_.size(); ++i) {
        auto& row = live_npcs_[i];
        for (size_t j = 0; j < previous.size(); ++j) {
            const auto& old = previous[j];
            if (old.actor != row.actor || old.component != row.component || old.mesh != row.mesh ||
                old.matinee != row.matinee) continue;
            npc_runtime_[i] = std::move(old_runtime[j]);
            row.placement = old.placement;
            break;
        }
    }
    seat_large_body();
    visible.assign(std::max<size_t>(1, live_npcs_.size()), 0);
}

namespace {
// Calls visit(action, template) for every AI factory in memory.
template <class Visit> void each_bot_template(World& w, Visit visit) {
    auto* k = w.kismet();
    auto* factory_class = w.linker().find_class("TdGame.TdActorFactoryAI");
    if (!k || !factory_class) return;
    for (auto* sequence : k->sequences()) {
        for (auto* op : k->sequence_objects(sequence)) {
            auto* factory = apt::property(op, "Factory").object();
            if (!factory || !factory->is_a(factory_class)) continue;
            if (auto* type = td_factory_template(w.linker(), op, factory)) visit(op, type);
        }
    }
}
} // namespace

bool Sp01VitaCharacters::load_weapons(World& w, const std::string& dir, const campaign::Levels* zone,
                                      std::string& error) {
    if (keep_weapons_ && !weapon_exports_.empty()) {
        undrawn_weapons_.clear();
        return true;
    }
    const auto files = me_cooked_weapons(dir);
    std::vector<Object*> wanted;
    std::vector<MeWeaponExport> exports;
    auto included = [&](const MeWeaponExport& file) {
        return std::any_of(exports.begin(), exports.end(), [&](const auto& e) {
            return e.index == file.index && e.package == file.package;
        });
    };
    auto want = [&](Object* asset) {
        if (!asset || !asset->package || asset->export_index < 0) return;
        const auto* file = me_find_weapon(files, asset);
        if (!file || included(*file)) return;
        wanted.push_back(asset);
        exports.push_back(*file);
    };
    for (const auto* name : sp01::kArmedTemplates)
        for (bool local : {true, false}) want(me_weapon_mesh(w, name, local));
    each_bot_template(w, [&](const Object* op, const Class* type) {
        // A level of the zone before can still be in memory.
        if (zone && (!op->package || std::find(zone->begin(), zone->end(), op->package->name()) == zone->end())) return;
        for (bool local : {true, false}) want(me_weapon_mesh(w, type, local));
        want(sp01::template_look(w.linker(), type).shield);
    });
    // One that lies on the ground stays when its zone goes, and the player can carry one out of its zone.
    std::vector<std::pair<uint64_t, Object*>> lying;
    if (w.vm().me_state) w.vm().me_state->rigid_bodies.pickups([&](Object* actor, Object* component, const auto& body) {
        if (w.is_live(actor)) lying.push_back({body.made, w.get_object(component, "SkeletalMesh")}); });
    std::sort(lying.begin(), lying.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [made, asset] : lying) want(asset);
    auto* player = w.local_player();
    auto* pawn = player ? w.get_object(player->controller(), "Pawn") : nullptr;
    auto* held = pawn ? w.get_object(pawn, "Weapon") : nullptr;
    if (w.is_live(held))
        for (const char* view : {"Mesh1p", "Mesh3p"})
            if (auto* mesh = apt::property(held, view).object()) want(w.get_object(mesh, "SkeletalMesh"));

    if (keep_weapons_)
        for (const auto& cooked : files)
            if (!included(cooked)) exports.push_back(cooked);

    const size_t rigs = npc_rigs_.size();
    std::vector<AliceMesh> meshes(exports.size());
    std::vector<size_t> before(rigs + exports.size());  // the row of each mesh until now
    for (size_t i = 0; i < before.size(); ++i) {
        before[i] = i;
        if (i < rigs) continue;
        const size_t weapon = i - rigs;
        const auto known = std::find_if(weapon_exports_.begin(), weapon_exports_.end(), [&](const auto& e) {
            return e.index == exports[weapon].index && e.package == exports[weapon].package;
        });
        before[i] = rigs + size_t(known - weapon_exports_.begin());
        if (known != weapon_exports_.end()) meshes[weapon] = std::move(npcs[before[i]]);
        else if (!(weapon < wanted.size() ? load_me_weapon_mesh(w, wanted[weapon], dir, exports[weapon].file(),
                                                               meshes[weapon], error, skin_layout_)
                                          : load_me_weapon_file(dir, exports[weapon].file(), meshes[weapon], error, skin_layout_)))
            return false;
    }
    // The levels follow the weapons, so their rows move with the number of weapons.
    auto levels = std::move(levels_);
    std::vector<AliceMesh> lighter;
    for (size_t i = rigs + weapon_exports_.size(); i < npcs.size(); ++i) lighter.push_back(std::move(npcs[i]));
    const int first_lighter = int(npcs.size() - lighter.size());
    npcs.resize(rigs);
    for (auto& mesh : meshes) npcs.push_back(std::move(mesh));
    levels_.assign(npcs.size(), {});
    for (size_t i = 0; i < before.size(); ++i) {
        if (before[i] < levels.size()) {
            auto& known = levels[before[i]];
            const int from = known.first - first_lighter;
            if (known.first >= 0) known.first = int(npcs.size());
            for (size_t j = 0; j < known.rules.size(); ++j) npcs.push_back(std::move(lighter[size_t(from) + j]));
            levels_[i] = std::move(known);
        } else if (!load_levels(i, dir + "/" + (i < rigs ? npc_rigs_[i].mesh_file : exports[i - rigs].file()), error)) return false;
    }
    npcs.shrink_to_fit();
    weapon_exports_ = std::move(exports);
    size_weapon_rows(dir);
    undrawn_weapons_.clear();
    weapons_.fill({});
    dropped_.fill({});
    for (auto& cache : weapon_cache_) cache = {};
    return true;
}

bool Sp01VitaCharacters::load(World& w, const std::string& dir, std::string& error, const campaign::Levels* zone) {
    drawn_.settle();
    parts.resize(1);
    npcs.clear();
    npc_rigs_.clear();
    levels_.clear();
    weapon_exports_.clear();
    weapons_.fill({});
    dropped_.fill({});
    props_.clear();
    prop_draws_.fill({});
    shared_prop_rows_ = kMaxProps;
    has_cast_rows_ = false;
    cast_.clear();
    made_.clear();
    cast_clips_.clear();
    undrawn_.clear();
    live_npcs_.clear();
    guards_.clear();
    npc_runtime_.clear();
    npc_cursor_ = 0;
    last_npc_skin_vertices_ = 0;
    visible.clear();
    const auto load_mesh = [&](const std::string& file, AliceMesh& mesh) {
        return load_alice_mesh(dir + "/" + file, &mesh, &error, BindNormals::Authored, skin_layout_);
    };
    if (!load_mesh("faith-upper.vsk", upper) || !load_mesh("faith-lower.vsk", parts[0])) return false;
    people_.reset();
    if (crowd_drawn()) {
        people_ = std::make_unique<MeCrowdDraw>();
        std::string why;
        if (!people_->load(dir, why)) {
            undrawn_.push_back("the people in the street: " + why);
            people_.reset();
        }
    }
    marks_ = std::make_unique<MeMarkDraw>();
    if (std::string why; !marks_->load(w, dir, why)) {
        undrawn_.push_back("the marks of shots: " + why);
        marks_.reset();
    }

    struct Spec {
        Sp01NpcMeshKind kind;
        const char* mesh;
        const char* anim;
        bool anim_required;
    };
    const bool prologue = w.world_info() && w.world_info()->package &&
                          w.world_info()->package->name() == "Edge_p";
    const Spec specs[] = {
        {Sp01NpcMeshKind::Celeste, "celeste.vsk", "celeste-stand.van", true},
        {Sp01NpcMeshKind::PatrolCop, "cop-patrol.vsk", "cop-patrol-stand.van", false},
        {Sp01NpcMeshKind::PatrolCopHead4, "cop-patrol-head4.vsk", "cop-patrol-stand.van", false},
        {Sp01NpcMeshKind::PatrolCopHead5, "cop-patrol-head5.vsk", "cop-patrol-stand.van", false},
        {Sp01NpcMeshKind::Swat, "cop-swat.vsk", "cop-swat-stand.van", false},
        // The two authored flight paths are Matinee tracks. Applying
        // either track to a factory spawn adds the cinematic offset.
        {Sp01NpcMeshKind::Helicopter, "helicopter.vsk", nullptr, false},
        {Sp01NpcMeshKind::Helicopter, "helicopter-swat.vsk", nullptr, false},
        {Sp01NpcMeshKind::Bag, "bag.vsk", nullptr, false},
        {Sp01NpcMeshKind::Pigeon, "pigeon.vsk", nullptr, false},
        {Sp01NpcMeshKind::Kate, "kate.vsk", nullptr, false},
        {Sp01NpcMeshKind::HelicopterGunner, "cop-support.vsk", nullptr, false},
        {Sp01NpcMeshKind::PatrolCopRiot, "cop-patrol-riot.vsk", nullptr, false},
    };
    for (const Spec& spec : specs) {
        const bool mesh_file = file_present(dir + "/" + spec.mesh);
        const bool anim_file = spec.anim && file_present(dir + "/" + spec.anim);
        if (!mesh_file) continue;
        if (spec.kind == Sp01NpcMeshKind::Celeste && !prologue && !anim_file) continue;
        if (spec.anim_required && !anim_file) {
            error = std::string("incomplete optional SP01 rig: ") + spec.mesh;
            return false;
        }
        npcs.emplace_back();
        NpcRig rig;
        rig.kind = spec.kind;
        rig.mesh_file = spec.mesh;
        rig.anim_file = spec.anim ? spec.anim : "";
        if (!load_mesh(spec.mesh, npcs.back())) return false;
        if (anim_file &&
            !load_alice_anim(dir + "/" + spec.anim, &rig.anim, &error)) return false;
        rig.has_anim = anim_file;
        if (rig.has_anim && rig.anim.tracks.size() != npcs.back().bones.size()) {
            error = "SP01 NPC animation/skeleton mismatch: " + rig.anim_file;
            return false;
        }
        if (spec.kind == Sp01NpcMeshKind::Celeste && npcs.back().bones.size() != 102) {
            error = "SP01 Celeste rig mismatch";
            return false;
        }
        const auto& mesh = npcs.back();
        for (const auto& section : mesh.sections) {
            if (section.material < 0 || !(mesh.materials[section.material].flags & kMeAircraftGlass)) continue;
            for (size_t j = 0; j < section.index_count; ++j) {
                const auto& v = mesh.vertices[mesh.indices[section.first_index + j]];
                if (v.weight[0] != 255 || (rig.glass_bone >= 0 && rig.glass_bone != v.bone[0])) {
                    error = "non-rigid aircraft glass";
                    return false;
                }
                rig.glass_bone = v.bone[0];
            }
        }
        npc_rigs_.push_back(std::move(rig));
    }
    bodies_ = me_cooked_bodies(dir);
    for (const auto& row : bodies_) {
        if (std::any_of(npc_rigs_.begin(), npc_rigs_.end(), [&](const auto& rig) { return rig.mesh_file == row.file; })) continue;
        npcs.emplace_back();
        if (!load_mesh(row.file, npcs.back())) return false;
        NpcRig rig;
        rig.kind = Sp01NpcMeshKind::Listed;
        rig.mesh_file = row.file;
        npc_rigs_.push_back(std::move(rig));
    }
    const auto* map = w.world_info() ? w.world_info()->package : nullptr;
    if (!load_cast(dir, map ? campaign::chapter_for_map(map->name()) : nullptr, error)) return false;
    if (npc_available()) visible.assign(1, 0);
    // Geometry is shared by export. Pose, ownership and visibility are
    // sampled from the live component on each pawn, including pickups.
    if (!load_weapons(w, dir, zone, error)) return false;
    size_body_rows();

    bind_npcs(w, true);
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    if (!mesh || mesh->bones.size() != upper.bones.size() || parts[0].bones.size() != upper.bones.size()) {
        error = "SP01 first-person rig or actor mismatch";
        return false;
    }
    for (size_t i = 0; i < mesh->bones.size(); ++i) {
        for (const auto* m : {&upper, &parts[0]}) {
            if (!same_name(m->bones[i].name, mesh->bones[i].name) || m->bones[i].parent != mesh->bones[i].parent) {
                error = "incompatible SP01 first-person bone " + std::to_string(i);
                return false;
            }
        }
    }
    arm_shapes_ = {};
    active_shapes_.clear();
    if (!arm_shapes_off)
        for (auto* target : morph_targets(component)) {
            MorphShape shape;
            std::string why;
            if (!load_morph_shape(target, &shape, &why) || !arm_shapes_.add(upper, shape, &why))
                undrawn_.push_back("a shape of her arms: " + why);
        }
    workers_ = std::make_unique<SkinWorkers>(2);
    return true;
}

// A cooked mesh says how many levels the package holds. Packs from before the
// levels say none. A level that is announced and absent is an error.
bool Sp01VitaCharacters::load_levels(size_t row, const std::string& detailed, std::string& error) {
    const int count = full_meshes_ ? 1 : npcs[row].levels;
    if (count > 1) levels_[row].first = int(npcs.size());
    for (int level = 1; level < count; ++level) {
        const auto file = alice_level_file(detailed, level);
        auto& mesh = npcs.emplace_back();
        if (!load_alice_mesh(file, &mesh, &error, BindNormals::Authored, skin_layout_)) return false;
        const auto& full = npcs[row];
        // One pose drives every level, and a row has room for the detailed one.
        if (mesh.level != level || mesh.levels != count || mesh.vertices.size() > full.vertices.size() ||
            !std::equal(mesh.bones.begin(), mesh.bones.end(), full.bones.begin(), full.bones.end(),
                        [](const AliceBone& a, const AliceBone& b) {
                            return same_name(a.name, b.name) && a.parent == b.parent &&
                                   !std::memcmp(&a.inv_bind, &b.inv_bind, sizeof a.inv_bind);
                        })) {
            error = "not a level of its mesh: " + file;
            return false;
        }
        levels_[row].rules.push_back(mesh.rule);
    }
    return true;
}

// The bounds of USkeletalMeshComponent (PC 0x00d1fb60).
bool Sp01VitaCharacters::bind_level(World& w, Level& level, Object* component, int mesh) const {
    if (level.component != component) level = {}, level.component = component;
    if (levels_[size_t(mesh)].first < 0) return false;
    auto* asset = w.get_object(component_mesh(w, component), "BoundsPreviewAsset");
    if (!asset) asset = w.get_object(component, "PhysicsAsset");
    if (level.physics.asset() != asset) level.physics.read(asset, npcs[size_t(mesh)]);
    return true;
}

void Sp01VitaCharacters::measure(World& w, Level& level, Object* component, int mesh,
                                 const std::vector<BoneXform>& pose, const Mat4& placement) const {
    if (!bind_level(w, level, component, mesh)) return;
    if (!level.physics.bounds(pose, placement, &level.bounds))
        level.bounds = me_mesh_bounds(npcs[size_t(mesh)], pose, placement);
}

bool Sp01VitaCharacters::choose_level(Level& level, int mesh) const {
    const auto& rules = levels_[size_t(mesh)].rules;
    if (!rules.empty() && !(level.bounds.radius > 0)) return false;  // no pose yet, nothing is drawn
    const int next = rules.empty() || !(level_view_.screen > 0) ? 0 :
        me_choose_level(me_level_size(level.bounds, level_view_), level.drawn, rules.data(), int(rules.size()));
    const bool changed = next != level.drawn;
    level.drawn = next;
    return changed;
}

int Sp01VitaCharacters::base_mesh(int mesh) const {
    for (size_t i = 0; i < levels_.size(); ++i)
        if (levels_[i].first >= 0 && mesh >= levels_[i].first && mesh < levels_[i].first + int(levels_[i].rules.size()))
            return int(i);
    return mesh;
}

// cast.list names the cooked mesh of every cinematic actor of the chapter:
// level, export number, file, source mesh, matinee, placed or factory, clip, rate,
// import origin and rotation, separated by tabs. Older packs
// have no list. A listed file that is absent is an error, never a skipped actor.
bool Sp01VitaCharacters::load_cast(const std::string& dir, const campaign::ChapterSpec* chapter,
                                   std::string& error) {
    auto in = amr::vfs::input(dir + "/cast.list");
    if (!in) return true;
    std::map<std::string, int> files, clips;
    size_t dedicated_bones = 0;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string level, id, file, mesh, type, clip, basis;
        CastActor entry_actor;
        if (!std::getline(row, level, '\t') || !std::getline(row, id, '\t') ||
            !std::getline(row, file, '\t') || !std::getline(row, mesh, '\t') ||
            !std::getline(row, type, '\t') || !std::getline(row, clip, '\t') || !std::getline(row, basis) ||
            std::sscanf(basis.c_str(), "%f\t%f %f %f\t%d %d %d", &entry_actor.rate, &entry_actor.origin.x,
                        &entry_actor.origin.y, &entry_actor.origin.z, &entry_actor.rotation.pitch,
                        &entry_actor.rotation.yaw, &entry_actor.rotation.roll) != 7) {
            error = "malformed cast.list: " + line;
            return false;
        }
        const bool made = type == "factory";
        // A shared cast.list may describe several worlds. Placed actors and
        // Matinee bindings are keyed by their owning level and export. Keep
        // every possible arrival, including levels outside the current zone.
        // Factory products are looked up by mesh path across package boundaries.
        if (!made) {
            has_cast_rows_ = true;
            if (chapter && level != chapter->persistent && !chapter->sublevel(level)) continue;
        }
        entry_actor.placed = type == "placed" || made;
        Sp01NpcMeshKind known;
        if (!entry_actor.placed && cinematic_kind(NameTable::lower(mesh), &known) &&
            std::any_of(npc_rigs_.begin(), npc_rigs_.end(), [&](const NpcRig& rig) { return rig.kind == known; })) {
            cast_[{level, std::atoi(id.c_str())}] = entry_actor;
            continue;
        }
        auto entry = files.emplace(file, int(npc_rigs_.size()));
        if (entry.second) {
            AliceMesh cooked;
            if (!load_alice_mesh(dir + "/" + file, &cooked, &error, BindNormals::Authored, skin_layout_)) return false;
            NpcRig rig;
            rig.kind = entry_actor.placed || cooked.vertices.size() <= kPropVertices ? Sp01NpcMeshKind::Prop : Sp01NpcMeshKind::Cast;
            rig.mesh_file = file;
            rig.bounds = npc_bind_sphere(cooked, kNpcCullMargin, kNpcCullPad);
            npcs.push_back(std::move(cooked));
            npc_rigs_.push_back(std::move(rig));
        }
        entry_actor.rig = entry.first->second;
        const auto& mesh_data = npcs[size_t(entry_actor.rig)];
        if (entry_actor.placed && mesh_data.vertices.size() > kPropVertices) {
            if (made || !shared_prop_rows_) {
                error = "no dedicated prop row for " + file;
                return false;
            }
            entry_actor.dedicated_row = --shared_prop_rows_;
            auto& draw = prop_draws_[entry_actor.dedicated_row];
            const size_t bones = mesh_data.bones.size();
            dedicated_bones = std::max(dedicated_bones, bones);
            if (skin_layout_ == SkinLayout::Lines) draw.bones.bones.reserve(bones);
            else draw.normals.reserve(9 * bones + 1);
        }
        if (!clip.empty()) {
            const auto known_clip = clips.emplace(clip, int(cast_clips_.size()));
            if (known_clip.second && !load_alice_anim(dir + "/" + clip, &cast_clips_.emplace_back(), &error)) return false;
            entry_actor.clip = known_clip.first->second;
            if (cast_clips_[size_t(entry_actor.clip)].tracks.size() != npcs[size_t(entry_actor.rig)].bones.size()) {
                error = "cast clip and skeleton differ: " + clip;
                return false;
            }
            entry_actor.reach = npc_clip_sphere(npcs[size_t(entry_actor.rig)], cast_clips_[size_t(entry_actor.clip)],
                                                npc_rigs_[size_t(entry_actor.rig)].bounds);
        }
        if (made) made_[NameTable::lower(mesh)] = entry_actor;
        else cast_[{level, std::atoi(id.c_str())}] = entry_actor;
    }
    if (dedicated_bones) {
        props_.reserve(cast_.size() + kMaxProps);
        prop_pose_.reserve(dedicated_bones);
        prop_palette_.reserve(dedicated_bones);
        // Publishing any row swaps its palette with the scratch palette.
        for (auto& draw : prop_draws_) draw.palette.reserve(dedicated_bones);
    }
    return true;
}

void Sp01VitaCharacters::note_undrawn(const Object* actor, const Object* mesh, const char* why) {
    // A spawned actor has no export. Name its class, so a squad is one line.
    const auto line = (mesh ? mesh->path() : std::string("no mesh")) + " " +
                      (actor->export_index < 0 ? actor->cls->path() :
                       actor->package->name() + " #" + std::to_string(actor->export_index + 1)) + ": " + why;
    if (std::find(undrawn_.begin(), undrawn_.end(), line) == undrawn_.end()) undrawn_.push_back(line);
}

void Sp01VitaCharacters::capture_props(World& w, const Frustum* frustum, const Vec3& anchor) {
    std::array<bool, kMaxProps> kept{};
    struct Shown { PropActor* prop; float distance_sq; };
    std::vector<Shown> added;
    const auto* cast = w.vm().me_state ? w.vm().me_state->matinee_cast : nullptr;
    // Builds the palette in prop_palette_. A bone moves the bind sphere of
    // the whole mesh, so the union of these spheres holds every vertex.
    auto pose = [&](PropActor& prop, float* distance_sq) {
        const auto& mesh = npcs[size_t(prop.mesh)];
        Mat4 frame;
        bool out_of_reach = false;
        if (hidden_npc(w, prop.actor, prop.component)) return false;
        const auto* tree = prop.placed ? w.find_animtree_runtime(prop.component) : nullptr;
        const bool controlled = tree && tree->placed_turn_bone(0);
        const bool cacheable = !controlled && cache_prop_bounds_ && frustum && (!prop.placed || prop.placed->clip < 0);
        auto rejected = [&] {
            return cacheable && prop.bounds.radius >= 0 &&
                   !std::memcmp(&prop.last_frame, &frame, sizeof frame) && prop.bounds.outside(*frustum);
        };
        if (const auto* own = prop.placed) {
            if (!animtree_mesh_matrix(w, prop.component, own->origin, own->rotation, frame)) return false;
            if (rejected()) return false;
            if (own->clip >= 0) {
                if (frustum && !prop_clips_slow) {
                    const auto reach = npc_world_sphere(own->reach, frame);
                    out_of_reach = !sphere_in_frustum(*frustum, reach.center, reach.radius);
                    if (out_of_reach && !checking_prop_clips()) return false;
                }
                alice_pose(mesh, cast_clips_[size_t(own->clip)], float(w.time()) * own->rate, true, false, &prop_pose_);
            } else {
                prop_pose_.resize(mesh.bones.size());
                for (size_t i = 0; i < mesh.bones.size(); ++i) prop_pose_[i] = mesh.bones[i].ref;
            }
            if (controlled) {
                for (size_t i = 0; const auto* name = tree->placed_turn_bone(i); ++i) {
                    const auto bone = std::find_if(mesh.bones.begin(), mesh.bones.end(),
                        [&](const auto& b) { return same_name(b.name, *name); });
                    if (bone == mesh.bones.end()) continue;
                    Quat parent;
                    for (int p = bone->parent; p >= 0; p = mesh.bones[size_t(p)].parent)
                        parent = quat_mul(prop_pose_[size_t(p)].rot, parent);
                    tree->apply_placed_turn(i, own->rotation, parent, prop_pose_[size_t(bone - mesh.bones.begin())]);
                }
            }
        } else {
            const auto* rig = cast ? cast->find(prop.component) : nullptr;
            if (!rig || !rig->mesh_matrix(w, frame) || rig->local_pose().size() != mesh.bones.size()) return false;
            const auto& local = rig->local_pose();
            if (rejected() && prop.last_pose.size() == local.size() &&
                !std::memcmp(prop.last_pose.data(), local.data(), local.size() * sizeof(BoneXform))) return false;
            prop_pose_ = local;
        }
        alice_skin_palette(mesh, prop_pose_, frame, &prop_palette_);
        const auto& bounds = npc_rigs_[size_t(prop.mesh)].bounds;
        const auto p = npc_world_sphere(bounds, prop_palette_.front()).center;
        *distance_sq = (p.x-anchor.x)*(p.x-anchor.x) + (p.y-anchor.y)*(p.y-anchor.y) + (p.z-anchor.z)*(p.z-anchor.z);
        if (!frustum) return true;
        NpcPoseBounds envelope;
        for (const auto& bone : prop_palette_) {
            const auto sphere = npc_world_sphere(bounds, bone);
            if (sphere_in_frustum(*frustum, sphere.center, sphere.radius)) {
                if (prop.placed && prop.placed->clip >= 0) note_prop_clip(true, out_of_reach);
                return !out_of_reach;
            }
            if (cacheable) envelope.include(sphere);
        }
        if (prop.placed && prop.placed->clip >= 0) note_prop_clip(false, out_of_reach);
        // Only a full traversal proves the envelope. A placed looping clip
        // changes independently of its placement and always takes the full path.
        if (cacheable) {
            prop.bounds = envelope;
            prop.last_frame = frame;
            if (!prop.placed) prop.last_pose = prop_pose_;
        }
        return false;
    };
    auto publish = [&](PropDraw& draw, const PropActor& prop) {
        // MirrorsEdge.exe RVA 0x00BFA6B0 (VA 0x00FFA6B0). The MIC receives
        // ActualLOILevel even when the palette stayed unchanged.
        draw.red = w.vm().me_state ? w.vm().me_state->runner_vision.strength_of(prop.actor) : 0.f;
        const bool retained = draw.component == prop.component && draw.mesh == prop.mesh;
        int level = 0;
        const auto& rules = levels_[size_t(prop.mesh)].rules;
        if (distant_levels && !rules.empty() && frustum && !frustum->mirrored) {
            const auto sphere = npc_world_sphere(npc_rigs_[size_t(prop.mesh)].bounds, prop_palette_.front());
            level = prop_level(sphere, level_view_, retained ? draw.level : 0, rules);
        }
        // A prop at rest keeps its vertices until the camera changes its level.
        const bool same = draw.serial && retained && draw.level == level &&
                          draw.palette.size() == prop_palette_.size() &&
                          !std::memcmp(draw.palette.data(), prop_palette_.data(), prop_palette_.size() * sizeof(Mat4));
        if (!same) {
            draw.component = prop.component;
            draw.mesh = prop.mesh;
            draw.level = level;
            draw.palette.swap(prop_palette_);
            if (skin_layout_ == SkinLayout::Lines) draw.bones.build(draw.palette);
            else me_skin::normal_palette(draw.palette, draw.normals);
            draw.serial = ++pose_serial_;
        }
        w.set_float(prop.actor, "LastRenderTime", float(w.time()));
    };
    for (auto& prop : props_) {
        float distance_sq = 0;
        if (!pose(prop, &distance_sq)) continue;
        if (prop.placed && prop.placed->dedicated_row < kMaxProps) {
            const size_t row = prop.placed->dedicated_row;
            kept[row] = true;
            publish(prop_draws_[row], prop);
            continue;
        }
        // A visible prop keeps its row, and with it the light sampled there.
        const auto row = std::find_if(prop_draws_.begin(), prop_draws_.end(), [&](const PropDraw& draw) {
            return draw.component == prop.component && draw.mesh == prop.mesh; });
        if (row == prop_draws_.end()) {
            added.push_back({&prop, distance_sq});
            continue;
        }
        kept[size_t(row - prop_draws_.begin())] = true;
        publish(*row, prop);
    }
    for (size_t i = 0; i < kMaxProps; ++i)
        if (!kept[i]) prop_draws_[i].component = nullptr, prop_draws_[i].mesh = -1;
    std::sort(added.begin(), added.end(), [](const Shown& a, const Shown& b) { return a.distance_sq < b.distance_sq; });
    for (const auto& shown : added) {
        const auto end = prop_draws_.begin() + shared_prop_rows_;
        const auto row = std::find_if(prop_draws_.begin(), end, [](const PropDraw& draw) { return draw.mesh < 0; });
        if (row == end) {
            note_undrawn(shown.prop->actor, component_mesh(w, shown.prop->component), "no free prop row");
            continue;
        }
        float distance_sq = 0;
        if (pose(*shown.prop, &distance_sq)) publish(*row, *shown.prop);
    }
}

const Object* Sp01VitaCharacters::prop_component(size_t slot) const {
    return slot >= kFirstProp && slot < kMaxDraws ? prop_draws_[slot - kFirstProp].component : nullptr;
}

const Object* Sp01VitaCharacters::draw_component(size_t slot) const {
    if (slot < live_npcs_.size() && slot < kMaxLiveNpcs) return live_npcs_[slot].component;
    if (slot < kPlayerWeapon) return nullptr;
    return slot < kFirstProp ? weapons_[slot - kPlayerWeapon].pose ? weapons_[slot - kPlayerWeapon].pose->component() : nullptr
                             : prop_component(slot);
}

bool Sp01VitaCharacters::take_row(size_t slot, TakenRow& taken, bool* keep_light) const {
    TakenRow now{draw_mesh(slot), draw_component(slot)};
    if (slot >= kPlayerWeapon && slot < kFirstProp) {
        now.made = weapons_[slot - kPlayerWeapon].made;
        now.rests = weapons_[slot - kPlayerWeapon].rests;
    }
    const bool same = now.component == taken.component && now.made == taken.made && now.rests == taken.rests;
    if (now.mesh == taken.mesh && same) return false;
    *keep_light = taken.mesh >= 0 && same && base_mesh(taken.mesh) == base_mesh(now.mesh);
    taken = now;
    return true;
}

bool Sp01VitaCharacters::capture(World& w, FrameRecord* cost) {
    drawn_.settle();  // the last picture may never have been skinned
    auto mark = cost ? capture_clock() : 0;
    auto lap = [&]() {
        const auto now = capture_clock();
        const auto elapsed = now - mark;
        mark = now;
        return uint32_t(elapsed / 1000);
    };
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    // UnPossess and the first tick of a new mesh can both lack live bones.
    // Publish a complete pose and transform together, keeping the previous
    // pair available for the skin workers while the draw is hidden.
    first_person_visible_ = false;
    const auto* plan = mesh && !drawn_poses_slow ? tree->drawn_plan(true) : nullptr;
    if (mesh && (plan ? plan->mesh->bones.size() == upper.bones.size()
                      : tree->live_render_bones(&next_pose_) && next_pose_.size() == upper.bones.size())) {
        const auto* r = mesh->rot_origin;
        Mat4 placement;
        if (animtree_mesh_matrix(w, component, mesh->mesh_origin, {r[0],r[1],r[2]}, placement)) {
            placement_ = placement;
            if (plan) drawn_.add(*plan, pose_);
            else pose_.swap(next_pose_);
            if (!arm_shapes_.empty()) active_morphs(component, &active_shapes_);
            first_person_visible_ = me_owner_looks(w, component);
        }
    }
    if (people_) people_->hide();
    if (marks_) marks_->capture(w);
    if (pose_.empty()) return false;
    if (cost) cost->player = lap();
    if (!npc_available()) {
        capture_weapons(w, component);
        capture_light(w, component);
        if (cost) cost->weapons = lap();
        return true;
    }

    const double now = w.time();
    Vec3 anchor{placement_.m[12], placement_.m[13], placement_.m[14]};
    auto* player = w.local_player();
    if (player)
        if (Object* pawn = w.get_object(player->controller(), "Pawn")) anchor = w.get_vec(pawn, "Location");
    PlayerCameraPOV view;
    const bool camera = player && player->camera_pov(&view);
    Frustum frustum{};
    level_view_ = {};
    if (camera) {
        Camera eye;
        // Use the prologue sky distance. A near-plane change must not
        // discard a character the player can still see.
        eye.znear = 0.f;
        eye.zfar = 1000000.f;
        camera_set_view(eye, view.location, view.rotation, view.fov, 960.f / 544.f);
        frustum = frustum_from_camera(eye, 960.f / 544.f);
        if (const auto mirror = mirror_in_sight.get()) frustum.mirror(mirror->n, mirror->d);
        level_view_ = LevelView::from(eye, 544.f);
    }
    // A cinematic aircraft is a Cast rig. Material time also advances on retained poses.
    aircraft_.update(now);
    picture_ = {camera, frustum, anchor};
    bind_npcs(w);
    share_guard_rows(w);
    std::array<bool, kMaxLiveNpcs> due{}, planned{};
    std::array<const MeMatineeActor*, kMaxLiveNpcs> staged{};
    std::array<Mat4, kMaxLiveNpcs> frames;
    std::array<bool, kMaxLiveNpcs> synchronized{};
    const auto* cast = w.vm().me_state ? w.vm().me_state->matinee_cast : nullptr;
    for (size_t i = 0; i < live_npcs_.size(); ++i) {
        Sp01LiveNpc& row = live_npcs_[i];
        NpcRuntime& runtime = npc_runtime_[i];
        runtime.selected = false;
        bool in_view = true;
        const bool shown = row.actor && row.component && !hidden_npc(w, row.actor, row.component);
        if (shown) {
            Vec3 p = w.get_vec(row.actor, "Location");
            if (row.matinee) {
                // In the prologue an actor may stay at the world origin
                // while the root track puts its body on a distant roof.
                const auto* rig = cast ? cast->find(row.component) : nullptr;
                if (rig && !rig->local_pose().empty() && rig->mesh_matrix(w, frames[i])) {
                    staged[i] = rig;
                    synchronized[i] = row.kind == Sp01NpcMeshKind::Celeste ||
                                      row.kind == Sp01NpcMeshKind::Helicopter ||
                                      row.kind == Sp01NpcMeshKind::Kate ||
                                      row.kind == Sp01NpcMeshKind::Bag;
                    p = mat4_point(frames[i], rig->local_pose().front().pos);
                }
            }
            const float x = p.x - anchor.x, y = p.y - anchor.y, z = p.z - anchor.z;
            row.distance_sq = x*x + y*y + z*z;
            in_view = in_frustum(w, row, p, row.distance_sq, staged[i] ? &frames[i] : nullptr);
        }
        row.live_pose = !runtime.pose.empty() && (runtime.component_pose || row.matinee);
        row.fallback_pose = !runtime.pose.empty() && !row.live_pose;
        row.visible = row.mesh >= 0 && size_t(row.mesh) < npcs.size() && shown && in_view &&
                      (!row.matinee || staged[i]);
        if (!row.visible) runtime.needs_refresh = true;
        due[i] = row.visible && (runtime.needs_refresh || synchronized[i] || row.distance_sq <= kSp01NpcNearSq ||
                                 !runtime.skinned_serial || now >= runtime.next_capture);
    }

    size_t remaining = kNpcSkinBudget;
    // The handoff and helicopter share motion with the player camera.
    // Sample them on the same frame and keep a slot for other actors.
    for (size_t i = 0; remaining > 1 && i < live_npcs_.size(); ++i) {
        if (!due[i] || !synchronized[i]) continue;
        npc_runtime_[i].selected = true;
        due[i] = false;
        --remaining;
    }
    // Spend spare slots on nearby actors and rotate the last through
    // all remaining due rows, even when the whole squad is within reach.
    while (remaining > 1) {
        size_t closest = live_npcs_.size();
        for (size_t i = 0; i < live_npcs_.size(); ++i) {
            if (!due[i] || live_npcs_[i].distance_sq > kSp01NpcNearSq) continue;
            if (closest == live_npcs_.size() || live_npcs_[i].distance_sq < live_npcs_[closest].distance_sq)
                closest = i;
        }
        if (closest == live_npcs_.size()) break;
        npc_runtime_[closest].selected = true;
        due[closest] = false;
        --remaining;
    }
    for (size_t n = 0; remaining && n < live_npcs_.size(); ++n) {
        const size_t i = npc_cursor_ % live_npcs_.size();
        npc_cursor_ = i + 1;
        if (!due[i]) continue;
        npc_runtime_[i].selected = true;
        --remaining;
    }

    for (size_t i = 0; i < live_npcs_.size(); ++i) {
        auto& row = live_npcs_[i];
        auto& runtime = npc_runtime_[i];
        // Old vertices are in world space. On re-entry wait for a fresh
        // pose instead of drawing the actor where it left the picture.
        row.visible = row.visible && (runtime.selected || (!runtime.needs_refresh && runtime.skinned_serial));
        visible[i] = row.visible;
        if (!row.visible) continue;
        const auto& paints = npcs[size_t(row.mesh)].materials;
        row.red = w.vm().me_state && std::any_of(paints.begin(), paints.end(), [](const auto& m) { return (m.flags & kMeSecondLight) == kMeLoiTint; })
            ? w.vm().me_state->runner_vision.strength_of(row.actor) : 0.f;
        // Feed rendered NPC visibility back to UnrealScript's MaintainEnemyList /
        // GetHumanTarget (needed for live disarm targeting on Vita).
        w.set_float(row.actor, "LastRenderTime", float(now));

        // A flying helicopter crosses up to 250 units between two poses. It and its gunners keep
        // their vertices and move with the aircraft on every frame.
        row.carried = false;
        if (!row.matinee && (row.kind == Sp01NpcMeshKind::Helicopter ||
                             me_is_helicopter(w, w.get_object(row.actor, "Base")))) {
            const Vec3 at = w.get_vec(row.actor, "Location");
            const Rot3 rot = w.get_rot(row.actor, "Rotation");
            if (runtime.selected) {
                runtime.skin_at = at;
                runtime.skin_rot = rot;
            } else {
                row.carry = rigid_carry(runtime.skin_at, runtime.skin_rot, at, rot);
                row.carried = true;
            }
        }
        if (!runtime.selected) continue;
        row.live_pose = row.fallback_pose = false;
        AliceMesh& cooked = npcs[size_t(row.mesh)];
        NpcRig& rig = npc_rigs_[size_t(row.mesh)];
        auto* asset = component_mesh(w, row.component);
        const bool vehicle = row.kind == Sp01NpcMeshKind::Helicopter;
        auto* live_tree = !staged[i] && asset && !vehicle ? animtree_runtime(w, row.component) : nullptr;
        const SkelMesh* live_mesh = live_tree ? live_tree->mesh() : nullptr;
        if (live_mesh && !cooked_skeleton_matches(cooked, *live_mesh)) {
            row.visible = false;
            visible[i] = 0;
            runtime.needs_refresh = true;
            note_undrawn(row.actor, asset, "another skeleton");
            continue;
        }
        const PosePlan* later = nullptr;
        if (!staged[i] && live_mesh && !drawn_poses_slow && rig.glass_bone < 0) {
            later = live_tree->drawn_plan(false);
            if (later && later->mesh->bones.size() != cooked.bones.size()) later = nullptr;
        }
        if (later) {
            drawn_.add(*later, runtime.pose);
            planned[i] = true;
            runtime.component_pose = true;
            row.live_pose = true;
        } else if (staged[i]) {
            runtime.pose = staged[i]->local_pose();
            runtime.component_pose = false;
            row.live_pose = true;
            row.placement = frames[i];
        } else if (live_tree && live_mesh &&
            live_tree->render_bones(&runtime.pose) && runtime.pose.size() == cooked.bones.size()) {
            runtime.component_pose = true;
            row.live_pose = true;
        } else if (rig.has_anim) {
            alice_pose(cooked, rig.anim, float(now), true, false, &runtime.pose);
            runtime.component_pose = false;
            row.fallback_pose = true;
        } else {
            runtime.pose.resize(cooked.bones.size());
            for (size_t bone = 0; bone < cooked.bones.size(); ++bone) runtime.pose[bone] = cooked.bones[bone].ref;
            runtime.component_pose = false;
            row.fallback_pose = true;
        }
        if (runtime.pose.size() != cooked.bones.size()) {
            row.visible = false;
            if (i < visible.size()) visible[i] = 0;
            continue;
        }

        bool placed = staged[i] != nullptr;
        // A flying aircraft has no pose of its own, but its mesh lies on its side without the import frame.
        Vec3 origin{};
        Rot3 import{};
        if (vehicle && !staged[i] && animtree_mesh_import(w.linker(), asset, &origin, &import))
            placed = animtree_mesh_matrix(w, row.component, origin, import, row.placement);
        if (live_mesh) {
            const auto* mr = live_mesh->rot_origin;
            placed = animtree_mesh_matrix(w, row.component, live_mesh->mesh_origin, {mr[0], mr[1], mr[2]}, row.placement);
        }
        if (!placed) row.placement = fallback_actor_matrix(w, row.actor);
        if (rig.glass_bone >= 0) {
            // Publish this matrix with the pose, before launching skin workers.
            // A retained pose keeps its tangent frame even as the rotor spins.
            int b = rig.glass_bone;
            BoneXform x = runtime.pose[b];
            if (!runtime.component_pose)
                while ((b = cooked.bones[b].parent) >= 0) x = xform_mul(runtime.pose[b], x);
            aircraft_.glass_bone = mat4_mul(row.placement, mat4_mul(mat4_from_xform(x),
                                                    cooked.bones[rig.glass_bone].inv_bind));
        }
        // The same NPC can move to another stream after a roster change.
        // Each pose needs an identity unique across the full cast.
        runtime.needs_refresh = false;
        runtime.pose_serial = ++pose_serial_;
        runtime.next_capture = now + (row.distance_sq <= kSp01NpcMidSq ? 1.0 / 15 : 1.0 / 8);
        runtime.gun_serial = runtime.pose_serial;
        runtime.relevel = false;
        if (levels_[size_t(row.mesh)].first >= 0) {
            if (later && bind_level(w, runtime.body, row.component, row.mesh)) {
                // These bounds drive rendering only. Shadows need the exact
                // centre and a mirror has another eye, so keep both on the full path.
                if (distant_levels && !people_shadows && !frustum.mirrored &&
                    live_tree->some_component_bones(BoneSet::first(1), &level_pose_)) {
                    const auto sphere = me_mesh_bounds(cooked, level_pose_, row.placement);
                    if (distant_mesh(sphere, level_view_)) {
                        runtime.body.bounds = sphere;
                        continue;
                    }
                }
                live_tree->some_component_bones(runtime.body.physics.bones(), &level_pose_);
            } else level_pose_ = runtime.pose;
            for (size_t bone = 0; !runtime.component_pose && bone < level_pose_.size(); ++bone)
                if (cooked.bones[bone].parent >= 0)
                    level_pose_[bone] = xform_mul(level_pose_[size_t(cooked.bones[bone].parent)], level_pose_[bone]);
            measure(w, runtime.body, row.component, row.mesh, level_pose_, row.placement);
        }
    }
    for (size_t i = 0; i < live_npcs_.size(); ++i) {
        auto& row = live_npcs_[i];
        auto& runtime = npc_runtime_[i];
        if (!row.visible) continue;
        choose_level(runtime.body, row.mesh);
        // The row can be too small for a large body: then a lighter level.
        int level = runtime.body.drawn;
        const int last = int(levels_[size_t(row.mesh)].rules.size());
        while (level < last && npcs[size_t(level_mesh(row.mesh, level))].vertices.size() > body_rows_[i]) ++level;
        if (runtime.selected) {
            const auto& mesh = npcs[size_t(level_mesh(row.mesh, level))];
            if (planned[i] && level > 0 && !mesh.used_bones.empty()) {
                if (!runtime.retained_pose) runtime.retained_pose = std::make_unique<RetainedPose>();
                drawn_.limit(runtime.pose, mesh.used_bones, *runtime.retained_pose);
            } else runtime.retained_pose.reset();
        }
        if (level != runtime.body_level && !runtime.selected) {
            if (runtime.retained_pose) {
                runtime.retained_pose->read(runtime.pose);
                runtime.retained_pose.reset();
            }
            runtime.pose_serial = ++pose_serial_;
            runtime.relevel = true;
        }
        row.level = runtime.body_level = level;
    }
    if (cost) cost->guards = lap();
    if (people_ && camera) people_->capture(w, frustum, level_view_, drawn_);
    capture_props(w, camera ? &frustum : nullptr, anchor);
    if (cost) cost->props = lap();
    capture_weapons(w, component);
    capture_light(w, component);
    if (cost) cost->weapons = lap();
    return true;
}

void Sp01VitaCharacters::capture_weapons(World& w, Object* player_mesh) {
    weapons_.fill({});
    const auto missing = [&](Object* body, Object* asset, const char* why) { weapon_not_drawn(w.get_object(body->outer, "Weapon"), asset, why); };
    // The detailed mesh of the weapon in hand, or -1.
    const auto bind = [&](MeWeaponPose& pose, Object* asset, Object* body) {
        return weapon_mesh_of(asset, pose.pose.size(), w.get_object(body->outer, "Weapon"));
    };
    if (first_person_visible_) {
        ++pose_serial_;
        auto* asset = player_weapon_.capture(w, player_mesh, true, placement_, true);
        if (const int mesh = asset ? bind(player_weapon_, asset, player_mesh) : -1; mesh >= 0) weapons_[0] = {&player_weapon_, mesh, pose_serial_};
    }
    const size_t first_shield = kFirstShield - kPlayerWeapon, guns = std::min(first_shield, weapon_rows_.size());
    size_t shield = first_shield;
    for (size_t i = 0; i < live_npcs_.size(); ++i) {
        const auto& row = live_npcs_[i];
        auto& runtime = npc_runtime_[i];
        if (!row.visible || !runtime.component_pose || !row.component || row.matinee) continue;
        if (weapon_rows_.size() > first_shield) {
            auto& pose = runtime.shield;
            auto* asset = pose.capture(w, row.component, false, row.placement, runtime.selected, "myShield", "Mesh3p");
            const int mesh = asset ? bind(pose, asset, row.component) : -1;
            if (mesh >= 0 && (shield >= weapon_rows_.size() || npcs[size_t(mesh)].vertices.size() > weapon_rows_[shield]))
                missing(row.component, asset, "no shield row with room");
            else if (mesh >= 0)
                weapons_[shield++] = {&pose, mesh, runtime.gun_serial, i};
        }
        auto& pose = runtime.weapon;
        auto* asset = pose.capture(w, row.component, false, row.placement, runtime.selected);
        const int mesh = asset ? bind(pose, asset, row.component) : -1;
        if (mesh < 0) continue;
        if (runtime.selected) measure(w, runtime.gun, pose.component(), mesh, pose.pose, pose.placement);
        choose_level(runtime.gun, mesh);
        // The first free row with room. When the large ones are taken, by nearer guards, a lighter level fits.
        size_t index = guns;
        int level = runtime.gun.drawn;
        for (; level <= int(levels_[size_t(mesh)].rules.size()); ++level) {
            const size_t size = npcs[size_t(level_mesh(mesh, level))].vertices.size();
            for (index = 1; index < guns; ++index)
                if (!weapons_[index].pose && size <= weapon_rows_[index]) break;
            if (index < guns) break;
        }
        if (index >= guns) {
            missing(row.component, asset, "no weapon row with room");
            continue;
        }
        if (level != runtime.gun_level && !runtime.selected) runtime.gun_serial = ++pose_serial_;
        runtime.gun_level = level;
        weapons_[index] = {&pose, level_mesh(mesh, level), runtime.gun_serial, i};
    }
    capture_dropped(w, guns);
}

// One line for each mesh of a weapon that is not drawn.
void Sp01VitaCharacters::weapon_not_drawn(const Object* weapon, const Object* asset, const char* why) {
    if (std::find(undrawn_weapons_.begin(), undrawn_weapons_.end(), asset) != undrawn_weapons_.end()) return;
    undrawn_weapons_.push_back(asset);
    note_undrawn(weapon, asset, why);
}

// The row of a cooked weapon in `npcs`, or -1 with a line.
int Sp01VitaCharacters::weapon_mesh_of(const Object* asset, size_t bones, const Object* weapon) {
    const auto* found = me_find_weapon(weapon_exports_, asset);
    if (found) {
        const size_t mesh = npc_rigs_.size() + size_t(found - weapon_exports_.data());
        if (bones == npcs[mesh].bones.size()) return int(mesh);
    }
    weapon_not_drawn(weapon, asset, found ? "another weapon skeleton" : "no cooked weapon");
    return -1;
}

void Sp01VitaCharacters::capture_dropped(World& w, size_t guns) {
    size_t rows = 0;
    for (size_t i = 1; i < guns; ++i) rows += !weapons_[i].pose;
    rows = std::min(rows, dropped_rows);
    for (auto& own : dropped_) own.drawn = false;
    const auto seen = me_dropped_weapons(w);
    if (seen.empty() || !rows) return;
    // The entry that knows a weapon. All are looked at: with more guards in the picture there are fewer rows, not fewer entries.
    const auto entry_of = [&](uint64_t made) {
        return size_t(std::find_if(dropped_.begin(), dropped_.end(), [&](const auto& own) { return own.made == made; }) -
                      dropped_.begin()); };
    std::vector<RowClaim> claims;
    for (const auto& one : seen) claims.push_back({true, entry_of(one.made) < kMaxDropped, true, one.distance_sq});
    const auto place = [&](const MeDroppedWeapon& one, Dropped& own) {
        bool moved = false;
        const auto* asset = own.pose.capture_dropped(w, one, &moved);
        const int mesh = asset ? weapon_mesh_of(asset, own.pose.pose.size(), one.actor) : -1;
        if (moved) own.serial = 0;
        if (mesh < 0) return false;
        if (moved) measure(w, own.level, one.component, mesh, own.pose.pose, own.pose.placement);
        choose_level(own.level, mesh);
        // The row that it had, or the last free one with room. A lighter level fits in more of them.
        size_t to = 0;
        int level = own.level.drawn;
        for (; level <= int(levels_[size_t(mesh)].rules.size()); ++level) {
            const size_t size = npcs[size_t(level_mesh(mesh, level))].vertices.size();
            const auto room = [&](size_t i) { return i && i < guns && !weapons_[i].pose && size <= weapon_rows_[i]; };
            if (room(own.row)) to = own.row;
            for (size_t i = guns; !to && i-- > 1;) if (room(i)) to = i;
            if (to) break;
        }
        if (!to) {
            weapon_not_drawn(one.actor, asset, "no weapon row with room");
            return false;
        }
        if (level != own.shown || !own.serial) own.serial = ++pose_serial_;
        own.row = to;
        own.shown = level;
        own.drawn = true;
        own.actor = one.actor;
        weapons_[to] = {&own.pose, level_mesh(mesh, level), own.serial, kMaxLiveNpcs, one.rests, one.made};
        return true;
    };
    // One that finds no row leaves its turn to the next.
    for (bool again = true; again;) {
        again = false;
        const auto chosen = choose_rows(claims, rows);
        const auto is_chosen = [&](uint64_t made) {
            return std::any_of(chosen.begin(), chosen.end(), [&](size_t i) { return claims[i].in_picture && seen[i].made == made; }); };
        // Those who have an entry first, so that nobody takes their row from them.
        for (const bool newcomers : {false, true})
            for (const size_t i : chosen) {
                if (!claims[i].in_picture || claims[i].holds == newcomers) continue;
                size_t at = entry_of(seen[i].made);
                if (at < kMaxDropped && dropped_[at].drawn) continue;
                if (at == kMaxDropped) at = entry_of(0);
                for (size_t r = 0; at == kMaxDropped && r < kMaxDropped; ++r)
                    if (!dropped_[r].drawn && !is_chosen(dropped_[r].made)) at = r;
                if (at == kMaxDropped) continue;
                dropped_[at].made = seen[i].made;
                if (place(seen[i], dropped_[at])) continue;
                claims[i].in_picture = claims[i].shown = false;
                again = true;
            }
    }
}

Mat4 rigid_carry(Vec3 from, const Rot3& from_rot, Vec3 to, const Rot3& to_rot) {
    const Quat q = quat_from_rot(from_rot);
    BoneXform motion;
    motion.rot = quat_mul(quat_from_rot(to_rot), {-q.x, -q.y, -q.z, q.w});
    const Vec3 turned = quat_rotate(motion.rot, from);
    motion.pos = {to.x - turned.x, to.y - turned.y, to.z - turned.z};
    return mat4_from_xform(motion);
}

const Mat4* Sp01VitaCharacters::draw_carry(size_t slot) const {
    if (slot >= kFirstProp) return nullptr;
    const size_t row = slot < kMaxLiveNpcs ? slot : weapons_[slot - kPlayerWeapon].row;
    return row < live_npcs_.size() && live_npcs_[row].carried ? &live_npcs_[row].carry : nullptr;
}

float Sp01VitaCharacters::draw_red(size_t slot) const {
    if (slot < live_npcs_.size() && slot < kMaxLiveNpcs) return live_npcs_[slot].red;
    if (slot >= kFirstProp) {
        if (slot >= kMaxDraws) return 0.f;
        const auto& draw = prop_draws_[slot - kFirstProp];
        return draw.component ? draw.red : 0.f;
    }
    if (slot < kPlayerWeapon) return 0.f;
    const auto* pose = weapons_[slot - kPlayerWeapon].pose;
    return pose ? pose->red : 0.f;
}

const CharacterShade* Sp01VitaCharacters::draw_shade(size_t slot) const {
    return slot < shades_.size() && shades_[slot].lit ? &shades_[slot].shade : nullptr;
}

// A weapon in a hand has the light environment of the pawn that holds it. The one in her own hands stays with her arms.
void Sp01VitaCharacters::capture_light(World& w, Object* arms) {
    player_shade_ = {};
    for (auto& s : shades_) s.lit = false;
    for (auto& s : shadows_) s.on = false;
    if (rooftop_light || !w.vm().me_state) return;
    auto& lights = w.vm().me_state->character_lights;
    const double now = w.time();
    const auto light = [&](size_t slot, Object* actor, Object* component, const Vec3& at, bool visible = true) {
        const auto& lit = lights.sample(w, actor, component, at, now, visible);
        if (visible) shades_[slot] = {true, character_shade(lit.direct, lit.bounce, lit.glow)};
    };
    for (size_t i = 0; i < live_npcs_.size(); ++i) {
        const auto& row = live_npcs_[i];
        if (!row.actor || !row.component) continue;
        // On a stage the root track can move the body far from its actor.
        const bool stage = row.visible && row.matinee;
        const Vec3 at = stage ? Vec3{row.placement.m[12], row.placement.m[13], row.placement.m[14]}
                              : w.get_vec(row.actor, "Location");
        light(i, row.actor, row.component, at, row.visible);
    }
    capture_shadows(w);
    if (first_person_visible_) player_shade_ = player_shade(w, arms);
    if (weapons_[0].pose) shades_[kPlayerWeapon] = {player_shade_.lit, player_shade_.arms};
    for (size_t i = 1; i < weapons_.size(); ++i)
        if (weapons_[i].pose && weapons_[i].row < live_npcs_.size()) shades_[kPlayerWeapon + i] = shades_[weapons_[i].row];
    // One that nobody holds is an actor with a mesh of its own: it has the light of the place where it lies.
    for (const auto& own : dropped_)
        if (own.drawn) light(kPlayerWeapon + own.row, own.actor, own.pose.component(), dropped_place(own.pose.component()));
    for (size_t i = 0; i < prop_draws_.size(); ++i) {
        const auto& draw = prop_draws_[i];
        if (draw.mesh < 0) continue;
        const auto prop = std::find_if(props_.begin(), props_.end(), [&](const PropActor& p) { return p.component == draw.component; });
        if (prop != props_.end()) light(kFirstProp + i, prop->actor, prop->component, w.get_vec(prop->actor, "Location"));
    }
}

const BodyShadow* Sp01VitaCharacters::draw_shadow(size_t slot, size_t* body) const {
    if (slot >= kFirstProp || slot == kPlayerWeapon) return nullptr;
    const size_t row = slot < kMaxLiveNpcs ? slot : weapons_[slot - kPlayerWeapon].row;
    if (body) *body = row;
    return row < shadows_.size() && shadows_[row].on ? &shadows_[row] : nullptr;
}

// 0x00ff3e50 makes one lamp for each light environment. Its shadow falls here on the plane under the body alone.
void Sp01VitaCharacters::capture_shadows(World& w) {
    if (!people_shadows || !(level_view_.screen > 0)) return;
    const double now = w.time();
    struct Who { size_t row; float depth; };
    std::array<Who, kMaxLiveNpcs> near{};
    size_t count = 0;
    for (size_t i = 0; i < live_npcs_.size() && count < near.size(); ++i) {
        const auto& body = npc_runtime_[i].body.bounds;
        if (!live_npcs_[i].visible || !(body.radius > 0)) continue;
        const auto* lit = w.vm().me_state->character_lights.known(live_npcs_[i].actor);
        if (!lit || !lit->casts) continue;
        const Vec3 d{body.center.x-level_view_.eye.x, body.center.y-level_view_.eye.y, body.center.z-level_view_.eye.z};
        const float depth = d.x*level_view_.forward.x + d.y*level_view_.forward.y + d.z*level_view_.forward.z;
        near[count++] = {i, std::max(depth, body.radius)};
    }
    std::sort(near.begin(), near.begin() + count, [](const Who& a, const Who& b) { return a.depth < b.depth; });
    count = std::min(count, kMaxShadows);
    // The oldest answer among those that no longer hold is asked again.
    auto& lights = w.vm().me_state->character_lights;
    const Who* ask = nullptr;
    double oldest = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& f = lights.known(live_npcs_[near[i].row].actor)->floor;
        const auto& at = npc_runtime_[near[i].row].body.bounds.center;
        const float dx = at.x-f.at.x, dy = at.y-f.at.y, dz = at.z-f.at.z;
        if (f.when <= now && dx*dx + dy*dy + dz*dz < 64 && now - f.when < 1) continue;
        if (!ask || f.when < oldest) ask = &near[i], oldest = f.when;
    }
    if (ask) {
        const auto& body = npc_runtime_[ask->row].body.bounds;
        lights.ask_floor(live_npcs_[ask->row].actor, body.center, 3*body.radius);
    }
    for (size_t i = 0; i < count; ++i) {
        const size_t row = near[i].row;
        const auto& body = npc_runtime_[row].body.bounds;
        const auto* lit = lights.known(live_npcs_[row].actor);
        if (!lit->floor.found || lit->floor.when > now || now - lit->floor.when > 2) continue;  // not one of another place
        shadows_[row] = body_shadow(shadow_shade(lit->cast), body, lit->light_distance, lit->shadow_distance, lit->floor.plane,
                                    level_view_.screen*body.radius/near[i].depth);
    }
}

int Sp01VitaCharacters::draw_mesh(size_t slot) const {
    if (slot < kMaxLiveNpcs)
        return slot < live_npcs_.size() && live_npcs_[slot].visible
            ? level_mesh(live_npcs_[slot].mesh, live_npcs_[slot].level) : -1;
    if (slot < kFirstProp) return weapons_[slot - kPlayerWeapon].mesh;
    if (slot >= kMaxDraws) return -1;
    const auto& prop = prop_draws_[slot - kFirstProp];
    return prop.mesh < 0 ? -1 : level_mesh(prop.mesh, prop.level);
}

// A weapon without a line in weapons.list fits in every row. A larger one gets a row for each man who can hold it. When
// its lighter level fits in every row, one is enough: the nearest man has it. The rows go from the smallest to the
// largest, so that the first free one with room leaves the large ones to the large weapons.
void Sp01VitaCharacters::size_weapon_rows(const std::string& dir) {
    weapon_rows_.clear();
    if (weapon_exports_.empty()) return;
    const auto holders = me_weapon_holders(dir);
    std::vector<size_t> sizes, shields;
    std::vector<bool> shield(weapon_exports_.size());
    for (const auto& row : bodies_)
        for (size_t i = 0; i < weapon_exports_.size(); ++i) {
            if (weapon_exports_[i].file() != row.shield) continue;
            shield[i] = true;
            shields.insert(shields.end(), size_t(std::max(1, row.men)), npcs[npc_rigs_.size() + i].vertices.size());
        }
    size_t largest = 0, common = 0;
    for (const bool listed : {false, true}) {
        for (size_t i = 0; i < weapon_exports_.size(); ++i) {
            const auto known = holders.find(weapon_exports_[i].file());
            if (shield[i] || listed != (known != holders.end())) continue;
            const int mesh = int(npc_rigs_.size() + i);
            const size_t size = npcs[size_t(mesh)].vertices.size(), lightest = npcs[size_t(level_mesh(mesh, int(levels_[size_t(mesh)].rules.size())))].vertices.size();
            largest = std::max(largest, size);
            if (!listed) common = std::max(common, size);
            const size_t men = listed ? size_t(std::max(0, known->second)) : kMaxLiveBots;
            sizes.insert(sizes.end(), std::min(men, listed && lightest <= common ? kLargeWeaponRows : kMaxLiveBots), size);
        }
    }
    std::sort(sizes.rbegin(), sizes.rend());
    sizes.resize(kMaxLiveBots);
    weapon_rows_.push_back(largest);  // she can take any of them
    weapon_rows_.insert(weapon_rows_.end(), sizes.rbegin(), sizes.rend());
    std::sort(shields.rbegin(), shields.rend());
    shields.resize(std::min(shields.size(), kMaxShields));
    // One size: which man takes which row changes from one picture to the next.
    if (!shields.empty()) weapon_rows_.insert(weapon_rows_.end(), shields.size(), shields[0]);
}

// How many men of one zone can have this body at most, or 0 when nothing says so.
int Sp01VitaCharacters::body_men(size_t rig) const {
    for (const auto& row : bodies_)
        if (row.file == npc_rigs_[rig].mesh_file) return row.men;
    return 0;
}

// Every row takes any body, but a rare one that is larger than all the others and that has a lighter level gets its
// detailed mesh in the first row only. In another row it shows the lighter level.
void Sp01VitaCharacters::size_body_rows() {
    size_t common = 0, largest = 0;
    for (const bool rare : {false, true})
        for (size_t i = 0; i < npc_rigs_.size(); ++i) {
            if (npc_rigs_[i].kind == Sp01NpcMeshKind::Prop) continue;
            const auto& rules = levels_[i].rules;
            const int men = body_men(i);
            if (rare != (men > 0 && men <= kRareMen && !rules.empty())) continue;
            const size_t size = npcs[i].vertices.size();
            largest = std::max(largest, size);
            common = std::max(common, rare ? npcs[size_t(level_mesh(int(i), int(rules.size())))].vertices.size() : size);
        }
    body_rows_.assign(kMaxLiveNpcs, common);
    body_rows_[0] = largest;
}

// Puts the nearest man whose body needs the first row there. The rows of the guards stay together, so this waits while
// more guards than rows are near.
void Sp01VitaCharacters::seat_large_body() {
    if (body_rows_.empty() || !guards_.empty()) return;
    size_t seat = live_npcs_.size();
    for (size_t i = 0; i < live_npcs_.size(); ++i)
        if (npcs[size_t(live_npcs_[i].mesh)].vertices.size() > body_rows_.back() &&
            (seat == live_npcs_.size() || live_npcs_[i].distance_sq < live_npcs_[seat].distance_sq)) seat = i;
    if (seat == live_npcs_.size() || !seat) return;
    std::swap(live_npcs_[0], live_npcs_[seat]);
    std::swap(npc_runtime_[0], npc_runtime_[seat]);
}

std::vector<size_t> Sp01VitaCharacters::draw_capacities() const {
    if (npcs.empty()) return {};
    size_t prop = 0;
    for (size_t i = 0; i < npc_rigs_.size(); ++i)  // no level is larger than its detailed mesh
        if (npc_rigs_[i].kind == Sp01NpcMeshKind::Prop && npcs[i].vertices.size() <= kPropVertices)
            prop = std::max(prop, npcs[i].vertices.size());
    std::vector<size_t> slots = body_rows_;
    slots.insert(slots.end(), weapon_rows_.begin(), weapon_rows_.end());
    if (prop || shared_prop_rows_ < kMaxProps) {
        slots.resize(kFirstProp, 0);
        slots.resize(kMaxDraws, prop);
        for (const auto& pair : cast_) {
            const auto& actor = pair.second;
            if (actor.dedicated_row < kMaxProps)
                slots[kFirstProp + actor.dedicated_row] = npcs[size_t(actor.rig)].vertices.size();
        }
    }
    return slots;
}

bool Sp01VitaCharacters::skin_multi(AliceDrawVertex* arms, AliceDrawVertex* legs,
                                    AliceDrawVertex* const* npc_outputs, size_t npc_output_count,
                                    NpcSkinSlot* retained, AliceDrawVertex* const* alternate,
                                    const std::function<void()>* beside) {
    last_npc_skin_vertices_ = last_npc_bodies_ = 0;
    last_npc_upload_vertices_ = 0;
    drawn_.finish();
    if (!arms || !legs || pose_.empty() || !workers_) return false;
    const bool lines = skin_layout_ == SkinLayout::Lines;
    const auto player_bone = [&](size_t i) {
        return mat4_mul(placement_, mat4_mul(mat4_from_xform(pose_[i]), upper.bones[i].inv_bind));
    };
    if (lines) {
        bones_.build(pose_.size(), player_bone);
    } else {
        palette_.resize(pose_.size());
        for (size_t i = 0; i < pose_.size(); ++i) palette_[i] = player_bone(i);
        me_skin::normal_palette(palette_, normals_);
    }

    arm_shapes_.apply(upper, active_shapes_);
    std::array<Sp01SkinSegment, 2 + kMaxDraws> segments;
    size_t count = 0;
    const SkinPalette* const player = lines ? &bones_ : nullptr;
    segments[count++] = {&upper, &palette_, &normals_, arms, nullptr, player};
    segments[count++] = {&parts[0], &palette_, &normals_, legs, nullptr, player};
    std::array<NpcRuntime*, kMaxLiveNpcs> dirty;
    size_t dirty_count = 0;
    std::array<AliceDrawVertex*, kMaxDraws> streams{};
    auto destination = [&](size_t i, uint64_t pose) {
        auto* out = npc_outputs ? npc_outputs[i] : nullptr;
        if (alternate && retained) out = retained->rows[i].select(out, alternate[i], pose);
        return streams[i] = out;
    };
    const size_t rows = std::min({live_npcs_.size(), npc_output_count, kMaxLiveNpcs});
    for (size_t i = 0; i < rows; ++i) {
        Sp01LiveNpc& row = live_npcs_[i];
        if (!row.visible) continue;
        if (row.mesh < 0 || size_t(row.mesh) >= npcs.size() || i >= npc_runtime_.size()) return false;
        AliceMesh& mesh = npcs[size_t(level_mesh(row.mesh, row.level))];
        NpcRuntime& runtime = npc_runtime_[i];
        if (runtime.pose.empty() || runtime.pose_serial == 0) continue;
        ++last_npc_bodies_;
        if (!lines && runtime.cached.size() != mesh.vertices.size()) {
            runtime.cached.resize(mesh.vertices.size());
            runtime.skinned_serial = 0;
        }
        const bool update = runtime.selected && runtime.skinned_serial != runtime.pose_serial;
        if (lines && !update && runtime.bones.bones.size() != mesh.bones.size()) return false;
        const bool relevel = !update && runtime.relevel;
        auto* out = destination(i, update || relevel ? 0 : runtime.skinned_serial);
        if (!out) return false;
        if (retained && !update && !relevel && runtime.skinned_serial &&
            retained->rows[i].output == out && retained->rows[i].serial == runtime.skinned_serial) continue;
        last_npc_upload_vertices_ += mesh.vertices.size();
        // Without a CPU copy, a pose that needs another stream is skinned
        // again from the bones it was first skinned with.
        if (update || relevel || lines) last_npc_skin_vertices_ += mesh.vertices.size();
        if (update || relevel) {
            const auto bone_matrix = [&](size_t bone) {
                return mat4_mul(row.placement, mat4_mul(mat4_from_xform(runtime.pose[bone]), mesh.bones[bone].inv_bind));
            };
            if (lines && runtime.component_pose) {
                runtime.bones.build_used(mesh, bone_matrix);
            } else {
                auto& palette = lines ? palette_ : runtime.palette;
                palette.resize(mesh.bones.size());
                if (runtime.component_pose && !mesh.used_bones.empty()) {
                    for (const auto bone : mesh.used_bones) palette[bone] = bone_matrix(bone);
                } else if (runtime.component_pose)
                    for (size_t bone = 0; bone < mesh.bones.size(); ++bone) palette[bone] = bone_matrix(bone);
                else
                    alice_skin_palette(mesh, runtime.pose, row.placement, &palette);
                if (lines) runtime.bones.build(palette);
                else me_skin::normal_palette(palette, runtime.normals, &mesh.used_bones);
            }
        }
        if (update || relevel) dirty[dirty_count++] = &runtime;
        if (lines) {
            segments[count++] = {&mesh, nullptr, nullptr, out, nullptr, &runtime.bones};
        } else if (update || relevel) {
            segments[count++] = {&mesh, &runtime.palette, &runtime.normals, out, runtime.cached.data()};
        } else {
            segments[count++] = {&mesh, nullptr, nullptr, out, runtime.cached.data()};
        }
    }

    const size_t draws = std::min(npc_output_count, kMaxDraws);
    const size_t guns = std::min(draws, kFirstProp);
    for (size_t i = kPlayerWeapon; i < guns; ++i) {
        const auto& weapon = weapons_[i - kPlayerWeapon];
        if (!weapon.pose) continue;
        auto* out = destination(i, weapon.serial);
        if (!out) return false;
        if (retained && retained->rows[i].output == out && retained->rows[i].serial == weapon.serial)
            continue;
        const auto& mesh = npcs[size_t(weapon.mesh)];
        last_npc_upload_vertices_ += mesh.vertices.size();
        // The player gets a fresh pose every frame. Guard weapons can
        // outlive one GPU slot. Only copy from CPU-owned storage.
        AliceDrawVertex* cached = nullptr;
        if (!lines && !alternate && i != kPlayerWeapon && weapon.serial) {
            auto& cache = weapon_cache_[i - kPlayerWeapon - 1];
            if (cache.serial == weapon.serial) {
                segments[count++] = {&mesh, nullptr, nullptr, out, cache.vertices.data()};
                continue;
            }
            cache.vertices.resize(mesh.vertices.size());
            cached = cache.vertices.data();
            cache.serial = 0;
        }
        weapon.pose->prepare(mesh);
        last_npc_skin_vertices_ += mesh.vertices.size();
        segments[count++] = {&mesh, &weapon.pose->palette, &weapon.pose->normals, out, cached,
                             lines ? &weapon.pose->bones : nullptr};
    }
    for (size_t i = kFirstProp; i < draws; ++i) {
        const auto& prop = prop_draws_[i - kFirstProp];
        if (prop.mesh < 0) continue;
        auto* out = destination(i, prop.serial);
        if (!out) return false;
        if (retained && retained->rows[i].output == out && retained->rows[i].serial == prop.serial) continue;
        const auto& mesh = npcs[size_t(level_mesh(prop.mesh, prop.level))];
        last_npc_skin_vertices_ += mesh.vertices.size();
        last_npc_upload_vertices_ += mesh.vertices.size();
        segments[count++] = {&mesh, &prop.palette, &prop.normals, out, nullptr, lines ? &prop.bones : nullptr};
    }
    Sp01SkinBatch batch{segments.data(), count};
    batch.run(*workers_, beside, people_.get());
    for (size_t i = kFirstProp; i < draws; ++i) {
        const auto& prop = prop_draws_[i - kFirstProp];
        if (prop.mesh < 0 || !streams[i] || (retained && retained->rows[i].output == streams[i] &&
            retained->rows[i].serial == prop.serial)) continue;
        const auto& mesh = npcs[size_t(level_mesh(prop.mesh, prop.level))];
        if (!mesh.tangents.empty()) alice_skin_tangents(mesh, prop.palette, streams[i]);
    }
    for (size_t i = 0; i < dirty_count; ++i) {
        dirty[i]->skinned_serial = dirty[i]->pose_serial;
        dirty[i]->relevel = false;
    }
    // Publish only after both lanes have written the entire row. A
    // retained GPU hit can still refer to an older CPU cache occupant.
    for (size_t i = kPlayerWeapon + 1; !lines && !alternate && i < guns; ++i) {
        const auto& weapon = weapons_[i - kPlayerWeapon];
        if (!weapon.pose || (retained && retained->rows[i].output == streams[i] &&
                             retained->rows[i].serial == weapon.serial)) continue;
        weapon_cache_[i - kPlayerWeapon - 1].serial = weapon.serial;
    }
    if (retained) {
        for (size_t i = 0; i < rows; ++i) {
            if (!streams[i]) continue;
            retained->rows[i] = {streams[i], npc_runtime_[i].skinned_serial};
        }
        for (size_t i = kPlayerWeapon; i < guns; ++i) {
            const auto& weapon = weapons_[i - kPlayerWeapon];
            if (weapon.pose) retained->rows[i] = {streams[i], weapon.serial};
        }
        for (size_t i = kFirstProp; i < draws; ++i) {
            const auto& prop = prop_draws_[i - kFirstProp];
            if (prop.mesh >= 0) retained->rows[i] = {streams[i], prop.serial};
        }
    }
    return true;
}

bool Sp01VitaCharacters::skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc) {
    AliceDrawVertex* outputs[] = {npc};
    return skin_multi(arms, legs, npc ? outputs : nullptr, npc ? 1 : 0);
}

namespace {
// Older VAP1 banks lack the cook's zone rows. Cover the initial music and
// scripted transition with their existing index until the bank is recooked.
void warm_legacy_bank(AudioRuntime& mix, const campaign::ChapterSpec& chapter) {
    const auto* bank = mix.mixer().bank();
    if (!bank) return;
    campaign::OpeningAudio opening(chapter);
    auto visit = [&](auto fn) {
        for (size_t i = 0; i < bank->cue_count(); ++i) {
            const auto name = bank->cue_label(i);
            const auto dot = name.find('.');
            if (dot != name.npos)
                fn(std::string(name.substr(0, dot)), std::string(name.substr(dot + 1)));
        }
    };
    visit([&](const auto& pkg, const auto& path) { opening.collect(pkg, path); });
    std::set<std::string> required, optional;
    visit([&](const auto& pkg, const auto& path) {
        if (opening.bed(pkg, path) || opening.incoming_script(pkg) ||
            path.find("A_Bodyfalls.") == 0 || path.find(".Movement.") != path.npos)
            required.insert(pkg + "." + path);
        else if (opening.initial_script(pkg) || path.find("A_Material_Footstep.") == 0 ||
                 path.find("A_Character_Female_01.Breath_") == 0)
            optional.insert(pkg + "." + path);
    });
    if (!mix.preload_priority_cues(required, optional)) mix.preload_priority_cues({}, required);
}
} // namespace

void Sp01VitaSession::prepare_chapter_content() {
    std::map<std::string, std::string> files;
    // E1 is Flight's alternate flyby. Prefer the normal route's provider
    // set when it and Office both supply the same transition package.
    std::vector<size_t> order;
    for (size_t i = 0; i < chapter_->zones.size(); ++i) order.push_back(i);
    if (chapter_->id == "SP01b") std::rotate(order.begin() + 1, order.begin() + 2, order.end());
    std::vector<std::string> staged(chapter_->zones.size());
    for (const size_t i : order) {
        const auto dir = zone_root(int(i));
        if (i && !file_present(dir + "/zone.levels")) continue;
        const auto& zone = chapter_->zones[i];
        if (i && sp01::read_levels(dir + "/zone.levels") != zone)
            throw std::runtime_error("chapter manifest mismatch: " + dir);
        staged[i] = dir;
        // Package::load_file consults the chosen UPK's sibling stamp and AMB1.
        // Keep this provider stable even when another zone owns its collision.
        for (const auto& level : zone) files.emplace(level, dir + "/plain/" + level + ".upk");
    }
    for (size_t i = chapter_->zones.size(); i < chapter_->provider_count(); ++i) {
        const auto dir = stage_ + "/" + chapter_->provider_dir(i);
        auto manifest = amr::vfs::input(dir + "/zone.levels");
        if (!manifest) {
            staged.emplace_back();
            continue;
        }
        campaign::Levels levels;
        for (std::string value; manifest >> value;) levels.push_back(value);
        if (manifest.bad() || levels != chapter_->providers(i))
            throw std::runtime_error("live provider manifest mismatch: " + dir);
        staged.push_back(dir);
        for (const auto& level : levels) files.emplace(level, dir + "/plain/" + level + ".upk");
    }
    story_->prepare(levels_, zone_root(0), std::move(staged));
    if (story_->streaming->sliced()) {
        auto& stream = *story_->streaming;
        stream.set_package_files(files);
        auto hints = amr::vfs::input(zone_root(0) + "/stream-ahead.txt");
        std::string line;
        while (std::getline(hints, line)) {
            std::istringstream row(line);
            std::string trigger, target, mode;
            if (!(row >> trigger >> target)) continue;
            if (row >> mode && mode != "paced") continue;
            std::string mark;
            auto option = Streaming::Ahead::Normal;
            if (row >> mark) {
                if (mark == "refresh") option = Streaming::Ahead::Refresh;
                else if (mark == "resume") option = Streaming::Ahead::Resume;
                else if (mark != "trial" || !ahead_trial) continue;
            }
            stream.prepare_after(trigger, target, mode == "paced", option);
        }
    }
    story_->streaming->set_loader([files = std::move(files), spec = chapter_, root = runtime_.data_root](
            const std::string& requested, std::string* error) {
        if (const auto* disk = spec->sublevel(requested)) {
            const auto it = files.find(*disk);
            if (it != files.end()) return Package::load_file(it->second, Package::Mode::kStream, error);
        } else if (!requested.empty() && requested.find_first_of("/\\:") == std::string::npos &&
                   requested.find("..") == std::string::npos) {
            return Package::load_file(root + "/plain/" + requested + ".upk", Package::Mode::kStream, error);
        }
        if (error) *error = "unstaged chapter package " + requested;
        return std::unique_ptr<Package>{};
    });
    zone_files_.resize(chapter_->zones.size());
    for (size_t i = 0; i < zone_files_.size(); ++i) zone_files_[i] = zone_files_present(int(i));
}

Sp01VitaSession::~Sp01VitaSession() {
    story_.reset();
    begin_exit_step("audio port and characters");
    audio_.leave_world();
}

bool Sp01VitaSession::boot(const Sp01VitaOptions& options, std::string& error) {
    if (story_ || !runtime_.linker.packages().empty()) {
        error = "SP01 adapter boot requires a fresh session";
        return false;
    }
    MeHudLanguage language;
    if (options.root.empty() || !me_language_for_code(options.language, language)) {
        error = "SP01 adapter requires a data root and a language of the game";
        return false;
    }
    chapter_ = campaign::chapter_for_id(options.chapter);
    if (!chapter_) {
        error = "unknown story chapter";
        return false;
    }
    stage_ = options.stage.empty() ? options.root + "/" + (edge() ? "sp01_z0" : NameTable::lower(chapter_->id))
                                   : options.stage;
    language_ = language;
    continue_to_next_ = options.continue_to_next;
    active_zone_ = 0;
    zone_mover_bindings_ = zone_resolved_movers_ = 0;
    zone_has_no_movers_ = false;
    try {
        const auto first = zone_root(0);
        levels_ = sp01::read_levels(first + (edge() ? "/zone0.levels" : "/zone.levels"));
        if (campaign::chapter_levels(levels_) != chapter_->zones.front())
            throw std::runtime_error("wrong chapter startup manifest");
        if (zone_texture_dir(0).empty()) throw std::runtime_error("invalid chapter texture directory");
        sp01::boot(runtime_, options.root, first + "/plain", levels_, options.language);
        runtime_.vm->set_strict(options.strict_scripts);
        if (!read_me_post(runtime_.linker, chapter_->persistent, post_, error)) return false;
        story_ = std::make_unique<sp01::Session>(runtime_);
        audio_.set_heard(options.heard);
        audio_.set_captions(options.language);
        if (!audio_.init(zone_audio_dir(0))) {
            error = "SP01 audio open failed: " + std::to_string(audio_.stats().output.open_error);
            return false;
        }
        if (edge()) story_->prepare(levels_, stage_);
        else prepare_chapter_content();
        auto* mix = audio_instance(*runtime_.vm);
        if (!mix) throw std::runtime_error("missing chapter mixer");
        const auto* cp = chapter_->checkpoint(options.audio_checkpoint);
        audio_zone_ = cp ? cp->zone : 0;
        // A zone can have a bank of its own, which opens with its scene.
        const auto bank = zone_audio_dir(int(audio_zone_));
        if ((bank.empty() || bank == zone_audio_dir(0)) && !mix->preload_zone(audio_zone_))
            warm_legacy_bank(*mix, *chapter_);
        if (options.hud)
            story_->enable_hud(language);
        // Offscreen intro and checkpoint ticks run before scene upload. They
        // advance voices, but must not start the physical port's preroll.
        if (!audio_.bind(MeAudioBridge::Output::Deferred)) {
            auto* mix = audio_instance(*runtime_.vm);
            error = "SP01 audio bind failed: " + (mix ? mix->error() : std::string("missing mixer"));
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool Sp01VitaSession::start(std::string& error) {
    if (!story_ || started_) {
        error = "SP01 story is not prepared";
        return false;
    }
    try {
        const auto game = story_->start();
        if (!game.error.empty() || !game.pawn) {
            error = game.error.empty() ? "SP01 login produced no pawn" : game.error;
            return false;
        }
        // A disabled volume still describes a package that can arrive later.
        // Resolve its descriptors once, including on builds without a chapter table.
        volume_packages_.clear();
        if (story_->streaming) {
            for (auto* actor : story_->scene.world.actors()) {
                if (!apt::is_a(actor, "LevelStreamingVolume")) continue;
                const auto refs = apt::property(actor, "StreamingLevels").array();
                for (int i = 0; refs.data && i < refs.num; ++i) {
                    auto* descriptor = static_cast<Object**>(refs.data)[i];
                    const auto* level = story_->streaming->descriptor_level(descriptor);
                    if (level && std::find(volume_packages_.begin(), volume_packages_.end(), level->name) ==
                                     volume_packages_.end())
                        volume_packages_.push_back(level->name);
                }
            }
        }
        started_ = true;
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool Sp01VitaSession::advance_to_playable_start(std::string& error) {
    if (!started_) {
        error = "SP01 story is not started";
        return false;
    }
    const bool ready = story_->advance_to_playable_start(error);
    poll_stream_events();
    return ready;
}

bool Sp01VitaSession::resume_checkpoint(const std::string& name, std::string& error) {
    if (!started_ || (edge() && active_zone_ != 0)) {
        error = "SP01 Continue requires a new story";
        return false;
    }
    try {
        const auto* cp = !edge() && !name.empty() ? chapter_->checkpoint(name) : nullptr;
        if (!edge() && !name.empty()) {
            if (!cp || !file_present(zone_scene_path(cp->zone)) || zone_texture_dir(cp->zone).empty()) {
                error = "unknown or unstaged checkpoint: " + name;
                return false;
            }
        }
        if (!story_->resume_checkpoint(name, error)) return false;
        if (!edge()) {
            // Callers can supply a save after boot. Leave live gameplay
            // and its streaming transitions on the existing worker.
            if (cp && cp->zone != audio_zone_ && !story_->scene.world.frame()) {
                auto* mix = audio_instance(*runtime_.vm);
                if (mix && mix->preload_zone(cp->zone)) audio_zone_ = cp->zone;
            }
            poll_stream_events();
            return true;
        }
        poll_stream_events();
        if (story_->streaming->level_loaded("Edge_Pt2") && !pending_zone_swap()) {
            error = "Incomplete SP01 Pt2 residency";
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

void Sp01VitaSession::tick_hud(float dt) {
    auto* target = hud();
    if (!target || !std::isfinite(dt) || dt <= 0) return;
    hud_ms_ += double(dt) * 1000.;
    const auto elapsed = uint32_t(hud_ms_);
    hud_ms_ -= elapsed;
    target->tick(elapsed);
}

bool Sp01VitaSession::tick_pad(const PadSample& sample) {
    auto from = engine_clock_us();
    const auto lap = [&] { const auto start = from; from = engine_clock_us(); return from - start; };
    if (!started_ || !audio_.start_live_output()) return false;
    laps_.start_us = lap();
    const bool active = story_->tick(sample);
    laps_.story_us = lap();
    if (story_->world_held()) {
        if (auto* target = hud()) target->tick_loading(uint32_t(sample.dt * 1000.f));
    } else if (active) tick_hud(sample.dt);
    laps_.hud_us = lap();
    poll_stream_events();
    laps_.events_us = lap();
    warm_arriving_sounds();
    laps_.sounds_us = lap();
    return active;
}

bool Sp01VitaSession::player_view(PlayerCameraPOV& view, std::string& error) const {
    if (!story_) {
        error = "missing SP01 story";
        return false;
    }
    return story_->player_view(view, error);
}

float Sp01VitaSession::near_clip() const {
    return story_ ? story_->near_clip() : 10.f;
}

MeHudAction Sp01VitaSession::press_hud(MeHudKey key) {
    if (!story_) throw std::logic_error("missing SP01 story");
    return story_->press_hud(key);
}

void Sp01VitaSession::set_checkpoint_observer(sp01::Session::CheckpointObserver observer) {
    if (!story_) throw std::logic_error("missing SP01 story");
    story_->set_checkpoint_observer(std::move(observer));
}

void Sp01VitaSession::set_stream_observer(std::function<void(const StreamingEvent&)> observer) {
    stream_observer_ = std::move(observer);
}

void Sp01VitaSession::poll_stream_events() {
    if (!story_ || !stream_observer_) return;
    while (stream_cursor_ < story_->changes.size()) {
        const auto event = story_->changes[stream_cursor_++];
        stream_observer_(event);
    }
}

const std::vector<SceneBindingState>& Sp01VitaSession::sync_bindings(SceneBindingPlan& plan) {
    if (!story_ || !story_->streaming) throw std::logic_error("missing SP01 streaming world");
    const auto& states = plan.sync(story_->scene.world, &story_->streaming->state());
    plan.check(story_->scene.world, &story_->streaming->state());
    count_bindings(states);
    return states;
}

const std::vector<SceneBindingState>* Sp01VitaSession::capture_snapshot(
        SceneBindingPlan& plan, FramePipeline& render, std::string& error, FrameRecord* cost) {
    if (!story_ || !story_->streaming) throw std::logic_error("missing SP01 streaming world");
    auto& world = story_->scene.world;
    const auto& stream = story_->streaming->state();
    const std::vector<SceneBindingState>* states = nullptr;
    // The previous draw has joined. No tick, streaming or linker changes
    // until both readers finish. Only capture writes LastRenderTime.
    const auto sync = [&] {
        perf::FrameTimer timer(cost ? &cost->timers.bound : nullptr);
        states = plan.sync_bound(world, &stream);
    };
    render.submit(std::cref(sync));
    auto join = [&] {
        perf::FrameTimer timer(cost ? &cost->timers.lane_wait : nullptr);
        render.wait();
    };
    bool captured;
    try {
        captured = capture_characters(error, cost);
    } catch (...) {
        join();
        throw;
    }
    join();
    if (!captured) return nullptr;
    if (!states) {
        if (cost) cost->flags |= FrameProbe::BoundMiss;
        perf::FrameTimer timer(cost ? &cost->timers.full : nullptr);
        return &sync_bindings(plan);
    }
    plan.check(world, &stream);
    count_bindings(*states);
    return states;
}

void Sp01VitaSession::count_bindings(const std::vector<SceneBindingState>& states) {
    mover_bindings_ = states.size();
    resolved_movers_ = size_t(std::count_if(states.begin(), states.end(), [](const auto& b) { return b.resolved; }));
    visible_movers_ = size_t(std::count_if(states.begin(), states.end(), [](const auto& b) { return b.visible; }));
}

bool Sp01VitaSession::bindings_complete() const {
    return (mover_bindings_ || zone_has_no_movers_) && mover_bindings_ == resolved_movers_;
}

namespace {
std::string sp01_zone_root(const std::string& stage, Sp01RenderZone zone) {
    const char* leaf = zone == Sp01RenderZone::Zone0 ? "sp01_z0" : "sp01_z2";
    const size_t slash = stage.find_last_of('/');
    const std::string name = slash == std::string::npos ? stage : stage.substr(slash + 1);
    if (name == "sp01_z0" || name == "sp01_z2") {
        const std::string prefix = slash == std::string::npos ? std::string() : stage.substr(0, slash + 1);
        return prefix + leaf;
    }
    return stage + "/../" + leaf;
}

}  // namespace

bool Sp01VitaSession::begin_pt2_probe(std::string& error) {
    if (edge() && started_ && active_zone_ == 0 && story_->active_checkpoint() == "After_Intro") {
        auto& w = story_->scene.world;
        auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
        for (auto* actor : w.actors()) {
            if (!actor || actor->package != w.world_info()->package || actor->export_index + 1 != 2000) continue;
            if (!w.is_live(pawn) || actor->name != names().make_split("Trigger_3")) break;
            w.kismet()->notify_touch(actor, pawn, true);
            return true;
        }
    }
    error = "Pt2 probe requires After_Intro and persistent Trigger_3";
    return false;
}

bool Sp01VitaSession::finish_pt2_probe(std::string& error) {
    if (!edge() || active_zone_ != 2 || story_->active_checkpoint() != "News_Chopper" ||
        !story_->reload_last_checkpoint()) {
        error = "Pt2 probe could not restart at News_Chopper";
        return false;
    }
    auto& w = story_->scene.world;
    auto& k = *w.kismet();
    auto* factory = w.linker().find_class("Engine.SeqAct_ActorFactory");
    size_t activated = 0;
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (factory && node && node->is_a(factory) && k.activate_input(node, 0)) ++activated;
    if (!activated) {
        error = "Pt2 probe found no active factories";
        return false;
    }
    return true;
}

bool Sp01VitaSession::leaving_first_zone() const {
    if (!started_ || !story_ || !story_->streaming || active_zone_ != 0) return false;
    const auto& state = story_->streaming->state();
    if (edge()) return !state.wants_loaded("Edge_Pt1");
    return std::any_of(levels_.begin() + 1, levels_.end(), [&](const auto& name) {
        return !state.wants_loaded(name);
    });
}

int Sp01VitaSession::target_zone_index() const {
    if (!started_ || !story_ || !story_->streaming) return active_zone_;
    // The next load of a story in several steps starts up to four frames after the last one.
    const auto& changes = story_->changes;
    const auto* last = chapter_->checkpoint(story_->active_checkpoint());
    const bool quiet = last && int(last->zone) != active_zone_ && story_->streaming->settled() &&
        (changes.empty() || story_->scene.world.frame() - changes.back().frame >= 15);
    return committed_render_zone(*chapter_, story_->streaming->state(), active_zone_, last, volume_packages_, quiet);
}

int committed_render_zone(const campaign::ChapterSpec& chapter, const StreamingState& state, int current,
                          const campaign::Checkpoint* active, const campaign::Levels& volume_packages, bool quiet) {
    if (chapter.id == "SP01a") {
        if (current != 0) return current;
        size_t pt2 = 0;
        for (const auto& level : state.levels()) {
            if ((level.loaded || level.pending) && pt1_only_map(level.name)) return 0;
            if (!pt2_arrival(level.name)) continue;
            if (!level.loaded || level.pending) return 0;
            ++pt2;
        }
        return pt2 ? 2 : 0;
    }

    // Only committed membership counts. A checkpoint trigger can precede the actual exchange.
    for (const auto& level : state.levels())
        if (level.pending) return current;
    const auto resident = [&](const campaign::Levels& zone) {
        // The persistent map is always present. It describes a scene by
        // itself only after the last streamed level has left.
        if (zone.size() == 1)
            return std::none_of(state.levels().begin(), state.levels().end(),
                                [](const auto& level) { return level.loaded; });
        return std::all_of(zone.begin() + 1, zone.end(), [&](const auto& s) { return state.is_loaded(s); });
    };
    // A story played without a cold restore keeps levels of the zones before, and loads the
    // next zone while the last one is still in view. So stay in a zone while all of it is in
    // memory, unless a zone that contains it is too, or the player reached a later checkpoint.
    const auto later = [&](const campaign::Checkpoint& cp) {
        return int(cp.zone) == current && cp.order > active->order;
    };
    if (active && int(active->zone) != current &&
        std::none_of(chapter.checkpoints.begin(), chapter.checkpoints.end(), later)) {
        const auto& next = chapter.zones[active->zone];
        const auto& old = chapter.zones[current];
        if (resident(next)) {
            current = int(active->zone);
        } else if ((quiet || !volume_packages.empty()) && !resident(old)) {
            // A restore can preload a volume package outside the live exchange. A story that begins at a checkpoint
            // can also miss a level for good, when only a trigger before the checkpoint asks for it.
            // Require a new committed Kismet load as well as an outgoing unload.
            // Never infer an arrival solely from the checkpoint or a shared level.
            bool arrived = false;
            const bool ready = std::all_of(next.begin() + 1, next.end(), [&](const auto& name) {
                const auto* level = state.find(name);
                if (!level || level->failed) return false;
                if (level->loaded) {
                    if (level->kismet_load && std::find(old.begin(), old.end(), name) == old.end())
                        arrived = true;
                    return true;
                }
                return !state.wants_loaded(name) && (quiet ||
                       std::find(volume_packages.begin(), volume_packages.end(), name) != volume_packages.end());
            });
            if (ready && arrived) return int(active->zone);
        }
    }
    const auto& drawn = chapter.zones[current];
    const bool stays = resident(drawn);
    int best = stays ? current : -1;
    for (size_t i = 0; i < chapter.zones.size(); ++i) {
        const auto& zone = chapter.zones[i];
        if (zone.size() <= (best < 0 ? 0 : chapter.zones[best].size()) || !resident(zone)) continue;
        if (!stays || std::all_of(drawn.begin(), drawn.end(), [&](const auto& level) {
                return std::find(zone.begin(), zone.end(), level) != zone.end(); }))
            best = int(i);
    }
    return best < 0 ? current : best;
}

int arriving_zone(const campaign::ChapterSpec& chapter, const StreamingState& state, int current) {
    if (size_t(current) >= chapter.zones.size()) return -1;
    const auto wants = [](const StreamingState::Level& l) { return l.kismet_load || l.volume_load || l.pending; };
    const auto has = [&](const campaign::Levels& zone, const StreamingState::Level& l) {
        const auto* key = chapter.sublevel(l.name);
        return std::find(zone.begin(), zone.end(), key ? *key : l.name) != zone.end();
    };
    std::vector<const StreamingState::Level*> wanted, arriving;
    for (const auto& l : state.levels()) {
        if (!wants(l)) continue;
        wanted.push_back(&l);
        if (!l.visible && !has(chapter.zones[current], l)) arriving.push_back(&l);
    }
    int best = -1;
    size_t least = 0;
    for (size_t i = 0; i < chapter.zones.size(); ++i) {
        const auto& zone = chapter.zones[i];
        const auto in = [&](const auto* l) { return has(zone, *l); };
        if (int(i) == current || std::none_of(arriving.begin(), arriving.end(), in)) continue;
        const size_t missing = zone.size() - size_t(std::count_if(wanted.begin(), wanted.end(), in));
        if (best < 0 || missing < least) {
            best = int(i);
            least = missing;
        }
    }
    return best;
}

// The first blocks of the sounds of a zone, from the moment the story asks for
// its levels. The reader does the work.
void Sp01VitaSession::warm_arriving_sounds() {
    if (edge() || sound_inline || !story_ || !story_->streaming) return;
    const auto& state = story_->streaming->state();
    const auto& levels = state.levels();
    bool changed = audio_levels_.size() != levels.size();
    audio_levels_.resize(levels.size());
    for (size_t i = 0; i < levels.size(); ++i) {
        const auto& l = levels[i];
        const uint8_t now = l.kismet_load || l.volume_load || l.pending;
        changed |= audio_levels_[i] != now;
        audio_levels_[i] = now;
    }
    if (!changed) return;
    const int zone = arriving_zone(*chapter_, state, active_zone_);
    if (zone < 0 || unsigned(zone) == audio_zone_) return;
    auto* mix = audio_instance(*runtime_.vm);
    if (mix && mix->preload_zone(unsigned(zone))) audio_zone_ = unsigned(zone);
}

bool Sp01VitaSession::chapter_transition_pending() const {
    return story_ && (!edge() || continue_to_next_) && story_->level_completed();
}

bool Sp01VitaSession::pending_zone_swap() const {
    // The scene loop relinquishes the renderer at either boundary. The
    // story runner dispatches level completion before opening another VSC.
    return chapter_transition_pending() || target_zone_index() != active_zone_;
}

const campaign::Levels* Sp01VitaSession::zone_levels(int zone) const {
    return chapter_ && size_t(zone) < chapter_->zones.size() ? &chapter_->zones[size_t(zone)] : nullptr;
}

std::string Sp01VitaSession::zone_root(int zone) const {
    if (edge()) {
        if (!zone) return stage_;
        if (zone == 2) return sp01_zone_root(stage_, Sp01RenderZone::Zone2);
        return {};
    }
    if (zone < 0 || size_t(zone) >= chapter_->zones.size()) return {};
    return stage_ + "/E" + std::to_string(zone);
}

std::string Sp01VitaSession::zone_scene_path(int zone) const {
    const auto dir = zone_root(zone);
    if (dir.empty()) return {};
    const auto map = edge() ? (zone == 2 ? "Edge_Pt2" : "Edge_p") : chapter_->persistent;
    return dir + "/scene/" + map + ".vsc";
}

std::string Sp01VitaSession::zone_texture_dir(int zone) const {
    const auto dir = zone_root(zone);
    if (dir.empty()) return {};
    const auto scene = dir + "/scene";
    if (edge()) return scene;
    auto meta = amr::vfs::input(scene + "/scene.meta");
    std::string line, result;
    while (std::getline(meta, line)) {
        if (line.compare(0, 12, "texture_dir=")) continue;
        if (!result.empty()) return {};
        if (line.back() == '\r') line.pop_back();
        const auto path = line.substr(12);
        if (path.empty() || path.front() == '/' || path.find_first_of("\\:") != std::string::npos ||
            path.find('\0') != std::string::npos) return {};
        std::vector<std::string> parts{"E" + std::to_string(zone), "scene"};
        std::istringstream input(path);
        std::string part;
        while (std::getline(input, part, '/')) {
            if (part.empty() || part == ".") continue;
            if (part == "..") {
                if (parts.empty()) return {};
                parts.pop_back();
            } else parts.push_back(part);
        }
        result = stage_;
        for (const auto& name : parts) result += "/" + name;
    }
    return result.empty() ? scene : result;
}

std::string Sp01VitaSession::zone_audio_dir(int zone) const {
    const auto dir = zone_root(zone);
    if (dir.empty()) return {};
    return me_voice_dir((edge() ? dir : stage_) + "/audio", language_);
}

std::string Sp01VitaSession::zone_scene_path(Sp01RenderZone zone) const {
    return zone_scene_path(zone == Sp01RenderZone::Zone2 ? 2 : 0);
}

std::string Sp01VitaSession::zone_audio_dir(Sp01RenderZone zone) const {
    return zone_audio_dir(zone == Sp01RenderZone::Zone2 ? 2 : 0);
}

bool Sp01VitaSession::restart_audio(const std::string& dir, const SoundDeviceState* before, std::string& error) {
    if (!story_) {
        error = "missing SP01 story";
        return false;
    }
    using Clock = std::chrono::steady_clock;
    using Millis = std::chrono::duration<double, std::milli>;
    const auto start = Clock::now();
    audio_.leave_world();
    release_world_audio(story_->scene.world);
    const auto stopped = Clock::now();
    if (!audio_.init(dir)) {
        error = "SP01 zone audio open failed: " + std::to_string(audio_.stats().output.open_error);
        return false;
    }
    const auto opened = Clock::now();
    register_audio_runtime(*runtime_.vm, story_->scene.world);
    auto* mix = audio_instance(*runtime_.vm);
    // Prime activation counts before the first tick only for packages
    // containing the polled actions. CrossFadeMusicTracks runs in Kismet.
    if (mix && mix->needs_kismet_poll()) audio_poll_kismet();
    // The reader warms the zone of this bank, in the order of the cook.
    if (mix && mix->ready()) {
        audio_zone_ = dir == zone_audio_dir(Sp01RenderZone::Zone2) ? 2 : 0;
        if (!mix->preload_zone(audio_zone_)) warm_legacy_bank(*mix, *chapter_);
    }
    const auto configured = Clock::now();
    if (!audio_.bind()) {
        error = "SP01 zone audio bind failed: " + (mix ? mix->error() : std::string("missing mixer"));
        return false;
    }
    if (before) mix->continue_from(*before);  // after bind, which sets the main volume
    if (auto* player = story_->scene.world.local_player(); player && player->controller())
        if (auto* pawn = story_->scene.world.get_object(player->controller(), "Pawn")) me_zone_in_new_mixer(story_->scene.world, pawn, *mix);
    install_caption_observer();
    swap_timing_.shutdown_ms = Millis(stopped - start).count();
    swap_timing_.init_ms = Millis(opened - stopped).count();
    swap_timing_.register_ms = Millis(configured - opened).count();
    swap_timing_.bind_ms = Millis(Clock::now() - configured).count();
    return true;
}

void Sp01VitaSession::install_caption_observer() {
    auto* target = hud();
    auto* audio = story_ ? audio_instance(*runtime_.vm) : nullptr;
    if (!target || !audio) return;
    target->observe_captions(*audio);
}

bool Sp01VitaSession::commit_zone_swap(Sp01RenderZone zone, const SceneBindingPlan& plan, std::string& error) {
    return commit_zone_swap(zone == Sp01RenderZone::Zone2 ? 2 : 0, plan, error);
}

bool Sp01VitaSession::commit_zone_swap(int zone, const SceneBindingPlan& plan, std::string& error) {
    SceneBindingPlan copy(plan);
    return commit_zone_swap(zone, copy, error);
}

bool Sp01VitaSession::zone_files_present(int zone) const {
    return file_present(zone_scene_path(zone)) && !zone_texture_dir(zone).empty();
}

bool Sp01VitaSession::commit_zone_swap(int zone, SceneBindingPlan& plan, std::string& error) {
    if (!started_ || !story_ || !story_->streaming) {
        error = "SP01 zone swap requires a started story";
        return false;
    }
    error.clear();
    if (zone == active_zone_) return true;
    if (zone != target_zone_index() || chapter_transition_pending()) {
        error = "story zone residency is not complete";
        return false;
    }
    swap_timing_ = {};
    const auto validate = std::chrono::steady_clock::now();
    const bool known = !zone_commit_slow && size_t(zone) < zone_files_.size() && zone_files_[zone];
    const bool present = known || zone_files_present(zone);
    swap_timing_.files_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - validate).count();
    if (!present) {
        error = "missing or invalid scene: " + zone_scene_path(zone);
        return false;
    }
    const auto previous_audio = zone_audio_dir(active_zone_);
    const auto next_audio = zone_audio_dir(zone);
    if (next_audio != previous_audio && !file_present(next_audio + "/audio.vap") &&
        !file_present(next_audio + "/audio-manifest.txt")) {
        error = "missing zone audio bank: " + next_audio;
        return false;
    }

    uint64_t lap = engine_clock_us();
    const auto took = [&](double& ms) {
        const auto now = engine_clock_us();
        ms = double(now - std::exchange(lap, now)) / 1000.;
    };
    std::optional<SceneBindingPlan> copy;
    if (zone_commit_slow) copy.emplace(plan);
    auto& movers = copy ? *copy : plan;
    const auto& states = movers.sync(story_->scene.world, &story_->streaming->state());
    const size_t resolved = size_t(std::count_if(states.begin(), states.end(), [](const auto& b) { return b.resolved; }));
    if (!edge() && states.empty() && !scene_declares_no_bindings(zone_scene_path(zone), &error))
        return false;
    // The movers of a level of this zone that is not in memory are found if it arrives.
    const size_t absent = edge() ? 0 : movers.absent(story_->scene.world, story_->streaming->state(), chapter_->zones[size_t(zone)]);
    const bool incomplete = edge() ? movers.placed_actors() != 80 || !resolved : resolved + absent != states.size();
    if (incomplete) {
        error = "story mover binding mismatch: " + std::to_string(resolved) + "/" + std::to_string(states.size());
        return false;
    }

    took(swap_timing_.sync_ms);
    if (!characters_.upper.vertices.empty() &&
        !characters_.load_weapons(story_->scene.world, character_directory(), zone_levels(zone), error)) return false;
    took(swap_timing_.weapons_ms);
    swap_timing_.validate_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - validate).count();
    std::string audio_error;
    if (next_audio == previous_audio) {
        // Streaming registers new exports in the same linker. AudioRuntime
        // resolves those cues lazily and forgets detached objects on unload.
        // Refresh polled actions without resetting voices or caption IDs.
        auto* mix = audio_instance(*runtime_.vm);
        if (!mix || !mix->ready()) {
            error = "shared chapter audio unavailable";
            return false;
        }
        if (mix->needs_kismet_poll()) audio_poll_kismet();
        if (!edge() && !sound_inline && unsigned(zone) != audio_zone_ && mix->preload_zone(unsigned(zone)))
            audio_zone_ = unsigned(zone);
    } else if (const auto before = audio_instance(*runtime_.vm) ? std::make_optional(audio_instance(*runtime_.vm)->device_state()) : std::nullopt;
               !restart_audio(next_audio, before ? &*before : nullptr, audio_error)) {
        std::string rollback_error;
        const bool rolled_back = restart_audio(previous_audio, before ? &*before : nullptr, rollback_error);
        error = audio_error;
        if (!rolled_back) error += "; Zone0 audio rollback failed: " + rollback_error;
        return false;
    }
    took(swap_timing_.sounds_ms);
    active_zone_ = zone;
    zone_has_no_movers_ = states.empty();
    zone_mover_bindings_ = states.size();
    zone_resolved_movers_ = resolved;
    mover_bindings_ = states.size();
    resolved_movers_ = resolved;
    visible_movers_ = size_t(std::count_if(states.begin(), states.end(), [](const auto& b) { return b.visible; }));
    return true;
}

Sp01VitaTelemetry Sp01VitaSession::telemetry() const {
    Sp01VitaTelemetry out;
    out.mover_bindings = mover_bindings_;
    out.resolved_movers = resolved_movers_;
    out.visible_movers = visible_movers_;
    out.active_zone = active_zone();
    out.active_zone_index = active_zone_;
    out.pending_zone_swap = pending_zone_swap();
    out.zone_mover_bindings = zone_mover_bindings_;
    out.zone_resolved_movers = zone_resolved_movers_;
    if (!story_) return out;
    out.linker_graph_bytes = runtime_.linker.memory_report().accounted();
    out.collision_bytes = story_->scene.collision.stats().bytes;
    out.movement_volume_bytes = story_->scene.volumes.stats().bytes;
    if (started_) out.checkpoint = story_->active_checkpoint();
    if (auto* info = story_->scene.world.world_info(); info && info->package) {
        out.active_maps.push_back(info->package->name());
        out.visible_maps.push_back(info->package->name());
    }
    if (story_->streaming) {
        for (const auto& level : story_->streaming->state().levels()) {
            const bool wants = story_->streaming->state().wants_loaded(level.name);
            if (level.loaded) {
                out.active_maps.push_back(level.name);
                if (level.visible) out.visible_maps.push_back(level.name);
                if (pt1_only_map(level.name)) ++out.pt1_resident;
                if (pt2_arrival(level.name)) ++out.pt2_arrivals_resident;
                if (!wants) out.pending_unloads.push_back(level.name);
            } else if (level.pending || wants) {
                out.pending_loads.push_back(level.name);
            }
        }
    }
    const auto audio = audio_.stats();
    out.audio_frames_submitted = audio.output.frames_submitted;
    out.audio_frames_queued = audio.output.frames_queued;
    out.audio_voices = audio.active_voices;
    return out;
}

namespace {
// The checkpoint has already selected its levels. Only decode resident
// factory assets. Loading another package here would change linker slots.
void warm_bot_meshes(World& w) {
    auto& lk = w.linker();
    each_bot_template(w, [&](const Object*, const Class* type) {
        for (const char* field : {"SkeletalMesh", "AdditionalSkeletalMesh"}) {
            auto path = apt::property(type->cdo, field).as<ScriptArray>(PropKind::Str);
            if (!path.data || path.num <= 1) continue;
            auto* mesh = lk.find(str_get(path));
            if (!mesh || !mesh->package || mesh->export_index < 0) continue;
            if (mesh->package->released() &&
                !mesh->package->retained_native_export_bytes(size_t(mesh->export_index))) continue;
            animtree_cached_mesh(lk, mesh);
        }
    });
}
} // namespace

bool Sp01VitaSession::load_characters(std::string& error) {
    if (!started_) {
        error = "SP01 characters require a started story";
        return false;
    }
    if (!characters_.load(story_->scene.world, character_directory(), error, zone_levels(active_zone_))) return false;
    warm_bot_meshes(story_->scene.world);
    if (auto* k = story_->scene.world.kismet()) k->prepare_music_banks();
    if (edge()) return true;
    auto valid = [](const AliceMesh& mesh) {
        for (const auto& name : mesh.textures)
            if (name.find_first_of("/\\:") != std::string::npos || name.find('\0') != std::string::npos)
                return false;
        return true;
    };
    if (!valid(characters_.upper) ||
        !std::all_of(characters_.parts.begin(), characters_.parts.end(), valid) ||
        !std::all_of(characters_.npcs.begin(), characters_.npcs.end(), valid)) {
        error = "invalid character texture name";
        return false;
    }
    return true;
}

bool Sp01VitaSession::capture_characters(std::string& error, FrameRecord* cost) {
    if (!started_) {
        error = "SP01 characters require a started story";
        return false;
    }
    if (!characters_.capture(story_->scene.world, cost)) {
        error = "SP01 character pose capture failed";
        return false;
    }
    return true;
}

}  // namespace amr::vita
