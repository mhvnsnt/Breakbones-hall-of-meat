#include "arrival_timing.h"
#include "decode_ahead.h"
#include "engine_clock.h"
#include "activation_timing.h"
#include "step_watch.h"
#include "activation_bundle.h"
// Level streaming (streaming.h).
#include "streaming.h"
#include "native_retention.h"
#include "actor_collision.h"
#include "audio_runtime.h"
#include "animtree.h"
#include "particle_life.h"
#include "particle_source.h"
#include "movement.h"
#include "level_collision.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "instance.h"
#include "me_scene_lamps.h"
#include "kismet.h"
#include "matinee.h"
#include "player.h"
#include "props.h"
#include "host_checks.h"
#include "ue_math.h"
#include "world.h"
#include "nav/navigation.h"

namespace amr {
namespace {

class ScopedFlag {
public:
    explicit ScopedFlag(bool& flag) : flag_(flag), previous_(flag) { flag_ = true; }
    ~ScopedFlag() { flag_ = previous_; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
private:
    bool& flag_;
    bool previous_;
};

int compare_package_names(std::string_view a, std::string_view b) noexcept {
    const auto fold = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    const size_t common = std::min(a.size(), b.size());
    for (size_t i = 0; i < common; ++i) {
        const int diff = fold(a[i]) - fold(b[i]);
        if (diff) return diff;
    }
    return (a.size() > b.size()) - (a.size() < b.size());
}

auto find_package_name(const std::vector<std::string>& list, std::string_view name) {
    return std::find_if(list.begin(), list.end(), [&](const auto& entry) {
        return compare_package_names(entry, name) == 0;
    });
}

uint64_t wall_us() {
    return engine_clock_us();
}

std::string format(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return std::string();
    return std::string(buf, size_t(n) < sizeof buf ? size_t(n) : sizeof buf - 1);
}

bool get_bool(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return false;
    Property* p = o->cls->find_prop(names().make(name));
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}
void set_bool(Object* o, const char* name, bool v) {
    if (!o || !o->props || !o->cls) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
float get_float(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return 0.f;
    Property* p = o->cls->find_prop(names().make(name));
    float v = 0.f;
    if (p && p->pk == PropKind::Float) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
Name descriptor_name(const Object* o, const Property* p) {
    if (!o || !o->props || !o->cls || !p || p->pk != PropKind::Name ||
        o->cls->find_prop(p->name) != p) return {};
    Name v;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
Object* get_object(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return nullptr;
    Property* p = o->cls->find_prop(names().make(name));
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
void set_object(Object* o, const char* name, Object* v) {
    if (!o || !o->props || !o->cls) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Object) return;
    std::memcpy(o->props + p->offset, &v, sizeof v);
    note_reference(o, v);
}
Vec3 get_vec(Object* o, const char* name) {
    Vec3 v{};
    if (!o || !o->props || !o->cls) return v;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
Rot3 get_rot(Object* o, const char* name) {
    Rot3 v{};
    if (!o || !o->props || !o->cls) return v;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

ObjKind kind_of_class_name(const std::string& c, PropKind* pk) {
    *pk = prop_kind_from_class(c);
    if (*pk != PropKind::None) return ObjKind::Property;
    if (c == "Class") return ObjKind::Class;
    if (c == "Function") return ObjKind::Function;
    if (c == "State") return ObjKind::State;
    if (c == "ScriptStruct") return ObjKind::ScriptStruct;
    if (c == "Enum") return ObjKind::Enum;
    if (c == "Const") return ObjKind::Const;
    if (c == "Package") return ObjKind::Package;
    return ObjKind::Object;
}

// A tagged property list whose object references resolve through this linker.
// The code mirrors instance.cpp's Instancer: defaults come from the archetype
// or the class CDO, the body header is read, and the tagged list may follow a
// 4/8/12/16-byte subobject template record on components.
class StreamInstancer {
public:
    StreamInstancer(Linker& lk, StreamingStats* stats, const Package* local = nullptr)
        : lk_(lk), stats_(stats), local_(local) {}

    bool ensure(Object* o, int depth);
    int objects() const { return objects_; }
    bool predicting = false;
    bool same_defaults() const {
        for (const auto& pair : templates_)
            if (!pair.second.matches(*pair.first)) return false;
        return true;
    }

private:
    bool build(Object* o, int depth);
    bool parse_list(Object* o, size_t after, const Reader& body, uint8_t* buf,
                    const Struct* src_cls, const uint8_t* src, size_t* ended);
    bool parse_body(Object* o, uint8_t* buf, const Struct* src_cls, const uint8_t* src);
    void reset_value(Struct* cls, uint8_t* buf, const Struct* src_cls, const uint8_t* src, bool fresh = false);
    void copy_from(const Struct* src_cls, const Struct* dst_cls, uint8_t* dst, const uint8_t* src);

    Linker& lk_;
    StreamingStats* stats_;
    const Package* local_;
    struct CopyOp {
        Property* property;
        int32_t offset;
        int32_t bytes;
        uint32_t mask = 0;
    };
    std::unordered_map<const Struct*, std::vector<CopyOp>> copies_;
    // A script can edit a class default without changing the linker's revision.
    // Copy only the external templates actually used by private instancing.
    struct Template {
        Class* cls;
        std::vector<uint8_t> bytes;
        explicit Template(const Object& o) : cls(o.cls) {
            if (!o.props) return;
            bytes.resize(std::max(1, o.props_size));
            struct_copy(cls, bytes.data(), o.props);
        }
        ~Template() { if (!bytes.empty()) struct_destroy(cls, bytes.data()); }
        Template(const Template&) = delete;
        bool matches(const Object& o) const {
            if (o.cls != cls || (o.lifetime & (kMayLeave | kMayDie | kHolder))) return false;
            if (bytes.empty() || !o.props) return bytes.empty() && !o.props;
            for (const auto* p : cls->all_props) {
                if (p->offset < 0) continue;
                const auto stride = prop_element_stride(p);
                for (int i = 0; i < std::max(1, p->array_dim); ++i) {
                    const auto off = p->offset + i * stride;
                    if (!prop_identical_elem(p, bytes.data() + off, o.props + off)) return false;
                }
            }
            return true;
        }
    };
    std::unordered_map<const Object*, Template> templates_;
    std::unordered_map<Object*, int> state_;
    int objects_ = 0;
    bool departing_ = false;  // the object being built took a reference that can leave first
};

bool StreamInstancer::ensure(Object* o, int depth) {
    if (!o || o->kind != ObjKind::Object) return false;
    // Objects instantiated with the startup packages keep their property
    // storage: rebuilding an archetype from a released package would replace
    // its values with defaults.
    if (predicting && o->package != local_) {
        if ((o->lifetime & (kMayLeave | kMayDie | kHolder)) || (o->props && !o->cls))
            throw std::runtime_error("transient template");
        templates_.try_emplace(o, *o);
    }
    if (o->props) return true;
    if (local_ && o->package != local_) return false;
    auto it = state_.find(o);
    if (it != state_.end()) return it->second == 2 && o->props != nullptr;
    if (depth > 40) return false;
    state_[o] = 1;
    const bool ok = build(o, depth);
    state_[o] = 2;
    return ok && o->props != nullptr;
}

void StreamInstancer::copy_from(const Struct* src_cls, const Struct* dst_cls, uint8_t* dst,
                                const uint8_t* src) {
    if (!src_cls || !dst_cls || !dst || !src) return;
    // Compile contiguous byte copies and packed bool masks once per layout.
    // Leave padding untouched and use the property copier for owned values.
    if (src_cls == dst_cls) {
        auto [it, added] = copies_.try_emplace(src_cls);
        auto& plan = it->second;
        if (added) {
            for (auto* p : src_cls->all_props) {
                if (!p || p->offset < 0) continue;
                const int32_t es = prop_element_stride(p);
                if (es <= 0 || int64_t(p->offset) + int64_t(es) * std::max(p->array_dim, 1) >
                               dst_cls->props_size) continue;
                if (p->pk == PropKind::Bool && es == 4 && p->array_dim == 1) {
                    const uint32_t mask = p->bool_mask ? p->bool_mask : 1u;
                    if (!plan.empty() && plan.back().mask && plan.back().offset == p->offset)
                        plan.back().mask |= mask;
                    else plan.push_back({nullptr, p->offset, 0, mask});
                    continue;
                }
                const auto* sub = p->pk == PropKind::Struct ? prop_struct_type(p) : nullptr;
                const bool plain_struct = sub && sub->kind == ObjKind::ScriptStruct &&
                    static_cast<const ScriptStruct*>(sub)->trivial_copy && sub->props_size == es;
                const bool scalar = p->pk == PropKind::Byte || p->pk == PropKind::Int ||
                    p->pk == PropKind::Float || p->pk == PropKind::Name || p->pk == PropKind::Object ||
                    p->pk == PropKind::Class || p->pk == PropKind::Component || p->pk == PropKind::Map;
                if (plain_struct || (scalar && p->array_dim <= 1)) {
                    const int bytes = es * std::max(p->array_dim, 1);
                    if (!plan.empty() && plan.back().bytes &&
                        plan.back().offset + plan.back().bytes == p->offset) plan.back().bytes += bytes;
                    else plan.push_back({nullptr, p->offset, bytes});
                    continue;
                }
                plan.push_back({p, p->offset, 0});
            }
        }
        for (const auto& op : plan) {
            if (op.property) prop_copy(op.property, dst + op.offset, src + op.offset);
            else if (op.mask) {
                uint32_t from, to;
                std::memcpy(&from, src + op.offset, sizeof from);
                std::memcpy(&to, dst + op.offset, sizeof to);
                to = (to & ~op.mask) | (from & op.mask);
                std::memcpy(dst + op.offset, &to, sizeof to);
            } else std::memcpy(dst + op.offset, src + op.offset, size_t(op.bytes));
        }
        return;
    }
    const int32_t limit = dst_cls->props_size;
    for (Property* p : src_cls->all_props) {
        if (!p || p->offset < 0) continue;
        const int32_t es = prop_element_stride(p);
        if (es <= 0) continue;
        const int64_t need = int64_t(p->offset) + int64_t(es) * std::max(p->array_dim, 1);
        if (need > limit) continue;
        prop_copy(p, dst + p->offset, src + p->offset);
    }
}

void StreamInstancer::reset_value(Struct* cls, uint8_t* buf, const Struct* src_cls,
                                  const uint8_t* src, bool fresh) {
    ActivationCounter timer(activation_timing ? &activation_timing->defaults : nullptr);
    if (activation_timing) ++activation_timing->default_resets;
    if (!fresh) struct_destroy(cls, buf);
    if (src) {
        copy_from(src_cls, cls, buf, src);
        return;
    }
    for (Property* p : cls->all_props) {
        if (!p || p->pk != PropKind::Struct) continue;
        Struct* sub = prop_struct_type(p);
        if (!sub) continue;
        ScriptStruct* ss = sub->kind == ObjKind::ScriptStruct ? static_cast<ScriptStruct*>(sub) : nullptr;
        if (!ss || ss->defaults.empty()) continue;
        const int32_t es = prop_element_stride(p);
        if (es <= 0) continue;
        for (int32_t i = 0; i < std::max(p->array_dim, 1); ++i)
            struct_copy(ss, buf + p->offset + size_t(i) * size_t(es), ss->defaults.data());
    }
}

bool StreamInstancer::build(Object* o, int depth) {
    Class* cls = o->cls;
    if (!cls || !cls->linked || cls->intrinsic) {
        return false;
    }
    if (!o->package || o->export_index < 0) return false;
    if (depth > 40) return false;
    const int32_t size = std::max(cls->props_size, 0);
    std::unique_ptr<void, decltype(&std::free)> allocation(
        std::calloc(1, size_t(size > 0 ? size : 1)), std::free);
    auto* buf = static_cast<uint8_t*>(allocation.get());
    if (!buf) return false;

    const bool is_cdo = (o->flags & RF_ClassDefaultObject) != 0;
    const Struct* src_cls = nullptr;
    const uint8_t* src = nullptr;
    const Object* origin = nullptr;
    if (is_cdo) {
        Class* sup = cls->super_class();
        Object* base = sup ? sup->cdo : nullptr;
        if (base && base != o && ensure(base, depth + 1) && base->props) {
            src_cls = base->cls;
            src = base->props;
            origin = base;
        }
    }
    if (!src && o->archetype && o->archetype != o && ensure(o->archetype, depth + 1) &&
        o->archetype->props) {
        src_cls = o->archetype->cls;
        src = o->archetype->props;
        origin = o->archetype;
    }
    if (!src && cls->cdo && cls->cdo != o && ensure(cls->cdo, depth + 1) && cls->cdo->props) {
        src_cls = cls->cdo->cls;
        src = cls->cdo->props;
        origin = cls->cdo;
    }
    reset_value(cls, buf, src_cls, src, true);  // calloc already zeroed the first candidate
    o->props = static_cast<uint8_t*>(allocation.release());
    o->props_size = size;
    departing_ = origin && ((origin->lifetime & kHolder) || can_outlive(o, origin));
    const bool parsed = parse_body(o, buf, src_cls, src);
    if (departing_ && predicting) throw std::runtime_error("transient default");
    if (departing_) remember_references(o);
    if (!parsed) return false;
    ++objects_;
    ++stats_->objects;
    return true;
}

bool StreamInstancer::parse_list(Object* o, size_t after, const Reader& body, uint8_t* buf,
                                 const Struct* src_cls, const uint8_t* src, size_t* ended) {
    auto parse_at = [&](size_t off, size_t* end, InstanceStats& stats, bool reset = true) -> int {
        Reader t = body;
        if (after + off > t.size()) return -1;
        t.seek(after + off);
        if (reset) reset_value(o->cls, buf, src_cls, src);
        const int tags = parse_tagged_properties(lk_, *o->package, t, o->cls, buf, &stats);
        departing_ |= stats.departing;
        *end = t.pos();
        return tags;
    };
    // A component template record can look like a structurally valid but
    // unknown property tag. Use the same candidate rules as startup instancing.
    auto clean = [](int tags, const InstanceStats& st) {
        return tags >= 0 && st.unknown_props == 0 && st.size_mismatch == 0 &&
               st.bad_array_index == 0 && st.unsupported_props == 0 && st.tags_failed == 0;
    };
    auto account = [&](const InstanceStats& st) {
        stats_->tags_parsed += st.tags_parsed;
        stats_->tags_failed += st.tags_failed;
    };
    auto opens_on_property = [&](size_t off) {
        Reader t = body;
        if (after + off + 8 > t.size()) return false;
        t.seek(after + off);
        const Name n = o->package->read_name(t);
        return t.ok() && !n.none() && o->cls->find_prop(n) != nullptr;
    };
    InstanceStats plain;
    // build() already copied the template. Restore it only after a failed
    // candidate may have written properties, not for the ordinary tag list.
    const int tags = parse_at(0, ended, plain, false);
    if (clean(tags, plain)) {
        account(plain);
        return true;
    }
    bool tried_prelude = false;
    if (o->outer && o->outer->export_index >= 0) {
        for (size_t off : {size_t(4), size_t(8), size_t(12), size_t(16)}) {
            if (!opens_on_property(off)) continue;
            tried_prelude = true;
            size_t end = 0;
            InstanceStats prelude;
            const int n = parse_at(off, &end, prelude);
            if (!clean(n, prelude)) continue;
            *ended = end;
            account(prelude);
            return true;
        }
    }
    // Preserve the plain list's known fields when none of the layouts is clean.
    if (tried_prelude) {
        InstanceStats discard;
        parse_at(0, ended, discard);
    }
    account(plain);
    return tags >= 0;
}

bool StreamInstancer::parse_body(Object* o, uint8_t* buf, const Struct* src_cls,
                                 const uint8_t* src) {
    const uint64_t t_read = perf::on ? perf::now_us() : 0;
    Reader r = o->package->export_reader(size_t(o->export_index));
    if (perf::on) perf::add_us(perf::kInstanceBodyRead, perf::now_us() - t_read);
    const auto& summary = o->package->summary();
    if (summary.has_state_frame(o->flags)) {
        const int32_t node = r.i32();
        r.i32();
        r.u64();
        r.skip(summary.latent_bytes());
        const int32_t n = r.i32();
        if (!r.ok() || n < 0 || n > 4096) return false;
        r.skip(size_t(n) * 12);
        if (node != 0) r.i32();
    }
    r.i32();  // NetIndex
    if (!r.ok()) return false;
    size_t end = r.pos();
    parse_list(o, r.pos(), r, buf, src_cls, src, &end);
    take_template_name(lk_, o, r);
    if (!vita::rooftop_light && r.size() > end + 8 && o->package->summary().is_me()) MeLightVolumes::keep(o);
    return true;
}

// The engine function names behind the class fields are in docs/STREAMING.md.
}  // namespace

// ---------------------------------------------------------------------------
// StreamingState
// ---------------------------------------------------------------------------
bool AsciiCaseInsensitiveLess::operator()(std::string_view a, std::string_view b) const noexcept {
    return compare_package_names(a, b) < 0;
}

size_t StreamingState::add_level(const std::string& name, const std::string& package,
                                 bool initial) {
    auto it = by_name_.find(name);
    if (it != by_name_.end()) return it->second;
    Level l;
    l.name = name;
    l.package = package.empty() ? name : package;
    l.initial = initial;
    l.loaded = initial;
    l.visible = initial;
    l.kismet_load = initial;
    l.kismet_visible = initial;
    by_name_[name] = levels_.size();
    levels_.push_back(l);
    return levels_.size() - 1;
}

bool StreamingState::request(const std::string& name, bool visible) {
    auto it = by_name_.find(name);
    if (it == by_name_.end()) return false;
    Level& l = levels_[it->second];
    l.kismet_load = true;
    if (visible) l.kismet_visible = true;
    return true;
}

bool StreamingState::release_request(const std::string& name) {
    auto it = by_name_.find(name);
    if (it == by_name_.end()) return false;
    Level& l = levels_[it->second];
    l.kismet_load = false;
    l.kismet_visible = false;
    return true;
}

void StreamingState::checkpoint_request(const CheckpointLevelState& row) {
    auto it = by_name_.find(row.name);
    if (it == by_name_.end()) return;
    auto& l = levels_[it->second];
    l.kismet_load = row.load;
    l.kismet_visible = row.visible;
    l.volume_load = l.volume_visible = false;
}

void StreamingState::clear_volume_requests() {
    for (Level& l : levels_) {
        l.volume_load = false;
        l.volume_visible = false;
    }
}

bool StreamingState::volume_request(const std::string& name, bool load, bool visible) {
    auto it = by_name_.find(name);
    if (it == by_name_.end()) return false;
    Level& l = levels_[it->second];
    l.volume_load = l.volume_load || load;
    l.volume_visible = l.volume_visible || visible;
    return true;
}

std::vector<StreamingState::Action> StreamingState::update() {
    auto actions = plan();
    for (const auto& action : actions) begin_action(action);
    return actions;
}

void StreamingState::begin_action(const Action& action) {
    auto& row = levels_[action.index];
    if (action.kind == ActionKind::kLoad) row.pending = true;
    if (action.kind == ActionKind::kShow || action.kind == ActionKind::kHide)
        row.visible = action.kind == ActionKind::kShow;
}

std::vector<StreamingState::Action> StreamingState::plan() const {
    std::vector<Action> actions;
    for (size_t i = 0; i < levels_.size(); ++i) {
        const Level& l = levels_[i];
        const bool want_load = l.kismet_load || l.volume_load;
        const bool want_visible = l.kismet_visible || l.volume_visible;
        if (want_load && !l.loaded && !l.pending && !l.failed) {
            actions.push_back({i, ActionKind::kLoad});
        }
        if (l.loaded && want_visible != l.visible) {
            actions.push_back({i, want_visible ? ActionKind::kShow : ActionKind::kHide});
        }
        if (!want_load && (l.loaded || l.pending)) actions.push_back({i, ActionKind::kUnload});
    }
    return actions;
}

void StreamVisits::begin_tick() {
    eligible_ = !wait_;
    if (wait_) --wait_;
}

void StreamVisits::consume() {
    eligible_ = false;
    wait_ = 10;
}

void StreamVisits::select(std::vector<Action>& plan, bool make_room) {
    using Kind = StreamingState::ActionKind;
    if (make_room) {
        const auto hide = std::find_if(plan.begin(), plan.end(), [](const auto& a) { return a.kind == Kind::kHide; });
        if (hide != plan.end()) {
            const auto next = *hide;
            plan.assign(eligible_ ? 1 : 0, next);
            return;
        }
    }
    // The GC safe point is outside the throttled descriptor walk. Once a
    // level is hidden, the next tick can clear it even during the wait.
    auto clear = std::find_if(plan.begin(), plan.end(), [](const auto& action) {
        return action.kind == Kind::kUnload;
    });
    if (clear != plan.end() && (clear == plan.begin() || (clear - 1)->index != clear->index)) {
        const auto next = *clear;
        plan.assign(1, next);
    } else if (!eligible_) {
        plan.clear();
    } else if (!plan.empty()) {
        // A removal can overtake private IO, but never actor startup.
        const auto next = clear == plan.end() ? plan.front() : *(clear - 1);
        plan.assign(1, next);
    }
}

bool StreamVisits::visit(bool unload, bool ready) {
    if (!unload || !ready) return ready;
    if (!counter_) counter_ = 5;
    else --counter_;
    return counter_ == 0;
}

bool Streaming::visit_stream_action(bool unload, bool ready) {
    if (!sliced()) return ready;
    const bool finished = visits_.visit(unload, ready);
    if (!unload && finished) package_diagnostics_.push_back(format(
        "stream visit f%d load finished=1", world_.frame()));
    if (unload && ready) package_diagnostics_.push_back(format(
        "stream visit f%d unload counter=%u finished=%d", world_.frame(), visits_.counter(), int(finished)));
    return finished;
}

bool StreamingState::sync_visibility(size_t index) {
    if (index >= levels_.size()) return false;
    Level& l = levels_[index];
    const bool want_visible = l.kismet_visible || l.volume_visible;
    if (!l.loaded || want_visible == l.visible) return false;
    l.visible = want_visible;
    return true;
}

void StreamingState::loaded(size_t index) {
    if (index >= levels_.size()) return;
    levels_[index].loaded = true;
    levels_[index].pending = false;
    levels_[index].failed = false;
}

void StreamingState::loaded(size_t index, bool visible) {
    loaded(index);
    if (index < levels_.size()) levels_[index].visible = visible;
}

void StreamingState::failed(size_t index) {
    if (index >= levels_.size()) return;
    levels_[index].pending = false;
    levels_[index].failed = true;
}

bool StreamingState::is_loaded(const std::string& name) const {
    const Level* l = find(name);
    return l && l->loaded;
}
bool StreamingState::is_visible(const std::string& name) const {
    const Level* l = find(name);
    return l && l->visible;
}
bool StreamingState::wants_loaded(const std::string& name) const {
    const Level* l = find(name);
    return l && (l->kismet_load || l->volume_load);
}
bool StreamingState::wants_visible(const std::string& name) const {
    const Level* l = find(name);
    return l && (l->kismet_visible || l->volume_visible);
}
bool StreamingState::all_loaded(const std::vector<std::string>& names) const {
    for (const std::string& n : names)
        if (!is_loaded(n)) return false;
    return true;
}
bool StreamingState::all_visible(const std::vector<std::string>& names) const {
    for (const std::string& n : names)
        if (!is_visible(n)) return false;
    return true;
}
bool StreamingState::any_failed(const std::vector<std::string>& names) const {
    for (const std::string& n : names) {
        const Level* l = find(n);
        if (l && l->failed) return true;
    }
    return false;
}
const StreamingState::Level* StreamingState::find(const std::string& name) const {
    auto it = by_name_.find(name);
    return it == by_name_.end() ? nullptr : &levels_[it->second];
}

// ---------------------------------------------------------------------------
// Deterministic load timing (streaming.h)
// ---------------------------------------------------------------------------
int stream_load_frames(uint64_t package_bytes) {
    const uint64_t chunks = (package_bytes + kStreamBytesPerFrame - 1) / kStreamBytesPerFrame;
    const uint64_t frames = 1 + chunks;
    return frames > 0x7fffffff ? 0x7fffffff : int(frames);
}

void StreamingQueue::reset() {
    jobs_.clear();
    active_ = kNone;
    frames_left_ = 0;
}

void StreamingQueue::push(size_t index, int frames) {
    if (frames < 1) frames = 1;
    jobs_.push_back(Job{index, frames});
}

size_t StreamingQueue::tick() {
    if (active_ == kNone) {
        if (jobs_.empty()) return kNone;
        active_ = jobs_.front().index;
        frames_left_ = jobs_.front().frames;
        jobs_.pop_front();
    }
    if (--frames_left_ > 0) return kNone;
    const size_t done = active_;
    active_ = kNone;
    return done;
}

// ---------------------------------------------------------------------------
// Incremental link for one streamed package (declared in linker.h)
// ---------------------------------------------------------------------------
bool Linker::link_package(std::unique_ptr<Package> p, std::vector<Object*>* exports,
                          std::string* error_out, bool may_leave) {
    if (!Streaming::register_exports(*this, std::move(p), exports, error_out, may_leave)) return false;
    const size_t index = packages_.size() - 1;
    const bool synthesized = Streaming::bind_exports(*this, index, false);
    Streaming::link_fields(*this, index, synthesized);
    return true;
}

// The one-package path uses exactly the same two passes. For a live story
// batch, register every shell before synthesizing any missing imports.
bool Streaming::register_exports(Linker& lk, std::unique_ptr<Package> p,
                                 std::vector<Object*>* exports, std::string* error_out,
                                 bool may_leave) {
    auto fail = [&](const std::string& why) {
        if (error_out) *error_out = why;
        return false;
    };
    if (!p) return fail("null package");
    if (!lk.packages_.empty() && p->summary().is_me() != (lk.profile() == GameProfile::MirrorsEdge))
        return fail("mixed game profiles: " + p->name());
    const std::string key = NameTable::lower(p->name());
    for (const auto& have : lk.packages_)
        if (have && NameTable::lower(have->name()) == key)
            return fail("package already linked: " + p->name());

    Package* pkg = p.get();
    Linker::PackageLinks prepared;
    if (!lk.open_particle_image(*pkg, prepared, error_out)) return false;
    lk.add_package(std::move(p));
    lk.links_.back() = std::move(prepared);
    const size_t pi = lk.packages_.size() - 1;
    auto& L = lk.links_[pi];

    if (pkg->summary().is_me())
        lk.by_path_.reserve_arrivals(1 + pkg->exports().size() + pkg->imports().size());

    // The package object: reuse the placeholder an earlier import created.
    Object* pkg_obj = nullptr;
    auto pit = lk.package_objects_.find(key);
    if (pit != lk.package_objects_.end()) {
        pkg_obj = pit->second;
    } else {
        pkg_obj = lk.make_object(ObjKind::Package, PropKind::None);
        pkg_obj->name = pkg->fname();
        lk.package_objects_[key] = pkg_obj;
        lk.by_path_.add(key, pkg_obj);
    }

    L.may_leave = may_leave && lk.tracks_;
    Linker::ExportKinds kinds;
    L.exports.resize(pkg->exports().size());
    if (exports) exports->reserve(exports->size() + L.exports.size());
    for (size_t e = 0; e < pkg->exports().size(); ++e) {
        ++lk.stats_.exports;
        if (lk.omit_particle_export(L, e)) {
            if (exports) exports->push_back(nullptr);
            continue;
        }
        PropKind pk;
        const ObjKind kind = kinds.get(*pkg, e, &pk);
        L.has_fields |= kind != ObjKind::Object && kind != ObjKind::Package;
        L.has_defaults |= (pkg->exports()[e].object_flags & RF_ClassDefaultObject) != 0;
        Object* o = lk.make_object(kind, pk);
        const ExportEntry& ex = pkg->exports()[e];
        o->name = ex.name;
        o->flags = ex.object_flags;
        o->package = pkg;
        o->export_index = int32_t(e);
        if (L.may_leave) o->lifetime |= kMayLeave;
        L.exports[e] = o;
        if (exports) exports->push_back(o);
    }
    lk.stats_.imports += int(pkg->imports().size());

    // Outers: an export with outer 0 lives in the package object, unless it is
    // itself a forced-export package.
    for (size_t e = 0; e < pkg->exports().size(); ++e) {
        const ExportEntry& ex = pkg->exports()[e];
        Object* o = L.exports[e];
        if (!o) continue;
        if (ex.outer > 0)
            o->outer = L.exports[size_t(ex.outer - 1)];
        else if (o->kind == ObjKind::Package && ex.outer == 0 && ex.forced_export())
            o->outer = nullptr;
        else
            o->outer = pkg_obj;
    }

    std::string path_key;
    for (size_t e = 0; e < L.exports.size(); ++e) {
        if (!L.exports[e] || pkg->exports()[e].outer < 0) continue;
        lk.lowered_path(L.exports[e], &path_key);
        lk.by_path_.add(path_key, L.exports[e]);
    }

    return true;
}

bool Streaming::bind_import(Linker& lk, size_t index, size_t i, bool batch, bool last,
                            bool& synthesized_function, const Linker* base, Object** provider) {
    auto* pkg = lk.packages_[index].get();
    auto& L = lk.links_[index];
    if (L.imports[i]) return false;
    const ImportEntry& im = pkg->imports()[i];
    const std::string path = pkg->path_of(-int32_t(i) - 1);
    Object* o = base ? base->find_import(*pkg, im, path) : nullptr;
    // Admission compares the live answer, including a miss or a placeholder
    // that a private export supersedes below. Bound slots keep it on later passes.
    if (provider) *provider = o;
    if (!o) o = lk.find_import(*pkg, im, path);
    // A startup import may have left a synthesized object first in
    // the path bucket. Prefer an actual matching export in the batch.
    if (batch && im.outer < 0 && o && o->synthesized) {
        size_t count = 0;
        auto candidates = lk.by_path_.lookup(NameTable::lower(path), &count);
        for (size_t j = 0; j < count; ++j) {
            auto* candidate = candidates[j];
            if (!candidate->package || candidate->export_index < 0 || candidate->name != im.name) continue;
            const auto cls = candidate->package->exports()[candidate->export_index].class_index;
            if ((cls ? candidate->package->index_name(cls) : names().make("Class")) != im.class_name) continue;
            o = candidate;
            break;
        }
    }
    if (!o && im.outer == 0) {
        const std::string k = NameTable::lower(path);
        auto it = lk.package_objects_.find(k);
        if (it != lk.package_objects_.end()) {
            o = it->second;
        } else {
            Object* po = lk.make_object(ObjKind::Package, PropKind::None);
            po->name = im.name;
            lk.package_objects_[k] = po;
            lk.by_path_.add(k, po);
            o = po;
        }
    }
    if (!o) {
        Object* outer = im.outer < 0 ? L.imports[size_t(-im.outer - 1)] : nullptr;
        if (outer) {
            PropKind pk;
            const ObjKind kind = kind_of_class_name(names().str(im.class_name), &pk);
            synthesized_function |= kind == ObjKind::Function;
            o = lk.make_object(kind, pk);
            o->name = im.name;
            o->outer = outer;
            o->synthesized = true;
            o->parsed = true;
            lk.placeholders_.push_back(o);
            if (kind == ObjKind::Class) {
                auto* c = static_cast<Class*>(o);
                c->intrinsic = true;
                c->linked = true;
            }
            lk.by_path_.add(NameTable::lower(path), o);
            ++lk.stats_.imports_synthesized;
        }
    }
    if (!o && last) {
        ++lk.stats_.imports_unresolved;
        lk.error(pkg->name() + ": streamed unresolved import " + path + " (" +
              names().str(im.class_name) + ")");
    }
    L.imports[i] = o;
    return o != nullptr;
}

bool Streaming::bind_exports(Linker& lk, size_t index, bool batch) {
    auto* pkg = lk.packages_[index].get();
    auto& L = lk.links_[index];
    // Imports resolve against every package already linked, including this
    // package's own exports (registered above).
    L.imports.assign(pkg->imports().size(), nullptr);
    bool synthesized_function = false;
    for (int pass = 0; pass < 8; ++pass) {
        bool progress = false;
        const bool last = pass == 7;
        for (size_t i = 0; i < pkg->imports().size(); ++i) {
            progress |= bind_import(lk, index, i, batch, last, synthesized_function, nullptr);
        }
        if (!progress && !last) pass = 6;
    }
    for (size_t e = 0; e < pkg->exports().size(); ++e) {
        const int32_t outer = pkg->exports()[e].outer;
        if (outer < 0 && L.exports[e]) {
            L.exports[e]->outer = L.imports[size_t(-outer - 1)];
            note_reference(L.exports[e], L.exports[e]->outer);
            lk.by_path_.add(NameTable::lower(L.exports[e]->path()), L.exports[e]);
        }
    }

    // Classes and archetypes.
    Class* class_class = lk.find_class("Core.Class");
    for (size_t e = 0; e < pkg->exports().size(); ++e) {
        const ExportEntry& ex = pkg->exports()[e];
        Object* o = L.exports[e];
        if (!o) continue;
        if (ex.class_index == 0) {
            o->cls = class_class;
        } else {
            Object* c = lk.resolve(pkg, ex.class_index);
            if (c && c->kind == ObjKind::Class)
                o->cls = static_cast<Class*>(c);
            else
                lk.error(o->path() + ": streamed class does not resolve to a Class");
        }
        o->archetype = lk.resolve(pkg, ex.archetype);
        if (ex.archetype < 0) note_reference(o, o->archetype);
    }
    if (lk.tracks_) for (const Object* o : L.imports) lk.note_import(index, o);

    return synthesized_function;
}

void Streaming::link_fields(Linker& lk, size_t index, bool synthesized_function) {
    auto* pkg = lk.packages_[index].get();
    auto& L = lk.links_[index];
    // Field parsing may resolve references through a later package's imports.
    for (size_t e = 0; e < pkg->exports().size(); ++e) {
        Object* o = L.exports[e];
        if (!o || o->kind == ObjKind::Object || o->kind == ObjKind::Package) continue;
        if (lk.parse_field(pkg, e, o))
            ++lk.stats_.fields_parsed;
        else
            ++lk.stats_.fields_failed;
    }
    for (Object* o : L.exports) {
        if (!o) continue;
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
            o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
            auto* s = static_cast<Struct*>(o);
            if (s->parsed && !s->linked) lk.link_struct(s);
        }
    }
    // Instance-only packages cannot change existing struct layouts or add
    // function-table entries. A synthesized function import still can.
    if (L.has_fields) lk.link_inner_props();
    if (L.has_fields || synthesized_function) {
        lk.build_function_tables();
        lk.holder_layouts_.reset();
        lk.owning_fields_.clear();
    }
    lk.note_scripts(index);
    // Reuse the vacated path pools across a group of level loads. Shrinking
    // after each one forces two whole-pool copies on the next insertion.
    if (lk.profile() != GameProfile::MirrorsEdge || lk.free_object_ids_.empty()) lk.by_path_.compact();
    lk.last_outer_ = lk.last_child_ = nullptr;
    ++lk.binding_revision_;
}

// ---------------------------------------------------------------------------
// Streaming
// ---------------------------------------------------------------------------
namespace {
Streaming* g_streaming = nullptr;
}

// The shadow linker owns every shell, property buffer and path until the
// publication visit. Imports may borrow immutable providers. A change to
// those providers cancels the private graph before its first live edit.
// A movable blocking volume can carry a Model with a separate Polys
// export. Binding reads both the tagged prefix and the native polygon
// data. Request the latter with the meshes and keep the former until
// publication. Binding still resolves the first matching child itself.
static bool moving_brush_polys(const Object* o, Name polys, const Class* blocking) {
    if (!o->cls || o->cls->name != polys || !o->outer || !blocking) return false;
    const auto* actor = o->outer->outer;
    return actor && actor->package == o->package && actor->is_a(blocking) &&
           !(actor->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) &&
           !apt::property(actor, "bStatic").flag();
}

struct Streaming::Slice {
    enum Phase { Read, Shells, Outers, Paths, Imports, Classes, Fields, Layout,
                 Instantiate, Gather, Meshes, Ready, Components, Collision, Startup, Visible };
    static const char* label(Phase phase) {
        constexpr const char* labels[] = {"read_names", "shells", "outers", "paths", "imports",
            "classes", "fields", "layout", "instantiate", "gather", "meshes", "ready", "components", "collision", "startup", "visible"};
        return labels[phase];
    }
    Phase phase = Read;
    size_t index = 0, cursor = 0;
    unsigned pass = 0;
    bool started = false, progress = false, synthesized = false;
    bool visible = false, rebound = false, binding = false;
    std::unique_ptr<Linker::Rebind> rebind;
    // See ArrivalHooks::ask. ask: the other thread does not know all of it yet. held_up: the last visit stopped there.
    bool ask = false, ready = true, held_up = false;
    uint64_t asked = 0;  // when it knew all, on the clock of the streaming
    uint64_t revision = 0, waiting = 0;
    LevelStreamGate::Ticket gate = 0;
    size_t pending_clear = size_t(-1);
    ArrivalProfile profile;
    bool paced = false;
    Ahead option = Ahead::Normal;
    uint64_t prepared_records = 0, name_records = 0;
    size_t resident = 0;  // of the reader's result
    // A prediction binds only what outlives every level. The game may already
    // wait for it: then it is slice_, and is admitted as soon as it is complete.
    bool prediction = false, admitted = false, unbound = false;
    std::vector<Object*> capture, providers;
    StreamProviders checked;
    std::vector<size_t> kept;
    std::vector<size_t> meshes;
    size_t mesh_budget = 0;
    const Class* blocking = nullptr;
    Name polys;
    void prepare_brushes(Linker& lk) {
        blocking = lk.find_class("Engine.BlockingVolume");
        polys = Name{names().find("Polys")};
    }
    bool gather_brush(const Object* o, size_t index) {
        if (!moving_brush_polys(o, polys, blocking)) return false;
        if (mesh_budget) meshes.push_back(index);
        if (!level_bodies) kept.push_back(index);
        return true;
    }
    const Class* interp = nullptr;
    const Class* level = nullptr;
    std::shared_ptr<PrivateCollision> collision;
    uint64_t ticks = 0, elapsed = 0, longest = 0;
    uint64_t spent = 0;  // like elapsed, on the clock of the streaming
    int born = 0;  // the tick from which it could be prepared
    Linker shadow;
    Linker::ExportKinds kinds;
    Object* root = nullptr;
    Class* meta = nullptr;
    StreamingStats stats;
    std::unique_ptr<StreamInstancer> inst;
    Preload pre;
    std::unique_ptr<Package> incoming;
    std::string path_key;
    void next() { cursor = 0; phase = Phase(phase + 1); }
    bool finished() const { return phase == Ready || unbound; }
};

#ifdef AMR_TEST_SWITCHES
std::vector<size_t> Streaming::prepare_brushes_for_test(Package& package, const std::vector<Object*>& objects) {
    Slice job;
    job.mesh_budget = AsyncPackageLoader::kBudget;
    job.prepare_brushes(lk_);
    for (size_t i = 0; i < objects.size(); ++i)
        if (objects[i]) job.gather_brush(objects[i], i);
    if (!level_bodies) keep_late_bodies(package, job.kept);
    return job.meshes;
}

void Streaming::predict_imports_for_test(std::unique_ptr<Package> package,
        const std::function<void(const std::vector<Object*>&, const std::vector<Object*>&)>& inspect) {
    Slice job;
    job.prediction = true;
    job.index = state_.add_level(package->name(), package->name());
    // Shells, outers, paths, then two passes over imports, including forward references.
    unsigned units = unsigned(3 * package->exports().size() + 2 * package->imports().size());
    job.incoming = std::move(package);
    advance_private(job, units, 0);
    inspect(job.providers, job.shadow.links_.front().imports);
}

// Start at the end of Gather without needing an installed map and mover.
// The live request takes over this batch through the normal tick and gate.
AsyncPackageLoader& Streaming::stage_mesh_batch_for_test(std::unique_ptr<Package> package) {
    const auto name = package->name();
    set_package_files({{name, package->source_path()}});
    auto job = std::make_unique<Slice>();
    job->index = state_.add_level(name, name);
    job->phase = Slice::Meshes;
    job->meshes.push_back(0);
    job->mesh_budget = AsyncPackageLoader::kBudget;
    job->pre.package = package.get();
    job->shadow.add_package(std::move(package));
    ahead_.push_back(std::move(job));
    state_.request(name, true);
    initialized_ = true;
    return *mesh_worker_;
}
#endif

bool Streaming::owns_display_ticket(LevelStreamGate::Ticket ticket) const {
    if (!ticket) return false;
    if (slice_ && slice_->gate == ticket) return true;
    for (const auto& pair : resident_)
        if (pair.second == ticket) return true;
    return false;
}

bool Streaming::prepare_after(const std::string& visible, const std::string& target, bool paced, Ahead option) {
    const auto* from = state_.find(visible);
    const auto* to = state_.find(target);
    if (!from || !to || from == to || !files_.count(to->package) || preparing()) return false;
    const size_t index = size_t(to - state_.levels().data());
    for (const auto& hint : hints_) if (hint.target == index) return false;
    hints_.push_back({size_t(from - state_.levels().data()), index, paced, option});
    hints_.back().passed = passed_ && passed_(to->name);
    return true;
}

void Streaming::set_passed(std::function<bool(const std::string&)> passed) {
    passed_ = std::move(passed);
    for (auto& hint : hints_) hint.passed = passed_(state_.levels()[hint.target].name);
}

bool Streaming::prepared() const {
    return preparing() && std::all_of(ahead_.begin(), ahead_.end(), [](const auto& job) { return job->finished(); });
}

std::shared_ptr<PrivateCollision> Streaming::take_collision(const std::string& name) {
    if (group_startup_) {
        const auto* row = state_.find(name);
        if (row && has_ticket(row)) return std::move(preloaded_.at(row->name).collision);
        return {};
    }
    if (!slice_ || slice_->phase != Slice::Collision || state_.levels()[slice_->index].package != name)
        return {};
    return std::move(slice_->collision);
}

void Streaming::release_reader(const Slice& job) {
    auto& worker = job.phase == Slice::Meshes ? mesh_worker_ : package_worker_;
    if (job.started && worker) worker->cancel(state_.levels()[job.index].package);
}

void Streaming::discard_preparation(size_t at, const char* reason) {
    const auto& job = *ahead_[at];
    release_reader(job);
    package_diagnostics_.push_back(format("stream ahead f%d %s discard=%s", frame_,
        state_.levels()[job.index].package.c_str(), reason));
    ahead_.erase(ahead_.begin() + std::ptrdiff_t(at));
}

void Streaming::discard_preparations(const char* reason) {
    ArrivalZone zone(ArrivalPhase::Discard);
    while (preparing()) discard_preparation(ahead_.size() - 1, reason);
    for (auto& hint : hints_) hint.attempted = false;
    cold_.clear();
}

// The one live object that a prediction holds and that a level can own.
bool Streaming::rooted(const Slice& job) const {
    if (!job.root) return true;
    const auto key = NameTable::lower(job.pre.package->name());
    const auto live = lk_.package_objects_.find(key);
    if (job.shadow.package_objects_.count(key)) return live == lk_.package_objects_.end();
    return live != lk_.package_objects_.end() && live->second == job.root;
}

StreamProviders::Result Streaming::check_admission(Slice& job, uint64_t deadline) const {
    if (!rooted(job) || !job.inst) return StreamProviders::Changed;
    if (job.revision != lk_.binding_revision()) {
        const auto& pkg = *job.pre.package;
        const auto result = job.checked.check(lk_.binding_revision(), job.providers.size(), [&](size_t i) {
            return job.providers[i] == lk_.find_import(pkg, pkg.imports()[i], pkg.path_of(-int32_t(i)-1));
        }, [&] { return expired(deadline); });
        if (result != StreamProviders::Same) return result;
    }
    // Script can write defaults without linking anything. Always test them
    // together, after the last pause and before admitting the prediction.
    return job.inst->same_defaults() ? StreamProviders::Same : StreamProviders::Changed;
}

// Finish a prediction for the level whose turn has come.
void Streaming::admit(Slice& job) {
    job.prediction = false;
    job.admitted = true;
    job.revision = lk_.binding_revision();
    // Preceding drops changed the slot order.
    job.shadow.plan_object_ids(lk_);
    package_diagnostics_.push_back(format("stream ahead f%d %s admitted", frame_,
        state_.levels()[job.index].package.c_str()));
}

// What the reader brought stays good. Only its bindings are of another time.
std::unique_ptr<Streaming::Slice> Streaming::unbind(Slice& job) {
    auto fresh = std::make_unique<Slice>();
    if (job.phase == Slice::Read || job.phase == Slice::Meshes) release_reader(job);
    if (job.phase != Slice::Read && !lk_.package_detached(job.pre.package->name())) {
        fresh->incoming = std::move(job.shadow.packages_.front());
        fresh->collision = std::move(job.collision);
        fresh->resident = job.resident;
        fresh->mesh_budget = job.mesh_budget;
        fresh->unbound = true;
    }
    fresh->index = job.index;
    fresh->visible = job.visible;
    fresh->gate = job.gate;
    fresh->pending_clear = job.pending_clear;
    fresh->revision = lk_.binding_revision();
    fresh->paced = job.paced;
    fresh->born = job.born;
    fresh->name_records = fresh->prepared_records = job.name_records;
    return fresh;
}

// A prediction cannot fail the route. Build the level as if none existed.
void Streaming::restart_slice(const char* reason) {
    package_diagnostics_.push_back(format("stream ahead f%d %s discard=%s", frame_,
        state_.levels()[slice_->index].package.c_str(), reason));
    slice_ = unbind(*slice_);
    slice_->unbound = false;
    // The host counts records, not their time. Build at once, then let the
    // level wait for as many ticks as a cold read of the same records.
    while (slice_->paced && slice_->phase < Slice::Ready) {
        unsigned units = UINT32_MAX;
        advance_private(*slice_, units, 0);
        slice_->prepared_records += UINT32_MAX - units;
        // No tick runs in this loop, so another preparation would never end its mesh read.
        if (slice_->phase == Slice::Meshes && !slice_->started)
            for (size_t at = ahead_.size(); at-- > 0;)
                if (ahead_[at]->started && ahead_[at]->phase == Slice::Meshes)
                    discard_preparation(at, "the reader is needed");
    }
}

constexpr unsigned kFullSlice = 18000, kLeastSlice = 1000;  // microseconds
constexpr int kPatience = 1200;                             // ticks, 40 seconds

// How long the public work of this tick may last. A level that the game asked
// for never stops, and it presses harder the longer the game waits. While the
// world stands still for it, nothing else needs the time.
void Streaming::open_slice(bool held, bool wanted) {
    const auto now = clock();
    waited_ = wanted ? waited_ + 1 : 0;
    late_deadline_ = 0;
    if (room_end_) {
        const auto room = room_us_ = unsigned(room_end_ > now ? std::min<uint64_t>(room_end_ - now, kFullSlice) : 0);
        // A room that nearly holds that time is enough: the rest would make the frame late.
        const bool short_of_it = wanted && uint64_t(room) * 10 < uint64_t(wanted_us_) * 9;
        const auto least = std::clamp(short_of_it ? wanted_us_ : 0, std::min(kFullSlice, kLeastSlice * (1 + waited_ / 60)), kFullSlice);
        slice_us_ = held ? kFullSlice : std::max(room, least);
        ahead_deadline_ = held ? now + kFullSlice : room >= kLeastSlice ? now + room : 0;
    } else if (budget_us_ && wait_most_us_) {
        const auto rise = wanted ? std::min(wait_most_us_, kLeastSlice * (1 + waited_ / 60)) : 0;
        slice_us_ = std::max(budget_us_, rise);
    }
    slice_deadline_ = slice_us_ ? now + slice_us_ : 0;
}

// The dates of the first request and of the appearance of each level of a hint, and how far its preparation was.
void Streaming::note_requests(const std::vector<StreamingState::Action>& actions) {
    for (auto& hint : hints_) {
        const bool asked = std::any_of(actions.begin(), actions.end(), [&](const auto& a) {
            return a.kind == StreamingState::ActionKind::kLoad && a.index == hint.target;
        });
        if (asked && !hint.asked) {
            const auto job = std::find_if(ahead_.begin(), ahead_.end(),
                                          [&](const auto& j) { return j->index == hint.target; });
            package_diagnostics_.push_back(format("stream ahead f%d %s asked ready=%d spent_us=%llu", frame_,
                state_.levels()[hint.target].package.c_str(), int(job != ahead_.end() && (*job)->finished()),
                (unsigned long long)(job == ahead_.end() ? 0 : (*job)->spent)));
        }
        hint.asked = asked;
        // Seen at the start of a tick, so the level appeared in the one before.
        const bool shown = state_.levels()[hint.target].visible;
        if (shown && !hint.shown) package_diagnostics_.push_back(format("stream ahead f%d %s shown", frame_ - 1,
            state_.levels()[hint.target].package.c_str()));
        hint.shown = shown;
    }
}

// A level that the game did not ask for yet waits for a tick with room. After
// a long wait it takes a short slice in every tick. 1 is a time that has passed.
uint64_t Streaming::patience_deadline(const Slice& job) {
    if (ahead_deadline_) return ahead_deadline_;
    if (slice_ || frame_ - job.born <= kPatience) return 1;
    if (!late_deadline_) late_deadline_ = clock() + kLeastSlice;  // one slice for all of them
    return late_deadline_;
}

// The marks of the two readers, for a frame that was long while one of them worked.
void Streaming::note_reads() {
    for (auto* reader : {package_worker_.get(), mesh_worker_.get()}) {
        if (!reader) continue;
        for (const auto& r : reader->take_marks())
            package_diagnostics_.push_back(format("stream reader f%d %s %s thread=amr_package begin_us=%llu open_us=%llu "
                "tags_us=%llu end_us=%llu run_us=%llu core=%d priority=%d preempted=%u moved=%u", frame_, r.level.c_str(),
                r.meshes ? "meshes" : "bodies", (unsigned long long)r.begin_us, (unsigned long long)r.open_us,
                (unsigned long long)r.tags_us, (unsigned long long)r.end_us, (unsigned long long)r.run_us,
                r.core, r.priority, r.preempted, r.moved));
    }
}

// Between two visits, and while no level arrives, the time that the frame has
// left goes to the levels that come next: those that the game already asked for,
// then those of a hint. One reader serves them in that order.
void Streaming::prepare_ahead() {
    note_reads();
    constexpr size_t kHeld = 32u * 1024u * 1024u;
    if (!mesh_worker_ || !lk_.tracks_departures()) return;
    const auto& levels = state_.levels();
    struct Next { size_t index; bool wanted, paced; };
    std::vector<Next> order;
    const auto expect = [&](size_t index, bool wanted, bool paced) {
        const auto& row = levels[index];
        if (row.loaded || row.pending || row.failed || cold_.count(index) || !files_.count(row.package) ||
            lk_.package_detached(row.package) ||
            (only_ && find_package_name(*only_, row.package) == only_->end())) return;
        for (const auto& known : order) if (known.index == index) return;
        order.push_back({index, wanted, paced});
    };
    for (const auto& action : state_.plan())
        if (action.kind == StreamingState::ActionKind::kLoad) expect(action.index, true, true);
    for (auto& hint : hints_) {
        const bool here = levels[hint.trigger].visible;
        if (!here) hint.attempted = false;
        if (!here || hint.since < 0) hint.since = here ? frame_ : -1;
        if (here && hint.since == frame_) package_diagnostics_.push_back(format("stream ahead f%d %s expected", frame_,
            levels[hint.target].package.c_str()));
        const bool begun = std::any_of(ahead_.begin(), ahead_.end(),
                                       [&](const auto& job) { return job->index == hint.target; });
        if (reads_after_show && here && !begun && frame_ - hint.since < kReadsAfterShow) continue;
        if (here && !hint.passed && (begun || !hint.attempted)) expect(hint.target, false, hint.paced);
    }
    for (size_t at = ahead_.size(); at-- > 0;) {
        const auto& job = *ahead_[at];
        if (std::none_of(order.begin(), order.end(), [&](const auto& next) { return next.index == job.index; }))
            discard_preparation(at, "left trigger");
        else if (!rooted(job)) discard_preparation(at, "package left");
    }
    const auto place = [&](const auto& job) {
        return std::find_if(order.begin(), order.end(), [&](const auto& next) { return next.index == job->index; });
    };
    std::stable_sort(ahead_.begin(), ahead_.end(), [&](const auto& a, const auto& b) { return place(a) < place(b); });
    const bool timed = slice_us_ != 0;  // else a hint has 128 records per tick
    unsigned units = slice_units_;
    const auto work = [&](size_t at, bool wanted) {
        auto& next = ahead_[at];
        // An earlier level can supply an import that was missing at prediction.
        // Reuse the read and rebuild privately during its publication visits.
        // One retry per hint. Admission still checks the final bindings.
        if (next->option == Ahead::Refresh && next->phase == Slice::Ready && timed && units &&
            next->revision != lk_.binding_revision() && place(next)->wanted && !expired(wanted_deadline_)) {
            const auto checked = check_admission(*next, wanted_deadline_);
            if (checked == StreamProviders::Pending) return true;
            if (checked == StreamProviders::Same) next->revision = lk_.binding_revision();
            else {
                next = unbind(*next);
                next->prediction = true;
                next->unbound = false;
                next->level = lk_.find_class("Engine.Level");
            }
        }
        auto& job = *next;
        if (job.finished()) return true;
        auto share = timed || wanted ? units : std::min(units, 128u);
        // Asking the reader takes no time.
        const bool asked = place(ahead_[at])->wanted;
        const auto deadline = asked ? wanted_deadline_ : room_end_ && !wanted ? patience_deadline(job) : slice_deadline_;
        if (timed && expired(deadline)) share = job.phase == Slice::Read && !job.started ? 1 : 0;
        if (!share) return true;
        const auto before = share;
        const auto start = wall_us();
        try {
            const auto begin = clock();
            advance_private(job, share, deadline, room_end_ && !wanted && frame_ - job.born <= kPatience);
            job.spent += clock() - begin;
        } catch (const std::exception& e) {
            if (job.phase == Slice::Read) {
                // Read again from the card when its turn comes.
                cold_.insert(job.index);
                discard_preparation(at, e.what());
            } else {
                package_diagnostics_.push_back(format("stream ahead f%d %s unbound=%s", frame_,
                    levels[job.index].package.c_str(), e.what()));
                ahead_[at] = unbind(job);
            }
            return false;
        }
        long_tick_ |= asked && player_held_ && expired(slice_deadline_);
        const auto used = before - share, dt = unsigned(wall_us() - start);
        units -= std::min(units, used);
        if (job.paced) job.prepared_records += used;
        job.longest = std::max<uint64_t>(job.longest, dt);
        job.elapsed += dt;
        ++job.ticks;
        if (job.finished()) package_diagnostics_.push_back(format(
            "stream ahead f%d %s ready collision=%d ticks=%llu total_us=%llu max_us=%llu", frame_,
            levels[job.index].package.c_str(), int(bool(job.collision)), (unsigned long long)job.ticks,
            (unsigned long long)job.elapsed, (unsigned long long)job.longest));
        return true;
    };
    // The reader keeps its result until it is taken. Take it before anything
    // else, or a long build leaves the card idle.
    if (timed)
        for (size_t at = 0; at < ahead_.size(); ++at)
            if (ahead_[at]->phase == Slice::Read && ahead_[at]->started &&
                !work(at, !room_end_ || place(ahead_[at])->wanted)) return;
    size_t held = slice_ ? slice_->resident : 0;
    bool reading = slice_ && slice_->phase == Slice::Read;
    for (const auto& job : ahead_) {
        held += job->resident;
        reading |= job->phase == Slice::Read;
    }
    size_t at = 0;
    for (const auto& next : order) {
        if (at == ahead_.size() || ahead_[at]->index != next.index) {
            // One unread level at a time, and no more memory than one full reader.
            if (reading || held >= kHeld) continue;
            auto job = std::make_unique<Slice>();
            job->index = next.index;
            job->paced = next.paced;
            job->born = frame_;
            job->revision = lk_.binding_revision();
            job->prediction = true;
            job->level = lk_.find_class("Engine.Level");
            package_diagnostics_.push_back(format("stream ahead f%d %s begin", frame_,
                levels[next.index].package.c_str()));
            for (auto& hint : hints_) if (hint.target == next.index) {
                job->option = hint.option;
                hint.attempted = true;
                if (hint.since >= 0) job->born = hint.since;
            }
            ahead_.insert(ahead_.begin() + std::ptrdiff_t(at), std::move(job));
            reading = true;
        }
        if (!work(at++, next.wanted)) return;
    }
}

void Streaming::set_package_files(const std::map<std::string, std::string>& files) {
    if (slice_ || preparing()) throw std::logic_error("active level reader");
    files_.clear();
    files_.insert(files.begin(), files.end());
    package_worker_ = std::make_unique<AsyncPackageLoader>("", "");
    // The next level's bodies must not hold back the few meshes of this one.
    mesh_worker_ = std::make_unique<AsyncPackageLoader>("", "");
}

void Streaming::report_owner(const char* event, size_t index, const ArrivalProfile& profile) {
    const auto& sum = profile.sum;
    auto line = format("stream owner f%d %s %s reads=%llu bytes=%llu longest=%s longest_us=%llu ",
                       frame_, state_.levels()[index].package.c_str(), event,
                       (unsigned long long)sum.card_reads, (unsigned long long)sum.card_bytes,
                       profile.label, (unsigned long long)profile.longest) + describe(sum);
    // Keep evidence of completed levels even when a later game tick aborts.
    if (owner_log_) owner_log_(line.c_str());
    else package_diagnostics_.push_back(std::move(line));
}

void Streaming::log_slice(const char* step, const std::string& name, unsigned units, uint64_t start) {
    auto line = format("stream slice f%d %s %s units=%u us=%llu", frame_, name.c_str(), step, units,
                       (unsigned long long)(wall_us() - start));
#ifdef __vita__
    std::printf("%s\n", line.c_str());
#endif
    package_diagnostics_.push_back(std::move(line));
}

void Streaming::note_step(const char* work, const std::string& name) {
    package_diagnostics_.push_back(format("stream step f%d %s %s longest=%s us=%llu cpu_us=%llu", frame_, name.c_str(), work,
                                          step_watch.longest, (unsigned long long)step_watch.longest_us,
                                          (unsigned long long)step_watch.longest_cpu_us));
}

void Streaming::cancel_slice() {
    if (!slice_) return;
    auto& job = *slice_;
    const auto& row = state_.levels()[job.index];
    release_reader(job);
    gate_->cancel(job.gate);
    state_.unloaded(job.index);
    write_flags(job.index);
    slice_.reset();
}

// Game thread time per tick for freeing departed objects, and for entering paths.
constexpr uint64_t kReclaimUs = 1000;

// The next level or departure needs all of them. While the game waits for a
// level they take all the room of the tick, and some time in a tick without
// room. Else the preparation of a hint keeps half. Without a clock the count is fixed.
void Streaming::settle_paths() {
    constexpr size_t kStep = 16;
    constexpr uint64_t kWantedUs = 3000;
    if (!lk_.by_path_.unsettled()) return;
    uint64_t end = 0;
    if (slice_us_) {
        const auto now = clock();
        const uint64_t room = room_end_ > now ? room_end_ - now : 0;
        end = now + (waited_ ? std::max(kWantedUs, room) : std::max(kReclaimUs, room / 2));
    }
    for (size_t n = 0; !lk_.by_path_.settle(kStep) && ++n < 32 * (end ? 8 : 1);) {
        charge("settle", kStep);
        if (end && clock() >= end) break;
    }
}

// The private graph is part of the live one. Mark what can leave with it and
// report the references its construction wrote.
void Streaming::track_transfer(bool layouts_changed) {
    const size_t index = lk_.links_.size() - 1;
    auto& link = lk_.links_[index];
    link.may_leave = lk_.tracks_;
    if (layouts_changed) {
        lk_.holder_layouts_.reset();
        lk_.owning_fields_.clear();
    }
    if (!lk_.tracks_) return;
    for (Object* o : link.exports) if (o) o->lifetime |= kMayLeave;
    for (Object* o : link.exports) {
        if (!o) continue;
        note_reference(o, o->outer);
        note_reference(o, o->archetype);
    }
    for (const Object* o : link.imports) lk_.note_import(index, o);
    lk_.note_scripts(index);
}

bool Streaming::transfer_slice(unsigned remaining, uint64_t deadline) {
    auto& job = *slice_;
    auto& src = job.shadow;
    const auto& name = state_.levels()[job.index].package;
    if (job.revision != lk_.binding_revision()) throw std::runtime_error("changed providers: " + name);
    if (job.rebound) {
        std::string why;
        if (job.rebind || (group_startup_ && deadline && !model_)) {
            if (!job.rebind) job.rebind = std::make_unique<Linker::Rebind>();
            if (!lk_.rebind_step(*job.rebind, job.incoming, job.revision, &job.pre.objects, &why,
                                 deadline ? remaining : SIZE_MAX, deadline))
                throw std::runtime_error(name + ": " + why);
            if (!job.rebind->complete) return false;
            job.rebind.reset();
            job.incoming.reset();
        } else if (!lk_.relink_detached_package(std::move(job.incoming), job.revision, &job.pre.objects, &why))
            throw std::runtime_error(name + ": " + why);
        StreamInstancer inst(lk_, &job.stats);
        for (auto* object : job.pre.objects)
            if (object && object->kind == ObjKind::Object) inst.ensure(object, 0);
        gather_actors(job.pre);
        job.pre.navigation = compile_navigation(*job.pre.package);
        if (!job.pre.level || job.stats.tags_failed) throw std::runtime_error("invalid reattachment " + name);
    } else {
        // IDs were predicted in allocation order. Never install a bytecode
        // operand against a free list that has changed during preparation.
        for (size_t i = 0; i + 1 < src.objects_.size(); ++i) {
            const size_t free = lk_.free_object_ids_.size();
            const auto id = i < free ? lk_.free_object_ids_[free-1-i] : lk_.objects_.size() + i - free;
            if (src.objects_[i + 1]->id != id) throw std::runtime_error("stale level slot plan: " + name);
        }
        // Only now may a synthesized function update a live outer's dispatch.
        const bool layouts_changed = src.links_[0].has_fields || job.synthesized;
        if (layouts_changed) src.build_function_tables();
        for (auto& pair : src.natives_) lk_.natives_.emplace(pair);
        for (auto& pair : src.package_objects_) lk_.package_objects_.emplace(pair);
        lk_.add_package(std::move(src.packages_[0]));
        lk_.links_.back() = std::move(src.links_[0]);
        // Paths precede import binding. An imported outer anywhere in
        // the chain can change the spelling, as can a synthetic object.
        const auto& entries = job.pre.package->exports();
        auto unchanged = [&](const Object* o) {
            for (unsigned depth = 0; o && depth < 64; ++depth, o = o->outer) {
                if (o->package != job.pre.package || size_t(o->export_index) >= entries.size()) return false;
                const auto& ex = entries[o->export_index];
                if (ex.outer < 0 || ex.name != o->name) return false;
                if (ex.outer > 0) {
                    if (!o->outer || o->outer->export_index != ex.outer - 1) return false;
                } else if (o->kind == ObjKind::Package && ex.forced_export()) {
                    return !o->outer;
                } else {
                    return o->outer == job.root && !job.root->outer && job.root->name == job.pre.package->fname();
                }
            }
            return false;
        };
        // Most objects keep the path of the private index: the live one takes them
        // over as a whole and enters them in the ticks that follow. The few others
        // enter now, all of them when one has a path of the private index.
        if (const size_t left = lk_.by_path_.unsettled()) {
            // This tick enters them all.
            most_late_paths_ = std::max(most_late_paths_, left);
            charge("settle", unsigned(left));
            package_diagnostics_.push_back(format("stream paths f%d %s left=%u", frame_, name.c_str(), unsigned(left)));
        }
        std::vector<Object*> spelled;
        bool whole = paths_at_once;
        size_t kept = 0;
        if (!whole) for (Object* object : src.objects_) {
            if (!object) continue;
            if (object == job.root || !src.by_path_.single(object) || !unchanged(object)) spelled.push_back(object);
            else ++kept;
        }
        if (!whole) {
            std::vector<std::string> keys(spelled.size());
            src.by_path_.remove(spelled.data(), spelled.size());
            for (size_t i = 0; i < spelled.size(); ++i) {
                Linker::lowered_path(spelled[i], &keys[i]);
                whole |= src.by_path_.contains(keys[i]);
            }
            whole |= src.by_path_.size() != kept;  // a path of an object that does not come along
            if (!whole) {
                lk_.by_path_.settle();
                for (size_t i = 0; i < spelled.size(); ++i) lk_.by_path_.add(keys[i], spelled[i]);
                for (Object* object : src.objects_) if (object) lk_.allocate_object_id(object);
                lk_.by_path_.absorb(src.by_path_);
            }
        }
        if (whole) for (Object* object : src.objects_) {
            if (!object) continue;
            lk_.allocate_object_id(object);
            if (object != job.root && unchanged(object) &&
                lk_.by_path_.adopt_path(src.by_path_, object, job.path_key)) continue;
            object->lifetime &= ~(kPathEntry | kManyPaths);  // of the private index
            Linker::lowered_path(object, &job.path_key);
            lk_.by_path_.add(job.path_key, object);
        }
        src.objects_.clear();
        lk_.placeholders_.insert(lk_.placeholders_.end(), src.placeholders_.begin(), src.placeholders_.end());
        src.placeholders_.clear();
        track_transfer(layouts_changed);
        lk_.last_outer_ = lk_.last_child_ = nullptr;
        ++lk_.binding_revision_;
        auto& dst = lk_.stats_;
        const auto& s = src.stats();
        dst.exports += s.exports;
        dst.imports += s.imports;
        dst.imports_synthesized += s.imports_synthesized;
        dst.fields_parsed += s.fields_parsed;
        dst.functions += s.functions;
        dst.states += s.states;
        dst.classes += s.classes;
        dst.scripts += s.scripts;
        dst.scripts_ok += s.scripts_ok;
        dst.script_bytes_disk += s.script_bytes_disk;
        dst.script_bytes_mem += s.script_bytes_mem;
    }
    stats_.objects += job.stats.objects;
    stats_.tags_parsed += job.stats.tags_parsed;
    return true;
}

uint64_t Streaming::clock() const { return model_ ? uint64_t(model_->now_us) : activation_clock(); }

void Streaming::charge(const char* step, unsigned records) {
    if (!model_) return;
    const auto cost = model_->record_us.find(step);
    if (cost != model_->record_us.end()) model_->now_us += cost->second * records;
}

bool Streaming::film_holds_player() const {
    auto* player = world_.local_player();
    Object* controller = player ? player->controller() : nullptr;
    return controller && world_.get_bool(controller, "bCinematicMode") &&
           world_.get_byte(controller, "bIgnoreMoveInput") && world_.get_byte(controller, "bIgnoreLookInput");
}

void Streaming::restrict_actions(std::vector<StreamingState::Action>& actions) const {
    if (only_)
        actions.erase(std::remove_if(actions.begin(), actions.end(), [&](const auto& a) {
            return find_package_name(*only_, state_.levels()[a.index].package) == only_->end();
        }), actions.end());
}

void Streaming::update_slice(std::vector<StreamingState::Action>& actions, bool held) {
    const auto deadline = wanted_deadline_;
    using Kind = StreamingState::ActionKind;
    if (slice_ && slice_->phase > Slice::Ready) {
        actions.clear();
        visits_.begin_tick();
        // A paused bind belongs to the visit that started it. Its private
        // work can fill the gap without resetting the public visit clock.
        // On the PC one visit does the whole arrival. While a film holds the
        // player, the rest of that visit goes on in the next tick as well.
        const bool resume = slice_->binding || player_held_;
        if (resume || slice_->ask || visits_.eligible()) {
            publish_slice(slice_units_, deadline);
            // The visit is not over: it goes on as soon as the other thread is ready.
            if (slice_ && slice_->held_up) return;
            // The final private batch may use the whole budget after the
            // interval has elapsed. Keep startup eligible for the next tick.
            if (!resume || !slice_ || slice_->phase > Slice::Startup) visits_.consume();
        }
        return;
    }
    if (slice_) {
        const auto& row = state_.levels()[slice_->index];
        if (!state_.wants_loaded(row.name) || slice_->visible != state_.wants_visible(row.name) ||
            (!slice_->prediction && slice_->revision != lk_.binding_revision()) ||
            !gate_->entries().count(slice_->gate)) {
            cancel_slice();
            actions = state_.plan();
            restrict_actions(actions);
        }
    }
    visits_.begin_tick();
    // commit_arrivals allocates slots for new providers first. Only then
    // do the retained packages recreate their missing instances. Keep
    // descriptor order within both passes, including a mix of LW and Spt.
    if (group_startup_)
        std::stable_partition(actions.begin(), actions.end(), [&](const auto& action) {
            return action.kind != Kind::kLoad || !lk_.package_detached(state_.levels()[action.index].package);
        });
    auto load = std::find_if(actions.begin(), actions.end(), [](const auto& a) { return a.kind == Kind::kLoad; });
    const auto index = load == actions.end() ? state_.size() : load->index;
    visits_.select(actions, slice_ && !gate_->no_room.empty());
    if (!actions.empty() && actions.front().kind != Kind::kLoad) {
        if (actions.front().kind != Kind::kUnload || !slice_) return;
        // A hide overtook an in-flight load. The private import table can
        // still borrow the departing package. Transfer it first so that the
        // collector can clear those references before incoming actor startup.
        slice_->pending_clear = actions.front().index;
    }
    actions.clear();
    if (!slice_) {
        if (index == state_.size()) return;
        const auto& row = state_.levels()[index];
        const auto begun = std::find_if(ahead_.begin(), ahead_.end(),
                                        [&](const auto& job) { return job->index == index; });
        if (begun != ahead_.end()) {
            slice_ = std::move(*begun);
            ahead_.erase(begun);
            slice_->unbound = false;
        } else slice_ = std::make_unique<Slice>();
        if (!slice_->prediction) slice_->revision = lk_.binding_revision();
        cold_.erase(index);
        auto& job = *slice_;
        job.index = index;
        job.visible = state_.wants_visible(row.name);
        job.gate = gate_->request(row.package);
        gate_->quiet_for(job.gate, !job.visible);
#ifndef __vita__
        if (gate_ == &host_gate_) gate_->display_ready(job.gate);
#else
        if (gate_ == &host_gate_) throw std::runtime_error("sliced streaming requires a chapter display gate");
#endif
        state_.begin_action({index, Kind::kLoad});
        // Without a slice time the host counts records only, and a level must
        // arrive on the tick of a cold read. Real time knows no such debt.
        if (slice_us_) job.paced = false;
        // The paced host needs a rejected prediction's cold-read debt now.
        // On the timed path the check below can resume without repeating it.
        if (job.paced && job.prediction && job.finished() && check_admission(job, 0) == StreamProviders::Changed)
            restart_slice("changed provider");
        if (slice_->paced && !held) return;
    }
    if (slice_->prediction && !rooted(*slice_)) restart_slice("package left");
    const auto& name = state_.levels()[slice_->index].package;
    unsigned units = slice_units_;
    if (auto& job = *slice_; job.paced) {
        if (held || slice_us_) {
            job.paced = false;
            job.prepared_records = 0;
        } else {
            // Charge exactly the records completed in idle ticks. A change
            // of allowance takes effect immediately, just as on a cold load.
            const auto used = unsigned(std::min<uint64_t>(units, job.prepared_records));
            job.prepared_records -= used;
            units -= used;
            if (!units) return;
        }
    }
    if (slice_->prediction) {
        std::string why;
        try {
            advance_private(*slice_, units, deadline);
            if (!slice_->finished()) return;
            const auto checked = check_admission(*slice_, deadline);
            if (checked == StreamProviders::Pending) return;
            if (checked == StreamProviders::Changed) why = "changed provider";
        } catch (const std::exception& e) {
            why = e.what();
        }
        if (why.empty()) admit(*slice_);
        else restart_slice(why.c_str());
    }
    auto& job = *slice_;
    if (job.phase < Slice::Ready) advance_private(job, units, deadline);
    if (job.phase != Slice::Ready) return;
    gate_->game_ready(job.gate);
    if (!visits_.eligible()) return;
    if (gate_->entries().at(job.gate).no_room && !gate_->reload_wanted && waits_for_room().empty()) {
        // No level leaves, and all of them do not fit even side by side. The script may wait for this one, and its ground must be there. It comes
        // without its picture, which follows as soon as there is room.
        const auto line = format("stream without picture f%d %s", frame_, name.c_str());
        package_diagnostics_.push_back(line);
        std::printf("%s\n", line.c_str());
        gate_->display_ready(job.gate);
    }
    if (!gate_->ready(job.gate)) {
        if (!job.waiting) job.waiting = wall_us();
        return;
    }
    if (job.waiting) {
        auto line = format("stream wait f%d %s display_ms=%.3f", frame_,
            name.c_str(), double(wall_us() - job.waiting) / 1000.);
        package_diagnostics_.push_back(line);
        std::printf("%s\n", line.c_str());
    }
    if (!units || expired(deadline)) return;
    // The bind of the level before ended in its own visit, so this one can come before the paths of that level are
    // in. All of them in one tick would stop the picture. The visit waits, not its turn.
    if (room_end_ && deadline && !held && lk_.by_path_.unsettled()) return;
    publish_slice(units, deadline);
    if (!slice_ || !slice_->held_up) visits_.consume();
}

void Streaming::ask_ahead(Slice& job, const ArrivalHooks::Levels& levels, uint64_t deadline) {
    const auto after = wall_us();
    job.ask = !arrivals_.ask(levels, deadline);
    job.asked = clock();
    job.ready = false;
    log_slice("ask", levels.front(), 0, after);
}

// The start of a level waits for the other thread between two visits, which costs nothing, and for a short time
// after that. Then it goes on: all that is not there is done in the tick, as it was before.
bool Streaming::startup_ready(Slice& job, const ArrivalHooks::Levels& levels, uint64_t deadline) {
    constexpr uint64_t kPatienceUs = 2'000'000;
    job.held_up = false;
    if (job.ask) {
        ask_ahead(job, levels, deadline);
        job.held_up = true;  // the start is a visit, and this may be a tick between two of them
        return false;
    }
    if (job.ready) return true;
    // Without a deadline the arrival is one step, and the tick is the same whatever the speed of the thread.
    const bool at_once = !deadline || (model_ && !decode_ahead_ticks);
    job.ready = arrivals_.ready(at_once) || at_once ||
                clock() - job.asked > kPatienceUs;
    job.held_up = !job.ready;
    return job.ready;
}

void Streaming::advance_private(Slice& job, unsigned& units, uint64_t deadline, bool patient) {
    const auto& name = state_.levels()[job.index].package;
    const auto start = wall_us();
    const auto step = job.phase;
    std::optional<ArrivalBlock> work;
    if (step < Slice::Ready)
        work.emplace(job.profile, Slice::label(step),
                     step == Slice::Instantiate ? ArrivalPhase::Instantiate : ArrivalPhase::Link);
    const unsigned allowance = units;
    auto& src = job.shadow;
    if (job.phase == Slice::Read) {
        std::string why;
        if (job.incoming) {
            job.interp = lk_.find_class("Engine.InterpActor");
        } else if (!files_.empty()) {
            auto path = files_.find(name);
            if (path == files_.end()) throw std::runtime_error("unstaged package " + name);
            const bool ahead = &job != slice_.get();
            if (model_ && model_->bodies_left > 0) return;
#ifndef __vita__
            // The host's ticks do not wait for its own disk, except for a level
            // that the game wants now. Then no other read may be in the way. With
            // the console's loading times it waits for the reader, as there.
            if (!model_ && !ahead && !job.started && package_worker_->busy(true))
                for (size_t at = ahead_.size(); at-- > 0;)
                    if (ahead_[at]->started && ahead_[at]->phase == Slice::Read)
                        discard_preparation(at, "the reader is needed");
            if (!ahead && !job.started) package_worker_->busy(true);
#endif
            if (!job.started) {
                auto image = collision_files_.find(name);
                job.started = package_worker_->start_bodies(name, path->second,
                    image == collision_files_.end() ? AsyncPackageLoader::CollisionFiles{} : image->second);
                if (model_ && job.started) {
                    model_->bodies_left = model_->reader[name].bodies;
                    model_->shared = model_->reader[name].shared;
                }
                return;
            }
            AsyncPackageLoader::Result read;
            for (;;) {
                const auto count = deadline ? std::min(units, 32u) : units;
                auto batch = count;
                const bool ready = package_worker_->poll_bodies(name, batch, read, ahead && !model_);
                units -= count - batch;
                job.name_records += count - batch;
                charge(Slice::label(step), count - batch);
                if (ready) break;
                if (batch == count || !units || expired(deadline)) {
                    if (!job.prediction && units != allowance) log_slice("names", name, allowance - units, start);
                    return;
                }
            }
            job.incoming = std::move(read.package);
            job.resident = size_t(read.resident);
            job.collision = std::move(read.collision);
            job.interp = lk_.find_class("Engine.InterpActor");
            if (job.collision && read.resident < AsyncPackageLoader::kBudget)
                job.mesh_budget = AsyncPackageLoader::kBudget - size_t(read.resident);
            why = read.error;
            job.started = false;
            package_diagnostics_.push_back(format("stream worker f%d %s bytes=%llu read_us=%llu prepare_us=%llu collision_us=%llu",
                frame_, name.c_str(), (unsigned long long)read.bytes, (unsigned long long)read.read_us,
                (unsigned long long)read.parse_us, (unsigned long long)read.collision_us));
            package_diagnostics_.push_back(format("stream native f%d %s read=%llu staged=%llu us=%llu skipped=%llu skipped_bytes=%llu",
                frame_, name.c_str(), (unsigned long long)read.native_bytes,
                (unsigned long long)read.staged_bytes, (unsigned long long)read.native_us,
                (unsigned long long)read.skipped.count, (unsigned long long)read.skipped.bytes));
        } else if (loader_) job.incoming = loader_(name, &why);
        if (!job.incoming || compare_package_names(job.incoming->name(), name) != 0 ||
            (retention_ && !retention_->validate(*job.incoming, why)))
            throw std::runtime_error("streaming package " + name + ": " + why);
        if (lk_.package_detached(job.incoming->name())) {
            if (job.prediction) throw std::runtime_error("detached package");
            job.rebound = true;
            for (const auto& p : lk_.packages())
                if (p->name() == job.incoming->name()) job.pre.package = p.get();
            job.phase = Slice::Ready;
        } else {
            const auto key = NameTable::lower(job.incoming->name());
            for (const auto& p : lk_.packages())
                if (NameTable::lower(p->name()) == key) throw std::runtime_error("duplicate package " + name);
            if (job.incoming->summary().is_me() != lk_.packages().front()->summary().is_me())
                throw std::runtime_error("different package profile " + name);
            if (!lk_.particle_directory_.empty()) throw std::runtime_error("private particle image unsupported");
            job.pre.package = job.incoming.get();
            src.add_package(std::move(job.incoming));
            // The private linker starts empty. At most one root, one shell
            // per export and one synthetic provider per import can arrive.
            const size_t count = 1 + job.pre.package->exports().size() + job.pre.package->imports().size();
            src.objects_.reserve(src.objects_.size() + count);
            src.by_path_.reserve(count);
            const auto existing = lk_.package_objects_.find(key);
            if (existing != lk_.package_objects_.end()) job.root = existing->second;
            else {
                job.root = src.make_object(ObjKind::Package, PropKind::None);
                job.root->name = job.pre.package->fname();
                src.package_objects_[key] = job.root;
                src.by_path_.add(key, job.root);
            }
            job.meta = lk_.find_class("Core.Class");
            src.links_[0].exports.resize(job.pre.package->exports().size());
            src.links_[0].imports.resize(job.pre.package->imports().size());
            if (job.prediction) job.providers.resize(job.pre.package->imports().size());
            src.stats_.exports = int(src.links_[0].exports.size());
            src.stats_.imports = int(src.links_[0].imports.size());
            job.next();
        }
    }
    if (job.phase != Slice::Ready) {
        auto& pkg = *job.pre.package;
        auto& link = src.links_[0];
        auto& exports = link.exports;
        // Resolve these once per batch. Do not retain live class pointers
        // across a yield. Only private export numbers survive the batch.
        const Class* late[3]{};
        bool have_late = false;
        unsigned until_check = 0;
        while (units && job.phase < Slice::Ready) {
            const auto phase = job.phase;
            if (deadline && !until_check) {
                if (units != allowance && expired(deadline)) break;
                until_check = phase != Slice::Instantiate ? 32 : room_end_ ? 1 : 8;
            }
            if (deadline) --until_check;
            if (phase == Slice::Meshes) {
                const bool ahead = &job != slice_.get();
                if (model_ && model_->tick < model_->meshes_ready) break;
                if (!job.started && !job.meshes.empty()) {
                    if (mesh_worker_->meshes_busy(ahead, deadline != 0 && !model_)) break;
                    job.started = mesh_worker_->start_meshes(pkg, job.meshes, job.mesh_budget);
                    if (model_ && job.started) model_->meshes_ready = model_->tick + model_->reader[name].meshes;
                    if (model_ && model_->tick < model_->meshes_ready) break;
                }
                if (job.started && !mesh_worker_->poll_meshes(pkg, ahead && !model_)) break;
                job.started = false;
                if (!level_bodies) keep_late_bodies(pkg, job.kept);
                job.next();
                continue;
            }
            const size_t count = phase == Slice::Imports ? link.imports.size() : exports.size();
            if (job.cursor == count) {
                if (phase == Slice::Imports && job.pass < 7 && job.progress) {
                    job.cursor = 0;
                    job.progress = false;
                    ++job.pass;
                    continue;
                }
                // Leave room for the work at the end of a pass (slot planning,
                // field links or navigation). A fresh visit can always progress.
                if (!model_ && units != allowance && expired(deadline)) break;
                if (phase == Slice::Imports) {
                    if (std::find(link.imports.begin(), link.imports.end(), nullptr) != link.imports.end())
                        throw std::runtime_error("unresolved imports: " + name);
                    // Transcoded scripts store final slot numbers, never private ordinals.
                    src.plan_object_ids(lk_);
                } else if (phase == Slice::Layout) {
                    if (link.has_fields) src.link_inner_props();
                    if (!src.errors_.empty() || src.stats_.fields_failed || src.stats_.scripts_failed)
                        throw std::runtime_error(src.errors_.empty() ? "bad fields " + name : src.errors_.front());
                    job.inst = std::make_unique<StreamInstancer>(src, &job.stats, &pkg);
                    job.inst->predicting = job.prediction;
                    job.prepare_brushes(lk_);
                } else if (phase == Slice::Gather) {
                    if (!job.pre.level || job.stats.tags_failed) throw std::runtime_error("invalid level " + name);
                    // One long step. Its time for the level before says whether this tick has room.
                    const auto begin = clock();
                    if (patient && begin + uint64_t(navigation_us_ * double(count)) > deadline) break;
                    job.pre.objects = exports;
                    job.pre.navigation = compile_navigation(pkg);
                    if (count) navigation_us_ = double(clock() - begin) / double(count);
                }
                job.next();
                // In particular, Instantiate must not inherit the remainder of
                // Layout's 32 records. The replay clock charges records itself.
                if (!model_) until_check = 0;
                continue;
            }
            --units;
            if (model_) charge(Slice::label(phase), 1);
            size_t i = job.cursor++;
            if (phase == Slice::Imports) {
                const bool added = bind_import(src, 0, i, true, job.pass == 7, job.synthesized, &lk_,
                                               job.prediction ? &job.providers[i] : nullptr);
                job.progress |= added;
                if (job.prediction && added) {
                    const auto* ref = link.imports[i];
                    if (job.synthesized || (ref->lifetime & (kMayLeave | kMayDie | kHolder)))
                        throw std::runtime_error("transient import " + ref->path());
                }
                continue;
            }
            const auto& ex = pkg.exports()[i];
            Object*& o = exports[i];
            switch (phase) {
            case Slice::Shells: {
                PropKind pk;
                auto kind = job.kinds.get(pkg, i, &pk);
                link.has_fields |= kind != ObjKind::Object && kind != ObjKind::Package;
                link.has_defaults |= (ex.object_flags & RF_ClassDefaultObject) != 0;
                o = src.make_object(kind, pk);
                o->name = ex.name;
                o->flags = ex.object_flags;
                o->package = &pkg;
                o->export_index = int32_t(i);
                break;
            }
            case Slice::Outers:
                if (ex.outer > 0) o->outer = exports.at(size_t(ex.outer - 1));
                else if (!(o->kind == ObjKind::Package && !ex.outer && ex.forced_export())) o->outer = job.root;
                break;
            case Slice::Paths:
                if (ex.outer >= 0) {
                    Linker::lowered_path(o, &job.path_key);
                    src.by_path_.add(job.path_key, o);
                }
                break;
            case Slice::Classes: {
                if (ex.outer < 0) o->outer = src.resolve(&pkg, ex.outer);
                auto* cls = ex.class_index ? src.resolve(&pkg, ex.class_index) : job.meta;
                if (!cls || cls->kind != ObjKind::Class) throw std::runtime_error("unresolved class " + o->path());
                o->cls = static_cast<Class*>(cls);
                o->archetype = src.resolve(&pkg, ex.archetype);
                break;
            }
            case Slice::Fields:
                if (o->is_field()) {
                    if (src.parse_field(&pkg, i, o)) ++src.stats_.fields_parsed;
                    else ++src.stats_.fields_failed;
                }
                break;
            case Slice::Layout:
                if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
                    o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
                    auto* s = static_cast<Struct*>(o);
                    if (s->parsed && !s->linked && !src.link_struct(s))
                        throw std::runtime_error("failed layout " + o->path());
                }
                break;
            case Slice::Instantiate:
                if (o->kind == ObjKind::Object) job.inst->ensure(o, 0);
                break;
            case Slice::Gather:
                if (!job.gather_brush(o, i) && !level_bodies) {
                    if (!have_late) {
                        late[0] = lk_.find_class("Engine.Level");
                        late[1] = lk_.find_class("Engine.Model");
                        late[2] = lk_.find_class("Engine.StaticMesh");
                        have_late = true;
                    }
                    for (auto* kind : late) if (kind && o->is_a(kind)) {
                        job.kept.push_back(i);
                        break;
                    }
                }
                // Component references are now resolved. Only copy local
                // export indices. The worker never sees an object pointer.
                if (job.mesh_budget && o->kind == ObjKind::Object && o->props) {
                    const auto stage = [&](Object* mesh) {
                        if (mesh && mesh->package == &pkg && mesh->export_index >= 0)
                            job.meshes.push_back(size_t(mesh->export_index));
                    };
                    if (job.interp && o->is_a(job.interp)) {
                        auto* part = apt::property(o, "StaticMeshComponent").object();
                        if (!part) part = apt::property(o, "CollisionComponent").object();
                        stage(apt::property(part, "StaticMesh").object());
                    }
                    if (has_native_collision_inputs(o)) visit_breakable_collision_meshes(o, stage);
                }
                // Record native work in export order. Execute it only after
                // admission, when its object and component owners are live.
                if (job.prediction && o->kind == ObjKind::Object &&
                    (retention_ || !job.interp || !job.level || o->is_a(job.interp) ||
                     o->is_a(job.level) || has_native_collision_inputs(o)))
                    job.capture.push_back(o);
                if (!job.pre.level && o->cls && o->cls->path() == "Engine.Level") job.pre.level = o;
                if (o->kind == ObjKind::Object && o->props && o->cls &&
                    !(o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) &&
                    world_.actor_class() && o->is_a(world_.actor_class())) job.pre.actors.push_back(o);
                break;
            default: throw std::logic_error("unexpected level phase");
            }
        }
    }
    if (!job.prediction && step != Slice::Ready)
        log_slice(Slice::label(step), name, allowance - units, start);
}

bool level_bodies = std::getenv("ME_LEVEL_BODIES") != nullptr;

// The objects of the level are complete, and nothing reads their tag lists again. A level made ahead waits for
// minutes with them. The arrival reads the level actor list, brush models, moving polygons
// and the meshes that move. They stay, so that it reads nothing from the card that it did not read before.
void Streaming::keep_late_bodies(Package& package, const std::vector<size_t>& kept) {
#if ME_HOST_CHECKS
    static const bool check = std::getenv("ME_CHECK_LATE_BODIES") != nullptr;
    if (check && !Package::late_body)
        Package::late_body = [](const Package& from, size_t e) {
            std::fprintf(stderr, "ME_CHECK_LATE_BODIES read again: %s %s %s\n", from.name().c_str(),
                         from.path_of(from.exports()[e].class_index).c_str(), names().str(from.exports()[e].name).c_str());
        };
#endif
    package.keep_bodies(kept);
}

void Streaming::publish_slice(unsigned remaining, uint64_t deadline) {
    auto& job = *slice_;
    const size_t index = job.index;
    const auto& row = state_.levels()[index];
    const auto& name = row.package;
    const auto start = wall_us();
    ScopedFlag commit(committing_);
    // Publication means that the complete package is resident, as distinct
    // from bIsVisible. No caller can observe an incomplete package table.
    // Once published, finish integration before servicing any later removal.
    unsigned used = 0;
    auto debit = [&](unsigned count) {
        remaining -= std::min(count, remaining);
        charge(Slice::label(job.phase), count);
        if (expired(deadline)) remaining = 0;
        used += count;
    };
    if (job.phase == Slice::Ready) {
        ArrivalBlock block(job.profile, "transfer", ArrivalPhase::Link);
        job.held_up = !transfer_slice(remaining, deadline);
        if (job.held_up) {
            log_slice("rebind", name, remaining, start);
            return;
        }
        auto& pre = preloaded_[row.name] = std::move(job.pre);
        ++stats_.transferred;
        if (group_startup_) pre.collision = std::move(job.collision);
        tickets_.push_back({index, job.visible, nullptr});
        if (group_startup_ && tickets_.size() == only_->size()) {
            // Binding, BeginPlay, Kismet and notifications run in the
            // original descriptor order, independent of slot allocation.
            std::sort(tickets_.begin(), tickets_.end(),
                      [](const Ticket& a, const Ticket& b) { return a.index < b.index; });
        }
        if (!gate_->publish(job.gate)) throw std::runtime_error("lost display gate: " + name);
        resident_[index] = job.gate;
        objects_[row.name].level = pre.level;
        write_flags(index);
        world_.set_streamed_level_visible(pre.level, false);
        debit(unsigned(pre.objects.size()));
        log_slice("transfer", name, used, start);
        job.next();
        // The bind belongs to this visit. When the transfer has used the room of the frame, it goes on in the next
        // ticks and does not wait for the next visit.
        if (room_end_ && deadline && !remaining && arrivals_.prepare_step) job.binding = true;
    }
    auto& pre = preloaded_.at(row.name);
    ArrivalHooks::Levels levels;
    for (const auto& ticket : tickets_) levels.push_back(state_.levels()[ticket.index].package);
    if (job.phase == Slice::Components && remaining) {
        ArrivalBlock block(job.profile, "components", ArrivalPhase::Instantiate);
        const auto after = wall_us();
        const auto before = used;
        // The cooked actor array includes empty slots. Keep it intact and
        // process native component inputs in export order, in batches that
        // contain no more than fifty actors.
        const auto& inputs = job.admitted && !job.paced ? job.capture : pre.objects;
        std::vector<Object*> batch;
        while (job.cursor < inputs.size() && remaining) {
            unsigned actors = 0;
            do {
                auto* o = inputs[job.cursor++];
                batch.push_back(o);
                if (o && o->cls && o->is_a(world_.actor_class())) ++actors;
            } while (job.cursor < inputs.size() && actors < 50 && batch.size() < (deadline ? 32u : 256u) &&
                     batch.size() < remaining);
            world_.capture_level_actor_arrays(batch, !retention_);
            debit(unsigned(batch.size()));
            batch.clear();
        }
        if (job.cursor == inputs.size()) {
            if (retention_) retention_->stage(lk_, *pre.package);
            job.next();
        }
        log_slice("components", name, used - before, after);
    }
    // The restart instances inherited meshes in slot order across the
    // entire group. Starting one level early would allocate script actors
    // between those components and change subsequent object references.
    if (group_startup_ && job.phase == Slice::Collision && tickets_.size() < only_->size()) {
        report_owner("prepared", index, job.profile);
        slice_.reset();
        return;
    }
    try {
        if (job.phase == Slice::Collision && remaining) {
            ArrivalBlock block(job.profile, "collision", ArrivalPhase::Collision);
            const auto after = wall_us();
            if (arrivals_.prepare_step && (deadline || job.binding)) {
                // The console model has its own clock and charges the whole bind below.
                step_watch.begin();
                job.binding = !arrivals_.prepare_step(levels, model_ ? 0 : deadline);
                note_step("bind", name);
                if (job.binding) {
                    log_slice("binding", name, 0, after);
                    return;
                }
            } else arrivals_.prepare(levels);
            log_slice("collision", name, unsigned(pre.objects.size()), after);
            debit(unsigned(pre.objects.size()));
            // The bind used this visit's budget. Finish its startup on the next tick,
            // then count the normal interval before the next level can take a turn.
            if (job.admitted && job.option == Ahead::Resume && deadline && !remaining && visits_.eligible())
                job.held_up = true;
            if (deadline && !visits_.eligible() && !player_held_) remaining = 0;
            if (arrivals_.ask && !decode_ahead_slow) {
                // The bind has used the time of this tick, so the next ones ask. A visit with time left goes on there.
                job.ask = deadline && !model_;
                if (!job.ask) ask_ahead(job, levels, 0);
                else if (remaining) {
                    job.held_up = true;
                    remaining = 0;
                }
            }
            job.next();
        }
        if (job.phase == Slice::Startup && remaining && startup_ready(job, levels, deadline)) {
            if (job.pending_clear < state_.size()) {
                const auto& prior = state_.levels()[job.pending_clear];
                if (prior.loaded && !prior.visible && !state_.wants_loaded(prior.name)) {
                    std::string why;
                    const Linker::SharedPreflight once(lk_);
                    {
                        ArrivalBlock check(departures_[job.pending_clear], "preflight", ArrivalPhase::Unload);
                        if (!preflight_unload(prior.package, why)) throw std::runtime_error(why);
                    }
                    if (!clear_member(job.pending_clear, deadline != 0)) return;
                    level_left_ = true;
                }
                job.pending_clear = size_t(-1);
            }
            const auto after = wall_us();
            ArrivalBlock block(job.profile, "startup", ArrivalPhase::BeginPlay);
            // The two callback passes form one indivisible retail operation.
            if (group_startup_) check_arrivals();
            for (const auto& ticket : tickets_)
                if (!adopt_preloaded(ticket.index)) throw std::logic_error("duplicate level adoption");
            arrivals_.finish(levels);
            log_slice("startup", name, unsigned(pre.actors.size()), after);
            debit(unsigned(pre.actors.size()));
            job.next();
        }
        if (job.phase == Slice::Visible && remaining) {
            ArrivalBlock block(job.profile, "kismet", ArrivalPhase::Kismet);
            const auto after = wall_us();
            if (auto* k = world_.kismet()) {
                ArrivalZone registration(ArrivalPhase::Kismet);
                for (const auto& ticket : tickets_) {
                    const auto& member = state_.levels()[ticket.index];
                    k->add_level_package(member.package, preloaded_.at(member.name).objects);
                }
            }
            log_slice("kismet", name, unsigned(pre.objects.size()), after);
            debit(unsigned(pre.objects.size()));
        } else {
            log_slice("integration", name, used, start);
            return;
        }
    } catch (...) {
        arrivals_.discard(levels);
        throw;
    }
    // A restore or release may supersede demand after table transfer.
    // Finish the admitted graph without flashing a revoked level.
    const bool visible = job.visible && state_.wants_loaded(row.name) && state_.wants_visible(row.name);
    {
        ArrivalBlock block(job.profile, "publish", ArrivalPhase::Other);
        if (!group_startup_) tickets_.front().visible = visible;
        for (const auto& ticket : tickets_)
            preloaded_.at(state_.levels()[ticket.index].name).package->discard_staged_assets();
        publish_arrivals();
    }
    log_slice("publication", name, used, start);
    report_owner("arrival", index, job.profile);
    slice_.reset();
}

Streaming::Streaming(Linker& lk, Vm& vm, World& world) : lk_(lk), vm_(vm), world_(world) {
    bind();
}
void Streaming::enable_package_worker(const std::string& directory, const std::string& pack_id) {
    package_worker_ = std::make_unique<AsyncPackageLoader>(directory, pack_id);
    note("async package stage2 private tables/body/tag headers; semantic values/link/activation remain owner; readiness barriers retained");
}
std::unique_ptr<Package> Streaming::load_package(const std::string& name, std::string* error) {
    if (!package_worker_ || !files_.empty()) return loader_(name, error);
    auto result = package_worker_->take(name);
    *error = result.error;
    package_diagnostics_.push_back(format("package timeline f%d %s read_us=%llu parse_excluding_read_us=%llu idle_us=%llu overlap_us=%llu request_us=%llu start_us=%llu finish_us=%llu take_us=%llu",
        frame_,name.c_str(),(unsigned long long)result.read_us,(unsigned long long)result.parse_us,
        (unsigned long long)result.idle_us,(unsigned long long)result.overlap_us,
        (unsigned long long)result.request_us,(unsigned long long)result.start_us,
        (unsigned long long)result.finish_us,(unsigned long long)result.take_us));
    ++activation_work_;
    package_diagnostics_.push_back(format("async package %s open %.3f ms tags %.3f ms readiness_barrier %.3f ms names %.3f ms card %llu bytes %llu reads arena %llu B",
        name.c_str(), double(result.open_us)/1000., double(result.tags_us)/1000.,
        double(result.wait_us)/1000., double(result.relocate_us)/1000.,
        (unsigned long long)result.bytes, (unsigned long long)result.reads, (unsigned long long)result.resident));
    return std::move(result.package);
}
bool Streaming::load_asset_package(const std::string& name) {
    for (const auto& pkg : lk_.packages()) if (compare_package_names(pkg->name(), name) == 0) return true;
    if (!loader_) return false;
    std::string error;
    auto pkg = load_package(name, &error);
    std::vector<Object*> exports;
    if (!pkg || !lk_.link_package(std::move(pkg), &exports, &error, false)) {
        note("asset package " + name + ": " + error);
        return false;
    }
    StreamInstancer inst(lk_, &stats_);
    for (Object* o : exports)
        if (o && o->kind == ObjKind::Object) inst.ensure(o, 0);
    // Runtime-selected CH_Alice_*_SF outfits are deliberately kept open.
    // They are outside WorldInfo.StreamingLevels and have no manifest rows.
    // Do not release their bytes without adding an outfit dependency cook.
    return true;
}

bool Streaming::queue_asset_package(const std::string& name, std::function<void(bool)> completion) {
    if (!loader_) return false;
    for (const auto& pending : pending_assets_) if (pending.first == name) return false;
    if (package_worker_ && files_.empty()) package_worker_->prefetch(name);
    pending_assets_.emplace_back(name, std::move(completion));
    return true;
}

Streaming::~Streaming() {
    if (slice_ && slice_->phase <= Slice::Ready) cancel_slice();
    for (auto& pair : resident_) gate_->release(pair.second);
    if (g_streaming == this) g_streaming = nullptr;
}

Object* Streaming::find_object(const std::string& path) const { return lk_.find(path); }

std::weak_ptr<const nav::Level> Streaming::navigation(const std::string& package) const {
    const auto it = navigation_.find(package);
    return it == navigation_.end() ? std::weak_ptr<const nav::Level>{} : it->second;
}

std::shared_ptr<const nav::Level> Streaming::compile_navigation(const Package& package) {
    nav::Level level;
    std::string error;
    if (!nav::decode_level(package, level, error)) {
        note("navigation: " + error);
        return {};
    }
    if (!level.resident_bytes()) return {};
    return std::make_shared<const nav::Level>(std::move(level));
}

bool Streaming::initialize(const std::vector<std::string>& startup_levels, std::string* err) {
    if (initialized_) return true;
    for (const auto& p : lk_.packages())
        if (p) startup_packages_.insert(p->name());
    PackageNames startup;
    startup_levels_.clear();
    for (const auto& name : startup_levels) {
        const auto loaded = startup_packages_.find(name);
        const auto& canonical = loaded == startup_packages_.end() ? name : *loaded;
        if (startup.insert(canonical).second) startup_levels_.push_back(canonical);
    }
    if (!read_levels(startup, err)) return false;
    for (const auto& package : lk_.packages()) {
        if (package && startup.count(package->name())) {
            if (auto nav = compile_navigation(*package))
                navigation_.emplace(package->name(), std::move(nav));
        }
    }
    read_volumes();
    std::vector<std::string> departing;
    for (const auto& package : lk_.packages())
        for (const auto& level : state_.levels())
            if (compare_package_names(package->name(), level.package) == 0) {
                departing.push_back(package->name());
                break;
            }
    lk_.index_code(departing);
    lk_.track_departures(departing, vm_);
    lk_.defer_reclaim(lk_.tracks_departures());
    initialized_ = true;
    return true;
}

void Streaming::bind() {
    Object* wi = world_.world_info();
    if (wi && wi->cls) {
        refs_.streaming_levels = wi->cls->find_prop(names().make("StreamingLevels"));
    }
    Class* ls = lk_.find_class("Engine.LevelStreaming");
    if (ls) {
        refs_.package_name = ls->find_prop(names().make("PackageName"));
        refs_.loaded_level = ls->find_prop(names().make("LoadedLevel"));
        refs_.should_load = ls->find_prop(names().make("bShouldBeLoaded"));
        refs_.should_visible = ls->find_prop(names().make("bShouldBeVisible"));
        refs_.is_visible = ls->find_prop(names().make("bIsVisible"));
        refs_.load_pending = ls->find_prop(names().make("bHasLoadRequestPending"));
        refs_.unload_pending = ls->find_prop(names().make("bHasUnloadRequestPending"));
        refs_.should_block = ls->find_prop(names().make("bShouldBlockOnLoad"));
        refs_.requested_unload = ls->find_prop(names().make("bIsRequestingUnloadAndRemoval"));
        refs_.editor_volumes = ls->find_prop(names().make("EditorStreamingVolumes"));
    }
    Class* vol = lk_.find_class("Engine.LevelStreamingVolume");
    if (vol) {
        refs_.b_disabled = vol->find_prop(names().make("bDisabled"));
        refs_.collision_component = vol->find_prop(names().make("CollisionComponent"));
    }
    Class* bc = lk_.find_class("Engine.BrushComponent");
    if (bc) {
        refs_.brush_agg_geom = bc->find_prop(names().make("BrushAggGeom"));
        refs_.convex_elems = bc->find_prop(names().make("ConvexElems"));
        refs_.face_plane = bc->find_prop(names().make("FacePlaneData"));
    }
}

bool Streaming::read_levels(const PackageNames& startup, std::string* err) {
    Object* wi = world_.world_info();
    if (!wi || !wi->props || !refs_.streaming_levels || refs_.streaming_levels->pk != PropKind::Array) {
        if (err) *err = "WorldInfo.StreamingLevels is not readable";
        return false;
    }
    auto* arr = reinterpret_cast<ScriptArray*>(wi->props + refs_.streaming_levels->offset);
    Property* inner = prop_inner(refs_.streaming_levels);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    if (!inner || inner->pk != PropKind::Object || es < int32_t(sizeof(Object*)) ||
        (arr->num > 0 && !arr->data)) {
        if (err) *err = "WorldInfo.StreamingLevels has no element type";
        return false;
    }
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* o = nullptr;
        std::memcpy(&o, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof o);
        const Name name = descriptor_name(o, refs_.package_name);
        if (name.none()) continue;
        const std::string pkg = names().str(name);
        if (pkg.empty() || state_.find(pkg)) continue;
        const auto loaded = startup.find(pkg);
        const bool initial = loaded != startup.end();
        const size_t index = state_.add_level(pkg, initial ? *loaded : pkg, initial);
        objects_[pkg] = LevelObject{o, nullptr};
        ++stats_.levels;
        if (initial) ++stats_.initial;
        if (initial) {
            // The map already adopted the actors of these packages; attach the
            // level object the actors live in, as ULevelStreaming::SetLoaded does.
            Object* level = nullptr;
            for (Object* a : world_.actors()) {
                if (!a || !a->package || compare_package_names(a->package->name(), pkg) != 0) continue;
                if (a->outer && a->outer->cls && a->outer->cls->path() == "Engine.Level") {
                    level = a->outer;
                    break;
                }
            }
            if (!level) level = lk_.find(pkg + ".TheWorld.PersistentLevel");
            objects_[pkg].level = level;
            set_bool(o, "bShouldBeLoaded", true);
            set_bool(o, "bShouldBeVisible", true);
            set_bool(o, "bIsVisible", true);
            set_object(o, "LoadedLevel", level);
            emit(0, index, true, true);
        }
    }
    return true;
}

const StreamingState::Level* Streaming::descriptor_level(Object* descriptor) const {
    const Name name = descriptor_name(descriptor, refs_.package_name);
    return name.none() ? nullptr : state_.find(names().str(name));
}

uint8_t Streaming::volume_usage(const Object* volume) {
    if (!volume || !volume->cls) return 0;
    // v690 retains a deprecated Usage alongside StreamingUsage. v536 only
    // has Usage. Instancing has already inherited any omitted byte from the CDO.
    const Property* p = volume->cls->find_prop(names().make("StreamingUsage"));
    if (!p) p = volume->cls->find_prop(names().make("Usage"));
    if (!p || p->pk != PropKind::Byte) return 0;
    if (!volume->props) volume = volume->cls->cdo;
    return volume && volume->props ? volume->props[p->offset] : 0;
}

void Streaming::read_volumes() {
    for (Object* a : world_.actors()) {
        if (!a || !a->props || !a->cls || a->cls->path() != "Engine.LevelStreamingVolume") continue;
        Volume v;
        v.actor = a;
        v.location = get_vec(a, "Location");
        v.rotation = get_rot(a, "Rotation");
        v.scale = get_float(a, "DrawScale");
        if (v.scale == 0.f) v.scale = 1.f;
        v.usage = volume_usage(a);
        Property* p = a->cls->find_prop(names().make("StreamingLevels"));
        if (p && p->pk == PropKind::Array) {
            auto* arr = reinterpret_cast<ScriptArray*>(a->props + p->offset);
            Property* inner = prop_inner(p);
            const int32_t es = inner && inner->pk == PropKind::Object ? prop_element_stride(inner) : 0;
            for (int32_t i = 0; arr->data && es >= int32_t(sizeof(Object*)) && i < arr->num; ++i) {
                Object* lv = nullptr;
                std::memcpy(&lv, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                            sizeof lv);
                if (const auto* level = descriptor_level(lv))
                    v.levels.push_back(level->name);
            }
        }
        Object* comp = get_object(a, "CollisionComponent");
        if (comp && comp->props && comp->cls && refs_.brush_agg_geom) {
            Property* agg = comp->cls->find_prop(names().make("BrushAggGeom"));
            Struct* agg_struct = agg ? prop_struct_type(agg) : nullptr;
            Property* ce = agg_struct ? agg_struct->find_prop(names().make("ConvexElems")) : nullptr;
            if (ce && ce->pk == PropKind::Array) {
                auto* elems = reinterpret_cast<ScriptArray*>(comp->props + agg->offset + ce->offset);
                Property* ei = prop_inner(ce);
                const int32_t ees = ei ? prop_element_stride(ei) : 0;
                Struct* es = ei ? prop_struct_type(ei) : nullptr;
                Property* fp = es ? es->find_prop(names().make("FacePlaneData")) : nullptr;
                if (fp && fp->pk == PropKind::Array) {
                    Property* fpi = prop_inner(fp);
                    const int32_t fes = fpi ? prop_element_stride(fpi) : 0;
                    for (int32_t e = 0; ei && ees > 0 && e < elems->num; ++e) {
                        uint8_t* base = static_cast<uint8_t*>(elems->data) + size_t(e) * size_t(ees);
                        auto* planes = reinterpret_cast<ScriptArray*>(base + fp->offset);
                        std::vector<Volume::Plane> elem;
                        for (int32_t i = 0; fpi && fes >= 16 && i < planes->num; ++i) {
                            float* q = reinterpret_cast<float*>(static_cast<uint8_t*>(planes->data) +
                                                               size_t(i) * size_t(fes));
                            Volume::Plane pl;
                            pl.w = -q[0];
                            pl.n[0] = q[1];
                            pl.n[1] = q[2];
                            pl.n[2] = q[3];
                            elem.push_back(pl);
                        }
                        if (!elem.empty()) v.elems.push_back(std::move(elem));
                    }
                }
            }
        }
        v.has_geometry = !v.elems.empty();
        volumes_.push_back(v);
    }
}

bool Streaming::point_in_volume(const Volume& v, const Vec3& p) const {
    if (!v.has_geometry || (refs_.b_disabled && bool_get(
            refs_.b_disabled, v.actor->props + refs_.b_disabled->offset))) return false;
    float ax[3], ay[3], az[3];
    rot_axes(v.rotation.pitch, v.rotation.yaw, v.rotation.roll, ax, ay, az);
    const float s = v.scale != 0.f ? v.scale : 1.f;
    const float dx = p.x - v.location.x;
    const float dy = p.y - v.location.y;
    const float dz = p.z - v.location.z;
    const double lx = (double(dx) * ax[0] + double(dy) * ax[1] + double(dz) * ax[2]) / s;
    const double ly = (double(dx) * ay[0] + double(dy) * ay[1] + double(dz) * ay[2]) / s;
    const double lz = (double(dx) * az[0] + double(dy) * az[1] + double(dz) * az[2]) / s;
    for (const std::vector<Volume::Plane>& elem : v.elems) {
        bool inside = true;
        for (const Volume::Plane& pl : elem) {
            const double d = double(pl.w) + double(pl.n[0]) * lx + double(pl.n[1]) * ly +
                             double(pl.n[2]) * lz;
            if (d > 0.01) {
                inside = false;
                break;
            }
        }
        if (inside) return true;
    }
    return false;
}

Vec3 Streaming::view_location() const {
    if (view_override_) return view_;
    if (auto* lp = world_.local_player()) {
        if (Object* cam = lp->player_camera()) {
            if (cam->props && cam->cls) {
                Property* cc = cam->cls->find_prop(names().make("CameraCache"));
                Struct* cache = cc ? prop_struct_type(cc) : nullptr;
                Property* pov = cache ? cache->find_prop(names().make("POV")) : nullptr;
                Struct* povs = pov ? prop_struct_type(pov) : nullptr;
                Property* loc = povs ? povs->find_prop(names().make("Location")) : nullptr;
                if (cc && pov && loc && cc->pk == PropKind::Struct && pov->pk == PropKind::Struct) {
                    Vec3 v{};
                    std::memcpy(&v, cam->props + cc->offset + pov->offset + loc->offset, sizeof v);
                    if (v.x != 0.f || v.y != 0.f || v.z != 0.f) return v;
                }
            }
        }
        if (Object* pc = lp->controller()) {
            if (Object* pawn = get_object(pc, "Pawn"))
                return Vec3{world_.get_vec(pawn, "Location").x,
                            world_.get_vec(pawn, "Location").y,
                            world_.get_vec(pawn, "Location").z +
                                world_.get_float(pawn, "EyeHeight")};
        }
    }
    if (has_start_view_) return start_view_;
    // Before the local player exists (map load), the engine starts from the
    // PlayerStart; that point decides the starting LevelStreamingVolumes. The
    // checkpoint start replaces it with the saved player view before the first
    // streaming pass (set_start_view).
    Object* fallback = nullptr;
    for (Object* a : world_.actors()) {
        if (!a || !a->cls) continue;
        const std::string c = a->cls->path();
        if (c != "Engine.PlayerStart" && c != "GameFramework.PlayerStart") continue;
        if (!fallback || get_bool(a, "bPrimaryStart")) fallback = a;
        if (get_bool(a, "bPrimaryStart")) break;
    }
    if (fallback) {
        Vec3 v = world_.get_vec(fallback, "Location");
        v.z += world_.get_float(fallback, "EyeHeight");
        return v;
    }
    return view_;
}

void Streaming::apply_volume_coverage() {
    perf::ExclusiveZone volumes(perf::kStreamVolumes);
    Vec3 view = view_location();
    if (!view_override_ && world_.kismet() && world_.kismet()->matinee()) {
        Vec3 camera;
        const auto director = world_.kismet()->matinee()->director_view(camera);
        if (director == Matinee::DirectorView::Active ||
            (director == Matinee::DirectorView::Handoff &&
             std::none_of(volumes_.begin(), volumes_.end(), [&](const Volume& v) {
                 return !v.levels.empty() && point_in_volume(v, view);
             })))
            view = camera;
    }
    state_.clear_volume_requests();
    for (const Volume& v : volumes_) {
        if (!point_in_volume(v, view)) continue;
        const bool load = v.usage == 0 || v.usage == 1 || v.usage == 2 || v.usage == 3 || v.usage == 4;
        const bool visible = v.usage == 1 || v.usage == 2;
        for (const std::string& name : v.levels) state_.volume_request(name, load, visible);
    }
}

std::vector<Streaming::Coverage> Streaming::coverage_at(const Vec3& point) const {
    std::map<std::string, std::pair<bool, bool>> wanted;
    for (const Volume& v : volumes_) {
        if (!point_in_volume(v, point)) continue;
        const bool load = v.usage == 0 || v.usage == 1 || v.usage == 2 || v.usage == 3 || v.usage == 4;
        const bool visible = v.usage == 1 || v.usage == 2;
        for (const std::string& name : v.levels) {
            auto& flags = wanted[name];
            flags.first = flags.first || load;
            flags.second = flags.second || visible;
        }
    }
    std::vector<Coverage> out;
    for (const StreamingState::Level& l : state_.levels()) {
        auto it = wanted.find(l.name);
        if (it == wanted.end()) continue;
        out.push_back(Coverage{l.name, it->second.first, it->second.second});
    }
    return out;
}

void Streaming::begin_checkpoint_restore(const std::vector<CheckpointLevelState>& rows,
                                          const Vec3& location,
                                          const std::vector<std::string>& loaded_order) {
    if (slice_ && slice_->phase <= Slice::Ready) cancel_slice();
    discard_preparations("checkpoint");
    if (!tickets_.empty()) cancelled_ = true;
    checkpoint_boot_ = true;
    checkpoint_loaded_order_ = loaded_order;
    set_start_view({location.x, location.y, location.z + 54.f});
    for (const auto& row : rows) state_.checkpoint_request(row);
}

void Streaming::end_checkpoint_restore(const std::vector<CheckpointLevelState>& requests) {
    // The logical level table got the packages into place. For subsequent
    // ticks, retain the original sources of requests so volume-owned levels
    // are not pinned indefinitely by the checkpoint loader.
    for (const auto& row : requests) state_.checkpoint_request(row);
    checkpoint_boot_ = false;
    checkpoint_loaded_order_.clear();
}

void Streaming::settle_for_restore() {
    if (!sliced()) return;
    if (updating_) throw std::logic_error("restore from a streaming callback");
    discard_preparations("restore");
    // Discard private work. Once resident, complete adoption through the
    // normal drain so the restore can see and remove the entire package.
    // Do not let the drain start siblings from the old script action.
    for (const auto& row : state_.levels()) {
        if (row.loaded) state_.request(row.name, row.visible);
        else state_.release_request(row.name);
    }
    visits_ = {};
    if (slice_ || detach_) tick(0);
}

bool Streaming::settled() const {
    if (!arrivals_idle()) return false;
    // A hidden level that waits for the collector blocks nobody.
    for (const auto& action : state_.plan())
        if (action.kind != StreamingState::ActionKind::kUnload) return false;
    return true;
}

const std::string& Streaming::waits_for_room() const {
    static const std::string none;
    const auto& levels = state_.levels();
    const bool leaves = !gate_->no_room.empty() && std::any_of(levels.begin(), levels.end(), [&](const auto& level) {
        return level.visible && !state_.wants_visible(level.name);
    });
    return leaves ? gate_->no_room : none;
}

void Streaming::flush_step() {
    visits_.skip_wait();
    tick(world_.frame());
}

void Streaming::begin_script_reload() {
    if (updating_ || detach_) throw std::logic_error("script reload during streaming");
    discard_preparations("script reload");
    if (slice_ && slice_->phase <= Slice::Ready) cancel_slice();
}

void Streaming::flush_checkpoint() {
    if (arrivals_.prepare) {
        if (updating_) return;  // BeginPlay and event sinks may themselves flush.
        ScopedFlag drain(draining_);
        tick(frame_);
        return;
    }
    // Finish pending adoptions without spending simulated frames to drain
    // them. New requests are applied in the normal streaming tick.
    while (queue_.busy()) {
        const auto done = queue_.tick();
        if (done != StreamingQueue::kNone) finish_load(done);
    }
}

void Streaming::level_start() {
    if (level_started_) return;
    level_started_ = true;
    frame_ = 0;
    if (arrivals_.prepare) {
        tick(0);
        return;
    }
    if (!deferred_) {
        // First pass loads the starting volumes; the second applies their
        // visibility before BeginPlay. The scenario builds the collision world
        // between this and start_game, so no rebuild happens per level.
        tick(0);
        tick(0);
        return;
    }
    // Checkpoint start: link the package of every level the checkpoint flags
    // and the starting volumes request now, so the collision build sees their
    // cooked geometry, but queue the actor adoption on the game's load order.
    apply_volume_coverage();
    for (size_t i = 0; i < state_.size(); ++i) {
        const StreamingState::Level& l = state_.levels()[i];
        if (l.initial || l.loaded || !state_.wants_loaded(l.name)) continue;
        preload_level(i);
    }
    const std::vector<StreamingState::Action> actions = state_.update();
    bool first = true;
    for (const StreamingState::Action& a : actions) {
        if (a.kind != StreamingState::ActionKind::kLoad) continue;
        const StreamingState::Level& l = state_.levels()[a.index];
        auto it = preloaded_.find(l.name);
        if (it == preloaded_.end()) continue;
        uint64_t bytes = 0;
        if (!it->second.objects.empty()) {
            if (Object* o = it->second.objects.front(); o && o->package)
                bytes = o->package->file_size();
        }
        // The measured 490 ms between the persistent package open and the
        // first sublevel: only the first queued job carries that delay.
        queue_.push(a.index, first ? kFirstStreamDelayFrames : stream_load_frames(bytes));
        first = false;
    }
    for (size_t i = 0; i < state_.size(); ++i) write_flags(i);
}

std::vector<std::string> Streaming::loaded_levels() const {
    std::vector<std::string> out = startup_levels_;
    for (const StreamingState::Level& l : state_.levels()) {
        if (l.loaded && find_package_name(out, l.package) == out.end())
            out.push_back(l.package);
    }
    if (checkpoint_boot_) {
        auto rank = [&](const std::string& name) {
            if (!startup_levels_.empty() && compare_package_names(name, startup_levels_.front()) == 0)
                return std::ptrdiff_t(-1);
            return find_package_name(checkpoint_loaded_order_, name) -
                   checkpoint_loaded_order_.begin();
        };
        std::stable_sort(out.begin(), out.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    }
    // Story staging is private until the complete group has committed.
    if (arrivals_.prepare) return out;
    // Deferred mode: the collision build runs before the scheduled adoption.
    for (const auto& kv : preloaded_) {
        if (find_package_name(out, kv.first) == out.end()) out.push_back(kv.first);
    }
    return out;
}

void Streaming::set_view_location(const Vec3& loc) {
    view_ = loc;
    view_override_ = true;
}

void Streaming::set_start_view(const Vec3& loc) {
    start_view_ = loc;
    has_start_view_ = true;
}

void Streaming::tick(int frame) {
    if (!initialized_) return;
    // Memory of what left in earlier ticks. Nothing refers to it any more.
    lk_.reclaim(kReclaimUs);
    settle_paths();
    if (lk_.collector() == Collector::Check && frame % 60 == 0) {
        lk_.audit_holders(vm_);
        lk_.require_exact();
    }
    if (!arrivals_.prepare) return update_streaming(frame);
    if (aborted_) throw std::runtime_error("story streaming aborted; restart required");
    if (updating_) return;
    ScopedFlag update(updating_);
    struct Finish {
        uint64_t& at;
        ~Finish() { at = activation_clock(); }
    } finish{finished_at_};
    try {
        // Between world ticks, no script can change a default or an outer.
        // Complete the same clear before processing any later requests.
        if (detach_) {
            if (!clear_member(detaching_, frame > 0 && !draining_ && !checkpoint_boot_)) return;
            level_left_ = true;
            if (slice_) slice_->pending_clear = SIZE_MAX;
            else settle_departures(true);
            publish_requests();
            if (frame > 0 && !draining_ && !checkpoint_boot_) return;
        }
        update_streaming(frame);
    } catch (...) {
        // A linked field can be referenced by VM layouts. Never tear it
        // out in isolation or resume latent actions against a broken graph.
        aborted_ = true;
        detach_.reset();
        if (slice_) {
            if (tickets_.empty()) cancel_slice();
            else {
                if (!resident_.count(slice_->index)) gate_->cancel(slice_->gate);
                slice_.reset();
            }
        }
        ++stats_.failed;
        callback_requests_.clear();
        queue_.reset();
        ObjectSet exports;
        for (const auto& ticket : tickets_) {
            const auto& row = state_.levels()[ticket.index];
            // A throwing observer sees an already committed group.
            if (row.loaded) continue;
            const auto pre = preloaded_.find(row.name);
            if (pre != preloaded_.end() && pre->second.adopted) {
                for (auto* object : pre->second.objects) if (object) exports.insert(object);
                navigation_.erase(row.package);
            }
            state_.unloaded(ticket.index);
            objects_[row.name].level = nullptr;
            write_flags(ticket.index);
        }
        release_arrivals();
        if (!exports.empty()) {
            auto removed = world_.level_unload_candidates(exports);
            if (auto* k = world_.kismet()) k->remove_level(removed);
            actor_collision_remove(world_, removed);
            world_.remove_level(removed);
        }
        throw;
    }
}

void Streaming::release_arrivals() {
    for (const auto& ticket : tickets_) {
        const auto pre = preloaded_.find(state_.levels()[ticket.index].name);
        if (pre == preloaded_.end()) continue;
        if (pre->second.package) pre->second.package->release_bytes();
        preloaded_.erase(pre);
    }
    tickets_.clear();
    cancelled_ = false;
}

bool Streaming::has_ticket(const StreamingState::Level* row) const {
    return row && std::any_of(tickets_.begin(), tickets_.end(), [&](const Ticket& ticket) {
        return &state_.levels()[ticket.index] == row;
    });
}

void Streaming::check_arrivals() const {
    for (const auto& ticket : tickets_) {
        const auto& row = state_.levels()[ticket.index];
        if (cancelled_ || !row.pending || !state_.wants_loaded(row.name) ||
            ticket.visible != state_.wants_visible(row.name))
            throw std::runtime_error("stale streaming request: " + row.name);
    }
}

size_t Streaming::stage_arrivals(const std::vector<StreamingState::Action>& actions, size_t first) {
    // Freeze the ordered load segment before calling the loader. Never move
    // a package across a destruction or visibility callback.
    arrival_revision_ = lk_.binding_revision();
    size_t end = first;
    while (end < actions.size() && actions[end].kind == StreamingState::ActionKind::kLoad) {
        const auto& action = actions[end++];
        const size_t index = action.index;
        tickets_.push_back({index, state_.wants_visible(state_.levels()[index].name), nullptr});
        state_.begin_action(action);
    }
    for (auto& ticket : tickets_) {
        const auto& row = state_.levels()[ticket.index];
        std::string why;
        ArrivalZone tables(ArrivalPhase::Link);
        if (loader_) ticket.package = load_package(row.package, &why);
        if (!ticket.package || compare_package_names(ticket.package->name(), row.package) != 0 ||
            (retention_ && !retention_->validate(*ticket.package, why)))
            throw std::runtime_error("streaming package " + row.package + ": " + why);
        if (deferred_) queue_.push(ticket.index, stream_load_frames(ticket.package->file_size()));
    }
    // A following show/drop must not overtake this segment.
    advance_arrivals(draining_ || end != actions.size());
    return end;
}

void Streaming::advance_arrivals(bool drain) {
    check_arrivals();
    // Keep unlinked packages private while tickets mature. Even the earliest
    // package cannot change a lookup in a gameplay tick during this wait.
    do { queue_.tick(); } while (drain && queue_.busy());
    if (!queue_.busy()) commit_arrivals();
}

void Streaming::commit_arrivals() {
    ArrivalZone zone(ArrivalPhase::Link);
    const size_t first = lk_.packages().size();
    const auto before = lk_.stats();
    const auto errors_before = lk_.errors().size();
    ArrivalHooks::Levels levels;
    for (auto& ticket : tickets_) {
        const auto& row = state_.levels()[ticket.index];
        auto& pre = preloaded_[row.name];
        levels.push_back(ticket.package->name());
        std::string why;
        // Register all new providers first. A retained table already owns
        // its original package slot and must never enter register_exports.
        if (lk_.package_detached(levels.back())) {
            for (const auto& package : lk_.packages())
                if (package->name() == levels.back()) pre.package = package.get();
            continue;
        }
        if (!register_exports(lk_, std::move(ticket.package), &pre.objects, &why))
            throw std::runtime_error(row.name + ": " + why);
        pre.package = lk_.packages().back().get();
    }
    auto revision = arrival_revision_;
    for (auto& ticket : tickets_) {
        if (!ticket.package) continue;
        const auto& row = state_.levels()[ticket.index];
        auto& pre = preloaded_.at(row.name);
        std::string why;
        if (!lk_.relink_detached_package(std::move(ticket.package), revision, &pre.objects, &why))
            throw std::runtime_error(row.name + ": " + why);
        revision = lk_.binding_revision();
    }
    stats_.transferred += int(tickets_.size());
    std::vector<bool> synthesized;
    for (size_t i = first; i < lk_.packages().size(); ++i)
        synthesized.push_back(bind_exports(lk_, i, true));
    for (size_t i = first; i < lk_.packages().size(); ++i)
        link_fields(lk_, i, synthesized[i - first]);
    if (lk_.stats().scripts_failed != before.scripts_failed || lk_.errors().size() != errors_before ||
        lk_.stats().fields_failed != before.fields_failed ||
        lk_.stats().imports_unresolved != before.imports_unresolved)
        throw std::runtime_error(lk_.errors().size() > errors_before ? lk_.errors()[errors_before]
                                                                   : "failed story batch link");
    ArrivalZone instances(ArrivalPhase::Instantiate);
    StreamInstancer inst(lk_, &stats_);
    for (const auto& ticket : tickets_) {
        const auto& row = state_.levels()[ticket.index];
        auto& pre = preloaded_.at(row.name);
        for (auto* object : pre.objects)
            if (object && object->kind == ObjKind::Object) inst.ensure(object, 0);
        world_.capture_level_actor_arrays(pre.objects, !retention_);
        if (retention_) retention_->stage(lk_, *pre.package);
        pre.navigation = compile_navigation(*pre.package);
        gather_actors(pre);
        if (!pre.level || stats_.tags_failed) throw std::runtime_error("invalid level " + row.name);
    }
    ArrivalZone publication(ArrivalPhase::Other);
    const int actors_before = stats_.actors_added;
    try {
        arrivals_.prepare(levels);
        check_arrivals();
        ScopedFlag commit(committing_);
        for (const auto& ticket : tickets_)
            if (!adopt_preloaded(ticket.index)) throw std::logic_error("duplicate story adoption");
        arrivals_.finish(levels);
        if (auto* k = world_.kismet()) {
            ArrivalZone registration(ArrivalPhase::Kismet);
            for (const auto& ticket : tickets_) {
                const auto& row = state_.levels()[ticket.index];
                k->add_level_package(row.package, preloaded_.at(row.name).objects);
            }
        }
    } catch (...) {
        stats_.actors_added = actors_before;
        arrivals_.discard(levels);
        throw;
    }
    publish_arrivals();
}

void Streaming::publish_arrivals() {
    for (const auto& ticket : tickets_) {
        state_.loaded(ticket.index, ticket.visible);
        write_flags(ticket.index);
        ++stats_.loaded;
    }
    // Notification is outside the transaction. Once the first observer
    // runs every row is committed, even if the observer itself throws.
    ScopedFlag notifying(committing_);
    for (const auto& ticket : tickets_)
        emit(frame_, ticket.index, true, ticket.visible);
    // tick's exception path releases the same tickets if a sink throws.
    release_arrivals();
}

void Streaming::update_streaming(int frame) {
    // A script flush ticks streaming again without advancing the world.
    const bool held = frame == frame_;
    frame_ = frame;
    if (model_) model_->step();
    if (package_worker_ && !files_.empty()) package_worker_->release_cancelled();
    if (mesh_worker_) mesh_worker_->release_cancelled();
    if (preparing() && (!sliced() || frame == 0 || draining_ || checkpoint_boot_ || !pending_assets_.empty()))
        discard_preparations("barrier");
    // Keep requests queued by a completion for the next streaming tick.
    if (slice_ && (frame == 0 || draining_ || checkpoint_boot_ || !pending_assets_.empty())) {
        if (slice_->phase <= Slice::Ready) cancel_slice();
        else while (slice_) publish_slice(slice_units_);
    }
    auto assets = std::move(pending_assets_);
    pending_assets_.clear();
    for (auto& pending : assets) pending.second(load_asset_package(pending.first));
    const auto activation_begin = std::chrono::steady_clock::now();
    const auto work_begin = activation_work_;
    if (!checkpoint_boot_) apply_volume_coverage();
    std::vector<StreamingState::Action> actions;
    if (group_startup_) check_arrivals();
    if (slice_ || group_startup_) {
        actions = state_.plan();
    } else if (!tickets_.empty() && !draining_) {
        advance_arrivals(!deferred_);
    } else {
        // A flush finishes the older transaction before inspecting demand
        // accumulated while it was waiting. Planning never publishes flags.
        if (!tickets_.empty()) advance_arrivals(true);
        actions = arrivals_.prepare ? state_.plan() : state_.update();
    }
    restrict_actions(actions);
    const bool slicing = sliced() && frame > 0 && !draining_ && !checkpoint_boot_;
    if (slicing) {
        note_requests(actions);
        open_slice(held, slice_ || std::any_of(actions.begin(), actions.end(), [](const auto& a) {
            return a.kind == StreamingState::ActionKind::kLoad;
        }));
        wanted_deadline_ = slice_deadline_;
        player_held_ = held_slice_us_ > slice_us_ && slice_us_ && film_holds_player();
        if (player_held_) wanted_deadline_ += held_slice_us_ - slice_us_;
        update_slice(actions, held);
        long_tick_ = player_held_ && expired(slice_deadline_);
    } else if (sliced()) visits_ = {};
    if (checkpoint_boot_) {
        auto rank = [&](const StreamingState::Action& a) {
            const auto& name = state_.levels()[a.index].package;
            return find_package_name(checkpoint_loaded_order_, name);
        };
        std::stable_sort(actions.begin(), actions.end(), [&](const auto& a, const auto& b) {
            return rank(a) < rank(b);
        });
    }
    // A sliced clear is one action without a script boundary. Keep its walk
    // through field_split only. Even with the same binding revision, a tick
    // after hide may have changed a reference on a class default.
    // Where the time of a departure goes besides its clear.
    uint64_t check_us = 0, clean_us = 0, act_us = 0, left_us = 0, lap = wall_us();
    const auto took = [&](uint64_t& us) {
        const auto now = wall_us();
        us += now - std::exchange(lap, now);
    };
    std::optional<Linker::SharedPreflight> clear;
    if (slicing && actions.size() == 1 && actions.front().kind == StreamingState::ActionKind::kUnload)
        clear.emplace(lk_);
    // Story plans have not published their visibility changes yet. Reject
    // the whole plan before hiding a sibling or cancelling any worker.
    if (arrivals_.prepare) {
        const Linker::SharedPreflight once(lk_);
        std::string why;
        for (const auto& action : actions) {
            if (action.kind != StreamingState::ActionKind::kUnload &&
                !(slicing && action.kind == StreamingState::ActionKind::kHide &&
                  !state_.wants_loaded(state_.levels()[action.index].name))) continue;
            std::optional<ArrivalBlock> check;
            if (slicing) check.emplace(departures_[action.index], "preflight", ArrivalPhase::Unload);
            if (!preflight_unload(state_.levels()[action.index].package, why)) {
                if (only_) throw std::runtime_error(why);
                note(why);
                settle_departures(false);
                return;
            }
        }
    }
    took(check_us);
    // Only defer collection for the configured hide/unload pairs. Never
    // carry dead references across a load, a show or a tick. A synchronous
    // Continue can request exactly the same unload-only batch at frame 0.
    const auto matches = [&](const auto& group) {
        size_t pos = 0;
        for (const auto& name : group) {
            // Cold Office_AfterCS lacks two of #1440's eight members.
            if (arrivals_.prepare && !level_loaded(name)) continue;
            if (pos + 2 > actions.size()) return false;
            const auto& hide = actions[pos++];
            const auto& drop = actions[pos++];
            if (hide.kind != StreamingState::ActionKind::kHide ||
                drop.kind != StreamingState::ActionKind::kUnload || hide.index != drop.index ||
                compare_package_names(state_.levels()[drop.index].package, name) != 0) return false;
        }
        return pos == actions.size();
    };
    const bool grouped = !slicing && !actions.empty() && !checkpoint_boot_ && !deferred_ &&
        std::any_of(unload_groups_.begin(), unload_groups_.end(), matches);
    // The actions of a level that leaves end their policemen first. That runs
    // script, so it comes before the first object of the plan leaves.
    if (Kismet* k = world_.kismet())
        for (const auto& a : actions) {
            if (a.kind != StreamingState::ActionKind::kHide) continue;
            std::optional<ArrivalBlock> block;
            if (slicing) block.emplace(departures_[a.index], "clean up", ArrivalPhase::Unload);
            const auto it = objects_.find(state_.levels()[a.index].name);
            if (it != objects_.end()) k->clean_up_level(it->second.level);
        }
    took(clean_us);
    Collection batch;
    for (size_t pos = 0; pos < actions.size(); ++pos) {
        const auto& a = actions[pos];
        if (a.kind == StreamingState::ActionKind::kLoad) {
            settle_departures(false);
            if (arrivals_.prepare) {
                pos = stage_arrivals(actions, pos) - 1;
                continue;
            }
            if (!deferred_) {
                load_level(a.index);
                continue;
            }
            const StreamingState::Level& l = state_.levels()[a.index];
            if (!preloaded_.count(l.name) && !preload_level(a.index)) continue;
            uint64_t bytes = 0;
            auto it = preloaded_.find(l.name);
            if (it != preloaded_.end() && !it->second.objects.empty()) {
                if (Object* o = it->second.objects.front(); o && o->package)
                    bytes = o->package->file_size();
            }
            queue_.push(a.index, stream_load_frames(bytes));
        } else if (a.kind == StreamingState::ActionKind::kUnload) {
            if (slicing) {
                if (!clear_member(a.index, slice_us_ != 0)) return;
            }
            else unload_level(a.index, grouped ? &batch : nullptr);
            level_left_ |= !state_.is_loaded(state_.levels()[a.index].name);
        } else {
            if (arrivals_.prepare) state_.begin_action(a);
            const bool show = a.kind == StreamingState::ActionKind::kShow;
            std::optional<ArrivalBlock> hide;
            if (slicing && !show) hide.emplace(departures_[a.index], "hide", ArrivalPhase::Unload);
            if (show) departures_.erase(a.index);
            if (show && world_.kismet()) world_.kismet()->level_shown(objects_[state_.levels()[a.index].name].level);
            apply_visibility(a.index, show);
        }
    }
    clear.reset();
    if (slicing && !actions.empty() && actions.front().kind != StreamingState::ActionKind::kUnload)
        visits_.consume();
    if (!batch.packages.empty()) collect(batch);
    took(act_us);
    settle_departures(slicing);
    took(left_us);
    if (slicing) {
        if (auto* k = world_.kismet()) k->prepare_music_banks(1024);
        if (!detach_) prepare_ahead();
    }
    if (slicing && long_tick_) package_diagnostics_.push_back(format(
        "stream held f%d us=%llu", frame_, (unsigned long long)(clock() + slice_us_ - slice_deadline_)));
    if (!actions.empty()) package_diagnostics_.push_back(format(
        "stream actions f%d count=%u grouped=%d check_us=%llu clean_us=%llu act_us=%llu left_us=%llu total_us=%llu",
        frame_, unsigned(actions.size()), int(grouped), (unsigned long long)check_us, (unsigned long long)clean_us,
        (unsigned long long)act_us, (unsigned long long)left_us, (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - activation_begin).count()));
    if (deferred_ && !arrivals_.prepare) {
        const size_t done = queue_.tick();
        if (done != StreamingQueue::kNone) finish_load(done);
    }
    publish_requests();
    if (package_worker_ && files_.empty()) activation_us_.push_back({frame, uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - activation_begin).count()), activation_work_ != work_begin});
}

void Streaming::publish_requests() {
    // Replay in call order only after all frozen segments have run.
    for (const auto& request : callback_requests_) {
        if (request.load) apply_request(request.name, request.visible, request.count);
        else state_.release_request(request.name);
    }
    callback_requests_.clear();
    for (size_t i = 0; i < state_.size(); ++i) write_flags(i);
}

void Streaming::write_flags(size_t index) {
    const StreamingState::Level& l = state_.levels()[index];
    auto it = objects_.find(l.name);
    if (it == objects_.end() || !it->second.streaming) return;
    Object* o = it->second.streaming;
    // Already bound by initialize(): avoid seven name/property lookups per
    // descriptor per tick. The values remain live and are always rewritten.
    auto flag = [&](Property* p, bool value) {
        if (o->props && p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, value);
    };
    flag(refs_.should_load, l.kismet_load || l.volume_load);
    flag(refs_.should_visible, l.kismet_visible || l.volume_visible);
    flag(refs_.is_visible, l.visible);
    flag(refs_.load_pending, l.pending);
    flag(refs_.unload_pending, false);
    flag(refs_.requested_unload, false);
    if (o->props && refs_.loaded_level && refs_.loaded_level->pk == PropKind::Object)
        store_reference(o, refs_.loaded_level->offset, it->second.level);
}

void Streaming::apply_visibility(size_t index, bool visible) {
    const StreamingState::Level& l = state_.levels()[index];
    auto it = objects_.find(l.name);
    if (it != objects_.end() && it->second.streaming) {
        set_bool(it->second.streaming, "bIsVisible", visible);
        write_flags(index);
    }
    emit(frame_, index, true, visible);
}

bool Streaming::preload_level(size_t index) {
    ActivationScope phases;
    const StreamingState::Level l = state_.levels()[index];
    auto have = preloaded_.find(l.name);
    if (have != preloaded_.end()) return true;
    std::string err;
    if (!loader_) {
        state_.failed(index);
        ++stats_.failed;
        note("streaming: no package loader for " + l.package);
        emit(frame_, index, false, false);
        return false;
    }
    // Start immutable collision I/O before the owner opens/links the package.
    if(auto* forest=level_collision_world();forest && forest->async_loader)
        forest->async_loader->prefetch(l.package, true);
    const auto owner_io = io_counters();
    const uint64_t load_begin=wall_us();
    std::unique_ptr<Package> pkg = load_package(l.package, &err);
    const uint64_t load_end=wall_us();
    if (!pkg || (retention_ && !retention_->validate(*pkg, err))) {
        state_.failed(index);
        ++stats_.failed;
        note("streaming: " + l.package + ": " + err);
        emit(frame_, index, false, false);
        return false;
    }
    std::vector<Object*> objects;
    std::string link_err;
    Package* pkg_ptr = pkg.get();
    if (!lk_.link_package(std::move(pkg), &objects, &link_err)) {
        state_.failed(index);
        ++stats_.failed;
        note("streaming: link " + l.package + ": " + link_err);
        emit(frame_, index, false, false);
        return false;
    }
    const uint64_t link_end=wall_us();
    StreamInstancer inst(lk_, &stats_);
    for (Object* o : objects)
        if (o && o->kind == ObjKind::Object) inst.ensure(o, 0);
    const uint64_t instance_end=wall_us();
    if (!add_level_collision(lk_, l.package, &err)) {
        const std::string failure = "streaming collision " + l.package + ": " + err;
        if (auto* forest = level_collision_world(); bundle_config().enabled || (forest && (forest->format == 3 || forest->async_loader)))
            throw std::runtime_error(failure);
        note(failure);
    }
    if(auto* forest=level_collision_world();forest && forest->async_loader) {
        char timing[512];std::snprintf(timing,sizeof timing,
            "async owner %s package %.3f ms link %.3f ms instantiate %.3f ms collision/barrier %.3f ms",
            l.package.c_str(),double(load_end-load_begin)/1000.,double(link_end-load_end)/1000.,
            double(instance_end-link_end)/1000.,double(wall_us()-instance_end)/1000.);
        if (package_worker_) {
            package_diagnostics_.push_back(timing);
            const auto io = io_delta(owner_io);
            package_diagnostics_.push_back(format(
                "async owner counters f%d %s objects=%u card_bytes=%llu reads=%llu served_bytes=%llu",
                frame_, l.package.c_str(), static_cast<unsigned>(objects.size()), (unsigned long long)io.disk_bytes,
                (unsigned long long)io.reads, (unsigned long long)io.served_bytes));
        }
        note(timing);
    }
    package_diagnostics_.push_back(format(
        "activation phases f%d %s package_open_wait_us=%llu link_import_us=%llu instantiate_us=%llu defaults_copy_us=%llu postload_dispatch_us=0 collision_adopt_us=%llu collision_wait_us=%llu owner_body_read_us=%llu default_resets=%llu",
        frame_, l.package.c_str(), (unsigned long long)(load_end-load_begin),
        (unsigned long long)(link_end-load_end),
        (unsigned long long)(instance_end-link_end-phases.value.defaults),
        (unsigned long long)phases.value.defaults,
        (unsigned long long)phases.value.collision_adopt, (unsigned long long)phases.value.collision_wait,
        (unsigned long long)io_delta(owner_io).read_us,
        (unsigned long long)phases.value.default_resets));
    world_.capture_level_actor_arrays(objects, !retention_);
    if (release_packages_ || release_after_load_) world_.capture_volume_model_bounds(objects);
    // Socket tables read the bind pose from the package, before the cooked
    // animation bytes are retained (a read would consume them).
    if (release_packages_ && pkg_ptr)
        if (auto* life = world_.particle_life(); life && life->visuals_enabled())
            animtree_preload_particle_sockets(lk_,objects);
    if (retention_) retention_->stage(lk_, *pkg_ptr);
    else if (release_after_load_) animtree_retain_level_assets(lk_, objects, {}, l.package);
    Preload pre;
    pre.package = pkg_ptr;
    // Deferred startup can close the package before the actor adoption frame.
    pre.navigation = compile_navigation(*pkg_ptr);
    if (release_packages_ && pkg_ptr) {
        pkg_ptr->release_bodies();
    }
    pre.objects = std::move(objects);
    gather_actors(pre);
    preloaded_[l.name] = std::move(pre);
    return true;
}

void Streaming::gather_actors(Preload& pre) {
    for (Object* o : pre.objects) {
        if (!o) continue;
        if (!pre.level && o->cls && o->cls->path() == "Engine.Level") pre.level = o;
        if (o->kind != ObjKind::Object || !o->props || !o->cls) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        if (world_.actor_class() && o->is_a(world_.actor_class())) {
            pre.actors.push_back(o);
            if (!pre.level && o->outer && o->outer->cls && o->outer->cls->path() == "Engine.Level")
                pre.level = o->outer;
        }
    }
}

bool Streaming::adopt_preloaded(size_t index) {
    ArrivalZone zone(ArrivalPhase::Instantiate);
    ActivationScope phases;
    const StreamingState::Level l = state_.levels()[index];
    auto it = preloaded_.find(l.name);
    if (it == preloaded_.end() || it->second.adopted) return false;
    Preload& pre = it->second;
    ++activation_work_;
    const auto adoption_begin = wall_us();
    if (pre.navigation) navigation_.emplace(l.package, std::move(pre.navigation));
    // Manifest mode must not mask a missing row during BeginPlay.
    if (!committing_ && retention_ && release_after_load_ && pre.package) pre.package->release_bytes();
    // BeginPlay can throw partway through adoption. Mark the row for
    // rollback before entering the world, independently of the scope guard.
    if (committing_) pre.adopted = true;
    const size_t added = world_.adopt_streamed_level(pre.level, pre.actors);
    const auto actors_end = wall_us();
    stats_.actors_added += int(added);
    if (!committing_ && world_.kismet()) world_.kismet()->add_level_package(l.package, pre.objects);
    package_diagnostics_.push_back(format(
        "activation commit f%d %s actor_adopt_us=%llu beginplay_us=%llu kismet_register_loaded_us=%llu",
        frame_, l.package.c_str(), (unsigned long long)(actors_end-adoption_begin-phases.value.callbacks),
        (unsigned long long)phases.value.callbacks, (unsigned long long)(wall_us()-actors_end)));
    if (package_worker_) package_diagnostics_.push_back(format("async activation commit %s actors/BeginPlay/Kismet %.3f ms", l.package.c_str(), double(wall_us()-adoption_begin)/1000.));
    objects_[l.name].level = pre.level;
    pre.adopted = true;
    if (committing_) return true;
    state_.loaded(index);
    ++stats_.loaded;
    return true;
}

void Streaming::finish_load(size_t index) {
    if (!adopt_preloaded(index)) return;
    const StreamingState::Level& l = state_.levels()[index];
    state_.sync_visibility(index);
    write_flags(index);
    emit(frame_, index, true, state_.is_visible(l.name));
    if (!retention_ && release_after_load_) {
        auto it = preloaded_.find(l.name);
        if (it != preloaded_.end() && it->second.package)
            it->second.package->release_bytes();
    }
}

void Streaming::load_level(size_t index) {
    ActivationScope phases;
    const StreamingState::Level l = state_.levels()[index];
    std::string err;
    if (!loader_) {
        state_.failed(index);
        note("streaming: no package loader for " + l.package);
        return;
    }
    // Start immutable collision I/O before the owner opens/links the package.
    if(auto* forest=level_collision_world();forest && forest->async_loader)
        forest->async_loader->prefetch(l.package, true);
    const auto owner_io = io_counters();
    const uint64_t load_begin=wall_us();
    std::unique_ptr<Package> pkg = load_package(l.package, &err);
    const uint64_t load_end=wall_us();
    if (!pkg || (retention_ && !retention_->validate(*pkg, err))) {
        state_.failed(index);
        ++stats_.failed;
        note("streaming: " + l.package + ": " + err);
        emit(frame_, index, false, false);
        return;
    }
    std::vector<Object*> objects;
    std::string link_err;
    Package* pkg_ptr = pkg.get();
    if (!lk_.link_package(std::move(pkg), &objects, &link_err)) {
        state_.failed(index);
        ++stats_.failed;
        note("streaming: link " + l.package + ": " + link_err);
        emit(frame_, index, false, false);
        return;
    }
    const uint64_t link_end=wall_us();
    StreamInstancer inst(lk_, &stats_);
    for (Object* o : objects)
        if (o && o->kind == ObjKind::Object) inst.ensure(o, 0);
    const uint64_t instance_end=wall_us();
    const auto instance_io = io_delta(owner_io);
    if (!add_level_collision(lk_, l.package, &err)) {
        const std::string failure = "streaming collision " + l.package + ": " + err;
        if (auto* forest = level_collision_world(); bundle_config().enabled || (forest && (forest->format == 3 || forest->async_loader)))
            throw std::runtime_error(failure);
        note(failure);
    }
    if(auto* forest=level_collision_world();forest && forest->async_loader) {
        char timing[512];std::snprintf(timing,sizeof timing,
            "async owner %s package %.3f ms link %.3f ms instantiate %.3f ms collision/barrier %.3f ms",
            l.package.c_str(),double(load_end-load_begin)/1000.,double(link_end-load_end)/1000.,
            double(instance_end-link_end)/1000.,double(wall_us()-instance_end)/1000.);
        if (package_worker_) {
            package_diagnostics_.push_back(timing);
            const auto io = io_delta(owner_io);
            package_diagnostics_.push_back(format(
                "async owner counters f%d %s objects=%u card_bytes=%llu reads=%llu served_bytes=%llu",
                frame_, l.package.c_str(), static_cast<unsigned>(objects.size()), (unsigned long long)io.disk_bytes,
                (unsigned long long)io.reads, (unsigned long long)io.served_bytes));
        }
        note(timing);
    }
    const auto collision_end = wall_us();
    // Capture actor ordinals before dropping per-export prefixes; collision
    // remains the only byte reader after this point.
    package_diagnostics_.push_back(format(
        "activation phases f%d %s package_open_wait_us=%llu link_import_us=%llu instantiate_us=%llu defaults_copy_us=%llu postload_dispatch_us=0 collision_adopt_us=%llu collision_wait_us=%llu owner_body_read_us=%llu default_resets=%llu",
        frame_, l.package.c_str(), (unsigned long long)(load_end-load_begin),
        (unsigned long long)(link_end-load_end),
        (unsigned long long)(instance_end-link_end-phases.value.defaults),
        (unsigned long long)phases.value.defaults,
        (unsigned long long)phases.value.collision_adopt, (unsigned long long)phases.value.collision_wait,
        (unsigned long long)io_delta(owner_io).read_us,
        (unsigned long long)phases.value.default_resets));
    world_.capture_level_actor_arrays(objects, !retention_);
    if (release_packages_ || release_after_load_) world_.capture_volume_model_bounds(objects);
    // Socket tables read the bind pose from the package, before the cooked
    // animation bytes are retained (a read would consume them).
    if (release_packages_ && pkg_ptr)
        if (auto* life = world_.particle_life(); life && life->visuals_enabled())
            animtree_preload_particle_sockets(lk_,objects);
    const auto retain_begin = wall_us();
    const auto retain_io_begin = io_counters();
    if (retention_) retention_->stage(lk_, *pkg_ptr);
    else if (release_after_load_) animtree_retain_level_assets(lk_, objects, {}, l.package);
    const auto retain_end = wall_us();
    const auto retain_io = io_delta(retain_io_begin);
    auto navigation = compile_navigation(*pkg_ptr);
    const auto nav_end = wall_us();
    if (release_packages_ && pkg_ptr) {
        pkg_ptr->release_bodies();
    }

    std::vector<Object*> actors;
    Object* level = nullptr;
    for (Object* o : objects) {
        if (!o) continue;
        if (!level && o->cls && o->cls->path() == "Engine.Level") level = o;
        if (o->kind != ObjKind::Object || !o->props || !o->cls) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        if (world_.actor_class() && o->is_a(world_.actor_class())) {
            actors.push_back(o);
            if (!level && o->outer && o->outer->cls && o->outer->cls->path() == "Engine.Level")
                level = o->outer;
        }
    }
    const auto adoption_begin = wall_us();
    if (navigation) navigation_.emplace(l.package, std::move(navigation));
    // Navigation, collision, actor ordinals and selected exports are ready.
    // Close before callbacks so an unselected native payload fails closed.
    if (retention_ && release_after_load_) pkg_ptr->release_bytes();
    const size_t added = world_.adopt_streamed_level(level, actors);
    const auto actors_end = wall_us();
    stats_.actors_added += int(added);
    if (Kismet* k = world_.kismet()) k->add_level_package(l.package, objects);
    package_diagnostics_.push_back(format(
        "activation commit f%d %s actor_adopt_us=%llu beginplay_us=%llu kismet_register_loaded_us=%llu",
        frame_, l.package.c_str(), (unsigned long long)(actors_end-adoption_begin-phases.value.callbacks),
        (unsigned long long)phases.value.callbacks, (unsigned long long)(wall_us()-actors_end)));
    package_diagnostics_.push_back(format(
        "activation detail f%d %s total_us=%llu collision_total_us=%llu actor_capture_us=%llu retention_us=%llu navigation_us=%llu release_gather_us=%llu pre_collision_card_bytes=%llu pre_collision_reads=%llu retention_card_bytes=%llu retention_reads=%llu retention_read_us=%llu",
        frame_, l.package.c_str(), static_cast<unsigned long long>(wall_us()-load_begin),
        static_cast<unsigned long long>(collision_end-instance_end), static_cast<unsigned long long>(retain_begin-collision_end),
        static_cast<unsigned long long>(retain_end-retain_begin), static_cast<unsigned long long>(nav_end-retain_end),
        static_cast<unsigned long long>(adoption_begin-nav_end), static_cast<unsigned long long>(instance_io.disk_bytes),
        static_cast<unsigned long long>(instance_io.reads), static_cast<unsigned long long>(retain_io.disk_bytes),
        static_cast<unsigned long long>(retain_io.reads), static_cast<unsigned long long>(retain_io.read_us)));
    if (package_worker_) package_diagnostics_.push_back(format("async activation commit %s actors/BeginPlay/Kismet %.3f ms", l.package.c_str(), double(wall_us()-adoption_begin)/1000.));
    // The streamed package stays resident: the scenario builds the collision
    // world from the loaded levels after the starting volumes are primed, and
    // that build reads their cooked native tails (docs/STREAMING.md).

    objects_[l.name].level = level;
    state_.loaded(index);
    ++stats_.loaded;
    write_flags(index);
    const auto publish = wall_us();
    emit(frame_, index, true, state_.is_visible(l.name));
    package_diagnostics_.push_back(format("activation publish f%d %s sink_us=%llu including_sink_us=%llu",
        frame_, l.package.c_str(), (unsigned long long)(wall_us() - publish),
        (unsigned long long)(wall_us() - load_begin)));
    // The collision world is already built when a later level joins; its
    // bodies are not needed after adoption, so a release-enabled run frees
    // them here instead of holding the sublevel resident for the whole run.
    if (!retention_ && release_after_load_) pkg_ptr->release_bytes();
}

void Streaming::release_package_bytes() {
    release_after_load_ = true;
    world_.capture_volume_model_bounds(lk_.objects());
    for (const auto& p : lk_.packages())
        if (p) p->release_bytes();
}

void Streaming::emit(int frame, size_t index, bool loaded, bool visible) {
    const StreamingState::Level& l = state_.levels()[index];
    if (loaded) {
        auto it = objects_.find(l.name);
        if (it != objects_.end()) world_.set_streamed_level_visible(it->second.level, visible);
    }
    StreamingEvent ev;
    ev.frame = frame;
    ev.level = l.name;
    ev.package = l.package;
    ev.loaded = loaded;
    ev.visible = visible;
    ev.actors = world_.actors().size();
    ++stats_.events;
    log_.push_back(format("stream f%d %s loaded %d visible %d actors %llu", frame, l.name.c_str(),
                          loaded ? 1 : 0, visible ? 1 : 0,
                          static_cast<unsigned long long>(ev.actors)));
    if (sink_) sink_(ev);
}

void Streaming::note(const std::string& text) {
    if (log_.size() < 200) log_.push_back(text);
    vm_.log().push_back(text);
}

bool Streaming::request(const std::string& name, bool visible, bool count) {
    if (updating_ && (committing_ || !has_ticket(state_.find(name)))) {
        if (!has_level(name)) return false;
        callback_requests_.push_back({name, true, visible, count});
        return true;
    }
    return apply_request(name, visible, count);
}

bool Streaming::apply_request(const std::string& name, bool visible, bool count) {
    if (present_ && !present_(name)) return false;
    if (arrivals_.prepare) {
        const auto* row = state_.find(name);
        if (row && (row->kismet_load || row->loaded || row->pending))
            return state_.request(name, visible);
    }
    if (count) ++stats_.requests;
    if (!state_.request(name, visible)) return false;
    const auto& package = state_.find(name)->package;
    if (package_worker_ && files_.empty()) package_worker_->prefetch(package);
    if (auto* forest = level_collision_world(); forest && forest->async_loader)
        forest->async_loader->prefetch(package);
    return true;
}
bool Streaming::release_request(const std::string& name) {
    if (updating_ || !tickets_.empty()) {
        const auto* row = state_.find(name);
        if (!row) return false;
        const bool active = has_ticket(row);
        if (updating_ && (committing_ || !active)) {
            callback_requests_.push_back({name, false, false, false});
            return true;
        }
        if (active && !row->volume_load) cancelled_ = true;
    }
    return state_.release_request(name);
}
bool Streaming::level_loaded(const std::string& name) const { return state_.is_loaded(name); }
bool Streaming::level_visible(const std::string& name) const { return state_.is_visible(name); }

Streaming::VisibilityRow Streaming::visibility_row(const std::string& name) const {
    // A linked UPK may not yet be a level in this world (preload), and a
    // resident LevelStreaming record can outlive that association.
    Object* map = lk_.find(name + ".TheWorld", "Engine.World");
    if (!map || !map->is_a(lk_.find_class("Engine.World"))) return VisibilityRow::PackageOrWorldAbsent;
    Object* level = lk_.find(name + ".TheWorld.PersistentLevel", "Engine.Level");
    if (!world_.level_associated(level)) return VisibilityRow::NotAssociated;
    const auto* row = state_.find(name);
    if (row && (!row->visible || row->pending)) return VisibilityRow::IntegrationPending;
    return VisibilityRow::Ready;
}
bool Streaming::all_loaded(const std::vector<std::string>& names) const {
    return state_.all_loaded(names);
}
bool Streaming::all_visible(const std::vector<std::string>& names) const {
    return state_.all_visible(names);
}
bool Streaming::any_failed(const std::vector<std::string>& names) const {
    return state_.any_failed(names);
}
bool Streaming::has_level(const std::string& name) const { return state_.find(name) != nullptr; }

void Streaming::refresh_read_stats() {
    uint64_t files = 0, read = 0, exports = 0;
    for (const auto& p : lk_.packages()) {
        if (!p || startup_packages_.count(p->name())) continue;
        files += p->file_size();
        read += p->file_bytes_read();
        exports += p->export_bytes_read();
    }
    stats_.file_bytes = files;
    stats_.bytes_read = read;
    stats_.export_bytes = exports;
}

std::string describe(const ArrivalTiming& timing) {
    using Phase = ArrivalPhase;
    auto us = [&](Phase phase) { return static_cast<unsigned long long>(timing[phase]); };
    return format(
        "read_us=%llu decompress_us=%llu link_us=%llu instantiate_us=%llu collision_us=%llu beginplay_us=%llu "
        "kismet_us=%llu unload_us=%llu detach_us=%llu gc_us=%llu other_us=%llu total_us=%llu",
        us(Phase::Read), us(Phase::Decompress), us(Phase::Link), us(Phase::Instantiate),
        us(Phase::Collision), us(Phase::BeginPlay), us(Phase::Kismet), us(Phase::Unload), us(Phase::Detach),
        us(Phase::GC), static_cast<unsigned long long>(timing.other()),
        static_cast<unsigned long long>(timing.total()));
}

void Streaming::record_arrival(int frame, const ArrivalTiming& timing) {
    package_diagnostics_.push_back(format("arrival owner f%d ", frame) + describe(timing));
}

std::vector<std::string> Streaming::activation_report() const {
    std::vector<std::string> lines = package_diagnostics_;
    if (package_worker_ && !activation_us_.empty()) {
        lines = package_diagnostics_;
        std::vector<uint64_t> sorted, active;
        for (const auto& sample : activation_us_) {
            sorted.push_back(sample.us); if(sample.work) active.push_back(sample.us);
        }
        auto distribution = [&](std::vector<uint64_t>& samples, const char* kind) {
            if(samples.empty()) return;
            std::sort(samples.begin(), samples.end());
            lines.push_back(format("async activation %s ticks %llu p99 %.3f ms max %.3f ms budget 2.000 ms (includes barriers)",
                kind, (unsigned long long)samples.size(), double(samples[(samples.size()*99+99)/100-1])/1000., double(samples.back())/1000.));
        };
        distribution(sorted, "all"); distribution(active, "work");
        for (const auto& sample : activation_us_)
            lines.push_back(format("async activation sample frame %d %llu us work %d", sample.frame,
                (unsigned long long)sample.us, sample.work ? 1 : 0));
    }
    return lines;
}

void Streaming::print_summary() const {
    for (const auto& line : activation_report()) std::printf("%s\n", line.c_str());
    std::printf("streaming: %d levels (%d initial), %d loaded, %d failed; %d requests, %d actors "
                "added, %llu B read\n",
                stats_.levels, stats_.initial, stats_.loaded, stats_.failed, stats_.requests,
                stats_.actors_added, static_cast<unsigned long long>(stats_.bytes_read));
}

// ---------------------------------------------------------------------------
// Natives the streamed sublevels' components call during BeginPlay.
// The startup packages never reach these classes; their C++ bodies are not
// simulated (no renderer, skeleton or terrain), so each consumes its
// parameters and logs once. This is the same policy as the other component
// natives in docs/KNOWN_DIVERGENCES.md.
// ---------------------------------------------------------------------------
namespace {
void n_ComponentNoop(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (vm.world) {
        std::string text = "stream component native on " +
                           (self && self->cls ? self->cls->path() : std::string("?")) +
                           " is not simulated";
        vm.world->note_once(text);
    }
}
void n_SetSkeletalMesh(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* mesh = vm.get_object(f);
    vm.get_bool(f);  // bKeepSpaceBases
    vm.get_bool(f);  // InbAlwaysUseInstanceWeights
    vm.finish(f);
    if (self && self->props && self->cls) {
        for (const char* n : {"SkeletalMesh", "RefPoseSkelMesh"}) {
            Property* p = self->cls->find_prop(names().make(n));
            if (p && p->pk == PropKind::Object)
                store_reference(self, p->offset, mesh);
        }
    }
    if (vm.world)
        vm.world->note_once("stream component native: SkeletalMeshComponent.SetSkeletalMesh stores "
                            "the mesh only; nothing renders");
}
void n_SetRefSkelMesh(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* mesh = vm.get_object(f);
    vm.finish(f);
    if (self && self->props && self->cls) {
        Property* p = self->cls->find_prop(names().make("RefPoseSkelMesh"));
        if (p && p->pk == PropKind::Object)
            store_reference(self, p->offset, mesh);
    }
    if (r) put_bool(r, true);
}
void n_SetClothFrozen(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool frozen = vm.get_bool(f);
    vm.finish(f);
    if (self && self->props && self->cls) {
        Property* p = self->cls->find_prop(names().make("bClothFrozen"));
        if (p && p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, frozen);
    }
}
void n_GetFaceFXSkelMeshComp(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* comp = nullptr;
    if (self && self->props && self->cls) {
        Property* p = self->cls->find_prop(names().make("SkeletalMeshComponent"));
        if (p && p->pk == PropKind::Component) std::memcpy(&comp, self->props + p->offset, sizeof comp);
    }
    vm.finish(f);
    if (r) put_object(r, comp);
}
}  // namespace

// ---------------------------------------------------------------------------
// Host hooks
// ---------------------------------------------------------------------------
std::unique_ptr<Streaming> register_streaming(Vm& vm, World& world, Streaming::Loader loader,
                                              bool release_packages) {
    auto owner = std::make_unique<Streaming>(vm.linker(), vm, world);
    g_streaming = owner.get();
    owner->set_loader(std::move(loader));
    owner->set_release_packages(release_packages);
    struct E { const char* path; NativeFn fn; };
    static const E table[] = {
        {"Engine.SkeletalMeshComponent.SaveAnimSets", n_ComponentNoop},
        {"Engine.Terrain.CalcLayerBounds", n_ComponentNoop},
        {"AliceGame.ContextActor.TransformParticleOffset", n_ComponentNoop},
        {"Engine.AudioComponent.Stop", n_ComponentNoop},
        {"Engine.SkeletalMeshComponent.SetSkeletalMesh", n_SetSkeletalMesh},
        {"Engine.SkeletalMeshComponent.SetRefSkelMesh", n_SetRefSkelMesh},
        {"Engine.SkeletalMeshComponent.SetClothFrozen", n_SetClothFrozen},
        {"Engine.SkeletalMeshActor.GetFaceFXSkelMeshComp", n_GetFaceFXSkelMeshComp},
        {"Engine.SkeletalMeshActor.UpdateAnimSetList", n_ComponentNoop},
        {"AliceGame.ContextActor.UpdateAnimSetList", n_ComponentNoop},
    };
    for (const E& e : table) {
        vm.register_native(e.path, e.fn);
        // A native declared without a native index is overridden per class
        // (AliceGame.SkeletalMeshActorMAT_HeadBody.GetFaceFXSkelMeshComp);
        // register every function of that name, not only the base path.
        const std::string path = e.path;
        const std::string func = path.substr(path.rfind('.') + 1);
        for (Object* o : vm.linker().objects()) {
            if (!o || o->kind != ObjKind::Function) continue;
            auto* fn = static_cast<Function*>(o);
            if (!(fn->func_flags & FUNC_Native) || fn->inative != 0) continue;
            if (names().str(fn->name) != func) continue;
            vm.register_native(o->path(), e.fn);
        }
    }
    return owner;
}

Streaming* streaming_instance() { return g_streaming; }
void streaming_level_start() {
    if (g_streaming) g_streaming->level_start();
}
void streaming_tick(int frame) {
    if (g_streaming) g_streaming->tick(frame);
}
void streaming_print_summary() {
    if (g_streaming) g_streaming->print_summary();
}


void StreamingState::unloaded(size_t index) {
    if (index >= levels_.size()) return;
    auto& l = levels_[index];
    l.loaded = l.visible = l.pending = l.failed = false;
}

void StreamingQueue::cancel(size_t index) {
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
        [&](const Job& job) { return job.index == index; }), jobs_.end());
    if (active_ == index) { active_ = kNone; frames_left_ = 0; }
}

void Streaming::collect(Collection& batch, DepartureTimes* times) {
    ArrivalZone zone(ArrivalPhase::GC);
    const auto begin = wall_us();
    auto removed = vm_.unload_objects(std::move(batch.objects));
    batch.objects.clear();
    const auto link_begin = wall_us();
    lk_.collect_unloaded_packages(batch.packages, removed);
    const auto end = wall_us();
    package_diagnostics_.push_back(format(
        "unload GC f%d packages=%u removed=%u vm_us=%llu linker_us=%llu total_us=%llu",
        frame_, unsigned(batch.packages.size()), unsigned(removed.size()),
        (unsigned long long)(link_begin - begin), (unsigned long long)(end - link_begin),
        (unsigned long long)(end - begin)));
    if (!times) return;
    times->objects = removed.size();
    times->vm = link_begin - begin;
    times->linker = end - link_begin;
}

bool Streaming::preflight_unload(const std::string& package, std::string& error) const {
    ArrivalZone zone(ArrivalPhase::Unload);
    if (!arrivals_.prepare) return true;
    for (size_t i = 0; i < lk_.packages().size(); ++i) {
        const auto& name = lk_.packages()[i]->name();
        if (compare_package_names(name, package) != 0) continue;
        std::string why;
        if (lk_.package_has_fields(i)) {
            if (!vm_.at_unload_safe_point()) why = "VM busy";
            else if (lk_.can_detach(name, &why)) return true;
        } else if (lk_.package_has_metadata_dependency(i)) {
            why = "required by retained metadata";
        } else return true;
        error = "Cannot unload " + name + ": " + why;
        return false;
    }
    error = "Cannot unload unlinked package " + package;
    return false;
}

void Streaming::publish_unload(size_t index) {
    auto ticket = resident_.find(index);
    if (ticket != resident_.end()) {
        gate_->release(ticket->second);
        resident_.erase(ticket);
    }
    const auto& l = state_.levels()[index];
    state_.unloaded(index);
    startup_levels_.erase(std::remove_if(startup_levels_.begin(), startup_levels_.end(),
        [&](const auto& name) { return compare_package_names(name, l.package) == 0; }), startup_levels_.end());
    write_flags(index);
    emit(frame_, index, false, false);
}

void Streaming::settle_departures(bool sliced) {
    if (!level_left_) return;
    // Hidden levels are cleared one per tick. The original collects once,
    // after the last one.
    if (sliced)
        for (const auto& l : state_.levels())
            if (l.loaded && !l.visible && !state_.wants_loaded(l.name)) return;
    level_left_ = false;
    if (unloaded_) unloaded_();
}

bool Streaming::clear_member(size_t index, bool incremental) {
    const auto& name = state_.levels()[index].package;
    if (incremental || detach_) {
        auto& profile = departures_[index];
        ArrivalBlock check(profile, "dependencies", ArrivalPhase::Detach);
        const auto began = activation_clock();
        const auto deadline = !incremental || model_ ? 0 :
            detach_ ? began + (room_end_ ? kFullSlice : std::min(slice_us_, kFullSlice)) : slice_deadline_;
        if (!detach_) {
            for (size_t i = 0; i < lk_.packages().size(); ++i) {
                if (!lk_.package_has_fields(i) || compare_package_names(lk_.packages()[i]->name(), name)) continue;
                detach_ = std::make_unique<Linker::DetachPlan>();
                detaching_ = index;
                std::string why;
                if (!lk_.field_split(i, detach_->split, &detach_->dependencies, &why)) throw std::runtime_error(why);
                break;
            }
        }
        if (detach_) {
            auto& scan = detach_->dependencies;
            const bool more = !scan.step(lk_, incremental ? slice_units_ : SIZE_MAX, deadline);
            ++detach_->steps;
            detach_->peak_us = std::max(detach_->peak_us, activation_clock() - began);
            if (more) return false;
            package_diagnostics_.push_back(format(
                "stream dependencies f%d %s visited=%u slices=%u peak_us=%llu", frame_, name.c_str(),
                unsigned(scan.visited), unsigned(detach_->steps), (unsigned long long)detach_->peak_us));
        }
    }
    // One logical clear must finish before the next observer. The slots
    // return in this call too; the memory follows in Linker::reclaim.
    auto& entry = objects_.at(state_.levels()[index].name);
    entry.level = nullptr;
    if (entry.streaming) set_object(entry.streaming, "LoadedLevel", nullptr);
    const auto start = wall_us();
    auto& profile = departures_[index];
    {
        ArrivalBlock block(profile, "clear", ArrivalPhase::Unload);
        unload_level(index, nullptr);
    }
    report_owner("departure", index, profile);
    detach_.reset();
    departures_.erase(index);
    log_slice("clear", state_.levels()[index].package, 1, start);
    return true;
}

void Streaming::unload_level(size_t index, Collection* batch) {
    ArrivalZone zone(ArrivalPhase::Unload);
    DepartureTimes spent;
    const auto l = state_.levels()[index];
    auto cancel = [&] {
        if (package_worker_) package_worker_->cancel(l.package);
        if (auto* forest = level_collision_world(); forest && forest->async_loader)
            forest->async_loader->cancel(l.package);
        queue_.cancel(index);
    };
    auto clear_level = [&] {
        remove_level_collision(l.package);
        preloaded_.erase(l.name);
        navigation_.erase(l.package);
        auto& entry = objects_[l.name];
        entry.level = nullptr;
        if (entry.streaming) set_object(entry.streaming, "LoadedLevel", nullptr);
    };
    auto describe = [&] {
        uint64_t rest = 0;
        spent.lap(rest);
        const auto us = [](uint64_t n) { return (unsigned long long)n; };
        package_diagnostics_.push_back(format(
            "unload detail f%d %s objects=%u check_us=%llu candidates_us=%llu kismet_us=%llu "
            "actor_collision_us=%llu world_us=%llu vm_us=%llu linker_us=%llu rest_us=%llu",
            frame_, l.package.c_str(), unsigned(spent.objects), us(spent.check), us(spent.candidates),
            us(spent.kismet), us(spent.collision), us(spent.world), us(spent.vm), us(spent.linker), us(rest)));
    };
    // Both startup and incremental linkers retain the package export
    // table. Synthetic import placeholders have no owning package.
    ObjectSet exports;
    const Package* linked = nullptr;
    for (size_t i = 0; i < lk_.packages().size(); ++i) {
        if (compare_package_names(lk_.packages()[i]->name(), l.package) != 0) continue;
        linked = lk_.packages()[i].get();
        if (lk_.package_has_fields(i)) {
            if (!arrivals_.prepare) {
                note("streaming: retain code package " + l.package);
                return;
            }
            // Preflight covered the complete story plan before its first hide.
            // Finish earlier ordinary drops before the partial collector runs
            // World::detach_level_objects and recycles VM-owned candidates.
            if (batch && !batch->packages.empty()) {
                collect(*batch);
                batch->packages.clear();
            }
            cancel();
            volumes_.erase(std::remove_if(volumes_.begin(), volumes_.end(),
                [&](const Volume& v) { return v.actor && v.actor->package == linked; }), volumes_.end());
            std::string why;
            if (!lk_.collect_plan(world_, linked->name(), &why, true, &spent, detach_.get()))
                throw std::runtime_error("Cannot detach " + l.package + ": " + why);
            clear_level();
            publish_unload(index);
            describe();
            return;
        }
        if (lk_.package_has_metadata_dependency(i)) {
            note("streaming: retain metadata package " + l.package);
            return;
        }
        const auto& table = lk_.package_exports(i);
        exports.reserve(table.size());
        for (auto* object : table) if (object) exports.insert(object);
        break;
    }
    if (exports.empty()) return;
    auto& entry = objects_[l.name];
    if (entry.streaming) set_bool(entry.streaming, "bHasUnloadRequestPending", true);
    cancel();
    auto removed = world_.level_unload_candidates(std::move(exports));
    spent.lap(spent.candidates);
    // No actor tick or script stack is active here, and none starts. The
    // object graph stays valid until the collection.
    world_.release_level(removed, spent);
    // Include what the steps above gave to the level.
    removed = vm_.unload_candidates(std::move(removed));
    volumes_.erase(std::remove_if(volumes_.begin(), volumes_.end(),
        [&](const Volume& v) { return removed.count(v.actor); }), volumes_.end());
    clear_level();
    // Detach in streaming order. Keep all storage alive until the last one.
    Collection single;
    auto& garbage = batch ? *batch : single;
    // Linker collection uses the exact spelling from the loaded file.
    garbage.packages.push_back(linked->name());
    if (garbage.objects.empty()) garbage.objects = std::move(removed);
    else for (Object* o : removed) garbage.objects.insert(o);
    if (!batch) {
        uint64_t both = 0;
        collect(single, &spent);
        spent.lap(both);
    }
    publish_unload(index);
    describe();
}

}  // namespace amr
