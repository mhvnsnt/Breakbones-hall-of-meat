#pragma once

#include "host_checks.h"
#include "particle_source.h"
#include "world.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace amr {

// Find by name again each field that the ticks of the HUD effects, the voices, the weapons and the flares read:
// ME_WORLD_TICKS_SLOW=1, world_ticks_slow.flag.
inline bool world_ticks_slow = std::getenv("ME_WORLD_TICKS_SLOW") != nullptr;
// The same for the heads of the policemen and the strength of a bone control, and compare the names of the bones each time:
// ME_HEAD_FOCUS_SLOW=1, head_focus_bind_slow.flag.
inline bool head_focus_bind_slow = std::getenv("ME_HEAD_FOCUS_SLOW") != nullptr;
// Look at every node of her two trees for the slots that a scene writes in:
// ME_SCENE_SLOTS_SLOW=1, scene_slots_slow.flag.
inline bool scene_slots_slow = std::getenv("ME_SCENE_SLOTS_SLOW") != nullptr;

// The same for the spread of the shots of the policemen and the distances they fight at:
// ME_GUARD_TICKS_SLOW=1, guard_ticks_slow.flag.
inline bool guard_ticks_slow = std::getenv("ME_GUARD_TICKS_SLOW") != nullptr;
// The same for the test of the move that a policeman is in, and ask twice whether he is on his way into a crouch:
// ME_MOVE_TEST_SLOW=1, move_test_slow.flag.
inline bool move_test_slow = std::getenv("ME_MOVE_TEST_SLOW") != nullptr;

struct FieldWant {
    const char* name;
    PropKind kind;
};

// Where a field lies in the objects of one class.
struct FieldAt {
    const Property* prop = nullptr;
    int32_t offset = 0;
    uint32_t mask = 0;
    bool watched = false;

    template<class T>
    T read(const Object* o) const {
        T value;
        std::memcpy(&value, o->props + offset, sizeof value);
        return value;
    }
    float number(const Object* o) const { return read<float>(o); }
    Object* link(const Object* o) const { return read<Object*>(o); }
    bool flag(const Object* o) const { return (read<uint32_t>(o) & mask) != 0; }
    template<class T>
    void set(World& w, Object* o, const T& value) const {
        std::memcpy(o->props + offset, &value, sizeof value);
        if (watched) w.stored(o, prop);
    }
    void set_flag(World& w, Object* o, bool value) const {
        const auto old = read<uint32_t>(o), now = value ? old | mask : old & ~mask;
        if (now == old) return;
        std::memcpy(o->props + offset, &now, sizeof now);
        if (watched) w.stored(o, prop);
    }
};

inline bool field_is(const Property* p, PropKind kind) {
    return p && (p->pk == kind || (kind == PropKind::Object && p->pk == PropKind::Component));
}

// The fields that a native reads, found once for each class. A class that lacks one, or has it with another type, has no row:
// the caller then asks by name, which also makes a missing name at the same moment as before.
template<size_t N>
class FieldRows {
public:
    using Row = std::array<FieldAt, N>;
    explicit constexpr FieldRows(const std::array<FieldWant, N>& wants) : wants_(wants) {}

    // Valid until a class is freed, so ask again after a script.
    const FieldAt* of(World& w, const Object* o, bool slow) {
        if (slow || !o || !o->props) return nullptr;
        if (generation_ != class_generation()) {
            kept_.clear();
            last_ = nullptr;
            generation_ = class_generation();
        }
        if (!last_ || last_->cls != o->cls) last_ = find(o->cls);
#if ME_HOST_CHECKS
        check(w, o);
#endif
        return last_->whole ? last_->fields.data() : nullptr;
    }

    const char* name(size_t i) const { return wants_[i].name; }

private:
    struct Kept {
        const Class* cls;
        bool whole = true;
        Row fields;
    };
    const Kept* find(const Class* cls) {
        for (const auto& kept : kept_)
            if (kept->cls == cls) return kept.get();
        auto kept = std::make_unique<Kept>();
        kept->cls = cls;
        for (size_t i = 0; i < N; ++i) {
            const auto* p = apt::find_property(cls, wants_[i].name);
            if (!field_is(p, wants_[i].kind)) {
                kept->whole = false;
                break;
            }
            kept->fields[i] = {p, p->offset, p->bool_mask, p->watched};
        }
        kept_.push_back(std::move(kept));
        return kept_.back().get();
    }
#if ME_HOST_CHECKS
    // ME_CHECK_FIELD_ROWS=1: find each field by name as well, at every use.
    void check(World& w, const Object* o) const {
        static const bool on = std::getenv("ME_CHECK_FIELD_ROWS") != nullptr;
        if (!on || !last_->whole) return;
        static struct Audit {
            unsigned long long fields = 0;
            ~Audit() { if (fields) std::fprintf(stderr, "ME_CHECK_FIELD_ROWS fields=%llu differences=0\n", fields); }
        } audit;
        for (size_t i = 0; i < N; ++i) {
            const auto* p = w.prop_of(const_cast<Object*>(o), wants_[i].name);
            const auto& at = last_->fields[i];
            ++audit.fields;
            if (p != at.prop || !field_is(p, wants_[i].kind) || p->offset != at.offset || p->bool_mask != at.mask || p->watched != at.watched)
                throw std::logic_error(std::string("stale field row: ") + wants_[i].name + " of " + o->path());
        }
    }
#endif

    std::array<FieldWant, N> wants_;
    std::vector<std::unique_ptr<Kept>> kept_;
    const Kept* last_ = nullptr;
    uint64_t generation_ = 0;
};

// One object and the places of its fields, or its names when there is no row.
template<size_t N>
struct FieldView {
    World& w;
    Object* o;
    FieldRows<N>& rows;
    const FieldAt* at;
    bool slow;

    FieldView(FieldRows<N>& all, World& world, Object* object, bool by_name)
        : w(world), o(object), rows(all), at(all.of(world, object, by_name)), slow(by_name) {}
    // After a script, which can free a class.
    void renew() { at = rows.of(w, o, slow); }
    explicit operator bool() const { return o != nullptr; }
    float number(int i) const { return at ? at[i].number(o) : w.get_float(o, rows.name(size_t(i))); }
    bool flag(int i) const { return at ? at[i].flag(o) : w.get_bool(o, rows.name(size_t(i))); }
    uint8_t byte(int i) const { return at ? at[i].template read<uint8_t>(o) : w.get_byte(o, rows.name(size_t(i))); }
    int32_t whole(int i) const {
        return at ? at[i].template read<int32_t>(o) : apt::property(o, rows.name(size_t(i))).template as<int32_t>(PropKind::Int);
    }
    Object* link(int i) const { return at ? at[i].link(o) : w.get_object(o, rows.name(size_t(i))); }
    Vec3 place(int i) const { return at ? at[i].template read<Vec3>(o) : w.get_vec(o, rows.name(size_t(i))); }
    Rot3 turn(int i) const { return at ? at[i].template read<Rot3>(o) : w.get_rot(o, rows.name(size_t(i))); }
    void set(int i, float v) const { at ? at[i].set(w, o, v) : w.set_float(o, rows.name(size_t(i)), v); }
    void set(int i, bool v) const { at ? at[i].set_flag(w, o, v) : w.set_bool(o, rows.name(size_t(i)), v); }
    void set(int i, const Vec3& v) const { at ? at[i].set(w, o, v) : w.set_vec(o, rows.name(size_t(i)), v); }
    void set(int i, const Rot3& v) const { at ? at[i].set(w, o, v) : w.set_rot(o, rows.name(size_t(i)), v); }
    // A whole number that nobody watches.
    void put(int i, int32_t v) const {
        const auto* p = at ? at[i].prop : w.prop_of(o, rows.name(size_t(i)));
        if (p && p->pk == PropKind::Int && o->props) std::memcpy(o->props + p->offset, &v, sizeof v);
    }
};

}  // namespace amr
