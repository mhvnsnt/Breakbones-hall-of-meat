// Animation decoder: UAnimSet and UAnimSequence from the console and PC cooks.
// GOG v536/43 uses LE, no native RawAnimData array, and four offsets/counts
// per track. Multi-key rotations include a 24-byte range even for Fixed48NoW.
//
// An AnimSet carries TrackBoneNames (a name per track) and an array of
// AnimSequence objects. A sequence's tagged properties hold SequenceName,
// NumFrames, SequenceLength, RateScale, the three compression format bytes and
// the CompressedTrackOffsets array. The native tail after the tagged list is
// (on v690) the deprecated RawAnimData array (empty in this cook) followed by the
// CompressedByteStream TArray<uint8> (count, then bytes).
//
// Each bone track owns four ints in CompressedTrackOffsets: translation offset,
// translation key count, rotation offset, rotation key count. With key
// encoding AKF_None the keys are evenly spaced over SequenceLength and no time
// array follows them.
//
// Compression formats found in Alice's three AnimSets (285 sequences):
//   translation ACF_None          FVector (float32 xyz)
//   rotation    ACF_Float96NoW    3 floats, W reconstructed positive
//   key format  AKF_None          uniform key times
// The other UE3 formats are decoded too (fixed 48-bit, fixed 32-bit,
// interval-fixed 32-bit and float32) so a different sequence does not stop the
// converter; docs/SKELETAL.md lists which ones occur.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "core/skelmesh.h"  // Quat, BoneXform, Vec3
#include "anim_sampling.h"
#include "objects.h"
#include "package.h"

namespace amr {

class Linker;

// One export's body with the tagged property list skipped. `owned` keeps the
// bytes alive; `tail` is the start of the cooked native data.
struct CookedBody {
    std::vector<uint8_t> owned;
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t tail = 0;  // also set, with ok false, when the list of properties seems to be empty
    bool ok = false;
    std::string error;
};

// Reads the whole export body and finds the end of its tagged property list.
// Handles the RF_HasStack prefix and the subobject template record, and scores
// the few candidate starts the way the mesh reader does.
bool read_cooked_body(const Package& pkg, size_t export_index, CookedBody* out);
// At most `limit` bytes from the start. A closed package gives them from what it kept, which stays.
// Tagged mesh properties may occupy almost 16 KiB before the first bone.
constexpr size_t kFigurePrefix = 32 * 1024;
bool read_cooked_body_prefix(const Package& pkg, size_t export_index, size_t limit, CookedBody* out);

// --- compression formats (AnimationCompressionFormat) ----------------------
enum AnimCompression : int32_t {
    kAcfNone = 0,
    kAcfFloat96NoW = 1,
    kAcfFixed48NoW = 2,
    kAcfIntervalFixed32NoW = 3,
    kAcfFixed32NoW = 4,
    kAcfFloat32NoW = 5,
    kAcfIdentity = 6,
};

// --- key decoders (unit tested) --------------------------------------------
Vec3 decode_vec_float96(const uint8_t* p);                 // three big-endian float32
Vec3 decode_vec_fixed48(const uint8_t* p);                 // three uint16 (v-32767)/32767
Vec3 decode_vec_interval_fixed32(uint32_t bits, const Vec3& mins, const Vec3& ranges);
Quat decode_quat_float96no(float x, float y, float z);
Quat decode_quat_fixed48no(uint16_t x, uint16_t y, uint16_t z);  // (v-32767)/32767, W>=0
Quat decode_quat_fixed32no(uint32_t bits);                       // 11/11/10 bits, -1..1
Quat decode_quat_interval_fixed32no(uint32_t bits, const Vec3& mins, const Vec3& ranges);
// Smallest-three style float32 exponent-packed quaternion used by ACF_Float32NoW.
Quat decode_quat_float32no(uint32_t bits);

// --- decoded animation ------------------------------------------------------
// Keeps every turn as four floats, as before the packed keys. ME_WHOLE_KEYS=1 on the host. For new clips.
extern bool anim_whole_keys;

// The turns of a track. Those of a PC package stay in the 4 or 6 bytes that the package gives each, and one becomes a
// quaternion when it is read, with the same decoder: the same bits as a decoded array of 16 bytes a turn.
class QuatKeys {
public:
    QuatKeys() = default;
    QuatKeys(std::initializer_list<Quat> keys) { for (const auto& q : keys) push_back(q); }
    size_t size() const { return words_.size() / step_; }
    bool empty() const { return words_.empty(); }
    size_t memory() const { return words_.capacity() * sizeof(uint16_t); }
    // The same stored bytes in the same form.
    bool same_words(const QuatKeys& other) const { return step_ == other.step_ && words_ == other.words_; }
    const Quat operator[](size_t i) const {  // const: an assignment to it does not compile
        const uint16_t* w = words_.data() + i * step_;
        if (step_ == 3) return decode_quat_fixed48no(w[0], w[1], w[2]);
        if (step_ == 2) return decode_quat_fixed32no(uint32_t(w[0]) | uint32_t(w[1]) << 16);
        Quat q;
        std::memcpy(&q, w, sizeof q);
        return q;
    }
    void push_back(const Quat& q) {
        whole();
        words_.resize(words_.size() + kWhole);
        std::memcpy(words_.data() + words_.size() - kWhole, &q, sizeof q);
    }
    void set(size_t i, const Quat& q) {
        whole();
        std::memcpy(words_.data() + i * kWhole, &q, sizeof q);
    }
    void resize(size_t n) { whole(); words_.resize(n * kWhole); }
    // `count` turns of `words` 16-bit words each, 3 for Fixed48NoW or 2 for Fixed32NoW.
    void pack(const uint16_t* data, size_t count, uint8_t words) {
        words_.assign(data, data + count * words);
        step_ = words;
        if (anim_whole_keys) whole();
    }

private:
    static constexpr uint8_t kWhole = sizeof(Quat) / sizeof(uint16_t);
    void whole() {
        if (step_ == kWhole) return;
        std::vector<uint16_t> all(size() * kWhole);
        for (size_t i = 0; i < size(); ++i) {
            const Quat q = (*this)[i];
            std::memcpy(all.data() + i * kWhole, &q, sizeof q);
        }
        words_ = std::move(all);
        step_ = kWhole;
    }
    std::vector<uint16_t> words_;
    uint8_t step_ = kWhole;
};

struct AnimTrack {
    std::vector<Vec3> pos;
    QuatKeys rot;
};

enum class AnimBasis : uint8_t { Legacy, PcRoot, PcChild };

struct AnimSequence {
    Object* object = nullptr;
    std::string object_name;
    std::string name;  // SequenceName
    int32_t num_frames = 0;
    float length = 0.0f;
    float rate_scale = 1.0f;
    bool additive = false;
    bool additive_built_looping = false;
    bool no_looping_interpolation = false;
    bool pc_keys = false;
    AnimBasis basis(size_t bone) const {
        return !pc_keys ? AnimBasis::Legacy : bone == 0 ? AnimBasis::PcRoot : AnimBasis::PcChild;
    }
    int32_t trans_format = 0;
    int32_t rot_format = 0;
    int32_t key_format = 0;
    int32_t track_count = 0;
    std::vector<AnimTrack> tracks;  // indexed like AnimSet::bone_names
    size_t compressed_bytes = 0;
    size_t key_bytes = 0;
    bool ok = false;
    std::string error;
    float rate() const { return length > 1e-9f ? float(num_frames) / length * rate_scale : 30.0f; }
};

struct AnimSet {
    std::string name;
    std::vector<std::string> bone_names;
    std::vector<AnimSequence> sequences;
};

bool load_anim_set(Linker& lk, Object* set, AnimSet* out, std::string* error);
struct AnimSequenceSource {
    AnimSequence metadata;
    std::vector<int32_t> track_offsets;
    std::vector<uint8_t> cooked;
    size_t tail = 0;
    int32_t package_version = 0;
};
// The part that comes from the properties of the clip: all but `cooked` and `tail`.
bool describe_anim_sequence(Object* sequence, AnimSequenceSource* source, std::string* error);
bool same_anim_description(const AnimSequence& a, const AnimSequence& b);
bool same_anim_description(const AnimSequenceSource& a, const AnimSequenceSource& b);
// Gather and consume package data on the owner thread. The key decoder only
// uses the owned snapshot and never dereferences metadata.object.
bool prepare_anim_sequence(Object* sequence, AnimSequenceSource* source, std::string* error);
bool read_anim_sequence(AnimSequenceSource source, AnimSequence* out, std::string* error);
bool load_anim_sequence(Object* sequence, AnimSequence* out, std::string* error);

// Samples one track at `time` seconds. `loop` wraps the end back to the first
// key; otherwise the last key holds. The track returns its single key when it
// has only one (or none, leaving the bind pose to the caller).
inline void sample_track(const AnimTrack& track, float time, float duration, bool loop, Vec3* pos,
                         Quat* rot, AnimBasis basis = AnimBasis::Legacy) {
    // v536 only conjugates non-root rotations. Use the mapped skeleton
    // bone when the AnimSet and skeleton have different track orders.
    sample_anim_keys(track, time, duration, loop, basis != AnimBasis::Legacy,
                     basis != AnimBasis::PcRoot, pos, rot);
}

// Samples every track of a sequence into local bone transforms (one per track).
bool sample_sequence(const AnimSequence& sequence, float time, bool loop,
                     std::vector<BoneXform>* out);

// Quantises a track for the Vita animation file: per-bone positions become
// int16 over the track's min/range, rotations become four int16 normalised by
// 32767. Public so the unit tests cover the round trip.
struct QuantisedTrack {
    Vec3 pos_mins{0, 0, 0};
    Vec3 pos_ranges{0, 0, 0};
    std::vector<int16_t> pos;  // 3 per key
    std::vector<int16_t> rot;  // 4 per key (x, y, z, w)
};

QuantisedTrack quantise_track(const AnimTrack& track);

}  // namespace amr
