// Tagged property parsing and object instantiation (instance.h).
//
// The on-disk shapes handled here were checked against the game's package
// version 690 exports (v536 stores a DWORD bool and omits the enum tag name):
//   - an instance body is: [state frame][NetIndex][template record] tagged
//     property list, then native data that this parser records but never
//     interprets;
//   - a tag is FName Name, FName Type, i32 Size, i32 ArrayIndex, plus the
//     StructProperty/ByteProperty type name or the BoolProperty value byte;
//   - struct values are a nested tagged list, or a flat binary run of the
//     struct's properties when the struct is Immutable(WhenCooked).
#include "instance.h"
#include "me_scene_lamps.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "perf.h"
#include "props.h"
#include "test_switch.h"

namespace amr {

bool parse_slow = std::getenv("ME_PARSE_SLOW") != nullptr;

namespace {

constexpr int kMaxDepth = 40;

// EStructFlags.
constexpr uint32_t kStructImmutable = 0x00000020u;
constexpr uint32_t kStructImmutableWhenCooked = 0x00000080u;
// The export's 64-bit object flags hold two 32-bit sets in the game's packages.
// RF_ClassDefaultObject and RF_ArchetypeObject sit in the low half (bits 9 and
// 10), which is also where the objects that Class::cdo points at are marked;
// RF_HasStack (package.h) sits in the high half and is used as given.
constexpr uint64_t kClassDefaultObjectFlag = 0x0000000000000200ull;
constexpr uint64_t kArchetypeObjectFlag = 0x0000000000000400ull;
// Binary (Immutable) struct values carry every property of the struct: the
// game writes CPF_Transient and CPF_Native properties too (checked on
// Engine.CoverSlot, whose Transient floats and array are present).
constexpr uint64_t kBinarySkip = 0ull;

struct Ctx {
    Linker& lk;
    Package& pkg;
    InstanceStats* st;
    InstanceStats::PackageStats* ps;  // looked up once per instance body
};

// One Name per PropKind, resolved once. The per-tag type check used to intern
// the kind's spelling on every tag.
Name kind_name(PropKind k) {
    static Name table[int(PropKind::Interface) + 1];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i <= int(PropKind::Interface); ++i)
            table[i] = names().make(prop_kind_name(PropKind(i)));
        ready = true;
    }
    const int i = int(k);
    return table[i >= 0 && i <= int(PropKind::Interface) ? i : 0];
}

std::string prop_key(const Struct* cls, Name n) {
    return (cls ? names().str(cls->name) : std::string("?")) + "." + names().str(n);
}

void record_error(InstanceStats* st, const std::string& msg) {
    if (st && st->errors.size() < 200) st->errors.push_back(msg);
}

ScriptStruct* as_script_struct(Struct* s) {
    return s && s->kind == ObjKind::ScriptStruct ? static_cast<ScriptStruct*>(s) : nullptr;
}

void fill_struct_members(Struct* s, uint8_t* buf);
int parse_tags(Linker& lk, Package& pkg, Reader& r, Struct* cls, uint8_t* value,
               InstanceStats* st, InstanceStats::PackageStats* ps);

// Puts a struct value into its type's default state: owned memory released,
// struct members initialised from their own ScriptStruct defaults.
void struct_reset(Struct* s, uint8_t* dst) {
    if (!s || !dst) return;
    struct_destroy(s, dst);
    ScriptStruct* ss = as_script_struct(s);
    if (ss && s->props_size > 0 && int32_t(ss->defaults.size()) >= s->props_size) {
        struct_copy(s, dst, ss->defaults.data());
        return;
    }
    fill_struct_members(s, dst);
}

void fill_struct_members(Struct* s, uint8_t* buf) {
    if (!s || !buf) return;
    for (Property* p : s->all_props) {
        if (!p || p->pk != PropKind::Struct) continue;
        Struct* sub = prop_struct_type(p);
        ScriptStruct* ss = as_script_struct(sub);
        if (!ss || ss->defaults.empty()) continue;
        const int32_t es = prop_element_stride(p);
        if (es <= 0) continue;
        for (int32_t i = 0; i < std::max(p->array_dim, 1); ++i)
            struct_copy(ss, buf + p->offset + size_t(i) * size_t(es), ss->defaults.data());
    }
}

// UArrayProperty::SerializeItem of Mirror's Edge (PC 0x011558d0): the elements of a list start from zero, not from the
// defaults of their struct. The later engine of the other game was not read and keeps the defaults.
bool lists_start_from_zero(const Ctx& c) { return c.pkg.summary().is_me(); }

bool is_binary(const ScriptStruct* s) { return s && (s->struct_flags & (kStructImmutable | kStructImmutableWhenCooked)) != 0; }

// PhysX primitive matrices serialize W first in each Plane row.
bool is_physx_matrix(const Property* pr, const Struct* type) {
    static const Name tm = names().make("TM"), matrix = names().make("Matrix"), box = names().make("KBoxElem"),
                      sphere = names().make("KSphereElem"), sphyl = names().make("KSphylElem");
    if (!(pr->name == tm) || !(type->name == matrix)) return false;
    const Name owner = pr->outer ? pr->outer->name : Name{};
    return owner == box || owner == sphere || owner == sphyl;
}

// The count of 4-byte numbers that are the whole value, in the order of the
// file. 0 for a value with any other member.
size_t plain_words(const Property* pr) {
    if (pr->pk == PropKind::Int || pr->pk == PropKind::Float) return 1;
    if (pr->pk != PropKind::Struct) return 0;
    const auto* type = as_script_struct(prop_struct_type(pr));
    if (!is_binary(type) || !type->trivial_copy || is_physx_matrix(pr, type)) return 0;
    size_t words = 0;
    for (const Property* p : type->all_props) {
        const auto one = plain_words(p);
        if (!one) return 0;
        words += one * size_t(p->array_dim);
    }
    return words;
}

// Collision hulls hold thousands of vectors. Take a run of numbers at once
// when all of it is there, else leave the error to the reader of one value.
bool read_words(Ctx& c, Reader& r, uint8_t* dst, size_t count) {
    if (count > (r.loaded() - std::min(r.loaded(), r.pos())) / 4 || !r.ok()) return false;
    r.bytes(dst, count * 4);
    if (!c.pkg.summary().big_endian()) return true;
    for (size_t i = 0; i < count; ++i) {
        uint32_t v;
        std::memcpy(&v, dst + i * 4, 4);
        v = __builtin_bswap32(v);
        std::memcpy(dst + i * 4, &v, 4);
    }
    return true;
}

// Only an import can name an object of another package.
Object* read_object(Ctx& c, Reader& r) {
    const int32_t index = r.i32();
    Object* o = c.lk.resolve(&c.pkg, index);
    if (index < 0 && o && (o->lifetime & kMayLeave) && o->package != &c.pkg) c.st->departing = true;
    return o;
}

// One value of property `pr` at `dst`. tag_size is the enclosing tag's Size for
// the top-level value and -1 for values nested in an array or a binary struct.
bool parse_value(Ctx& c, Property* pr, Reader& r, uint8_t* dst, int depth, int32_t tag_size) {
    if (!pr || !dst || depth > kMaxDepth) return false;
    switch (pr->pk) {
    case PropKind::Byte: {
        // An Enum byte is written as the name of the value (FName), also inside
        // arrays and binary structs; a top-level tag whose Size says one byte
        // carries the raw value instead.
        const bool has_enum = pr->ref && pr->ref->kind == ObjKind::Enum;
        if (!has_enum || tag_size == 1) {
            *dst = r.u8();
            return r.ok();
        }
        Name n = c.pkg.read_name(r);
        uint8_t v = 0;
        bool found = false;
        auto* en = static_cast<Enum*>(pr->ref);
        for (size_t i = 0; i < en->values.size(); ++i)
            if (en->values[i] == n) {
                v = uint8_t(i);
                found = true;
                break;
            }
        if (!found && !n.none()) {
            // Only report real misses: see below for NAME_None.
            ++c.st->enum_value_missing;
            record_error(c.st, "enum value " + names().str(n) + " missing on " + en->path());
        }
        // The writer puts NAME_None for the last value (UIFACE_MAX) and above, and the reader gives the last
        // value to any name that the Enum does not have: UByteProperty::SerializeItem, GOG 0x011551a0.
        if (!found && !en->values.empty()) v = uint8_t(en->values.size() - 1);
        *dst = v;
        return r.ok();
    }
    case PropKind::Int: {
        int32_t v = r.i32();
        std::memcpy(dst, &v, 4);
        return r.ok();
    }
    case PropKind::Float: {
        float v = r.f32();
        std::memcpy(dst, &v, 4);
        return r.ok();
    }
    case PropKind::Name: {
        Name n = c.pkg.read_name(r);
        std::memcpy(dst, &n, sizeof n);
        return r.ok();
    }
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component: {
        Object* o = read_object(c, r);
        std::memcpy(dst, &o, sizeof o);
        return r.ok();
    }
    case PropKind::Interface: {
        ScriptInterface si;
        si.object = read_object(c, r);
        si.iface = nullptr;
        std::memcpy(dst, &si, sizeof si);
        return r.ok();
    }
    case PropKind::Delegate: {
        ScriptDelegate d;
        d.object = read_object(c, r);
        d.function = c.pkg.read_name(r);
        std::memcpy(dst, &d, sizeof d);
        return r.ok();
    }
    case PropKind::Bool:
        // Only reached for a bool inside an array or a binary struct, where the
        // value is one byte.
        bool_set(pr, dst, r.u8() != 0);
        return r.ok();
    case PropKind::Str: {
        std::string s = r.fstring();
        if (!r.ok()) return false;
        str_set(*reinterpret_cast<ScriptArray*>(dst), s);
        return true;
    }
    case PropKind::Array: {
        Property* inner = prop_inner(pr);
        if (!inner) return false;
        const int32_t es = prop_element_stride(inner);
        if (es <= 0) return false;
        ScriptArray* a = reinterpret_cast<ScriptArray*>(dst);
        int32_t n = r.i32();
        if (!r.ok()) return false;
        if (n < 0 || (n > 0 && size_t(n) > r.remaining())) return false;
        for (int32_t i = 0; i < a->num; ++i)
            prop_destroy_elem(inner, static_cast<uint8_t*>(a->data) + size_t(i) * size_t(es));
        array_free(*a);
        array_resize(*a, n, es);
        if (const auto words = parse_slow ? 0 : plain_words(inner); words && size_t(es) == words * 4 && inner->array_dim <= 1 &&
            size_t(n) <= SIZE_MAX / 4 / words && read_words(c, r, static_cast<uint8_t*>(a->data), size_t(n) * words))
            return true;
        for (int32_t i = 0; i < a->num; ++i) {
            uint8_t* e = static_cast<uint8_t*>(a->data) + size_t(i) * size_t(es);
            if (inner->pk == PropKind::Struct) {
                Struct* ss = prop_struct_type(inner);
                if (ss && !lists_start_from_zero(c)) struct_reset(ss, e);
            }
            if (!parse_value(c, inner, r, e, depth + 1, -1)) return false;
        }
        return true;
    }
    case PropKind::Struct: {
        Struct* ss = prop_struct_type(pr);
        if (!ss) return false;
        ScriptStruct* script = as_script_struct(ss);
        const bool binary = is_binary(script);
        // UStructProperty::SerializeItem (PC 0x01154cb0) has no reset: the saved members are read over the value of the
        // class or the archetype, and a member that is not saved keeps it.
#ifdef AMR_TEST_SWITCHES
        if (test_switch::structs_lose_inherited) struct_reset(ss, dst);
#endif
        if (binary) {
            // Decode these named rows here before the generic immutable
            // reader projects the Plane layout into host fields.
            if (is_physx_matrix(pr, ss)) {
                for (const char* axis : {"XPlane", "YPlane", "ZPlane", "WPlane"}) {
                    const Property* row = ss->find_prop(names().make(axis));
                    const Struct* type = row ? prop_struct_type(row) : nullptr;
                    if (!type) return false;
                    for (const char* name : {"W", "X", "Y", "Z"}) {
                        Property* coordinate = type->find_prop(names().make(name));
                        if (!coordinate || !parse_value(c, coordinate, r,
                                dst + row->offset + coordinate->offset, depth + 1, -1)) return false;
                    }
                }
                return r.ok();
            }
            for (Property* sp : ss->all_props) {
                if (!sp) continue;
                if (sp->prop_flags & kBinarySkip) continue;
                const int32_t es = prop_element_stride(sp);
                if (es <= 0) continue;
                for (int32_t i = 0; i < std::max(sp->array_dim, 1); ++i)
                    if (!parse_value(c, sp, r, dst + sp->offset + size_t(i) * size_t(es),
                                     depth + 1, -1))
                        return false;
            }
            return r.ok();
        }
        const int tags = parse_tags(c.lk, c.pkg, r, ss, dst, c.st, c.ps);
        return tags >= 0;
    }
    default:
        return false;
    }
}

}  // namespace

void InstanceStats::count_unknown(const std::string& key) {
    auto it = unknown.find(key);
    if (it != unknown.end()) {
        ++it->second;
        return;
    }
    if (unknown.size() < 4000) unknown.emplace(key, 1);
}

void InstanceStats::count_mismatch(const std::string& key) {
    auto it = mismatch.find(key);
    if (it != mismatch.end()) {
        ++it->second;
        return;
    }
    if (mismatch.size() < 4000) mismatch.emplace(key, 1);
}

namespace {

// Folds one trial parse into the report.
void merge_stats(InstanceStats& dst, const InstanceStats& src) {
    dst.tags_parsed += src.tags_parsed;
    dst.tags_failed += src.tags_failed;
    dst.size_mismatch += src.size_mismatch;
    dst.type_mismatch += src.type_mismatch;
    dst.unknown_props += src.unknown_props;
    dst.bad_array_index += src.bad_array_index;
    dst.unsupported_props += src.unsupported_props;
    dst.enum_value_missing += src.enum_value_missing;
    dst.failures += src.failures;
    for (const auto& kv : src.packages) dst.packages[kv.first].tags += kv.second.tags;
    for (const auto& kv : src.unknown) {
        int& n = dst.unknown[kv.first];
        n += kv.second;
        if (dst.unknown.size() > 4000) dst.unknown.erase(kv.first);
    }
    for (const auto& kv : src.type_mismatch_pairs) dst.type_mismatch_pairs[kv.first] += kv.second;
    for (const auto& kv : src.mismatch) {
        int& n = dst.mismatch[kv.first];
        n += kv.second;
        if (dst.mismatch.size() > 4000) dst.mismatch.erase(kv.first);
    }
    for (const auto& e : src.errors)
        if (dst.errors.size() < 200) dst.errors.push_back(e);
}

}  // namespace

namespace {
int parse_tags(Linker& lk, Package& pkg, Reader& r, Struct* cls, uint8_t* value,
               InstanceStats* st, InstanceStats::PackageStats* ps) {
    perf::Zone zone(perf::kInstanceTags);
    InstanceStats local;
    InstanceStats* s = st ? st : &local;
    Ctx c{lk, pkg, s, ps};
    int applied = 0;
    for (;;) {
        if (!r.ok()) return -1;
        const Package::PreparedTag* prepared = pkg.prepared_tag(r.here());
        Name tag_name = prepared ? prepared->name : pkg.read_name(r);
        if (!r.ok()) return -1;
        if (tag_name.none()) { if (prepared) r.skip(8); break; }
        Name tag_type = prepared ? prepared->type : pkg.read_name(r);
        int32_t size = prepared ? prepared->size : r.i32();
        int32_t array_index = prepared ? prepared->array_index : r.i32();
        uint8_t bool_value = prepared ? prepared->boolean : 0;
        static const Name kStruct = names().make("StructProperty");
        static const Name kBool = names().make("BoolProperty");
        static const Name kByte = names().make("ByteProperty");
        if (prepared) {
            r.skip(prepared->value_offset);
        } else if (tag_type == kStruct) {
            pkg.read_name(r);  // StructName: the property's ref already names the type
        } else if (tag_type == kBool) {
            bool_value = pkg.summary().read_bool_tag(r);
        } else if (tag_type == kByte && !pkg.summary().is_me()) {
            pkg.read_name(r);  // EnumName
        }
        if (!r.ok()) return -1;
        // Built only for a diagnostic: the clean path used to concatenate two
        // names for every tag in the game.
        auto key_text = [&]() { return prop_key(cls, tag_name); };
        if (size < 0) {
            record_error(s, key_text() + ": negative tag size");
            r.fail();
            return -1;
        }
        const size_t start = r.pos();
        if (size_t(size) > r.remaining()) {
            ++s->size_mismatch;
            s->count_mismatch(key_text());
            record_error(s, key_text() + ": tag size " + std::to_string(size) + " past the body end");
            r.fail();
            return -1;
        }
        Reader vr(r.here(), size_t(size), pkg.summary().big_endian());
        Property* pr = value && cls ? cls->find_prop(tag_name) : nullptr;
        bool parsed = false;
        bool skipped = false;
        if (!pr) {
            ++s->unknown_props;
            if (s->unknown.find(key_text()) == s->unknown.end())
                record_error(s, key_text() + ": not a property of " + (cls ? names().str(cls->name) : "?"));
            s->count_unknown(key_text());
            skipped = true;
        } else {
            const int32_t dim = std::max(pr->array_dim, 1);
            const int32_t es = prop_element_stride(pr);
            if (array_index < 0 || array_index >= dim) {
                ++s->bad_array_index;
                s->count_unknown(key_text());
                record_error(s, key_text() + ": ArrayIndex " + std::to_string(array_index) + " of " +
                                     std::to_string(dim));
                skipped = true;
            } else if (es <= 0 || pr->pk == PropKind::Map) {
                ++s->unsupported_props;
                skipped = true;
            } else {
                const Name expected = kind_name(pr->pk);
                if (tag_type.index != expected.index) {
                    ++s->type_mismatch;
                    // Object-ish properties are written with the base type name
                    // (Class/Component/Interface as ObjectProperty); everything
                    // else is worth a diagnostic.
                    const bool object_ish =
                        tag_type.index == names().make("ObjectProperty").index &&
                        (pr->pk == PropKind::Class || pr->pk == PropKind::Component ||
                         pr->pk == PropKind::Interface);
                    const std::string pair =
                        names().str(tag_type) + " vs " + prop_kind_name(pr->pk);
                    auto it = s->type_mismatch_pairs.find(pair);
                    if (it != s->type_mismatch_pairs.end()) ++it->second;
                    else if (s->type_mismatch_pairs.size() < 200)
                        s->type_mismatch_pairs.emplace(pair, 1);
                    if (!object_ish)
                        record_error(s, key_text() + ": tag type " + names().str(tag_type) +
                                             ", property " + prop_kind_name(pr->pk));
                }
                uint8_t* dst = value + pr->offset + size_t(array_index) * size_t(es);
                if (pr->pk == PropKind::Bool) {
                    bool_set(pr, dst, bool_value != 0);
                    parsed = true;
                } else {
                    parsed = parse_value(c, pr, vr, dst, 0, size);
                }
            }
        }
        if (parsed && vr.pos() == size_t(size)) {
            ++applied;
            ++s->tags_parsed;
            if (c.ps) ++c.ps->tags;
        } else if (!skipped) {
            ++s->tags_failed;
            ++s->size_mismatch;
            if (s->mismatch.find(key_text()) == s->mismatch.end())
                record_error(s, key_text() + ": value used " + std::to_string(vr.pos()) + " of " +
                                     std::to_string(size) + " bytes");
            s->count_mismatch(key_text());
        }
        r.seek(start + size_t(size));
        if (!r.ok()) return -1;
    }
    return applied;
}
}  // namespace

int parse_tagged_properties(Linker& lk, Package& pkg, Reader& r, Struct* cls, uint8_t* value,
                            InstanceStats* st) {
    InstanceStats::PackageStats* ps = nullptr;
    if (st) ps = &st->packages[pkg.name()];
    return parse_tags(lk, pkg, r, cls, value, st, ps);
}

// ---------------------------------------------------------------------------
// Instantiation.
// ---------------------------------------------------------------------------
namespace {

class Instancer {
public:
    Instancer(Linker& lk, InstanceStats* st, bool rebuild = false)
        : keep_built(rebuild), lk_(lk), st_(st), slots_(rebuild ? 0 : lk.objects().size()) {}
    void defaults_for(ScriptStruct* ss) { build_defaults(ss, 0); }
    bool ensure(Object* o, int depth);
    const bool keep_built;  // what has its values already is not built again

private:
    bool build(Object* o, int depth);
    bool build_defaults(ScriptStruct* ss, int depth);
    bool parse_body(Object* o, uint8_t* buf, const Struct* src_cls, const uint8_t* src);
    // Restores an instance buffer to the value it starts from.
    void reset_value(Struct* cls, uint8_t* buf, const Struct* src_cls, const uint8_t* src);
    // Locates the tagged list and parses it. `after` is the body position the
    // list follows; returns the parse result and the absolute end position.
    bool parse_list(Object* o, size_t after, const Reader& body, uint8_t* buf,
                    const Struct* src_cls, const uint8_t* src, InstanceStats* out, size_t* ended,
                    InstanceStats::PackageStats* ps);
    void copy_from(const Struct* src_cls, const Struct* dst_cls, uint8_t* dst, const uint8_t* src);

    Linker& lk_;
    InstanceStats* st_;
    // Full loads visit the linked slots in order. A small rebuild or an
    // archetype outside that table still needs pointer identity.
    std::vector<uint8_t> slots_;
    std::unordered_map<Object*, uint8_t> other_;
    std::unordered_set<ScriptStruct*> done_defaults_;
    std::unordered_set<ScriptStruct*> visiting_;
};

bool Instancer::build_defaults(ScriptStruct* ss, int depth) {
    perf::Zone zone(perf::kInstanceDefaults);
    if (!ss) return false;
    if (done_defaults_.count(ss)) return true;
    if (depth > kMaxDepth || !visiting_.insert(ss).second) {
        record_error(st_, ss->path() + ": ScriptStruct default recursion");
        return false;
    }
    const int32_t size = std::max(ss->props_size, 0);
    std::vector<uint8_t> buf(size_t(size > 0 ? size : 0), 0);
    uint8_t dummy = 0;
    uint8_t* dst = size > 0 ? buf.data() : &dummy;
    if (ScriptStruct* sup = as_script_struct(ss->super)) {
        if (build_defaults(sup, depth + 1) && !sup->defaults.empty() && size > 0) {
            // The derived defaults own their strings and arrays. A byte copy
            // would alias the base, including when a tag overrides a value.
            copy_from(sup, ss, dst, sup->defaults.data());
        }
    }
    fill_struct_members(ss, dst);
    if (ss->defaults_offset >= 0 && ss->package && ss->export_index >= 0) {
        Reader r = ss->package->export_reader(size_t(ss->export_index));
        if (size_t(ss->defaults_offset) <= r.size()) {
            r.seek(size_t(ss->defaults_offset));
            if (!r.ok() || parse_tagged_properties(lk_, *ss->package, r, ss, dst, st_) < 0)
                record_error(st_, ss->path() + ": defaults did not parse");
        }
    }
    if (!ss->defaults.empty()) struct_destroy(ss, ss->defaults.data());
    ss->defaults = std::move(buf);
    visiting_.erase(ss);
    done_defaults_.insert(ss);
    ++st_->struct_defaults;
    return true;
}

void Instancer::copy_from(const Struct* src_cls, const Struct* dst_cls, uint8_t* dst,
                          const uint8_t* src) {
    perf::Zone zone(perf::kInstanceCopy);
    if (!src_cls || !dst_cls || !dst || !src) return;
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

bool Instancer::ensure(Object* o, int depth) {
    if (!o || o->kind != ObjKind::Object) return false;
    if (keep_built && o->props) return true;
    auto& state = o->id < slots_.size() && lk_.object(o->id) == o ? slots_[o->id] : other_[o];
    if (state == 2) return o->props != nullptr;
    if (state == 1) return false;  // already being built: an archetype cycle
    state = 1;
    const bool ok = build(o, depth);
    state = 2;
    return ok && o->props != nullptr;
}

bool Instancer::build(Object* o, int depth) {
    // Everything before the body parse: the property buffer, and the CDO and
    // archetype chain that supplies its starting value. Scoped by hand so it
    // stops where the body parse starts; Zone would cover that too.
    const uint64_t t_floor = perf::on ? perf::now_us() : 0;
    Class* cls = o->cls;
    if (!cls || !cls->linked || cls->intrinsic) {
        ++st_->skipped_class;
        return false;
    }
    if (!o->package || o->export_index < 0 || o->synthesized) {
        ++st_->skipped_other;
        return false;
    }
    if (depth > kMaxDepth) {
        ++st_->failures;
        record_error(st_, o->path() + ": instantiation recursion");
        return false;
    }
    const int32_t size = std::max(cls->props_size, 0);
    uint8_t* buf = static_cast<uint8_t*>(std::calloc(1, size_t(size > 0 ? size : 1)));
    if (!buf) {
        ++st_->failures;
        record_error(st_, o->path() + ": out of memory for property storage");
        return false;
    }

    const bool is_cdo = (o->flags & kClassDefaultObjectFlag) != 0;
    const Struct* src_cls = nullptr;
    const uint8_t* src = nullptr;
    if (is_cdo) {
        Class* sup = cls->super_class();
        Object* base = sup ? sup->cdo : nullptr;
        if (base && base != o && ensure(base, depth + 1) && base->props) {
            src_cls = base->cls;
            src = base->props;
        }
    }
    if (!src && o->archetype && o->archetype != o && ensure(o->archetype, depth + 1) &&
        o->archetype->props) {
        src_cls = o->archetype->cls;
        src = o->archetype->props;
    }
    if (!src && cls->cdo && cls->cdo != o && ensure(cls->cdo, depth + 1) && cls->cdo->props) {
        src_cls = cls->cdo->cls;
        src = cls->cdo->props;
    }
    // parse_body's first tag-list attempt resets the buffer to the same
    // starting value; doing it here as well destroyed and deep-copied every
    // property twice per object.
    if (perf::on) perf::add_us(perf::kInstanceFloor, perf::now_us() - t_floor);
    if (o->props) {
        struct_destroy(cls, o->props);
        std::free(o->props);
    }
    o->props = buf;
    o->props_size = size;
    if (!parse_body(o, buf, src_cls, src)) return false;
    if (is_cdo || cls->cdo == o) ++st_->cdos;
    if (o->flags & kArchetypeObjectFlag) ++st_->archetypes;
    return true;
}

void Instancer::reset_value(Struct* cls, uint8_t* buf, const Struct* src_cls, const uint8_t* src) {
    perf::Zone zone(perf::kInstanceReset);
    struct_destroy(cls, buf);
    if (src) copy_from(src_cls, cls, buf, src);
    else fill_struct_members(cls, buf);
}

bool Instancer::parse_list(Object* o, size_t after, const Reader& body, uint8_t* buf,
                           const Struct* src_cls, const uint8_t* src, InstanceStats* out,
                           size_t* ended, InstanceStats::PackageStats* ps) {
    // One Reader over the (already fetched) body, copied per attempt: a
    // subobject may try five layouts, and each export_reader() call is a body
    // lookup the parser does not need to repeat for bytes it already holds.
    auto parse_at = [&](size_t off, InstanceStats* s, size_t* end) -> int {
        Reader t = body;
        if (after + off > t.size()) return -1;
        t.seek(after + off);
        reset_value(o->cls, buf, src_cls, src);
        // UAudioComponent supplies this native constructor default. Seed the
        // CDO before parsing tags so explicit zeroes still disable subtitles.
        if ((o->flags & RF_ClassDefaultObject) && o->package->summary().is_me() &&
            o->cls == lk_.find_class("Engine.AudioComponent")) {
            auto* p = o->cls->find_prop(names().make("SubtitlePriority"));
            const float priority = 1.f;
            if (p && p->pk == PropKind::Float && p->offset >= 0 && p->offset <= o->props_size - 4)
                std::memcpy(buf + p->offset, &priority, sizeof priority);
        }
        *s = InstanceStats();
        const int tags = parse_tags(lk_, *o->package, t, o->cls, buf, s, ps);
        *end = t.pos();
        return tags;
    };
    auto clean = [](const InstanceStats& s, int tags) {
        return tags >= 0 && s.unknown_props == 0 && s.size_mismatch == 0 &&
               s.bad_array_index == 0 && s.unsupported_props == 0 && s.tags_failed == 0;
    };
    // Evidence that a tag list starts here: it opens with a property of the class.
    auto opens_on_property = [&](size_t off) {
        Reader t = body;
        if (after + off + 8 > t.size()) return false;
        t.seek(after + off);
        const Name n = o->package->read_name(t);
        return t.ok() && !n.none() && o->cls->find_prop(n) != nullptr;
    };
    // PC component instances precede NetIndex with an object reference
    // and, on a default template, an FName. A valid list may be empty.
    if (o->package->summary().is_me() && !(o->flags & RF_ClassDefaultObject) &&
        o->is_a(lk_.find_class("Core.Component"))) {
        const size_t prefix = o->outer && (o->outer->flags & RF_ClassDefaultObject) ? 12 : 4;
        const int n = parse_at(prefix, out, ended);
        if (clean(*out, n)) {
            ++st_->subobject_preludes;
            return true;
        }
    }
    // The plain layout: NetIndex, then the tagged list.
    int tags = parse_at(0, out, ended);
    if (clean(*out, tags)) return true;
    // Components of class default objects and level subobjects carry a small
    // template record (a name index plus a counter) between NetIndex and the
    // list; in the game's packages the record is 4, 8, 12 or 16 bytes long.
    // Take the shortest offset whose list opens on a property and parses
    // without an unknown name or a length mismatch.
    if (o->outer && o->outer->export_index >= 0) {
        for (size_t off : {size_t(4), size_t(8), size_t(12), size_t(16)}) {
            if (!opens_on_property(off)) continue;
            InstanceStats s;
            size_t end = 0;
            const int n = parse_at(off, &s, &end);
            if (!clean(s, n)) continue;
            *out = s;
            *ended = end;
            ++st_->subobject_preludes;
            return true;
        }
    }
    // Nothing parsed cleanly: keep the plain layout so the report names it.
    parse_at(0, out, ended);
    return false;
}

bool Instancer::parse_body(Object* o, uint8_t* buf, const Struct* src_cls, const uint8_t* src) {
    perf::Zone zone(perf::kInstanceBody);
    // The body fetch is the only file read an instance has: an instance body
    // keeps its tagged prefix and skips the cooked native tail, so this call
    // walks the tag headers on disk (one package read per step of the scan).
    // Timed apart from the parse so a console run separates I/O from parsing.
    const uint64_t t_read = perf::on ? perf::now_us() : 0;
    Reader r = o->package->export_reader(size_t(o->export_index));
    if (perf::on) perf::add_us(perf::kInstanceBodyRead, perf::now_us() - t_read);
    InstanceStats::PackageStats& ps = st_->packages[o->package->name()];
    bool header_ok = true;
    if (o->package->summary().has_state_frame(o->flags)) {
        const int32_t node = r.i32();  // Node
        r.i32();                       // StateNode
        r.u64();                       // ProbeMask
        r.skip(o->package->summary().latent_bytes());
        const int32_t n = r.i32();
        if (!r.ok() || n < 0 || n > 4096) {
            header_ok = false;
        } else {
            r.skip(size_t(n) * 12);  // StateStack: State, Node, Offset
            if (node != 0) r.i32();  // Offset
        }
    }
    r.i32();  // NetIndex
    if (!r.ok()) header_ok = false;
    if (!header_ok) {
        ++st_->failures;
        ++ps.failures;
        reset_value(o->cls, buf, src_cls, src);
        record_error(st_, o->path() + ": bad instance body header");
        return false;
    }
    InstanceStats parsed;
    size_t end = r.pos();
    parse_list(o, r.pos(), r, buf, src_cls, src, &parsed, &end, &ps);
    take_template_name(lk_, o, r);
    if (!vita::rooftop_light && r.size() > end + 8 && o->package->summary().is_me()) MeLightVolumes::keep(o);
    merge_stats(*st_, parsed);
    const int64_t native = int64_t(r.size()) - int64_t(end);
    if (native > 0) {
        st_->native_bytes += native;
        ps.native_bytes += native;
    }
    ++st_->objects;
    ++ps.objects;
    return true;
}

}  // namespace

void take_template_name(Linker& lk, Object* o, Reader record) {
    if (!o->package->summary().is_me() || !o->outer || !(o->outer->flags & RF_ClassDefaultObject) ||
        (o->flags & RF_ClassDefaultObject) || !o->is_a(lk.find_class("Core.Component"))) return;
    const auto* field = o->cls->find_prop(names().make("TemplateName"));
    if (!field || field->pk != PropKind::Name || !o->props) return;
    const Name name = o->package->read_name(record);
    if (record.ok()) std::memcpy(o->props + field->offset, &name, sizeof name);
}

bool instantiate_all(Linker& lk, InstanceStats* st, const std::function<void()>& after_defaults) {
    InstanceStats local;
    InstanceStats* s = st ? st : &local;
    Instancer inst(lk, s);
    const auto now = [] { return perf::on ? perf::now_us() : 0; };
    uint64_t t = now();
    // ScriptStruct defaults first: they are the initial value of every
    // struct-typed property.
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::ScriptStruct) continue;
        auto* ss = static_cast<ScriptStruct*>(o);
        if (!ss->linked || ss->synthesized) continue;
        inst.defaults_for(ss);
    }
    s->us_struct_defaults = now() - t;
    t = now();
    // Class default objects, including ones nothing references.
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Class) continue;
        auto* c = static_cast<Class*>(o);
        if (c->cdo && c->cdo->kind == ObjKind::Object) inst.ensure(c->cdo, 0);
    }
    s->us_class_defaults = now() - t;
    // Config belongs here: the CDOs exist, the level objects do not yet.
    if (after_defaults) after_defaults();
    t = now();
    // Archetypes and level objects (each pulls in the archetype it inherits from).
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Object) continue;
        inst.ensure(o, 0);
    }
    s->us_objects = now() - t;
    return s->failures == 0;
}

bool build_again(Linker& lk, const std::vector<Object*>& objects, InstanceStats* st) {
    Instancer inst(lk, st, true);
    bool all = true;
    for (Object* o : objects) all = inst.ensure(o, 0) && all;
    return all;
}

}  // namespace amr
