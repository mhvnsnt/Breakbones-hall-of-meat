// Animation decoder: see anim.h for the layout and docs/SKELETAL.md for the
// inventory. The native field layout follows UE Viewer's UAnimSequence decoder
// (MIT, Unreal/UnrealMesh/UnAnim3.cpp) for package version 690.
#include "core/anim.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>

#include "core/detmath.h"
#include "core/linker.h"
#include "core/props.h"

namespace amr {
namespace {

inline uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline int32_t bei32(const uint8_t* p) { return int32_t(be32(p)); }
inline uint16_t be16(const uint8_t* p) { return uint16_t((uint16_t(p[0]) << 8) | p[1]); }
inline float bef32(const uint8_t* p) {
    const uint32_t v = be32(p);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
inline Vec3 bevec(const uint8_t* p) { return Vec3{bef32(p), bef32(p + 4), bef32(p + 8)}; }
inline bool in_range(size_t pos, size_t need, size_t size) {
    return pos <= size && need <= size - pos;
}

Property* find_prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}
bool get_int(Object* o, const char* name, int32_t* out) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return false;
    if (p->pk == PropKind::Int) {
        std::memcpy(out, o->props + p->offset, 4);
        return true;
    }
    if (p->pk == PropKind::Byte) {
        *out = int32_t(*(o->props + p->offset));
        return true;
    }
    return false;
}
bool get_float(Object* o, const char* name, float* out) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return false;
    std::memcpy(out, o->props + p->offset, 4);
    return true;
}
bool get_bool(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}
Name get_name(Object* o, const char* name) {
    Name n;
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Name || !o->props) return n;
    std::memcpy(&n, o->props + p->offset, sizeof n);
    return n;
}
ScriptArray* get_array(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return nullptr;
    void* const data = o->props + p->offset;
    assert(reinterpret_cast<uintptr_t>(data) % alignof(ScriptArray) == 0);
    return static_cast<ScriptArray*>(data);
}

// Aligns a cursor to four bytes the way UE3's key arrays do.
inline size_t align4(size_t p) { return (p + 3) & ~size_t(3); }

bool read_stream_vec(const uint8_t* s, size_t n, size_t pos, int32_t format, const Vec3& mins,
                     const Vec3& ranges, Vec3* out) {
    switch (format) {
        case kAcfNone:
        case kAcfFloat96NoW:
            if (!in_range(pos, 12, n)) return false;
            *out = decode_vec_float96(s + pos);
            return true;
        case kAcfFixed48NoW:
            if (!in_range(pos, 6, n)) return false;
            *out = decode_vec_fixed48(s + pos);
            return true;
        case kAcfIntervalFixed32NoW:
            if (!in_range(pos, 4, n)) return false;
            *out = decode_vec_interval_fixed32(be32(s + pos), mins, ranges);
            return true;
        case kAcfIdentity:
            *out = Vec3{0, 0, 0};
            return true;
        default:
            return false;
    }
}

bool read_stream_quat(const uint8_t* s, size_t n, size_t pos, int32_t format, const Vec3& mins,
                      const Vec3& ranges, Quat* out) {
    switch (format) {
        case kAcfNone:
            if (!in_range(pos, 16, n)) return false;
            *out = Quat{bef32(s + pos), bef32(s + pos + 4), bef32(s + pos + 8), bef32(s + pos + 12)};
            return true;
        case kAcfFloat96NoW:
            if (!in_range(pos, 12, n)) return false;
            *out = decode_quat_float96no(bef32(s + pos), bef32(s + pos + 4), bef32(s + pos + 8));
            return true;
        case kAcfFixed48NoW:
            if (!in_range(pos, 6, n)) return false;
            *out = decode_quat_fixed48no(be16(s + pos), be16(s + pos + 2), be16(s + pos + 4));
            return true;
        case kAcfFixed32NoW:
            if (!in_range(pos, 4, n)) return false;
            *out = decode_quat_fixed32no(be32(s + pos));
            return true;
        case kAcfIntervalFixed32NoW:
            if (!in_range(pos, 4, n)) return false;
            *out = decode_quat_interval_fixed32no(be32(s + pos), mins, ranges);
            return true;
        case kAcfFloat32NoW:
            if (!in_range(pos, 4, n)) return false;
            *out = decode_quat_float32no(be32(s + pos));
            return true;
        case kAcfIdentity:
            *out = Quat{};
            return true;
        default:
            return false;
    }
}

int32_t key_size(int32_t format, bool quat) {
    switch (format) {
        case kAcfNone: return quat ? 16 : 12;
        case kAcfFloat96NoW: return 12;
        case kAcfFixed48NoW: return 6;
        case kAcfIntervalFixed32NoW: return 4;
        case kAcfFixed32NoW: return quat ? 4 : -1;
        case kAcfFloat32NoW: return quat ? 4 : -1;
        case kAcfIdentity: return 0;
        default: return -1;
    }
}

}  // namespace

// --- generic cooked body ----------------------------------------------------
static bool find_tail(const Package& pkg, const ExportEntry& ex, NameTable& table, CookedBody* out);

// Without a limit the read uses up the kept bytes of the export.
static bool read_body(const Package& pkg, size_t export_index, CookedBody* out, NameTable& table,
                      std::optional<size_t> limit = {}) {
    out->ok = false;
    out->owned.clear();
    out->data = nullptr;
    out->size = 0;
    out->tail = 0;
    if (export_index >= pkg.exports().size()) {
        out->error = "export index out of range";
        return false;
    }
    const ExportEntry& ex = pkg.exports()[export_index];
    if (ex.serial_size <= 0 || ex.serial_offset < 0) {
        out->error = "empty export body";
        return false;
    }
    size_t omitted_prefix = 0;
    if (limit) {
        // The full read of a mesh or a clip comes later and needs the kept bytes.
        const auto size = std::min(*limit, size_t(ex.serial_size));
        if (pkg.released()) {
            if (!pkg.peek_native_export(export_index, size, out->owned)) {
                out->error = "export not retained";
                return false;
            }
        } else if (out->owned.resize(size); !pkg.read_range(uint64_t(ex.serial_offset), out->owned.data(), size)) {
            out->error = "short package read";
            return false;
        }
    } else if (!pkg.read_native_export(export_index, out->owned, &out->error, &omitted_prefix)) {
        return false;
    }
    const uint8_t* d = out->owned.data();
    const size_t n = out->owned.size();
    out->data = d;
    out->size = n;
    if (omitted_prefix) {
        out->ok = true;
        return true;
    }
    return find_tail(pkg, ex, table, out);
}

// The end of the tagged properties in the bytes of `out`.
static bool find_tail(const Package& pkg, const ExportEntry& ex, NameTable& table, CookedBody* out) {
    const uint8_t* d = out->data;
    const size_t n = out->size;
    size_t base = 0;
    const auto& profile = pkg.summary();
    if (profile.has_state_frame(ex.object_flags)) {
        Reader frame(d, n, profile.big_endian());
        const int32_t node = frame.i32();
        frame.skip(12 + profile.latent_bytes());
        const int32_t count = frame.i32();
        if (!frame.ok()) {
            out->error = "truncated stack prefix";
            return false;
        }
        base = frame.pos();
        if (count < 0 || count > 4096 || !in_range(base, size_t(count) * 12, n)) {
            out->error = "bad stack prefix";
            return false;
        }
        base += size_t(count) * 12;
        if (node != 0) base += 4;
    }
    if (!in_range(base, 4, n)) {
        out->error = "truncated net index";
        return false;
    }
    base += 4;  // NetIndex

    // A subobject export may carry the template record between NetIndex and
    // the tag list. Try the start right after NetIndex first: every mesh and
    // every AnimSequence in this cook has its tags there, and a wrong offset
    // can parse a few values as a shorter, bogus tag list.
    const size_t offsets[] = {0, 4, 8, 12, 16};
    size_t best_end = 0, empty_end = 0;
    bool found = false;
    for (size_t k = 0; k < 5; ++k) {
        const size_t start = base + offsets[k];
        if (start > n) continue;
        Reader r(d, n, profile.big_endian());
        r.seek(start);
        size_t tags = 0;
        bool ended = false;
        for (int guard = 0; guard < 65536; ++guard) {
            const Name name = pkg.read_name(r);
            if (!r.ok()) break;
            if (name.none() && name.number == 0) {
                ended = true;
                break;
            }
            const Name type = pkg.read_name(r);
            if (!r.ok()) break;
            const int32_t size = r.i32();
            r.i32();  // array index
            if (!r.ok()) break;
            if (type == table.make("StructProperty")) {
                pkg.read_name(r);
            } else if (type == table.make("BoolProperty")) {
                profile.read_bool_tag(r);
            } else if (!profile.is_me() && type == table.make("ByteProperty")) {
                pkg.read_name(r);
            }
            if (!r.ok() || size < 0) break;
            r.skip(size_t(size));
            if (!r.ok()) break;
            ++tags;
        }
        if (ended && tags > 0) {
            best_end = r.pos();
            found = true;
            break;
        }
        if (ended && k == 0) empty_end = r.pos();
    }
    if (!found) {
        out->tail = empty_end;
        out->error = empty_end ? "no tagged property" : "tagged property list did not end";
        return false;
    }
    out->tail = best_end;
    out->ok = true;
    return true;
}

bool read_cooked_body_prefix(const Package& pkg, size_t export_index, size_t limit, CookedBody* out) {
    return read_body(pkg, export_index, out, names(), limit);
}

size_t Package::native_start(size_t index, const std::vector<uint8_t>& body) const {
    CookedBody view;
    view.data = body.data();
    view.size = body.size();
    return find_tail(*this, exports_[index], name_table(), &view) ? view.tail : 0;
}

size_t Package::stage_native_assets(size_t budget, StageMisses* skipped) {
    if (released_ || staged_assets_) return 0;
    auto staged = std::make_unique<StagedAssets>();
    NativeExportEncoder encoder;
    size_t used = 0;
    const auto sequence = name_table().make("AnimSequence");
    const auto mesh = name_table().make("SkeletalMesh");
    const auto model = name_table().make("Model");
    const auto level = name_table().make("Level");
    const auto rig = name_table().make("FaceFXAsset");
    const auto clips = name_table().make("FaceFXAnimSet");
    const auto miss = [&](size_t n) {
        if (skipped) { ++skipped->count; skipped->bytes += n; }
    };
    // Reserve the reads needed during binding before optional compression fills the arena.
    // Even a mesh too big for the encoder can supply its skeleton here.
    for (const auto& ex : exports_) {
        if (ex.serial_size <= 0 || ex.serial_offset < 0 || !ex.class_index ||
            (ex.object_flags & RF_ClassDefaultObject) || ex.class_index > int64_t(exports_.size()) ||
            -int64_t(ex.class_index) > int64_t(imports_.size())) continue;
        const auto type = index_name(ex.class_index);
        if (type != mesh && type != rig && type != clips) continue;
        const size_t count = type == mesh ? std::min<size_t>(ex.serial_size, kFigurePrefix) : size_t(ex.serial_size);
        if (count + 128 > budget - used) { if (type != mesh) miss(count); continue; }
        std::vector<uint8_t> bytes(count);
        if (!read_range(ex.serial_offset, bytes.data(), count)) { if (type != mesh) miss(count); continue; }
        used += bytes.capacity() + 128;
        staged->ranges.emplace(ex.serial_offset, std::move(bytes));
    }
    for (size_t i = 0; i < exports_.size(); ++i) {
        const auto& ex = exports_[i];
        if (ex.serial_size <= 0 || ex.serial_offset < 0 || !ex.class_index ||
            (ex.object_flags & RF_ClassDefaultObject)) continue;
        if (ex.class_index > int64_t(exports_.size()) || -int64_t(ex.class_index) > int64_t(imports_.size()))
            continue;
        const auto type = index_name(ex.class_index);
        const size_t size = size_t(ex.serial_size);
        if (type == model || type == level) {
            // A level needs only its actor array. Large model exports can
            // contain the world BSP, unrelated to a volume's brush bounds.
            const size_t count = type == level ? std::min<size_t>(size, 64*1024) : size;
            if (count > 512*1024 || used + count + 128 > budget) { miss(count); continue; }
            std::vector<uint8_t> bytes(count);
            if (!read_range(ex.serial_offset, bytes.data(), count)) { miss(count); continue; }
            used += bytes.capacity() + 128;
            staged->ranges.emplace(ex.serial_offset, std::move(bytes));
            continue;
        }
        if (type != sequence && type != mesh) continue;
        // Allow for the input, trimmed tail, encoder scratch and compressed
        // result. Each export is compressed before reading the next.
        if (used + 4ull * size + 2*1024*1024 > budget) { miss(size); continue; }
        CookedBody body;
        size_t tail = 0;
        if (type == sequence) {
            if (read_body(*this, i, &body, name_table()) && body.tail < size)
                tail = body.tail;
        } else if (!read_native_export(i, body.owned)) { miss(size); continue; }
        if (body.owned.size() != size) { miss(size); continue; }
        const size_t start = type == mesh ? native_start(i, body.owned) : 0;
        if (tail) body.owned = std::vector<uint8_t>(body.owned.begin() + tail, body.owned.end());
        encoder.compress_if_smaller(body.owned, 1);
        used += body.owned.capacity() + 128;
        staged->candidates.emplace(i, RetainedNativeExport{std::move(body.owned), tail}).first->second.native_start = start;
    }
    staged_assets_ = std::move(staged);
    return used;
}

bool read_cooked_body(const Package& pkg, size_t export_index, CookedBody* out) {
    return read_body(pkg, export_index, out, names());
}

bool anim_whole_keys = std::getenv("ME_WHOLE_KEYS") != nullptr;

// --- key decoders -----------------------------------------------------------
Vec3 decode_vec_float96(const uint8_t* p) { return bevec(p); }

Vec3 decode_vec_fixed48(const uint8_t* p) {
    // UE3's fixed-48 vector covers -128..128 units.
    const float scale = 128.0f / 32767.0f;
    return Vec3{(float(be16(p)) - 32767.0f) * scale,
                (float(be16(p + 2)) - 32767.0f) * scale,
                (float(be16(p + 4)) - 32767.0f) * scale};
}

Vec3 decode_vec_interval_fixed32(uint32_t bits, const Vec3& mins, const Vec3& ranges) {
    const uint32_t x = bits & 0x3FFu;
    const uint32_t y = (bits >> 10) & 0x7FFu;
    const uint32_t z = (bits >> 21) & 0x7FFu;
    return Vec3{(float(x) / 511.0f - 1.0f) * ranges.x + mins.x,
                (float(y) / 1023.0f - 1.0f) * ranges.y + mins.y,
                (float(z) / 1023.0f - 1.0f) * ranges.z + mins.z};
}

Quat decode_quat_float96no(float x, float y, float z) {
    const float w2 = 1.0f - (x * x + y * y + z * z);
    return quat_normalize(Quat{x, y, z, w2 > 0.0f ? detmath::sqrt(w2) : 0.0f});
}

Quat decode_quat_fixed48no(uint16_t ix, uint16_t iy, uint16_t iz) {
    // Keep the rounded sum from Float96 W reconstruction for normalization.
    // Fixed48 inputs are finite. Either xyz2 >= 0.5 or w2 >= 0.5, so the
    // near-zero fallback in quat_normalize cannot apply. Keep the rounded
    // W product and reciprocal: the reconstructed length need not be one.
    const float x = (float(ix) - 32767.f) / 32767.f;
    const float y = (float(iy) - 32767.f) / 32767.f;
    const float z = (float(iz) - 32767.f) / 32767.f;
    const float xyz2 = x * x + y * y + z * z;
    const float w2 = 1.f - xyz2;
#if defined(__arm__) && defined(__clang__) && __has_builtin(__builtin_elementwise_sqrt)
    // The argument is nonnegative. Clang can use scalar VSQRT without
    // saving five VFP registers for a possible libm errno call.
    const float w = __builtin_elementwise_sqrt(w2 > 0.f ? w2 : 0.f);
#else
    const float w = w2 > 0.f ? std::sqrt(w2) : 0.f;
#endif
    const float scale = 1.f / std::sqrt(xyz2 + w * w);
    return {x * scale, y * scale, z * scale, w * scale};
}

Quat decode_quat_fixed32no(uint32_t bits) {
    // X:11, Y:11, Z:10, each mapped -1..1.
    const int32_t qx = int32_t(bits >> 21) & 0x7FF;
    const int32_t qy = int32_t(bits >> 10) & 0x7FF;
    const int32_t qz = int32_t(bits) & 0x3FF;
    return decode_quat_float96no(float(qx) / 1023.0f - 1.0f, float(qy) / 1023.0f - 1.0f,
                                 float(qz) / 511.0f - 1.0f);
}

Quat decode_quat_interval_fixed32no(uint32_t bits, const Vec3& mins, const Vec3& ranges) {
    const int32_t qx = int32_t(bits >> 21) & 0x7FF;
    const int32_t qy = int32_t(bits >> 10) & 0x7FF;
    const int32_t qz = int32_t(bits) & 0x3FF;
    return decode_quat_float96no((float(qx) / 1023.0f - 1.0f) * ranges.x + mins.x,
                                 (float(qy) / 1023.0f - 1.0f) * ranges.y + mins.y,
                                 (float(qz) / 511.0f - 1.0f) * ranges.z + mins.z);
}

Quat decode_quat_float32no(uint32_t bits) {
    // The 11-bit X/Y and 10-bit Z are custom mini-floats: three exponent bits
    // biased by 123 and 7/6 mantissa bits, as in UE Viewer's converter.
    const uint32_t ix = bits >> 21;
    const uint32_t iy = (bits >> 10) & 0x7FF;
    const uint32_t iz = bits & 0x3FF;
    auto make = [](uint32_t v, int mant_bits) {
        const uint32_t exp = ((v >> (mant_bits + 1)) & 7) + 123;
        const uint32_t mant = (v & ((1u << (mant_bits + 1)) - 1u)) << (23 - (mant_bits + 1));
        const uint32_t pattern = (exp << 23) | mant;
        float f;
        std::memcpy(&f, &pattern, 4);
        return f;
    };
    float x = make(ix, 7);
    float y = make(iy, 7);
    float z = make(iz, 6);
    return decode_quat_float96no(x, y, z);
}

// --- sequence decoder -------------------------------------------------------
bool describe_anim_sequence(Object* sequence, AnimSequenceSource* source, std::string* error) {
    auto* out = &source->metadata;
    out->ok = false;
    auto fail = [&](const std::string& why) {
        out->error = why;
        if (error) *error = why;
        return false;
    };
    if (!sequence || !sequence->package || sequence->export_index < 0)
        return fail("not a package export");
    out->object = sequence;
    out->object_name = names().str(sequence->name);
    out->name = names().str(get_name(sequence, "SequenceName"));
    int32_t value = 0;
    if (get_int(sequence, "NumFrames", &value)) out->num_frames = value;
    if (get_float(sequence, "SequenceLength", &out->length)) {
    } else {
        out->length = out->num_frames > 0 ? float(out->num_frames) / 30.0f : 0.0f;
    }
    if (get_float(sequence, "RateScale", &out->rate_scale)) {
    } else {
        out->rate_scale = 1.0f;
    }
    out->additive = get_bool(sequence, "bIsAdditive");
    out->additive_built_looping = get_bool(sequence, "bAdditiveBuiltLooping");
    out->no_looping_interpolation = get_bool(sequence, "bNoLoopingInterpolation");
    if (get_int(sequence, "TranslationCompressionFormat", &value)) out->trans_format = value;
    if (get_int(sequence, "RotationCompressionFormat", &value)) out->rot_format = value;
    if (get_int(sequence, "KeyEncodingFormat", &value)) out->key_format = value;
    if (out->num_frames <= 0) return fail("no frames");
    if (out->key_format != 0) return fail("key encoding " + std::to_string(out->key_format) +
                                          " (only uniform AKF_None is implemented)");

    ScriptArray* offsets = get_array(sequence, "CompressedTrackOffsets");
    if (!offsets || offsets->num <= 0) return fail("no compressed track offsets");
    if (offsets->num % 4 != 0) return fail("track offset count is not 4 per bone");
    out->track_count = offsets->num / 4;
    auto& track_offsets = source->track_offsets;
    track_offsets.clear();
    track_offsets.reserve(size_t(offsets->num));
    for (int32_t i = 0; i < offsets->num; ++i) {
        int32_t v = 0;
        std::memcpy(&v, static_cast<uint8_t*>(offsets->data) + size_t(i) * 4, 4);
        track_offsets.push_back(v);
    }
    source->package_version = sequence->package->summary().version;
    return true;
}

bool prepare_anim_sequence(Object* sequence, AnimSequenceSource* source, std::string* error) {
    if (!describe_anim_sequence(sequence, source, error)) return false;
    CookedBody body;
    if (!read_cooked_body(*sequence->package, size_t(sequence->export_index), &body)) {
        source->metadata.error = body.error;
        if (error) *error = body.error;
        return false;
    }
    source->cooked = std::move(body.owned);
    source->tail = body.tail;
    return true;
}

bool same_anim_description(const AnimSequence& a, const AnimSequence& b) {
    const auto same = [](float x, float y) { return !std::memcmp(&x, &y, sizeof x); };
    return a.object == b.object && a.object_name == b.object_name && a.name == b.name &&
           a.num_frames == b.num_frames && same(a.length, b.length) && same(a.rate_scale, b.rate_scale) &&
           a.additive == b.additive && a.additive_built_looping == b.additive_built_looping &&
           a.no_looping_interpolation == b.no_looping_interpolation && a.trans_format == b.trans_format &&
           a.rot_format == b.rot_format && a.key_format == b.key_format && a.track_count == b.track_count;
}

bool same_anim_description(const AnimSequenceSource& a, const AnimSequenceSource& b) {
    return same_anim_description(a.metadata, b.metadata) && a.track_offsets == b.track_offsets &&
           a.package_version == b.package_version;
}

// PC streams are contiguous, with 4-byte alignment after each rotation array.
// Check every offset against the cursor: a wrong codec must not silently read
// keys from the next track, even when both arrays fit in the export.
static bool read_pc_tracks(const AnimSequenceSource& source, AnimSequence* out, std::string* error) {
    auto fail = [&](const std::string& why) {
        out->error = why;
        if (error) *error = why;
        return false;
    };
    if (out->key_format || out->trans_format != kAcfNone ||
        (out->rot_format != kAcfFixed48NoW && out->rot_format != kAcfFixed32NoW && out->rot_format != kAcfFloat96NoW))
        return fail("unsupported v536 animation format: keys " + std::to_string(out->key_format) + ", translation " +
                    std::to_string(out->trans_format) + ", rotation " + std::to_string(out->rot_format));
    out->pc_keys = true;
    std::vector<uint16_t> words;
    Reader body(source.cooked.data(), source.cooked.size(), false);
    body.seek(source.tail);
    const uint32_t bytes = body.u32();
    if (!body.ok() || bytes != body.remaining()) return fail("bad v536 compressed stream size");
    Reader r(body.here(), bytes, false);
    out->compressed_bytes = bytes;
    out->key_bytes = 0;
    out->tracks.resize(size_t(out->track_count));
    for (size_t i = 0; i < out->tracks.size(); ++i) {
        auto& track = out->tracks[i];
        const auto* offsets = source.track_offsets.data() + 4 * i;
        const int32_t np = offsets[1], nq = offsets[3];
        if (np <= 0 || np > out->num_frames || size_t(offsets[0]) != r.pos() ||
            size_t(np) > r.remaining() / 12) return fail("bad v536 translation span");
        track.pos.reserve(size_t(np));
        for (int32_t k = 0; k < np; ++k) {
            const Vec3 v{r.f32(), r.f32(), r.f32()};
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
                return fail("nonfinite v536 translation");
            track.pos.push_back(v);
        }
        if (nq <= 0 || nq > out->num_frames || size_t(offsets[2]) != r.pos())
            return fail("bad v536 rotation offset");
        if (nq > 1) r.skip(24);
        const int32_t format = nq > 1 ? out->rot_format : kAcfFloat96NoW;
        const size_t stride = size_t(key_size(format, true));
        if (!r.ok() || size_t(nq) > r.remaining() / stride) return fail("bad v536 rotation span");
        if (format == kAcfFloat96NoW) {
            for (int32_t k = 0; k < nq; ++k) {
                const float x = r.f32(), y = r.f32(), z = r.f32();
                if (!(x*x + y*y + z*z <= 1.001f)) return fail("bad v536 Float96NoW key");
                track.rot.push_back(decode_quat_float96no(x, y, z));
            }
        } else {
            words.resize(size_t(nq) * stride / 2);
            for (auto& w : words) w = r.u16();  // the low half of a Fixed32NoW turn first
            track.rot.pack(words.data(), size_t(nq), uint8_t(stride / 2));
        }
        r.seek(align4(r.pos()));
        out->key_bytes += size_t(np) * 12 + size_t(nq) * stride;
    }
    if (!r.ok() || r.remaining()) return fail("bad v536 stream end");
    out->ok = true;
    return true;
}

bool read_anim_sequence(AnimSequenceSource source, AnimSequence* out, std::string* error) {
    *out = std::move(source.metadata);
    out->ok = false;
    auto fail = [&](const std::string& why) {
        out->error = why;
        if (error) *error = why;
        return false;
    };
    size_t pos = source.tail;
    const uint8_t* d = source.cooked.data();
    const size_t n = source.cooked.size();
    const auto& track_offsets = source.track_offsets;
    if (out->track_count <= 0 || track_offsets.size() != size_t(out->track_count) * 4)
        return fail("track offset count is not 4 per bone");
    if (source.package_version == 536) return read_pc_tracks(source, out, error);
    if (!in_range(pos, 4, n)) return fail("truncated raw animation count");
    const int32_t raw_count = bei32(d + pos);
    pos += 4;
    if (raw_count != 0) return fail("RawAnimData tracks (unsupported) count " +
                                    std::to_string(raw_count));
    if (!in_range(pos, 4, n)) return fail("truncated compressed stream count");
    const int32_t stream_size = bei32(d + pos);
    pos += 4;
    if (stream_size < 0 || !in_range(pos, size_t(stream_size), n))
        return fail("truncated compressed byte stream");
    const uint8_t* stream = d + pos;
    const size_t stream_len = size_t(stream_size);
    out->compressed_bytes = stream_len;

    out->tracks.resize(size_t(out->track_count));
    size_t key_bytes = 0;
    for (int32_t track = 0; track < out->track_count; ++track) {
        AnimTrack& t = out->tracks[size_t(track)];
        const int32_t trans_offset = track_offsets[size_t(track) * 4 + 0];
        const int32_t trans_keys = track_offsets[size_t(track) * 4 + 1];
        const int32_t rot_offset = track_offsets[size_t(track) * 4 + 2];
        const int32_t rot_keys = track_offsets[size_t(track) * 4 + 3];
        if (trans_keys > 0 && trans_offset >= 0) {
            const int32_t format = trans_keys == 1 ? kAcfNone : out->trans_format;
            Vec3 mins{0, 0, 0}, ranges{0, 0, 0};
            size_t p = size_t(trans_offset);
            if (format == kAcfIntervalFixed32NoW) {
                if (!in_range(p, 24, stream_len)) return fail("truncated translation range");
                mins = bevec(stream + p);
                ranges = bevec(stream + p + 12);
                p += 24;
            }
            const int32_t size = key_size(format, false);
            if (size < 0) return fail("translation format " + std::to_string(format));
            if (!in_range(p, size_t(size) * size_t(trans_keys), stream_len))
                return fail("truncated translation keys");
            t.pos.reserve(size_t(trans_keys));
            for (int32_t k = 0; k < trans_keys; ++k) {
                Vec3 v;
                if (!read_stream_vec(stream, stream_len, p, format, mins, ranges, &v))
                    return fail("bad translation key");
                t.pos.push_back(v);
                p += size_t(size);
            }
            key_bytes += size_t(size) * size_t(trans_keys);
        }
        if (rot_keys > 0 && rot_offset >= 0) {
            const int32_t format = rot_keys == 1 ? kAcfFloat96NoW : out->rot_format;
            Vec3 mins{0, 0, 0}, ranges{0, 0, 0};
            size_t p = size_t(rot_offset);
            // Package version 690 is below 761: every rotation track with more
            // than one key carries a 24-byte mins/ranges pair before the keys,
            // whatever its compression format. Reading the keys at the offset
            // directly shifts them by two 12-byte keys.
            const int32_t package_version = source.package_version;
            if (format == kAcfIntervalFixed32NoW || (package_version < 761 && rot_keys > 1)) {
                if (!in_range(p, 24, stream_len)) return fail("truncated rotation range");
                mins = bevec(stream + p);
                ranges = bevec(stream + p + 12);
                p += 24;
            }
            const int32_t size = key_size(format, true);
            if (size < 0) return fail("rotation format " + std::to_string(format));
            if (!in_range(p, size_t(size) * size_t(rot_keys), stream_len))
                return fail("truncated rotation keys");
            for (int32_t k = 0; k < rot_keys; ++k) {
                Quat q;
                if (!read_stream_quat(stream, stream_len, p, format, mins, ranges, &q))
                    return fail("bad rotation key");
                t.rot.push_back(quat_normalize(q));
                p += size_t(size);
            }
            key_bytes += size_t(size) * size_t(rot_keys);
        }
    }
    out->key_bytes = key_bytes;
    out->ok = true;
    return true;
}

bool load_anim_sequence(Object* sequence, AnimSequence* out, std::string* error) {
    AnimSequenceSource source;
    if (!prepare_anim_sequence(sequence, &source, error)) {
        *out = std::move(source.metadata);
        return false;
    }
    return read_anim_sequence(std::move(source), out, error);
}

bool load_anim_set(Linker&, Object* set, AnimSet* out, std::string* error) {
    out->name = set ? names().str(set->name) : std::string();
    if (!set || !set->cls || !set->props) {
        if (error) *error = "not an AnimSet instance";
        return false;
    }
    ScriptArray* bones = get_array(set, "TrackBoneNames");
    if (bones) {
        out->bone_names.reserve(size_t(std::max(0, bones->num)));
        for (int32_t i = 0; i < bones->num; ++i) {
            Name n;
            std::memcpy(&n, static_cast<uint8_t*>(bones->data) + size_t(i) * 8, sizeof n);
            out->bone_names.push_back(names().str(n));
        }
    }
    ScriptArray* seqs = get_array(set, "Sequences");
    if (!seqs) {
        if (error) *error = "AnimSet has no Sequences array";
        return false;
    }
    out->sequences.resize(size_t(std::max(0, seqs->num)));
    int failures = 0;
    std::string first_error;
    for (int32_t i = 0; i < seqs->num; ++i) {
        Object* seq = nullptr;
        std::memcpy(&seq, static_cast<uint8_t*>(seqs->data) + size_t(i) * 8, sizeof seq);
        AnimSequence& dst = out->sequences[size_t(i)];
        std::string err;
        if (!load_anim_sequence(seq, &dst, &err)) {
            ++failures;
            if (first_error.empty()) first_error = err;
        }
    }
    if (failures && error)
        *error = std::to_string(failures) + " of " + std::to_string(seqs->num) +
                 " sequences failed: " + first_error;
    return failures == 0;
}

// --- sampling ---------------------------------------------------------------
bool sample_sequence(const AnimSequence& sequence, float time, bool loop,
                     std::vector<BoneXform>* out) {
    if (!sequence.ok) return false;
    out->assign(sequence.tracks.size(), BoneXform{});
    for (size_t i = 0; i < sequence.tracks.size(); ++i)
        sample_track(sequence.tracks[i], time, sequence.length, loop, &(*out)[i].pos,
                     &(*out)[i].rot, sequence.basis(i));
    return true;
}

QuantisedTrack quantise_track(const AnimTrack& track) {
    QuantisedTrack q;
    if (!track.pos.empty()) {
        Vec3 mins = track.pos[0];
        Vec3 maxs = track.pos[0];
        for (const Vec3& p : track.pos) {
            mins.x = std::min(mins.x, p.x);
            mins.y = std::min(mins.y, p.y);
            mins.z = std::min(mins.z, p.z);
            maxs.x = std::max(maxs.x, p.x);
            maxs.y = std::max(maxs.y, p.y);
            maxs.z = std::max(maxs.z, p.z);
        }
        q.pos_mins = mins;
        q.pos_ranges = Vec3{maxs.x - mins.x, maxs.y - mins.y, maxs.z - mins.z};
        q.pos.reserve(track.pos.size() * 3);
        for (const Vec3& p : track.pos) {
            auto enc = [](float v, float lo, float range) -> int16_t {
                if (range < 1e-9f) return 0;
                const float f = std::max(0.0f, std::min(1.0f, (v - lo) / range));
                return int16_t(std::lround(f * 65535.0f) - 32768);
            };
            q.pos.push_back(enc(p.x, mins.x, q.pos_ranges.x));
            q.pos.push_back(enc(p.y, mins.y, q.pos_ranges.y));
            q.pos.push_back(enc(p.z, mins.z, q.pos_ranges.z));
        }
    }
    q.rot.reserve(track.rot.size() * 4);
    for (size_t i = 0; i < track.rot.size(); ++i) {
        const Quat n = quat_normalize(track.rot[i]);
        q.rot.push_back(int16_t(std::lround(n.x * 32767.0f)));
        q.rot.push_back(int16_t(std::lround(n.y * 32767.0f)));
        q.rot.push_back(int16_t(std::lround(n.z * 32767.0f)));
        q.rot.push_back(int16_t(std::lround(n.w * 32767.0f)));
    }
    return q;
}

}  // namespace amr
