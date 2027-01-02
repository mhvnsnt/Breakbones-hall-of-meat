// The policemen take cover: the natives of TdCover, of CoverLink and of the state Cover of TdAIController.
// All of them are registered together. With one missing, a policeman would enter the state and never leave it.
#include "me_cover.h"

#include "bound_reads.h"
#include "linker.h"
#include "me_navigation.h"
#include "me_parkour.h"
#include "movement.h"
#include "ue_math.h"

#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

namespace amr {
CoverCount me_cover_count;

namespace {
// FRotationMatrix (0x004a0d70), with the products in the order of the PC. The shared rot_axes multiplies the sines first,
// which is a bit away in the last place.
void pc_axes(Rot3 r, float x[3], float y[3], float z[3]) {
    const auto& m = UeMath::get();
    const float sr = m.sin_u(r.roll), sp = m.sin_u(r.pitch), sy = m.sin_u(r.yaw);
    const float cr = m.cos_u(r.roll), cp = m.cos_u(r.pitch), cy = m.cos_u(r.yaw);
    x[0] = cy*cp;               x[1] = cp*sy;               x[2] = sp;
    y[0] = cy*sp*sr - cr*sy;    y[1] = sy*sp*sr + cy*cr;    y[2] = -(cp*sr);
    z[0] = -(cy*cr*sp + sy*sr); z[1] = cy*sr - cr*sy*sp;    z[2] = cp*cr;
}

struct LinkFields {
    explicit LinkFields(Class* type)
        : slots(apt::find_property(type, "Slots")), inner(slots ? prop_inner(slots) : nullptr),
          row(inner ? prop_struct_type(inner) : nullptr), stride(inner ? prop_element_stride(inner) : 0),
          location(type, "Location"), rotation(type, "Rotation"), disabled(type, "bDisabled"),
          invalid(type, "bInvalidCover"), until(type, "IvalidUntilThisTime"), next(type, "NextCoverLink"),
          owner(field("SlotOwner")), type_(field("CoverType")), offset(field("LocationOffset")),
          turn(field("RotationOffset")), fire_left(field("FireLeftPos")), fire_right(field("FireRightPos")),
          lean_left(field("bLeanLeft")), lean_right(field("bLeanRight")), pop_up(field("bCanPopUp")),
          enabled(field("bEnabled")), marker(field("SlotMarker")) {}

    const Property *slots, *inner;
    const Struct* row;
    int32_t stride;
    bound::Vector location;
    bound::Rotation rotation;
    bound::Flag disabled, invalid;
    bound::Scalar until;
    bound::Link next;
    const Property *owner, *type_, *offset, *turn, *fire_left, *fire_right, *lean_left, *lean_right, *pop_up, *enabled,
        *marker;

private:
    const Property* field(const char* name) const {
        const auto* p = apt::find_property(row, name);
        if (row && !p) throw std::runtime_error(std::string("CoverSlot has no field ") + name);
        return p;
    }
};

struct MarkerFields {
    explicit MarkerFields(Class* type) : location(type, "Location"), rotation(type, "Rotation") {}
    bound::Vector location;
    bound::Rotation rotation;
};

// One link and its slots.
struct Link {
    Link(World& world, Object* object) : w(world), link(object), f(bound::bind<LinkFields>(world, object, false)) {
        if (link && link->props && f->slots) std::memcpy(&list, link->props + f->slots->offset, sizeof list);
    }
    // The next link of a search: of the same class, so the same fields.
    void go_to(Object* object) {
        if (object->cls != link->cls) f = bound::bind<LinkFields>(w, object, false);
        link = object;
        list = {};
        if (link->props && f->slots) std::memcpy(&list, link->props + f->slots->offset, sizeof list);
    }
    World& w;
    Object* link;
    std::shared_ptr<const LinkFields> f;
    ScriptArray list{};
    mutable std::shared_ptr<const MarkerFields> marks;  // of the markers of this link, all of one class
    mutable Class* marks_of = nullptr;

    const MarkerFields& mark(Object* m) const {
        if (!marks || marks_of != m->cls) {
            marks = bound::bind<MarkerFields>(w, m, false);
            marks_of = m->cls;
        }
        return *marks;
    }

    int count() const { return list.data ? list.num : 0; }
    bool has(int slot) const { return slot >= 0 && slot < count(); }
    template<class T> T get(int slot, const Property* p) const {
        T v;
        std::memcpy(&v, static_cast<const uint8_t*>(list.data) + size_t(slot) * size_t(f->stride) + p->offset, sizeof v);
        return v;
    }
    bool flag(int slot, const Property* p) const {
        return bool_get(p, static_cast<const uint8_t*>(list.data) + size_t(slot) * size_t(f->stride) + p->offset);
    }
    Object* marker(int slot) const { return has(slot) ? get<Object*>(slot, f->marker) : nullptr; }

    // 0x00ead020
    Vec3 location(int slot, bool use_offset) const {
        const auto at = f->location(w, link);
        if (!has(slot)) return at;
        if (auto* m = use_offset ? nullptr : marker(slot)) return mark(m).location(w, m);
        const auto r = f->rotation(w, link);
        const auto o = get<Vec3>(slot, f->offset);
        float x[3], y[3], z[3];
        pc_axes(r, x, y, z);
        return {at.x + ((z[0]*o.z + y[0]*o.y) + x[0]*o.x), at.y + ((x[1]*o.x + z[1]*o.z) + y[1]*o.y),
                at.z + ((x[2]*o.x + z[2]*o.z) + y[2]*o.y)};
    }

    // 0x00eb09f0
    Rot3 rotation(int slot, bool use_offset) const;

    // 0x00eadeb0
    bool enabled() const {
        if (f->disabled(w, link)) return false;
        for (int i = 0; i < count(); ++i)
            if (flag(i, f->enabled)) return true;
        return false;
    }
};

// 0x0116f1c0. The rows of the matrix are the axes.
Quat pc_quat(Rot3 r) {
    float m[3][3];
    pc_axes(r, m[0], m[1], m[2]);
    const float trace = (m[0][0] + m[1][1]) + m[2][2];
    if (trace > 0.f) {
        const float inv = me_inv_sqrt(trace + 1.f), s = inv*.5f;
        return {(m[1][2] - m[2][1])*s, (m[2][0] - m[0][2])*s, (m[0][1] - m[1][0])*s, 1.f/inv*.5f};
    }
    int i = m[1][1] > m[0][0] ? 1 : 0;
    if (m[2][2] > m[i][i]) i = 2;
    const int j = (i + 1) % 3, k = (j + 1) % 3;
    const float inv = me_inv_sqrt(((m[i][i] - m[j][j]) - m[k][k]) + 1.f), s = inv*.5f;
    float q[4];
    q[i] = 1.f/inv*.5f;
    q[3] = (m[j][k] - m[k][j])*s;
    q[j] = (m[i][j] + m[j][i])*s;
    q[k] = (m[i][k] + m[k][i])*s;
    return {q[0], q[1], q[2], q[3]};
}

int32_t nearest(double v) { return int32_t(std::nearbyint(float(v))); }

// 0x004814e0 and 0x0116f0a0.
Rot3 pc_rotator(Quat q) {
    const float x2 = q.x*2.f, y2 = q.y*2.f, z2 = q.z*2.f;
    const float xx = q.x*x2, xy = q.x*y2, xz = q.x*z2, yy = q.y*y2, yz = q.y*z2, zz = q.z*z2;
    const float wx = q.w*x2, wy = q.w*y2, wz = q.w*z2;
    const double x[3] = {1.f - (zz + yy), wz + xy, xz - wy};
    const double y[3] = {xy - wz, 1.f - (zz + xx), wx + yz};
    const double z[3] = {wy + xz, yz - wx, 1.f - (yy + xx)};
    constexpr double turn = 0.3183098861837907;
    Rot3 r{};
    r.yaw = nearest(detmath::atan2(x[1], x[0])*32768.*turn);
    r.pitch = nearest(detmath::atan2(x[2], detmath::sqrt(x[0]*x[0] + x[1]*x[1]))*32768.*turn);
    float bx[3], by[3], bz[3];
    pc_axes({r.pitch, r.yaw, 0}, bx, by, bz);
    r.roll = nearest(detmath::atan2((z[2]*by[2] + z[1]*by[1]) + z[0]*by[0],
                                    (y[0]*by[0] + y[1]*by[1]) + y[2]*by[2])*32768.*turn);
    return r;
}

Rot3 Link::rotation(int slot, bool use_offset) const {
    const auto own = f->rotation(w, link);
    if (!has(slot)) return own;
    if (auto* m = use_offset ? nullptr : marker(slot)) return mark(m).rotation(w, m);
    return pc_rotator(pc_multiply(pc_quat(own), pc_quat(get<Rot3>(slot, f->turn))));
}

struct CoverFields {
    explicit CoverFields(Class* type)
        : owner(type, "Owner"), link(type, "Link"), previous(type, "PreviousCoverLink"), always(type, "bAlwaysValid"),
          last(type, "LastCoverTime"), ignore(apt::find_property(type, "IgnoreList")), slot(apt::find_property(type, "SlotIdx")),
          previous_slot(apt::find_property(type, "PreviousSlotIdx")) {}
    bound::Link owner, link, previous;
    bound::Flag always;
    bound::Scalar last;
    const Property *ignore, *slot, *previous_slot;

    static int number(Object* o, const Property* p) {
        int32_t v = 0;
        if (o && o->props && p) std::memcpy(&v, o->props + p->offset, sizeof v);
        return v;
    }
};

struct GuardFields {
    explicit GuardFields(Class* type)
        : pawn(type, "Pawn"), enemy(type, "Enemy"), manager(type, "AIManager"), limits(type, "PathLimits"),
          group(type, "ActiveCoverGroup"), detour(type, "bUseCoverDetour") {}
    bound::Link pawn, enemy, manager, limits, group;
    bound::Flag detour;
};

// What the functions of one TdCover share.
struct Cover {
    Cover(World& world, Object* object)
        : w(world), cover(object), f(bound::bind<CoverFields>(world, object, false)), owner(f->owner(world, object)),
          g(bound::bind<GuardFields>(world, owner, false)) {}
    World& w;
    Object* cover;
    std::shared_ptr<const CoverFields> f;
    Object* owner;
    std::shared_ptr<const GuardFields> g;

    // What the enemy, his weapon and the clock give is asked once in a search: no script runs in between.
    template<class T, class F> static T once(std::optional<T>& kept, F&& ask) {
        if (!kept) kept = ask();
        return *kept;
    }
    mutable std::optional<Object*> enemy_is, pawn_is;
    mutable std::optional<Vec3> enemy_at, pawn_at;
    mutable std::optional<float> least, most;
    Vec3 enemy_location() const { return once(enemy_at, [&] { return w.get_vec(enemy(), "Location"); }); }
    Vec3 pawn_location() const { return once(pawn_at, [&] { return w.get_vec(pawn(), "Location"); }); }

    float now() const { return w.get_float(w.world_info(), "TimeSeconds"); }
    Object* enemy() const { return once(enemy_is, [&] { return owner ? g->enemy(w, owner) : nullptr; }); }
    Object* pawn() const { return once(pawn_is, [&] { return owner ? g->pawn(w, owner) : nullptr; }); }

    bool ignored(Object* link, int slot) const;
    bool within_restraints(const Link& link) const;
    float enemy_minimum() const;
    bool direction_valid(const Link& link, int slot) const;
    int direction(const Link& link, int slot) const;
    bool valid(const Link& link, int slot, bool fire) const;
    // A place that is not nearer than `beat` is of no use to the search.
    int quality(const Link& link, int slot, float beat = INFINITY) const;
    // The place that he left less than ten seconds ago.
    bool just_left(Object* link, int slot, float time) const {
        return link == f->previous(w, cover) && slot == f->number(cover, f->previous_slot) &&
               10.f > time - f->last(w, cover);
    }
    bool current(Object* link, int slot) const {
        return link == f->link(w, cover) && slot == f->number(cover, f->slot);
    }
};

Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

Vec3 facing(Rot3 r) {
    float v[3];
    rot_to_vector(r.pitch, r.yaw, v);
    return {v[0], v[1], v[2]};
}

float flat_square(Vec3 a, Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y;
    return y*y + x*x;
}

int int_of(Object* o, const char* field) { return apt::property(o, field).as<int32_t>(PropKind::Int); }

// 0x012d8c30. An entry that has run out leaves the list.
bool Cover::ignored(Object* link, int slot) const {
    const apt::Value list{f->ignore, f->ignore && cover->props ? cover->props + f->ignore->offset : nullptr};
    if (!list.data || !list.array().num) return false;
    auto& array = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(list.data));
    const int stride = prop_element_stride(prop_inner(list.property));
    const float time = now();
    for (int i = 0; i < array.num; ++i) {
        const auto entry = list.element(i);
        if (time - entry.field("StartTimeStamp").as<float>(PropKind::Float) >=
            entry.field("IgnoreTime").as<float>(PropKind::Float)) {
            auto* at = static_cast<uint8_t*>(array.data) + size_t(i) * size_t(stride);
            std::memmove(at, at + stride, size_t(array.num - i - 1) * size_t(stride));
            array_resize(array, array.num - 1, stride);
            --i;
        } else if (entry.field("Link").object() == link && entry.field("Slot").as<int32_t>(PropKind::Int) == slot) {
            return true;
        }
    }
    return false;
}

// ATdCoverGroup::Contains (0x0122e400), ACoverGroup::Contains (0x00eb9c40).
bool group_contains(Object* group, Object* link) {
    for (const char* field : {"CoverLinkRefs", "GeneratedCoverLinkRefs"}) {
        const auto list = apt::property(group, field);
        if (!list.data) continue;
        for (int i = 0; i < list.array().num; ++i)
            if (list.element(i).field("Nav").object() == link) return true;
    }
    return false;
}

// 0x012d8520
bool Cover::within_restraints(const Link& link) const {
    auto* body = pawn();
    if (!link.link || !body) return false;
    if (auto* anchor = w.get_object(body, "Anchor")) {
        auto* marker = link.marker(0);  // the PC reads it without a test
        const int mask = int_of(owner, "PathNetworkMask");
        if (!marker || (int_of(anchor, "NetworkID") & mask) != (int_of(marker, "NetworkID") & mask)) return false;
    }
    if (auto* group = g->group(w, owner); group && !group_contains(group, link.link)) return false;
    auto* limits = g->limits(w, owner);
    return !limits || me_inside_path_limits(w, limits, link.f->location(w, link.link));
}

// 0x012d8a30
float Cover::enemy_minimum() const {
    const auto v = w.get_vec(enemy(), "Velocity");
    const double distance = detmath::sqrt(double(v.x)*v.x + double(v.y)*v.y)*1.5;
    return 500. >= distance ? 500.f : float(distance);
}

// 0x012d8610. One of the sides to lean to must look at the enemy.
bool Cover::direction_valid(const Link& link, int slot) const {
    if (!link.link || !link.has(slot)) return false;
    const auto& f = *link.f;
    const auto type = link.get<uint8_t>(slot, f.type_);
    if (!type || ((type == 2 || type == 3) && !link.flag(slot, f.pop_up))) return false;
    auto* target = enemy();
    if (!target) return false;  // the PC reads it without a test
    const auto d = me_safe_normal(minus(enemy_location(), link.location(slot, false)), true);
    auto turn = link.rotation(slot, false);
    const auto looks = [&](Rot3 r) {
        const auto v = me_safe_normal(facing(r));
        return (v.z*d.z + v.y*d.y) + v.x*d.x > 0.f;
    };
    if (link.flag(slot, f.lean_left)) {
        turn.yaw -= 16384;
        if (looks(turn)) return true;
    }
    if (!link.flag(slot, f.lean_right)) return false;
    // The PC adds the quarter to the yaw that the other side has already turned.
    turn.yaw += 16384;
    return looks(turn);
}

// 0x012d8a90: 0 none, 1 right, 2 left, 3 up.
int Cover::direction(const Link& link, int slot) const {
    if (!link.link || !link.has(slot)) return 0;
    const auto& f = *link.f;
    if (link.get<uint8_t>(slot, f.type_) != 1) return link.flag(slot, f.pop_up) ? 3 : 0;
    const auto to = minus(w.get_vec(g->manager(w, owner), "LastSeenHeadLocation"), link.location(slot, false));
    // 0x0116e670
    const int seen = nearest(detmath::atan2(double(to.y), double(to.x))*65535.*0.15915494309189535) & 0xffff;
    const int own = link.rotation(slot, false).yaw & 0xffff;
    const bool on_right = std::abs(seen - own) > 0x8000 ? seen < own : seen > own;
    const bool left = link.flag(slot, f.lean_left), right = link.flag(slot, f.lean_right);
    if (left && !on_right) return 2;
    return right && (on_right || left) ? 1 : 0;
}

// ATdAIManager::GetNumberOfFriendsWithinRadius2D (0x012466e0), as a question.
bool friend_near(World& w, Object* manager, Object* self, Vec3 at, float radius) {
    const auto list = apt::property(manager, "AIControllers");
    if (!list.data) return false;
    for (int i = 0; i < list.array().num; ++i) {
        auto* other = list.element(i).object();
        auto* pawn = other && other != self ? w.get_object(other, "Pawn") : nullptr;
        if (!pawn) continue;
        const auto p = w.get_vec(pawn, "Location");
        const float x = p.x - at.x, y = p.y - at.y;
        if (radius*radius > x*x + y*y) return true;
    }
    return false;
}

// 0x012d8cc0. The place of the enemy that the script gives is not read. All the tests must hold and none of them changes
// anything, so the cheap ones come first here; the PC starts with the claim and the restraints.
bool Cover::valid(const Link& link, int slot, bool fire) const {
    if (f->always(w, cover)) return true;
    auto* target = enemy();
    if (!link.link || !target || !link.marker(slot)) return false;
    const auto at = link.location(slot, false);
    const auto to = minus(enemy_location(), at);
    const float distance = float(detmath::sqrt(double(to.y*to.y + to.x*to.x)));
    if (once(least, [&] { return enemy_minimum(); }) > distance) return false;
    const auto d = me_safe_normal(to, true);
    const auto v = facing(link.rotation(slot, false));
    const auto n = me_normal(v, (v.z*v.z + v.x*v.x) + v.y*v.y);
    if ((fire ? .8f : .85f) > (n.z*d.z + n.y*d.y) + n.x*d.x) return false;
    if (distance > once(most, [&] { return me_bot_combat_distance(w, owner); }) && !g->limits(w, owner)) return false;
    return direction_valid(link, slot) && me_cover_claim_valid(w, link.link, owner, slot) && within_restraints(link) &&
           !friend_near(w, g->manager(w, owner), owner, at, 50.f);
}

// 0x012d9090: 0 no, 3 the best.
int Cover::quality(const Link& link, int slot, float beat) const {
    ++me_cover_count.qualities;
    auto* target = enemy();
    auto* body = pawn();
    if (!link.link || !target || !body || ignored(link.link, slot)) return 0;
    const auto s = link.location(slot, false), p = pawn_location(), e = enemy_location();
    // The PC asks these after `valid`: the answer is the same.
    if (std::fabs(double(s.z) - p.z) > 150. || !(beat > flat_square(p, s)) || !valid(link, slot, false)) return 0;
    const auto length = [](double x, double y) { return detmath::sqrt(x*x + y*y); };
    if (!direction(link, slot)) return 0;
    const double sx = double(s.x) - p.x, sy = double(s.y) - p.y, ex = double(e.x) - p.x, ey = double(e.y) - p.y;
    const double ps_wide = length(sx, sy), pe_wide = length(ex, ey);
    const float ps = float(ps_wide), pe = float(pe_wide), se = float(length(double(e.x) - s.x, double(e.y) - s.y));
    struct Flat { float x, y; };
    const auto unit = [](Flat v, double wide, float size) {
        if (wide == 0.) return v;
        const float inv = 1.f/size;
        return Flat{inv*v.x, inv*v.y};
    };
    const Flat to_slot{float(sx), float(sy)}, to_enemy{float(ex), float(ey)};
    const auto us = unit(to_slot, ps_wide, ps), ue = unit(to_enemy, pe_wide, pe);
    const float detour = g->detour(w, owner) ? ((ps + se) - pe)/pe*100.f : 0.f;
    if (detour > 70.f) return 0;
    if (ue.y*to_slot.y + to_slot.x*ue.x > pe) return 0;  // behind the enemy
    if (.5f > us.y*ue.y + us.x*ue.x || detour > 45.f) return 1;
    return ps > pe || detour > 15.f ? 2 : 3;
}
}  // namespace

Vec3 me_cover_slot_location(World& w, Object* link, int slot, bool use_offset) {
    return Link(w, link).location(slot, use_offset);
}

Rot3 me_cover_slot_rotation(World& w, Object* link, int slot, bool use_offset) {
    return Link(w, link).rotation(slot, use_offset);
}

// ACoverLink::IsValidClaim (0x00eae330) and ACoverSlotMarker::IsValidClaim (0x00ebcef0), without the tests of the team and
// of the slots that overlap: TdCover::IsCoverValid, its only caller, skips both.
bool me_cover_claim_valid(World& w, Object* object, Object* controller, int slot) {
    const Link asked(w, object);
    auto* marker = object ? asked.marker(slot) : nullptr;
    if (!marker || !controller) return false;
    const auto owning = apt::property(marker, "OwningSlot");
    auto* owner_link = owning.field("Link").object();
    const int index = owning.field("SlotIdx").as<int32_t>(PropKind::Int);
    if (!owner_link) return false;
    const Link link(w, owner_link);
    if (!link.enabled() || !link.has(index) || !link.flag(index, link.f->enabled)) return false;
    auto* holder = link.get<Object*>(index, link.f->owner);
    // Another live holder keeps his place: a policeman may never take it (0x00b5f780).
    if (holder && holder != controller && !w.get_bool(holder, "bDeleteMe")) return false;
    return !w.get_bool(marker, "bBlocked");
}

bool me_cover_valid(World& w, Object* cover, Object* link, int slot, bool fire) {
    return Cover(w, cover).valid(Link(w, link), slot, fire);
}

int me_cover_quality(World& w, Object* cover, Object* link, int slot) {
    return Cover(w, cover).quality(Link(w, link), slot);
}

// 0x012d9440
Object* me_closest_cover(World& w, Object* object, int& slot) {
    ++me_cover_count.searches;
    slot = 0;
    const Cover cover(w, object);
    auto* body = cover.pawn();
    if (!body) return nullptr;
    const auto from = w.get_vec(body, "Location");
    const float now = cover.now();
    Object* best = nullptr;
    int most = 0;
    float nearest_yet = 1e9f;
    auto* o = w.get_object(w.world_info(), "CoverList");
    Link link(w, o);
    while (o) {
        for (int i = 0; i < link.count(); ++i) {
            ++me_cover_count.slots;
            if (link.f->invalid(w, o) || link.f->until(w, o) > now || cover.current(o, i) || cover.just_left(o, i, now))
                continue;
            // With a place of the best quality in hand, only a nearer one counts.
            const int q = cover.quality(link, i, most == 3 ? nearest_yet : INFINITY);
            if (!q) continue;
            const float d2 = flat_square(from, link.location(i, false));
            if (q < most || (q == most && !(nearest_yet > d2))) continue;
            best = o;
            slot = i;
            nearest_yet = d2;
            most = q;
        }
        o = link.f->next(w, o);
        if (o) link.go_to(o);
    }
    return best;
}

namespace {
void slot_location(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int slot = vm.get_int(f);
    const bool offset = vm.get_bool(f);
    vm.finish(f);
    const auto v = me_cover_slot_location(*vm.world, self, slot, offset);
    if (r) std::memcpy(r, &v, sizeof v);
}

void slot_rotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int slot = vm.get_int(f);
    const bool offset = vm.get_bool(f);
    vm.finish(f);
    const auto v = me_cover_slot_rotation(*vm.world, self, slot, offset);
    if (r) std::memcpy(r, &v, sizeof v);
}

// 0x00ead1a0. Action 4 is the right side. The place is stored in the world.
void slot_fire_location(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int slot = vm.get_int(f);
    const uint8_t action = vm.get_byte(f);
    vm.finish(f);
    const Link link(*vm.world, self);
    Vec3 v{};
    if (link.has(slot)) v = link.get<Vec3>(slot, action == 4 ? link.f->fire_right : link.f->fire_left);
    if (r) std::memcpy(r, &v, sizeof v);
}

void find_closest(Vm& vm, Frame& f, Object* self, uint8_t*) {
    alignas(16) uint8_t spare[16]{};
    auto* link = vm.get_ref(f, spare);
    auto* slot = vm.get_ref(f, spare + 8);
    vm.finish(f);
    int index = 0;
    auto* best = me_closest_cover(*vm.world, self, index);
    if (link) std::memcpy(link, &best, sizeof best);
    const int32_t value = index;
    if (slot) std::memcpy(slot, &value, sizeof value);
}

struct Asked { Object* link; int slot; };
Asked link_and_slot(Vm& vm, Frame& f) {
    auto* link = vm.get_object(f);
    const int slot = vm.get_int(f);
    vm.finish(f);
    return {link, slot};
}

void cover_quality(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const auto a = link_and_slot(vm, f);
    const int q = me_cover_quality(*vm.world, self, a.link, a.slot);
    if (r) *r = uint8_t(q);
}

void cover_valid(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 enemy{};
    vm.get_struct(f, &enemy, sizeof enemy);
    auto* link = vm.get_object(f);
    const int slot = vm.get_int(f);
    const bool fire = vm.get_bool(f);
    vm.finish(f);
    const bool yes = me_cover_valid(*vm.world, self, link, slot, fire);
    if (r) put_bool(r, yes);
}

void within_restraints(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    auto* link = vm.get_object(f);
    vm.finish(f);
    if (r) put_bool(r, Cover(*vm.world, self).within_restraints(Link(*vm.world, link)));
}

void enemy_minimum(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    const float d = Cover(*vm.world, self).enemy_minimum();
    if (r) std::memcpy(r, &d, sizeof d);
}

void direction_valid(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const auto a = link_and_slot(vm, f);
    if (r) put_bool(r, Cover(*vm.world, self).direction_valid(Link(*vm.world, a.link), a.slot));
}

void direction(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const auto a = link_and_slot(vm, f);
    if (r) *r = uint8_t(Cover(*vm.world, self).direction(Link(*vm.world, a.link), a.slot));
}

void should_ignore(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const auto a = link_and_slot(vm, f);
    const bool yes = Cover(*vm.world, self).ignored(a.link, a.slot);
    if (r) put_bool(r, yes);
}

// 0x012d82f0
void reclaim(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const auto a = link_and_slot(vm, f);
    const Cover cover(*vm.world, self);
    if (r) put_bool(r, cover.current(a.link, a.slot) || cover.just_left(a.link, a.slot, cover.now()));
}

// SetCoverAction (0x011e7ca0), latent action 3055. Its poll (0x011e7cc0) asks the script until the action is done.
void set_cover_action(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    const uint8_t action = vm.get_byte(f);
    vm.finish(f);
    auto& w = *vm.world;
    w.set_byte(w.get_object(bot, "CoverController"), "PendingCoverAction", action);
    auto& state = vm.state_of(bot);
    state.latent_id = 3055;
    state.latent = [&w, bot](float) {
        auto* cover = w.get_object(bot, "CoverController");
        const uint8_t pending = w.get_byte(cover, "PendingCoverAction");
        bool done = false;
        const bool ran = w.event_parms(cover, "PerformCoverAction",
            [&](Function* fn, uint8_t* parms) {
                if (auto* p = fn->find_prop(names().make("CoverAction"))) parms[p->offset] = pending;
            },
            [&](Function* fn, const uint8_t* parms) {
                if (auto* p = fn->return_prop) done = bool_get(p, parms + p->offset);
            });
        // Without a controller, or after a script error, he must not wait forever.
        return done || !ran;
    };
}

// 0x011e9d50. No piece of the way may turn its back on the enemy by more than 120 degrees.
void valid_cover_path(Vm& vm, Frame& f, Object* bot, uint8_t* r) {
    vm.finish(f);
    auto& w = *vm.world;
    const auto route = apt::property(bot, "RouteCache");
    const auto enemy = w.get_vec(bot, "EnemyDir2D");
    bool good = true;
    auto* node = route.data ? route.element(0).object() : nullptr;
    for (int i = 1; good && node && i < route.array().num; ++i) {
        auto* next = route.element(i).object();
        if (!next) break;
        const auto d = me_safe_normal(minus(w.get_vec(next, "Location"), w.get_vec(node, "Location")), true);
        good = !(-.5f > (enemy.z*d.z + enemy.y*d.y) + enemy.x*d.x);
        node = next;
    }
    if (r) put_bool(r, good);
}

// 0x011e7f90
void suppressed(Vm& vm, Frame& f, Object* bot, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, 0.f > vm.world->get_float(bot, "Suppression"));
}
// AGameInfo::IsTdPaused (0x00eedee0): the clock of the world runs at the speed of the pause. Only the end of a cover asks.
void td_paused(Vm& vm, Frame& f, Object* game, uint8_t* r) {
    vm.finish(f);
    auto& w = *vm.world;
    if (r) put_bool(r, w.get_float(w.world_info(), "TimeDilation") == w.get_float(game, "PauseGameSpeed"));
}

void group_holds(Vm& vm, Frame& f, Object* group, uint8_t* r) {
    auto* link = vm.get_object(f);
    vm.finish(f);
    if (r) put_bool(r, link && group_contains(group, link));
}

// CoverGroup and TdCoverGroup, EnableGroup (0x00ebd230, 0x0122db30), DisableGroup (0x00ebd320, 0x0122dbe0) and ToggleGroup
// (0x00ebd410, 0x0122dc90). A link that the level names hears it from its script, a generated one only gets the flag. An
// entry without a link leaves the list.
enum class Group { Enable, Disable, Toggle };
template<Group order>
void switch_group(Vm& vm, Frame& f, Object* group, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    for (const char* field : {"CoverLinkRefs", "GeneratedCoverLinkRefs"}) {
        const auto list = apt::property(group, field);
        if (!list.data) continue;
        auto& rows = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(list.data));
        const int stride = prop_element_stride(prop_inner(list.property));
        for (int i = 0; i < rows.num;) {
            auto* link = list.element(i).field("Nav").object();
            if (!link || !apt::is_a(link, "CoverLink")) {
                auto* at = static_cast<uint8_t*>(rows.data) + i * stride;
                std::memmove(at, at + stride, size_t(rows.num - i - 1) * stride);
                array_resize(rows, rows.num - 1, stride);
                continue;
            }
            const bool off = order == Group::Toggle ? !w.get_bool(link, "bDisabled") : order == Group::Disable;
            if (field[0] == 'G') w.set_bool(link, "bDisabled", off);
            else w.event_parms(link, "SetDisabled", [off](Function* fn, uint8_t* parms) {
                for (auto* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Bool) return bool_set(p, parms + p->offset, off);
            }, {});
            ++i;
        }
    }
}
}  // namespace

void register_me_cover_natives(Vm& vm) {
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"Engine.CoverLink.GetSlotLocation", slot_location},
        {"Engine.CoverLink.GetSlotRotation", slot_rotation},
        {"Engine.CoverLink.GetSlotFireLocation", slot_fire_location},
        {"TdGame.TdCover.FindClosestUsableCover", find_closest},
        {"TdGame.TdCover.GetCoverQuality", cover_quality},
        {"TdGame.TdCover.IsCoverValid", cover_valid},
        {"TdGame.TdCover.IsWithinRestraints", within_restraints},
        {"TdGame.TdCover.GetMinimumEnemyCoverDistance", enemy_minimum},
        {"TdGame.TdCover.HasValidCoverDirection", direction_valid},
        {"TdGame.TdCover.SelectCoverDirectionInternal", direction},
        {"TdGame.TdCover.ShouldIgnore", should_ignore},
        {"TdGame.TdCover.AttemptReclaimCover", reclaim},
        {"TdGame.TdAIController.SetCoverAction", set_cover_action},
        {"TdGame.TdAIController.HaveAValidCoverPath", valid_cover_path},
        {"TdGame.TdAIController.WeAreSuppressed", suppressed},
        {"Engine.GameInfo.IsTdPaused", td_paused},
        {"Engine.CoverGroup.EnableGroup", switch_group<Group::Enable>},
        {"Engine.CoverGroup.DisableGroup", switch_group<Group::Disable>},
        {"Engine.CoverGroup.ToggleGroup", switch_group<Group::Toggle>},
        {"Engine.CoverGroup.Contains", group_holds},
        {"TdGame.TdCoverGroup.EnableGroup", switch_group<Group::Enable>},
        {"TdGame.TdCoverGroup.DisableGroup", switch_group<Group::Disable>},
        {"TdGame.TdCoverGroup.ToggleGroup", switch_group<Group::Toggle>},
        {"TdGame.TdCoverGroup.Contains", group_holds},
    };
    for (const auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
}
}  // namespace amr
