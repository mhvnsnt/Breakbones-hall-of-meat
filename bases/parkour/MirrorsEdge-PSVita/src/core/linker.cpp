#include "arrival_timing.h"
#include "linker.h"
#include "package_path.h"
#include "body_blob.h"
#include "world_snapshot.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "activation_timing.h"
#include "cache_hash.h"
#include "host_checks.h"
#include "instance.h"
#include "perf.h"
#include "props.h"
#include "script.h"
#include "world.h"

namespace amr {

namespace {

// Name key -> slot. The table is per Struct and built once at link time; no
// global cache and no generation counter, so a new Linker cannot see a
// previous table's entries.
inline uint32_t prop_slot_hash(uint64_t key) {
    key ^= key >> 33;
    key *= 0xff51afd7ed558ccdull;
    key ^= key >> 33;
    return uint32_t(key);
}

void build_prop_index(Struct* s) {
    // Without declarations of its own the entire table belongs to the parent.
    if (s->all_props.size() <= 16 || s->own_props.empty()) return;
    size_t cap = 16;
    while (cap < s->all_props.size() * 2) cap <<= 1;
    s->prop_index = std::vector<PropSlot>(cap);
    const size_t mask = cap - 1;
    // Reverse order: a subclass property that shadows a superclass one is
    // later in all_props and must win, as it did in the derived-first scan.
    for (size_t i = s->all_props.size(); i-- > 0;) {
        Property* p = s->all_props[i];
        if (!p) continue;
        const uint64_t key = name_key(p->name);
        size_t slot = prop_slot_hash(key) & mask;
        while (s->prop_index[slot].prop) {
            if (s->prop_index[slot].key == key) break;
            slot = (slot + 1) & mask;
        }
        if (!s->prop_index[slot].prop) s->prop_index[slot] = PropSlot{key, p};
    }
}

}  // namespace

const char* prop_kind_name(PropKind k) {
    switch (k) {
    case PropKind::Byte: return "ByteProperty";
    case PropKind::Int: return "IntProperty";
    case PropKind::Bool: return "BoolProperty";
    case PropKind::Float: return "FloatProperty";
    case PropKind::Object: return "ObjectProperty";
    case PropKind::Class: return "ClassProperty";
    case PropKind::Component: return "ComponentProperty";
    case PropKind::Name: return "NameProperty";
    case PropKind::Str: return "StrProperty";
    case PropKind::Struct: return "StructProperty";
    case PropKind::Array: return "ArrayProperty";
    case PropKind::Map: return "MapProperty";
    case PropKind::Delegate: return "DelegateProperty";
    case PropKind::Interface: return "InterfaceProperty";
    default: return "None";
    }
}

PropKind prop_kind_from_class(const std::string& c) {
    static const struct { const char* n; PropKind k; } table[] = {
        {"ByteProperty", PropKind::Byte},       {"IntProperty", PropKind::Int},
        {"BoolProperty", PropKind::Bool},       {"FloatProperty", PropKind::Float},
        {"ObjectProperty", PropKind::Object},   {"ClassProperty", PropKind::Class},
        {"ComponentProperty", PropKind::Component}, {"NameProperty", PropKind::Name},
        {"StrProperty", PropKind::Str},         {"StructProperty", PropKind::Struct},
        {"ArrayProperty", PropKind::Array},     {"MapProperty", PropKind::Map},
        {"DelegateProperty", PropKind::Delegate}, {"InterfaceProperty", PropKind::Interface},
    };
    for (const auto& e : table)
        if (c == e.n) return e.k;
    return PropKind::None;
}

std::string Object::path() const {
    // Collect the outer chain first and append once: the old form rebuilt the
    // whole string for every level ("A.B.C" cost three allocations per path).
    const Object* chain[64];
    int depth = 0;
    for (const Object* o = this; o && depth < 64; o = o->outer) chain[depth++] = o;
    std::string out;
    for (int i = depth - 1; i >= 0; --i) {
        if (!out.empty()) out.push_back('.');
        out += names().str(chain[i]->name);
    }
    return out;
}

// The lower-case "Package.Outer.Name" key PathIndex stores, written into a
// reused buffer: register_paths() builds one per export of the game.
void Linker::lowered_path(const Object* o, std::string* out) {
    const Object* chain[64];
    int depth = 0;
    for (const Object* c = o; c && depth < 64; c = c->outer) chain[depth++] = c;
    out->clear();
    const auto& table = names();
    for (int i = depth - 1; i >= 0; --i) {
        if (!out->empty()) out->push_back('.');
        append_path_name(*out, table, chain[i]->name);
    }
    // Append each component in bulk. Fold ASCII in one contiguous pass,
    // preserving the exact name spelling rules for numbered and invalid names.
    for (char& c : *out)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
}

bool Object::is_a(const Class* c) const {
    for (const Class* k = cls; k; k = k->super_class())
        if (k == c) return true;
    return false;
}

Property* Struct::find_prop(Name n) const {
    if (perf::on) perf::bump(perf::kFindProp);
    // A table covers the complete ancestry. Until we reach one, search
    // local declarations first so a shadowing field still wins.
    for (const Struct* s = this; s; s = s->super) {
        const auto& index = s->prop_index;
        if (!index.empty()) {
            const uint64_t key = name_key(n);
            const size_t mask = index.size() - 1;
            size_t slot = prop_slot_hash(key) & mask;
            for (;;) {
                const PropSlot& e = index[slot];
                if (!e.prop) return nullptr;
                if (e.key == key) return e.prop;
                slot = (slot + 1) & mask;
            }
        }
        for (Property* p : s->own_props)
            if (p->name == n) return p;
    }
    return nullptr;
}

uint64_t g_linker_generation = 0;
uint64_t g_object_generation = 0, g_class_generation = 0;
bool departure_index_slow = std::getenv("ME_DEPARTURE_INDEX_SLOW") != nullptr;
bool arrival_index_slow = std::getenv("ME_ARRIVAL_INDEX_SLOW") != nullptr;
namespace {
Collector g_collector = Collector::Indexed;

Collector default_collector() {
#ifndef __vita__
    if (const char* mode = std::getenv("ME_GC")) {
        if (!std::strcmp(mode, "full")) return Collector::Full;
        if (!std::strcmp(mode, "check")) return Collector::Check;
    }
#endif
    return g_collector;
}
}  // namespace
bool unload_slow = std::getenv("ME_UNLOAD_SLOW") != nullptr;
void set_default_collector(Collector mode) { g_collector = mode; }

Linker* Linker::tracker_ = nullptr;
Linker::Linker() : collector_(default_collector()) { objects_.push_back(nullptr); }  // id 0 = None

Linker::~Linker() {
    if (tracker_ == this) tracker_ = nullptr;
    if (tracker_) {
        // A private graph (Streaming::Slice) that never went live.
        bool listed = false;
        for (Object* o : objects_) {
            if (!o || !(o->lifetime & kHolder)) continue;
            o->lifetime |= kLeft;
            listed = true;
        }
        if (listed) tracker_->forget_holders();
    }
    animation_cache_.reset();
    reclaim(UINT64_MAX);
    // Destroy values while all class/struct layouts are still live. The
    // object shells are deleted in a separate pass.
    auto clear = [](Object* o) {
        if (!o) return;
        if (o->props) {
            struct_destroy(o->cls, o->props);
            std::free(o->props);
            o->props = nullptr;
            o->props_size = 0;
        }
        if (o->kind == ObjKind::ScriptStruct) {
            auto* ss = static_cast<ScriptStruct*>(o);
            if (!ss->defaults.empty()) struct_destroy(ss, ss->defaults.data());
        }
    };
    const bool owner = !shims_.empty() ||
        std::any_of(objects_.begin(), objects_.end(), [](const Object* o) { return o != nullptr; });
    for (const auto& shim : shims_) clear(shim.get());
    for (Object* o : objects_) clear(o);
    for (Object* o : objects_) delete o;
    perf::native_slot.clear();
    ++g_linker_generation;
    if (owner || arrival_index_slow) {
        ++g_object_generation;
        ++g_class_generation;
    }
}

Class* Linker::own_class_shim(std::unique_ptr<Class> shim) {
    shims_.push_back(std::move(shim));
    return shims_.back().get();
}

// ---------------------------------------------------------------------------
// PathIndex
// ---------------------------------------------------------------------------
namespace {

uint32_t path_hash(std::string_view s) {
    uint64_t h = 1469598103934665603ull;  // FNV-1a
    for (char c : s) {
        h ^= uint64_t(static_cast<unsigned char>(c));
        h *= 1099511628211ull;
    }
    return uint32_t(h);
}

}  // namespace

bool paths_at_once = std::getenv("ME_PATHS_AT_ONCE") != nullptr;

PathIndex::~PathIndex() {
    for (Entry& e : entries_) if (e.count > 1) delete[] e.more;
}

void PathIndex::reserve(size_t paths) {
    entries_.reserve(paths);
    if (paths * 2 > slots_.size()) rehash(paths * 2);
}

// At most half of the slots hold a key and a quarter remember a removed one,
// so every probe ends.
size_t PathIndex::find_slot(const std::string& path, uint32_t hash) const {
    const size_t mask = slots_.size() - 1;
    size_t hole = SIZE_MAX;
    for (size_t slot = hash & mask;; slot = (slot + 1) & mask) {
        const uint32_t v = slots_[slot];
        if (!v) return hole != SIZE_MAX ? hole : slot;
        if (v == kGone) {
            if (hole == SIZE_MAX) hole = slot;
            continue;
        }
        const Entry& e = entries_[v - 1];
        if (e.hash == hash && std::strcmp(text(e), path.c_str()) == 0) return slot;
    }
}

void PathIndex::rehash(size_t capacity) {
    // Power of two, at least twice the entries (0.5 load).
    size_t cap = 1024;
    while (cap < capacity) cap *= 2;
    slots_.assign(cap, 0);
    gone_ = 0;
    const size_t mask = cap - 1;
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!entries_[i].count) continue;
        size_t slot = entries_[i].hash & mask;
        while (slots_[slot]) slot = (slot + 1) & mask;
        slots_[slot] = uint32_t(i + 1);
    }
}

uint32_t PathIndex::store(const std::string& path) {
    const auto bytes = uint32_t(path.size() + 1);
    if (tail_ == UINT32_MAX || chunks_[tail_].size - chunks_[tail_].used < bytes) {
        if (empty_chunks_.empty()) {
            tail_ = uint32_t(chunks_.size());
            chunks_.emplace_back();
        } else {
            tail_ = empty_chunks_.back();
            empty_chunks_.pop_back();
        }
        auto& fresh = chunks_[tail_];
        fresh.size = std::max(kChunk, bytes);
        fresh.data.reset(new char[fresh.size]);
        fresh.used = 0;
    }
    auto& chunk = chunks_[tail_];
    const uint32_t at = chunk.used;
    std::memcpy(chunk.data.get() + at, path.c_str(), bytes);
    chunk.used += bytes;
    ++chunk.live;
    return tail_ * kChunk + at;
}

void PathIndex::refer(Object* object, size_t entry) {
    const auto ref = uint32_t(entry + 1);
    const auto old = object->lifetime & kPathEntry;
    if (!old) object->lifetime |= ref;
    else if (old != ref) object->lifetime |= kManyPaths;
}

bool PathIndex::adopt_path(const PathIndex& source, Object* object, std::string& scratch) {
    const auto ref = object->lifetime & kPathEntry;
    if (!ref || (object->lifetime & kManyPaths) || ref > source.entries_.size()) return false;
    const auto& entry = source.entries_[ref - 1];
    if (entry.count != 1 || entry.first != object) return false;
    scratch.assign(source.text(entry));
    object->lifetime &= ~kPathEntry;
    ++revision_;
    add_hashed(scratch, entry.hash, object);
    return true;
}

bool PathIndex::single(const Object* object) const {
    const auto ref = object->lifetime & kPathEntry;
    return ref && !(object->lifetime & kManyPaths) && ref <= entries_.size() &&
           entries_[ref - 1].count == 1 && entries_[ref - 1].first == object;
}

void PathIndex::absorb(PathIndex& source) {
    settle();
    ++revision_;
    arriving_ = std::make_unique<PathIndex>();
#if ME_HOST_CHECKS
    owner_ = std::this_thread::get_id();
#endif
    auto& a = *arriving_;
    a.entries_.swap(source.entries_);
    a.chunks_.swap(source.chunks_);
    a.empty_chunks_.swap(source.empty_chunks_);
    a.slots_.swap(source.slots_);
    std::swap(a.free_entry_, source.free_entry_);
    std::swap(a.free_entries_, source.free_entries_);
    std::swap(a.gone_, source.gone_);
    std::swap(a.tail_, source.tail_);
    arrived_ = 0;
    for (const Entry& e : a.entries_) {
        if (!e.count) continue;
        if (e.count > 1) throw std::logic_error("absorbed path of two objects");
        e.first->lifetime &= ~(kPathEntry | kManyPaths);
    }
}

void PathIndex::settle_entry(size_t entry) {
    Entry& e = arriving_->entries_[entry];
    Object* object = e.first;
    e.count = 0;
    e.next_free = 0;
    ++arriving_->free_entries_;
    scratch_.assign(arriving_->text(e));
    add_hashed(scratch_, e.hash, object);
}

bool PathIndex::settle(size_t paths) {
    if (!arriving_) return true;
    for (auto& i = arrived_; i < arriving_->entries_.size(); ++i) {
        if (!arriving_->entries_[i].count) continue;
        if (!paths--) return false;
        settle_entry(i);
    }
    arriving_.reset();
    return true;
}

#if ME_HOST_CHECKS
void PathIndex::wrong_thread(const char* path) {
    throw std::logic_error(std::string("path asked by another thread while a level enters: ") + path);
}
#endif

void PathIndex::settle_path(const std::string& path, uint32_t hash) {
    check_thread(path.c_str());
    if (!arriving_ || arriving_->slots_.empty()) return;
    const uint32_t v = arriving_->slots_[arriving_->find_slot(path, hash)];
    if (taken(v) && arriving_->entries_[v - 1].count) settle_entry(v - 1);
}

void PathIndex::add(const std::string& path, Object* object) {
    add(path, object, path_hash(path));
}

void PathIndex::add(const std::string& path, Object* object, uint32_t hash) {
    settle_path(path, hash);
    ++revision_;
    add_hashed(path, hash, object);
}

void PathIndex::add_hashed(const std::string& path, uint32_t hash, Object* object) {
    if (slots_.empty()) rehash(1);
    size_t slot = find_slot(path, hash);
    if (taken(slots_[slot])) {
        forget_left(slots_[slot] - 1);
        // The entry can be gone now.
        slot = find_slot(path, hash);
    }
    if (taken(slots_[slot])) {
        Entry& e = entries_[slots_[slot] - 1];
        Object** more = new Object*[e.count + 1];
        std::copy_n(e.count == 1 ? &e.first : e.more, e.count, more);
        more[e.count] = object;
        if (e.count > 1) delete[] e.more;
        e.more = more;
        ++e.count;
        refer(object, slots_[slot] - 1);
        return;
    }
    if (size() * 2 >= slots_.size() || (size() + gone_) * 4 >= slots_.size() * 3) {
        rehash((size() + 1) * 2);
        slot = find_slot(path, hash);
    }
    size_t at = entries_.size();
    if (free_entry_) {
        at = free_entry_ - 1;
        free_entry_ = entries_[at].next_free;
        --free_entries_;
    } else {
        entries_.emplace_back();
    }
    Entry& e = entries_[at];
    e.text = store(path);
    e.hash = hash;
    e.count = 1;
    e.first = object;
    if (slots_[slot] == kGone) --gone_;
    slots_[slot] = uint32_t(at + 1);
    refer(object, at);
}

void PathIndex::restore(const std::string& path, Object* object, Object* before) {
    add(path, object);
    auto& e = entries_[slots_[find_slot(path, path_hash(path))] - 1];
    if (!before || e.count < 2) return;
    ++revision_;
    auto* last = e.more + e.count - 1;
    std::rotate(std::find(e.more, last, before), last, last + 1);
}

Object* const* PathIndex::lookup(const std::string& path, size_t* count) const {
    const uint32_t hash = path_hash(path);
    if (arriving_) const_cast<PathIndex*>(this)->settle_path(path, hash);
    if (slots_.empty()) return nullptr;
    const uint32_t index = slots_[find_slot(path, hash)];
    if (!taken(index)) return nullptr;
    const Entry* e = &entries_[index - 1];
    if (e->count == 1) {
        if (e->first->lifetime & kLeft) return nullptr;
    } else if (std::any_of(e->more, e->more + e->count, [](const Object* o) { return (o->lifetime & kLeft) != 0; })) {
        // Only what is already unreachable goes.
        const_cast<PathIndex*>(this)->forget_left(index - 1);
        if (!e->count) return nullptr;
    }
    if (count) *count = e->count;
    return e->count == 1 ? &e->first : e->more;
}

void PathIndex::forget_left(size_t entry) {
    const Entry& e = entries_[entry];
    Object* const* list = e.count == 1 ? &e.first : e.more;
    std::vector<Object*> left;
    std::copy_if(list, list + e.count, std::back_inserter(left),
                 [](const Object* o) { return (o->lifetime & kLeft) != 0; });
    if (!left.empty()) remove(left.data(), left.size());
}

// Forget a key whose candidates are gone. Its slot may only become empty when
// no longer probe runs through it.
void PathIndex::drop(size_t entry) {
    Entry& e = entries_[entry];
    const size_t mask = slots_.size() - 1;
    size_t slot = e.hash & mask;
    while (slots_[slot] != entry + 1) slot = (slot + 1) & mask;
    if (slots_[(slot + 1) & mask]) {
        slots_[slot] = kGone;
        ++gone_;
    } else {
        slots_[slot] = 0;
        while (slots_[slot = (slot - 1) & mask] == kGone) {
            slots_[slot] = 0;
            --gone_;
        }
    }
    const uint32_t index = e.text / kChunk;
    Chunk& chunk = chunks_[index];
    if (!--chunk.live) {
        if (index == tail_) {
            chunk.used = 0;
        } else {
            chunk.data.reset();
            chunk.size = 0;
            empty_chunks_.push_back(index);
        }
    }
    e.count = 0;
    e.next_free = free_entry_;
    free_entry_ = uint32_t(entry + 1);
    ++free_entries_;
}

void PathIndex::remove(Object* const* objects, size_t count) {
    ++revision_;
    ObjectSet many;
    for (size_t i = 0; i < count; ++i) {
        Object* o = objects[i];
        const uint32_t ref = o->lifetime & kPathEntry;
        if (!ref) continue;
        if (o->lifetime & kManyPaths) {
            many.insert(o);
            continue;
        }
        o->lifetime &= ~kPathEntry;
        Entry& e = entries_[ref - 1];
        if (e.count == 1) {
            drop(ref - 1);
            continue;
        }
        // Candidates keep their relative order.
        Object** list = e.more;
        const auto live = uint32_t(std::remove(list, list + e.count, o) - list);
        if (live < 2) {
            Object* last = live ? list[0] : nullptr;
            delete[] list;
            e.count = 1;
            e.first = last;
            if (!live) drop(ref - 1);
        } else {
            e.count = live;
        }
    }
    if (!many.empty()) remove(many);
}

PathIndex::Memory PathIndex::memory() const {
    Memory m;
    for (const Chunk& c : chunks_) m.text += c.size;
    m.entries = entries_.capacity() * sizeof(Entry) + chunks_.capacity() * sizeof(Chunk) +
                empty_chunks_.capacity() * sizeof(uint32_t);
    m.slots = slots_.capacity() * sizeof(uint32_t);
    for (const Entry& e : entries_)
        if (e.count > 1) m.duplicates += uint64_t(e.count) * sizeof(Object*);
    if (arriving_) {
        const Memory a = arriving_->memory();
        m.text += a.text;
        m.entries += a.entries;
        m.slots += a.slots;
    }
    return m;
}

void PathIndex::compact() { entries_.shrink_to_fit(); }

void Linker::error(const std::string& msg) {
    if (errors_.size() < 2000) errors_.push_back(msg);
}

void Linker::add_package(std::unique_ptr<Package> p) {
    if (!p) {
        error("add_package: null package");
        return;
    }
    p->link_slot_ = packages_.size();
    packages_.push_back(std::move(p));
    links_.emplace_back();
}

Object* Linker::make_object(ObjKind kind, PropKind pk) {
    std::unique_ptr<Object> o;
    switch (kind) {
    case ObjKind::Class: o.reset(new Class()); break;
    case ObjKind::ScriptStruct: o.reset(new ScriptStruct()); break;
    case ObjKind::State: o.reset(new State()); break;
    case ObjKind::Function: o.reset(new Function()); break;
    case ObjKind::Enum: o.reset(new Enum()); break;
    case ObjKind::Const: o.reset(new Const()); break;
    case ObjKind::Property: {
        auto* p = new Property();
        p->pk = pk;
        o.reset(p);
        break;
    }
    default: o.reset(new Object()); break;
    }
    o->kind = kind;
    o->id = allocate_object_id(o.get());
    return o.release();
}

uint32_t Linker::allocate_object_id(Object* object) {
    if (free_object_ids_.empty()) {
        const auto id = uint32_t(objects_.size());
        objects_.push_back(object);
        return id;
    }
    const auto id = free_object_ids_.back();
    free_object_ids_.pop_back();
    objects_[id] = object;
    return id;
}

bool Linker::open_particle_image(const Package& package, PackageLinks& links, std::string* error) {
    if (particle_directory_.empty()) return true;
    const auto& exports = package.exports();
    for (size_t i = 0; i < exports.size(); ++i) {
        if (exports[i].object_flags & RF_ClassDefaultObject ||
            package.class_name_of_export(i) != "ParticleSystem") continue;
        auto image = std::make_shared<apt::Image>();
        if (!image->open(particle_directory_ + "/" + package.name() + ".apt", package, error))
            return false;
        links.omitted_ids.reserve(image->count(apt::Omitted));
        links.particles = std::move(image);
        break;
    }
    return true;
}

bool Linker::configure_particle_cook(std::string directory, std::string* error) {
    particle_directory_ = std::move(directory);
    for (size_t i = 0; i < packages_.size(); ++i)
        if (!open_particle_image(*packages_[i], links_[i], error)) return false;
    return true;
}

const apt::Image* Linker::particle_image(const Package* package) const {
    for (size_t i = 0; i < packages_.size(); ++i)
        if (packages_[i].get() == package) return links_[i].particles.get();
    return nullptr;
}

std::shared_ptr<const apt::Image> Linker::share_particle_image(const Package* package) const {
    for (size_t i = 0; i < packages_.size(); ++i)
        if (packages_[i].get() == package) return links_[i].particles;
    return {};
}

bool Linker::omit_particle_export(PackageLinks& links, size_t index) {
    if (!links.particles || !links.particles->omits(uint32_t(index + 1))) return false;
    // Keep dense VM operand IDs for all surviving exports. Streamed holes
    // return to the same free list as the other slots upon package unload.
    links.omitted_ids.push_back(allocate_object_id(nullptr));
    return true;
}

static ObjKind kind_from_class_name(const std::string& c, PropKind* pk) {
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

ObjKind Linker::ExportKinds::get(const Package& package, size_t index, PropKind* pk) {
    auto [it, added] = kinds.try_emplace(package.exports()[index].class_index);
    auto& kind = it->second;
    if (added) kind.first = kind_from_class_name(package.class_name_of_export(index), &kind.second);
    *pk = kind.second;
    return kind.first;
}

void Linker::create_shells() {
    size_t count = 0;
    for (const auto& pkg : packages_) count += pkg->exports().size();
    objects_.reserve(objects_.size() + count + packages_.size());
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        // One package object per file.
        std::string key = NameTable::lower(p->name());
        if (!package_objects_.count(key)) {
            Object* po = make_object(ObjKind::Package, PropKind::None);
            po->name = p->fname();
            package_objects_[key] = po;
        }
        auto& L = links_[pi];
        ExportKinds kinds;
        L.exports.resize(p->exports().size());
        for (size_t e = 0; e < p->exports().size(); ++e) {
            if (omit_particle_export(L, e)) continue;
            PropKind pk;
            ObjKind k = kinds.get(*p, e, &pk);
            L.has_fields |= k != ObjKind::Object && k != ObjKind::Package;
            L.has_defaults |= (p->exports()[e].object_flags & RF_ClassDefaultObject) != 0;
            Object* o = make_object(k, pk);
            const ExportEntry& ex = p->exports()[e];
            o->name = ex.name;
            o->flags = ex.object_flags;
            o->package = p;
            o->export_index = int32_t(e);
            L.exports[e] = o;
        }
        stats_.exports += int(p->exports().size());
        stats_.imports += int(p->imports().size());
    }
    // A loose file's top-level groups still belong to the file. Only a
    // forced package represents another package's root in a cooked map.
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        Object* pkg_obj = package_objects_[NameTable::lower(p->name())];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            const ExportEntry& ex = p->exports()[e];
            Object* o = L.exports[e];
            if (!o) continue;
            if (ex.outer > 0)
                o->outer = L.exports[size_t(ex.outer - 1)];
            else if (o->kind == ObjKind::Package && ex.outer == 0 && ex.forced_export())
                o->outer = nullptr;
            else
                o->outer = pkg_obj;  // outer < 0 (import outer) fixed in resolve_imports
        }
    }
}

// Core classes that are implemented natively and never exported by Core.u.
void Linker::create_intrinsics() {
    static const char* const intrinsic[] = {
        "Class", "Function", "State", "Struct", "ScriptStruct", "Field", "Enum", "Const",
        "Property", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty",
        "ObjectProperty", "ClassProperty", "ComponentProperty", "NameProperty", "StrProperty",
        "StructProperty", "ArrayProperty", "MapProperty", "DelegateProperty",
        "InterfaceProperty", "Package", "TextBuffer", "Linker", "LinkerLoad", "LinkerSave",
        "MetaData", "ObjectRedirector",
    };
    std::string core = "core";
    if (!package_objects_.count(core)) {
        Object* po = make_object(ObjKind::Package, PropKind::None);
        po->name = names().make("Core");
        package_objects_[core] = po;
    }
    Object* core_pkg = package_objects_[core];
    for (const char* n : intrinsic) {
        std::string path = std::string("core.") + NameTable::lower(n);
        // Core.MetaData also names a metadata instance in the PC package.
        if (find_class(path)) continue;
        Class* c = static_cast<Class*>(make_object(ObjKind::Class, PropKind::None));
        c->name = names().make(n);
        c->outer = core_pkg;
        c->intrinsic = true;
        c->parsed = true;
        c->linked = true;
        by_path_.add(path, c);
    }
}

// This is precisely the state before register_paths: even an imported
// outer still points at the package object until resolve_imports runs.
std::vector<uint32_t> Linker::cook_path_hashes(std::unique_ptr<Package> package) {
    Linker local;
    local.add_package(std::move(package));
    local.create_shells();
    std::vector<uint32_t> hashes;
    std::string key;
    for (auto* object : local.links_.front().exports) {
        lowered_path(object, &key);
        hashes.push_back(path_hash(key));
    }
    return hashes;
}

void Linker::register_paths() {
    if (profile() == GameProfile::MirrorsEdge)
        by_path_.reserve(objects_.size() + size_t(stats_.imports));
    for (auto& kv : package_objects_) by_path_.add(kv.first, kv.second);
    std::string key;
    for (size_t pi = 0; pi < links_.size(); ++pi) {
        const auto& link = links_[pi];
        auto* blob = packages_[pi]->blob_.get();
        auto keys = blob ? blob->take_path_keys() : std::vector<uint8_t>{};
        // An omitted outer changes the spelling of its descendants.
        const bool cooked = link.omitted_ids.empty() && keys.size() == link.exports.size() * sizeof(wsn::PathKey);
        for (size_t i = 0; i < link.exports.size(); ++i) {
            Object* o = link.exports[i];
            if (!o) continue;
            lowered_path(o, &key);
            if (cooked) by_path_.add(key, o, wsn::word(keys.data() + i * sizeof(wsn::PathKey)));
            else by_path_.add(key, o);
        }
    }
}

static const char* kind_class_name(const Object* o) {
    switch (o->kind) {
    case ObjKind::Class: return "Class";
    case ObjKind::Function: return "Function";
    case ObjKind::State: return "State";
    case ObjKind::ScriptStruct: return "ScriptStruct";
    case ObjKind::Enum: return "Enum";
    case ObjKind::Const: return "Const";
    case ObjKind::Package: return "Package";
    case ObjKind::Property: return prop_kind_name(static_cast<const Property*>(o)->pk);
    default: return nullptr;
    }
}

Object* Linker::find(const std::string& path, const char* class_name) const {
    size_t count = 0;
    Object* const* list = by_path_.lookup(NameTable::lower(path), &count);
    if (!list || count == 0) return nullptr;
    if (!class_name || count == 1) return list[0];
    for (size_t i = 0; i < count; ++i) {
        Object* o = list[i];
        const char* k = kind_class_name(o);
        if (k ? NameTable::lower(k) == NameTable::lower(class_name)
              : (o->cls && NameTable::lower(names().str(o->cls->name)) ==
                               NameTable::lower(class_name)))
            return o;
    }
    return list[0];
}

Object* Linker::loaded_copy(Object* asset, const char* class_name) const {
    if (!asset || !asset->synthesized) return asset;
    size_t count = 0;
    Object* const* list = by_path_.lookup(NameTable::lower(asset->path()), &count);
    for (size_t i = 0; i < count; ++i) {
        Object* o = list[i];
        if (!o->synthesized && o->package && o->export_index >= 0 && !(o->lifetime & kLeft) && o->cls &&
            names().str(o->cls->name) == class_name)
            return o;
    }
    return asset;
}

Class* Linker::find_class(const std::string& path) const {
    Object* o = find(path, "Class");
    return o && o->kind == ObjKind::Class ? static_cast<Class*>(o) : nullptr;
}

Class* Linker::find_class(const char* path) const {
    by_path_.check_thread(path);  // also when the answer below is remembered
    if (!is_literal(path)) return find_class(std::string(path));
    const uint32_t revision = by_path_.revision();
    Class* cls = nullptr;
    // The path of a class that left stays in the index until its memory goes.
    if (named_classes_.find(path, revision, &cls) && !(cls && (cls->lifetime & kLeft))) {
#if ME_HOST_CHECKS
        static const bool check = std::getenv("ME_CHECK_NAMES") != nullptr;
        if (check && cls != find_class(std::string(path)))
            throw std::logic_error(std::string("stale class: ") + path);
#endif
        return cls;
    }
    cls = find_class(std::string(path));
    named_classes_.keep(path, revision, cls);
    return cls;
}

Object* Linker::find_import(const Package& source, const ImportEntry& im,
                            const std::string& path) const {
    // PC CreateImport (0x1124944, 0x11249e6) resolves a positive outer
    // through the export table and looks up both words of the FName.
    // A cooked import can name a local forced export as its outer. Its
    // counterpart in a loose file has a different outer pointer, but the
    // same sequence of FNames. Classes have not yet been linked at startup.
    if (im.outer <= 0) return find(path, names().str(im.class_name).c_str());
    size_t count = 0;
    Object* const* list = by_path_.lookup(NameTable::lower(path), &count);
    Object* owner = nullptr;
    Object* alias = nullptr;
    for (size_t i = 0; i < count; ++i) {
        Object* o = list[i];
        if (!o->package || o->export_index < 0 || o->name != im.name) continue;
        const Package& p = *o->package;
        const auto& ex = p.exports()[size_t(o->export_index)];
        const int32_t cls = ex.class_index;
        if (cls == 0) {
            if (im.class_name != names().make("Class") || im.class_package != names().make("Core"))
                continue;
        } else {
            if (p.index_name(cls) != im.class_name) continue;
            const int32_t class_outer = p.index_outer(cls);
            if ((class_outer ? p.index_name(class_outer) : p.fname()) != im.class_package) continue;
        }

        const Object* outer = o->outer;
        int32_t index = im.outer;
        for (int depth = 0; depth < 64 && index && outer; ++depth) {
            if (source.index_name(index) != outer->name) break;
            index = source.index_outer(index);
            outer = outer->outer;
        }
        if (index || outer) continue;

        // Several maps may carry forced copies of one qualified object.
        // Prefer its defining file and reject competing definitions.
        if (ex.forced_export()) {
            if (!alias) alias = o;
        } else {
            if (owner && owner != o) return nullptr;
            owner = o;
        }
    }
    return owner ? owner : alias;
}

void Linker::resolve_imports() {
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        L.imports.assign(p->imports().size(), nullptr);
        // Imports can reference later imports as outers: iterate to a fixed point
        // and report what is still unresolved on the last pass.
        for (int pass = 0; pass < 8; ++pass) {
        bool progress = false, last = pass == 7;
        for (size_t i = 0; i < p->imports().size(); ++i) {
            if (L.imports[i]) continue;
            const ImportEntry& im = p->imports()[i];
            std::string path = p->path_of(-int32_t(i) - 1);
            Object* o = find_import(*p, im, path);
            if (!o && im.outer == 0) {
                // A package we did not load: give it a placeholder package object.
                std::string key = NameTable::lower(path);
                auto pit = package_objects_.find(key);
                if (pit == package_objects_.end()) {
                    Object* po = make_object(ObjKind::Package, PropKind::None);
                    po->name = im.name;
                    package_objects_[key] = po;
                    by_path_.add(key, po);
                    o = po;
                } else {
                    o = pit->second;
                }
            }
            if (!o) {
                // Native-only engine objects (classes registered in C++, and the
                // properties those classes declare natively): synthesize a
                // placeholder under the resolved outer. Touching one at run
                // time is reported by the VM.
                Object* outer = im.outer < 0 ? L.imports[size_t(-im.outer - 1)] : nullptr;
                if (outer) {
                    PropKind pk;
                    ObjKind k = kind_from_class_name(names().str(im.class_name), &pk);
                    o = make_object(k, pk);
                    o->name = im.name;
                    o->outer = outer;
                    o->synthesized = true;
                    o->parsed = true;
                    placeholders_.push_back(o);
                    if (k == ObjKind::Class) {
                        auto* c = static_cast<Class*>(o);
                        c->intrinsic = true;
                        c->linked = true;
                    }
                    by_path_.add(NameTable::lower(path), o);
                    ++stats_.imports_synthesized;
                }
            }
            if (!o && last) {
                ++stats_.imports_unresolved;
                error(p->name() + ": unresolved import " + path + " (" +
                      names().str(im.class_name) + ")");
            }
            if (o) progress = true;
            L.imports[i] = o;
        }
        if (!progress && !last) pass = 6;  // nothing changed: go straight to reporting
        }
        // Exports whose outer is an import.
        for (size_t e = 0; e < p->exports().size(); ++e) {
            int32_t outer = p->exports()[e].outer;
            if (outer < 0 && L.exports[e]) L.exports[e]->outer = L.imports[size_t(-outer - 1)];
        }
    }
}

Object* Linker::find_export_child(const Object* outer, Name base_class) const {
    if (!outer) return nullptr;
    if (outer == last_outer_ && base_class == last_child_class_) return last_child_;
    Object* first = nullptr;
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        const auto& links = links_[pi];
        if (packages_[pi].get() != outer->package &&
            std::find(links.imports.begin(), links.imports.end(), outer) == links.imports.end())
            continue;
        for (Object* child : links.exports) {
            if (!child || child->outer != outer || (first && child->id >= first->id)) continue;
            for (const Class* cls = child->cls; cls; cls = cls->super_class()) {
                if (cls->name != base_class) continue;
                first = child;
                break;
            }
        }
    }
    last_outer_ = outer;
    last_child_class_ = base_class;
    last_child_ = first;
    return first;
}

std::vector<Object*> Linker::export_children(const Object* outer, const Class* base) const {
    std::vector<Object*> children;
    if (!outer || !outer->package) return children;
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        const auto& links = links_[pi];
        // An external child can only name its outer through a resolved import.
        if (packages_[pi].get() != outer->package &&
            std::find(links.imports.begin(), links.imports.end(), outer) == links.imports.end())
            continue;
        for (Object* child : links.exports)
            if (child && child->outer == outer && (!base || child->is_a(base))) children.push_back(child);
    }
    // Streaming can reuse slots, so export order alone is insufficient.
    std::sort(children.begin(), children.end(),
              [](const Object* a, const Object* b) { return a->id < b->id; });
    return children;
}

Object* Linker::resolve(const Package* p, int32_t index) const {
    if (!index || !p || p->link_slot_ >= packages_.size() ||
        packages_[p->link_slot_].get() != p) return nullptr;
    const auto& L = links_[p->link_slot_];
    if (index > 0) return size_t(index) <= L.exports.size() ? L.exports[size_t(index - 1)] : nullptr;
    const size_t i = size_t(-(index + 1));
    return i < L.imports.size() ? L.imports[i] : nullptr;
}

void Linker::resolve_classes() {
    Class* class_class = find_class("Core.Class");
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            const ExportEntry& ex = p->exports()[e];
            Object* o = L.exports[e];
            if (!o) continue;
            if (ex.class_index == 0) {
                o->cls = class_class;
            } else {
                Object* c = resolve(p, ex.class_index);
                if (c && c->kind == ObjKind::Class) o->cls = static_cast<Class*>(c);
                else error(o->path() + ": class does not resolve to a Class");
            }
            o->archetype = resolve(p, ex.archetype);
        }
    }
}

// ---------------------------------------------------------------------------
// Field bodies. GOG retains editor metadata even in cooked script packages.
// ---------------------------------------------------------------------------
bool Linker::parse_field(Package* p, size_t e, Object* o) {
    Reader r = p->export_reader(e);
    const bool me = p->summary().is_me();
    auto obj = [&](int32_t idx) { return resolve(p, idx); };
    std::string why;

    // UObject: state frame, net index, tagged properties (none for fields).
    if (p->summary().has_state_frame(o->flags)) {
        r.i32();          // Node
        r.i32();          // StateNode
        r.u64();          // ProbeMask (QWORD before v691)
        r.skip(p->summary().latent_bytes());
        int32_t n = r.i32();
        if (n < 0 || n > 64) r.fail();
        r.skip(size_t(n > 0 ? n : 0) * 12);  // StateStack: State, Node, Offset
        // Offset follows only when Node != 0; re-read Node to know.
        Reader peek = p->export_reader(e);
        int32_t node = peek.i32();
        if (node != 0) r.i32();
    }
    r.i32();  // NetIndex
    if (o->kind != ObjKind::Class) {
        Name none = p->read_name(r);
        if (!none.none()) {
            why = "unexpected tagged property " + names().str(none);
            r.fail();
        }
    }

    // UField.
    Field* f = static_cast<Field*>(o);
    Object* super_field = obj(r.i32());
    f->next = static_cast<Field*>(obj(r.i32()));

    if (o->kind == ObjKind::Enum) {
        auto* en = static_cast<Enum*>(o);
        int32_t n = r.i32();
        if (n < 0 || n > 4096) r.fail();
        for (int32_t i = 0; r.ok() && i < n; ++i) en->values.push_back(p->read_name(r));
    } else if (o->kind == ObjKind::Const) {
        static_cast<Const*>(o)->value = r.fstring();
    } else if (o->kind == ObjKind::Property) {
        auto* pr = static_cast<Property*>(o);
        pr->array_dim = r.i32();
        pr->prop_flags = r.u64();
        if (me) {
            p->read_name(r);  // category
            r.i32();          // legacy property metadata
        }
        if (pr->prop_flags & CPF_Net) pr->rep_offset = r.u16();
        switch (pr->pk) {
        case PropKind::Byte:
        case PropKind::Object:
        case PropKind::Component:
        case PropKind::Interface:
        case PropKind::Struct:
        case PropKind::Array: pr->ref = obj(r.i32()); break;
        case PropKind::Class:
        case PropKind::Map:
        case PropKind::Delegate:
            pr->ref = obj(r.i32());
            pr->ref2 = obj(r.i32());
            break;
        default: break;
        }
        if (pr->array_dim < 1 || pr->array_dim > 4096) {
            why = "bad ArrayDim";
            r.fail();
        }
    } else {
        // UStruct.
        Struct* s = static_cast<Struct*>(o);
        if (super_field && (super_field->kind == ObjKind::Class ||
                            super_field->kind == ObjKind::State ||
                            super_field->kind == ObjKind::ScriptStruct ||
                            super_field->kind == ObjKind::Function))
            s->super = static_cast<Struct*>(super_field);
        else if (super_field)
            why = "SuperField is not a struct";
        if (me) r.i32();  // script text
        s->children = static_cast<Field*>(obj(r.i32()));
        if (me) r.skip(12);  // C++ text, line, text position
        s->script_size_mem = r.i32();
        s->script_size_disk = me ? s->script_size_mem : r.i32();
        if (s->script_size_disk < 0 || size_t(s->script_size_disk) > r.remaining()) r.fail();
        if (r.ok() && s->script_size_disk > 0) {
            ++stats_.scripts;
            std::string err;
#if ME_HOST_CHECKS
            const uint64_t start = boot_timing.enabled ? activation_clock() : 0;
#endif
            const bool ok = transcode_script(*p, *this, r, s->script_size_disk, s->script, &err);
#if ME_HOST_CHECKS
            if (boot_timing.enabled) boot_timing.transcode_us += activation_clock() - start;
#endif
            if (!ok) {
                ++stats_.scripts_failed;
                error(o->path() + ": bytecode: " + err);
                return false;
            }
            if (int32_t(s->script.size()) != s->script_size_mem) {
                ++stats_.scripts_failed;
                char buf[128];
                std::snprintf(buf, sizeof buf, ": bytecode memory size %d != stored %d (disk %d)",
                              int(s->script.size()), s->script_size_mem, s->script_size_disk);
                error(o->path() + buf);
            } else {
                ++stats_.scripts_ok;
            }
            stats_.script_bytes_disk += s->script_size_disk;
            stats_.script_bytes_mem += s->script_size_mem;
        }
        switch (o->kind) {
        case ObjKind::ScriptStruct: {
            auto* ss = static_cast<ScriptStruct*>(o);
            ss->struct_flags = r.u32();
            ss->defaults_offset = int32_t(r.pos());
            r.seek(r.size());  // tagged defaults are read after layout
            break;
        }
        case ObjKind::Function: {
            auto* fn = static_cast<Function*>(o);
            fn->inative = r.u16();
            fn->oper_precedence = r.u8();
            fn->func_flags = r.u32();
            if (fn->func_flags & FUNC_Net) fn->rep_offset = r.u16();
            fn->friendly = me ? p->read_name(r) : fn->name;
            ++stats_.functions;
            break;
        }
        case ObjKind::State:
        case ObjKind::Class: {
            auto* st = static_cast<State*>(o);
            st->probe_mask = r.u64();
            st->ignore_mask = r.u64();
            st->label_table_offset = r.u16();
            st->state_flags = r.u32();
            int32_t n = r.i32();
            if (n < 0 || n > 65536) r.fail();
            for (int32_t i = 0; r.ok() && i < n; ++i) {
                Name fname = p->read_name(r);
                st->func_map.emplace_back(fname, obj(r.i32()));
            }
            if (o->kind == ObjKind::State) {
                ++stats_.states;
                break;
            }
            auto* c = static_cast<Class*>(o);
            c->class_flags = r.u32();
            if (me) r.u8();
            c->within = obj(r.i32());
            c->config_name = p->read_name(r);
            auto read_categories = [&] {
                int32_t count = r.i32();
                if (count < 0 || size_t(count) > r.remaining() / 8) r.fail();
                for (int32_t i = 0; r.ok() && i < count; ++i) p->read_name(r);
            };
            if (me) read_categories();
            n = r.i32();
            if (n < 0 || n > 65536) r.fail();
            for (int32_t i = 0; r.ok() && i < n; ++i) {
                Name cn = p->read_name(r);
                c->component_defaults.emplace_back(cn, obj(r.i32()));
            }
            n = r.i32();
            if (n < 0 || n > 4096) r.fail();
            for (int32_t i = 0; r.ok() && i < n; ++i) {
                Object* ic = obj(r.i32());
                c->interfaces.emplace_back(ic, obj(r.i32()));
            }
            if (me) read_categories();
            else c->dll_bind_name = p->read_name(r);
            c->cdo = obj(r.i32());
            ++stats_.classes;
            break;
        }
        default: break;
        }
    }
    if (!r.ok() || r.remaining() != 0) {
        char buf[160];
        std::snprintf(buf, sizeof buf, ": body parse %s (pos %llu of %llu)%s%s",
                      r.ok() ? "left bytes" : "failed",
                      static_cast<unsigned long long>(r.pos()),
                      static_cast<unsigned long long>(r.size()),
                      why.empty() ? "" : ": ", why.c_str());
        error(o->path() + buf);
        return false;
    }
    o->parsed = true;
    return true;
}

void Linker::parse_fields() {
    for (size_t pi = 0; pi < packages_.size(); ++pi) {
        Package* p = packages_[pi].get();
        auto& L = links_[pi];
        for (size_t e = 0; e < p->exports().size(); ++e) {
            Object* o = L.exports[e];
            if (!o || o->kind == ObjKind::Object || o->kind == ObjKind::Package) continue;
            if (parse_field(p, e, o)) ++stats_.fields_parsed;
            else ++stats_.fields_failed;
        }
    }
}

// ---------------------------------------------------------------------------
// Layout. The runtime chooses its own offsets (natives are reimplemented
// against them), with UE3's packing rules for consecutive bools.
// ---------------------------------------------------------------------------
static int32_t align_up(int32_t v, int32_t a) { return (v + a - 1) / a * a; }

bool Linker::elem_layout(Property* pr, int depth, int32_t* es, int32_t* ea) {
    const int32_t P = int32_t(sizeof(void*));
    switch (pr->pk) {
    case PropKind::Byte: *es = 1; *ea = 1; break;
    case PropKind::Int:
    case PropKind::Float:
    case PropKind::Bool: *es = 4; *ea = 4; break;
    case PropKind::Name: *es = 8; *ea = 4; break;
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component:
    case PropKind::Map: *es = P; *ea = P; break;
    case PropKind::Interface: *es = 2 * P; *ea = P; break;
    case PropKind::Str:
    case PropKind::Array: *es = P + 8; *ea = P; break;
    case PropKind::Delegate: *es = align_up(P + 8, P); *ea = P; break;
    case PropKind::Struct: {
        auto* st = pr->ref && pr->ref->kind == ObjKind::ScriptStruct
                       ? static_cast<Struct*>(pr->ref) : nullptr;
        if (!st) { error(pr->path() + ": struct type missing"); return false; }
        if (!link_struct(st, depth + 1)) return false;
        *ea = st->min_align;
        *es = align_up(st->props_size, *ea);
        break;
    }
    default: error(pr->path() + ": unknown property kind"); return false;
    }
    return true;
}

// Array inner properties (and map keys/values) are not in any struct's child
// list; give them an element layout at offset 0.
void Linker::link_inner_props() {
    for (Object* o : objects_) {
        if (!o || o->kind != ObjKind::Property) continue;
        auto* pr = static_cast<Property*>(o);
        if (pr->pk != PropKind::Array && pr->pk != PropKind::Map) continue;
        for (Object* in : {pr->ref, pr->pk == PropKind::Map ? pr->ref2 : nullptr}) {
            if (!in || in->kind != ObjKind::Property) continue;
            auto* ip = static_cast<Property*>(in);
            if (ip->elem_size) continue;
            int32_t es = 0, ea = 1;
            if (!elem_layout(ip, 0, &es, &ea)) continue;
            ip->offset = 0;
            ip->elem_size = es;
            if (ip->pk == PropKind::Bool) ip->bool_mask = 1;
        }
    }
}

// The fields World::field_stored() answers for. All are scalars of a class.
static bool watched_field(const Struct& owner, const std::string& name) {
    if (name == "LifeSpan" || name == "bStatic" || name == "bTickIsDisabled" ||
        name == "bSkipTickWhenZeroWeight") return true;
    return (name == "bCollideActors" || name == "bWorldGeometry" || name == "CollisionComponent") &&
           owner.path() == "Engine.Actor";
}

// The fields CollisionGeometry::live_instance() reads. A script that stores into
// one part of such a field only names the part, so the parts count as well.
static bool pose_field(const Struct& owner, const std::string& name) {
    if (owner.kind == ObjKind::ScriptStruct) {
        const std::string path = owner.path();
        return path == "Core.Object.Vector" || path == "Core.Object.Rotator";
    }
    static const std::unordered_set<std::string> actor{"Location", "Rotation", "DrawScale", "DrawScale3D", "PrePivot"};
    static const std::unordered_set<std::string> component{"Translation", "Rotation", "Scale", "Scale3D",
        "AbsoluteTranslation", "AbsoluteRotation", "AbsoluteScale"};
    return (actor.count(name) && owner.path() == "Engine.Actor") ||
           (component.count(name) && owner.path() == "Engine.PrimitiveComponent");
}

// With bWorldGeometry, the fields by which a projectile finds an actor who is not a pawn.
static bool aim_field(const Struct& owner, const std::string& name) {
    return (name == "bBlockActors" || name == "bProjTarget") && owner.path() == "Engine.Actor";
}

bool Linker::link_struct(Struct* s, int depth) {
    if (s->linked) return true;
    if (depth > 64) { error(s->path() + ": layout recursion"); return false; }
    int32_t size = 0, align = 1;
    if (s->super) {
        if (!link_struct(s->super, depth + 1)) return false;
        size = s->super->props_size;
        align = s->super->min_align;
        s->all_props = s->super->all_props;
    }
    Property* prev_bool = nullptr;
    int guard = 0;
    for (Field* f = s->children; f && guard < 100000; f = f->next, ++guard) {
        if (f->kind != ObjKind::Property) continue;
        auto* pr = static_cast<Property*>(f);
        int32_t es = 0, ea = 1;
        if (!elem_layout(pr, depth, &es, &ea)) return false;
        const bool packable = pr->pk == PropKind::Bool && pr->array_dim == 1 &&
                              !(pr->prop_flags & CPF_Parm);
        if (packable && prev_bool && prev_bool->bool_mask != 0x80000000u) {
            pr->offset = prev_bool->offset;
            pr->bool_mask = prev_bool->bool_mask << 1;
            pr->elem_size = 4;
        } else {
            pr->elem_size = es;
            pr->offset = align_up(size, ea);
            if (pr->pk == PropKind::Bool) pr->bool_mask = 1;
            size = pr->offset + es * pr->array_dim;
            align = std::max(align, ea);
        }
        pr->header = HeaderProperty::None;
        pr->poses = (s->kind == ObjKind::Class || s->kind == ObjKind::ScriptStruct) && pose_field(*s, names().str(pr->name));
        pr->aims = s->kind == ObjKind::Class && aim_field(*s, names().str(pr->name));
        pr->watched = pr->poses || pr->aims || (s->kind == ObjKind::Class && watched_field(*s, names().str(pr->name)));
        const bool pc_object = pr->pk == PropKind::Object && pr->package && pr->package->summary().is_me();
        if ((pr->pk == PropKind::Class || pr->pk == PropKind::Name || pc_object) &&
            pr->outer && pr->outer->path() == "Core.Object") {
            const std::string& field = names().str(pr->name);
            if (pr->pk == PropKind::Class && field == "Class") pr->header = HeaderProperty::Class;
            if (pr->pk == PropKind::Name && field == "Name") pr->header = HeaderProperty::Name;
            if (pc_object && field == "Outer") pr->header = HeaderProperty::Outer;
        }
        prev_bool = packable ? pr : nullptr;
        s->own_props.push_back(pr);
        s->all_props.push_back(pr);
    }
    s->props_size = size;
    s->min_align = align;
    s->linked = true;
    build_prop_index(s);

    if (s->kind == ObjKind::ScriptStruct) {
        auto* ss = static_cast<ScriptStruct*>(s);
        ss->trivial_destroy = true;
        bool contiguous = true;
        int32_t covered = 0;
        for (const Property* p : ss->all_props) {
            ss->trivial_destroy &= !prop_requires_destroy(p);
            bool exact_copy = false;
            switch (p->pk) {
            case PropKind::Byte: exact_copy = p->elem_size == 1; break;
            case PropKind::Int:
            case PropKind::Float: exact_copy = p->elem_size == 4; break;
            case PropKind::Struct: {
                const auto* child = static_cast<const ScriptStruct*>(p->ref);
                exact_copy = child->trivial_copy && p->elem_size == child->props_size;
                break;
            }
            default: break;
            }
            contiguous &= exact_copy && p->offset == covered && p->array_dim > 0;
            covered = p->offset + p->size();
        }
        ss->trivial_copy = contiguous && covered == ss->props_size && covered > 0;
    }

    if (s->kind == ObjKind::Function) {
        auto* fn = static_cast<Function*>(s);
        fn->has_out_parms = false;
        fn->has_owning_locals = false;
        for (Property* pr : s->own_props) {
            const bool out = pr->prop_flags & CPF_OutParm;
            fn->has_out_parms |= out;
            if (!(pr->prop_flags & CPF_ReturnParm) && (!out || (pr->prop_flags & CPF_OptionalParm)))
                fn->has_owning_locals |= prop_requires_destroy(pr);
            if (!(pr->prop_flags & CPF_Parm)) continue;
            ++fn->num_parms;
            fn->parms_size = pr->offset + pr->size();
            if (pr->prop_flags & CPF_ReturnParm) fn->return_prop = pr;
        }
    }
    return true;
}

void Linker::link_structs() {
    for (Object* o : objects_) {
        if (!o) continue;
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
            o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
            auto* s = static_cast<Struct*>(o);
            if (s->parsed && !s->linked) link_struct(s);
        }
    }
    // The field vectors were grown by push_back while the graph was built;
    // give the spare capacity back (own_props/all_props are read at runtime,
    // so they keep their contents, just not the doubling slack).
    for (Object* o : objects_) {
        if (!o) continue;
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
            o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
            auto* s = static_cast<Struct*>(o);
            s->own_props.shrink_to_fit();
            s->all_props.shrink_to_fit();
            if (s->script.capacity() > s->script.size()) s->script.shrink_to_fit();
            if (o->kind == ObjKind::Class || o->kind == ObjKind::State) {
                auto* st = static_cast<State*>(o);
                st->func_map.shrink_to_fit();
                st->funcs.rehash(0);
            }
            if (o->kind == ObjKind::Class) {
                auto* c = static_cast<Class*>(o);
                c->component_defaults.shrink_to_fit();
                c->interfaces.shrink_to_fit();
            }
        } else if (o->kind == ObjKind::Enum) {
            static_cast<Enum*>(o)->values.shrink_to_fit();
        }
    }
}

void Linker::build_function_tables() {
    for (Object* o : objects_) {
        if (!o) continue;
        if (o->kind == ObjKind::Function) {
            auto* fn = static_cast<Function*>(o);
            if (fn->outer && (fn->outer->kind == ObjKind::State || fn->outer->kind == ObjKind::Class))
                static_cast<State*>(fn->outer)->funcs[name_key(fn->name)] = fn;
            if ((fn->func_flags & FUNC_Native) && fn->inative != 0) {
                auto it = natives_.find(fn->inative);
                if (it != natives_.end() && it->second != fn)
                    error("native index " + std::to_string(fn->inative) + " shared by " +
                          it->second->path() + " and " + fn->path());
                else
                    natives_[fn->inative] = fn;
            }
        }
    }
}

Function* Linker::find_function(const Class* cls, Name name) const {
    for (const Class* c = cls; c; c = c->super_class()) {
        auto it = c->funcs.find(name_key(name));
        if (it != c->funcs.end()) return it->second;
    }
    return nullptr;
}

bool Linker::link() {
    for (const auto& p : packages_) {
        if (p->summary().is_me() != (profile() == GameProfile::MirrorsEdge)) {
            error("mixed game profiles: " + p->name());
            return false;
        }
    }
    create_shells();
    register_paths();
    create_intrinsics();
    resolve_imports();
    resolve_classes();
    parse_fields();
    link_structs();
    link_inner_props();
    build_function_tables();
    by_path_.compact();
    last_outer_ = last_child_ = nullptr;
    ++binding_revision_;
    return true;
}

namespace {

uint64_t object_struct_bytes(const Object* o) {
    switch (o->kind) {
    case ObjKind::Class: return sizeof(Class);
    case ObjKind::ScriptStruct: return sizeof(ScriptStruct);
    case ObjKind::State: return sizeof(State);
    case ObjKind::Function: return sizeof(Function);
    case ObjKind::Enum: return sizeof(Enum);
    case ObjKind::Const: return sizeof(Const);
    case ObjKind::Property: return sizeof(Property);
    default: return sizeof(Object);
    }
}

// Heap bytes of a std::string after the small-string buffer: libstdc++ keeps 15
// characters inline, libc++ 22. The host (libc++) therefore reports a few bytes
// less for the same text than the Vita build; the residual in the heap sample
// covers the difference.
uint64_t string_heap_bytes(const std::string& s) {
    return s.capacity() >= 32 ? uint64_t(s.capacity()) + 1 : 0;
}

// Bytes held by the Str/Array payloads inside one property value. ScriptArray::max
// is the allocated element capacity, so max * stride is the block array_resize()
// handed to realloc. Str elements inside arrays and structs are walked too, so a
// nested value cannot hide from the count. Depth is bounded like the parsers.
uint64_t value_storage_bytes(const Property* p, const uint8_t* v, int depth) {
    if (!p || !v || depth > 8) return 0;
    switch (p->pk) {
    case PropKind::Str: {
        ScriptArray a;
        std::memcpy(&a, v, sizeof a);
        return a.data && a.max > 0 ? uint64_t(a.max) : 0;
    }
    case PropKind::Array: {
        ScriptArray a;
        std::memcpy(&a, v, sizeof a);
        const Property* in = prop_inner(p);
        if (!a.data || !in) return 0;
        const int32_t stride = prop_element_stride(in);
        uint64_t total = a.max > 0 && stride > 0 ? uint64_t(a.max) * uint64_t(stride) : 0;
        if (in->pk == PropKind::Str || in->pk == PropKind::Struct) {
            for (int32_t i = 0; i < a.num && stride > 0; ++i)
                total += value_storage_bytes(in, static_cast<const uint8_t*>(a.data) +
                                                     size_t(i) * size_t(stride), depth + 1);
        }
        return total;
    }
    case PropKind::Struct: {
        const Struct* s = prop_struct_type(p);
        if (!s) return 0;
        uint64_t total = 0;
        for (const Property* sub : s->all_props) {
            if (!sub || sub->offset < 0) continue;
            const int32_t stride = prop_element_stride(sub);
            for (int32_t i = 0; i < std::max(sub->array_dim, 1) && stride > 0; ++i)
                total += value_storage_bytes(sub, v + sub->offset + size_t(i) * size_t(stride),
                                             depth + 1);
        }
        return total;
    }
    default:
        return 0;
    }
}

uint64_t value_storage_bytes_for(const Struct* cls, const uint8_t* value) {
    if (!cls || !value) return 0;
    uint64_t total = 0;
    for (const Property* sub : cls->all_props) {
        if (!sub || sub->offset < 0) continue;
        const int32_t stride = prop_element_stride(sub);
        for (int32_t i = 0; i < std::max(sub->array_dim, 1) && stride > 0; ++i)
            total += value_storage_bytes(sub, value + sub->offset + size_t(i) * size_t(stride), 0);
    }
    return total;
}

}  // namespace

MemoryReport Linker::memory_report() const {
    MemoryReport r;
    std::map<std::string, MemoryReport::Row> rows;
    auto row = [&](const std::string& name) -> MemoryReport::Row& {
        auto it = rows.find(name);
        if (it != rows.end()) return it->second;
        MemoryReport::Row fresh;
        fresh.package = name;
        return rows.emplace(name, fresh).first->second;
    };

    for (const auto& p : packages_) {
        if (!p) continue;
        const Package::Memory m = p->memory();
        r.package_images += m.image;
        r.package_tables += m.tables;
        r.package_bodies += m.bodies + m.blob + m.prepared + m.retained_native;
        r.package_scratch += m.scratch;
        MemoryReport::Row& pr = row(p->name());
        pr.tables += m.tables;
        pr.bodies += m.bodies + m.body_slots + m.blob + m.retained_native;
        pr.scratch += m.scratch;
    }
    const std::string runtime_name = "<runtime>";
    std::vector<const Object*> all(objects_.begin(), objects_.end());
    for (const auto& shim : shims_) all.push_back(shim.get());
    for (const Object* o : all) {
        if (!o) continue;
        const std::string pkg = o->package ? o->package->name() : runtime_name;
        MemoryReport::Row& pr = row(pkg);
        const uint64_t structure = object_struct_bytes(o);
        r.object_structs += structure;
        pr.objects += structure;
        ++r.object_count;
        ++pr.object_count;
        if (o->props && o->cls) {
            const uint64_t n = uint64_t(std::max({1, o->props_size, o->cls->props_size}));
            r.property_values += n;
            r.property_buffers++;
            pr.props += n;
            const uint64_t values = value_storage_bytes_for(o->cls, o->props);
            r.value_storage += values;
            pr.values += values;
        }
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State ||
            o->kind == ObjKind::ScriptStruct || o->kind == ObjKind::Function) {
            const auto* s = static_cast<const Struct*>(o);
            r.field_arrays += uint64_t(s->own_props.capacity()) * sizeof(Property*);
            r.field_arrays += uint64_t(s->all_props.capacity()) * sizeof(Property*);
            const uint64_t script = uint64_t(s->script.capacity());
            r.script_bytes += script;
            pr.scripts += script;
        }
        if (o->kind == ObjKind::ScriptStruct) {
            const auto* ss = static_cast<const ScriptStruct*>(o);
            const uint64_t defaults = uint64_t(ss->defaults.capacity());
            r.struct_defaults += defaults;
            pr.defaults += defaults;
        }
        if (o->kind == ObjKind::Class || o->kind == ObjKind::State) {
            const auto* st = static_cast<const State*>(o);
            r.field_arrays += uint64_t(st->func_map.capacity()) * sizeof(std::pair<Name, Object*>);
            r.field_arrays += uint64_t(st->funcs.bucket_count()) * sizeof(void*);
            r.field_arrays += uint64_t(st->funcs.size()) * 3 * sizeof(void*);
        }
        if (o->kind == ObjKind::Class) {
            const auto* c = static_cast<const Class*>(o);
            r.field_arrays +=
                uint64_t(c->component_defaults.capacity()) * sizeof(std::pair<Name, Object*>);
            r.field_arrays +=
                uint64_t(c->interfaces.capacity()) * sizeof(std::pair<Object*, Object*>);
        }
        if (o->kind == ObjKind::Enum) {
            const auto* en = static_cast<const Enum*>(o);
            r.field_arrays += uint64_t(en->values.capacity()) * sizeof(Name);
        }
        if (o->kind == ObjKind::Const) {
            const auto* cn = static_cast<const Const*>(o);
            r.field_arrays += string_heap_bytes(cn->value);
        }
    }

    r.object_slots = shims_.capacity() * sizeof(std::unique_ptr<Class>) +
                     objects_.capacity() * sizeof(Object*) + free_object_ids_.capacity() * sizeof(uint32_t);
    {
        const PathIndex::Memory m = by_path_.memory();
        r.path_text = m.text;
        r.path_slots = m.entries + m.slots + m.duplicates;
        r.path_entries = by_path_.size();
    }
    for (const auto& links : links_) if (links.particles)
        r.particle_images += links.particles->resident() + sizeof(apt::Image) +
                             links.omitted_ids.capacity() * sizeof(uint32_t);
    r.names = names().size();
    r.name_table = names().memory().total();

    for (auto& kv : rows) r.rows.push_back(kv.second);
    return r;
}


size_t PathIndex::remove(const ObjectSet& removed) {
    if (removed.empty()) return 0;
    settle();
    ++revision_;
    size_t found = 0;
    const ObjectSet& dead = removed;
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        if (!e.count) continue;
        Object** list = e.count == 1 ? &e.first : e.more;
        uint32_t live = 0;
        for (uint32_t j = 0; j < e.count; ++j) {
            Object* o = list[j];
            if (dead.count(o)) o->lifetime &= ~(kPathEntry | kManyPaths);
            else list[live++] = o;
        }
        if (live == e.count) continue;
        found += e.count - live;
        if (e.count > 1 && live < 2) {
            Object* last = live ? list[0] : nullptr;
            delete[] list;
            e.first = last;
        }
        e.count = live;
        if (!live) drop(i);
    }
    return found;
}

namespace {

// Only cache offsets within this walk. Preflight and detach must each
// observe current references, including mutations by destruction callbacks.
bool visit_metadata(const Linker& lk, Object* o, ReferenceCleaner& layout,
                    const ReferenceCleaner::Visitor& visit) {
    visit(o->outer);
    visit(o->cls);
    visit(o->archetype);
    if (o->props && o->cls) layout.visit(o->cls, o->props, visit);
    for (auto* frame = o->state; frame; frame = frame->next_owner) {
        visit(frame->state);
        visit(frame->node);
        for (const auto& saved : frame->stack) {
            visit(saved.state);
            visit(saved.node);
        }
    }
    if (!o->is_field()) return true;
    visit(static_cast<Field*>(o)->next);
    if (o->kind == ObjKind::Property) {
        auto* p = static_cast<Property*>(o);
        visit(p->ref);
        visit(p->ref2);
        return true;
    }
    if (o->kind == ObjKind::Enum || o->kind == ObjKind::Const) return true;
    auto* s = static_cast<Struct*>(o);
    visit(s->super);
    visit(s->children);
    for (auto* p : s->own_props) visit(p);
    for (auto* p : s->all_props) visit(p);
    for (const auto& slot : s->prop_index) visit(slot.prop);
    if (o->kind == ObjKind::ScriptStruct) {
        const auto& buf = static_cast<ScriptStruct*>(s)->defaults;
        if (!buf.empty()) layout.visit(s, buf.data(), visit);
    } else if (o->kind == ObjKind::Function) {
        visit(static_cast<Function*>(s)->return_prop);
    } else {
        auto* state = static_cast<State*>(s);
        for (const auto& f : state->func_map) visit(f.second);
        for (const auto& f : state->funcs) visit(f.second);
        if (o->kind == ObjKind::Class) {
            auto* c = static_cast<Class*>(s);
            visit(c->within);
            visit(c->cdo);
            for (const auto& entry : c->component_defaults) visit(entry.second);
            for (const auto& entry : c->interfaces) {
                visit(entry.first);
                visit(entry.second);
            }
        }
    }
    if (s->script.empty()) return true;
    ScriptVisitor visitor;
    bool valid = true;
    visitor.on_object_ref = [&](int32_t, uint32_t id) {
        Object* ref = lk.object(id);
        if (id && !ref) valid = false;
        visit(ref);
    };
    return walk_script(*s, visitor, nullptr) && valid;
}

bool detach_error(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

// What plays in a level is not metadata, wherever a default points to it, and
// neither are its parts. It is cleaned like every survivor, so nothing behind
// it is required.
struct Playing {
    const Class* actor, *level, *sequence, *world;
    explicit Playing(const Linker& lk)
        : actor(lk.find_class("Engine.Actor")), level(lk.find_class("Engine.Level")),
          sequence(lk.find_class("Engine.SequenceObject")), world(lk.find_class("Engine.World")) {}
    bool operator()(const Object* o) const {
        if (!o->id) return true;
        if (o->kind != ObjKind::Object) return false;
        // Sequence templates beneath a CDO need not have archetype flags.
        bool plays = false;
        for (; o; o = o->outer) {
            if (o->flags & RF_ClassDefaultObject) return false;
            if (plays) continue;
            if (o->flags & RF_ArchetypeObject) return false;
            plays = o->is_a(actor) || o->is_a(level) || o->is_a(sequence) || o->is_a(world);
        }
        return plays;
    }
};

}  // namespace

struct Linker::FieldIndex {
    explicit FieldIndex(const Linker& lk) : plays(lk) {}
    const Playing plays;  // Permanent class pointers, also used on the store barrier.
    struct Group {
        std::vector<Package*> providers;
        std::vector<Object*> exits;
    };
    struct Bounds {
        std::vector<Package*> targets;
        bool open = false;
    };
    std::unordered_map<Package*, Bounds> bounds;
    std::vector<bool> synthetic;
    std::vector<Group> groups;
    std::vector<uint8_t> member;
    uint32_t mask(uint32_t id) const {
        return id < member.size() && member[id] ? 1u << (member[id] - 1) : 0;
    }
};

// Everything that classes require: a different provider's script or defaults
// can require an asset in a package even without an import by path.
struct Linker::MetadataWalk {
    struct Edge { const Object* from; const Object* to; };
    enum : uint8_t { kUnseen, kRequired, kPlaying };
    std::vector<uint8_t> state;      // by slot, fields left out: all of them are required
    std::vector<uint8_t> packages;   // by link slot: has a required object that is no field
    std::unordered_map<const Package*, Edge> playing;  // found in a level, and from where
    std::string error;
    bool unsure = false;             // near walk: an object it did not follow may be required
    bool requires(const Object* o) const { return o->is_field() || state[o->id] == kRequired; }
};

Linker::MetadataRoots Linker::metadata_roots(const PackageLinks& links) const {
    MetadataRoots roots;
    if (!links.has_fields && !links.has_defaults) return roots;
    ReferenceCleaner layout;
    std::unordered_set<Object*> found;
    const ReferenceCleaner::Visitor add = [&](Object* o) {
        if (o && !o->is_field() && found.insert(o).second) roots.objects.push_back(o);
    };
    for (Object* o : links.exports) {
        if (!o) continue;
        if (o->is_field()) {
            ++roots.fields;
            if (!o->parsed && !roots.unparsed) roots.unparsed = o;
            if (visit_metadata(*this, o, layout, add)) continue;
            roots.error = "invalid metadata bytecode: " + o->path();
            break;
        }
        // Default subobjects need not occur in the tagged property list.
        for (auto* owner = o; owner && owner->kind == ObjKind::Object; owner = owner->outer) {
            if (owner->flags & RF_ClassDefaultObject) {
                add(o);
                break;
            }
        }
    }
    return roots;
}

void Linker::index_code(const std::vector<std::string>& levels) {
    ArrivalZone zone(ArrivalPhase::Detach);
    for (size_t i = 0; i < packages_.size(); ++i) {
        auto& link = links_[i];
        if (link.permanent || std::find(levels.begin(), levels.end(), packages_[i]->name()) != levels.end()) continue;
        link.code = metadata_roots(link);
        link.code_read = link.permanent = true;
    }
}

// Fields are immutable after linking, except that a reference to a level
// can be cleared. Collapse cycles of permanent fields once, leaving every
// other target (including defaults) for the live walk.
void Linker::index_fields() {
    field_index_.reset();
    if (!uses_index() || profile() != GameProfile::MirrorsEdge) return;
    auto index = std::make_unique<FieldIndex>(*this);
    const auto& plays = index->plays;
    struct Node { uint32_t first = 0, order = 0, low = 0; };
    std::vector<Node> nodes(objects_.size() + 1);
    std::vector<uint32_t> edges;
    ReferenceCleaner layout;
    // Keep an upper bound on the providers reachable from ANY object of
    // a permanent package. Include synthetic objects along the way. Read
    // the field bytecode only once for both the bound and the graph.
    std::vector<uint32_t> marked(objects_.size());
    index->synthetic.resize(objects_.size());
    std::vector<Object*> synthetic;
    Package* pkg = nullptr;
    FieldIndex::Bounds* bound = nullptr;
    bool fixed = false;
    const ReferenceCleaner::Visitor edge = [&](Object* ref) {
        if (!ref || !ref->id) return;  // Playing excludes objects without slots.
        if (ref->package && !links_[ref->package->link_slot_].permanent) {
            bound->open = true;
            fixed = false;
            return;
        }
        if (fixed) edges.push_back(ref->id);
        if (ref->package == pkg || marked[ref->id] == pkg->link_slot_ + 1) return;
        marked[ref->id] = uint32_t(pkg->link_slot_ + 1);
        if (!ref->package) {
            synthetic.push_back(ref);
            index->synthetic[ref->id] = true;
        } else if (std::find(bound->targets.begin(), bound->targets.end(), ref->package) == bound->targets.end()) {
            bound->targets.push_back(ref->package);
        }
    };
    for (size_t id = 1; id < objects_.size(); ++id) {
        auto* o = objects_[id];
        nodes[id].first = uint32_t(edges.size());
        if (!o || !o->package || !links_[o->package->link_slot_].permanent || plays(o)) continue;
        if (pkg != o->package) {
            pkg = o->package;
            bound = &index->bounds[pkg];
        }
        fixed = o->is_field() && !o->props && !o->state;
        if ((o->lifetime & kHolder) || !visit_metadata(*this, o, layout, edge)) {
            bound->open = true;
            fixed = false;
        }
        if (!fixed) edges.resize(nodes[id].first);
        fixed = false;
        while (!synthetic.empty()) {
            auto* ref = synthetic.back();
            synthetic.pop_back();
            if ((ref->lifetime & kHolder) || !visit_metadata(*this, ref, layout, edge)) bound->open = true;
        }
    }
    nodes.back().first = uint32_t(edges.size());

    std::vector<uint32_t>().swap(marked);

    // Iterative Tarjan. A Vita thread cannot recurse through the field
    // graph. An off-stack vertex has order UINT32_MAX and cannot lower low.
    struct Cursor { uint32_t id, next; };
    std::vector<Cursor> dfs;
    std::vector<uint32_t> stack;
    uint32_t order = 0;
    auto push = [&](uint32_t id) {
        nodes[id].order = nodes[id].low = ++order;
        stack.push_back(id);
        dfs.push_back({id, nodes[id].first});
    };
    index->member.resize(objects_.size());
    for (uint32_t start = 1; start < objects_.size(); ++start) {
        if (nodes[start].order || nodes[start].first == nodes[start + 1].first) continue;
        push(start);
        while (!dfs.empty()) {
            auto& at = dfs.back();
            auto& node = nodes[at.id];
            if (at.next != nodes[at.id + 1].first) {
                const auto ref = edges[at.next++];
                if (!nodes[ref].order) push(ref);
                else node.low = std::min(node.low, nodes[ref].order);
                continue;
            }
            const auto root = at.id;
            dfs.pop_back();
            if (!dfs.empty()) {
                auto& parent = nodes[dfs.back().id];
                parent.low = std::min(parent.low, node.low);
            }
            if (node.low != node.order) continue;
            size_t first = stack.size();
            do { nodes[stack[--first]].order = UINT32_MAX; } while (stack[first] != root);
            // Small components need no persistent storage. The per-scan
            // mask has one bit per indexed component.
            if (stack.size() - first >= 256 && index->groups.size() < 32) {
                auto& group = index->groups.emplace_back();
                const auto label = uint8_t(index->groups.size());
                for (auto k = first; k < stack.size(); ++k) index->member[stack[k]] = label;
                std::vector<uint8_t> added(objects_.size()), providers(packages_.size());
                for (auto k = first; k < stack.size(); ++k) {
                    const auto id = stack[k];
                    auto* pkg = objects_[id]->package;
                    if (!providers[pkg->link_slot_]) group.providers.push_back(pkg);
                    providers[pkg->link_slot_] = 1;
                    for (auto e = nodes[id].first; e < nodes[id + 1].first; ++e) {
                        const auto ref = edges[e];
                        if (index->member[ref] == label || added[ref]) continue;
                        added[ref] = 1;
                        group.exits.push_back(objects_[ref]);
                    }
                }
            }
            stack.resize(first);
        }
    }
    if (!index->groups.empty()) field_index_ = std::move(index);
}

void Linker::note_foreign_code(size_t index) const {
    auto& code = links_[index].code;
    code.foreign = std::any_of(code.objects.begin(), code.objects.end(), [&](const Object* o) {
        return (o->lifetime & kMayLeave) && o->package != packages_[index].get();
    });
}

const Linker::MetadataRoots& Linker::code_roots(size_t index) const {
    const auto& link = links_[index];
    if (!link.code_read) {
        link.code = metadata_roots(link);
        link.code_read = true;
        note_foreign_code(index);
    } else if (collector_ == Collector::Check && !link.permanent) {
        const auto now = metadata_roots(link);
        if (now.error != link.code.error || now.fields != link.code.fields ||
            std::unordered_set<Object*>(now.objects.begin(), now.objects.end()) !=
                std::unordered_set<Object*>(link.code.objects.begin(), link.code.objects.end()))
            throw std::logic_error("ME_GC=check: the code of " + packages_[index]->name() + " names other objects");
    }
    return link.code;
}

// The walk, kept to the packages in `near`. A path into one of them starts at
// a root of its own or comes through an object of another package, and every
// such object is a holder. A class default or a field among the holders is
// required, what plays is not. Any other makes the answer unsure.
std::shared_ptr<const Linker::MetadataWalk> Linker::walk_near(const std::vector<uint8_t>& near) const {
    ++stats_.near_walks;
    auto walk = std::make_shared<MetadataWalk>();
    walk->state.resize(objects_.size());
    walk->packages.resize(packages_.size());
    const Playing plays(*this);
    ReferenceCleaner own;
    ReferenceCleaner& layouts = unload_slow ? own : holder_layouts_;
    std::vector<Object*> work;
    const Object* from = nullptr;
    const auto home = [](const Object* o) {
        while (o && !o->id) o = o->outer;
        return o ? o->package : nullptr;
    };
    const auto is_near = [&](const Package* p) { return p && near[p->link_slot_]; };
    const auto pin = [&](Object* o, const Package* package) {
        if (o->id && walk->state[o->id]) return;
        if (plays(o)) {
            if (o->id) walk->state[o->id] = MetadataWalk::kPlaying;
            walk->playing.try_emplace(package, MetadataWalk::Edge{from, o});
            return;
        }
        walk->state[o->id] = MetadataWalk::kRequired;
        work.push_back(o);
    };
    // Which other packages the pins may hold: too many here cost a second
    // look in field_split and change nothing.
    for (size_t i = 0; i < packages_.size(); ++i)
        walk->packages[i] = links_[i].has_defaults && !links_[i].has_fields;
    bool root = false;
    const Package* owner = nullptr;
    const ReferenceCleaner::Visitor held = [&](Object* o) {
        if (!o || o->is_field() || !(o->lifetime & kMayLeave)) return;
        const Package* package = home(o);
        if (!package || package == owner) return;
        if (!is_near(package)) walk->packages[package->link_slot_] |= !plays(o);
        else if (root) pin(o, package);
        else walk->unsure = true;
    };
    for (Object* o : holders_) {
        if ((o->lifetime & kLeft) || plays(o)) continue;
        owner = o->package;
        if (is_near(owner)) continue;
        root = o->is_field();
        for (const auto* outer = o; !root && outer; outer = outer->outer)
            root = (outer->flags & RF_ClassDefaultObject) != 0;
        from = o;
        if (!visit_metadata(*this, o, layouts, held)) walk->error = "invalid metadata bytecode: " + o->path();
    }
    from = nullptr;
    for (size_t i = 0; i < packages_.size(); ++i) {
        if (!near[i]) continue;
        const auto& roots = code_roots(i);
        for (auto* o : roots.objects)
            if (const auto* package = home(o); is_near(package)) pin(o, package);
        if (walk->error.empty()) walk->error = roots.error;
    }
    const ReferenceCleaner::Visitor inside = [&](Object* o) {
        if (!o || o->is_field()) return;
        if (const auto* package = home(o); is_near(package)) pin(o, package);
        else if (package && (o->lifetime & kMayLeave)) walk->packages[package->link_slot_] |= !plays(o);
    };
    while (!work.empty() && walk->error.empty()) {
        Object* o = work.back();
        work.pop_back();
        from = o;
        visit_metadata(*this, o, layouts, inside);
    }
    return walk;
}

// What metadata requires of one package. Looks near it first, then in every
// package that can leave, and only then everywhere.
std::shared_ptr<const Linker::MetadataWalk> Linker::walk_for(size_t index) const {
    if (shared_walk_ && (shared_index_ == SIZE_MAX || shared_index_ == index)) return shared_walk_;
    std::shared_ptr<const MetadataWalk> walk;
    if (uses_index()) {
        std::vector<uint8_t> near(packages_.size());
        size_t reach = index;
        near[index] = 1;
        // The second question of a plan gets the answer for all the others.
        if (!shared_walk_) walk = walk_near(near);
        if (!walk || walk->unsure) {
            reach = SIZE_MAX;
            for (size_t i = 0; i < packages_.size(); ++i) near[i] = links_[i].may_leave;
            if (near[index]) walk = walk_near(near);
        }
        if (walk && walk->unsure) walk = nullptr;
        if (walk && collector_ == Collector::Check) compare_walks(*walk, near);
        if (walk && shared_preflights_) {
            shared_walk_ = walk;
            shared_index_ = reach;
        }
    }
    return walk ? walk : walk_metadata();
}

void Linker::compare_walks(const MetadataWalk& walk, const std::vector<uint8_t>& near) const {
    const auto all = walk_metadata();
    auto differs = [&](const std::string& what) {
        throw std::logic_error("ME_GC=check: the walk near a level differs from the full one: " + what);
    };
    if (walk.error != all->error) differs(walk.error + " / " + all->error);
    for (size_t i = 0; i < packages_.size(); ++i) {
        if (all->packages[i] && !walk.packages[i] && !near[i] && links_[i].may_leave && !links_[i].has_fields)
            differs("holds " + packages_[i]->name());
        if (!near[i]) continue;
        if (walk.playing.count(packages_[i].get()) != all->playing.count(packages_[i].get()))
            differs("plays in " + packages_[i]->name());
        for (const Object* o : links_[i].exports)
            if (o && walk.requires(o) != all->requires(o)) differs(o->path());
    }
}

std::shared_ptr<const Linker::MetadataWalk> Linker::walk_metadata() const {
    ++stats_.metadata_walks;
    auto walk = std::make_shared<MetadataWalk>();
    walk->state.resize(objects_.size());
    walk->packages.resize(packages_.size());
    const Playing plays(*this);
    ReferenceCleaner layouts;
    std::vector<Object*> work;
    const Object* from = nullptr;
    const ReferenceCleaner::Visitor pin = [&](Object* o) {
        if (!o || o->is_field() || (o->id && walk->state[o->id])) return;
        if (plays(o)) {
            if (o->id) walk->state[o->id] = MetadataWalk::kPlaying;
            const Object* owner = o;
            while (owner && !owner->id) owner = owner->outer;
            if (owner && owner->package) walk->playing.try_emplace(owner->package, MetadataWalk::Edge{from, o});
            return;
        }
        walk->state[o->id] = MetadataWalk::kRequired;
        if (o->package) walk->packages[o->package->link_slot_] = 1;
        work.push_back(o);
    };
    for (size_t i = 0; i < links_.size(); ++i) {
        const auto& roots = code_roots(i);
        for (auto* o : roots.objects) pin(o);
        if (walk->error.empty()) walk->error = roots.error;
    }
    for (const auto* o : placeholders_) if (o->is_field()) pin(o->outer);
    while (!work.empty() && walk->error.empty()) {
        Object* o = work.back();
        work.pop_back();
        from = o;
        const auto* code = o->cls ? o->cls->package : nullptr;
        visit_metadata(*this, o, code && links_[code->link_slot_].permanent ? code_layouts_ : layouts, pin);
    }
    if (shared_preflights_) {
        shared_walk_ = walk;
        shared_index_ = SIZE_MAX;
    }
    return walk;
}

// What makes the package safe to detach, or null with the reason.
std::shared_ptr<const Linker::MetadataWalk> Linker::detach_walk(size_t index, size_t* fields,
                                                                std::string* error) const {
    ArrivalZone zone(ArrivalPhase::Detach);
    const auto& package = *packages_[index];
    auto refuse = [&](const std::string& why) {
        detach_error(error, why);
        return nullptr;
    };
    const auto& code = code_roots(index);
    if (fields) *fields = code.fields;
    if (code.unparsed) return refuse("unparsed field: " + code.unparsed->path());
    if (!code.fields) return refuse("no field exports: " + package.name());
    auto walk = walk_for(index);
    if (!walk->error.empty()) return refuse(walk->error);
    if (const auto it = walk->playing.find(&package); it != walk->playing.end())
        return refuse("unsafe metadata reference from " +
            (it->second.from ? it->second.from->path() : std::string("code")) + " to " + it->second.to->path());
    return walk;
}

bool Linker::field_split(size_t index, FieldDetach& split, DependencyScan* dependencies,
                         std::string* error) const {
    const auto walk = detach_walk(index, &split.fields, error);
    if (!walk) return false;
    ArrivalZone zone(ArrivalPhase::Detach);
    const auto& package = *packages_[index];
    const auto& exports = links_[index].exports;
    if (!unload_slow) split.removable.reserve(exports.size());
    for (auto* o : exports)
        if (o) (walk->requires(o) ? split.pinned : split.removable).insert(o);

    // The walk above protects incoming references to this package. Only
    // outgoing edges of its actual pins justify holding other packages, and
    // only one that may leave, has no classes and is not held yet.
    bool open = false;
    for (size_t i = 0; dependencies && i < packages_.size(); ++i)
        open |= i != index && walk->packages[i] && !links_[i].permanent && !links_[i].has_fields &&
                !links_[i].metadata_dependency;
    if (open) dependencies->begin(*this, package, split.pinned);
    return true;
}

void Linker::DependencyScan::begin(const Linker& lk, const Package& from, const ObjectSet& pins) {
    package = &from;
    revision = lk.binding_revision();
    seen.resize(lk.objects().size());
    const Playing plays = lk.field_index_ ? lk.field_index_->plays : Playing(lk);
    for (auto* o : pins) {
        if (plays(o)) continue;
        seen[o->id] = 1;
        work.push_back(o);
    }
}

bool Linker::DependencyScan::step(const Linker& lk, size_t allowance, uint64_t deadline, bool indexed) {
    if (!package) return true;
    if (revision != lk.binding_revision()) throw std::logic_error("providers changed during detach");
    ArrivalZone zone(ArrivalPhase::Detach);
    const auto* index = indexed && lk.uses_index() ? lk.field_index_.get() : nullptr;
    const Playing plays = index ? index->plays : Playing(lk);
    // The live walk proves a lower bound. Once every possible outgoing
    // package of every reached permanent provider has actually been seen,
    // none of their remaining instances can add a provider. We still visit
    // all local pins, synthetic objects and nonpermanent providers.
    size_t tested = SIZE_MAX;
    bool closed = false;
    const auto covered = [&](Package* pkg) {
        if (!index || !pkg || pkg == package || !index->bounds.count(pkg)) return false;
        if (tested != providers.size()) {
            tested = providers.size();
            closed = true;
            for (auto* dep : providers) {
                const auto it = index->bounds.find(dep);
                if (it == index->bounds.end()) continue;
                if (it->second.open || std::any_of(it->second.targets.begin(), it->second.targets.end(),
                        [&](Package* p) { return !providers.count(p); })) {
                    closed = false;
                    break;
                }
            }
        }
        return closed;
    };
    ReferenceCleaner::Visitor hold = [&](Object* o) {
        if (!o || (o->id && seen[o->id]) || (index && (expanded & index->mask(o->id))) || plays(o)) return;
        seen[o->id] = 1;
        if (o->package && o->package != package) providers.insert(o->package);
        work.push_back(o);
        // Visit the large code components first to establish that bound.
        if (index && !index->mask(o->id) && work.size() > 1) std::swap(work.front(), work.back());
    };
    while (!work.empty() && allowance) {
        auto* o = work.back();
        work.pop_back();
        if (covered(o->package)) continue;
        if (const auto mask = index ? index->mask(o->id) : 0) {
            if (expanded & mask) continue;
            expanded |= mask;
            const auto& group = index->groups[index->member[o->id] - 1];
            for (auto* dep : group.providers) if (dep != package) providers.insert(dep);
            for (auto* exit : group.exits) hold(exit);
        } else if (!visit_metadata(lk, o, layouts, hold))
            throw std::runtime_error("invalid dependency bytecode: " + o->path());
        --allowance;
        ++visited;
        if (deadline && !(visited % 16) && activation_clock() >= deadline) break;
    }
    return work.empty();
}

bool Linker::can_detach(const std::string& name, std::string* error) const {
    for (size_t i = 0; i < packages_.size(); ++i) {
        if (packages_[i]->name() != name || links_[i].detached) continue;
        const auto walk = detach_walk(i, nullptr, error);
        if (!walk) return false;
        for (const auto* o : links_[i].exports) if (o && !walk->requires(o)) return true;
        return detach_error(error, "no removable exports: " + name);
    }
    return detach_error(error, "no active package: " + name);
}

namespace {

bool receipt(const Package& p, uint64_t& value) {
    // A whole package is megabytes of card reads. See same_source.
    CacheHash hash;
    if (!p.bytes().empty()) {
        hash.update(p.bytes().data(), p.bytes().size());
    } else {
        // Prefer the handle supplying the bodies. A released package needs a
        // temporary handle. Both paths keep the read buffer off the Vita stack.
        std::unique_ptr<PackageFile> reopened;
        if (p.released()) {
            reopened = PackageFile::open(p.source_path(), nullptr);
            if (!reopened || reopened->size() != p.file_size()) return false;
        }
        std::vector<uint8_t> buffer(64 * 1024);
        for (uint64_t offset = 0; offset < p.file_size(); ) {
            const auto count = size_t(std::min<uint64_t>(buffer.size(), p.file_size() - offset));
            const bool read = reopened ? reopened->read(offset, buffer.data(), count)
                                       : p.read_range(offset, buffer.data(), count);
            if (!read) return false;
            hash.update(buffer.data(), count);
            offset += count;
        }
    }
    value = hash.digest();
    return true;
}

bool same_tables(const Package& a, const Package& b) {
    if (a.file_size() != b.file_size() || a.summary().guid != b.summary().guid ||
        a.summary().version != b.summary().version || a.summary().licensee != b.summary().licensee ||
        a.name_map() != b.name_map() || a.imports().size() != b.imports().size() ||
        a.exports().size() != b.exports().size()) return false;
    for (size_t i = 0; i < a.imports().size(); ++i) {
        const auto& x = a.imports()[i];
        const auto& y = b.imports()[i];
        if (x.class_package != y.class_package || x.class_name != y.class_name ||
            x.outer != y.outer || x.name != y.name) return false;
    }
    for (size_t i = 0; i < a.exports().size(); ++i) {
        const auto& x = a.exports()[i];
        const auto& y = b.exports()[i];
        if (x.class_index != y.class_index || x.super_index != y.super_index ||
            x.outer != y.outer || x.name != y.name || x.archetype != y.archetype ||
            x.object_flags != y.object_flags || x.serial_size != y.serial_size ||
            x.serial_offset != y.serial_offset || x.export_flags != y.export_flags) return false;
    }
    return true;
}

#ifdef __vita__
bool g_source_dates = true;
#else
bool g_source_dates = false;
#endif

// Same bytes behind both images. A trusted file that was not written since
// needs no read. Anything else compares the whole content.
bool same_source(const Package& held, const Package& incoming, uint64_t& receipt_of_held) {
    const auto& version = held.source_version();
    const bool from_file = version != FileVersion{};
    if (g_source_dates && from_file && version == incoming.source_version() &&
        held.source_path() == incoming.source_path()) return true;
    if (!receipt_of_held) {
        // The content is still the one that was linked only while the file is.
        FileVersion now{};
        if (!from_file || !file_version(held.source_path(), now) || now != version ||
            !receipt(held, receipt_of_held)) return false;
    }
    uint64_t hash = 0;
    return receipt(incoming, hash) && hash == receipt_of_held;
}

// Only missing instances are decoded. Startup instantiation would overwrite
// live configured CDOs. Read from the incoming image, but resolve every index
// through the original package and its temporarily staged export table.
bool restore_instance(Linker& lk, Package& image, Object* o, std::vector<Object*>& holders, int depth = 0) {
    if (!o || o->id || o->props || o->kind != ObjKind::Object || !o->cls ||
        !o->cls->linked || o->cls->intrinsic) return true;
    if (depth > 40 || (o->flags & RF_ClassDefaultObject)) return false;
    Object* base = o->archetype;
    if (base && base->package == o->package && !restore_instance(lk, image, base, holders, depth + 1))
        return false;
    if (!base || !base->props) base = o->cls->cdo;
    Reader body = image.export_reader(size_t(o->export_index));
    if (image.summary().has_state_frame(o->flags)) {
        const auto node = body.i32();
        body.skip(12 + image.summary().latent_bytes());
        const auto count = body.i32();
        if (!body.ok() || count < 0 || count > 4096) return false;
        body.skip(size_t(count) * 12 + (node ? 4 : 0));
    }
    body.skip(4);  // NetIndex
    if (!body.ok()) return false;
    const int size = o->cls->props_size;
    o->props = static_cast<uint8_t*>(std::calloc(size_t(std::max(size, 1)), 1));
    if (!o->props) return false;
    o->props_size = size;
    // Match startup's PC component layout, including an empty tag list
    // immediately following the template reference.
    const bool component = o->is_a(lk.find_class("Core.Component"));
    bool used = false;
    const size_t prefix = o->outer && (o->outer->flags & RF_ClassDefaultObject) ? 12 : 4;
    for (int attempt = component ? -1 : 0; attempt <= 4; ++attempt) {
        const size_t skip = attempt < 0 ? prefix : size_t(attempt) * 4;
        if (body.pos() + skip > body.size()) continue;
        Reader r = body;
        r.skip(skip);
        if (attempt > 0) {
            if (!o->outer || o->outer->export_index < 0) break;
            Reader peek = r;
            const auto first = image.read_name(peek);
            if (!peek.ok() || first.none() || !o->cls->find_prop(first)) continue;
        }
        // calloc has cleared the storage for the first list that is tried.
        if (std::exchange(used, true) || restore_slow) {
            struct_destroy(o->cls, o->props);
            std::memset(o->props, 0, size_t(size));
        }
        if (base && base->props && base->cls == o->cls && !restore_slow) {
            struct_copy(o->cls, o->props, base->props);  // by the plan of the class
        } else if (base && base->props) {
            for (auto* p : base->cls->all_props)
                if (p->offset >= 0 && p->offset + p->size() <= size)
                    prop_copy(p, o->props + p->offset, base->props + p->offset);
        } else {
            for (auto* p : o->cls->all_props) {
                if (p->pk != PropKind::Struct || !p->ref || p->ref->kind != ObjKind::ScriptStruct) continue;
                auto* type = static_cast<ScriptStruct*>(p->ref);
                if (type->defaults.empty()) continue;
                for (int j = 0; j < p->array_dim; ++j)
                    struct_copy(type, o->props + p->offset + j * p->elem_size, type->defaults.data());
            }
        }
        InstanceStats stats;
        if (parse_tagged_properties(lk, *o->package, r, o->cls, o->props, &stats) >= 0 &&
            !stats.tags_failed && !stats.unknown_props && !stats.size_mismatch &&
            !stats.bad_array_index && !stats.unsupported_props) {
            if (stats.departing || (base && ((base->lifetime & kHolder) || can_outlive(o, base))))
                holders.push_back(o);
            take_template_name(lk, o, body);
            return true;
        }
    }
    return false;
}

}  // namespace

bool Linker::package_detached(const std::string& name) const {
    for (size_t i = 0; i < packages_.size(); ++i)
        if (packages_[i]->name() == name) return links_[i].detached;
    return false;
}

bool Linker::preflight_field_detach(const std::string& name, FieldDetach& split, std::string* error) const {
    split = {};
    for (size_t i = 0; i < packages_.size(); ++i) {
        if (packages_[i]->name() != name || links_[i].detached) continue;
        FieldDetach candidate;
        if (!field_split(i, candidate, nullptr, error)) return false;
        if (candidate.removable.empty()) return detach_error(error, "no removable exports: " + name);
        split = std::move(candidate);
        return true;
    }
    return detach_error(error, "no active package: " + name);
}

void trust_source_dates(bool on) { g_source_dates = on; }
bool source_dates_trusted() { return g_source_dates; }

bool natives_reread = std::getenv("ME_NATIVES_REREAD") != nullptr;
bool restore_slow = std::getenv("ME_RESTORE_SLOW") != nullptr;

Linker::HoldNatives::~HoldNatives() {
    for (const auto& pkg : lk_.packages_) decltype(pkg->held_natives_)().swap(pkg->held_natives_);
    lk_.hold_natives_ = false;
    lk_.natives_held_ = 0;
    lk_.native_bytes_held_ = 0;
}

bool Linker::collect_detached_package(World& world, const std::string& name, std::string* error, bool purge,
                                      DepartureTimes* times) {
    return collect_plan(world, name, error, purge, times, nullptr);
}

bool Linker::collect_plan(World& world, const std::string& name, std::string* error, bool purge,
                          DepartureTimes* times, DetachPlan* prepared) {
    if (&world.linker() != this || world.vm().world != &world || !world.vm().at_unload_safe_point())
        return detach_error(error, "field detach requires an idle owning VM");
    for (size_t i = 0; i < packages_.size(); ++i) {
        Package* pkg = packages_[i].get();
        if (pkg->name() != name || links_[i].detached) continue;
        DetachPlan local;
        auto& plan = prepared ? *prepared : local;
        auto& split = plan.split;
        auto& scan = plan.dependencies;
        if (!prepared) {
            if (!field_split(i, split, &scan, error)) return false;
            try { scan.step(*this, SIZE_MAX); }
            catch (const std::runtime_error& e) { return detach_error(error, e.what()); }
        } else if (!scan.work.empty() || (scan.package && (scan.package != pkg || scan.revision != binding_revision_)))
            return detach_error(error, "stale or unfinished detach: " + name);
        if (collector_ == Collector::Check && scan.package && field_index_) {
            DependencyScan full;
            full.begin(*this, *pkg, split.pinned);
            full.step(*this, SIZE_MAX, 0, false);
            if (full.providers != scan.providers)
                throw std::logic_error("ME_GC=check: different metadata providers for " + name);
        }
        shared_walk_.reset();
        if (profile() != GameProfile::MirrorsEdge || split.removable.count(world.world_info()))
            return detach_error(error, "expected a streamed ME sublevel: " + name);
        // An image from memory leaves with its bytes: read its receipt now.
        uint64_t hash = links_[i].source_receipt;
        if (!hash && pkg->source_version() == FileVersion{} && !receipt(*pkg, hash))
            return detach_error(error, "missing source receipt: " + name);
        if (times) times->lap(times->check);
        auto removed = world.detach_level_objects(split.removable, times);
        if (removed.empty()) return detach_error(error, "no removable objects at this safe point: " + name);
        // Keep required foreign providers alive for this session. A provider
        // with fields may itself detach through the same graph split.
        for (auto* dep : scan.providers) links_[dep->link_slot_].metadata_dependency = true;
        auto& link = links_[pkg->link_slot_];
        link.source_receipt = hash;
        link.detached = true;
        ArrivalZone gc(ArrivalPhase::GC);
        const std::vector<Object*> pinned(split.pinned.begin(), split.pinned.end());
        by_path_.settle();
        by_path_.remove(pinned.data(), pinned.size());
        clear_departed({name}, removed, pkg);
        if (purge) purge_departed();
        auto& native = pkg->retained_native_exports_;
        for (auto it = native.begin(); it != native.end(); ) {
            const auto entry = it++;
            if (link.exports[entry->first]) continue;
            if (hold_natives_) {
                ++natives_held_;
                native_bytes_held_ += entry->second.bytes->size();
                pkg->held_natives_.insert(native.extract(entry));
            } else native.erase(entry);
        }
        pkg->release_bytes();
        if (times) {
            times->objects = removed.size();
            times->lap(times->linker);
        }
        return true;
    }
    return detach_error(error, "no active package: " + name);
}

bool Linker::relink_detached_package(std::unique_ptr<Package> incoming, uint64_t expected_revision,
                                     std::vector<Object*>* exports, std::string* error) {
    Rebind job;
    return rebind_step(job, incoming, expected_revision, exports, error, SIZE_MAX, 0);
}

Linker::Rebind::~Rebind() {
    for (auto& o : fresh) {
        if (!o || !o->props) continue;
        struct_destroy(o->cls, o->props);
        std::free(o->props);
        o->props = nullptr;
    }
}

void Linker::restore_path(size_t pi, Object* o, std::string& path) {
    // Restore the original load order, including forced aliases shared by
    // several active maps. Synthetic placeholders follow real exports.
    lowered_path(o, &path);
    size_t count = 0;
    auto list = by_path_.lookup(path, &count);
    Object* before = nullptr;
    for (size_t j = 0; j < count; ++j) {
        if (list[j]->synthesized || (list[j]->package && list[j]->package->link_slot_ > pi)) {
            before = list[j];
            break;
        }
    }
    by_path_.restore(path, o, before);
}

bool Linker::rebind_tables(size_t pi, Rebind& job, std::string* error) {
    auto* pkg = packages_[pi].get();
    const auto& name = pkg->name();
    auto& link = links_[pi];
    const auto& held = job.exports;
    auto& fresh = job.fresh;
    auto rollback = [&](const std::string& why) { return detach_error(error, name + ": " + why); };
    ExportKinds kinds;
    for (size_t i = 0; i < held.size(); ++i) {
        if (held[i] || (link.particles && link.particles->omits(uint32_t(i + 1)))) continue;
        auto o = std::make_unique<Object>();
        PropKind pk;
        o->kind = kinds.get(*pkg, i, &pk);
        if (o->is_field()) return rollback("missing held field");
        o->package = pkg;
        o->export_index = int32_t(i);
        o->flags = pkg->exports()[i].object_flags;
        o->name = pkg->exports()[i].name;
        link.exports[i] = o.get();
        fresh.push_back(std::move(o));
    }
    auto* root = package_objects_.at(NameTable::lower(name));
    for (const auto& o : fresh) {
        const auto& ex = pkg->exports()[size_t(o->export_index)];
        if (ex.outer > 0) o->outer = resolve(pkg, ex.outer);
        else if (!(o->kind == ObjKind::Package && ex.forced_export())) o->outer = root;
    }
    std::string path;
    auto publish = [&](Object* o) {
        restore_path(pi, o, path);
        job.paths.push_back(o);
    };
    // A positive outer can itself descend from an import. Publish only
    // complete local paths first, so forced aliases can resolve as outers.
    std::vector<Object*> external;
    for (size_t i = 0; i < link.exports.size(); ++i) {
        auto* o = link.exports[i];
        if (!o) continue;
        int32_t outer = pkg->exports()[i].outer;
        for (int depth = 1; outer > 0; ++depth) {
            if (depth >= 64) return rollback("invalid export outer chain");
            outer = pkg->exports()[size_t(outer - 1)].outer;
        }
        if (outer < 0) external.push_back(o);
        else publish(o);
    }
    for (auto* o : external) {
        const auto i = size_t(o->export_index);
        const auto outer = pkg->exports()[i].outer;
        if (held[i] || outer >= 0) continue;
        const auto key = pkg->path_of(outer);
        o->outer = find_import(*pkg, pkg->imports()[size_t(-(outer + 1))], key);
        if (!o->outer) return rollback("unresolved import outer " + key);
    }
    for (auto* o : external) publish(o);
    for (size_t i = 0; i < link.imports.size(); ++i) {
        const auto key = pkg->path_of(-int32_t(i) - 1);
        link.imports[i] = find_import(*pkg, pkg->imports()[i], key);
        if (!link.imports[i]) return rollback("unresolved import " + key);
    }
    for (size_t i = 0; i < link.exports.size(); ++i) {
        auto* o = link.exports[i];
        const auto& ex = pkg->exports()[i];
        if (!o || held[i]) continue;
        auto* cls = resolve(pkg, ex.class_index);
        if (!cls || cls->kind != ObjKind::Class) return rollback("invalid class for " + o->path());
        o->cls = static_cast<Class*>(cls);
        o->archetype = resolve(pkg, ex.archetype);
    }
    return true;
}

bool Linker::rebind_step(Rebind& job, std::unique_ptr<Package>& incoming, uint64_t expected_revision,
                         std::vector<Object*>* exports, std::string* error, size_t allowance, uint64_t deadline) {
    if (expected_revision != binding_revision_ || !incoming || incoming->released())
        return detach_error(error, "stale or missing reload image");
    const auto& name = incoming->name();
    size_t pi = 0;
    while (pi < packages_.size() && packages_[pi]->name() != name) ++pi;
    if (pi == packages_.size() || !links_[pi].detached)
        return detach_error(error, "no detached package: " + name);
    auto& link = links_[pi];
    auto* pkg = packages_[pi].get();
    const bool first = job.exports.empty();
    if (first) {
        if (!same_tables(*pkg, *incoming) || !same_source(*pkg, *incoming, link.source_receipt))
            return detach_error(error, "changed package requires a clean session: " + name);
        job.exports = link.exports;
        job.imports = link.imports;
        job.paths.reserve(link.exports.size());
    } else {
        job.exports.swap(link.exports);
        job.imports.swap(link.imports);
    }
    // During table resolution aliases must be visible in their original
    // order. Decode uses package indices only. A paused or refused job
    // returns both tables, and no new path or ID escapes to a reader.
    struct Restore {
        Rebind& job;
        PackageLinks& link;
        PathIndex& index;
        bool published;
        ~Restore() {
            if (job.complete) return;
            if (published) index.remove(job.paths.data(), job.paths.size());
            job.exports.swap(link.exports);
            job.imports.swap(link.imports);
        }
    } restore{job, link, by_path_, first};
    if (first && !rebind_tables(pi, job, error)) return false;
    auto& fresh = job.fresh;
    auto& holders = job.holders;
    const auto& held = job.exports;
    while (job.cursor < fresh.size()) {
        auto* o = fresh[job.cursor++].get();
        if (!restore_instance(*this, *incoming, o, holders))
            return detach_error(error, name + ": invalid body " + o->path());
        if (!--allowance || (deadline && !(job.cursor % 8) && activation_clock() >= deadline)) break;
    }
    if (!incoming->io_error().empty()) return detach_error(error, name + ": " + incoming->io_error());
    if (job.cursor < fresh.size()) return true;
    if (!first) {
        std::string path;
        restore.published = true;
        for (auto* o : job.paths) restore_path(pi, o, path);
    }
    // Keep the original Package, name map and retained native payloads. The
    // replacement file serves later native reads via the scratch-buffer path.
    pkg->mode_ = incoming->mode_;
    pkg->file_ = std::move(incoming->file_);
    pkg->bytes_ = std::move(incoming->bytes_);
    pkg->retained_native_exports_.merge(incoming->retained_native_exports_);
    pkg->staged_assets_ = std::move(incoming->staged_assets_);
    if (!pkg->held_natives_.empty()) {
        // same_source has just shown that the file is the one they came from.
        if (!pkg->staged_assets_) pkg->staged_assets_ = std::make_unique<Package::StagedAssets>();
        pkg->staged_assets_->candidates.merge(pkg->held_natives_);
        pkg->held_natives_.clear();
    }
    pkg->source_path_ = incoming->source_path_;
    pkg->source_version_ = incoming->source_version_;
    pkg->io_error_.clear();
    pkg->released_ = false;
    pkg->reread_bytes_ = 0;
    pkg->release_bodies();
    for (auto& o : fresh) {
        o->id = allocate_object_id(o.get());
        if (link.may_leave) o->lifetime |= kMayLeave;
        o.release();
    }
    if (tracks_) {
        for (Object* o : holders) remember(o);
        for (size_t i = 0; i < link.exports.size(); ++i) {
            Object* o = link.exports[i];
            if (!o || held[i]) continue;
            const auto& ex = pkg->exports()[i];
            if (ex.outer < 0) note_reference(o, o->outer);
            if (ex.archetype < 0) note_reference(o, o->archetype);
        }
        for (Object* o : link.imports) note_import(pi, o);
    }
    link.detached = false;
    link.code_read = false;
    // Only repair holes. Existing imports can deliberately point at a
    // different forced copy with its own configured defaults.
    for (size_t p = 0; p < packages_.size(); ++p) {
        auto& table = links_[p].imports;
        const auto& source = *packages_[p];
        for (size_t i = 0; i < table.size(); ++i)
            if (!table[i]) {
                table[i] = find_import(source, source.imports()[i], source.path_of(-int32_t(i) - 1));
                note_import(p, table[i]);
            }
    }
    last_outer_ = last_child_ = nullptr;
    ++binding_revision_;
    ++g_linker_generation;
    if (arrival_index_slow) {
        ++g_object_generation;
        ++g_class_generation;
    }
    job.complete = true;
    if (exports) *exports = link.exports;
    return true;
}

bool Linker::can_unload_package(const std::string& name) const {
    for (size_t i = 0; i < packages_.size(); ++i)
        if (package_has_metadata_dependency(i) && packages_[i]->name() == name) return false;
    bool found = false;
    for (Object* o : objects_) {
        if (!o || !o->package || o->package->name() != name) continue;
        found = true;
        if (o->kind != ObjKind::Object && o->kind != ObjKind::Package) return false;
    }
    return found;
}

bool Linker::unload_package(const std::string& name, const ObjectSet& removed) {
    if (!can_unload_package(name)) return false;
    collect_unloaded_packages({name}, removed);
    return true;
}

// ---------------------------------------------------------------------------
// Level departures (departures.h)
// ---------------------------------------------------------------------------
void remember_references(Object* owner) {
    if (Linker::tracker_) Linker::tracker_->remember(owner);
}

// A removed edge can only make an upper bound looser. An added edge
// outside it, or a bulk copy of unknown targets, disables that bound.
// Stores into gameplay objects cannot affect a metadata walk.
void note_provider_store(Object* owner, const Object* target) {
    auto* lk = Linker::tracker_;
    if (!lk || !lk->field_index_ || lk->object(owner->id) != owner) return;
    auto& bounds = lk->field_index_->bounds;
    if (!owner->package) {
        // A placeholder can be reachable through several packages.
        const auto& synthetic = lk->field_index_->synthetic;
        if (owner->id < synthetic.size() && synthetic[owner->id])
            for (auto& entry : bounds) entry.second.open = true;
        return;
    }
    const auto it = bounds.find(owner->package);
    if (it == bounds.end() || it->second.open) return;
    auto& bound = it->second;
    if (target && std::find(bound.targets.begin(), bound.targets.end(), target->package) != bound.targets.end()) return;
    if (!lk->field_index_->plays(owner)) bound.open = true;
}

void Linker::remember(Object* owner) {
    if (!owner || (owner->lifetime & (kHolder | kLeft))) return;
    if (owner->id && !(owner->lifetime & kMayLeave)) note_provider_store(owner, nullptr);
    owner->lifetime |= kHolder;
    holders_.push_back(owner);
    // Copies of a struct's defaults are not reported one by one.
    if (owner->kind == ObjKind::ScriptStruct) stop_indexing(owner);
}

void Linker::stop_indexing(const Object* cause) {
    if (unindexed_) return;
    unindexed_ = true;
    error("level drops walk every object: " + cause->path());
    if (collector_ == Collector::Check) report_missed(cause, "lifetime");
}

void Linker::stop_listing_actors(const Object* cause) {
    if (unlisted_actors_) return;
    unlisted_actors_ = true;
    error("destroyed actors are searched everywhere: " + cause->path());
    if (collector_ == Collector::Check) report_missed(cause, "part of an actor");
}

void Linker::forget_holders() {
    holders_.erase(std::remove_if(holders_.begin(), holders_.end(),
        [](const Object* o) { return (o->lifetime & kLeft) != 0; }), holders_.end());
}

void Linker::note_import(size_t package, const Object* target) {
    if (!tracks_ || !target) return;
    // A placeholder stays for the session, its outer need not.
    // Reading a placeholder import does not add a new metadata edge.
    if (target->synthesized && target->outer && can_outlive(target, target->outer))
        remember(const_cast<Object*>(target));
    const Package* provider = target->package;
    if (!(target->lifetime & kMayLeave) || !provider || provider == packages_[package].get()) return;
    auto& uses = links_[package].uses;
    if (std::find(uses.begin(), uses.end(), provider) == uses.end()) uses.push_back(provider);
}

namespace {
bool has_script(const Object* o) {
    return o->kind == ObjKind::Class || o->kind == ObjKind::State || o->kind == ObjKind::Function ||
           o->kind == ObjKind::ScriptStruct;
}

// Offsets of the object constants in one script.
template <class Action>
void each_object_constant(Struct* s, const Action& action) {
    ScriptVisitor visitor;
    visitor.on_token = [&](int32_t at, uint8_t op) {
        const size_t operand = size_t(at) + 1;
        if (op == EX_ObjectConst && operand + script_ptr_size(s) <= s->script.size()) action(operand);
    };
    walk_script(*s, visitor, nullptr);
}

void sort_slots(std::vector<uint32_t>& ids) {
    if (std::is_sorted(ids.begin(), ids.end())) return;
    std::vector<uint32_t> bits(*std::max_element(ids.begin(), ids.end()) / 32 + 1);
    for (auto id : ids) bits[id / 32] |= 1u << (id % 32);
    ids.clear();
    for (size_t word = 0; word < bits.size(); ++word)
        for (uint32_t left = bits[word]; left; left &= left - 1)
            ids.push_back(uint32_t(word * 32) + uint32_t(__builtin_ctz(left)));
}
}  // namespace

void Linker::note_scripts(size_t package) {
    if (!tracks_ || !links_[package].has_fields) return;
    for (Object* o : links_[package].exports) {
        if (!o || !has_script(o)) continue;
        auto* s = static_cast<Struct*>(o);
        if (!s->script.empty())
            each_object_constant(s, [&](size_t at) { note_reference(o, object(mem_u32(s->script.data() + at))); });
    }
}

// Give each object of this private graph the number that it gets when `live`
// takes it. Scripts store numbers: write a changed plan into them as well. A
// planned number is free in `live`, so no operand for a live object has it.
void Linker::plan_object_ids(const Linker& live) {
    const size_t free = live.free_object_ids_.size();
    std::vector<uint32_t> moved;
    if (stats_.scripts) moved.resize(live.objects_.size() + objects_.size());
    bool changed = false;
    for (size_t i = 0; i + 1 < objects_.size(); ++i) {
        auto& id = objects_[i + 1]->id;
        const auto next = i < free ? live.free_object_ids_[free - 1 - i] : uint32_t(live.objects_.size() + i - free);
        if (id == next) continue;
        if (id < moved.size()) moved[id] = next;
        changed = true;
        id = next;
    }
    if (!changed || !stats_.scripts) return;
    for (Object* o : objects_) {
        if (!o || !has_script(o)) continue;
        auto& code = static_cast<Struct*>(o)->script;
        if (code.empty()) continue;
        ScriptVisitor visitor;
        visitor.on_object_ref = [&](int32_t at, uint32_t id) {
            if (id < moved.size() && moved[id]) std::memcpy(code.data() + at, &moved[id], sizeof id);
        };
        std::string why;
        if (!walk_script(*static_cast<Struct*>(o), visitor, &why)) throw std::runtime_error(o->path() + ": " + why);
    }
}

bool Linker::holds_departing(Object* o) {
    bool holds = false;
    ReferenceCleaner::Visitor look = [&](Object* target) { holds |= can_outlive(o, target); };
    for (Object* ref : {o->outer, o->archetype})
        if (ref) holds |= outlives_link(o, ref);
    holder_layouts_.visit(o->cls, o->props, look);
    if (!has_script(o)) return holds;
    auto* s = static_cast<Struct*>(o);
    if (!s->script.empty())
        each_object_constant(s, [&](size_t at) {
            if (auto* target = object(mem_u32(s->script.data() + at))) look(target);
        });
    if (o->kind == ObjKind::ScriptStruct)
        if (auto& defaults = static_cast<ScriptStruct*>(s)->defaults; !defaults.empty())
            holder_layouts_.visit(s, defaults.data(), look);
    return holds;
}

void Linker::track_departures(const std::vector<std::string>& levels, Vm& vm) {
    if (tracks_) return;
    // Game code reports its stores; code of other games was not checked for it.
    if (profile() != GameProfile::MirrorsEdge && collector_ != Collector::Check) return;
    if (tracker_) {
        tracker_->unindexed_ = true;
        return;
    }
    tracker_ = this;
    tracks_ = true;
    actor_class_ = find_class("Engine.Actor");
    for (const auto& name : levels)
        for (size_t i = 0; i < packages_.size(); ++i) {
            if (packages_[i]->name() != name) continue;
            links_[i].may_leave = true;
            for (Object* o : links_[i].exports) if (o) o->lifetime |= kMayLeave;
        }
    // From here every store is reported. Find those made before: by imports,
    // and by the set-up of the world, which writes to levels only. Content
    // packages are not read, that would cost as much as a full drop.
    for (size_t i = 0; i < packages_.size(); ++i)
        for (const Object* o : links_[i].imports) note_import(i, o);
    vm.track_departures();
    for (size_t i = 0; i < packages_.size(); ++i) note_foreign_code(i);
    const Object* info = vm.world ? vm.world->world_info() : nullptr;
    for (size_t i = 0; i < packages_.size(); ++i) {
        const auto& link = links_[i];
        if (link.uses.empty() && !link.may_leave && (!info || packages_[i].get() != info->package)) continue;
        for (Object* o : link.exports) if (o && holds_departing(o)) remember(o);
    }
    index_fields();
}

bool Linker::clear_scripts(Struct* s) {
    bool holds = false;
    if (!s->script.empty())
        each_object_constant(s, [&](size_t at) {
            const Object* target = object(mem_u32(s->script.data() + at));
            if (!target) return;
            if (target->lifetime & kLeft) {
                std::memset(s->script.data() + at, 0, script_ptr_size(s));
                s->decoded.outdate();
            } else holds |= can_outlive(s, target);
        });
    if (s->kind == ObjKind::ScriptStruct)
        if (auto& defaults = static_cast<ScriptStruct*>(s)->defaults; !defaults.empty())
            holds |= holder_layouts_.clear_left(s, s, defaults.data());
    return holds;
}

bool Linker::clear_left(Object* o) {
    bool holds = holder_layouts_.clear_left(o, o->cls, o->props);
    for (Object** ref : {&o->outer, &o->archetype}) {
        if (!*ref) continue;
        if ((*ref)->lifetime & kLeft) *ref = nullptr;
        else holds |= outlives_link(o, *ref);
    }
    if (has_script(o)) holds |= clear_scripts(static_cast<Struct*>(o));
    return holds;
}

void Linker::clear_holders(bool vm_objects) {
    size_t kept = 0;
    for (Object* o : holders_) {
        if (o->lifetime & kLeft) continue;
        if ((o->id == 0) == vm_objects && !clear_left(o)) o->lifetime &= ~kHolder;
        else holders_[kept++] = o;
    }
    holders_.resize(kept);
}

size_t Linker::sweep_references(const ObjectSet& removed,
                                const std::vector<uint8_t>& dead_ids) {
    size_t cleared = 0;
    const ObjectSet& dead = removed;
    ReferenceCleaner cleaner;
    const bool check = collector_ == Collector::Check;
    auto count = [&](const Object* owner, const char* what, size_t n) {
        if (n && check) report_missed(owner, what);
        cleared += n;
    };
    for (Object* o : objects_) {
        if (!o || dead_ids[o->id]) continue;
        count(o, "property", cleaner.clear(o->cls, o->props, dead));
        if (dead.count(o->outer)) {
            o->outer = nullptr;
            count(o, "outer", 1);
        }
        if (o->archetype && dead.count(o->archetype)) {
            o->archetype = nullptr;
            count(o, "archetype", 1);
        }
    }
    // Clear constants before recycling slots so a stale constant cannot
    // resolve to a reloaded object.
    for (Object* o : objects_) {
        if (!o || dead_ids[o->id] || !has_script(o)) continue;
        auto* s = static_cast<Struct*>(o);
        // Most scripts have no constants naming departing exports. A raw
        // byte match can reject a script, never authorize a write: operands,
        // strings and jump offsets can contain the same bytes as a token.
        const auto& code = s->script;
        for (size_t i = 0; i + 5 <= code.size();) {
            const auto* token = static_cast<const uint8_t*>(
                std::memchr(code.data() + i, EX_ObjectConst, code.size() - i - 4));
            if (!token) break;
            i = size_t(token - code.data()) + 1;
            const auto possible = mem_u32(token + 1);
            if (possible >= dead_ids.size() || !dead_ids[possible]) continue;
            each_object_constant(s, [&](size_t at) {
                const auto id = mem_u32(code.data() + at);
                if (id >= dead_ids.size() || !dead_ids[id]) return;
                std::memset(s->script.data() + at, 0, script_ptr_size(s));
                s->decoded.outdate();
                count(o, "script constant", 1);
            });
            break;
        }
        if (o->kind == ObjKind::ScriptStruct) {
            auto* ss = static_cast<ScriptStruct*>(o);
            if (!ss->defaults.empty())
                count(o, "struct default", cleaner.clear(ss, ss->defaults.data(), dead));
        }
    }
    return cleared;
}

void Linker::report_missed(const Object* owner, const char* what) {
    ++missed_;
    const std::string line = "unreported reference: " + std::string(what) + " of " +
        (owner ? (owner->cls ? names().str(owner->cls->name) + " " : std::string()) + owner->path()
               : std::string("the linker"));
    error(line);
    if (missed_ <= 20) std::fprintf(stderr, "ME_GC: %s\n", line.c_str());
}

void Linker::require_exact() const {
#if ME_HOST_CHECKS
    if (missed_) throw std::logic_error("ME_GC=check: " + std::to_string(missed_) + " unreported references");
#endif
}

size_t Linker::audit_holders(const Vm& vm) {
    if (!tracks_ || unindexed_) return 0;
    const size_t before = missed_;
    auto look = [&](Object* o) {
        if (!o || (o->lifetime & kHolder) || !holds_departing(o)) return;
        std::string what = "store";
        if (o->cls && o->props)
            for (const auto* p : o->cls->all_props) {
                bool hit = false;
                if (!holds_references(p)) continue;
                Struct one;
                one.all_props = {const_cast<Property*>(p)};
                ReferenceCleaner().visit(&one, o->props, [&](Object* t) { hit |= can_outlive(o, t); });
                if (hit) what = names().str(p->name);
            }
        report_missed(o, what.c_str());
        remember(o);
    };
    for (Object* o : objects_) look(o);
    for (const auto& o : vm.created_) look(o.get());
    return missed_ - before;
}

void Linker::clear_departed(const std::vector<std::string>& names, const ObjectSet& removed,
                            Package* retain) {
    last_outer_ = last_child_ = nullptr;
    by_path_.settle();  // what leaves must be in the index
    std::vector<size_t> at(names.size(), SIZE_MAX);
    for (size_t n = 0; n < names.size(); ++n)
        for (size_t i = 0; i < packages_.size() && at[n] == SIZE_MAX; ++i)
            if (packages_[i]->name() == names[n]) at[n] = i;

    for (const auto i : at)
        if (i != SIZE_MAX && links_[i].permanent) field_index_.reset();

    // The departing slots, per name. A package lists its own; the walk has to
    // find them.
    std::vector<std::vector<Object*>> dead(names.size());
    const size_t expected = std::exchange(dropped_slots_, 0);
    bool indexed = std::exchange(indexed_drop_, false);
    size_t found = 0;
    for (size_t n = 0; indexed && n < names.size(); ++n) {
        indexed = at[n] != SIZE_MAX && links_[at[n]].may_leave;
        if (!indexed) break;
        const auto& exports = links_[at[n]].exports;
        dead[n].reserve(exports.size());
        for (size_t e = 0; e < exports.size(); ++e) {
            if (e + 8 < exports.size()) __builtin_prefetch(exports[e + 8]);
            if (exports[e] && (exports[e]->lifetime & kLeft)) dead[n].push_back(exports[e]);
        }
        found += dead[n].size();
    }
    indexed = indexed && found == expected;
    if (indexed) {
        clear_holders(false);
        // Objects of the retained package were not reported among themselves.
        if (retain)
            for (Object* o : links_[retain->link_slot_].exports)
                if (o && !(o->lifetime & kLeft)) clear_left(o);
        // Nobody finds an object that left. Its path goes with its memory,
        // unless a search over the whole index would then follow for each.
        const bool later = defer_reclaim_ && !unload_slow && collector_ != Collector::Check;
        std::vector<Object*> now;
        for (const auto& group : dead) {
            if (!later) by_path_.remove(group.data(), group.size());
            else for (Object* o : group) if (o->lifetime & kManyPaths) now.push_back(o);
        }
        by_path_.remove(now.data(), now.size());
    } else {
        for (auto& group : dead) group.clear();
        by_path_.remove(removed);
        const ObjectSet& filter = removed;
        // VM-created objects can share IDs or be gone already. Classify live
        // linker slots by pointer once, then use a dense mask for bytecode and
        // recycling instead of building another hash set of all departing IDs.
        std::vector<uint8_t> dead_ids(objects_.size());
        for (Object* o : objects_) if (o && filter.count(o)) dead_ids[o->id] = 1;
        sweep_references(removed, dead_ids);
        for (size_t id = 0; id < objects_.size(); ++id) {
            if (!dead_ids[id]) continue;
            Object* o = objects_[id];
            size_t group = 0;
            if (names.size() > 1 && o->package) {
                const auto it = std::find(names.begin(), names.end(), o->package->name());
                if (it != names.end()) group = size_t(it - names.begin());
            }
            dead[group].push_back(o);
            o->lifetime |= kLeft;
        }
        forget_holders();
    }

    // Allocation pops from the back. Recycle in the exact order of serial
    // unloads, including omitted exports, even after a reload interleaves IDs.
    std::vector<uint32_t> ids;
    bool classes = departure_index_slow;
    for (size_t n = 0; n < names.size(); ++n) {
        ids.clear();
        for (Object* o : dead[n]) {
            ids.push_back(o->id);
            classes |= o->kind == ObjKind::Class;
        }
        if (at[n] != SIZE_MAX && packages_[at[n]].get() != retain) {
            const auto& omitted = links_[at[n]].omitted_ids;
            ids.insert(ids.end(), omitted.begin(), omitted.end());
        }
        sort_slots(ids);
        for (auto id : ids) objects_[id] = nullptr;
        departed_ids_.insert(departed_ids_.end(), ids.begin(), ids.end());
        note_freed(ids);
        departed_.insert(departed_.end(), dead[n].begin(), dead[n].end());
    }

    if (retain)
        for (Object*& o : links_[retain->link_slot_].exports)
            if (o && (o->lifetime & kLeft)) o = nullptr;
    for (auto& l : links_) {
        // Its constant or default was cleared above.
        if (l.code.foreign || !indexed) {
            auto& named = l.code.objects;
            named.erase(std::remove_if(named.begin(), named.end(),
                [](const Object* o) { return (o->lifetime & kLeft) != 0; }), named.end());
        }
        bool affected = !indexed;
        for (size_t n = 0; n < names.size(); ++n) {
            if (at[n] == SIZE_MAX) continue;
            const auto used = std::find(l.uses.begin(), l.uses.end(), packages_[at[n]].get());
            if (used == l.uses.end()) continue;
            affected = true;
            if (*used != retain) l.uses.erase(used);
        }
        if (!affected) continue;
        for (Object*& o : l.imports) if (o && (o->lifetime & kLeft)) o = nullptr;
    }
    std::sort(at.begin(), at.end());
    for (size_t n = at.size(); n-- > 0;) {
        const size_t i = at[n];
        if (i == SIZE_MAX || packages_[i].get() == retain) continue;
        departed_packages_.push_back(std::move(packages_[i]));
        links_.erase(links_.begin() + i);
        packages_.erase(packages_.begin() + i);
    }
    for (size_t i = 0; i < packages_.size(); ++i) packages_[i]->link_slot_ = i;
    g_linker_generation += names.size();
    ++g_object_generation;
    if (classes) ++g_class_generation;
    binding_revision_ += names.size();

    if (indexed && collector_ == Collector::Check) {
        std::vector<uint8_t> dead_ids(objects_.size());
        for (auto id : departed_ids_) dead_ids[id] = 1;
        sweep_references(removed, dead_ids);
        if (by_path_.remove(removed)) report_missed(nullptr, "path");
        const ObjectSet& filter = removed;
        for (const auto& l : links_)
            for (const auto* table : {&l.imports, &l.exports, &std::as_const(l.code.objects)})
                for (Object* o : *table) if (o && filter.count(o)) report_missed(o, "import, export or code");
        for (Object* o : objects_) if (o && filter.count(o)) report_missed(o, "slot");
        require_exact();
    }
}

void Linker::note_freed(const std::vector<uint32_t>& slots) {
    auto& log = freed_slots_;
    // A reader that waits for that long looks at every slot instead.
    if (log.slots.size() + slots.size() > objects_.size()) {
        log.first = log.end();
        log.slots.clear();
    }
    log.slots.insert(log.slots.end(), slots.begin(), slots.end());
}

void Linker::purge_departed() {
    free_object_ids_.insert(free_object_ids_.end(), departed_ids_.begin(), departed_ids_.end());
    departed_ids_.clear();
    if (!defer_reclaim_ || collector_ == Collector::Check) reclaim(UINT64_MAX);
}

bool Linker::reclaim(uint64_t budget_us) {
    if (departed_.empty() && departed_packages_.empty()) return true;
    const bool all = budget_us == UINT64_MAX;
    const uint64_t begin = all ? 0 : activation_clock();
    auto spent = [&] { return !all && activation_clock() - begin >= budget_us; };
    while (!departed_packages_.empty()) {
        departed_packages_.pop_back();
        if (spent()) return false;
    }
    for (size_t n = 1; !departed_.empty(); ++n) {
        Object* o = departed_.back();
        departed_.pop_back();
        if (o->lifetime & kPathEntry) by_path_.remove(&o, 1);
        if (o->props) {
            // Resolve owning fields once per class. The buffer is freed at
            // once, so scalar fields need neither a visit nor zero filling.
            if (o->cls) {
                auto [entry, added] = owning_fields_.try_emplace(o->cls);
                if (added)
                    for (auto* p : o->cls->all_props)
                        if (prop_requires_destroy(p)) entry->second.push_back(p);
                for (auto* p : entry->second) prop_destroy(p, o->props + p->offset);
            }
            std::free(o->props);
            o->props = nullptr;
        }
        delete o;
        if (n % 16 == 0 && spent()) return false;
    }
    std::vector<Object*>().swap(departed_);
    return true;
}

void Linker::collect_unloaded_packages(const std::vector<std::string>& names,
                                       const ObjectSet& removed, Package* retain) {
    clear_departed(names, removed, retain);
    purge_departed();
}

}  // namespace amr
