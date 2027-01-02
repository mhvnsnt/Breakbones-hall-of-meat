#include "frame_timers.h"
#include "me_navigation.h"
#include "me_path_fields.h"

#include "actor_collision.h"
#include "crowd.h"
#include "departures.h"
#include "host_checks.h"
#include "linker.h"
#include "movement.h"
#include "me_trace.h"
#include "natives_engine.h"
#include "particle_life.h"
#include "particle_source.h"
#include "me_world.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <unordered_map>

namespace amr {
bool walk_contact_off = std::getenv("ME_WALK_CONTACT_OFF") != nullptr;
bool walk_twice_slow = std::getenv("ME_WALK_TWICE_SLOW") != nullptr;
uint64_t walk_sweeps_kept = 0;

namespace {
void enter_octree(World& w, NavOctree& tree);

// A package can omit an intra-level next reference where a streamed chain
// was stripped (Edge_p). The v536 ULevel footer preserves the first and last
// nodes even then. Its last array contains the cross-level actor references.
Object* level_list_start(Object* level, const std::vector<Object*>& starts,
                         const ObjectSet& nodes, int32_t* cover_start = nullptr) {
    auto& pkg = *level->package;
    if (level->export_index < 0 || size_t(level->export_index) >= pkg.exports().size()) return nullptr;
    const auto& ex = pkg.exports()[level->export_index];
    if (ex.serial_size < 20 || ex.serial_offset < 0) return nullptr;
    const size_t words = std::min(size_t(ex.serial_size / 4), 5 + pkg.exports().size());
    std::vector<uint8_t> footer(words * 4);
    if (!pkg.read_range(uint64_t(ex.serial_offset) + ex.serial_size - footer.size(),
                        footer.data(), footer.size())) return nullptr;
    for (size_t count = 0; count <= words - 5; ++count) {
        Reader r(footer.data() + (words - 5 - count) * 4, 20, false);
        const int32_t first = r.i32(), last = r.i32();
        const int32_t cover = r.i32();
        r.skip(4);  // the last cover link
        if (r.i32() != int32_t(count) || first <= 0 || last <= 0) continue;
        for (auto* start : starts) {
            if (start->export_index + 1 != first) continue;
            for (auto* end : nodes)
                if (end->export_index + 1 == last) {
                    if (cover_start) *cover_start = cover;
                    return start;
                }
        }
    }
    return nullptr;
}

// A path between two streamed parts of a level is cooked with an empty end
// and the identifier of the node it leads to. PC 00B844B0 fills these ends
// when a part arrives; 00EB5DC0 collects them, only on the marked nodes.
using Guid = std::array<uint32_t, 4>;
struct GuidHash {
    size_t operator()(const Guid& id) const { return id[0] ^ id[1] * 31u ^ id[2] * 131u ^ id[3] * 1031u; }
};

struct CrossingFields {
    explicit CrossingFields(Object* o)
        : type(o ? o->cls : nullptr), crosses(type, "bHasCrossLevelPaths"), next(type, "nextNavigationPoint"),
          links(apt::find_property(type, "PathList")), id(apt::find_property(type, "NavGuid")) {}

    Class* type;
    path::Field crosses, next;
    const Property *links, *id;
};

// Where a path keeps its other end and the identifier of it.
struct CrossingEnd {
    explicit CrossingEnd(Object* o) : type(o ? o->cls : nullptr) {
        ++me_crossings.searches;
        const auto* end = apt::find_property(type, "End");
        const auto* record = end ? prop_struct_type(end) : nullptr;
        const auto* link = apt::find_property(record, "Nav");
        const auto* key = apt::find_property(record, "Guid");
        if (!link || !key) return;
        nav = end->offset + link->offset;
        id = end->offset + key->offset;
    }
    Class* type;
    int32_t nav = -1, id = -1;
};

template<class Visit>
void each_node(World& w, Visit visit) {
    path::Rows<CrossingFields> rows(false);
    for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;) {
        const auto& row = rows(node);
        visit(node, row);
        node = row.next.link(w, node);
    }
}

// Visit the end of every path of the marked nodes that has an identifier.
template<class Visit>
void each_crossing(World& w, Visit visit) {
    path::Rows<CrossingEnd> ends(false);
    each_node(w, [&](Object* node, const CrossingFields& row) {
        if (!row.links || !node->props || !row.crosses.flag(w, node)) return;
        const apt::Value list{row.links, node->props + row.links->offset};
        for (int i = 0, n = list.array().num; i < n; ++i) {
            auto* spec = list.element(i).object();
            if (!spec || !spec->props) continue;
            if (unload_slow) ends = path::Rows<CrossingEnd>(false);
            const auto& end = ends(spec);
            ++me_crossings.paths;
            if (end.nav < 0) continue;
            Guid id;
            std::memcpy(id.data(), spec->props + end.id, sizeof id);
            if (id != Guid{}) visit(spec, spec->props + end.nav, id);
        }
    });
}

void link_crossings(World& w) {
    std::unordered_map<Guid, std::vector<std::pair<Object*, uint8_t*>>, GuidHash> open;
    each_crossing(w, [&](Object* spec, uint8_t* nav, const Guid& id) {
        Object* target;
        std::memcpy(&target, nav, sizeof target);
        if (!target) open[id].push_back({spec, nav});
    });
    if (open.empty()) return;
    each_node(w, [&](Object* node, const CrossingFields& row) {
        if (!row.id || !node->props) return;
        Guid id;
        std::memcpy(id.data(), node->props + row.id->offset, sizeof id);
        const auto found = open.find(id);
        if (found == open.end()) return;
        for (auto& [spec, nav] : found->second) {
            std::memcpy(nav, &node, sizeof node);
            note_reference(spec, node);
        }
        open.erase(found);
    });
}

// A level can contain several stripped chains. Keep the starts in actor
// order. Mark visited nodes by their insertion slot instead of allocating
// and erasing a hash node per point on the owner thread.
struct LevelChain {
    ObjectSet nodes, incoming;
    std::vector<Object*> starts;
    std::vector<uint8_t> visited;

    void add(World& w, Object* a, const char* next) {
        nodes.insert(a);
        if (auto* p = w.get_object(a, next)) incoming.insert(p);
    }
    void prepare(const std::vector<Object*>& actors) {
        if (nodes.empty()) return;
        for (auto* a : actors)
            if (nodes.count(a) && !incoming.count(a)) starts.push_back(a);
        visited.resize(nodes.size());
    }
    void append(World& w, Object* start, const char* next, Object*& tail) {
        if (visited[nodes.place(start)]) return;
        if (tail) w.set_object(tail, next, start);
        for (auto* p = start; p; p = w.get_object(p, next)) {
            const size_t slot = nodes.place(p);
            if (slot == nodes.size() || visited[slot]) break;
            visited[slot] = 1;
            tail = p;
        }
    }
};

// PC 00B82C80 prepends covers in cooked order, taking the footer head
// first and leaving the other starts in their original relative order.
void link_covers(World& w, LevelChain& covers, int32_t first) {
    if (covers.starts.empty()) return;
    auto* old = w.get_object(w.world_info(), "CoverList");
    Object *head = nullptr, *tail = nullptr;
    for (const bool footer : {true, false})
        for (auto* a : covers.starts)
            if (!footer || a->export_index + 1 == first) {
                if (!head) head = a;
                covers.append(w, a, "NextCoverLink", tail);
            }
    if (!tail) return;
    w.set_object(tail, "NextCoverLink", old);
    w.set_object(w.world_info(), "CoverList", head);
}

// 00B82D20: takes the removed objects out of a list of the world.
void unlink(World& w, const ObjectSet& removed, const char* list, const char* next_field) {
    auto* owner = w.world_info();
    const char* field = list;
    for (auto* p = w.get_object(owner, field); p;) {
        auto* next = w.get_object(p, next_field);
        if (removed.count(p)) {
            w.set_object(owner, field, next);
        } else {
            owner = p;
            field = next_field;
        }
        p = next;
    }
}

// 00FA4E70. A controller drops its anchor and its whole route when one of
// their nodes leaves, and its script goes on as if the move had ended.
void forget_nodes(World& w, Object* bot, const ObjectSet& removed) {
    auto gone = [&](Object* o) { return o && removed.count(o); };
    auto* pawn = w.get_object(bot, "Pawn");
    if (pawn && w.is_live(pawn)) {
        if (gone(w.get_object(pawn, "Anchor"))) me_set_bot_anchor(w, pawn, nullptr);
        if (gone(w.get_object(pawn, "LastAnchor"))) w.set_object(pawn, "LastAnchor", nullptr);
    }
    bool stop = false;
    if (const auto* p = apt::find_property(bot->cls, "RouteCache"); p && bot->props) {
        auto& route = *reinterpret_cast<ScriptArray*>(bot->props + p->offset);
        for (int i = 0; i < route.num && !stop; ++i) stop = gone(static_cast<Object**>(route.data)[i]);
        if (stop) array_resize(route, 0, sizeof(Object*));
    }
    if (gone(w.get_object(bot, "MoveTarget"))) {
        w.set_object(bot, "MoveTarget", nullptr);
        stop = true;
    }
    for (const char* field : {"CurrentPath", "NextRoutePath"})
        if (auto* spec = w.get_object(bot, field); gone(spec) || (spec && gone(w.get_object(spec, "Start"))))
            w.set_object(bot, field, nullptr);
    if (stop) const_cast<Vm&>(w.vm()).state_of(bot).clear_latent();
}
}  // namespace

CrossingCount me_crossings;

void me_link_navigation(World& w, Object* level, const std::vector<Object*>& actors) {
    if (!level || !level->package || !level->package->summary().is_me()) return;
    auto* nav = w.linker().find_class("Engine.NavigationPoint");
    if (!nav || !w.world_info()) return;
    auto* cover = w.linker().find_class("Engine.CoverLink");
    LevelChain points, covers;
    for (auto* a : actors) {
        if (!a || a->outer != level || !w.is_live(a)) continue;
        if (a->is_a(nav)) points.add(w, a, "nextNavigationPoint");
        if (cover && a->is_a(cover)) covers.add(w, a, "NextCoverLink");
    }
    points.prepare(actors);
    auto& starts = points.starts;
    if (starts.empty()) return;
    covers.prepare(actors);
    // Reading the native tail can require a synchronous card read. It
    // can affect the order only when at least one list has competing heads.
    int32_t first_cover = 0;
    if (starts.size() > 1 || covers.starts.size() > 1) {
        auto* head = level_list_start(level, starts, points.nodes, &first_cover);
        auto first = std::find(starts.begin(), starts.end(), head);
        if (first != starts.end()) std::iter_swap(starts.begin(), first);
    }

    // PC 00B82C80 prepends each new level. Preserve the cooked links inside
    // a level, including the order consumed by the AI manager's rolling scan.
    auto* old = w.get_object(w.world_info(), "NavigationPointList");
    // A streaming notification can also append non-navigation actors
    // to an already mounted level. Never prepend its list twice.
    for (auto* p = old; p; p = w.get_object(p, "nextNavigationPoint"))
        if (p->outer == level) return;
    Object* tail = nullptr;
    for (auto* start : starts) points.append(w, start, "nextNavigationPoint", tail);
    if (tail) {
        w.set_object(tail, "nextNavigationPoint", old);
        w.set_object(w.world_info(), "NavigationPointList", starts.front());
        link_covers(w, covers, first_cover);
        link_crossings(w);
        if (auto* state = w.vm().me_state) enter_octree(w, state->navigation);
    }
}

void me_unlink_navigation(World& w, const ObjectSet& removed) {
    if (!w.world_info() || removed.empty()) return;
    if (auto* state = w.vm().me_state) state->navigation.remove(removed);
    for (auto* a : w.controllers())
        if (!removed.count(a) && w.is_live(a)) forget_nodes(w, a, removed);
    each_crossing(w, [&](Object*, uint8_t* nav, const Guid&) {
        Object* target;
        std::memcpy(&target, nav, sizeof target);
        if (!target || !removed.count(target)) return;
        target = nullptr;
        std::memcpy(nav, &target, sizeof target);
    });
    // 00B82D20. Unlink before VM reference cleanup would cut the chain
    // shared by the remaining levels. A batch can span several levels.
    unlink(w, removed, "NavigationPointList", "nextNavigationPoint");
    unlink(w, removed, "CoverList", "NextCoverLink");
}

// TdBotPawn::SetAnchor (01232810) saves the full network id before the
// engine updates ownership (00F2E0D0). A release preserves the last valid
// point for the next search and does not move either actor.
void me_set_bot_anchor(World& w, Object* pawn, Object* node) {
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    auto* old = w.get_object(pawn, "Anchor");
    if (old && w.get_object(old, "AnchoredPawn") == pawn) {
        w.set_object(old, "AnchoredPawn", nullptr);
        w.set_float(old, "LastAnchoredPawnTime", now);
    }
    w.set_object(pawn, "Anchor", node);
    if (!node) return;
    if (auto* p = w.prop_of(pawn, "LastAnchorNetworkId"); p && p->pk == PropKind::Int) {
        const auto id = apt::property(node, "NetworkID").as<int32_t>(PropKind::Int);
        std::memcpy(pawn->props + p->offset, &id, sizeof id);
    }
    w.set_object(pawn, "LastAnchor", node);
    w.set_float(pawn, "LastValidAnchorTime", now);
    w.set_object(node, "AnchoredPawn", pawn);
}

namespace {
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 along(Vec3 from, Vec3 dir, float t) { return {from.x + dir.x*t, from.y + dir.y*t, from.z + dir.z*t}; }

// ANavigationPoint::IsUsableAnchorFor and its overrides: never a checkpoint,
// a cover link, a teleporter or a crowd node, a move node only if skippable.
bool never_anchor(Object* o) {
    for (const char* cls : {"TdCheckpoint", "TdPlaceableCheckpoint", "CoverLink", "Teleporter", "TdCrowdPathNode"})
        if (apt::is_a(o, cls)) return true;
    return false;
}

struct AnchorFields : path::Nearby {
    explicit AnchorFields(Object* o) : Nearby(o), never(o && never_anchor(o)), move(o && apt::is_a(o, "TdMoveNode")) {}
    bool never, move;
    path::Field skippable{type, "bIsSkippable"};
    path::Field flying{type, "bFlyingPreferred"};
    path::Field source_only{type, "bSourceOnly"};
    path::Field make_source{type, "bMakeSourceOnly"};
    path::Field special{type, "bSpecialMove"};
    const Property* links = apt::find_property(type, "PathList");

    apt::Value paths(Object* node) const {
        if (!type) return apt::property(node, "PathList");
        return {links, links && node->props ? node->props + links->offset : nullptr};
    }
};

bool usable_anchor(World& w, Object* pawn, Object* node, const AnchorFields& row) {
    if (row.type ? row.never : never_anchor(node)) return false;
    if (row.type ? row.move : apt::is_a(node, "TdMoveNode")) return row.skippable.flag(w, node);
    return !row.blocked.flag(w, node) && (!row.flying.flag(w, node) || w.get_bool(pawn, "bCanFly"));
}

struct Near {
    Object* node;
    const AnchorFields* row;
    Vec3 at;
    float distance_sq;
};

// The line of a path and the slab around it.
struct PathLine {
    Vec3 dir;
    float length, height;
    NavOctree::Box box;

    struct End { Vec3 at, half; };

    static bool make(World& w, Object* from, Object* to, Object* spec, const path::SpecFields& edge, PathLine& out) {
        return make(w, {w.get_vec(from, "Location"), actor_shape(w, from).half_extent},
                    {w.get_vec(to, "Location"), actor_shape(w, to).half_extent}, spec, edge, out);
    }
    // 00FA1520. A path enters only if its two ends do not touch.
    static bool make(World& w, const End& from, const End& to, Object* spec, const path::SpecFields& edge,
                     PathLine& out) {
        const Vec3 p = from.at, q = to.at, a = from.half, b = to.half, way = minus(q, p);
        out.length = std::sqrt(dot(way, way));
        if (!(out.length > a.x + b.x)) return false;
        const float radius = float(edge.radius.number(w, spec));
        out.dir = {way.x / out.length, way.y / out.length, way.z / out.length};
        out.height = 2.f * edge.height.number(w, spec);
        const float x = std::fabs(out.dir.y * radius), y = std::fabs(out.dir.x * radius);
        out.box = {{std::min(p.x, q.x) - x, std::min(p.y, q.y) - y, std::min(p.z - a.z, q.z - b.z)},
                   {std::max(p.x, q.x) + x, std::max(p.y, q.y) + y, std::max(p.z - a.z, q.z - b.z) + out.height}};
        return true;
    }
};

// 00EB04D0. Each point of a level in the order of its list, then its paths.
// A path and its way back share one place: the first of them holds it.
void enter_octree(World& w, NavOctree& tree) {
    std::vector<Object*> fresh;
    for (auto* n = w.get_object(w.world_info(), "NavigationPointList"); n && !tree.holds(n);
         n = w.get_object(n, "nextNavigationPoint")) fresh.push_back(n);
    if (fresh.empty()) return;
    path::Rows<AnchorFields> rows{false};
    path::Rows<path::SpecFields> specs{false};
    // A point is the end of many paths. Nothing moves here: measure it once.
    std::unordered_map<Object*, PathLine::End> ends;
    const auto end_of = [&](Object* node) -> const PathLine::End& {
        const auto [row, first] = ends.try_emplace(node);
        if (first || begin_slow) {
            row->second = {w.get_vec(node, "Location"), actor_shape(w, node).half_extent};
            tree.measured();
        }
        return row->second;
    };
    const auto way_back = [&](Object* from, Object* to) -> Object* {
        if (begin_slow) return path::reach_spec(from, to);
        const auto list = rows(from).paths(from);
        for (int i = 0, count = list.array().num; i < count; ++i)
            if (auto* spec = list.element(i).object(); spec && specs(spec).target(spec) == to) return spec;
        return nullptr;
    };
    // The list begins with the level that came last.
    for (size_t end = fresh.size(); end;) {
        size_t begin = end - 1;
        while (begin && fresh[begin - 1]->outer == fresh[end - 1]->outer) --begin;
        for (size_t i = begin; i < end; ++i) {
            auto* node = fresh[i];
            if (tree.holds(node)) continue;
            const PathLine::End here = end_of(node);
            tree.insert({{minus(here.at, here.half), along(here.at, here.half, 1.f)}, node, nullptr});
            tree.note(node);
            const auto list = rows(node).paths(node);
            for (int k = 0, count = list.array().num; k < count; ++k) {
                auto* spec = list.element(k).object();
                if (!spec || !specs(spec).octree.flag(w, spec)) continue;
                auto* to = specs(spec).target(spec);
                if (!to || to == node || to->outer != node->outer) continue;
                if (tree.holds(to))
                    if (auto* back = way_back(to, node); back && specs(back).octree.flag(w, back)) continue;
                PathLine line;
                if (PathLine::make(w, here, end_of(to), spec, specs(spec), line)) tree.insert({line.box, node, spec});
            }
        }
        end = begin;
    }
}

// What the octree holds around a pawn, in its order.
struct Around {
    World& w;
    Object* pawn;
    Vec3 at, half;
    path::Rows<AnchorFields> rows{me_path_slow};
    path::Rows<path::SpecFields> specs{me_path_slow};
    std::vector<NavOctree::Entry> found;

    Around(World& world, Object* who, Vec3 loc) : Around(world, who, loc, actor_shape(world, who).half_extent) {}
    Around(World& world, Object* who, Vec3 loc, Vec3 size) : w(world), pawn(who), at(loc), half(size) {
        auto* state = w.vm().me_state;
        NavOctree own;  // a world without a session
        auto& tree = state ? state->navigation : own;
        enter_octree(w, tree);
        tree.visit({minus(at, half), along(at, half, 1.f)}, [&](const NavOctree::Entry& e) {
            if (w.is_live(e.node)) found.push_back(e);
        });
    }

    // 00EAA8A0: every entry whose box comes within this distance, in the order of the octree.
    std::vector<NavOctree::Entry> within(float radius) {
        std::vector<NavOctree::Entry> out;
        auto* state = w.vm().me_state;
        NavOctree own;
        auto& tree = state ? state->navigation : own;
        enter_octree(w, tree);
        tree.within(at, radius, [&](const NavOctree::Entry& e) { if (w.is_live(e.node)) out.push_back(e); });
        return out;
    }

    // 00EAEC30, and 01239F60 for a move node.
    bool usable(Object* node, const AnchorFields& row) const { return usable_anchor(w, pawn, node, row); }
    bool from_here(Object* node, const AnchorFields& row, bool start) const {
        return start ? !row.destination_only.flag(w, node)
                     : !row.source_only.flag(w, node) && !row.make_source.flag(w, node);
    }

    // UReachSpec::supports (00F2E610).
    bool carries(Object* spec, const path::SpecFields& edge, Vec3 size, int flags, int fall) const {
        return edge.radius.number(w, spec) >= int(size.x) && edge.height.number(w, spec) >= int(size.z) &&
               !(edge.flags.number(w, spec) & ~flags) && edge.landing.number(w, spec) <= fall;
    }

    // 00FA0820, the exact test of a path: the pawn against the slab along
    // the line, whose floor goes from the feet of one end to the other's.
    template<class Visit>
    void links(Visit visit) {
        for (const auto& e : found) {
            if (!e.path) continue;
            const auto& edge = specs(e.path);
            auto* to = edge.target(e.path);
            if (!to) continue;
            const auto& row = rows(e.node);
            const Vec3 from = row.position.location(w, e.node), end = rows(to).position.location(w, to);
            PathLine line;
            if (!PathLine::make(w, e.node, to, e.path, edge, line)) continue;
            const float a = actor_shape(w, e.node).half_extent.z, b = actor_shape(w, to).half_extent.z;
            const float t = dot(minus(at, from), line.dir);
            const Vec3 foot = along(from, line.dir, t);
            const float cooked = float(edge.distance.number(w, e.path));
            const float part = cooked != 0.f ? t * t / (cooked * cooked) : 0.f;
            const float floor_z = foot.z - (a + part * (b - a));
            const float x = at.x - foot.x, y = at.y - foot.y, room = edge.radius.number(w, e.path) + half.x;
            if (floor_z > at.z + half.z || at.z - half.z > floor_z + line.height || x*x + y*y > room * room) continue;
            const Vec3 d = minus(from, at);
            if (visit(Near{e.node, &row, from, dot(d, d)}, e.path, edge, to, end, foot)) return;
        }
    }
};

bool clear_ray(Object* pawn, Vec3 from, Vec3 to, const RouteRays* rays) {
    return collision_world() && !me_trace::world_blocks(pawn, from, to, 0x2286, RayPurpose::Route,
                                                        rays ? rays->batch : 0);
}

bool clear_to_node(Object* pawn, Vec3 from, Vec3 to, float from_height, float to_height, const RouteRays* rays) {
    if (clear_ray(pawn, from, to, rays)) return true;
    from.z += from_height;
    to.z += to_height;
    return clear_ray(pawn, from, to, rays);
}

}  // namespace

RouteRays::RouteRays(Vec3 at) : from(at) {
    if (!search_slow && !me_path_slow && collision_world()) batch = collision_world()->next_probe_batch();
}

// TdPathLimits::Contains (0122EC40). The brush and cylinder form a union.
// The vertical bounds include both endpoints. The circle excludes its rim.
bool me_inside_path_limits(World& w, Object* limits, Vec3 pos) {
    if (auto* volume = w.get_object(limits, "VolumeLimit"))
        if (volume_contains_point(w, volume, pos)) return true;
    const float radius = w.get_float(limits, "LimitRadius");
    if (!(radius > 0.f)) return false;
    const float height = w.get_float(limits, "LimitHeight");
    const auto at = w.get_vec(limits, "Location");
    if (height > 0.f && std::fabs(double(pos.z) - at.z) > height) return false;
    const double dx = double(pos.x) - at.x, dy = double(pos.y) - at.y;
    return radius > detmath::sqrt(dx*dx + dy*dy);
}

// 011E91F0. Two rays, one along each side of the pawn.
bool me_bot_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays) {
    return me_bot_clear_way_from(w, pawn, w.get_vec(pawn, "Location"), to, rays);
}

bool me_bot_clear_way_from(World& w, Object* pawn, Vec3 at, Vec3 to, RouteRays* rays) {
    const Vec3 way = minus(to, at);
    const bool keep = rays && rays->batch && std::memcmp(&at, &rays->from, sizeof at) == 0;
    if (keep)
        for (size_t i = 0; i < rays->count; ++i)
            if (std::memcmp(&rays->ways[i].to, &to, sizeof to) == 0) return rays->ways[i].clear;
    const Vec3 u = me_normal(way, (way.z*way.z + way.y*way.y) + way.x*way.x);
    const float radius = actor_shape(w, pawn).half_extent.x;
    const Vec3 side{radius * u.y, radius * -u.x, radius * u.z};
    // The PC looks from the far end back to him, first along his one side and then along the other.
    const Vec3 near = minus(at, side), far = minus(to, side);
    const bool clear = clear_ray(pawn, far, near, rays) && clear_ray(pawn, along(far, side, 2.f), along(near, side, 2.f), rays);
    if (keep && rays->count < rays->ways.size()) rays->ways[rays->count++] = {to, clear};
    return clear;
}

// Part of 011ECF30: the nearest node of a route at the end of a link he
// stands on.
Object* me_node_on_link(World& w, Object* pawn, const std::vector<Object*>& route) {
    Object* found = nullptr;
    Around tree(w, pawn, w.get_vec(pawn, "Location"));
    tree.links([&](const Near&, Object*, const path::SpecFields&, Object* to, Vec3, Vec3) {
        for (auto* node : route)
            if (node == to && !w.get_bool(node, "bNeedsVelocityToTrigger")) found = node;
        return found != nullptr;
    });
    return found;
}

namespace {
float planar_sq(Vec3 a, Vec3 b) {
    const float x = b.x - a.x, y = b.y - a.y;
    return x*x + y*y;
}
}  // namespace

// 01247790. Another policeman who stands still there: near is near enough.
bool me_place_taken(World& w, Object* controller, Vec3 place) {
    const auto bots = apt::property(w.get_object(controller, "AIManager"), "AIControllers");
    for (int i = 0, n = bots.array().num; i < n; ++i) {
        auto* other = bots.element(i).object();
        if (!other || other == controller) continue;
        auto *bot = w.get_object(other, "myPawn"), *body = w.get_object(other, "Pawn");
        if (bot && body && w.get_float(bot, "VelocityMagnitude2D") == 0.f &&
            planar_sq(w.get_vec(body, "Location"), place) < 50.f * 50.f) return true;
    }
    return false;
}

namespace {

constexpr uint32_t kWalkFlags = 0x1020de;

// ATdBotPawn::vf_3AC (01232D60). One move of the test: to the end, or to the contact as the component gives it, a little
// before the surface (00DBB52B). He then stands over the floor and the next stride is free.
bool probe_step(World& w, Object* pawn, Vec3& pos, Vec3 to, Vec3 size, SweepHit& hit, uint64_t batch, me_trace::WalkBlockers* blockers) {
    const bool blocked = me_trace::movement_hit(w, pawn, pos, to, size, kWalkFlags, hit, !walk_contact_off, !walk_contact_off,
                                                SweepContact::Any, batch, blockers, batch && !probe_batch_slow);
    pos = blocked ? hit.location : to;
    return blocked;
}

// The sweeps of the last walk. A script that chooses a goal asks ActorReachable twice within a few hundred steps, and the PC
// walks twice. A sweep is taken from here when it goes from the same place to the same place and nothing that it meets can
// have changed: see world_touches. The arrival test between the sweeps always runs.
class LastWalk {
    struct Sweep { Vec3 from, to; SweepHit hit; bool blocked; };
    struct Key {
        const World* world = nullptr;
        const Object* pawn = nullptr;
        const void* level = nullptr;
        uint64_t mark = 0, touches = 0, actors = 0;
        int frame = 0;
        Vec3 size, place;
        bool alive = false;
        uint8_t state = 0;
        bool operator==(const Key& o) const {
            return world == o.world && pawn == o.pawn && level == o.level && mark == o.mark && touches == o.touches &&
                   actors == o.actors && frame == o.frame && !std::memcmp(&size, &o.size, sizeof size) &&
                   !std::memcmp(&place, &o.place, sizeof place) && alive == o.alive && state == o.state;
        }
    } key_;
    me_trace::WalkBlockers blockers_;
    std::vector<Sweep> sweeps_;

public:
    // The list of the actors in the way is read again for each walk: their places need no report.
    void open(World& w, Object* pawn, Vec3 size) {
        Key key{&w, pawn, collision_world(), mover_mark, world_touches, w.actor_list_revision(), w.frame(), size,
                w.get_vec(pawn, "Location"), apt::property(pawn, "Health").as<int32_t>(PropKind::Int) > 0, w.get_byte(pawn, "MovementState")};
        me_trace::WalkBlockers now;
        now.read(w, pawn, me_trace::movement_policy(pawn, kWalkFlags));
        if (!key.mark || !(key == key_) || !now.same(blockers_)) sweeps_.clear();
        key_ = key;
        blockers_ = std::move(now);
    }
    // The sweep number `n` of this walk, if the last one made it too. From the first other one on the rest is forgotten.
    const Sweep* find(size_t n, Vec3 from, Vec3 to) {
        if (n < sweeps_.size() && !std::memcmp(&from, &sweeps_[n].from, sizeof from) && !std::memcmp(&to, &sweeps_[n].to, sizeof to))
            return &sweeps_[n];
        if (n < sweeps_.size()) sweeps_.resize(n);
        return nullptr;
    }
    void keep(Vec3 from, Vec3 to, const SweepHit& hit, bool blocked) { sweeps_.push_back({from, to, hit, blocked}); }
    me_trace::WalkBlockers& blockers() { return blockers_; }
} g_last_walk;

#if ME_HOST_CHECKS
// ME_CHECK_WALK_TWICE: make each kept sweep again.
struct WalkTwiceCheck {
    const bool on = std::getenv("ME_CHECK_WALK_TWICE") != nullptr;
    uint64_t walks = 0, sweeps = 0, kept = 0, other = 0;
    ~WalkTwiceCheck() {
        if (on) std::fprintf(stderr, "ME_CHECK_WALK_TWICE walks=%llu sweeps=%llu kept=%llu other=%llu\n", (unsigned long long)walks,
                             (unsigned long long)sweeps, (unsigned long long)kept, (unsigned long long)other);
    }
} walk_twice_check;
#endif

// APawn::walkReachable (00F38370) and walkMove (00F33350). Every sweep moves a temporary position: a path query must not
// move the pawn, change Base, or fire Touch. Not here: water, ladders, places that hurt and jumps, which no policeman has.
class ReachWalk {
    enum class Move { Blocked, Good, Fell, Goal };
    World& w;
    Object *pawn, *goal;
    Vec3 pos, size;
    const float step, floor_z;
    SweepHit hit;
    // No script or motion between these probes. A later call gets a new batch.
    me_trace::WalkBlockers own;
    const bool twice = !walk_twice_slow && !me_path_slow;
    size_t count = 0;
    const uint64_t batch = me_path_slow ? 0 : collision_world()->next_sweep_batch();

    bool sweep(Vec3 by) {
        const Vec3 from = pos, to = along(pos, by, 1.f);
        const auto* kept = twice ? g_last_walk.find(count++, from, to) : nullptr;
#if ME_HOST_CHECKS
        walk_twice_check.sweeps += walk_twice_check.on;
        if (kept && walk_twice_check.on) {
            Vec3 at = from;
            SweepHit now = hit;
            const bool met = probe_step(w, pawn, at, to, size, now, batch, &g_last_walk.blockers());
            ++walk_twice_check.kept;
            walk_twice_check.other += met != kept->blocked || (met && (now.time != kept->hit.time || now.actor != kept->hit.actor ||
                std::memcmp(&now.location, &kept->hit.location, sizeof now.location) ||
                std::memcmp(&now.normal, &kept->hit.normal, sizeof now.normal)));
        }
#endif
        if (kept) {
            ++walk_sweeps_kept;
            hit = kept->hit;
            pos = kept->blocked ? hit.location : to;
            return kept->blocked;
        }
        const bool blocked = probe_step(w, pawn, pos, to, size, hit, batch,
                                        me_path_slow ? nullptr : twice ? &g_last_walk.blockers() : &own);
        if (!blocked) hit.time = 1.f;
        if (twice) g_last_walk.keep(from, to, hit, blocked);
        return blocked;
    }
    bool stands() const { return hit.time < 1.f && !(hit.normal.z < floor_z); }
    Move move(Vec3 by, float least) {
        const Vec3 from = pos;
        if (sweep(by) && hit.time < 1.f) {
            const float rest = 1.f - hit.time;
            sweep({0.f, 0.f, step});
            sweep({by.x * rest, by.y * rest, by.z * rest});
            if (sweep({0.f, 0.f, -step}) && hit.time < 1.f && hit.normal.z < floor_z) {
                pos = from;
                return Move::Blocked;
            }
        }
        sweep({0.f, 0.f, -(step + 2.f)});
        if (!stands()) {
            pos = from;
            return Move::Fell;
        }
        const Vec3 d = minus(pos, from);
        return least * least > dot(d, d) ? Move::Blocked : Move::Good;
    }

public:
    ReachWalk(World& world, Object* who, Vec3 from, Object* to)
        : w(world), pawn(who), goal(to), pos(from), step(w.get_float(who, "MaxStepHeight")),
          floor_z(w.get_float(who, "WalkableFloorZ")) {
        // Someone who can crouch may go everywhere crouched. Else the size of his class, not the one of now.
        if (w.get_bool(pawn, "bCanCrouch")) {
            const float r = w.get_float(pawn, "CrouchRadius");
            size = {r, r, w.get_float(pawn, "CrouchHeight")};
        } else {
            auto* shape = w.get_object(pawn->cls->cdo, "CylinderComponent");
            const float r = w.get_float(shape, "CollisionRadius");
            size = {r, r, w.get_float(shape, "CollisionHeight")};
        }
    }
    bool to(Vec3 point) {
        perf::FrameTimer timer(&perf::FrameTimers::walk);
        perf::Zone zone(perf::kReachWalk);
        if (size.x <= 0.f || size.z <= 0.f || step <= 0.f) return false;
        if (twice) g_last_walk.open(w, pawn, size);
#if ME_HOST_CHECKS
        walk_twice_check.walks += walk_twice_check.on;
#endif
        sweep({0.f, 0.f, -(.5f * size.z + step + 4.f)});
        float stride = size.x;
        for (int left = 100; left >= -1; --left) {
            if (me_bot_reached(w, pawn, pos, point, goal)) return true;
            const Vec3 from = pos;
            const float x = point.x - pos.x, y = point.y - pos.y, xy = x*x + y*y;
            const bool last = stride * stride > xy;
            Vec3 way{x, y, 0.f};
            if (!last && walk_contact_off) way = along({}, way, stride / std::sqrt(xy));
            else if (!last) way = along({}, me_normal(way, xy), stride);  // 00F386D6: the unit way first
            const auto result = move(way, last ? 8.2f : 4.1f);
            if (result == Move::Fell && stride > step) {
                pos = from;
                stride = step;
            } else if (result != Move::Good) {
                return false;
            }
        }
        return false;
    }
};

// ATdBotPawn::pointReachable (012355E0), for a policeman who stands at `at`.
bool point_reachable(World& w, Object* pawn, Vec3 at, Vec3 destination, bool in_sight) {
    // Unsupported destinations are rejected before the eye ray and the more expensive walk.
    const float d2 = planar_sq(at, destination);
    if (d2 > w.get_float(pawn, "CMaxPathDistSq")) return false;
    const float scale = d2 > 1.e-8f ? 20.f / std::sqrt(d2) : 0.f;
    const Vec3 beyond{destination.x + scale*(destination.x-at.x),
                      destination.y + scale*(destination.y-at.y), destination.z};
    if (!me_trace::world_blocks(pawn, beyond, {beyond.x, beyond.y, beyond.z - 150.f}, 0x2286, RayPurpose::Ground))
        return false;
    if (!in_sight) {
        const Vec3 eye{at.x, at.y, at.z + w.get_float(pawn, "BaseEyeHeight")};
        if (me_trace::world_blocks(pawn, eye, destination, 0x102286, RayPurpose::Reach)) return false;
    }
    actor_test_spot(w, pawn, destination);
    return ReachWalk(w, pawn, at, nullptr).to(destination);
}

// The end of ATdBotPawn::actorReachable (01237D70), for a policeman who stands at `at`.
bool walks_to(World& w, Object* pawn, Vec3 at, Object* goal, bool in_sight = true) {
    Vec3 to = w.get_vec(goal, "Location");
    if (planar_sq(at, to) > 1200.f * 1200.f) return false;
    const auto sees = [&](Vec3 place, uint32_t flags) {
        const Vec3 eye{at.x, at.y, at.z + w.get_float(pawn, "BaseEyeHeight")};
        return !me_trace::world_blocks(pawn, eye, place, flags, RayPurpose::Reach);
    };
    if (!in_sight && !sees(to, 0x102286)) return false;
    const Vec3 mine = actor_shape(w, pawn).half_extent, its = actor_shape(w, goal).half_extent;
    if (apt::is_a(goal, "Pawn")) {
        const float near = std::min(w.get_float(pawn, "MeleeRange"), 1.5f * mine.x) + mine.x + its.x;
        const Vec3 d = minus(to, at);
        if (near * near >= dot(d, d)) return true;
    }
    if (w.get_byte(goal, "Physics") == 2) { // it falls: the place under it
        SweepHit under;
        if (!me_trace::movement_hit(w, pawn, to, {to.x, to.y, to.z - 400.f}, {}, 0x2086, under)) return false;
        to = under.location;
        to.z += mine.x + w.get_float(pawn, "MaxStepHeight");
        if (!actor_test_spot(w, pawn, to) || !sees(to, 0x2086)) return false;
    } else if (mine.x > its.x || mine.z > its.z) {
        actor_test_spot(w, pawn, to);
    }
    return ReachWalk(w, pawn, at, goal).to(to);
}
}  // namespace

bool me_bot_point_reachable(World& w, Object* controller, Vec3 destination) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!pawn || !w.is_live(pawn) || !collision_world()) return false;
    return point_reachable(w, pawn, w.get_vec(pawn, "Location"), destination, false);
}

namespace {
// ATdBotPawn::vf_3C0 (01235AAA). For these the PC only looks, it does not walk: a pawn in the air, or a player who
// still stands where his own last search failed.
bool only_in_sight(World& w, Object* goal) {
    if (!goal || !apt::is_a(goal, "Pawn")) return false;
    if (w.get_byte(goal, "Physics") == 2) return true;
    auto* player = w.get_object(goal, "Controller");
    if (!player || !apt::is_a(player, "PlayerController")) return false;
    const Vec3 d = minus(w.get_vec(goal, "Location"), w.get_vec(player, "FailedPathStart"));
    return d.x == 0.f && d.y == 0.f && d.z == 0.f;
}

// 00FB0720 for a goal that is an actor: actorReachable of a policeman who would stand at the node. His own anchor
// counts first, when it is still good from there and the goal stands on one of its links.
bool goal_on_anchor(World& w, Object* pawn, Vec3 at, Object* goal, Vec3 loc) {
    if (!me_bot_anchor_valid(w, pawn, at)) return false;
    auto* anchor = w.get_object(pawn, "Anchor");
    const auto size = actor_shape(w, pawn).half_extent;
    const int flags = path::capabilities(w, pawn), fall = path::fall_speed(w, pawn);
    bool on = false;
    Around tree(w, goal, loc);
    tree.links([&](const Near& from, Object* spec, const path::SpecFields& edge, Object* to, Vec3, Vec3) {
        const auto& end = tree.rows(to);
        on = from.node == anchor && !end.special.flag(w, to) && !end.blocked.flag(w, to) &&
             tree.carries(spec, edge, size, flags, fall);
        return on;
    });
    return on;
}
}  // namespace

// ATdAIManager::UpdatePlayerNavigationPointForShieldWall (01247ED0). The node nearest to the player, on the ground plan,
// among the ends of the links wide enough for the wall. The formation hears about a new one.
void me_update_shield_node(World& w, Object* manager, Object* team) {
    auto* master = team ? w.get_object(team, "ShieldFormationMaster") : nullptr;
    if (!master) return;
    const Vec3 at = w.get_vec(manager, "LastSeenLocation");
    const float wide = w.get_float(master, "FormationCollisionRadius");
    Object* nearest = nullptr;
    float best = 0.f;
    Around tree(w, nullptr, at, {300.f, 300.f, 200.f});
    tree.links([&](const Near& from, Object* spec, const path::SpecFields& edge, Object* to, Vec3 end, Vec3) {
        if (wide > float(edge.radius.number(w, spec))) return false;
        for (const auto& [node, place] : {std::pair{from.node, from.at}, std::pair{to, end}})
            if (const float d = planar_sq(at, place); !nearest || best > d) {
                nearest = node;
                best = d;
            }
        return false;
    });
    if (!nearest || nearest == w.get_object(manager, "PlayerNavigationPointForShieldWall")) return;
    w.set_object(manager, "PlayerNavigationPointForShieldWall", nearest);
    w.event(master, "NotifyNewPlayerNavigationPointForShieldWall");
}

// ATdBotPawn::actorReachable (01237D70), for a goal he does not know in sight.
bool me_bot_actor_reachable(World& w, Object* pawn, Object* goal) {
    if (!w.is_live(goal) || (w.get_byte(goal, "Physics") == 4 && !w.get_bool(pawn, "bCanFly"))) return false;
    const Vec3 at = w.get_vec(pawn, "Location"), to = w.get_vec(goal, "Location");
    if (!apt::is_a(goal, "NavigationPoint")) {
        if (goal_on_anchor(w, pawn, at, goal, to)) return true;
    } else if (me_bot_reached(w, pawn, at, to, goal)) {
        me_set_bot_anchor(w, pawn, goal);
        return true;
    } else if (me_bot_anchor_valid(w, pawn, at)) {
        // From his node, only a link leads to another node.
        auto* spec = path::reach_spec(w.get_object(pawn, "Anchor"), goal);
        const path::SpecFields edge(spec);
        return spec && !w.get_bool(goal, "bSpecialMove") &&
               edge.radius.number(w, spec) >= int(actor_shape(w, pawn).half_extent.x) &&
               edge.height.number(w, spec) >= int(actor_shape(w, pawn).half_extent.z) &&
               !(edge.flags.number(w, spec) & ~path::capabilities(w, pawn)) &&
               edge.landing.number(w, spec) <= path::fall_speed(w, pawn) && !me_link_closed(w, pawn, spec, goal);
    }
    return walks_to(w, pawn, at, goal, false);
}

// AController::LineOfSightTo from the eyes of his pawn.
bool me_controller_sees(World& w, Object* bot, Object* other) {
    auto* pawn = w.get_object(bot, "Pawn");
    if (!pawn || !w.is_live(pawn)) return false;
    Vec3 eyes = w.get_vec(pawn, "Location");
    eyes.z += w.get_float(pawn, "BaseEyeHeight");
    bool seen = false;
    w.event_parms(bot, "LineOfSightTo", [&](Function* fn, uint8_t* args) {
        std::memcpy(args + apt::find_property(fn, "Other")->offset, &other, sizeof other);
        std::memcpy(args + apt::find_property(fn, "chkLocation")->offset, &eyes, sizeof eyes);
    }, [&](Function* fn, const uint8_t* args) {
        seen = bool_get(fn->return_prop, args + fn->return_prop->offset);
    }, true);
    return seen;
}

bool me_usable_anchor(World& w, Object* pawn, Object* node) { return usable_anchor(w, pawn, node, AnchorFields(node)); }

namespace {
struct CrowdPathFields {
    explicit CrowdPathFields(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    path::Field start{type, "Start"};
};
struct PlaceField {
    explicit PlaceField(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    path::Field at{type, "Location"};
};
struct FirstPointField {
    explicit FirstPointField(Object* o) : type(o ? o->cls : nullptr) {}
    Class* type;
    path::Field first{type, "NavigationPointList"};
};
// The people of a crowd ask for a path each tick: the fields stay until the classes change.
struct CrowdPathRows {
    uint64_t generation = 0;
    path::Rows<CrowdPathFields> starts{false};
    path::Rows<path::SpecFields> ends{false};
    path::Rows<PlaceField> places{false};
    path::Rows<FirstPointField> lists{false};
};
CrowdPathRows& crowd_rows() {
    static CrowdPathRows rows;
    if (rows.generation != class_generation()) rows = CrowdPathRows{}, rows.generation = class_generation();
    return rows;
}
}

// The two ends of a link between crowd nodes.
bool me_crowd_path_ends(World& w, Object* path, Vec3& start, Vec3& end) {
    auto& rows = crowd_rows();
    auto* from = rows.starts(path).start.link(w, path);
    auto* to = rows.ends(path).target(path);
    if (!from || !to || !w.is_live(from) || !w.is_live(to)) return false;
    start = rows.places(from).at.location(w, from);
    end = rows.places(to).at.location(w, to);
    return true;
}

// FNavigationOctree of the PC, 0x00fbd450: the nearest link of the crowd within twice the distance.
Object* me_crowd_path(World& w, Vec3 at, float distance, Class* node_class, CrowdLinks* near) {
    auto* state = w.vm().me_state;
    if (!state || !node_class) return nullptr;
    auto& tree = state->navigation;
    auto& rows = crowd_rows();
    auto* info = w.world_info();
    // A level that arrives puts its points before the others: when the first one is known, all are.
    if (auto* first = info ? rows.lists(info).first.link(w, info) : nullptr; first && !tree.holds(first)) enter_octree(w, tree);
    Object* best = nullptr;
    float least = 3.4e38f;
    const float reach = distance * 2.f;
    const auto measure = [&](Object* path, Vec3 start, Vec3 end) {
        const Vec3 p = crowd_point(at, start, end);
        const float x = p.x - at.x, y = p.y - at.y, z = p.z - at.z, away = (x * x + z * z) + y * y;
        if (least > away) least = away, best = path;
    };
    if (!near) {
        tree.within(at, reach, [&](const NavOctree::Entry& e) {
            Vec3 start, end;
            if (e.path && e.node->is_a(node_class) && w.is_live(e.node) && me_crowd_path_ends(w, e.path, start, end)) measure(e.path, start, end);
        });
        return best;
    }
    // Every tick he asks again, and in a tick he makes two or three units. The links a little farther stay the only ones
    // that can answer until he has walked that far.
    constexpr float walk = 100.f, margin = 1.f;
    const auto far = [&](float now, float then) { return std::fabs(now - then) > walk - margin; };
    if (near->octree != tree.revision() || near->node_class != node_class || near->reach != reach ||
        far(at.x, near->at.x) || far(at.y, near->at.y) || far(at.z, near->at.z)) {
        near->octree = tree.revision();
        near->node_class = node_class;
        near->at = at;
        near->reach = reach;
        near->links.clear();
        const Vec3 size{reach + walk, reach + walk, reach + walk};
        tree.visit({minus(at, size), along(at, size, 1.f)}, [&](const NavOctree::Entry& e) {
            // The octree holds only links inside one level: their ends stay the same as long as it does.
            if (!e.path || !e.node->is_a(node_class)) return;
            auto* from = rows.starts(e.path).start.link(w, e.path);
            auto* to = rows.ends(e.path).target(e.path);
            if (!from || !to) return;
            const auto &a = rows.places(from).at, &b = rows.places(to).at;
            if (a.prop && b.prop) near->links.push_back({e.box, e.node, e.path, from, to, a.prop->offset, b.prop->offset});
        });
    }
    const Vec3 size{reach, reach, reach};
    const NavOctree::Box around{minus(at, size), along(at, size, 1.f)};
    for (const auto& e : near->links)
        if (NavOctree::touch(e.box, around) && NavOctree::inside(e.box, at, reach) && w.is_live(e.node) &&
            (e.from == e.node || w.is_live(e.from)) && w.is_live(e.to))
            measure(e.path, *reinterpret_cast<const Vec3*>(e.from->props + e.from_at), *reinterpret_cast<const Vec3*>(e.to->props + e.to_at));
    return best;
}

// 00FB2340. The node of a place: the first node he stands on, when he is slow,
// else the nearer end of a link he stands on, else the nearest node in sight from
// which, or to which, he can walk. When the goal is a pawn and no node will do, the
// nearest one in sight. Acquisition changes only the anchor, never the pawn transform.
Object* me_nearby_node(World& w, Object* pawn, Vec3 loc, bool start, float* away, RouteRays* rays, Object* goal) {
    perf::Zone zone(perf::kNodeSearch);
    Around tree(w, pawn, loc);
    const auto v = w.get_vec(pawn, "Velocity");
    if (away) *away = 0.f;
    if (v.x*v.x + v.y*v.y <= 310.f * 310.f)
        for (const auto& e : tree.found)
            if (const auto& row = tree.rows(e.node);
                !e.path && tree.usable(e.node, row) && tree.from_here(e.node, row, start)) return e.node;
    Object* best = nullptr;
    float closest = INFINITY;
    const int flags = path::capabilities(w, pawn), fall = path::fall_speed(w, pawn);
    tree.links([&](const Near& from, Object* spec, const path::SpecFields& edge, Object* to, Vec3 end, Vec3 foot) {
        const auto& row = tree.rows(to);
        if (row.special.flag(w, to) || row.destination_only.flag(w, to) ||
            !tree.carries(spec, edge, tree.half, flags, fall)) return false;
        auto offer = [&](Object* node, const AnchorFields& fields, float d2) {
            if (!(closest > d2) || (start && !fields.paths(node).array().num) || !clear_ray(pawn, loc, foot, rays)) return;
            best = node;
            closest = d2;
        };
        const Vec3 d = minus(end, loc);
        const float to_end = dot(d, d);
        if (std::fabs(from.at.z - loc.z) < 60.f && to_end > from.distance_sq && tree.usable(from.node, *from.row)) {
            auto* back = path::reach_spec(to, from.node);
            if (back && tree.specs(back).octree.flag(w, back)) {
                offer(from.node, *from.row, from.distance_sq);
                return false;
            }
        }
        if (std::fabs(d.z) < 60.f && closest > to_end && tree.usable(to, row)) offer(to, row, to_end);
        return false;
    });
    if (best) {
        if (away) *away = std::sqrt(closest);
        return best;
    }
    struct Candidate { Near point; int distance_sq; };
    std::array<Candidate, 32> nearest;
    size_t count = 0;
    const auto around = tree.within(1200.f);
    for (const auto& e : around) {
        if (e.path) continue;
        auto* node = e.node;
        const auto& row = tree.rows(node);
        const Vec3 to = row.position.location(w, node), d = minus(to, loc);
        const float d2 = dot(d, d);
        if (tree.usable(node, row) && tree.from_here(node, row, start)) {
            const auto dist = int(d2);
            size_t i = count;
            while (i && dist < nearest[i - 1].distance_sq) {
                if (i < nearest.size()) nearest[i] = nearest[i - 1];
                --i;
            }
            if (i < nearest.size()) {
                nearest[i] = {{node, &row, to, d2}, dist};
                if (count < nearest.size()) ++count;
            }
        }
    }
    if (!count) return nullptr;
    const auto found = [&](Object* node, float d2) {
        if (away) *away = std::sqrt(d2);
        return node;
    };
    // Who flies has another test, not written: he takes a node in sight.
    const bool look = w.get_byte(pawn, "Physics") == 4 || (!start && only_in_sight(w, goal));
    const bool near_enough = !start && goal && (apt::is_a(goal, "Pawn") || w.get_byte(goal, "Physics") == 2);
    const bool flies = !start && goal && w.get_byte(goal, "Physics") == 4 && !w.get_bool(pawn, "bCanFly");
    // 00FB0540 and 00FB0720 try the centre ray, then a ray between the two tops. A place has no height.
    const float tall = start ? tree.half.z : goal ? actor_shape(w, goal).half_extent.z : 0.f;
    const Near* seen = nullptr;
    for (size_t i = 0; i < count; ++i) {
        const auto& n = nearest[i].point;
        const float height = actor_shape(w, n.node).half_extent.z;
        if (!start && apt::is_a(n.node, "CoverSlotMarker")) continue;
        if (!clear_to_node(pawn, loc, n.at, tall, height, rays)) continue;
        if (look || node_walk_off) return found(n.node, n.distance_sq);
        // He would stand with his feet at the feet of the node.
        const Vec3 at{n.at.x, n.at.y, n.at.z + tree.half.z - height};
        if (start ? me_bot_reached(w, pawn, loc, n.at, n.node) || walks_to(w, pawn, loc, n.node)
            : goal ? !flies && (goal_on_anchor(w, pawn, at, goal, loc) || walks_to(w, pawn, at, goal))
                   : point_reachable(w, pawn, at, loc, true)) return found(n.node, n.distance_sq);
        if (near_enough && !seen) seen = &n;
    }
    if (seen || look || node_walk_off) return seen ? found(seen->node, seen->distance_sq) : nullptr;
    // The links near the place, when it lies between their two ends.
    for (const auto& e : around) {
        if (!e.path) continue;
        const auto& edge = tree.specs(e.path);
        auto* to = edge.target(e.path);
        if (!to || tree.rows(to).special.flag(w, to) || !tree.carries(e.path, edge, tree.half, flags, fall)) continue;
        const Vec3 a = w.get_vec(e.node, "Location"), b = w.get_vec(to, "Location");
        const Vec3 way = minus(b, a), from_a = minus(loc, a), to_b = minus(b, loc);
        const float length = std::sqrt(dot(way, way));
        if (!(length > 1.e-4f)) continue;
        const Vec3 dir{way.x / length, way.y / length, way.z / length};
        if (!(dot(from_a, dir) > 0.f) || !(dot(to_b, dir) > 0.f)) continue;
        const Vec3 point = along(a, dir, dot(from_a, dir));
        const float da = dot(from_a, from_a), db = dot(to_b, to_b);
        const bool leaves = !start || tree.rows(to).paths(to).array().num;
        // The PC makes an anchor on the link, that leads to its two ends: the nearer one here.
        if (point_reachable(w, pawn, loc, point, false)) return db < da && leaves ? found(to, db) : found(e.node, da);
        // The ends nearer than this had their turn above.
        const auto walks = [&](Object* node, Vec3 at, float d2) {
            return d2 > 1200.f * 1200.f && clear_ray(pawn, at, loc, rays) && ReachWalk(w, pawn, loc, node).to(at);
        };
        if (walks(e.node, a, da)) return found(e.node, da);
        if (walks(to, b, db) && leaves) return found(to, db);
    }
    return nullptr;
}

void me_find_bot_anchor(World& w, Object* controller) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!w.is_live(pawn)) return;
    me_set_bot_anchor(w, pawn, me_nearby_node(w, pawn, w.get_vec(pawn, "Location"), true));
}

bool me_can_be_anchor(World& w, Object* controller, Object* node) {
    auto* pawn = w.get_object(controller, "Pawn");
    return node && pawn && me_usable_anchor(w, pawn, node);
}

// 011EAC10. No limit of distance and no line of sight: the script puts him there while she looks away.
Object* me_nearest_anchor(World& w, Object* controller) {
    auto* pawn = w.get_object(controller, "Pawn");
    auto* bot = w.get_object(controller, "myPawn");
    if (!pawn || !bot) return nullptr;
    const Vec3 at = w.get_vec(pawn, "Location");
    const auto number = [](Object* o, const char* name) { return apt::property(o, name).as<int32_t>(PropKind::Int); };
    const int32_t last = number(bot, "LastAnchorNetworkId"), mask = number(controller, "PathNetworkMask");
    Object* best = nullptr;
    float nearest = 0.f;
    for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;
         node = w.get_object(node, "nextNavigationPoint")) {
        if (!me_can_be_anchor(w, controller, node)) continue;
        if (last && (number(node, "NetworkID") & mask) != (last & mask)) continue;
        const Vec3 d = minus(w.get_vec(node, "Location"), at);
        const float d2 = d.x*d.x + d.z*d.z + d.y*d.y;
        if (best && !(nearest > d2)) continue;
        best = node;
        nearest = d2;
    }
    return best;
}
}  // namespace amr
