#include "me_ai.h"

#include "actor_collision.h"
#include "bound_reads.h"
#include "host_checks.h"
#include "field_row.h"
#include "audio_runtime.h"
#include "linker.h"
#include "me_cover.h"
#include "me_navigation.h"
#include "me_parkour.h"
#include "me_path_fields.h"
#include "me_trace.h"
#include "me_world.h"
#include "movement.h"
#include "particle_source.h"
#include "ue_math.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace amr {
namespace {

int32_t int_field(Object* object, const char* field) {
    return apt::property(object, field).as<int32_t>(PropKind::Int);
}

float distance_sq(Vec3 a, Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return x*x + y*y + z*z;
}

void td_point_reachable(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 point{};
    vm.get_struct(f, &point, sizeof point);
    vm.finish(f);
    if (result) put_bool(result, me_bot_point_reachable(*vm.world, self, point));
}

// 011E9C00 puts him at the start, asks 011E91F0 and puts him back. Asking from the start itself gives the same
// answer and cannot touch anything there.
void td_point_reachable_from(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    vm.finish(f);
    auto* pawn = vm.world->get_object(bot, "Pawn");
    if (result) put_bool(result, pawn && collision_world() && me_bot_clear_way_from(*vm.world, pawn, start, end));
}

void td_points_left(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    vm.finish(f);
    // 011E7FB0 counts an extra point precisely when MoveGoal is absent.
    const int count = apt::property(bot, "RouteCache").array().num;
    if (result) put_int(result, count + !vm.world->get_object(bot, "MoveGoal"));
}

void td_pursuit_has_spawned(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // The retail wrapper 011AF0E0 calls 011E8190 directly. Its entire
    // implementation returns zero, including after Possess.
    if (result) put_bool(result, false);
}

void td_path_limits_contains(Vm& vm, Frame& f, Object* limits, uint8_t* result) {
    Vec3 point{};
    vm.get_struct(f, &point, sizeof point);
    vm.finish(f);
    if (result) put_bool(result, me_inside_path_limits(*vm.world, limits, point));
}

// 011EAD00 visits the manager's list, including other squads. A later
// voice-over check supplies its own distance gate and uses all three axes.
void td_closest_friend(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    Object* best = nullptr;
    if (auto* pawn = w.get_object(self, "Pawn")) {
        const auto from = w.get_vec(pawn, "Location");
        const auto list = apt::property(w.get_object(self, "AIManager"), "AIControllers");
        float nearest = std::numeric_limits<float>::max();
        const int count = list.array().num;
        for (int i = 0; i < count; ++i) {
            auto* other = list.element(i).object();
            if (!other || other == self) continue;
            auto* target = w.get_object(other, "Pawn");
            if (!target) continue;
            const auto to = w.get_vec(target, "Location");
            const float dx = to.x - from.x, dy = to.y - from.y;
            const float d2 = dx*dx + dy*dy;
            if (d2 < nearest) {
                best = other;
                nearest = d2;
            }
        }
    }
    if (result) put_object(result, best);
}

bool node_allows(World& w, Object* point, Object* pawn) {
    // The virtual IsUsableBy: 00EAEC30 of a node, 01239F60 of a node with a move.
    return me_usable_anchor(w, pawn, point);
}

// Both queries use navigation list order for ties and CanBeDestination
// (011E9150) for eligibility. They apply different exclusion rules.
template<class Accept>
Object* nearest_destination(World& w, Object* bot, Vec3 from, int network, float range, Accept accept) {
    if (!bot) return nullptr;
    const int mask = int_field(bot, "PathNetworkMask");
    auto* limits = w.get_object(bot, "PathLimits");
    auto* pawn = w.get_object(bot, "Pawn");
    float nearest = range * range;
    Object* best = nullptr;
    for (auto* p = w.get_object(w.world_info(), "NavigationPointList"); p;
         p = w.get_object(p, "nextNavigationPoint")) {
        if ((int_field(p, "NetworkID") & mask) != (network & mask)) continue;
        const auto pos = w.get_vec(p, "Location");
        const float x = pos.x - from.x, y = pos.y - from.y, z = pos.z - from.z;
        const float d2 = z*z + x*x + y*y;
        if (!(d2 < nearest) || w.get_object(p, "AnchoredPawn") || !node_allows(w, p, pawn) ||
            apt::is_a(p, "CoverSlotMarker") || (limits && !me_inside_path_limits(w, limits, pos)) ||
            !accept(p, pos, d2)) continue;
        best = p;
        nearest = d2;
    }
    return best;
}

// 011ECA20 and 012476F0. A peer reserves its goal and a horizontal
// radius around its pawn, irrespective of the difference in elevation.
void td_closest_navpoint(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    Vec3 from{};
    vm.get_struct(f, &from, sizeof from);
    const int network = vm.get_int(f);
    float range = vm.get_float(f);
    if (!vm.last_parm_given()) range = 1000000.f;
    const float minimum = vm.get_float(f);
    float height = vm.get_float(f);
    if (!vm.last_parm_given()) height = 1000000.f;
    const float min_height = vm.get_float(f);
    auto* filter = vm.get_object(f);
    vm.finish(f);
    auto* required = filter && filter->kind == ObjKind::Class ? static_cast<Class*>(filter) : nullptr;
    auto& w = *vm.world;
    const auto peers = apt::property(w.get_object(bot, "AIManager"), "AIControllers");
    auto* best = nearest_destination(w, bot, from, network, range, [&](Object* p, Vec3 pos, float d2) {
        const float dz = std::abs(pos.z - from.z);
        if (!(d2 > minimum * minimum && dz > min_height && dz < height) ||
            (required && !p->is_a(required))) return false;
        for (int i = 0; i < peers.array().num; ++i) {
            auto* other = peers.element(i).object();
            if (!other || other == bot) continue;
            if (w.get_object(other, "MoveGoal") == p) return false;
            if (auto* pawn = w.get_object(other, "Pawn")) {
                const auto at = w.get_vec(pawn, "Location");
                const float x = at.x - pos.x, y = at.y - pos.y;
                if (x*x + y*y < 2500.f) return false;
            }
        }
        return true;
    });
    if (result) put_object(result, best);
}

// ATdAIManager::FindBestTaserSpot (01247500). A deferred search and a
// rejected sight line both return true with no point. Only an exhausted
// candidate list tells the pursuit state to give up.
bool find_taser_spot(World& w, Object* manager, Object* bot, Vec3 from, int network,
                     float range, float height, Object*& best) {
    best = nullptr;
    // The manager's scripted Tick clears this before the next round.
    if (int_field(manager, "TaserSpotSearchesThisFrame")) return true;
    auto* count = w.prop_of(manager, "TaserSpotSearchesThisFrame");
    if (!count || count->pk != PropKind::Int) throw std::runtime_error("missing taser search counter");
    put_int(manager->props + count->offset, 1);
    const auto now = w.get_float(w.world_info(), "TimeSeconds");
    best = nearest_destination(w, bot, from, network, range, [&](Object* p, Vec3 pos, float) {
        return now - w.get_float(p, "IgnoreAsTaserSpotTimeStamp") > 3.f &&
               std::abs(double(pos.z) - from.z) < height;
    });
    if (!best) return false;

    // CanSeePlayerFromPoint (011EB1D0) tests the winner only.
    auto* player = w.get_object(bot, "Player");
    auto* tracker = w.get_object(bot, "AIManager");
    if (player && tracker) {
        auto eye = w.get_vec(best, "Location");
        eye.z += 93.15f;
        auto target = w.get_vec(tracker, "PlayerViewpointLocation");
        target.z += w.get_float(bot, "PlayerLookAtOffsetZ");
        SweepHit hit;
        if (!me_trace::world_ray(bot, eye, target, 0xa2286, hit) || !hit.actor || hit.actor == player)
            return true;
    }
    w.set_float(best, "IgnoreAsTaserSpotTimeStamp", now);
    best = nullptr;
    return true;
}

void td_taser_spot(Vm& vm, Frame& f, Object* manager, uint8_t* result) {
    auto* bot = vm.get_object(f);
    Object* scratch = nullptr;
    auto* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&scratch));
    Vec3 from{};
    vm.get_struct(f, &from, sizeof from);
    const int network = vm.get_int(f);
    float range = vm.get_float(f);
    if (!vm.last_parm_given()) range = 1000000.f;
    float height = vm.get_float(f);
    if (!vm.last_parm_given()) height = 1000000.f;
    vm.finish(f);
    Object* point = nullptr;
    const bool ok = find_taser_spot(*vm.world, manager, bot, from, network, range, height, point);
    if (out) put_object(out, point);
    if (result) put_bool(result, ok);
}

Object* firing_position(World& w, Object* self, int network, Class* required) {
    auto* pawn = w.get_object(self, "Pawn");
    auto* manager = w.get_object(self, "AIManager");
    if (!pawn || !manager) return nullptr;
    auto* anchor = w.get_object(manager, "PlayerNavigationPoint");
    if (!anchor) return nullptr;
    const auto points = apt::property(anchor, "CanSeeMePoints");
    const auto bots = apt::property(manager, "AIControllers");
    const int mask = int_field(self, "PathNetworkMask");
    auto* limits = w.get_object(self, "PathLimits");
    const auto from = w.get_vec(pawn, "Location");
    auto reserved = [&](Object* point) {
        const int n = bots.array().num;
        for (int i = 0; i < n; ++i) {
            auto* bot = bots.element(i).object();
            if (bot && bot != self && w.get_object(bot, "GoodFiringPosition") == point) return true;
        }
        return false;
    };

    // 011EC190 uses the reverse visibility list of the player's point.
    // Forward visibility and nearest-node searches give different results.
    Object* best = nullptr;
    float nearest = std::numeric_limits<float>::max();
    const int count = points.array().num;
    for (int i = 0; i < count; ++i) {
        auto* point = points.element(i).object();
        if (!point || !w.is_live(point) || (int_field(point, "NetworkID") & mask) != (network & mask) ||
            apt::is_a(point, "CoverLink") || (required && !point->is_a(required)) ||
            reserved(point) || !node_allows(w, point, pawn) || apt::is_a(point, "CoverSlotMarker"))
            continue;
        const auto to = w.get_vec(point, "Location");
        if (limits && !me_inside_path_limits(w, limits, to)) continue;
        const float d2 = distance_sq(from, to);
        if (d2 < nearest) {
            best = point;
            nearest = d2;
        }
    }
    return best;
}

void td_firing_position(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    const auto network = vm.get_int(f);
    auto* filter = vm.get_object(f);
    vm.finish(f);
    auto* required = filter && filter->kind == ObjKind::Class ? static_cast<Class*>(filter) : nullptr;
    if (result) put_object(result, firing_position(*vm.world, self, network, required));
}

// 0x011ec350. The nearest free post for a gunner who holds and suppresses, on the network of the node where he stands.
void td_suppression_spot(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    if (!result) return;
    put_object(result, nullptr);
    auto& w = *vm.world;
    auto* pawn = w.get_object(self, "Pawn");
    if (!pawn) return;
    if (!w.get_object(pawn, "Anchor")) w.event(self, "SetBestAnchor");
    auto* anchor = w.get_object(pawn, "Anchor");
    if (!anchor) return;
    const int mask = int_field(self, "PathNetworkMask"), network = int_field(anchor, "NetworkID") & mask;
    auto* limits = w.get_object(self, "PathLimits");
    const auto* kind = w.linker().find_class("TdGame.TdSuppressionSpot");
    const auto from = w.get_vec(pawn, "Location");
    Object* best = nullptr;
    float nearest = 0.f;
    for (auto* p = w.get_object(w.world_info(), "NavigationPointList"); p; p = w.get_object(p, "nextNavigationPoint")) {
        if (!kind || !p->is_a(kind) || (int_field(p, "NetworkID") & mask) != network || w.get_bool(p, "Occupied")) continue;
        const auto at = w.get_vec(p, "Location");
        if (limits && !me_inside_path_limits(w, limits, at)) continue;
        const float d2 = distance_sq(at, from);
        if (best && !(d2 < nearest)) continue;
        best = p;
        nearest = d2;
    }
    put_object(result, best);
}

Object* advance_point(World& w, Object* self, int network, float far, float near,
                      Class* required, bool visible) {
    auto* pawn = w.get_object(self, "Pawn");
    auto* manager = w.get_object(self, "AIManager");
    if (!pawn || !manager || !w.get_object(self, "Team")) return nullptr;
    auto* anchor = w.get_object(manager, "PlayerNavigationPoint");
    if (!anchor) return nullptr;
    const auto last_seen = w.get_vec(manager, "LastSeenLocation");
    const int mask = int_field(self, "PathNetworkMask");
    network &= mask;
    const bool same_network = (int_field(anchor, "NetworkID") & mask) == network;
    auto* limits = w.get_object(self, "PathLimits");
    Object* best = nullptr;
    float nearest = 0.f;
    auto consider = [&](Object* node) {
        if (!node || !w.is_live(node) || ((visible || required) && node->cls != required) ||
            (int_field(node, "NetworkID") & mask) != network ||
            w.get_object(node, "AnchoredPawn") || int_field(node, "UsageCount") ||
            !node_allows(w, node, pawn) || apt::is_a(node, "CoverSlotMarker")) return;
        const auto pos = w.get_vec(node, "Location");
        if (limits && !me_inside_path_limits(w, limits, pos)) return;
        const float distance = std::sqrt(distance_sq(pos, last_seen));
        // 011EC664 / 011EC9E8. Store the first usable point as fallback.
        // On the player's network the range gates apply to replacements.
        if (best && (!(distance < nearest) ||
                     (same_network && !(distance > near && distance < far &&
                                        std::fabs(pos.z - last_seen.z) < 100.f)))) return;
        best = node;
        nearest = distance;
    };
    if (visible) {
        const auto points = apt::property(anchor, "CanSeeMePoints");
        const int n = points.array().num;
        for (int i = 0; i < n; ++i) consider(points.element(i).object());
    } else {
        for (auto* p = w.get_object(w.world_info(), "NavigationPointList"); p;
             p = w.get_object(p, "nextNavigationPoint")) consider(p);
    }
    return best;
}

void td_select_advance_point(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    const auto network = vm.get_int(f);
    float far = vm.get_float(f);
    if (!vm.last_parm_given()) far = 100000.f;
    const float near = vm.get_float(f);
    auto* filter = vm.get_object(f);
    bool visible = vm.get_bool(f);
    if (!vm.last_parm_given()) visible = true;
    vm.finish(f);
    auto* required = filter && filter->kind == ObjKind::Class ? static_cast<Class*>(filter) : nullptr;
    if (result) put_object(result, advance_point(*vm.world, self, network, far, near, required, visible));
}

// TdWeapon::GetMin/MaxKeepFiringTime (0120C830 / 0120C860).
template<bool maximum>
void td_keep_firing_time(Vm& vm, Frame& f, Object* weapon, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* owner = w.get_object(weapon, "Owner");
    const bool chase = apt::is_a(owner, "TdBotPawn") && w.get_bool(owner, "bChaseAI");
    const char* field = maximum ? (chase ? "MaxKeepFiringTime_CHASE" : "MaxKeepFiringTime")
                                : (chase ? "MinKeepFiringTime_CHASE" : "MinKeepFiringTime");
    const float value = w.get_float(weapon, field);
    if (result) std::memcpy(result, &value, sizeof value);
}

// The end of a look: two of the four corners of a body. The PC leaves out the nearest and the furthest, but it
// measures them from the origin of the level and not from the eyes.
template <class Clear> bool sees_a_corner(Vec3 pos, float r, Clear clear) {
    const Vec3 corners[] = {{pos.x-r,pos.y+r,pos.z}, {pos.x+r,pos.y+r,pos.z}, {pos.x-r,pos.y-r,pos.z}, {pos.x+r,pos.y-r,pos.z}};
    const auto off = [](Vec3 v) { return v.z*v.z + v.y*v.y + v.x*v.x; };
    int near = 0, far = 0;
    for (int i = 1; i < 4; ++i) {
        if (off(corners[i]) > off(corners[far])) far = i;
        else if (off(corners[i]) < off(corners[near])) near = i;
    }
    for (int i = 0; i < 4; ++i)
        if (i != near && i != far && clear(corners[i])) return true;
    return false;
}

// 011EBAA0. The first sighting uses the pawn's centre. Once the target is
// the enemy, test the manager's tracked viewpoint plus the look-at offset.
bool can_see_player(World& w, Object* bot, Object* manager, Object* player, Vec3 from) {
    const auto pos = w.get_vec(player, "Location");
    auto clear = [&](Vec3 to) {
        SweepHit hit;
        return !me_trace::world_ray(bot, from, to, 0xa2286, hit, player);
    };
    if (player == w.get_object(bot, "Enemy")) {
        auto target = w.get_vec(manager, "PlayerViewpointLocation");
        target.z += w.get_float(bot, "PlayerLookAtOffsetZ");
        if (clear(target)) return true;
        if (distance_sq(from, pos) > 400.f) return false;
    } else {
        if (clear(pos)) return true;
        const float d2 = distance_sq(from, pos);
        if (d2 > 2000.f * 2000.f) return false;
        Vec3 top = pos;
        top.z += actor_shape(w, player).half_extent.z;
        if (clear(top)) return true;
        if (d2 > .04f / .00015f) return false;
    }

    return sees_a_corner(pos, .2f, clear);  // only at very close range
}

struct FireReads {
    explicit FireReads(Class* cls) : type(cls) {}
    Class* type;
    bound::Flag enemy_visible{type, "EnemyVisible"};
    bound::Flag fire_weapon{type, "FireWeapon"};
    bound::Byte wanted_focus{type, "WantedFocus"};
    bound::Flag is_in_cover{type, "IsInCover"};
    bound::Vector last_actually_seen_location{type, "LastActuallySeenLocation"};
    bound::Scalar enemy_not_visible_time_stamp{type, "EnemyNotVisibleTimeStamp"};
    bound::Link my_template{type, "myTemplate"};
    bound::Link my_pawn{type, "myPawn"};
    bound::Flag b_force_fire{type, "bForceFire"};
    bound::Scalar enemy_dot{type, "EnemyDot"};
    bound::Scalar enemy_distance{type, "EnemyDistance"};
    bound::Scalar keep_firing_time{type, "KeepFiringTime"};
    bound::Scalar checked_blocking_pawn_time_stamp{type, "CheckedBlockingPawnTimeStamp"};
    bound::Link ai_manager{type, "AIManager"};
    bound::Link blocking_pawn{type, "BlockingPawn"};
};

bool suppression(World& w, Object* bot, const FireReads* fields) {
    // 011E9F80. Keep the two open time bounds: normal keep-firing and
    // directed suppression are separate decisions.
    if (fields->enemy_visible(w, bot) || !fields->fire_weapon(w, bot) ||
        fields->wanted_focus(w, bot) != 2 || fields->is_in_cover(w, bot)) return false;
    const auto last = fields->last_actually_seen_location(w, bot);
    if (distance_sq(last, {}) == 0.f) return false;
    const float age = w.get_float(w.world_info(), "TimeSeconds") - fields->enemy_not_visible_time_stamp(w, bot);
    if (!(age > .6f && age < w.get_float(fields->my_template(w, bot), "SuppressionTime"))) return false;
    // On his way (MoveTo 501, MoveToward 503, 0 for one that an unload marked) he does it at a walk only.
    const auto* state = w.vm().current_state_frame(bot);
    const bool moving = state && state->latent && (!state->latent_id || state->latent_id == 501 || state->latent_id == 503);
    return !moving || w.get_byte(fields->my_pawn(w, bot), "CurrentWalkingState") == 2;
}

void td_suppression(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    if (!result) return;
    const auto fields = bound::bind<FireReads>(*vm.world, self, me_names_slow);
    put_bool(result, suppression(*vm.world, self, fields.get()));
}

// 01246E00 checks the two heights of each friendly pawn in manager order.
// The gap is measured perpendicular to the shot, not between pawn centres.
Object* blocking_pawn(World& w, Object* manager, Object* bot, bool crouch, bool update_dir) {
    auto* pawn = w.get_object(bot, "myPawn");
    if (!pawn) return nullptr;
    auto* weapon = w.get_object(pawn, "Weapon");
    const auto peers = apt::property(manager, "AIControllers");
    const int count = peers.array().num;
    if (count < 2 || !weapon) return nullptr;
    w.set_float(bot, "CheckedBlockingPawnTimeStamp", w.get_float(w.world_info(), "TimeSeconds"));
    const auto ray = w.get_vec(bot, "EnemyDir");
    const auto eye = w.get_vec(pawn, crouch ? "ViewPointLocation_Crouching" : "ViewPointLocation");
    const float range = std::min(w.get_float(weapon, "WeaponRange"), w.get_float(bot, "EnemyDistance"));
    const float margin = float(int_field(bot, "MaxDistFromLineToBlock"));
    for (int i = 0; i < count; ++i) {
        auto* other = peers.element(i).object();
        if (!other || other == bot || !w.get_object(other, "Pawn")) continue;
        auto* ally = w.get_object(other, "myPawn");
        if (!ally || int_field(ally, "Health") <= 0) continue;
        // He fires past a riot policeman at his side.
        if (apt::is_a(other, "TdAI_Riot") &&
            distance_sq(w.get_vec(ally, "Location"), w.get_vec(pawn, "Location")) < 200.f*200.f) continue;
        const auto head = w.get_vec(ally, "ViewPointLocation");
        Vec3 offset{head.x - eye.x, head.y - eye.y, head.z - eye.z};
        Vec3 height{};  // the last one that is in his way
        float gap = std::numeric_limits<float>::max();
        for (int j = 0; j < 2; ++j, offset.z -= 50.f) {
            const float d2 = distance_sq(offset, {});
            const float projection = offset.x*ray.x + offset.y*ray.y + offset.z*ray.z;
            if (d2 > range*range || projection <= 0.f || projection*projection < .09f*d2) continue;
            const Vec3 lateral{offset.x - projection*ray.x, offset.y - projection*ray.y,
                               offset.z - projection*ray.z};
            gap = std::min(gap, std::sqrt(distance_sq(lateral, {})));
            height = offset;
        }
        if (gap < margin + std::min(1.f, gap/3000.f)*w.get_float(bot, "CurrentAimDispersion")) {
            if (update_dir && !w.get_byte(bot, "LineOfFireMoveDir")) {
                const float side = -ray.y*height.x + ray.x*height.y + ray.z*height.z;
                w.set_byte(bot, "LineOfFireMoveDir", side >= 0.f ? 1 : 2);
            }
            return ally;
        }
    }
    if (update_dir) w.set_byte(bot, "LineOfFireMoveDir", 0);
    return nullptr;
}

void td_blocking_pawn(Vm& vm, Frame& f, Object* manager, uint8_t* result) {
    auto* bot = vm.get_object(f);
    const bool crouch = vm.get_bool(f);
    const bool update_dir = vm.get_bool(f);
    vm.finish(f);
    auto* blocking = blocking_pawn(*vm.world, manager, bot, crouch, update_dir);
    if (result) put_object(result, blocking);
}

// What the spread of the shots reads and writes each tick.
namespace spread {
namespace shot {
enum { Dispersion, Offset, Height, LeastDispersion, MostDispersion, LeastOffset, LeastHeight, MostHeight, GivenRate, RateFar,
       RateNear, RateMedium, Toward, Sideways, Away, Rate, Count };
FieldRows<Count> rows{{{{"BaseDispersion", PropKind::Float}, {"BaseOffset", PropKind::Float}, {"BaseYOffset", PropKind::Float},
    {"MinDispersion", PropKind::Float}, {"MaxDispersion", PropKind::Float}, {"MinOffset", PropKind::Float},
    {"MinYOffset", PropKind::Float}, {"MaxYOffset", PropKind::Float}, {"OverriddenImprovementRate", PropKind::Float},
    {"ImprovementRate_Far", PropKind::Float}, {"ImprovementRate_Near", PropKind::Float}, {"ImprovementRate_Medium", PropKind::Float},
    {"MoveTowardMultiplier", PropKind::Float}, {"MoveSidewaysMultiplier", PropKind::Float}, {"MoveAwayMultiplier", PropKind::Float},
    {"ImprovementRate", PropKind::Float}}}};
}
namespace brain {
enum { Enemy, MyEnemy, MyPawn, Template, Pawn, Sees, Suppression, Count };
FieldRows<Count> rows{{{{"Enemy", PropKind::Object}, {"myEnemy", PropKind::Object}, {"myPawn", PropKind::Object},
    {"myTemplate", PropKind::Object}, {"Pawn", PropKind::Object}, {"EnemyVisible", PropKind::Bool}, {"Suppression", PropKind::Float}}}};
}
FieldRows<1> guard_rows{{{{"FiringRange", PropKind::Byte}}}};
FieldRows<1> template_rows{{{{"HorizontalOffset_Max", PropKind::Struct}}}};
FieldRows<2> place_rows{{{{"Location", PropKind::Struct}, {"Velocity", PropKind::Struct}}}};
FieldRows<3> move_rows{{{{"Moves", PropKind::Array}, {"MovementState", PropKind::Byte}, {"AIAimOldMovementState", PropKind::Byte}}}};

uint8_t firing_range(World& w, Object* bot) {
    auto* pawn = FieldView(brain::rows, w, bot, guard_ticks_slow).link(brain::MyPawn);
    return FieldView(guard_rows, w, pawn, guard_ticks_slow).byte(0);
}

// The widest offset for a range, from the struct of the template. The places of its three numbers are found once.
bool widest(World& w, Object* settings, uint8_t range, float* value) {
    static const Property* known = nullptr;
    static uint64_t generation = 0;
    static int32_t at[3];  // near, medium, far
    const auto* row = template_rows.of(w, settings, guard_ticks_slow);
    if (!row) return false;
    if (known != row->prop || generation != class_generation()) {
        int i = 0;
        for (const char* name : {"Near", "Medium", "Far"}) {
            const auto* p = apt::find_property(prop_struct_type(row->prop), name);
            at[i++] = field_is(p, PropKind::Float) ? p->offset : -1;
        }
        known = row->prop;
        generation = class_generation();
    }
    const int32_t offset = at[range == 0 ? 0 : range == 2 ? 2 : 1];
    if (offset < 0) return false;
    std::memcpy(value, settings->props + row->offset + offset, sizeof *value);
    return true;
}
}  // namespace spread

// 012525C0. Range is the classification used to select the burst table.
float aim_max_offset(World& w, Object* aim) {
    auto* bot = aim->outer;
    const auto range = spread::firing_range(w, bot);
    auto* settings = FieldView(spread::brain::rows, w, bot, guard_ticks_slow).link(spread::brain::Template);
    float found;
    const bool kept = spread::widest(w, settings, range, &found);
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_FIELD_ROWS") != nullptr;
    if (kept && !check) return found;
#else
    if (kept) return found;
#endif
    const auto values = apt::property(settings, "HorizontalOffset_Max");
    const auto offset = values.field(range == 0 ? "Near" : range == 2 ? "Far" : "Medium");
    const float named = offset.as<float>(PropKind::Float);
    if (kept && std::memcmp(&named, &found, sizeof named)) throw std::logic_error("another widest offset of the shots");
    return named;
}

void td_max_offset(Vm& vm, Frame& f, Object* aim, uint8_t* result) {
    vm.finish(f);
    if (result) put_float(result, aim_max_offset(*vm.world, aim));
}

// 012BA8B0, 012BA8D0, 012BA900. The move that the target plays makes it
// harder to hit: a factor for as long as it lasts, a step when it begins.
float aim_penalty(World& w, Object* pawn, const char* field) {
    Object* move = nullptr;
    const auto* row = spread::move_rows.of(w, pawn, guard_ticks_slow);
    if (row && field_is(prop_inner(row[0].prop), PropKind::Object)) {
        const auto moves = row[0].read<ScriptArray>(pawn);
        const int state = row[1].read<uint8_t>(pawn);
        if (moves.data && state < moves.num) std::memcpy(&move, static_cast<const uint8_t*>(moves.data) + size_t(state) * sizeof(Object*), sizeof move);
#if ME_HOST_CHECKS
        static const bool check = std::getenv("ME_CHECK_FIELD_ROWS") != nullptr;
        if (check && move != apt::property(pawn, "Moves").element(state).object()) throw std::logic_error("another move of the enemy");
#endif
    } else {
        const auto moves = apt::property(pawn, "Moves");
        const int state = w.get_byte(pawn, "MovementState");
        move = state < moves.array().num ? moves.element(state).object() : nullptr;
    }
    return move ? w.get_float(move, field) : 0.f;
}

float aim_one_shot_penalty(World& w, Object* pawn) {
    const FieldView moves(spread::move_rows, w, pawn, guard_ticks_slow);
    if (moves.byte(2) == moves.byte(1)) return 0.f;
    return aim_penalty(w, pawn, "AiAimOneShotPenalty");
}

void td_aim_penalty(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    if (result) put_float(result, aim_penalty(*vm.world, pawn, "AiAimPenalty"));
}

void td_aim_one_shot_penalty(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    if (result) put_float(result, aim_one_shot_penalty(*vm.world, pawn));
}

void td_aim_one_shot_penalty_sniper(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    if (result) put_float(result, aim_penalty(*vm.world, pawn, "AiAimOneShotPenalty"));
}

// 01252610, units per second. A target slower than 200 counts as one that
// comes closer. A rate given by Kismet replaces all of it.
float aim_improvement_rate(World& w, Object* aim) {
    namespace ss = spread::shot;
    namespace sb = spread::brain;
    const FieldView shot(ss::rows, w, aim, guard_ticks_slow);
    if (const float given = shot.number(ss::GivenRate); given != 0.f) return given;
    auto* bot = aim->outer;
    const FieldView brain(sb::rows, w, bot, guard_ticks_slow);
    auto* enemy = brain.link(sb::Enemy);
    const auto range = spread::firing_range(w, bot);
    float rate = shot.number(range == 2 ? ss::RateFar : range == 0 ? ss::RateNear : ss::RateMedium);
    int factor = ss::Toward;
    const Vec3 v = FieldView(spread::place_rows, w, enemy, guard_ticks_slow).place(1);
    if (const float speed = std::sqrt(v.x*v.x + v.y*v.y); speed > 200.f) {
        const Vec3 from = FieldView(spread::place_rows, w, enemy, guard_ticks_slow).place(0);
        const Vec3 to = FieldView(spread::place_rows, w, brain.link(sb::Pawn), guard_ticks_slow).place(0);
        const float x = to.x - from.x, y = to.y - from.y, flat = std::sqrt(x*x + y*y);
        const float dot = flat > 1.e-4f ? (x*v.x + y*v.y) / (flat*speed) : 0.f;
        if (std::fabs(dot) < .7f) factor = ss::Sideways;
        else if (dot < 0.f) factor = ss::Away;
    }
    rate *= shot.number(factor);
    if (rate > 0.f) rate *= aim_penalty(w, brain.link(sb::MyEnemy), "AiAimPenalty");
    shot.set(ss::Rate, rate);
    return rate;
}

// 012537F0. A burst starts wide of the target and closes in on it while the
// policeman sees it. TdAimBot.ShouldMiss drops every bullet until BaseOffset
// is below the threshold of the template, so without this none ever hurts.
void update_aim_dispersion(World& w, Object* aim, float dt) {
    namespace ss = spread::shot;
    namespace sb = spread::brain;
    const FieldView shot(ss::rows, w, aim, guard_ticks_slow);
    const FieldView brain(sb::rows, w, aim->outer, guard_ticks_slow);
    float dispersion = shot.number(ss::Dispersion), offset = shot.number(ss::Offset), height = shot.number(ss::Height);
    if (brain.link(sb::Enemy)) {
        float change = aim_one_shot_penalty(w, brain.link(sb::MyEnemy));
        dispersion += change;
        offset += change;
        height += change;
        if (brain.flag(sb::Sees) && !(brain.number(sb::Suppression) < 0.f)) {
            change = aim_improvement_rate(w, aim) * dt;
            dispersion -= change;
            offset -= change;
            height -= change;
        }
    }
    const auto within = [](float v, float least, float most) { return std::min(std::max(v, least), most); };
    shot.set(ss::Dispersion, within(dispersion, shot.number(ss::LeastDispersion), shot.number(ss::MostDispersion)));
    shot.set(ss::Offset, within(offset, shot.number(ss::LeastOffset), aim_max_offset(w, aim)));
    shot.set(ss::Height, within(height, shot.number(ss::LeastHeight), shot.number(ss::MostHeight)));
}

void td_aim_base_tick(Vm& vm, Frame& f, Object*, uint8_t*) {   // 01252030
    vm.get_float(f);
    vm.finish(f);
}

void td_aim_tick(Vm& vm, Frame& f, Object* aim, uint8_t*) {   // 01252040
    const float dt = vm.get_float(f);
    vm.finish(f);
    update_aim_dispersion(*vm.world, aim, dt);
}

void td_aim_base_rate(Vm& vm, Frame& f, Object*, uint8_t* result) {   // 01252060
    vm.finish(f);
    if (result) put_float(result, 0.f);
}

void td_aim_rate(Vm& vm, Frame& f, Object* aim, uint8_t* result) {
    vm.finish(f);
    const float rate = aim_improvement_rate(*vm.world, aim);
    if (result) put_float(result, rate);
}

// A sniper does not spread his bullets: a point follows the enemy and his rifle and his laser look at it. The point
// moves by one of three rules (AimbotState). 0: on the enemy, and closer to the middle as he calibrates. 1: he does not
// see him and searches around the last place. 2: he has found him and comes back to him.
enum : uint8_t { kSniperOnTarget, kSniperBlind, kSniperHomingIn };

Vec3 vector_answer(World& w, Object* self, const char* name, const char* bone = nullptr) {
    Vec3 out{};
    w.event_parms(self, name, [&](Function* fn, uint8_t* args) {
        if (!bone) return;
        const Name joint = names().make(bone);
        std::memcpy(args + fn->find_prop(names().make("BoneName"))->offset, &joint, sizeof joint);
    }, [&](Function* fn, const uint8_t* args) { std::memcpy(&out, args + fn->return_prop->offset, sizeof out); });
    return out;
}

Vec3 forward_of(Rot3 turn) {
    float out[3];
    rot_to_vector(turn.pitch, turn.yaw, out);
    return {out[0], out[1], out[2]};
}

Rot3 heading_of(Vec3 v) {
    const float in[3]{v.x, v.y, v.z};
    int32_t out[3];
    vector_to_rot(in, out);
    return {out[0], out[1], out[2]};
}

double length(Vec3 v) {
    return std::sqrt(double(v.x)*v.x + double(v.y)*v.y + double(v.z)*v.z);
}

bool sniper_is_far(World& w, Object* aim) {
    return w.get_float(aim->outer, "EnemyDistance") - 100.f > w.get_float(aim, "DistanceToLaserPoint");
}

// 0x01253170
Vec3 sniper_target(World& w, Object* aim, Object* enemy) {
    auto* bot = aim->outer;
    if (auto* area = w.get_object(bot, "AlternativeTargetArea")) {
        auto* target = w.get_object(bot, "AlternativeTarget");
        const auto at = w.get_vec(target ? target : area, "Location"), by = w.get_vec(area, "OffsetFromTargetActorsPivot");
        return {at.x + by.x, at.y + by.y, at.z + by.z};
    }
    if (!enemy) return {};
    auto at = vector_answer(w, w.get_object(enemy, "Mesh3p"), "GetBoneLocation", "Neck");
    at.z -= 25.f;
    return at;
}

// 0x01252070
void reset_sniper_aim(World& w, Object* aim) {
    if (w.get_float(aim, "OverriddenImprovementRate") > 0.f) return;
    w.set_bool(aim, "bPullTrigger", false);
    w.set_float(aim, "HeadShotAdjustment", 0.f);
    w.set_float(aim, "CalibrateTime", 0.f);
}

// 0x01252980. A sniper who does not wait for a sure shot takes a chance five times a second.
void sniper_trigger(World& w, Object* aim, float dt) {
    auto* bot = aim->outer;
    const float since = dt + w.get_float(aim, "CheckPullTriggerTime");
    w.set_float(aim, "CheckPullTriggerTime", since);
    if (w.get_byte(aim, "AimbotState") != kSniperOnTarget) return w.set_bool(aim, "bPullTrigger", false);
    const float ready = w.get_float(aim, "CalibrateTime") / w.get_float(bot, "TimeToCalibrate");
    const float least = w.get_float(bot, "TriggerBotAccuracy");
    if (w.get_object(bot, "AlternativeTargetArea") || least == 1.f) return w.set_bool(aim, "bPullTrigger", ready >= 1.f);
    if (!(since > .2)) return;
    w.set_float(aim, "CheckPullTriggerTime", 0.f);
    const float chance = float(core_natives_crt_rand()) * (1.f / 32767.f);
    w.set_bool(aim, "bPullTrigger", (ready - least) / (1.f - least) >= chance);
}

// 0x01252aa0
void sniper_sweep(World& w, Object* aim, float dt) {
    const float target = w.get_float(aim, "RandomWalkTarget"), at = w.get_float(aim, "RandomWalkPosition");
    const double step = double(w.get_float(aim->outer, "RandomWalkSpeed")) * dt;
    if (step > std::fabs(double(target) - at))
        w.set_float(aim, "RandomWalkTarget", float(core_natives_crt_rand()) * (2.f / 32767.f) - 1.f);
    else w.set_float(aim, "RandomWalkPosition", target > at ? float(step) + at : at - float(step));
}

// 0x01252b50. Around the node that Kismet gives, else around the place where he saw the enemy last. That place runs
// ahead of the enemy and up, to 300 units.
void sniper_blind_point(World& w, Object* aim, float dt) {
    auto* bot = aim->outer;
    const auto muzzle = [&] { return vector_answer(w, bot, "GetWeaponStartTraceLocation"); };
    if (auto* node = w.get_object(bot, "WhenPlayerNotVisibleAimAtThisPoint")) {
        const auto from = muzzle(), at = w.get_vec(node, "Location");
        const Vec3 d{at.x - from.x, at.y - from.y, at.z - from.z};
        const auto dir = me_normal(d, (d.z*d.z + d.y*d.y) + d.x*d.x);
        const float p = w.get_float(aim, "RandomWalkPosition");
        return w.set_vec(aim, "BlindPos", {at.x - dir.y*p*250.f, at.y - -dir.x*p*250.f, at.z - p*p*2.f*p*250.f});
    }
    auto by = w.get_vec(aim, "BlindPosAdjustment");
    if (auto* enemy = w.get_object(bot, "Enemy"); enemy && sniper_is_far(w, aim)) {
        const auto ahead = forward_of(w.get_rot(enemy, "Rotation"));
        by.z = dt*300.f + by.z;
        by = {by.x + ahead.x*dt*600.f, by.y + ahead.y*dt*600.f, by.z + ahead.z*dt*600.f};
        if (length(by) > 300.) {
            const auto dir = me_normal(by, (by.y*by.y + by.z*by.z) + by.x*by.x);
            by = {dir.x*300.f, dir.y*300.f, dir.z*300.f};
        } else w.set_float(aim, "RandomWalkTarget", -w.get_float(aim, "RandomWalkTarget"));
        w.set_vec(aim, "BlindPosAdjustment", by);
    }
    const auto from = muzzle(), base = w.get_vec(aim, "BlindPosBase");
    const Vec3 d{base.x - from.x, base.y - from.y, 0.f};
    const auto dir = me_normal(d, d.y*d.y + d.x*d.x);
    const float p = w.get_float(aim, "RandomWalkPosition");
    w.set_vec(aim, "BlindPos", {(base.x + by.x) - dir.y*250.f*p, (base.y + by.y) - -dir.x*250.f*p, (base.z + by.z) - p*0.f});
}

void sniper_goes_blind(World& w, Object* aim) {
    w.set_byte(aim, "AimbotState", kSniperBlind);
    w.set_float(aim, "RandomWalkTarget", 0.f);
    w.set_float(aim, "RandomWalkPosition", 0.f);
    w.set_vec(aim, "BlindPosBase", w.get_vec(aim->outer, "LastActuallySeenLocation"));
    w.set_vec(aim, "BlindPosAdjustment", {});
}

Vec3 step_towards(Vec3 at, Vec3 to, float dt, float speed) {
    const Vec3 d{to.x - at.x, to.y - at.y, to.z - at.z};
    const auto dir = me_normal(d, (d.x*d.x + d.z*d.z) + d.y*d.y);
    return {at.x + dir.x*dt*speed, at.y + dir.y*dt*speed, at.z + dir.z*dt*speed};
}

// The part of the tick for a sniper who sees his target. `rate` is his time to calibrate.
void sniper_holds_target(World& w, Object* aim, Object* enemy, float dt, float rate) {
    auto* bot = aim->outer;
    auto to = sniper_target(w, aim, enemy);
    to.z += w.get_float(aim, "HeadShotAdjustment");
    // The point goes round the target to the front of it, 1.4 times the angle in a second.
    const auto at = w.get_vec(aim, "CurrentAimPoint");
    const auto from = heading_of({at.x - to.x, at.y - to.y, at.z - to.z}), front = w.get_rot(enemy, "Rotation");
    const float turn = dt * 1.4f;
    const auto part = [&](int32_t a, int32_t b) {
        return int32_t(uint32_t(b) + uint32_t(int32_t(float(int16_t(uint32_t(a) - uint32_t(b))) * turn)));
    };
    const auto dir = forward_of({part(front.pitch, from.pitch), part(front.yaw, from.yaw), 0});
    const float full = w.get_float(bot, "TimeToCalibrate");
    float left = 1.f - w.get_float(aim, "CalibrateTime") / full;
    left = left < 0.f ? 0.f : 1.f < left ? 1.f : left;
    const float away = float(double(left) * left * w.get_float(bot, "AimOffset"));
    w.set_vec(aim, "CurrentAimPoint", {dir.x*away + to.x, dir.y*away + to.y, dir.z*away + to.z});
    if (.15f > left && sniper_is_far(w, aim))
        w.set_float(aim, "HeadShotAdjustment", std::min(dt*100.f + w.get_float(aim, "HeadShotAdjustment"), 30.f));
    float time = w.get_float(aim, "CalibrateTime");
    if (!w.get_object(bot, "AlternativeTargetArea") && aim_penalty(w, enemy, "AiAimOneShotPenalty") > 0.f) {
        if (time >= full) time = 0.f;
    } else time = float(double(aim_penalty(w, enemy, "AiAimPenalty")) * rate + time);
    w.set_float(aim, "CalibrateTime", std::min(time, full));
}

// 0x012539a0
void tick_sniper_aim(World& w, Object* aim, float dt) {
    auto* bot = aim->outer;
    auto* enemy = w.get_object(bot, "Enemy");
    auto* area = w.get_object(bot, "AlternativeTargetArea");
    const float given = w.get_float(aim, "OverriddenImprovementRate");
    float rate = given > 0.f ? given * dt : dt;
    if (area) rate /= w.get_float(bot, "TimeToCalibrateOnObjectFactor");
    if (!area && !enemy) w.set_byte(aim, "AimbotState", kSniperBlind);
    sniper_trigger(w, aim, dt);
    const bool seen = w.get_bool(bot, "EnemyVisible");
    const float unseen = seen ? 0.f : w.get_float(aim, "EnemyInvisibleTime") + dt;
    w.set_float(aim, "EnemyInvisibleTime", unseen);
    switch (w.get_byte(aim, "AimbotState")) {
    case kSniperOnTarget:
        if (unseen > w.get_float(bot, "LoseTargetTime") && !area) {
            sniper_goes_blind(w, aim);
            return reset_sniper_aim(w, aim);
        }
        // The PC reads the enemy without asking, also when he aims at an area.
        if (enemy) sniper_holds_target(w, aim, enemy, dt, rate);
        break;
    case kSniperBlind: {
        if (seen) w.set_byte(aim, "AimbotState", kSniperHomingIn);
        sniper_sweep(w, aim, dt);
        sniper_blind_point(w, aim, dt);
        const auto at = w.get_vec(aim, "CurrentAimPoint"), to = w.get_vec(aim, "BlindPos");
        const double x = double(to.x) - at.x, y = double(to.y) - at.y, z = double(to.z) - at.z;
        w.set_vec(aim, "CurrentAimPoint", std::sqrt(x*x + y*y + z*z) > 10. ? step_towards(at, to, dt, 160.f) : to);
        break;
    }
    case kSniperHomingIn: {
        if (!seen) sniper_goes_blind(w, aim);
        const auto to = sniper_target(w, aim, enemy);
        auto at = step_towards(w.get_vec(aim, "CurrentAimPoint"), to, dt, w.get_float(bot, "HomingInOnTargetSpeed"));
        const double x = double(to.x) - at.x, y = double(to.y) - at.y, z = double(to.z) - at.z;
        const double off = std::sqrt(x*x + y*y + z*z);
        if (double(w.get_float(bot, "AimOffset")) >= off) w.set_byte(aim, "AimbotState", kSniperOnTarget);
        else if (float(off) > 4000.f) {
            // Too far to come back in time: he starts again in front of the target.
            auto* target = area ? area : enemy;
            const auto dir = forward_of(target ? w.get_rot(target, "Rotation") : Rot3{});
            const auto place = target ? w.get_vec(target, "Location") : Vec3{};
            at = {dir.x*4000.f + place.x, place.y + dir.y*4000.f, place.z + dir.z*4000.f};
        }
        w.set_vec(aim, "CurrentAimPoint", at);
        break;
    }
    default: break;
    }
    const auto at = w.get_vec(aim, "CurrentAimPoint"), from = vector_answer(w, bot, "GetWeaponStartTraceLocation");
    w.set_rot(aim, "CurrentRot", heading_of({at.x - from.x, at.y - from.y, at.z - from.z}));
}

void td_sniper_tick(Vm& vm, Frame& f, Object* aim, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    tick_sniper_aim(*vm.world, aim, dt);
}

void td_sniper_reset(Vm& vm, Frame& f, Object* aim, uint8_t*) {
    vm.finish(f);
    reset_sniper_aim(*vm.world, aim);
}

void td_sniper_target(Vm& vm, Frame& f, Object* aim, uint8_t* result) {
    auto* enemy = vm.get_object(f);
    vm.finish(f);
    const auto at = sniper_target(*vm.world, aim, enemy);
    if (result) std::memcpy(result, &at, sizeof at);
}

void td_sniper_blind_point(Vm& vm, Frame& f, Object* aim, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    sniper_blind_point(*vm.world, aim, dt);
}

// 01232FE0 uses the closest point on the bullet segment. The first 100
// and last 50 units never play a flyby. Cooldown belongs to the listener.
void td_proximity_shots(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    vm.finish(f);
    auto& w = *vm.world;
    auto* bot = w.get_object(pawn, "myController");
    if (!bot || !w.get_object(bot, "Enemy") ||
        !w.get_bool(w.get_object(pawn, "MyWeapon"), "bPlayFlyBys")) return;
    auto* player = w.get_object(bot, "Player");
    auto* manager = w.get_object(bot, "AIManager");
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    if (!player || !manager || w.get_float(player, "LastFlybyStamp") > now) return;
    const auto eye = w.get_vec(manager, "PlayerViewpointLocation");
    const float len = std::sqrt(distance_sq(start, end));
    if (len < 150.f) return;
    const Vec3 dir{(end.x-start.x)/len, (end.y-start.y)/len, (end.z-start.z)/len};
    const float along = (eye.x-start.x)*dir.x + (eye.y-start.y)*dir.y + (eye.z-start.z)*dir.z;
    if (along < 100.f || along > len - 50.f) return;
    const Vec3 closest{start.x+along*dir.x, start.y+along*dir.y, start.z+along*dir.z};
    if (distance_sq(w.get_vec(player, "Location"), closest) >= 300.f * 300.f) return;
    const float delay = float(core_natives_random_draw() >> 8) * (1.5f / 16777216.f);
    w.set_float(player, "LastFlybyStamp", now + delay);
    if (auto* cue = w.get_object(pawn, "bulletFlyby"))
        if (auto* audio = audio_instance(vm))
            audio->actor_play_sound(pawn, cue, &closest, true, nullptr);
}

}  // namespace

bool me_bot_ticks(World& w, Object* bot) {
    auto* pawn = w.get_object(bot, "Pawn");
    return pawn && int_field(pawn, "Health") > 0;
}

bool me_hears_noise(World& w, Object* controller, Object* listener, Vec3 noise, float loudness,
                    const std::function<bool(Vec3)>& clear) {
    const bool policeman = controller->is_a(w.linker().find_class("TdGame.TdAIController"));
    if ((policeman && w.get_object(controller, "Enemy")) || w.get_bool(controller, "bUsePlayerHearing")) return false;
    const Vec3 at = w.get_vec(listener, "Location");
    const float x = at.x - noise.x, y = at.y - noise.y, z = at.z - noise.z, away = z*z + y*y + x*x;
    const float threshold = w.get_float(listener, "HearingThreshold");
    float heard = threshold * threshold * loudness;
    if (!policeman) heard *= std::max(0.f, 1.f + w.get_float(listener, "Alertness"));
    if (away > heard) return false;
    return !w.get_bool(listener, "bLOSHearing") || (w.get_bool(listener, "bMuffledHearing") && heard > 4.f * away) ||
           clear({at.x, at.y, at.z + w.get_float(listener, "BaseEyeHeight")});
}

void me_check_bot_fire(World& w, Object* bot) {
    const auto fields = bound::bind<FireReads>(w, bot, me_names_slow);
    // 011EA200 uses the previous visibility and tracking data. Let the
    // pawn's scripted CheckFire decide when an actual burst can begin.
    auto* pawn = fields->my_pawn(w, bot);
    auto* tmpl = fields->my_template(w, bot);
    if (!pawn) return;
    // 0x011eaf50: a sniper whose aim has settled on something that explodes shoots at it, whatever he sees.
    if (apt::is_a(bot, "TdAI_Sniper") && w.get_object(bot, "AlternativeTargetArea")) {
        auto* aim = w.get_object(bot, "AimBot");
        if (aim && aim == w.get_object(bot, "SniperAimBot") && w.get_float(aim, "CalibrateTime") >= w.get_float(bot, "TimeToCalibrate")) {
            if (!w.get_bool(pawn, "bWantsToFire")) w.event(pawn, "FireWhenReady");
            return;
        }
    }
    if (!tmpl) return;
    bool ok = fields->b_force_fire(w, bot);
    bool can = ok;
    if (ok) {
        w.set_object(bot, "BlockingPawn", nullptr);
    } else {
        const float now = w.get_float(w.world_info(), "TimeSeconds");
        const bool suppress = w.get_bool(tmpl, "CanUseSuppressionFire") && suppression(w, bot, fields.get());
        float dot = fields->enemy_dot(w, bot);
        if (suppress) {
            const auto from = w.get_vec(pawn, "Location");
            const auto to = fields->last_actually_seen_location(w, bot);
            const auto rot = w.get_rot(pawn, "Rotation");
            float forward[3];
            rot_to_vector(rot.pitch, rot.yaw, forward);
            const float x = to.x - from.x, y = to.y - from.y, d2 = x*x + y*y;  // 011EA2B8: flat
            dot = d2 >= 1.e-8f ? (x*forward[0] + y*forward[1]) / std::sqrt(d2) : 0.f;
        }
        const bool angle = fields->is_in_cover(w, bot) || dot > w.get_float(tmpl, "CosHalfAttackAngle");
        auto* weapon = w.get_object(pawn, "Weapon");
        const bool range = weapon && w.get_float(weapon, "WeaponRange") >= fields->enemy_distance(w, bot);
        bool line = fields->enemy_visible(w, bot) || suppress ||
                    fields->keep_firing_time(w, bot) + fields->enemy_not_visible_time_stamp(w, bot) > now;
        if (!line) {
            w.set_object(bot, "BlockingPawn", nullptr);
            w.set_bool(bot, "bFirstShot", true);  // the next burst starts wide again
        } else {
            if (now - fields->checked_blocking_pawn_time_stamp(w, bot) > .5f)
                w.set_object(bot, "BlockingPawn", blocking_pawn(w, fields->ai_manager(w, bot),
                                                               bot, me_bot_crouches(w, pawn), true));
            line = !fields->blocking_pawn(w, bot);
        }
        w.set_bool(bot, "bIsWithinAttackAngle", angle);
        w.set_bool(bot, "bIsWithinFiringDistance", range);
        w.set_bool(bot, "bHasLineOfFire", line);
        can = range && line;
        ok = can && angle && w.get_bool(pawn, "bCanFire");
    }
    w.set_bool(bot, "bCanFireFromHere", can);
    w.set_bool(bot, "bIsOkToFire", ok);
    bool fire = false;
    if (ok && fields->fire_weapon(w, bot))
        w.event_parms(bot, "AllowFire", {}, [&](Function* fn, const uint8_t* parms) {
            auto* p = fn->return_prop;
            fire = p && bool_get(p, parms + p->offset);
        });
    if (fire != w.get_bool(pawn, "bWantsToFire"))
        w.event(pawn, fire ? "FireWhenReady" : "CeaseFire");
}

void me_tick_bot_aim(World& w, Object* bot, float dt) {
    auto* aim = w.get_object(bot, "AimBot");
    if (!aim) return;
    // Which of the two rules an aim follows is a matter of its class.
    static struct Kind { const Class* cls; bool sniper, spreads; } known[4]{};
    static uint64_t generation = 0;
    if (generation != class_generation()) std::fill(std::begin(known), std::end(known), Kind{}), generation = class_generation();
    const auto kind_of = [&] { return Kind{aim->cls, apt::is_a(aim, "TdAimBotSniper"), apt::is_a(aim, "TdAimBot")}; };
    auto& kind = known[(reinterpret_cast<uintptr_t>(aim->cls) >> 6) & 3];
    if (guard_ticks_slow || kind.cls != aim->cls) kind = kind_of();
    if (kind.sniper) tick_sniper_aim(w, aim, dt);
    else if (kind.spreads) update_aim_dispersion(w, aim, dt);
}

namespace {
// The two lists of the manager that have one row for each guard.
struct GuardRows {
    ScriptArray* rows;
    int stride, link;  // `link`: where a row names the guard
    Object* at(int i) const {
        Object* o;
        std::memcpy(&o, static_cast<const uint8_t*>(rows->data) + i * stride + link, sizeof o);
        return o;
    }
    void remove(int i) const {
        auto* data = static_cast<uint8_t*>(rows->data);
        std::memmove(data + i * stride, data + (i + 1) * stride, size_t(rows->num - 1 - i) * size_t(stride));
        array_resize(*rows, rows->num - 1, stride);
    }
    void take(int i) const {
        auto* data = static_cast<uint8_t*>(rows->data);
        std::memcpy(data + i * stride, data + (rows->num - 1) * stride, size_t(stride));
        array_resize(*rows, rows->num - 1, stride);
    }
};

std::vector<GuardRows> guard_rows(World& w) {
    std::vector<GuardRows> out;
    size_t index = 0;
    auto* cls = w.linker().find_class("TdGame.TdAIManager");
    auto* manager = cls ? w.next_actor_of_class(cls, &index) : nullptr;
    if (!manager) return out;
    for (const char* name : {"AIControllers", "PathfindingData"}) {
        const auto* p = w.prop_of(manager, name);
        const auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
        if (!inner) return {};
        int link = 0;
        if (const auto* row = prop_struct_type(inner))
            for (const auto* q : row->all_props) if (names().str(q->name) == "C") link = q->offset;
        out.push_back({reinterpret_cast<ScriptArray*>(manager->props + p->offset), prop_element_stride(inner), link});
    }
    return out;
}
}  // namespace

void me_keep_guard_places(World& w, int count) {
    for (const auto& list : guard_rows(w)) {
        int empty = 0;
        for (int i = 0; i < list.rows->num; ++i) empty += !list.at(i);
        for (int i = list.rows->num; empty > count && i-- > 0;) if (!list.at(i)) list.remove(i), --empty;
        if (empty < count) array_resize(*list.rows, list.rows->num + count - empty, list.stride);
    }
}

void me_take_guard_place(World& w, Object* controller, int before) {
    for (const auto& list : guard_rows(w)) {
        if (!controller || !list.rows->num || list.at(list.rows->num - 1) != controller) continue;
        int skip = before;
        for (int i = 0; i + 1 < list.rows->num; ++i) {
            if (list.at(i) || skip-- > 0) continue;
            list.take(i);
            break;
        }
    }
}

bool me_bot_may_see(World& w, Object* bot, Object* target) {
    auto *pawn = w.get_object(bot, "Pawn"), *body = w.get_object(bot, "myPawn");
    if (!target || !pawn || !body) return false;
    if (target == w.get_object(bot, "Enemy")) return true;
    w.set_bool(bot, "bLOSflag", !w.get_bool(bot, "bLOSflag"));
    const auto eye = w.get_vec(body, "ViewPointLocation"), at = w.get_vec(target, "Location");
    const Vec3 way{at.x - eye.x, at.y - eye.y, at.z - eye.z};
    const float reach = w.get_float(pawn, "SightRadius");
    if (way.z*way.z + way.y*way.y + way.x*way.x > reach*reach) return false;
    const auto to = me_safe_normal(way);
    const auto turn = w.get_rot(pawn, "Rotation");
    float ahead[3];
    rot_to_vector(turn.pitch, turn.yaw, ahead);
    return ahead[2]*to.z + ahead[1]*to.y + to.x*ahead[0] >= w.get_float(pawn, "PeripheralVision");
}

namespace {
Vec3 unit(Vec3 v) {
    const float sq = v.x*v.x + v.y*v.y + v.z*v.z;
    if (sq < 1.e-8f) return {};
    const float s = 1.f / std::sqrt(sq);
    return {v.x * s, v.y * s, v.z * s};
}

// The three places the squad remembers and what it knows of them.
struct LastSeen {
    World& w;
    Object *manager, *enemy;

    Vec3 at(const char* name) const { return w.get_vec(manager, name); }
    bool is(const char* name) const { return w.get_bool(manager, name); }
    void set(const char* name, bool v) const { w.set_bool(manager, name, v); }

    // 012468D0. While she hangs, climbs or crosses something, her own place is no place to run to.
    bool on_her_way() const {
        switch (w.get_byte(enemy, "MovementState")) {
        case 3: case 6: case 7: case 8: case 9: case 10: case 13: case 14: case 21: case 22: case 28: case 29: case 30:
        case 31: case 37: case 47: case 49: case 50: case 51: case 52: case 73: case 81: return true;
        default: return false;
        }
    }
    void seen(Vec3 place) const {  // 01246AB0
        const Vec3 last = at("LastSeenLocation"), old = at("OldLastSeenLocation");
        if (distance_sq(old, last) > 10000.f) {
            w.set_vec(manager, "ReallyOldLastSeenLocation", old);
            w.set_vec(manager, "OldLastSeenLocation", last);
        }
        set("bLastSeenLocationHasBeenRestored", false);
        set("bPredictedLastSeenLocationHasBeenSet", false);
        set("bHaveTriedToPredict", false);
        w.set_vec(manager, "LastSeenLocation", place);
    }
    void restore(Vec3 place) const {  // 01246B80
        set("bLastSeenLocationHasBeenRestored", true);
        const Vec3 old = at("OldLastSeenLocation");
        w.set_vec(manager, "LastSeenLocation",
                  distance_sq(old, place) < 4900.f ? at("ReallyOldLastSeenLocation") : old);
    }
    // 012481F0. The end of the nearest move she is heading for, within 700.
    void predict() const {
        set("bHaveTriedToPredict", true);
        const Vec3 from = w.get_vec(enemy, "Location"), v = w.get_vec(enemy, "Velocity");
        Vec3 heading = unit({v.x, v.y, 0.f});
        if (heading.x == 0.f && heading.y == 0.f) {
            const auto look = w.get_rot(enemy, "Rotation");
            float ahead[3];
            rot_to_vector(look.pitch, look.yaw, ahead);
            heading = {ahead[0], ahead[1], ahead[2]};
        }
        float best = 1.e8f;
        for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;
             node = w.get_object(node, "nextNavigationPoint")) {
            const Vec3 at = w.get_vec(node, "Location");
            const float away = distance_sq(from, at);
            if (!(best > away) || away > 1000.f * 1000.f || !apt::is_a(node, "TdMoveNode")) continue;
            const Vec3 half = actor_shape(w, node).half_extent;
            const auto out = [](float d, float size) { d = std::max(0.f, std::fabs(d) - size); return d * d; };
            if (out(from.x - at.x, half.x) + out(from.y - at.y, half.y) + out(from.z - at.z, half.z) > 700.f * 700.f)
                continue;
            auto* spec = path::reach_spec(node, w.get_object(node, "Destination"));
            if (!spec || !apt::is_a(spec, "TdMoveReachSpec")) continue;
            const Vec3 a = w.get_vec(w.get_object(spec, "Start"), "Location"), b = w.get_vec(path::endpoint(spec), "Location");
            const Vec3 way = unit({b.x - a.x, b.y - a.y, 0.f});
            if (!(way.x * heading.x + way.y * heading.y > .8f)) continue;
            w.set_vec(manager, "LastSeenLocation", b);
            set("bPredictedLastSeenLocationHasBeenSet", true);
            best = away;
        }
    }
    void in_the_air() const {
        const Vec3 at = w.get_vec(enemy, "Location");
        if (w.get_vec(enemy, "Velocity").z == 0.f) return;
        SweepHit floor;
        if (me_trace::world_ray(enemy, at, {at.x, at.y, at.z - 350.f}, 0x2286, floor, nullptr))
            seen({floor.location.x, floor.location.y, floor.location.z + 80.f});
        else if (!is("bHaveTriedToPredict")) predict();
        else if (!is("bPredictedLastSeenLocationHasBeenSet") && !is("bLastSeenLocationHasBeenRestored")) restore(at);
    }
};
}  // namespace

// 01248940. Where the squad looks for her: once in a tick for all of them, and never a place in the air.
void me_set_last_seen(World& w, Object* manager, Object* enemy, Vec3 place) {
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    if (w.get_float(manager, "LSLTimeStamp") >= now) return;
    const LastSeen last{w, manager, enemy};
    if (!enemy) {
        w.set_vec(manager, "LastSeenHeadLocation", place);
        last.seen(place);
    } else {
        w.set_object(manager, "Enemy", enemy);
        if (last.on_her_way()) {
            if (!last.is("bHaveTriedToPredict")) last.predict();
        } else if (w.get_byte(enemy, "Physics") == 1) {
            last.seen(w.get_vec(enemy, "Location"));
        } else {
            last.in_the_air();
        }
        w.set_vec(manager, "LastSeenHeadLocation", w.get_vec(manager, "PlayerViewpointLocation"));
    }
    w.set_bool(manager, "CheckedLastSeenLocation", false);
    w.set_float(manager, "LSLTimeStamp", now);
}

void me_tick_bot_sight(World& w, Object* bot) {
    // TdAIController (011EAB60) and TdAIManager (012474B0). The script
    // advances the shared index once per tick, including after a recycle.
    auto* player = w.get_object(bot, "Player");
    auto* manager = w.get_object(bot, "AIManager");
    if (!player || !manager || !w.is_live(player) || w.get_byte(bot, "Role") != 3) return;
    auto* pawn = w.get_object(bot, "myPawn");
    if (!pawn || !w.is_live(pawn) || int_field(pawn, "Health") <= 0) return;
    const auto bots = apt::property(manager, "AIControllers");
    const int count = bots.array().num;
    if (count <= 0) return;
    int index = int_field(manager, "UpdateVisibilityIndex");
    if (index < 0 || index >= count) {
        index = count - 1;
        if (auto* p = w.prop_of(manager, "UpdateVisibilityIndex"); p && p->pk == PropKind::Int)
            std::memcpy(manager->props + p->offset, &index, sizeof index);
    }
    if (bots.element(index).object() != bot) return;
    if (can_see_player(w, bot, manager, player, w.get_vec(pawn, "ViewPointLocation"))) {
        const auto event = names().make("SeePlayer");
        if (w.vm().is_event_probed(bot, event))
            w.call_with_object(bot, event, player, "SeePlayer");
    } else if (w.get_object(bot, "Enemy") &&
               w.vm().is_event_probed(bot, names().make("EnemyNotVisible"))) {
        w.event(bot, "EnemyNotVisible");
    }
}

// AController::LineOfSightTo (00FA8A90). A policeman has his own (011EBAA0).
bool me_line_of_sight(World& w, Object* controller, Object* other, const Vec3* given) {
    if (!other) return false;
    if (apt::is_a(controller, "TdAIController")) {
        auto* body = w.get_object(controller, "myPawn");
        return body && can_see_player(w, controller, w.get_object(controller, "AIManager"), other,
                                      given ? *given : w.get_vec(body, "ViewPointLocation"));
    }
    auto eyes = [&](Object* pawn) {
        auto at = w.get_vec(pawn, "Location");
        at.z += w.get_float(pawn, "BaseEyeHeight");
        return at;
    };
    Vec3 from;
    if (given) from = *given;
    else {
        auto *pawn = w.get_object(controller, "Pawn"), *view = w.get_object(controller, "ViewTarget");
        if (!view) view = pawn ? pawn : controller;
        from = view == pawn ? eyes(pawn) : w.get_vec(view, "Location");
    }
    const auto clear = [&](Vec3 to) {
        SweepHit hit;
        return !me_trace::world_ray(controller, from, to, 0x22286, hit, other);
    };
    const auto pos = w.get_vec(other, "Location");
    if (clear(pos)) return true;
    const auto size = actor_bounding_cylinder(w, other);
    const float dz = pos.z - from.z, dy = pos.y - from.y, dx = pos.x - from.x;
    const float d2 = dz*dz + dy*dy + dx*dx;
    if (other == w.get_object(controller, "Enemy")) {
        if (clear(eyes(other))) return true;
        if (size.radius * size.radius / d2 < .0001f) return false;
    } else {
        const bool body = other->is_a(w.pawn_class());
        if (!body && !is_cylinder(w.get_object(other, "CollisionComponent"))) return false;
        if (d2 > 8000.f * 8000.f) return false;
        if (!(body && w.get_bool(controller, "bIsPlayer")) && d2 > 2000.f * 2000.f) return false;
        if (clear({pos.x, pos.y, pos.z + size.height})) return true;
        if (size.radius / d2 * size.radius < .00015f) return false;
    }
    return sees_a_corner(pos, size.radius, clear);
}

// AController::CanSeeByPoints (00FA52A0): within the sight of his pawn, inside its cone, and no wall in between.
bool me_can_see_by_points(World& w, Object* controller, Vec3 from, Vec3 to, Rot3 look) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!pawn) return false;
    const Vec3 way{to.x - from.x, to.y - from.y, to.z - from.z};
    const float sight = w.get_float(pawn, "SightRadius");
    if (way.z * way.z + way.y * way.y + way.x * way.x > sight * sight) return false;
    const auto line = me_safe_normal_zyx(way);
    float ahead[3];
    rot_to_vector(look.pitch, look.yaw, ahead);
    if (w.get_float(pawn, "PeripheralVision") > ahead[1] * line.y + ahead[0] * line.x + ahead[2] * line.z) return false;
    return !me_world_between(pawn, from, to, 0x22286);
}

void me_tick_pilot_sight(World& w, Object* bot) {
    // TdAI_HeliController (012300D0) looks on every tick. Its SeePlayer only stores the enemy and
    // nothing handles a lost one, so a look at the enemy it has cannot change anything.
    auto *player = w.get_object(bot, "Player"), *pawn = w.get_object(bot, "Pawn");
    if (!w.is_live(player) || !w.is_live(pawn) || player == w.get_object(bot, "Enemy")) return;
    const auto event = names().make("SeePlayer");
    if (me_line_of_sight(w, bot, player) && w.vm().is_event_probed(bot, event))
        w.call_with_object(bot, event, player, "SeePlayer");
}

namespace {

// ThrowGrenade(): latent (PC 0x011ae080 -> 0x011e7d30, poll 0x011e7d40 / 3056).
// The poll only asks GrenadeController.ThrowGrenadeTick, which turns the bot,
// plays the throw animation and returns true once it has ended.
void td_throw_grenade(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto& sf = vm.state_of(bot);
    sf.latent_id = 3056;
    sf.latent = [&w, bot](float) {
        bool done = false;
        const bool ran = w.event_parms(w.get_object(bot, "GrenadeController"), "ThrowGrenadeTick", {},
            [&](Function* fn, const uint8_t* parms) {
                if (auto* p = fn->return_prop) done = bool_get(p, parms + p->offset);
            });
        // Without a controller, or after a script error, the bot must not wait forever.
        return done || !ran;
    };
}

// StopLatentExecution() (00FA37A0): the state code resumes on the next tick.
void td_stop_latent(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    vm.finish(f);
    vm.state_of(bot).clear_latent();
    vm.world->set_float(bot, "LatentFloat", -1.f);
}

// UpdateBaseSpeed() (011acef0 -> 012103a0): the walk and run cycles of a bot
// play at the speeds of its own body. TdBotPawn.UpdateAnimationBaseSpeed calls
// it on every node once the AI template is in place.
void td_update_base_speed(Vm& vm, Frame& f, Object* node, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* owner = w.get_object(w.get_object(node, "SkelComponent"), "Owner");
    if (!owner || !apt::is_a(owner, "TdBotPawn") || !w.get_bool(node, "ScalePlayRateBySpeed")) return;
    const uint8_t type = w.get_byte(node, "AnimationType");
    if (type == 8) w.set_float(node, "BaseSpeed", w.get_float(owner, "AnimationWalkSpeed"));
    else if (type == 9) w.set_float(node, "BaseSpeed", w.get_float(owner, "AnimationRunSpeed"));
}

// ATdGrenadeTargetArea::IsPawnInArea 0124A0A0: inside this area or one of its
// trigger areas, when it is used as a trigger. A forced throw needs no visit.
bool in_grenade_area(World& w, Object* area, Object* pawn) {
    const auto at = w.get_vec(pawn, "Location");
    const auto inside = [&](Object* a) {
        if (!a || !w.get_bool(a, "bUsedAsTrigger")) return false;
        const auto c = w.get_vec(a, "Location");
        const double x = double(c.x) - at.x, y = double(c.y) - at.y;
        const float height = w.get_float(a, "Height");
        return std::sqrt(x*x + y*y) <= w.get_float(a, "Radius") && c.z - height < at.z && at.z < c.z + height;
    };
    if (inside(area)) return true;
    const auto triggers = apt::property(area, "TriggerAreas");
    for (int i = 0; i < triggers.array().num; ++i)
        if (inside(triggers.element(i).object())) return true;
    return w.get_bool(area, "bForceAIThrow");
}

// Controller.CanSee (00FA2EB0) of a policeman. TdMove_180TurnInAir asks him about his enemy.
void td_can_see(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    auto* target = vm.get_object(f);
    vm.finish(f);
    if (!result) return;
    auto& w = *vm.world;
    auto* manager = w.get_object(bot, "AIManager");
    put_bool(result, manager && me_bot_may_see(w, bot, target) &&
                     can_see_player(w, bot, manager, target, w.get_vec(w.get_object(bot, "myPawn"), "ViewPointLocation")));
}

void td_in_grenade_area(Vm& vm, Frame& f, Object* area, uint8_t* result) {
    auto* pawn = vm.get_object(f);
    vm.finish(f);
    if (result) put_bool(result, pawn && in_grenade_area(*vm.world, area, pawn));
}

// 01247C20: the first bot of the list that accepts throws for this area.
void ask_for_grenade(World& w, Object* manager, Object* area) {
    const auto with_area = [area](Function* fn, uint8_t* parms) {
        if (auto* p = fn->find_prop(names().make("TargetArea"))) std::memcpy(parms + p->offset, &area, sizeof area);
    };
    const auto ask = [&](Object* bot, const char* request) {
        bool yes = false;
        w.event_parms(bot, request, with_area, [&](Function* fn, const uint8_t* parms) {
            if (auto* p = fn->return_prop) yes = bool_get(p, parms + p->offset);
        });
        return yes;
    };
    const bool shot = apt::is_a(area, "TdExplosiveTargetArea");
    const auto bots = apt::property(manager, "AIControllers");
    for (int i = 0; i < bots.array().num; ++i) {
        auto* bot = bots.element(i).object();
        if (!bot) continue;
        if (shot) {
            if (!ask(bot, "ForceShootAt")) continue;
        } else if (apt::property(area, "GrenadeNodes").array().num <= 0) {
            w.event_parms(manager, "RemoveGrenadeArea", with_area);
            continue;
        } else {
            if (w.get_bool(area, "bForceAIThrow")) {
                // This one keeps its area, even with bOnlyUseOnce.
                ask(bot, "ForceGrenadeThrow");
                w.set_object(manager, "GrenadeThrowingBot", bot);
                return;
            }
            if (!ask(bot, "ThrowGrenadeRequest")) continue;
            w.set_object(manager, "GrenadeThrowingBot", bot);
        }
        if (w.get_bool(area, "bOnlyUseOnce")) w.event_parms(manager, "RemoveGrenadeArea", with_area);
        return;
    }
}

}  // namespace

// ATdAIManager::Tick 01248110, before the actor's own tick. Without it the bots
// keep the class default, 45000 a second, where their template says 60000.
void me_tick_ai_manager(World& w, Object* manager, float dt) {
    auto* player = w.get_object(manager, "Player");
    if (!player) return;
    if (!w.get_object(manager, "ActiveGrenade") && !w.get_object(manager, "GrenadeThrowingBot")) {
        const auto areas = apt::property(manager, "GrenadeTargetAreas");
        for (int i = 0; i < areas.array().num; ++i) {
            auto* area = areas.element(i).object();
            if (!area || !in_grenade_area(w, area, player)) continue;
            ask_for_grenade(w, manager, area);
            break;
        }
    }
    if (w.get_object(manager, "ActiveGrenade")) w.event(manager, "GrenadeTick");

    // 01247D50. A wall run, a springboard or a vault takes the bots near the
    // player by surprise: they turn at a tenth of their speed, then not at all,
    // and recover over five seconds.
    float unused = 0.f;
    float& delay = w.vm().me_state ? w.vm().me_state->bot_turn_delay : unused;
    const int move = w.get_byte(player, "MovementState");
    float speed = .1f;
    if (move == 4 || move == 5 || move == 7 || move == 8) {
        delay = 5.f;
    } else {
        delay = std::max(delay, 0.f);
        speed = 1.f - delay * .2f;
        delay -= dt;
    }
    const auto at = w.get_vec(player, "Location");
    const auto bots = apt::property(manager, "AIControllers");
    for (int i = 0; i < bots.array().num; ++i) {
        auto* bot = bots.element(i).object();
        auto* pawn = bot ? w.get_object(bot, "myPawn") : nullptr;
        if (!pawn) continue;
        const auto from = w.get_vec(pawn, "Location");
        const double x = double(from.x) - at.x, y = double(from.y) - at.y;  // 01247d50 keeps both on the x87
        const bool near = std::sqrt(x * x + y * y) < 400.;
        // The body of the event SetRotationReduction, which no class overrides.
        auto rate = w.get_rot(bot, "RotationRate");
        rate.yaw = int32_t(float(int_field(bot, "RotationSpeedCFG")) * (near ? speed : 1.f));
        w.set_rot(bot, "RotationRate", rate);
    }
}

void register_me_ai_natives(Vm& vm) {
    register_me_path_natives(vm);
    register_me_cover_natives(vm);
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"Engine.Controller.PointReachable", td_point_reachable},
        {"TdGame.TdAIController.PointReachableFrom", td_point_reachable_from},
        {"TdGame.TdAIController.PointsLeftInPath", td_points_left},
        {"TdGame.TdAI_Pursuit.HasSpawned", td_pursuit_has_spawned},
        {"Engine.Controller.CanSee", td_can_see},
        {"TdGame.TdGrenadeTargetArea.IsPawnInArea", td_in_grenade_area},
        {"Engine.Controller.StopLatentExecution", td_stop_latent},
        {"TdGame.TdAIManager.GetBlockingPawn", td_blocking_pawn},
        {"TdGame.TdAIManager.FindBestTaserSpot", td_taser_spot},
        {"TdGame.TdAimBotBase.GetMaxOffset", td_max_offset},
        {"TdGame.TdAimBotBase.Tick", td_aim_base_tick},
        {"TdGame.TdAimBotBase.GetImprovementRate", td_aim_base_rate},
        {"TdGame.TdAimBot.Tick", td_aim_tick},
        {"TdGame.TdAimBotSniper.Tick", td_sniper_tick},
        {"TdGame.TdAimBotSniper.ResetAiming", td_sniper_reset},
        {"TdGame.TdAimBotSniper.GetTargetPos", td_sniper_target},
        {"TdGame.TdAimBotSniper.UpdateBlindPos", td_sniper_blind_point},
        {"TdGame.TdAimBot.UpdateDispersion", td_aim_tick},
        {"TdGame.TdAimBot.GetImprovementRate", td_aim_rate},
        {"TdGame.TdPawn.GetAIAimingPenalty", td_aim_penalty},
        {"TdGame.TdPawn.GetAIAimingOneShotPenalty", td_aim_one_shot_penalty},
        {"TdGame.TdPawn.GetAIAimingOneShotPenaltySniper", td_aim_one_shot_penalty_sniper},
        {"TdGame.TdBotPawn.CheckForProximityShots", td_proximity_shots},
        {"TdGame.TdAnimNodeSequence.UpdateBaseSpeed", td_update_base_speed},
        {"TdGame.TdPathLimits.Contains", td_path_limits_contains},
        {"TdGame.TdAIController.ClosestFriend", td_closest_friend},
        {"TdGame.TdAIController.ThrowGrenade", td_throw_grenade},
        {"TdGame.TdAIController.OkToLaySuppressionFire", td_suppression},
        {"TdGame.TdAIController.FindGoodFiringPosition", td_firing_position},
        {"TdGame.TdAIController.FindSuppressionSpot", td_suppression_spot},
        {"TdGame.TdAIController.GetNavpointClosestToPoint", td_closest_navpoint},
        {"TdGame.TdAIController.SelectAdvancePoint", td_select_advance_point},
        {"TdGame.TdWeapon.GetMinKeepFiringTime", td_keep_firing_time<false>},
        {"TdGame.TdWeapon.GetMaxKeepFiringTime", td_keep_firing_time<true>},
    };
    for (const auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
}
}  // namespace amr
