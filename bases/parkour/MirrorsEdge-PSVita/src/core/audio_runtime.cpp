#include "core/vfs.h"
// Audio runtime: cue graph evaluation and the software mixer. See
// audio_runtime.h for the contract.
#include "audio_runtime.h"
#include <system_error>
#include "audio_pcm.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "actor_collision.h"
#include "animtree.h"
#include "instance.h"
#include "kismet.h"
#include "linker.h"
#include "me_matinee.h"
#include "me_world.h"
#include "natives_engine.h"
#include "objects.h"
#include "package.h"
#include "particle_source.h"
#include "player.h"
#include "props.h"
#include "test_switch.h"
#include "world.h"
#include "../third_party/stb_vorbis_amr.h"

#include "native_thread.h"
#include "thread_layout.h"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/cpu.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

namespace amr {
namespace {

constexpr double kPi = 3.14159265358979323846;

std::string trim_cr(const std::string& s) {
    size_t e = s.size();
    while (e > 0 && (s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(0, e);
}

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Reads a property from an object's class chain. The runtime files only see
// live objects, so these small helpers replace the converter's Package reads.
Property* prop_of(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}
float obj_float(Object* o, const char* name, float def) {
    Property* p = prop_of(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
int32_t obj_int(Object* o, const char* name, int32_t def) {
    Property* p = prop_of(o, name);
    if (!p || p->pk != PropKind::Int || !o->props) return def;
    int32_t v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
bool obj_bool(Object* o, const char* name, bool def) {
    Property* p = prop_of(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return def;
    return bool_get(p, o->props + p->offset);
}
Object* obj_object(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    if (!p || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class)
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
std::vector<Object*> obj_objects(Object* o, const char* name) {
    std::vector<Object*> out;
    Property* p = prop_of(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return out;
    auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    Property* inner = prop_inner(p);
    if (!a->data || !inner || (inner->pk != PropKind::Object && inner->pk != PropKind::Component))
        return out;
    const int32_t stride = prop_element_stride(inner);
    for (int32_t i = 0; stride > 0 && i < a->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(a->data) + size_t(i) * size_t(stride), sizeof v);
        out.push_back(v);
    }
    return out;
}

double asset_seconds(const AudioAsset& a) {
    return a.sample_rate > 0 ? double(a.frames) / double(a.sample_rate) : 0.0;
}

}  // namespace

// ---------------------------------------------------------------------------
// Random
// ---------------------------------------------------------------------------
uint64_t AudioRandom::next() {
    uint64_t z = (state_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

float AudioRandom::uniform() {
    // 24 bits, exactly representable in a float.
    return float((next() >> 40) & 0xFFFFFFu) / float(1u << 24);
}

float AudioRandom::range(float lo, float hi) {
    if (!(hi > lo)) return lo;
    return lo + (hi - lo) * uniform();
}

int AudioRandom::weighted(const std::vector<float>& weights, const std::vector<uint8_t>* used,
                          std::vector<uint8_t>* next_used) {
    const int n = int(weights.size());
    if (n <= 0) return -1;
    bool all_used = true;
    if (used && int(used->size()) == n) {
        for (uint8_t v : *used)
            if (!v) all_used = false;
    } else {
        all_used = false;
    }
    if (all_used && used && next_used) {
        next_used->assign(size_t(n), 0);
        used = next_used;
    }
    float sum = 0;
    for (int i = 0; i < n; ++i) {
        if (used && int(used->size()) == n && (*used)[size_t(i)]) continue;
        sum += weights[size_t(i)] > 0 ? weights[size_t(i)] : 0;
    }
    int pick = -1;
    if (sum > 0) {
        float r = uniform() * sum;
        for (int i = 0; i < n; ++i) {
            if (used && int(used->size()) == n && (*used)[size_t(i)]) continue;
            const float w = weights[size_t(i)] > 0 ? weights[size_t(i)] : 0;
            if (r < w) {
                pick = i;
                break;
            }
            r -= w;
        }
        if (pick < 0)
            for (int i = n - 1; i >= 0; --i)
                if (!(used && int(used->size()) == n && (*used)[size_t(i)])) {
                    pick = i;
                    break;
                }
    } else {
        // Every weight is zero: uniform among the eligible children.
        int count = 0;
        for (int i = 0; i < n; ++i)
            if (!(used && int(used->size()) == n && (*used)[size_t(i)])) ++count;
        if (count > 0) {
            int k = int(uniform() * float(count));
            if (k >= count) k = count - 1;
            for (int i = 0; i < n; ++i) {
                if (used && int(used->size()) == n && (*used)[size_t(i)]) continue;
                if (k-- == 0) {
                    pick = i;
                    break;
                }
            }
        }
    }
    if (pick >= 0 && used && next_used) {
        if (int(next_used->size()) != n) next_used->assign(size_t(n), 0);
        if (int(used->size()) == n) *next_used = *used;
        (*next_used)[size_t(pick)] = 1;
    }
    return pick;
}

// ---------------------------------------------------------------------------
// Cue plan
// ---------------------------------------------------------------------------
namespace {

// What the nodes on the way down gave so far.
using PlanCtx = AudioLeaf;

struct PlanBuilder {
    const AudioCueInfo& cue;
    const AudioAssetLookup& lookup;
    AudioRandom* rng;
    AudioRandomUsed* used;
    AudioPlan* plan;
    std::string* why;
    SoundStart start;
    // Membership is local to the current branch. Shared children play
    // again when reached from a sibling. Keep the fallback for large cues.
    std::set<int> visiting;
    uint64_t active = 0;

    // How long the graph under a node lasts: 00B755C0, 00B75B30, 00B75DA0, 00B75E00, 00B74EC0.
    float seconds(int index, int depth = 0) const {
        if (index < 0 || size_t(index) >= cue.nodes.size() || depth > 32) return 0.f;
        const auto& n = cue.nodes[size_t(index)];
        if (n.cls == "SoundNodeWave") return n.wave_duration;
        const bool sum = n.cls == "SoundNodeConcatenator";
        float children = 0.f;
        for (int child : n.children) {
            const float one = seconds(child, depth + 1);
            children = sum ? children + one : std::max(children, one);
        }
        if (n.cls == "SoundNodeLooping") return n.loop_indefinitely ? 10000.f : (n.loop_max + 1.f) * children;
        return n.cls == "SoundNodeDelay" ? n.delay_max + children : children;
    }

    // True when a turn of a loop can differ from the last one: something below draws, or waits, or follows something.
    bool draws(int index, int depth = 0) const {
        if (index < 0 || size_t(index) >= cue.nodes.size() || depth > 32) return false;
        const auto& n = cue.nodes[size_t(index)];
        if (n.cls == "SoundNodeRandom" || n.cls == "SoundNodeDelay" || n.cls == "SoundNodeConcatenator") return true;
        return std::any_of(n.children.begin(), n.children.end(), [&](int child) { return draws(child, depth + 1); });
    }

    void add_node(int index, const AudioNodeInfo& n, PlanCtx& ctx) {
        if (n.cls == "SoundNodeOscillator") {
            auto node = n.oscillator;
            float* parts[] = {&node.amplitude, &node.frequency, &node.offset, &node.center};
            for (int i = 0; i < 4; ++i) *parts[i] = rng->range(n.oscillator_range[i][0], n.oscillator_range[i][1]);
            ctx.nodes.oscillators.push_back(node);
        } else if (n.cls == "TdSoundNodeADSR") {
            SoundEnvelope e = n.envelope;
            float* parts[] = {&e.attack, &e.decay, &e.sustain, &e.release};
            for (int i = 0; i < 4; ++i) {
                const auto& range = n.envelope_range[i];
                *parts[i] = range[0] == range[1] ? range[0] : rng->range(range[0], range[1]);
            }
            float all = 0.f;
            for (int child : n.children) all = std::max(all, seconds(child));
            e.fit(all);
            ctx.nodes.envelopes.push_back(e);
            ctx.nodes.envelope_seconds.push_back(all);
        } else if (n.cls == "TdSoundNodeMixGroup") {
            ctx.nodes.groups.insert(ctx.nodes.groups.end(), n.mix_groups.begin(), n.mix_groups.end());
            if (n.mix_groups.empty()) ctx.nodes.no_group = true;
        } else if (n.cls == "TdSoundNodeDuckTrigger") {
            plan->ducks.push_back({n.mix_groups, n.duck_others, n.duck_level, n.duck_seconds});
        } else if (n.cls == "TdSoundNodeSlowMotion") {
            ctx.nodes.slow.push_back(n.slow);
        } else if (n.cls == "TdSoundNodeRelativePosition") {
            ctx.nodes.place = n.place;
        }
        (void)index;
    }

    int pick_child(const AudioNodeInfo& n, SoundRandomMemory* once) {
        if (!once) return rng->weighted(n.weights, nullptr, nullptr);
        std::vector<uint8_t> played(once->used.begin(), once->used.end());
        const int pick = rng->weighted(n.weights, &played, &played);
        once->used.assign(played.begin(), played.end());
        return pick;
    }

    // Returns the end time of the subtree relative to `at`.
    double build(int index, PlanCtx ctx, double at) {
        if (index < 0 || size_t(index) >= cue.nodes.size()) return at;
        const uint64_t bit = index < 64 ? uint64_t(1) << index : 0;
        if (bit) {
            if (active & bit) return at;
            active |= bit;
        } else if (!visiting.insert(index).second) return at;
        const AudioNodeInfo& n = cue.nodes[size_t(index)];
        const auto children = [&]() -> const auto& { return n.children; };
        const auto& cls = n.cls;
        double end = at;
        if (cue.pc_audio && cls == "TdSoundNodeVelocity") ctx.velocity.push_back(n.velocity);
        else if (cue.pc_audio && (cls.rfind("TdSoundNode", 0) == 0 || cls == "SoundNodeOscillator")) add_node(index, n, ctx);
        const bool far = cls == "TdSoundNodeAttenuation";
        const bool slots = cls == "SoundNodeAmbientNonLoop";
        const bool ambient = slots || cls == "SoundNodeAmbient";
        // 0122AE80: beside the usual attenuation, a straight one on the distance at the start.
        if (far && n.attenuate) ctx.volume *= sound_start_level(n.radius_min, n.radius_max, start.distance);
        if (cls == "SoundNodeAttenuation" || far || ambient) {
            // 00B7DD60: the PC draws the four radii when a sound starts, and the nodes over one wave multiply.
            const auto radius = [&](int which, float middle) {
                const float spread = n.radius_spread[which];
                return spread > 0.f ? rng->range(middle - spread, middle + spread) : middle;
            };
            if (cue.pc_audio && (ctx.attenuate || ctx.low_pass)) ctx.outer.push_back(ctx.falloff());
            ctx.spatial = n.spatialize || (cue.pc_audio && ctx.spatial);
            ctx.attenuate = n.attenuate;
            ctx.radius_min = radius(0, n.radius_min);
            ctx.radius_max = std::max(radius(1, n.radius_max), ctx.radius_min);
            ctx.db_at_max = n.db_attenuation_at_max;
            ctx.distance_model = n.distance_model;
            ctx.low_pass = n.low_pass;
            ctx.lpf_radius_min = radius(2, n.lpf_radius_min);
            ctx.lpf_radius_max = radius(3, n.lpf_radius_max);
        }
        if (ambient) {
            ctx.volume *= rng->range(n.volume_min, n.volume_max);
            ctx.pitch *= rng->range(n.pitch_min, n.pitch_max);
            ctx.loop_count = slots ? 1 : 0;
            if (slots) {
                ctx.ambient_cycle = index;
                at += std::max(0.f, rng->range(n.delay_min, n.delay_max));
            }
        }
        if (slots && !n.children.empty()) {
            const int pick = rng->weighted(n.weights, nullptr, nullptr);
            if (pick >= 0 && size_t(pick) < n.children.size()) {
                if (size_t(pick) < n.input_volume.size()) ctx.volume *= n.input_volume[pick];
                if (size_t(pick) < n.slot_pitch.size()) ctx.pitch *= n.slot_pitch[pick];
                end = build(n.children[pick], ctx, at);
            }
        } else if (cls == "SoundNodeModulator") {
            if (n.volume_max >= n.volume_min)
                ctx.volume *= rng->range(n.volume_min, n.volume_max);
            if (n.pitch_max >= n.pitch_min)
                ctx.pitch *= rng->range(n.pitch_min, n.pitch_max);
            if (!children().empty()) end = build(children().front(), ctx, at);
        } else if (cls == "SoundNodeAttenuation" || far) {
            if (!children().empty()) end = build(children().front(), ctx, at);
        } else if (cls == "SoundNodeLooping") {
            PlanCtx loop = ctx;
            if (n.loop_indefinitely && cue.pc_audio && !n.children.empty() && draws(n.children.front())) {
                // Each turn is made again, so its waves play once.
                loop.loop_count = 1;
                loop.round = index;
                plan->rounds.push_back({index, loop});
            } else if (n.loop_indefinitely) {
                loop.loop_count = 0;
            } else if (cue.pc_audio) {
                // 00B7E130: the whole part of a draw, and the wave plays once more after its last turn.
                const auto turns = uint32_t(std::max(0.f, rng->range(2.f * n.loop_count - n.loop_max, n.loop_max)));
                loop.loop_count = ctx.loop_count * (turns + 1);
            } else {
                const float count = n.loop_count > 0 ? n.loop_count : 1.0f;
                const uint32_t c = uint32_t(std::max(1.0, std::round(double(count))));
                loop.loop_count = ctx.loop_count == 0 ? 0 : ctx.loop_count * c;
            }
            if (!children().empty()) end = build(children().front(), loop, at);
        } else if (cls == "SoundNodeDelay") {
            if ((!ctx.loop_count || ctx.round >= 0) && ctx.ambient_cycle < 0) ctx.ambient_cycle = index;
            const double d = double(n.delay_max > n.delay_min
                                        ? rng->range(n.delay_min, n.delay_max)
                                        : n.delay_min);
            if (!children().empty()) end = build(children().front(), ctx, at + std::max(0.0, d));
            else end = at + std::max(0.0, d);
        } else if (cls == "SoundNodeRandom") {
            SoundRandomMemory* once = used && n.randomize_without_replacement ? &(*used)[index] : nullptr;
            const int pick = cue.pc_audio ? sound_random_child(n.weights, n.children.size(), once, rng->uniform())
                                          : pick_child(n, once);
            if (pick >= 0 && size_t(pick) < children().size())
                end = build(children()[size_t(pick)], ctx, at);
        } else if (cls == "SoundNodeMixer") {
            for (size_t i = 0; i < children().size(); ++i) {
                PlanCtx c = ctx;
                if (i < n.input_volume.size()) c.volume *= n.input_volume[i];
                const double e = build(children()[i], c, at);
                end = std::max(end, e);
            }
        } else if (cls == "SoundNodeConcatenator") {
            double cursor = at;
            for (size_t i = 0; i < children().size(); ++i) {
                PlanCtx c = ctx;
                if (i < n.input_volume.size()) c.volume *= n.input_volume[i];
                cursor = build(children()[i], c, cursor);
            }
            end = cursor;
        } else if (cls == "SoundNodeDistanceCrossFade") {
            // The first fade input is the nearest one; the level has none.
            if (!children().empty()) end = build(children().front(), ctx, at);
        } else if (cue.pc_audio && cls == "TdSoundNodeInsideOutside") {
            // The sound of a room or the sound of the street, never both.
            if (size_t(start.side) < children().size()) end = build(children()[size_t(start.side)], ctx, at);
        } else if (cls == "SoundNodeWaveParam") {
            // No wave parameter is set at play time; the node is silent.
        } else if (cls == "SoundNodeWave" || cls == "SoundNodeAmbient" ||
                   cls == "SoundNodeAmbientNonLoop") {
            const std::string pkg = n.wave_package;
            const std::string obj = n.wave_object;
            if (!pkg.empty() && !obj.empty()) {
                const AudioAsset* a = lookup ? lookup(pkg, obj) : nullptr;
                if (a) {
                    AudioLeaf leaf = std::move(ctx);
                    leaf.asset_key = a->key();
                    leaf.volume = std::max(0.0f, leaf.volume * n.wave_volume);
                    leaf.pitch = std::max(0.01f, leaf.pitch * n.wave_pitch);
                    leaf.delay = at;
                    leaf.waits = cls == "SoundNodeAmbient";
                    const double one = asset_seconds(*a) / std::max(0.01f, leaf.pitch);
                    const double total = leaf.loop_count == 0 ? 0.0 : one * leaf.loop_count;
                    plan->leaves.push_back(leaf);
                    if (leaf.loop_count == 0 || leaf.round >= 0) plan->duration = -1.0;
                    else if (plan->duration >= 0.0)
                        plan->duration = std::max(plan->duration, at + total);
                    end = at + total;
                } else if (why && why->empty()) {
                    *why = "no converted asset for " + pkg + "." + obj;
                }
            }
        } else {
            // Unknown node: pass through to its children so a new SoundNode
            // subclass does not silence a cue.
            for (int child : children()) end = std::max(end, build(child, ctx, at));
        }
        if (bit) active &= ~bit;
        else visiting.erase(index);
        return end;
    }
};

}  // namespace

bool audio_plan_build(const AudioCueInfo& cue, const AudioAssetLookup& lookup, AudioRandom* rng,
                      AudioRandomUsed* used, AudioPlan* out, std::string* why, SoundStart start) {
    if (!out || !rng) return false;
    *out = AudioPlan();
    if (!cue.has_graph()) {
        if (why) *why = "cue has no FirstNode";
        return false;
    }
    PlanCtx ctx;
    out->pc_audio = cue.pc_audio;
    out->group_max_distance = cue.group_max_distance;
    out->group_index = cue.group_index;
    // 0xb64788 initializes CurrentVolume to one, bCurrentUseSpatialization
    // (+0x17c) to zero. A located wave alone has no attenuation node.
    if (cue.pc_audio) ctx.spatial = ctx.attenuate = false;
    ctx.volume = cue.volume_multiplier;
    ctx.pitch = cue.pitch_multiplier;
    PlanBuilder b{cue, lookup, rng, used, out, why, start, {}};
    b.build(cue.first_node, ctx, 0.0);
    if (out->duration < 0.0) out->duration = 0.0;
    return true;
}

bool audio_plan_round(const AudioCueInfo& cue, const AudioPlan::Round& round, const AudioAssetLookup& lookup, AudioRandom* rng,
                      AudioRandomUsed* used, AudioPlan* out, SoundStart start) {
    *out = AudioPlan();
    out->pc_audio = cue.pc_audio;
    out->group_max_distance = cue.group_max_distance;
    out->group_index = cue.group_index;
    if (round.node < 0 || size_t(round.node) >= cue.nodes.size() || cue.nodes[size_t(round.node)].children.empty()) return false;
    PlanBuilder b{cue, lookup, rng, used, out, nullptr, start, {}};
    b.build(cue.nodes[size_t(round.node)].children.front(), round.above, 0.0);
    // A loop in there that goes round by itself never lets this one finish.
    for (auto& leaf : out->leaves) leaf.round = round.node;
    out->rounds.clear();
    return !out->leaves.empty();
}

void audio_plan_allow_spatialization(AudioPlan* plan, bool allow) {
    if (!plan || allow) return;
    for (auto& leaf : plan->leaves) {
        leaf.spatial = false;
        leaf.attenuate = leaf.low_pass = false;
        leaf.outer.clear();
    }
}

// ---------------------------------------------------------------------------
// Mixer
// ---------------------------------------------------------------------------
namespace {

#ifdef __vita__
double cpu_now_ms() { return double(std::clock()) * (1000.0 / double(CLOCKS_PER_SEC)); }
#else
double cpu_now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) * 1000.0 + double(ts.tv_nsec) / 1000000.0;
}
#endif
// FALSoundSource::Update 010D7217 keeps the pitch between 0.4 and 2.
float source_pitch(bool pc, float pitch) { return pc ? clampf(pitch, .4f, 2.f) : std::max(.01f, pitch); }
double cpu_ms(double since) { return cpu_now_ms() - since; }

// Decode-ahead queue for one Vorbis stream.
//
// The music voice used to decode 4096 source frames inline, in the middle of a
// tick, every third tick. The decoder now runs on its own thread and hands
// decoded blocks over in order through a small ring; the mixer swaps a block
// into its voice buffer and only touches the decoder itself when the queue is
// empty (the synchronous path, unchanged). A block is decoded exactly once and
// consumed in order whatever the scheduling is, so the delivered PCM sequence,
// and therefore the mixed output, is the same as the inline version.
class VorbisPrefetch {
public:
    struct Block {
        size_t frames = 0;
        double decode_ms = 0.0;  // decoder CPU since the previous call
        bool inline_read = false;  // decoded on the caller's thread
    };
    static constexpr size_t kSlots = 4;

    VorbisPrefetch(void* stream, int channels, size_t block_frames, bool background, bool timing);
    ~VorbisPrefetch();
    VorbisPrefetch(const VorbisPrefetch&) = delete;
    VorbisPrefetch& operator=(const VorbisPrefetch&) = delete;

    size_t block_frames() const { return block_frames_; }
    // Next block, swapped into `out` (kept at block_frames * channels floats).
    Block next(std::vector<float>* out);
    // Restarts the stream at its first frame and drops everything queued.
    void rewind();

private:
    void run();
#ifdef __vita__
    static int entry(SceSize, void* arg);
#endif

    void* stream_;
    int channels_;
    size_t block_frames_;
    const bool timing_;
    std::optional<WorkerSync> sync_;
    std::vector<float> slots_[kSlots];
    size_t frames_[kSlots] = {};
    size_t head_ = 0;
    size_t count_ = 0;
    std::vector<float> scratch_;
    bool eof_ = false;
    bool closing_ = false;
    bool in_flight_ = false;
    bool seek_pending_ = false;
    uint64_t generation_ = 0;
    double decode_ms_ = 0.0;
    double reported_ms_ = 0.0;
    bool started_ = false;
#ifdef __vita__
    SceUID thread_ = -1;
#else
    std::thread thread_;
#endif
};

VorbisPrefetch::VorbisPrefetch(void* stream, int channels, size_t block_frames, bool background, bool timing)
    : stream_(stream), channels_(channels > 0 ? channels : 1), block_frames_(block_frames), timing_(timing) {
    if (!background) return;
    sync_.emplace();
    if (!sync_->ok()) return;
    for (size_t i = 0; i < kSlots; ++i)
        slots_[i].assign(block_frames_ * size_t(channels_), 0.0f);
    scratch_.assign(block_frames_ * size_t(channels_), 0.0f);
#ifdef __vita__
    // Below the audio drain thread (0x40) and above the render/worker pool:
    // the decoder only has to stay ahead of the mixer, which needs about one
    // block per three ticks.
    VorbisPrefetch* self = this;
    thread_ = create_thread(ThreadRole::VorbisDecode, entry, 0x10000);
    if (thread_ >= 0) {
        started_ = sceKernelStartThread(thread_, sizeof(self), &self) == 0;
        if (!started_) {
            sceKernelDeleteThread(thread_);
            thread_ = -1;
        }
    }
#else
    thread_ = std::thread(&VorbisPrefetch::run, this);
    started_ = thread_.joinable();
#endif
}

VorbisPrefetch::~VorbisPrefetch() {
    if (started_) {
        sync_->lock();
        closing_ = true;
        sync_->signal();
        sync_->unlock();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
        sceKernelDeleteThread(thread_);
#else
        if (thread_.joinable()) thread_.join();
#endif
    }
}

void VorbisPrefetch::run() {
    for (;;) {
        sync_->lock();
        if (closing_) {
            sync_->unlock();
            return;
        }
        if (seek_pending_ && !in_flight_) {
            amr_vorbis_seek_start(stream_);
            head_ = 0;
            count_ = 0;
            eof_ = false;
            seek_pending_ = false;
        }
        if (count_ == kSlots || seek_pending_ || eof_) {
            sync_->wait_releasing();
            sync_->unlock();
            continue;
        }
        const uint64_t gen = generation_;
        in_flight_ = true;
        sync_->unlock();
        const double t0 = timing_ ? cpu_now_ms() : 0.0;
        const int got = amr_vorbis_read(stream_, scratch_.data(), int(block_frames_));
        const double ms = timing_ ? cpu_ms(t0) : 0.0;
        sync_->lock();
        in_flight_ = false;
        decode_ms_ += ms;
        // A rewind while this block was being decoded invalidates it.
        if (gen == generation_) {
            if (got > 0) {
                slots_[(head_ + count_) % kSlots].swap(scratch_);
                frames_[(head_ + count_) % kSlots] = size_t(got);
                ++count_;
            } else {
                eof_ = true;
            }
        }
        sync_->signal();
        sync_->unlock();
    }
}

VorbisPrefetch::Block VorbisPrefetch::next(std::vector<float>* out) {
    Block block;
    if (!started_) {
        const double t0 = timing_ ? cpu_now_ms() : 0.0;
        block.frames = size_t(amr_vorbis_read(stream_, out->data(), int(block_frames_)));
        if (timing_) block.decode_ms = cpu_ms(t0);
        block.inline_read = true;
        return block;
    }
    sync_->lock();
    for (;;) {
        if (seek_pending_ && !in_flight_) {
            amr_vorbis_seek_start(stream_);
            head_ = 0;
            count_ = 0;
            eof_ = false;
            seek_pending_ = false;
        }
        if (count_ > 0 || eof_) break;
        if (!in_flight_) break;  // nothing pending: decode the block here
        // A block is already being decoded: wait for it rather than read the
        // stream a second time, which would duplicate frames. A pending rewind
        // is applied above once the read that is in flight has finished.
        sync_->wait_releasing();
    }
    if (count_ == 0 && !eof_) {
        const double t0 = timing_ ? cpu_now_ms() : 0.0;
        const int got = amr_vorbis_read(stream_, slots_[head_].data(), int(block_frames_));
        if (timing_) decode_ms_ += cpu_ms(t0);
        block.inline_read = true;
        if (got > 0) {
            frames_[head_] = size_t(got);
            count_ = 1;
        } else {
            eof_ = true;
        }
    }
    if (count_ > 0) {
        out->swap(slots_[head_]);
        block.frames = frames_[head_];
        head_ = (head_ + 1) % kSlots;
        --count_;
        sync_->signal();  // room for the decoder
    }
    block.decode_ms = decode_ms_ - reported_ms_;
    reported_ms_ = decode_ms_;
    sync_->unlock();
    return block;
}

void VorbisPrefetch::rewind() {
    if (!started_) {
        amr_vorbis_seek_start(stream_);
        return;
    }
    sync_->lock();
    ++generation_;
    seek_pending_ = true;
    count_ = 0;
    head_ = 0;
    eof_ = false;
    sync_->signal();
    sync_->unlock();
}

#ifdef __vita__
int VorbisPrefetch::entry(SceSize, void* arg) {
    NativeThreadScope cleanup;
    VorbisPrefetch* self = *static_cast<VorbisPrefetch**>(arg);
    self->run();
    return 0;
}
#endif

}  // namespace

struct AudioMixer::VorbisState {
    // Decoded block: 4096 source frames, the size the synchronous refill used.
    static constexpr size_t kBlockFrames = 4096;
    AmrVorbis* v = nullptr;
    int channels = 0;
    int rate = 0;
    std::string path;
    std::unique_ptr<VorbisPrefetch> prefetch;
};

// One producer (the game thread) and one renderer. A packet describes exactly
// one game tick. The queue is bounded so a slow output cannot grow without
// limit. Only sustained overload can make the game wait for a free slot.
struct AudioMixer::Output {
    // Transfer a prepared map node to the worker. Inserting a new voice
    // and decoding its first IMA block must not allocate on the audio thread.
    struct Start { std::map<uint32_t, Instance>::node_type node; };
    struct Add { uint32_t id; std::vector<Voice> voices; };
    struct Channel { uint32_t id; int leaf; bool on, end; };
    struct Stop { uint32_t id; };
    struct Move { uint32_t id; Vec3 location; int leaf; };
    struct Fade { uint32_t id; float duration, target; bool in; };
    struct Modulate { uint32_t id; int leaf; float gain, pitch, high; };
    using Command = std::variant<Start, Stop, Move, Modulate, Fade, Add, Channel>;

    struct Frame {
        uint64_t tick = 0;
        uint32_t frames = 0;
        int rate = 48000;
        float master = 1;
        Vec3 listener{};
        float yaw = 0, pitch = 0;
        bool have_listener = false;
        bool paused = false;
        std::vector<Command> commands;
        std::vector<uint32_t> finished;
        int steals = 0;
        float roll = 0;
        AudioGroups::Gains group_gains{}, group_high{};
        EchoValues place;
        uint32_t dry_groups = 0;
    };

    explicit Output(OutputSink sink, bool levels)
        : sink(std::move(sink)), sync(true) {
        if (levels) renderer.set_level_sink([this](const std::string& line) {
            level_lines.push_back(line);
        });
    }

    bool start() {
        if (!sync.ok()) return false;
#ifdef __vita__
        Output* context = this;
        thread = create_thread(ThreadRole::AudioMix, entry, 0x10000);
        if (thread < 0) return false;
        if (sceKernelStartThread(thread, sizeof(context), &context) < 0) {
            sceKernelDeleteThread(thread);
            thread = -1;
            return false;
        }
#else
        try {
            thread = std::thread(&Output::run, this);
        } catch (const std::system_error&) {
            return false;
        }
#endif
        threaded = true;
        used_thread = true;
        return true;
    }

    void submit(Frame frame) {
        if (!threaded) {
            render(frame);
            return;
        }
        sync.lock();
        while (count == slots.size()) sync.wait_releasing(true);
        waiting += frame.frames;
        slots[(head + count) % slots.size()] = std::move(frame);
        ++count;
        allow_idle = bool(reserve);
        high_water = std::max(high_water, count);
        if (count == 1 || held) sync.signal();
        sync.unlock();
    }

    void flush() {
        if (!threaded) return;
        sync.lock();
        // The caller may inspect renderer state or replace the sink after
        // this barrier. Resume autonomous rendering on the next submission.
        allow_idle = false;
        if (std::exchange(held, false)) sync.signal();
        while (count || busy) sync.wait_releasing(true);
        sync.unlock();
    }

    // While held, the ticks wait in their slots and nothing is mixed. Then they follow each other.
    void hold(bool on) {
        if (!threaded) return;
        sync.lock();
        held = on;
        sync.unlock();
        if (!on) sync.signal();
    }

    bool rests() {
        if (!threaded) return true;
        sync.lock();
        const bool idle = !count && !busy;
        sync.unlock();
        return idle;
    }

    // Runs fn while the worker reads no voice, then lets it render alone
    // again: a swap has no next submission for seconds.
    template <class Fn> void pause(Fn&& fn) {
        const bool alone = allow_idle;  // only the game thread writes it
        flush();
        fn();
        if (!threaded || !alone) return;
        sync.lock();
        allow_idle = true;
        sync.signal();
        sync.unlock();
    }

    void shutdown() {
        if (!threaded) return;
        sync.lock();
        closing = true;
        sync.signal();
        sync.unlock();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread, nullptr, nullptr);
        SceKernelThreadInfo info{};
        info.size = sizeof(info);
        if (sceKernelGetThreadInfo(thread, &info) == 0) run_clocks = info.runClocks;
        sceKernelDeleteThread(thread);
#else
        thread.join();
#endif
        threaded = false;
    }

    void render(Frame& frame, uint32_t later = 0) {
        assert(renderer.frame_counter_ == frame.tick);
        renderer.set_output_rate(frame.rate);
        for (auto& command : frame.commands) {
            if (auto* start = std::get_if<Start>(&command)) {
                renderer.instances_.insert(std::move(start->node));
            } else if (auto* add = std::get_if<Add>(&command)) {
                if (add->voices.empty()) renderer.end_rounds(add->id);
                else renderer.take_voices(add->id, add->voices);
            } else if (auto* stop = std::get_if<Stop>(&command)) {
                renderer.stop(stop->id);
            } else if (auto* move = std::get_if<Move>(&command)) {
                renderer.move_source(move->id, move->location, move->leaf);
            } else if (auto* speed = std::get_if<Modulate>(&command)) {
                renderer.modulate(speed->id, speed->leaf, speed->gain, speed->pitch, speed->high);
            } else if (auto* channel = std::get_if<Channel>(&command)) {
                renderer.set_channel(channel->id, channel->leaf, channel->on, channel->end);
            } else {
                const auto& fade = std::get<Fade>(command);
                if (fade.in) renderer.fade_in(fade.id, fade.duration, fade.target);
                else renderer.fade(fade.id, fade.duration, fade.target);
            }
        }
        renderer.stats_.voice_steals = frame.steals;
        renderer.group_gains_ = frame.group_gains;
        renderer.group_high_ = frame.group_high;
        renderer.set_place(frame.place, frame.dry_groups);
        renderer.set_master_volume(frame.master);
        if (frame.have_listener) renderer.set_listener(frame.listener, frame.yaw, frame.pitch, frame.roll);
        else renderer.clear_listener();
        // A replay or a capped game tick can run slower than the device
        // clock. Only the live renderer can advance further; cue callbacks,
        // voice limits, RNG and simulation time stay on the original tick.
        uint32_t rendered = frame.frames;
        {
            // End the worker's priority change before the sink, the queue lock
            // and any thread exit. A decoder exception also takes this path.
            struct Finish {
                const OutputFinish* callback;
                ~Finish() { if (callback) (*callback)(); }
            } finish{reserve && frame.frames && finish_mix ? &finish_mix : nullptr};
            if (reserve && frame.frames) rendered += reserve(frame.frames, later);
            renderer.tick_frames(rendered, frame.paused);
            // Decoder failure can end a render voice early. Only the game clock
            // decides when its instance ends or gives up its slot.
            for (uint32_t id : frame.finished) renderer.end(id);
        }
        if (sink && frame.frames) sink(renderer.block_.data(), rendered);
    }

    void run() {
        for (;;) {
            sync.lock();
            // A game that never lets go is heard again once half the slots are full.
            while ((!count || (held && count < slots.size() / 2)) && !closing) {
                if (sync.wait_releasing(false, allow_idle) && allow_idle && !held) break;
            }
            if (!count && closing) {
                sync.unlock();
                return;
            }
            const bool idle = !count;
            Frame frame;
            if (!idle) {
                frame = std::move(slots[head]);
                waiting -= frame.frames;
                head = (head + 1) % slots.size();
                if (count-- == slots.size()) sync.signal(true);
            }
            busy = true;
            const uint32_t later = waiting;
            sync.unlock();

            try {
                if (!failed && !idle) {
                    last_paused = frame.paused;
                    render(frame, later);
                } else if (!failed) {
                    // Wall-clock wakeup during e.g. a long file read on the
                    // game thread. Render existing voices with the last
                    // listener/paused state, without consuming a game tick.
                    if (const auto extra = reserve(0, 0)) {
                        renderer.tick_frames(extra, last_paused);
                        --renderer.frame_counter_;
                        sink(renderer.block_.data(), extra);
                    }
                }
            } catch (...) {
                // Keep consuming packets so an output failure cannot hang
                // the game or change game-side cue completion.
                failed = true;
            }
            frame = {};

            sync.lock();
            for (auto& late : renderer.late_) this->late.push_back(std::move(late));
            renderer.late_.clear();
            busy = false;
            if (!count) sync.signal(true);
            sync.unlock();
        }
    }

#ifdef __vita__
    static int entry(SceSize, void* arg) {
        NativeThreadScope cleanup;
        (*static_cast<Output**>(arg))->run();
        return 0;
    }
    SceUID thread = -1;
#else
    std::thread thread;
#endif
    AudioMixer renderer;
    OutputSink sink;
    OutputReserve reserve;
    OutputFinish finish_mix;
    WorkerSync sync;
    std::array<Frame, 64> slots{};
    size_t head = 0;
    size_t count = 0;
    size_t high_water = 0;
    uint32_t waiting = 0;       // frames of the ticks in the slots, protected by sync
    uint64_t run_clocks = 0;
    bool allow_idle = false;    // protected by sync
    bool held = false;          // protected by sync
    bool last_paused = false;   // worker only
    bool used_thread = false;
    bool busy = false;
    bool closing = false;
    bool threaded = false;
    bool failed = false;
    std::vector<Command> commands;
    std::vector<std::string> level_lines;
    std::vector<Late> late;  // protected by sync
};

bool AudioMixer::start_feed(bool wait) {
    if (feed_ || !bank_ || !output_ || !output_->threaded) return bool(feed_);
    feed_ = AudioFeed::start(bank_);
    output_->pause([&] {
        output_->renderer.feed_ = feed_;
        output_->renderer.wait_for_data_ = wait;
    });
    return bool(feed_);
}

std::vector<AudioMixer::Late> AudioMixer::take_late() {
    std::vector<Late> out;
    if (!output_) return out;
    output_->sync.lock();
    out.swap(output_->late);
    output_->sync.unlock();
    return out;
}

bool AudioMixer::configure_output(bool threaded, OutputSink sink) {
    assert(!output_ && !frame_counter_ && instances_.empty());
    output_ = std::make_unique<Output>(std::move(sink), bool(level_sink_));
    // Gameplay slots plus the reserved menu instance can all finish in one block.
    output_->renderer.done_.reserve(size_t(max_voices_) + 1);
    output_->renderer.contacts_ = contacts_;
    output_->renderer.heard_ = heard_;
    output_->renderer.underruns_ = underruns_;
    output_->renderer.set_timing(timing_);
    if (!threaded) return true;
    output_->renderer.inline_vorbis_ = true;
    if (output_->start()) return true;
    output_->renderer.inline_vorbis_ = false;
    return false;
}

void AudioMixer::set_output_sink(OutputSink sink, OutputReserve reserve, OutputFinish finish) {
    if (!output_) return;
    output_->flush();
    output_->sink = std::move(sink);
    output_->reserve = output_->sink ? std::move(reserve) : OutputReserve{};
    output_->finish_mix = output_->reserve ? std::move(finish) : OutputFinish{};
}

void AudioMixer::hold_output(bool on) {
    if (output_) output_->hold(on);
}

void AudioMixer::flush_output() {
    if (!output_) return;
    output_->flush();
    const Stats& render = output_->renderer.stats();
    stats_.mix_ms = render.mix_ms;
    stats_.mix_cpu_ms = render.mix_cpu_ms;
    stats_.vorbis_streams = render.vorbis_streams;
    stats_.vorbis_refills = render.vorbis_refills;
    stats_.vorbis_frames = render.vorbis_frames;
    stats_.vorbis_decode_ms = render.vorbis_decode_ms;
    stats_.vorbis_render_ms = render.vorbis_render_ms;
    stats_.vorbis_inline = render.vorbis_inline;
    stats_.voice_frames = render.voice_frames;
    stats_.silent_frames = render.silent_frames;
    stats_.ima_blocks = render.ima_blocks;
    stats_.late_voices = render.late_voices;
    stats_.late_frames = render.late_frames;
    stats_.late_worst = render.late_worst;
    stats_.output_failed = output_->failed;
    stats_.output_threaded = output_->used_thread;
    stats_.output_queue_high_water = output_->high_water;
    stats_.output_run_clocks = output_->run_clocks;
    if (level_sink_)
        for (const auto& line : output_->level_lines) level_sink_(line);
    output_->level_lines.clear();
}

void AudioMixer::shutdown_output() {
    warm_.clear();
    if (!output_) return;
    output_->shutdown();
#ifdef __vita__
    // The device exits explicitly after logging the audio summary. Close
    // voices here so a live decoder joins and releases TLS before that exit.
    auto& renderer = output_->renderer;
    for (auto& instance : renderer.instances_)
        for (auto& voice : instance.second.voices) renderer.close_vorbis(voice);
#endif
    output_->renderer.feed_.reset();
    feed_.reset();
}

void AudioMixer::set_capture(bool on) {
    if (output_) {
        output_->flush();
        output_->renderer.set_capture(on);
    } else {
        capture_ = on;
    }
}

const std::vector<int16_t>& AudioMixer::captured() const {
    // When using an output queue, call flush_output before reading.
    return output_ ? output_->renderer.captured_ : captured_;
}

void AudioMixer::clear_capture() {
    if (output_) {
        output_->flush();
        output_->renderer.clear_capture();
    } else {
        captured_.clear();
    }
}

AudioMixer::AudioMixer() {
    group_gains_.fill(1.f);
    group_high_.fill(1.f);
    set_sound_class_volume("Default", 1.0f);
}
AudioMixer::~AudioMixer() {
    shutdown_output();
    for (auto& kv : instances_)
        for (Voice& v : kv.second.voices) close_vorbis(v);
}

void AudioMixer::set_sound_class_volume(const std::string& name, float volume) {
    class_volume_[name] = volume;
}
float AudioMixer::sound_class_volume(const std::string& name) const {
    auto it = class_volume_.find(name);
    if (it != class_volume_.end()) return it->second;
    auto def = class_volume_.find("Default");
    return def != class_volume_.end() ? def->second : 1.0f;
}

bool AudioMixer::load_captions(const std::string& path) {
    // Asset views live as long as this bank generation.
    return asset_storage_.empty() && captions_.load(path);
}

AudioMixer::Caption AudioMixer::caption() const {
    Caption best;
    if (!captions_.size()) return best;
    // Instance IDs and leaf indices are ordered. Latest wins equal priority.
    for (const auto& [id, inst] : instances_) {
        if (id < first_caption_instance_ || inst.subtitle.suppressed ||
            !(inst.subtitle.priority > 0.f) || !std::isfinite(inst.subtitle.priority) ||
            inst.subtitle.priority < best.priority) continue;
        for (const auto& v : inst.voices) {
            if (!v.started || v.finished) continue;
            const auto track = v.asset->track;
            if (!track.count() || (track.flags() & AudioCaptions::Suppress)) continue;
            const auto& asset = v.asset->info;
            if (asset.sample_rate <= 0) continue;
            const float at = float(v.cursor / asset.sample_rate);
            uint32_t lo = 0, hi = track.count();
            while (lo < hi) {
                const auto mid = lo + (hi - lo) / 2;
                if (track.time(mid) <= at) lo = mid + 1;
                else hi = mid;
            }
            if (!lo) continue;
            const auto text = track.text(lo - 1);
            // A clear releases only its own timeline.
            if (text.find_first_not_of(" \t\r\n") == text.npos) continue;
            const float end = lo < track.count() ? track.time(lo) : float(asset_seconds(asset));
            best = {id, v.leaf, inst.subtitle.priority, at, end - at, track.flags(), text, track.key()};
        }
    }
    return best;
}

void AudioMixer::add_asset(const AudioAsset& asset, std::vector<uint8_t> encoded) {
    const size_t bytes = encoded.size();
    add_asset(asset, std::make_shared<AudioWave>(std::move(encoded)), bytes);
}

void AudioMixer::add_asset(const AudioAsset& asset, std::shared_ptr<AudioWave> wave, size_t bytes) {
    const auto key = asset.key();
    auto& entry = assets_[key];
    // The assets of one payload share its wave and count it once.
    if (entry) let_go(*entry);
    const size_t rest = asset.head && bytes > asset.head ? bytes - asset.head : 0;
    ++wave->holders;
    stats_.encoded_bytes += std::max(bytes, wave->held) - wave->held;
    stats_.rest_bytes += std::max(rest, wave->rest) - wave->rest;
    wave->held = std::max(bytes, wave->held);
    wave->rest = std::max(rest, wave->rest);
    asset_storage_.push_back(std::make_unique<const Asset>(Asset{asset, captions_.find(key), std::move(wave), bytes}));
    entry = asset_storage_.back().get();
    if (feed_) feed_->set_held(stats_.encoded_bytes);
    stats_.assets_resident = bank_ ? int(bank_->size()) : int(assets_.size());
}

size_t AudioMixer::let_go(const Asset& asset) {
    auto& wave = *asset.wave;
    if (--wave.holders) return 0;
    const size_t bytes = std::exchange(wave.held, 0);
    stats_.encoded_bytes -= bytes;
    stats_.rest_bytes -= std::exchange(wave.rest, 0);
    return bytes;
}

bool AudioMixer::has_asset(const std::string& key) const {
    return assets_.find(key) != assets_.end() || (bank_ && bank_->find(key));
}

bool AudioMixer::on_its_way(const std::string& key) const {
    const auto it = assets_.find(key);
    return it != assets_.end() && it->second->wave->state.load(std::memory_order_acquire) == AudioWave::State::Pending;
}

bool AudioMixer::output_rests() const { return !output_ || output_->rests(); }

size_t AudioMixer::release_assets(const std::function<bool(const AudioAsset&)>& keep,
                                  const std::function<void(const std::string&)>& freed) {
    size_t bytes = 0;
    // Choose first: only the end needs the output thread to stand still.
    std::vector<const Asset*> leaving;
    for (const auto& asset : asset_storage_)
        if (asset->bytes && !keep(asset->info)) leaving.push_back(asset.get());
    if (leaving.empty()) return 0;
    const auto release = [&] {
        std::unordered_set<const Asset*> held;
        auto hold = [&](const std::map<uint32_t, Instance>& instances) {
            for (const auto& [id, inst] : instances)
                for (const auto& v : inst.voices) held.insert(v.asset);
        };
        hold(instances_);
        // The worker can play a voice longer than the game clock does.
        if (output_) hold(output_->renderer.instances_);
        auto next = leaving.begin();  // in the order of the storage
        asset_storage_.erase(std::remove_if(asset_storage_.begin(), asset_storage_.end(), [&](const auto& asset) {
            if (next == leaving.end() || asset.get() != *next) return false;
            ++next;
            if (held.count(asset.get())) return false;
            const auto key = asset->info.key();
            const auto it = assets_.find(key);
            if (it == assets_.end() || it->second != asset.get()) return true;  // replaced
            bytes += let_go(*asset);
            assets_.erase(it);
            if (feed_) feed_->forget(asset->info);
            freed(key);
            return true;
        }), asset_storage_.end());
    };
    if (output_) output_->pause(release);
    else release();
    if (feed_) feed_->set_held(stats_.encoded_bytes);
    return bytes;
}

std::unordered_set<uint64_t> AudioMixer::payloads() const {
    std::unordered_set<uint64_t> found;
    for (const auto& asset : asset_storage_) found.insert(asset->info.payload());
    return found;
}

size_t AudioMixer::encoded_bytes() const {
    size_t total = stats_.encoded_bytes;
    for (const auto& plan : warm_) total += plan->reserved();
    return total + (feed_ ? feed_->warm_bytes() : 0);
}

bool AudioMixer::prefetch_finished() const {
    const bool reading = feed_ && feed_->warming(), read = feed_ && feed_->warm_bytes();
    return !reading && (read || !warm_.empty()) &&
           std::all_of(warm_.begin(), warm_.end(), [](const auto& plan) { return plan->finished(); });
}

void AudioMixer::emit(const Event& e) {
    if (!events_) return; // the renderer has no event sink or pending queue
    if (in_tick_) {
        pending_.push_back(e);
        return;
    }
    events_(e);
}

float AudioMixer::distance_gain(const Voice& v) const {
    if ((!v.falloff.attenuate && v.outer.empty() && !v.group_max_distance) || !v.has_source || !have_listener_) return 1.f;
    const float dx = v.source.x - listener_.x;
    const float dy = v.source.y - listener_.y;
    const float dz = v.source.z - listener_.z;
    const float squared = dx * dx + dy * dy + dz * dz;
    // 0xb6fbb5..0xb6fbd7: group +0xc MaxUpdateDistance, strict >.
    if (v.group_max_distance && squared > v.group_max_distance * v.group_max_distance) return 0.f;
    if (!v.falloff.attenuate && v.outer.empty()) return 1.f;
    const double d = sound_distance(v.source, listener_);
    // PC 0xb7dd60 gates on component +0x6c bit 11. Node +0xc4 bits
    // 0/1/2 spatialize/attenuate/filter independently. +0x50/+0x6c supply radii,
    // SoundFalloff the curves. Full 3D distance at 0xb7deaf.
    double level = v.falloff.level(d);
    for (const auto& node : v.outer) level *= node.level(d);
    return float(level);
}

bool sound_far_tones_stay = false;
bool own_sounds = std::getenv("ME_OWN_SOUNDS") != nullptr;
bool sound_no_echo = false;

float AudioMixer::distance_high(const Voice& v) const {
    if ((!v.falloff.low_pass && v.outer.empty()) || sound_far_tones_stay || !v.has_source || !have_listener_) return 1.f;
    const double d = sound_distance(v.source, listener_);
    float high = v.falloff.high(d);
    for (const auto& node : v.outer) high *= node.high(d);
    return high;
}

float AudioMixer::pan_of(const Voice& v) const {
    if (!v.spatial || !v.has_source || !have_listener_) return 0.0f;
    const float dx = v.source.x - listener_.x;
    const float dy = v.source.y - listener_.y;
    if (v.pc_audio) {
        // PC 0x10d6f30 sends FListener Location, Front, Up (+4/+28/+10)
        // to OpenAL in X,Z,Y order. 0x10d72ae..0x10d739d sends the full
        // wave position (+58) in the same basis. The common 0.0127 scale
        // [0x1cc32d0] cancels on normalization. Project onto camera right
        // (+Y at yaw zero). The device owns the speaker law on PC. Use the
        // mixer's equal-power stereo law for this signed 3D direction.
        if (v.channels != 1) return 0.f;
        const float dz = v.source.z - listener_.z;
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!len) return 0.f;
        const auto& r = listener_right_;
        return clampf((dx * r.x + dy * r.y + dz * r.z) / len, -1.f, 1.f);
    }
    const float right_x = std::sin(listener_yaw_ + float(kPi) * 0.5f);
    const float right_y = -std::cos(listener_yaw_ + float(kPi) * 0.5f);
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-4f) return 0.0f;
    const float dot = (dx * right_x + dy * right_y) / len;
    return clampf(dot, -1.0f, 1.0f) * 0.8f;
}

// The encoded block of the first channel. The others follow at `stride`.
// `current` is the block at the cursor: only the block after it looks ahead.
AudioMixer::Encoded AudioMixer::encoded_block(Voice& v, uint32_t block, uint32_t current,
                                              const uint8_t** data, size_t* stride) {
    constexpr size_t block_bytes = 260;
    const AudioAsset& a = v.asset->info;
    const uint32_t chunk = a.head ? block / AudioBank::kChunkBlocks : 0;
    if (chunk && v.stream) {
        // The first chunk is with the wave, so the ring starts at the second.
        const uint32_t playing = current / AudioBank::kChunkBlocks;
        const uint8_t* bytes = nullptr;
        const auto found = chunk == playing || !playing ? v.stream->current(chunk, &bytes)
                                                        : v.stream->next(chunk, &bytes);
        if (found != AudioStream::Found::Ready)
            return found == AudioStream::Found::Wait ? Encoded::Wait : Encoded::Failed;
        *stride = AudioBank::kChunkBlocks * block_bytes;
        *data = bytes + (block % AudioBank::kChunkBlocks) * block_bytes;
        return Encoded::Ready;
    }
    const auto& wave = *v.asset->wave;
    const auto state = (chunk ? wave.whole_state : wave.state).load(std::memory_order_acquire);
    if (state != AudioWave::State::Ready)
        return state == AudioWave::State::Pending ? Encoded::Wait : Encoded::Failed;
    const auto& bytes = chunk ? wave.whole : wave.bytes;
    const size_t channels = size_t(std::max(1, a.channels));
    const size_t first = chunk ? AudioBank::kChunkBlocks : 0;
    const size_t blocks = a.head && !chunk ? AudioBank::kChunkBlocks
                                           : (size_t(a.frames) + kImaSamplesPerBlock - 1) / kImaSamplesPerBlock - first;
    if ((channels - 1) * blocks + block - first >= bytes.size() / block_bytes) return Encoded::Failed;
    *stride = blocks * block_bytes;
    *data = bytes.data() + (block - first) * block_bytes;
    return Encoded::Ready;
}

AudioMixer::Encoded AudioMixer::try_block(Voice& v, uint32_t frame) {
    if (!v.asset || !v.is_ima) return Encoded::Failed;
    const uint32_t block = frame / uint32_t(ima_samples_per_block());
    if (v.block_index == block && !v.block.empty()) return Encoded::Ready;
    const AudioAsset& a = v.asset->info;
    const size_t channels = size_t(std::max(1, a.channels));
    const uint32_t first = block * uint32_t(kImaSamplesPerBlock);
    const size_t frames = first < a.frames ? std::min<size_t>(kImaSamplesPerBlock, a.frames - first) : 0;
    if (!frames) return Encoded::Failed;
    // Keep the decoded storage across refills. A busy landing can require
    // over 60 block decodes per tick, mostly mono ambience.
    constexpr size_t block_bytes = 260;
    constexpr size_t max_channels = 8;  // ima_decode format limit
    if (channels > max_channels) return Encoded::Failed;
    const uint8_t* src = nullptr;
    size_t stride = 0;
    auto found = encoded_block(v, block, block, &src, &stride);
    if (found != Encoded::Ready) return found;
    const uint8_t* ahead = nullptr;
    size_t ahead_stride = 0;
    const uint32_t after = first + uint32_t(kImaSamplesPerBlock);
    const uint32_t end = v.loop_end > v.loop_begin ? v.loop_end : a.frames;
    if (after < a.frames && (!v.stream || after <= end)) {
        found = encoded_block(v, block + 1, block, &ahead, &ahead_stride);
        if (found == Encoded::Wait) return found;
        if (found == Encoded::Failed) ahead = nullptr;
    }
    // Files store all blocks of each channel together. Gather just one
    // compressed block per channel for the decoder's interleaving pass.
    uint8_t packed[max_channels * block_bytes];
    if (channels > 1) {
        for (size_t c = 0; c < channels; ++c)
            std::memcpy(packed + c * block_bytes, src + c * stride, block_bytes);
        src = packed;
    }
    if (!ima_decode(src, block_bytes * channels, int(channels), frames, &v.block)) return Encoded::Failed;
    v.block_index = block;
    v.next_block = ahead;
    v.next_stride = ahead_stride;
    ++stats_.ima_blocks;
    return Encoded::Ready;
}

AudioMixer::Encoded AudioMixer::ensure_block(Voice& v, uint32_t frame) {
    auto found = try_block(v, frame);
    while (found == Encoded::Wait && wait_for_data_ && feed_) {
        feed_->wake();
        feed_->wait_for_read();
        found = try_block(v, frame);
    }
    return found;
}

// No data for these output frames. The source stands still, the envelope goes
// on: a fade ends when the PC ends it.
void AudioMixer::hold(Voice& v, size_t frames) {
    v.held += frames;
    stats_.late_frames += frames;
    if (v.fade_time <= 0.f || v.fade_t >= v.fade_time) return;
    v.fade_t = std::min(v.fade_time, v.fade_t + float(double(frames) / double(rate_)));
    if (v.fade_t >= v.fade_time && v.fade_to <= 0.f) v.finished = true;
}

void AudioMixer::end(uint32_t instance) {
    auto it = instances_.find(instance);
    if (it == instances_.end()) return;
    const auto& voices = it->second.voices;
    if (std::any_of(voices.begin(), voices.end(), [](const Voice& v) {
            return v.held && !v.finished && v.loops_left && !(v.fade_time > 0.f && v.fade_to <= 0.f);
        })) return;
    stop(instance);
}

bool AudioMixer::ensure_vorbis(Voice& v, double frame) {
    if (!v.vorbis) return false;
    if (!v.asset) return false;
    const int channels = std::max(1, v.channels);
    if (frame >= v.vstart && frame < v.vstart + double(v.vbuf_frames)) return true;
    if (std::floor(frame) == v.vprevious_frame) return true;
    if (v.vorbis_eof) return false;
    // Refill from the decoder. The buffer is contiguous in source frames; the
    // cursor only moves forward, so skipping one buffer is enough for a 4096
    // frame block and a pitch of up to 4x.
    while (v.vpos <= frame) {
        // Linear interpolation may read the next buffer before the current
        // source frame is consumed (44100 -> 48000 has repeated integer
        // frames). Retain that frame for both channels and the next output.
        if (v.vbuf_frames) {
            const auto last = v.vbuf.begin() + (v.vbuf_frames - 1) * size_t(channels);
            v.vprevious.assign(last, last + channels);
            v.vprevious_frame = v.vstart + double(v.vbuf_frames - 1);
        }
        const VorbisPrefetch::Block block = v.vorbis->prefetch->next(&v.vbuf);
        stats_.vorbis_decode_ms += block.decode_ms;
        ++stats_.vorbis_refills;
        if (block.inline_read) ++stats_.vorbis_inline;
        stats_.vorbis_frames += uint64_t(block.frames);
        if (block.frames == 0) {
            v.vorbis_eof = true;
            return false;
        }
        v.vstart = v.vpos;
        v.vbuf_frames = block.frames;
        v.vpos += double(block.frames);
        if (frame >= v.vstart && frame < v.vstart + double(v.vbuf_frames)) return true;
    }
    return false;
}

bool AudioMixer::open_vorbis(Voice& v, const std::string& path) {
    auto* state = new VorbisState();
    int channels = 0, rate = 0, error = 0;
    state->v = amr_vorbis_open(path.c_str(), &channels, &rate, &error);
    if (!state->v) {
        delete state;
        return false;
    }
    state->channels = channels;
    state->rate = rate;
    state->path = path;
    v.vorbis = state;
    state->prefetch = std::make_unique<VorbisPrefetch>(state->v, std::max(1, channels),
                                                       VorbisState::kBlockFrames, !inline_vorbis_, timing_);
    v.vbuf.assign(VorbisState::kBlockFrames * size_t(std::max(1, channels)), 0.0f);
    v.vstart = 0.0;
    v.vpos = 0.0;
    v.vbuf_frames = 0;
    v.vorbis_eof = false;
    ++stats_.vorbis_streams;
    return true;
}

void AudioMixer::close_vorbis(Voice& v) {
    if (!v.vorbis) return;
    v.vorbis->prefetch.reset();  // stops and joins the decoder thread first
    amr_vorbis_close(v.vorbis->v);
    delete v.vorbis;
    v.vorbis = nullptr;
    if (stats_.vorbis_streams > 0) --stats_.vorbis_streams;
}

// `n` frames of a voice that stay inside one decoded block. The same arithmetic in the same order as the loop of
// render_voice, so the same bits.
template <int kChannels, bool kEcho>
static double mix_block(const int16_t* pcm, uint32_t first, double cursor, double step, float gl, float gr, float ge,
                        float env, float* __restrict out_l, float* __restrict out_r, float* __restrict echo, size_t n) {
    constexpr size_t kBatch = 32;
    int16_t pair[kBatch * 2 * kChannels];  // the frame at the cursor and the next one
    float part[kBatch];
#ifdef __ARM_NEON
    const float32x4_t left = vdupq_n_f32(gl), right = vdupq_n_f32(gr), envelope = vdupq_n_f32(env);
    const float32x4_t place = vdupq_n_f32(ge * env);
    const auto wide = [](int16x4_t x) { return vcvtq_n_f32_s32(vmovl_s16(x), 15); };  // / 32768, exact
#endif
    while (n) {
        const size_t count = std::min(n, kBatch);
        for (size_t i = 0; i < count; ++i) {
            const uint32_t frame = uint32_t(cursor);
            part[i] = float(cursor - double(frame));
            std::memcpy(pair + i * 2 * kChannels, pcm + size_t(frame - first) * kChannels, 4 * kChannels);
            cursor += step;
        }
        size_t i = 0;
#ifdef __ARM_NEON
        for (; i + 4 <= count; i += 4) {
            const float32x4_t frac = vld1q_f32(part + i);
            float32x4_t l, r;
            if constexpr (kChannels == 1) {
                const int16x4x2_t at = vld2_s16(pair + i * 2);
                const float32x4_t x = wide(at.val[0]);
                l = r = vaddq_f32(x, vmulq_f32(vsubq_f32(wide(at.val[1]), x), frac));
            } else {
                const int16x4x4_t at = vld4_s16(pair + i * 4);
                const float32x4_t x = wide(at.val[0]), y = wide(at.val[1]);
                l = vaddq_f32(x, vmulq_f32(vsubq_f32(wide(at.val[2]), x), frac));
                r = vaddq_f32(y, vmulq_f32(vsubq_f32(wide(at.val[3]), y), frac));
            }
            vst1q_f32(out_l + i, vaddq_f32(vld1q_f32(out_l + i), vmulq_f32(vmulq_f32(l, left), envelope)));
            vst1q_f32(out_r + i, vaddq_f32(vld1q_f32(out_r + i), vmulq_f32(vmulq_f32(r, right), envelope)));
            if constexpr (kEcho) vst1q_f32(echo + i, vaddq_f32(vld1q_f32(echo + i), vmulq_f32(vaddq_f32(l, r), place)));
        }
#endif
        for (; i < count; ++i) {
            const int16_t* at = pair + i * 2 * kChannels;
            const float x = float(at[0]) / 32768.0f, y = float(at[kChannels]) / 32768.0f;
            const float l = x + (y - x) * part[i];
            float r = l;
            if constexpr (kChannels == 2) {
                const float x1 = float(at[1]) / 32768.0f, y1 = float(at[3]) / 32768.0f;
                r = x1 + (y1 - x1) * part[i];
            }
            out_l[i] += l * gl * env;
            out_r[i] += r * gr * env;
            if constexpr (kEcho) echo[i] += (l + r) * (ge * env);
        }
        out_l += count;
        out_r += count;
        if constexpr (kEcho) echo += count;
        n -= count;
    }
    return cursor;
}

// A filtered mono voice has one recurrence, shared by both ears and the
// reverb send. Keep that recurrence in sample order inside a decoded block.
// The caller handles the first filtered sample and all block/loop edges.
template <bool kEcho>
static double mix_low_mono(const int16_t* pcm, uint32_t first, double cursor, double step,
                           float gl, float gr, float ge, float env, float pass, float& memory,
                           float* __restrict left, float* __restrict right, float* __restrict echo, size_t n) {
    float low = memory;
    for (size_t i = 0; i < n; ++i) {
        const uint32_t frame = uint32_t(cursor);
        const float frac = float(cursor - double(frame));
        const auto* at = pcm + (frame - first);
        const float x = float(at[0]) / 32768.f, y = float(at[1]) / 32768.f;
        const float sample = x + (y - x) * frac;
        low += pass * (sample - low);
        left[i] += low * gl * env;
        right[i] += low * gr * env;
        if constexpr (kEcho) echo[i] += (low + low) * (ge * env);
        cursor += step;
    }
    memory = low;
    return cursor;
}

void AudioMixer::render_voice(Voice& v, float* out_l, float* out_r, float* echo, size_t frames) {
    if (v.finished) return;
    if (!v.asset) {
        v.finished = true;
        return;
    }
    const AudioAsset& a = v.asset->info;
    if (a.codec == "vorbis" && !v.vorbis) {
        if (!open_vorbis(v, a.file)) {
            v.finished = true;
            return;
        }
    }
    double level_sum[2] = {}, level_peak[2] = {};
    float fade_min = 1.0f, fade_max = 0.0f;
    const float attenuation = distance_gain(v);
    const float pan = pan_of(v);
    // FALSoundSource::Update 0x10d71df..0x10d7214: stereo buffer
    // (+0x2c == 2) scales by [0x1c8e8ec] before the [0,1] AL_GAIN clamp.
    // A stereo buffer already contains its two channels.
    const bool stereo = v.pc_audio && v.channels == 2;
    float gain = v.base_gain * v.velocity_gain * attenuation;
    // Cue +88 at 0xb6fb50, then group (+3c) at 0xb6fba6..0xb6fbed.
    if (v.pc_audio) gain = v.channel ? std::max(0.f, gain * group_gains_[v.group_index] * (stereo ? 1.25f : 1.f)) : 0.f;
    const float max_envelope = v.pc_audio && gain > 0.f ? 1.f / gain : std::numeric_limits<float>::max();
    const float left = stereo ? 1.f : std::cos((pan + 1.0f) * float(kPi) * 0.25f);
    const float right = stereo ? 1.f : std::sin((pan + 1.0f) * float(kPi) * 0.25f);
    const float gl = gain * left, gr = gain * right;
    // 010D7273: a sound with a place, or of one channel, goes to the echo with .707 of its level from any side,
    // and the echo takes the mean of its two inputs. A group can refuse it, 00B77B28.
    if (!v.pc_audio || !(v.spatial || v.channels == 1) || (dry_groups_ >> v.group_index & 1)) echo = nullptr;
    const float ge = gain * .70710678f * .5f;
    const size_t start = skip_delay(v, frames);
    if (start == frames) return;
    const uint32_t frames_total = a.frames;
    const uint32_t loop_end = v.loop_end > v.loop_begin ? v.loop_end : frames_total;
    const uint32_t loop_len = loop_end > v.loop_begin ? loop_end - v.loop_begin : frames_total;
    const int ch = std::max(1, a.channels);
    const size_t vch = size_t(a.channels > 0 ? a.channels : 1);
    const uint32_t block_frames = uint32_t(kImaSamplesPerBlock);
    const float fade_step = float(1.0 / double(rate_));
    const double loop_t0 = timing_ ? cpu_now_ms() : 0.0;
    // Per-voice invariants the loop used to reload or recompute per output
    // frame. None of them can change inside it: the loop only advances the
    // cursor, the fade envelope and the frame counter.
    const bool is_ima = v.is_ima;
    const bool vorbis_codec = a.codec == "vorbis";
    const double loop_end_d = double(loop_end);
    // A positive completed fade holds fade_to until the next command. Its
    // duration stays set so that a later command can read the envelope.
    const bool fading = v.fade_time > 0.f && (mixer_slow || v.fade_t < v.fade_time || v.fade_to <= 0.f);
    const bool contact = contacts_ && !v.started;
    const bool unheard = heard_ && !v.heard && (gl != 0.0f || gr != 0.0f);
    const bool sink = level_sink_ != nullptr || contact || unheard;
    // A voice whose two channel gains are exactly zero cannot change a single
    // output sample: out_l[i] += l * 0.0f * env is a signed zero for any finite
    // l and env, and mix_l/mix_r are zeroed per block. In this level every
    // distance-attenuated emitter is outside its radius_max for the whole run
    // (6 of 8 IMA voices, 90% of all voice-ticks), yet the mixer used to
    // resample 1,600 frames of silence per voice per tick. The loop still
    // advances the cursor one step at a time and still runs the loop wrap, so
    // the source position, the frame count and the Finish event are identical;
    // only the decode, the interpolation and the accumulate are skipped.
    // Vorbis is excluded on purpose: its cursor advance is also a decoder-ring
    // consume, so a long silent stretch would leave the prefetch many buffers
    // behind and a single refill cannot skip that far. IMA reads its block at
    // random access, so a silent stretch costs it nothing.
    const bool silent = is_ima && gl == 0.0f && gr == 0.0f;
    if (is_ima && !silent && ensure_block(v, uint32_t(v.cursor)) == Encoded::Wait) {
        hold(v, frames - start);
        if (v.finished) voice_event(v, Event::Kind::Finish);
        return;
    }
    if (v.held != v.held_told) {
        const uint64_t late = v.held - v.held_told;
        v.held_told = v.held;
        ++stats_.late_voices;
        stats_.late_worst = std::max(stats_.late_worst, late);
        if (late_.size() < 64) late_.push_back({v.asset_key, uint32_t(late), !v.started});
    }
    size_t missing = 0;
    // The start event fires on the first rendered sample of the voice; a voice
    // whose delay swallows this whole block does not fire it yet.
    stats_.voice_frames += frames - start;
    if (silent) stats_.silent_frames += frames - start;
    if (!v.started && start < frames) voice_event(v, Event::Kind::Start);
    // 010D724F: the PC gives the high tones to the low-pass filter of its sound library, whose level is that at 5 kHz.
    const float high = v.pc_audio ? clampf(v.high * distance_high(v) * group_high_[v.group_index], .01f, 1.f) : 1.f;
    const bool muffled = high < 1.f && !silent;
    const bool two = ch >= 2;  // a mono wave goes through the filter once
    const float pass = muffled ? low_pass_step(high, float(rate_)) : 1.f;
    bool fresh = muffled && !v.muffled;
    v.muffled = muffled;
    // Nearly every voice: from sample to sample only the place in the wave changes.
    const bool plain = is_ima && !fading && !sink && v.step > 0.0 && !mixer_slow &&
                       (a.channels == 1 || (a.channels == 2 && !muffled));
#ifdef AMR_TEST_SWITCHES
    frames_by_loop[!is_ima ? 1 : fading ? 2 : muffled ? 3 : 0] += frames - start;
#endif
    const float level = v.pc_audio ? clampf(v.fade_to, 0.f, max_envelope) : v.fade_to;
    for (size_t i = start; i < frames; ++i) {
        if (plain && !fresh && v.cursor >= 0.0 &&
            (silent || (v.block_index == uint32_t(v.cursor) / block_frames && v.block.size() > vch))) {
            // As far as the next frame is in this block too, and the loop does not end.
            const uint32_t first = v.block_index * block_frames;
            const double last =
                silent ? loop_end_d : std::min(double(first + uint32_t(v.block.size() / vch) - 1), loop_end_d);
            const double room = (last - v.cursor) / v.step - 1.0;
            const size_t n = room >= 1.0 ? size_t(std::min(double(frames - i), room)) : 0;
            if (n) {
                if (silent)
                    for (size_t k = 0; k < n; ++k) v.cursor += v.step;
                else if (muffled)
                    v.cursor = (echo ? mix_low_mono<true> : mix_low_mono<false>)(
                        v.block.data(), first, v.cursor, v.step, gl, gr, ge, level, pass, v.low[0],
                        out_l + i, out_r + i, echo ? echo + i : nullptr, n);
                else
                    v.cursor = (a.channels == 1 ? echo ? mix_block<1, true> : mix_block<1, false>
                                                : echo ? mix_block<2, true> : mix_block<2, false>)(
                        v.block.data(), first, v.cursor, v.step, gl, gr, ge, level, out_l + i, out_r + i,
                        echo ? echo + i : nullptr, n);
                v.frames_played += n;
                i += n;
                if (i == frames) break;
            }
        }
        float l = 0.0f;
        float r = 0.0f;
        if (!silent) {
            const uint32_t f0 = uint32_t(v.cursor);
            const float frac = float(v.cursor - double(f0));
            if (is_ima) {
                // Decode at most once per block, then read the cached s16 block.
                // `source_sample` used to branch on the codec name and call
                // ima_samples_per_block() four times per output frame; the block
                // transition is the only state the loop needs.
                if (v.block_index != f0 / block_frames) {
                    const auto found = ensure_block(v, f0);
                    if (found != Encoded::Ready) {
                        if (found == Encoded::Wait) missing = frames - i;
                        else v.finished = true;
                        break;
                    }
                }
                const int16_t* pcm = v.block.data();
                const size_t pcm_size = v.block.size();
                const size_t base = size_t(f0 % block_frames) * vch;
                const size_t next_base = size_t((f0 + 1) % block_frames) * vch;
                // The next block's first decoded sample is its LE header predictor.
                // Read that without replacing the current cache or decoding ahead.
                const bool next_in_block = (f0 + 1) / block_frames == v.block_index;
                // Both slots of the block that holds the cursor are inside the
                // decoded block by construction: the cursor is a source frame of
                // this voice and `block_index` was checked above (or, for the
                // lookahead slot, `next_in_block` was). Only the cross-block
                // lookahead needs the encoded-image read and its validation.
                auto raw = [&](size_t at, int c) -> float {
                    return float(pcm[at + size_t(c)]) / 32768.0f;
                };
                auto next = [&](int c) -> float {
                    if (next_in_block) {
                        // The lookahead slot can be one past the asset's last frame,
                        // which is one past the decoded block: keep that one test.
                        const size_t idx = next_base + size_t(c);
                        return idx < pcm_size ? float(pcm[idx]) / 32768.0f : 0.0f;
                    }
                    if (!v.next_block) return 0.0f;
                    // Reject invalid headers just as ima_decode does.
                    for (size_t channel = 0; channel < vch; ++channel)
                        if (v.next_block[channel * v.next_stride + 2] > 88) return 0.0f;
                    const auto* p = v.next_block + size_t(c) * v.next_stride;
                    return float(int16_t(uint16_t(p[0]) | (uint16_t(p[1]) << 8))) / 32768.0f;
                };
                if (a.channels > 0) {
                    const float x0 = raw(base, 0);
                    const float y0 = next(0);
                    l = x0 + (y0 - x0) * frac;
                    if (ch >= 2) {
                        const float x1 = raw(base, 1);
                        const float y1 = next(1);
                        r = x1 + (y1 - x1) * frac;
                    } else {
                        r = l;
                    }
                    if (ch >= 4) {
                        const float x2 = raw(base, 2);
                        const float y2 = next(2);
                        const float x3 = raw(base, 3);
                        const float y3 = next(3);
                        l += 0.7071f * (x2 + (y2 - x2) * frac);
                        r += 0.7071f * (x3 + (y3 - x3) * frac);
                    }
                }
            } else {
                // Vorbis: the decoder buffer is contiguous in source frames, so a
                // frame costs one range test and the interpolation reads. The
                // refill path is only entered at a buffer edge (or when the frame
                // retained across a refill is the one read); it used to be three
                // out-of-line ensure_vorbis calls and four source_sample calls per
                // output frame, each re-reading the codec name and the buffer.
                const bool in_range =
                    v.vorbis && v.cursor >= v.vstart && v.cursor < v.vstart + double(v.vbuf_frames);
                if (!in_range && (!v.vorbis || !ensure_vorbis(v, v.cursor))) {
                    v.finished = true;
                    break;
                }
                const double next_frame = v.cursor + 1.0;
                bool have_next = next_frame >= v.vstart && next_frame < v.vstart + double(v.vbuf_frames);
                if (!have_next) have_next = ensure_vorbis(v, next_frame);
                // A source frame is one of three cases: the last frame retained
                // from the previous buffer, an indexed frame of the buffer, or
                // silence past it. Reading it here keeps the bounds test and the
                // channel clamp but drops the out-of-line call and its codec test.
                auto at = [&](uint32_t f, int c) -> float {
                    const int channel = c < a.channels ? c : a.channels - 1;
                    if (channel < 0) return 0.0f;
                    if (double(f) == v.vprevious_frame && size_t(channel) < v.vprevious.size())
                        return v.vprevious[size_t(channel)];
                    const double rel = double(f) - v.vstart;
                    if (rel < 0.0 || rel >= double(v.vbuf_frames)) return 0.0f;
                    const size_t idx = size_t(rel) * vch + size_t(channel);
                    return idx < v.vbuf.size() ? v.vbuf[idx] : 0.0f;
                };
                auto s = [&](int c) -> float {
                    if (!have_next) return at(f0, c);
                    const float x = at(f0, c);
                    const float y = at(f0 + 1, c);
                    return x + (y - x) * frac;
                };
                l = s(0);
                r = ch >= 2 ? s(1) : l;
                if (ch >= 4) {
                    l += 0.7071f * s(2);
                    r += 0.7071f * s(3);
                }
            }
        }
        if (muffled) {
            if (fresh) v.low[0] = l, v.low[1] = r, fresh = false;
            l = v.low[0] += pass * (l - v.low[0]);
            r = two ? v.low[1] += pass * (r - v.low[1]) : l;
        }
        float env = v.fade_to;
        if (fading) {
            v.fade_t += fade_step;
            const float t = clampf(v.fade_t / v.fade_time, 0.0f, 1.0f);
            env = v.fade_from + (v.fade_to - v.fade_from) * t;
            if (v.fade_t >= v.fade_time) {
                env = v.fade_to;
                if (v.fade_to <= 0.0f) {
                    v.finished = true;
                    break;
                }
            }
        }
        if (v.pc_audio) env = clampf(env, 0.f, max_envelope);
        if (sink) {
            const double sample[2] = {double(l * gl * env * master_) * 32767.0,
                                      double(r * gr * env * master_) * 32767.0};
            for (int c = 0; c < 2; ++c) {
                level_sum[c] += sample[c] * sample[c];
                level_peak[c] = std::max(level_peak[c], std::fabs(sample[c]));
            }
            fade_min = std::min(fade_min, env); fade_max = std::max(fade_max, env);
        }
        if (!silent) {
            out_l[i] += l * gl * env;
            out_r[i] += r * gr * env;
            if (echo) echo[i] += (l + r) * (ge * env);
        }
        v.cursor += v.step;
        ++v.frames_played;
        if (v.cursor >= loop_end_d) {
            if (v.loops_left == 0 || v.loops_left > 1) {
                if (v.loops_left > 1) --v.loops_left;
                v.cursor -= double(loop_len);
                if (v.cursor >= loop_end_d) v.cursor = v.loop_begin;  // a loop shorter than one step
                if (vorbis_codec) {
                    v.vorbis->prefetch->rewind();
                    v.vstart = 0.0;
                    v.vpos = 0.0;
                    v.vbuf_frames = 0;
                    v.vprevious.clear();
                    v.vprevious_frame = -1.0;
                    v.vorbis_eof = false;
                } else if (v.cursor < double(v.loop_begin)) {
                    v.cursor = double(v.loop_begin);
                }
            } else {
                v.finished = true;
                break;
            }
        }
        if (is_ima && v.cursor < 0.0) v.cursor = 0.0;
    }
    if (missing) hold(v, missing);
    if (v.stream && !v.finished) {
        // A silent voice moves without decoding: let its chunks go as well.
        const uint32_t chunk = uint32_t(v.cursor) / block_frames / AudioBank::kChunkBlocks;
        const uint8_t* unused;
        if (chunk && uint32_t(v.cursor) / block_frames != v.block_index) v.stream->current(chunk, &unused);
        if (v.stream->freed() && feed_) feed_->wake();
    }
    if (timing_ && vorbis_codec) stats_.vorbis_render_ms += cpu_ms(loop_t0);
    if (unheard && level_sum[0] + level_sum[1] > 0.0) {
        v.heard = true;
        heard_->push({v.instance, float(std::sqrt(std::max(level_sum[0], level_sum[1]) / double(frames)))});
    }
    if (contact) {
        const auto& marker = instances_.at(v.instance).marker;
        const auto q = [](double x) { return uint16_t(std::min(65535., std::max(0., x + .5))); };
        const auto dx = v.source.x - listener_.x, dy = v.source.y - listener_.y, dz = v.source.z - listener_.z;
        AudioContact row{};
        row.sequence = marker.sequence;
        row.bone = marker.bone;
        row.key = marker.key;
        row.instance = v.instance;
        row.leaf = uint8_t(std::min(255, v.leaf));
        row.pan = int16_t(std::round(pan * 32767.f));
        if (v.has_source && have_listener_) row.distance16 = q(16 * std::sqrt(dx*dx + dy*dy + dz*dz));
        row.attenuation = q(32768 * attenuation);
        row.gain = q(32768 * gain * fade_max * master_);
        for (int i = 0; i < 2; ++i) {
            row.rms[i] = q(std::sqrt(level_sum[i] / frames));
            row.peak[i] = q(level_peak[i]);
        }
        row.steals = uint8_t(std::min(255, stats_.voice_steals));
        if (underruns_) row.underruns = uint8_t(std::min<uint64_t>(255, underruns_()));
        contacts_->push(row);
    }
    if (level_sink_) {
        const double dx = double(v.source.x) - listener_.x, dy = double(v.source.y) - listener_.y,
                     dz = double(v.source.z) - listener_.z;
        char line[2048];
        std::snprintf(line, sizeof line,
            "level voice tick=%llu id=%u leaf=%d asset=%s graph=%.9g instance=%.9g class=%.9g base=%.9g group=%.9g "
            "attenuate=%d spatial=%d radius_min=%.9g radius_max=%.9g db_at_max=%.9g model=%d "
            "distance=%.9g attenuation=%.9g pan=%.9g pan_l=%.9g pan_r=%.9g fade_min=%.9g fade_max=%.9g master=%.9g "
            "frames=%llu rms_l=%.9g rms_r=%.9g peak_l=%.9g peak_r=%.9g",
            static_cast<unsigned long long>(frame_counter_), v.instance, v.leaf, v.asset_key.c_str(),
            double(v.volume), double(instances_.at(v.instance).volume),
            double(sound_class_volume(instances_.at(v.instance).sound_class)), double(v.base_gain * v.velocity_gain),
            v.pc_audio ? double(group_gains_[v.group_index]) : 1.0, int(v.falloff.attenuate), int(v.spatial),
            double(v.falloff.radius_min), double(v.falloff.radius_max), double(v.falloff.db_at_max), v.falloff.model,
            v.has_source ? std::sqrt(dx*dx+dy*dy+dz*dz) : 0.0, double(distance_gain(v)), double(pan),
            double(left), double(right),
            double(fade_min), double(fade_max), double(master_), static_cast<unsigned long long>(frames),
            std::sqrt(level_sum[0]/frames), std::sqrt(level_sum[1]/frames), level_peak[0], level_peak[1]);
        level_sink_(line);
    }
    if (v.finished) {
        close_vorbis(v);
        voice_event(v, Event::Kind::Finish);
    }
}

void AudioMixer::voice_event(Voice& v, Event::Kind kind, bool dropped) {
    if (kind == Event::Kind::Start) {
        v.started = true;
        ++stats_.voices_started;
    } else {
        ++stats_.voices_finished;
    }
    if (!events_) return;
    Event e;
    e.kind = kind;
    e.instance = v.instance;
    e.leaf = v.leaf;
    e.cue = instances_.at(v.instance).cue;
    e.package = v.asset->info.package;
    e.subtitle = instances_.at(v.instance).subtitle;
    e.subtitle.suppressed |= (v.asset->track.flags() & AudioCaptions::Suppress) != 0;
    e.wave = v.asset->info.object;
    e.volume = v.base_gain;
    e.duration = kind == Event::Kind::Start ? asset_seconds(v.asset->info)
                                           : double(v.frames_played) / double(rate_);
    e.spatial = v.spatial;
    e.dropped = dropped;
    emit(e);
}

AudioMixer::Voice AudioMixer::make_voice(const AudioLeaf& leaf, const AudioPlan& plan, const Asset* asset, const Instance& inst) const {
    const AudioAsset& a = asset->info;
    Voice v;
    v.asset_key = leaf.asset_key;
    v.asset = asset;
    v.channels = a.channels;
    v.frames = a.frames;
    v.is_ima = a.codec == "ima";
    v.volume = leaf.volume;
    v.pitch = leaf.pitch;
    v.delay = leaf.delay;
    v.pc_audio = plan.pc_audio;
    v.group_index = plan.group_index < group_gains_.size() ? plan.group_index : 0;
    v.group_max_distance = plan.group_max_distance;
    v.spatial = leaf.spatial;
    v.falloff = leaf.falloff();
    v.outer = leaf.outer;
    v.base_gain = std::max(0.0f, leaf.volume * inst.start_volume * sound_class_volume(inst.sound_class));
    v.fade_from = 1.0f;
    v.fade_to = 1.0f;
    v.fade_time = 0.0f;
    v.loop_begin = a.loop_begin < a.frames ? a.loop_begin : 0;
    v.loop_end = a.loop_length > 0 ? std::min(a.frames, a.loop_begin + a.loop_length) : a.frames;
    v.loops_left = leaf.loop_count;
    v.always = plan.always;
    v.endless = plan.endless;
    v.waits = plan.remains || leaf.waits;
    v.step = (double(a.sample_rate) / double(rate_)) * double(source_pitch(plan.pc_audio, leaf.pitch * inst.pitch));
    return v;
}

// Of a voice on its way to the mixer thread: what that thread would ask memory for, and the reads.
void AudioMixer::prepare_output(Voice& voice) {
    if (voice.is_ima && voice.channels > 0 && voice.channels <= 8)
        voice.block.reserve(kImaSamplesPerBlock * size_t(voice.channels));
    // The rest of the wave is in memory, or on its way there, only when a sound asked for it.
    if (!feed_ || !voice.asset->info.head || voice.asset->wave->rest) return;
    voice.stream = std::make_shared<AudioStream>(voice.asset->info, voice.loop_begin,
        voice.loop_end > voice.loop_begin ? voice.loop_end : voice.frames, voice.loops_left);
    feed_->open(voice.stream);
}

bool AudioMixer::add(uint32_t instance, const AudioPlan& plan, const std::vector<int>& leaves) {
    const auto it = instances_.find(instance);
    if (it == instances_.end() || it->second.voices.empty()) return false;
    Instance& inst = it->second;
    // The fade of the sound goes on in its new voices.
    const Voice* fade = &inst.voices.front();
    for (const Voice& v : inst.voices)
        if (v.fade_t > fade->fade_t) fade = &v;
    std::vector<Voice> voices;
    for (size_t i = 0; i < plan.leaves.size() && i < leaves.size(); ++i) {
        const auto asset = assets_.find(plan.leaves[i].asset_key);
        if (asset == assets_.end()) continue;
        Voice v = make_voice(plan.leaves[i], plan, asset->second, inst);
        v.instance = instance;
        v.leaf = leaves[i];
        v.source = fade->source;
        v.has_source = fade->has_source;
        v.fade_from = fade->fade_from;
        v.fade_to = fade->fade_to;
        v.fade_time = fade->fade_time;
        v.fade_t = fade->fade_t;
        voices.push_back(std::move(v));
    }
    if (voices.empty()) return false;
    if (output_) {
        auto pending = voices;
        for (auto& voice : pending) prepare_output(voice);
        output_->commands.emplace_back(Output::Add{instance, std::move(pending)});
    }
    take_voices(instance, voices);
    return true;
}

void AudioMixer::end_rounds(uint32_t instance) {
    if (const auto it = instances_.find(instance); it != instances_.end()) it->second.rounds = false;
    if (output_) output_->commands.emplace_back(Output::Add{instance, {}});
}

// The mixer thread can be behind the game: a voice that still sounds there keeps its place without a number.
void AudioMixer::take_voices(uint32_t instance, std::vector<Voice>& voices) {
    const auto it = instances_.find(instance);
    if (it == instances_.end()) return;
    auto& all = it->second.voices;
    for (Voice& fresh : voices) {
        Voice* place = nullptr;
        for (Voice& v : all) {
            if (v.leaf == fresh.leaf && !v.finished) v.leaf = -1;
            if (v.finished && (v.leaf == fresh.leaf || (v.leaf < 0 && !place))) place = &v;
        }
        if (place) {
            close_vorbis(*place);
            std::swap(*place, fresh);
        } else {
            all.push_back(std::move(fresh));
        }
    }
}

// A sound with a loop that draws again waits for its next turn, unless it has faded out.
bool AudioMixer::goes_on(const Instance& inst) {
    if (!inst.rounds) return false;
    return std::none_of(inst.voices.begin(), inst.voices.end(),
                        [](const Voice& v) { return v.fade_to <= 0.f && v.fade_t >= v.fade_time; });
}

uint32_t AudioMixer::play(const AudioPlan& plan, const std::string& cue,
                          const std::string& sound_class, const Vec3* source, float volume,
                          float pitch, bool ui, bool ambient, AudioSubtitlePolicy subtitle) {
    Instance inst;
    inst.subtitle = subtitle;
    inst.marker = plan.marker;
    inst.ui = ui;
    const auto category = audio_category_for_class(sound_class);
    inst.priority = category == "music" ? 3 : category == "dialogue" ? 2 :
                    ambient || category == "ambience" ? 0 : 1;
    inst.cue = cue;
    inst.sound_class = sound_class;
    inst.volume = volume;
    inst.pitch = pitch;
    inst.start_volume = volume;
    inst.rounds = !plan.rounds.empty();
    // Room for a turn that starts while the last one still ends, so the mixer thread need not ask for memory.
    inst.voices.reserve(plan.leaves.size() * (inst.rounds ? 2 : 1));
    for (size_t li = 0; li < plan.leaves.size(); ++li) {
        const auto it = assets_.find(plan.leaves[li].asset_key);
        if (it == assets_.end()) continue;
        Voice v = make_voice(plan.leaves[li], plan, it->second, inst);
        v.instance = next_instance_;
        v.leaf = int(li);
        if (source) {
            v.source = *source;
            v.has_source = true;
        }
        inst.voices.push_back(std::move(v));
    }
    if (inst.voices.empty()) {
        return 0;
    }
    // Reserve the extra menu slot even while gameplay is paused. Within
    // gameplay, prefer the oldest instance of the lowest eligible priority.
    if (instances_.size() >= size_t(max_voices_)) {
        auto victim = instances_.end();
        size_t gameplay = 0;
        for (auto it = instances_.begin(); it != instances_.end(); ++it) {
            const auto& active = it->second;
            if (!active.ui) ++gameplay;
            if (active.ui != ui || (!ui && active.priority > inst.priority)) continue;
            if (victim == instances_.end() || active.priority < victim->second.priority)
                victim = it;
        }
        if (ui ? victim != instances_.end() : gameplay >= size_t(max_voices_)) {
            if (victim == instances_.end()) return 0;
            stop(victim->first);
            ++stats_.voice_steals;
        }
    }
    const uint32_t id = next_instance_++;
    for (Voice& v : inst.voices) v.instance = id;
    if (output_) {
        std::map<uint32_t, Instance> pending;
        auto it = pending.emplace(id, inst).first;
        // A copy keeps no spare room.
        it->second.voices.reserve(it->second.voices.size() * (inst.rounds ? 2 : 1));
        for (auto& voice : it->second.voices) prepare_output(voice);
        output_->commands.emplace_back(Output::Start{pending.extract(it)});
    }
    instances_[id] = std::move(inst);
    ++stats_.instances_started;
    return id;
}

bool AudioMixer::playing(uint32_t instance) const {
    auto it = instances_.find(instance);
    return it != instances_.end() && !it->second.finished;
}

bool AudioMixer::endless(uint32_t instance) const {
    auto it = instances_.find(instance);
    return it != instances_.end() && (it->second.rounds || std::any_of(it->second.voices.begin(), it->second.voices.end(),
        [](const Voice& v) { return !v.finished && !v.loops_left; }));
}

float AudioMixer::seconds_left(uint32_t instance) const {
    double left = 0;
    if (auto it = instances_.find(instance); it != instances_.end())
        for (const Voice& v : it->second.voices)
            if (!v.finished && v.step > 0)
                left = std::max(left, std::max(0.0, v.delay) + (double(v.frames) - v.cursor) / v.step / rate_);
    return float(left);
}

float AudioMixer::instance_volume(uint32_t instance) const {
    auto it = instances_.find(instance);
    return it == instances_.end() ? 0.0f : it->second.volume;
}

void AudioMixer::stop(uint32_t instance) {
    auto it = instances_.find(instance);
    if (it == instances_.end()) return;
    if (output_) output_->commands.emplace_back(Output::Stop{instance});
    for (Voice& v : it->second.voices) {
        close_vorbis(v);
        if (!v.finished) {
            v.finished = true;
            ++stats_.voices_stopped;
        }
    }
    Event e;
    e.kind = Event::Kind::Stop;
    e.instance = instance;
    if (events_) e.cue = it->second.cue;
    instances_.erase(it);
    emit(e);
}

void AudioMixer::fade(uint32_t instance, float duration, float target_volume) {
    auto it = instances_.find(instance);
    if (it == instances_.end()) return;
    if (output_) output_->commands.emplace_back(Output::Fade{instance, duration, target_volume, false});
    it->second.volume = target_volume;
    for (Voice& v : it->second.voices) {
        const float current = v.fade_time > 0
                                  ? v.fade_from + (v.fade_to - v.fade_from) *
                                                      clampf(v.fade_t / v.fade_time, 0, 1)
                                  : v.fade_to;
        v.fade_from = current;
        v.fade_to = target_volume;
        v.fade_time = std::max(0.0f, duration);
        v.fade_t = 0.0f;
        if (duration <= 0.0f) {
            v.fade_from = target_volume;
            v.fade_to = target_volume;
            v.fade_time = 0.0f;
            if (target_volume <= 0.0f) v.finished = true;
        }
    }
}

void AudioMixer::adjust_volume(uint32_t instance, float duration, float target_volume) {
    fade(instance, duration, target_volume);
}

void AudioMixer::fade_in(uint32_t instance, float duration, float target_volume) {
    auto it = instances_.find(instance);
    if (it == instances_.end()) return;
    if (output_) output_->commands.emplace_back(Output::Fade{instance, duration, target_volume, true});
    it->second.volume = target_volume;
    for (Voice& v : it->second.voices) {
        v.fade_from = duration > 0.f ? 0.f : target_volume;
        v.fade_to = target_volume;
        v.fade_time = std::max(0.f, duration);
        v.fade_t = 0.f;
    }
}

// UTdSoundNodeVelocity::ParseNodes (PS3 0x6ae08, PC 0x122be20).
// Seed the filter from the first observed speed. Limit changes in speed
// units per tick before clamping to the authored interval (+50, +54).
void AudioVelocity::apply(float speed, float dt, float& volume, float& pitch) {
    if (max_speed < min_speed) return;
    if (previous < 0.f) previous = speed;
    const float range = max_speed - min_speed;
    float delta = speed - previous;
    if (delta < 0 && fall > 0) delta = std::max(delta, -(range / fall) * dt);
    if (delta > 0 && rise > 0) delta = std::min(delta, (range / rise) * dt);
    previous = std::clamp(previous + delta, min_speed, max_speed);
    // 0x122c0c5..0x122c1e2
    const auto at = [&](float slowest, float fastest) {
        if (previous <= min_speed) return double(slowest);
        if (previous >= max_speed) return double(fastest);
        return sound_between(previous, min_speed, max_speed, slowest, fastest, curve);
    };
    volume = float(at(min_volume, max_volume) * volume);
    pitch = float(at(min_pitch, max_pitch) * pitch);
}

void AudioMixer::modulate(uint32_t instance, int leaf, float gain, float pitch, float high) {
    auto it = instances_.find(instance);
    if (it == instances_.end()) return;
    for (auto& v : it->second.voices) {
        if (v.leaf != leaf) continue;
        const double step = (double(v.asset->info.sample_rate) / double(rate_)) *
                            source_pitch(v.pc_audio, v.pitch * it->second.pitch * pitch);
        if (v.velocity_gain == gain && v.step == step && v.high == high) return;
        v.velocity_gain = gain;
        v.high = high;
        v.step = step;
        if (output_) output_->commands.emplace_back(Output::Modulate{instance, leaf, gain, pitch, high});
        return;
    }
}

void AudioMixer::set_channel(uint32_t instance, int leaf, bool on, bool end) {
    auto it = instances_.find(instance);
    if (it == instances_.end()) return;
    for (auto& v : it->second.voices) {
        if (v.leaf != leaf || v.finished) continue;
        v.channel = on;
        if (!end) return;
        v.finished = true;
        close_vorbis(v);
        return;
    }
}

// UAudioDevice::Update 0x00b70200. Each update sorts the waves that can be heard by their level (0x00b68590), and the
// loudest get the channels. The wave of a SoundNodeAmbient without a channel waits for one (mode 2, 0x00b7e9a8), any other
// ends (0x00b6b340), also a loop, and the node above it is not told: that loop never turns again (0x00b77a63).
// A wave with bUberAlwaysPlay is never ended, and it is ranked in silence too (0x00b77b78).
void AudioMixer::choose_channels() {
    int playing = 0;
    for (const auto& [id, inst] : instances_)
        for (const auto& v : inst.voices) playing += !v.finished;
    if (playing <= channels_ && !without_channel_) return;
    ranked_.clear();
    without_channel_ = 0;
    for (auto& [id, inst] : instances_)
        for (auto& v : inst.voices) {
            if (v.finished || v.delay > 0.0) continue;
            const float near = v.velocity_gain * distance_gain(v);
            const float fade = v.fade_time > 0 ? v.fade_from + (v.fade_to - v.fade_from) * clampf(v.fade_t / v.fade_time, 0, 1) : v.fade_to;
            // The volumes of the component and of the group say if it is heard, not how it ranks (0x00b77a78).
            if (v.base_gain * near * fade * group_gains_[v.group_index] <= 1e-4f && !v.endless) {
                without_channel_ += !v.channel;
                continue;
            }
            ranked_.push_back({v.volume * near + (v.always ? 1.f : 0.f), &v});
        }
    const size_t kept = std::min(ranked_.size(), size_t(channels_));
    if (kept < ranked_.size())
        std::nth_element(ranked_.begin(), ranked_.begin() + kept, ranked_.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return a.second->instance != b.second->instance ? a.second->instance < b.second->instance : a.second->leaf < b.second->leaf;
        });
    for (size_t i = 0; i < ranked_.size(); ++i) {
        auto& v = *ranked_[i].second;
        const bool on = i < kept, end = !on && !v.waits && !v.endless;
        without_channel_ += !on && !end;
        if (v.channel == on) continue;
        if (output_) output_->commands.emplace_back(Output::Channel{v.instance, v.leaf, on, end});
        v.channel = on;
        if (!end) continue;
        v.finished = true;
        close_vorbis(v);
        ++stats_.dropped;
        voice_event(v, Event::Kind::Finish, true);
    }
}

void AudioMixer::move_source(uint32_t instance, const Vec3& location, int leaf) {
    auto it = instances_.find(instance);
    if (it == instances_.end() || it->second.voices.empty()) return;
    bool moved = false;
    for (auto& voice : it->second.voices) {
        if (leaf >= 0 && voice.leaf != leaf) continue;
        moved |= voice.source.x != location.x || voice.source.y != location.y || voice.source.z != location.z;
        voice.source = location;
    }
    if (!moved) return;
    // Only copy the position into the render queue. Actors stay on the game thread.
    if (output_) output_->commands.emplace_back(Output::Move{instance, location, leaf});
}

void AudioMixer::set_listener(const Vec3& position, float yaw_radians, float pitch_radians, float roll_radians) {
    listener_ = position;
    listener_yaw_ = yaw_radians;
    listener_pitch_ = pitch_radians;
    listener_roll_ = roll_radians;
    // FRotationMatrix Y axis, including camera bank. FListener +1c
    // (PS3 DWARF 0xfe0a62) is Up cross Front in UE world coordinates.
    const float sy = std::sin(yaw_radians), cy = std::cos(yaw_radians);
    const float sr = std::sin(roll_radians), cr = std::cos(roll_radians);
    const float sp = std::sin(pitch_radians), cp = std::cos(pitch_radians);
    listener_right_ = {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp};
    have_listener_ = true;
}

void AudioMixer::clear_listener() { have_listener_ = false; }

uint32_t AudioMixer::frames_for_dt(float dt, bool paused) {
    if (!(dt > 0.0f)) dt = 1.0f / 30.0f;
    double& accumulator = paused ? pause_sample_accum_ : sample_accum_;
    accumulator += double(dt) * double(rate_);
    const uint32_t frames = uint32_t(accumulator);
    accumulator -= double(frames);
    return std::min(frames, uint32_t(rate_) * 10);
}

void AudioMixer::tick(float dt, bool paused) { tick_frames(frames_for_dt(dt, paused), paused); }

void AudioMixer::tick_frames(uint32_t frames, bool paused) {
    using Clock = std::chrono::steady_clock;
    const bool measure = timing_ && !output_;
    const auto t0 = measure ? Clock::now() : Clock::time_point{};
    const double c0 = measure ? cpu_now_ms() : 0.0;
    in_tick_ = true;
    pending_.clear();
    if (!output_) {
        block_.assign(size_t(frames) * 2, 0);
        block_frames_ = frames;
        mix_l_.assign(frames, 0.0f);
        mix_r_.assign(frames, 0.0f);
        if (place_.level > 0.f) {
            if (!echo_) echo_ = std::make_unique<Echo>(rate_);
            to_echo_.assign(frames, 0.0f);
        }
    }
    float* const to_echo = !output_ && place_.level > 0.f ? to_echo_.data() : nullptr;
    done_.clear();
    if (channels_ && !paused) choose_channels();
    for (auto& kv : instances_) {
        if (paused && !kv.second.ui) continue;
        for (Voice& v : kv.second.voices) {
            if (v.finished) continue;
            if (output_) advance_voice(v, frames);
            else render_voice(v, mix_l_.data(), mix_r_.data(), to_echo, frames);
        }
    }
    for (auto& kv : instances_) {
        Instance& inst = kv.second;
        if (paused && !inst.ui) continue;
        bool any = false;
        for (Voice& v : inst.voices) {
            if (!v.finished) any = true;
            else v.stream.reset();  // the next turn of the loop can be seconds away
        }
        if (!any && !goes_on(inst)) {
            inst.finished = true;
            done_.push_back(kv.first);
        }
    }
    for (uint32_t id : done_) {
        auto it = instances_.find(id);
        if (it == instances_.end()) continue;
        Event e;
        e.kind = Event::Kind::Finish;
        e.instance = id;
        e.leaf = -1;
        if (events_) e.cue = it->second.cue;
        emit(e);
        ++stats_.instances_finished;
        for (Voice& v : it->second.voices) close_vorbis(v);
        instances_.erase(it);
    }
    if (output_) {
        Output::Frame frame{frame_counter_, frames, rate_, master_, listener_,
                            listener_yaw_, listener_pitch_, have_listener_, paused,
                            std::move(output_->commands), {}, stats_.voice_steals, listener_roll_, group_gains_, group_high_,
                            place_, dry_groups_};
        frame.finished.swap(done_);
        output_->submit(std::move(frame));
        // Level diagnostics print in the original order, before tick events.
        if (level_sink_) flush_output();
    } else {
        if (echo_) {
            echo_->set(place_);
            echo_->render(to_echo, mix_l_.data(), mix_r_.data(), frames);
        }
        for (size_t i = 0; i < frames; ++i) {
            float l = clampf(mix_l_[i] * master_, -1.0f, 1.0f);
            float r = clampf(mix_r_[i] * master_, -1.0f, 1.0f);
            block_[i * 2] = audio_float_to_s16(l);
            block_[i * 2 + 1] = audio_float_to_s16(r);
        }
        if (capture_) captured_.insert(captured_.end(), block_.begin(), block_.end());
    }
    stats_.frames += frames;
    in_tick_ = false;
    if (events_)
        for (const Event& e : pending_) events_(e);
    pending_.clear();
    int active = 0;
    for (auto& kv : instances_)
        for (const Voice& v : kv.second.voices)
            if (!v.finished) ++active;
    if (active > stats_.max_active) stats_.max_active = active;
    ++frame_counter_;
    if (measure) {
        const auto t1 = Clock::now();
        stats_.mix_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
        stats_.mix_cpu_ms += cpu_ms(c0);
    }
}

namespace {

// Reproduce repeated IEEE additions up to the sample boundary. Within a
// binade, successive rounded values have a constant integer spacing in the
// representation. On an exact half-ULP tie, the first same-binade addition
// lands on an even mantissa, so the subsequent spacing is also constant.
// Stop the jump before the next exponent or the limit, then round the next
// addition normally. Float fades and double source cursors use the same rule.
template <class Float, class Bits>
size_t advance_samples(Float& value, Float step, Float limit, size_t count) {
    static_assert(sizeof(Float) == sizeof(Bits) && std::numeric_limits<Float>::is_iec559);
    constexpr Bits mantissa = (Bits(1) << (std::numeric_limits<Float>::digits - 1)) - 1;
    auto bits = [](Float x) {
        Bits raw;
        std::memcpy(&raw, &x, sizeof(raw));
        return raw;
    };
    const Bits limit_bits = bits(limit);
    size_t used = 0;
    while (used < count) {
        const Bits previous = bits(value);
        value += step;
        ++used;
        if (value >= limit || used == count) break;
        const Bits current = bits(value);
        if (current == previous) return count;
        if ((previous ^ current) > mantissa) continue;
        const Bits next = bits(Float(value + step));
        if ((current ^ next) > mantissa) continue;
        const Bits stride = next - current;
        if (!stride) return count;
        const Bits last = std::min(current | mantissa, limit_bits - 1);
        const size_t skip = size_t(std::min<Bits>(Bits(count - used), (last - current) / stride));
        const Bits advanced = current + Bits(skip) * stride;
        std::memcpy(&value, &advanced, sizeof(value));
        used += skip;
    }
    return used;
}

}  // namespace

size_t AudioMixer::skip_delay(Voice& v, size_t frames) const {
    if (!(v.delay > 0.0)) return 0;
    const double seconds = double(frames) / double(rate_);
    const size_t skip = v.delay >= seconds ? frames : size_t(v.delay * double(rate_));
    v.delay = v.delay >= seconds ? v.delay - seconds : 0.0;
    // The sound fades, not its wave: also while the wave waits.
    if (v.fade_t < v.fade_time) {
        v.fade_t = std::min(v.fade_time, v.fade_t + float(double(skip) / double(rate_)));
        if (v.fade_t >= v.fade_time && v.fade_to <= 0.f) {
            v.finished = true;
            return frames;
        }
    }
    return skip;
}

void AudioMixer::advance_voice(Voice& v, size_t frames) {
    frames -= skip_delay(v, frames);
    if (!frames) return;
    if (!v.started) voice_event(v, Event::Kind::Start);

    // Fades advance before a sample is played. A terminal zero-gain sample
    // therefore consumes one envelope step and no source frame.
    bool faded_out = false;
    if (v.fade_time > 0.0f && v.fade_t < v.fade_time) {
        const size_t elapsed = advance_samples<float, uint32_t>(
            v.fade_t, float(1.0 / double(rate_)), v.fade_time, frames);
        faded_out = v.fade_t >= v.fade_time && v.fade_to <= 0.0f;
        if (faded_out) frames = elapsed - 1;
    }

    // Infinite leaves have no natural end. Finite leaves use the same cursor
    // limit, pitch, and loop wrapping as rendering. Codec health is a
    // playback concern; every game deadline comes from the cooked metadata.
    if (!v.loops_left) {
        // Infinite game-side voices normally need only a frame counter.
        // A timed track also needs its source position after each wrap.
        if (v.asset->track.count()) {
            v.cursor += frames * v.step;
            if (v.cursor >= v.loop_end && v.loop_end > v.loop_begin)
                v.cursor = v.loop_begin + std::fmod(v.cursor - v.loop_begin, v.loop_end - v.loop_begin);
        }
        v.frames_played += frames;
    } else {
        const uint32_t end = v.loop_end > v.loop_begin ? v.loop_end : v.frames;
        const uint32_t length = end > v.loop_begin ? end - v.loop_begin : v.frames;
        while (frames) {
            const size_t elapsed = advance_samples<double, uint64_t>(
                v.cursor, v.step, double(end), frames);
            v.frames_played += elapsed;
            frames -= elapsed;
            if (v.cursor < double(end)) break;
            if (--v.loops_left == 0) {
                v.finished = true;
                break;
            }
            v.cursor -= double(length);
            if (v.is_ima && v.cursor < double(v.loop_begin)) v.cursor = double(v.loop_begin);
        }
    }
    if (v.finished || faded_out) {
        v.finished = true;
        voice_event(v, Event::Kind::Finish);
    }
}


// ---------------------------------------------------------------------------
// World-facing runtime
// ---------------------------------------------------------------------------
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool class_has(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    for (const Class* c = o->cls; c; c = c->super_class())
        if (same_name(names().str(c->name), name)) return true;
    return false;
}

std::string object_path(const Object* o) {
    if (!o) return std::string();
    std::string path = o->path();
    if (o->package) {
        const std::string pkg = o->package->name();
        if (path.rfind(pkg + ".", 0) == 0) path = path.substr(pkg.size() + 1);
    }
    return path;
}

std::string object_label(const Object* o) {
    if (!o) return std::string("None");
    std::string pkg = o->package ? o->package->name() : std::string();
    std::string path = object_path(o);
    return pkg.empty() ? path : pkg + "." + path;
}

bool read_file(const std::string& path, std::vector<uint8_t>* out) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long size = std::ftell(f);
    if (size < 0) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out->resize(size_t(size));
    const size_t got = size ? std::fread(out->data(), 1, size_t(size), f) : 0;
    std::fclose(f);
    if (got != size_t(size)) {
        out->clear();
        return false;
    }
    return true;
}

bool read_text(const std::string& path, std::string* out) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) return false;
    out->clear();
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> out;
    size_t at = 0;
    for (;;) {
        const size_t tab = line.find('\t', at);
        out.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
        if (tab == std::string::npos) break;
        at = tab + 1;
    }
    return out;
}

bool parse_u32(const std::string& s, uint32_t* v) {
    if (s.empty()) return false;
    char* end = nullptr;
    const unsigned long x = std::strtoul(s.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    *v = uint32_t(x);
    return true;
}
bool parse_i32(const std::string& s, int32_t* v) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long x = std::strtol(s.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    *v = int32_t(x);
    return true;
}
bool parse_f32(const std::string& s, float* v) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double x = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0') return false;
    *v = float(x);
    return true;
}

}  // namespace

AudioRuntime::AudioRuntime(Linker& lk, World& world, Vm& vm) : lk_(lk), world_(world), vm_(vm) {}

AudioRuntime::~AudioRuntime() = default;

// Keep the one-time output setup out of the Cortex-A9 hot code.
[[gnu::cold]]
bool AudioRuntime::initialize(const AudioRuntimeOptions& options, std::string* error) {
    // ME streams instances only. If neither polled action class was linked,
    // no level can introduce one. Avoid rebuilding an empty table by walking
    // every object's class path at bank swaps and after each streaming change.
    needs_kismet_poll_ = lk_.profile() != GameProfile::MirrorsEdge ||
                         lk_.find_class("Engine.SeqAct_PlayMusicTrack") ||
                         lk_.find_class("Engine.SeqAct_SetSoundMode");
    if (options.listener_override) set_listener(options.listener_position, 0, 0);
    if (options.level_trace) mixer_.set_level_sink([this](const std::string& line) { trace_line(line); });
    options_ = options;
    trace_ = options.trace;
    mix_ = options.mix;
    mixer_.set_contacts(options.contacts, options.underruns);
    mixer_.set_heard(options.heard);
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        const auto* cls = lk_.find_class("Engine.AudioDevice");
        groups_.load(cls ? cls->cdo : nullptr);
        mixer_.group_gains_ = groups_.volume;
        mixer_.group_high_ = groups_.high;
        mix_groups_.load(cls ? cls->cdo : nullptr);
    }
    mixer_.set_timing(options.timing);
    mixer_.set_output_rate(48000);
    mixer_.set_max_voices(options.max_voices);
    // MaxChannels of the PC counts waves at each update. Until then more may start.
    own_sounds_ = lk_.profile() == GameProfile::MirrorsEdge && own_sounds;
    if (own_sounds_) {
        mixer_.set_channels(options.max_voices);
        mixer_.set_max_voices(options.max_voices * 4);
    }
    mixer_.set_seed(options.seed);
    mixer_.set_event_sink([this](const AudioMixer::Event& e) { on_audio_event(e); });
    if (options.asset_dir.empty()) {
        error_ = "no audio asset directory";
        if (error) *error = error_;
        return false;
    }
    // Optional on both VAP1 and loose installations. Never open it on a worker.
    if (options.captions.empty() || !mixer_.load_captions(options.captions))
        mixer_.load_captions(options.asset_dir + "/audio.vst");
    int parsed = 0;
    mixer_.bank_ = AudioBank::open(options.asset_dir + "/audio.vap", error_);
    if (mixer_.bank_) {
        ++stats_.bank_opens;
        if (std::string why; !options.menus.empty() && options.menus != options.asset_dir) {
            if (auto menus = AudioBank::open(options.menus + "/audio.vap", why)) mixer_.bank_->follow(std::move(menus));
            else if (!why.empty()) world_.note_once("audio: menus: " + why);
        }
        parsed = int(mixer_.bank_->size());
        mixer_.stats_.assets_resident = parsed;
    } else if (!error_.empty()) {
        if (error) *error = error_;
        return false;
    } else {
        std::string text;
        if (!read_text(options.asset_dir + "/audio-manifest.txt", &text)) {
            error_ = "cannot read " + options.asset_dir + "/audio-manifest.txt";
            if (error) *error = error_;
            return false;
        }
        size_t at = 0;
        while (at <= text.size()) {
            const size_t nl = text.find('\n', at);
            std::string line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
            at = nl == std::string::npos ? text.size() + 1 : nl + 1;
            line = trim_cr(line);
            if (line.empty() || line[0] == '#') continue;
            const std::vector<std::string> f = split_tabs(line);
            if (f.size() < 14 || f[0] != "wave") continue;
            AudioAsset a;
            a.package = f[1];
            a.object = f[2];
            a.codec = f[3];
            int32_t rate = 0, channels = 0;
            parse_i32(f[4], &rate);
            parse_i32(f[5], &channels);
            parse_u32(f[6], &a.frames);
            parse_u32(f[7], &a.bytes);
            a.file = options.asset_dir + "/" + f[8];
            a.category = f[9];
            parse_u32(f[10], &a.loop_begin);
            parse_u32(f[11], &a.loop_length);
            parse_f32(f[12], &a.volume);
            parse_f32(f[13], &a.pitch);
            a.sample_rate = rate;
            a.channels = channels;
            if ((a.codec != "ima" && a.codec != "vorbis") ||
                a.sample_rate <= 0 || a.channels <= 0 || !a.frames) continue;
            mixer_.add_asset(a);
            assets_[a.key()] = a;
            ++parsed;
        }
    }
    stats_.assets = parsed;
    stats_.encoded_bytes = mixer_.stats().encoded_bytes;
    stats_.assets_resident = stats_.assets;
    ready_ = parsed > 0;
    if (!options.test_cue.empty()) set_test_cue(options.test_cue, options.test_frame);
    test_request_ = options.test_request;
    if (test_request_) test_frame_ = options.test_frame;
    if (ready_ && !mixer_.configure_output(options.threaded, std::move(sink_)))
        world_.note_once("audio: mixer thread could not start; using inline output");
    // Before the first submission, provision the full 100 ms output block
    // including the bridge's catch-up frames (audio_reserve_frames). A dry
    // Echo stays at rest until the first wet block.
    if (ready_ && lk_.profile() == GameProfile::MirrorsEdge) {
        auto& renderer = mixer_.output_->renderer;
        constexpr size_t frames = 4800;
        renderer.block_.reserve(2 * frames);
        renderer.mix_l_.reserve(frames);
        renderer.mix_r_.reserve(frames);
        renderer.to_echo_.reserve(frames);
        renderer.echo_ = std::make_unique<Echo>(mixer_.rate_);
    }
    // The level trace needs every sample of a wave when it is requested.
    if (ready_ && options.threaded && mixer_.bank_ && !sound_inline && !options.level_trace &&
        !mixer_.start_feed(options.wait_for_sound))
        world_.note_once("audio: no read thread; the game reads late sounds");
    if (options.capture) set_capture(true);
    if (!ready_) {
        error_ = "audio-manifest.txt has no wave rows";
        if (error) *error = error_;
    }
    return ready_;
}

void AudioRuntime::Binding::keep_nodes(AudioPlan& plan, const Vec3* at) {
    if (at) location = *at;
    leaves = int(plan.leaves.size());
    for (int i = 0; i < leaves; ++i) {
        auto& leaf = plan.leaves[size_t(i)];
        // A sound without a place in the world cannot be beside anything.
        if (!at || (!leaf.spatial && !leaf.attenuate)) leaf.nodes.place.reset();
        placed |= leaf.nodes.place.has_value();
        if (!leaf.velocity.empty() || !leaf.nodes.empty())
            speed_paths.push_back({i, std::move(leaf.velocity), std::move(leaf.nodes)});
    }
}

AudioRuntime::CueEntry* AudioRuntime::cue_entry(Object* cue) {
    if (!cue) return nullptr;
    auto it = cues_.find(cue);
    if (it != cues_.end()) return &it->second;
    CueEntry entry;
    auto imported = [this](AudioNodeInfo& n) {
        const auto* asset = lookup_asset(n.wave_package, n.wave_object);
        if (!asset || !std::isfinite(asset->volume) || !std::isfinite(asset->pitch) ||
            asset->volume < 0 || asset->pitch <= 0) return false;
        n.wave_volume = asset->volume;
        n.wave_pitch = asset->pitch;
        n.wave_duration = float(asset_seconds(*asset));
        n.wave_looping = asset->loop_length != 0;
        return true;
    };
    if (audio_capture_cue(cue, &entry.info, imported)) {
        if (entry.info.pc_audio) {
            entry.info.group_index = groups_.index(world_.get_name(cue, "SoundGroup"));
            // Unknown groups fall back to the first row (Master), 0xb6b6e6.
            if (!entry.info.group_index) entry.info.group_index = groups_.index(names().make("Master"));
            entry.info.group_max_distance = groups_.max_distance[entry.info.group_index];
            // The names of a node join the numbers it was saved with (012292C0, 0122B523).
            for (auto& node : entry.info.nodes) mix_groups_.add(node.mix_names, node.mix_groups);
        }
        entry.captured = true;
        ++stats_.cues;
        stats_.cue_nodes += int(entry.info.nodes.size());
    }
    auto res = cues_.emplace(cue, std::move(entry));
    return &res.first->second;
}

const AudioAsset* AudioRuntime::lookup_asset(const std::string& package,
                                             const std::string& object) const {
    return asset_by_key(package + "|" + object);
}

const AudioAsset* AudioRuntime::asset_by_key(const std::string& key) const {
    auto it = assets_.find(key);
    if (it != assets_.end()) return &it->second;
    AudioAsset asset;
    if (!mixer_.bank_ || !mixer_.bank_->find(key, &asset)) return nullptr;
    return &assets_.emplace(key, std::move(asset)).first->second;
}

std::string AudioRuntime::cue_label(Object* cue) const {
    if (!cue) return "None";
    return object_label(cue);
}

std::string AudioRuntime::wave_name(const std::string& asset_key) const {
    const size_t bar = asset_key.find('|');
    if (bar == std::string::npos) return asset_key;
    return asset_key.substr(bar + 1);
}

void AudioRuntime::log_summary(const std::function<void(const char*)>& log) const {
    for (const std::string& entry : trace_lines_) log(entry.c_str());
    char line[256];
    const AudioRuntimeStats& s = stats_;
    std::snprintf(line, sizeof line,
                  "audio cues %d nodes %d assets %d; requests %d ambient %d finishes %d stops %d "
                  "native %d errors %d",
                  s.cues, s.cue_nodes, s.assets, s.requests, s.ambient_started, s.finishes, s.stops,
                  s.native_calls, s.errors);
    log(line);
    std::snprintf(line, sizeof line,
                  "audio mix: %llu frames in %.2f ms (%.3f ms per tick), encoded resident %llu B, "
                  "vorbis streams %d",
                  static_cast<unsigned long long>(s.frames), s.mix_ms,
                  s.frames ? s.mix_ms / (double(s.frames) / 1600.0) : 0.0,
                  static_cast<unsigned long long>(s.encoded_bytes), s.vorbis_streams);
    log(line);
    std::snprintf(line, sizeof line,
                  "audio vorbis: refills %llu source frames %llu inline %llu, decode %.2f ms "
                  "cpu, voice render %.2f ms cpu",
                  static_cast<unsigned long long>(s.vorbis_refills),
                  static_cast<unsigned long long>(s.vorbis_frames),
                  static_cast<unsigned long long>(s.vorbis_inline), s.vorbis_decode_ms,
                  s.vorbis_render_ms);
    log(line);
    // The mix is rendered inside the tick (run_scenario calls audio_tick
    // between world.tick and the frame timer), so this split is the tick's
    // audio share: silent voice-frames are the ones a zero-gain voice skips.
    std::snprintf(line, sizeof line,
                  "audio mix voices: %llu output frames, %llu of them a silent voice's "
                  "(%llu voice-frames, %.1f%% mixed); ima blocks %llu",
                  static_cast<unsigned long long>(s.frames),
                  static_cast<unsigned long long>(s.silent_frames),
                  static_cast<unsigned long long>(s.voice_frames),
                  s.voice_frames ? 100.0 * double(s.voice_frames - s.silent_frames) /
                                       double(s.voice_frames) : 0.0,
                  static_cast<unsigned long long>(s.ima_blocks));
    log(line);
}

void AudioRuntime::trace_line(const std::string& line) {
    if (trace_) trace_lines_.push_back(line);
}

void AudioRuntime::on_audio_event(const AudioMixer::Event& e) {
    if (voice_observer_) voice_observer_(e);
    if (e.kind == AudioMixer::Event::Kind::Start) {
        char buf[512];
        std::snprintf(buf, sizeof buf, "audio f%d start cue=%s wave=%s volume=%d spatial=%d",
                      frame_, e.cue.c_str(), wave_name(e.wave).c_str(),
                      int(std::lround(double(e.volume) * 1000.0)), e.spatial ? 1 : 0);
        trace_line(buf);
        (void)e.leaf;
        (void)e.duration;
        return;
    }
    if (e.kind == AudioMixer::Event::Kind::Finish && e.leaf >= 0) {
        char buf[512];
        std::snprintf(buf, sizeof buf, "audio f%d end cue=%s wave=%s", frame_, e.cue.c_str(),
                      wave_name(e.wave).c_str());
        trace_line(buf);
        if (e.dropped) lose_channel(e.instance, e.leaf);
        else if (const auto it = bindings_.find(e.instance); it != bindings_.end())
            for (auto& round : it->second.rounds)
                if (round.left > 0 && std::find(round.leaves.begin(), round.leaves.end(), e.leaf) != round.leaves.end() && !--round.left)
                    due_rounds_.push_back(e.instance);
        return;
    }
    if (e.kind == AudioMixer::Event::Kind::Finish) {
        // UI output can end in a paused frame, but its script callback
        // must wait for the next gameplay tick.
        if (paused_ && bindings_.count(e.instance))
            deferred_finishes_.push_back(e.instance);
        else
            finish_binding(e.instance);
        char buf[512];
        std::snprintf(buf, sizeof buf, "audio f%d finished cue=%s", frame_, e.cue.c_str());
        trace_line(buf);
        return;
    }
    if (e.kind == AudioMixer::Event::Kind::Stop) {
        stop_binding(e.instance, true);
        if (caption_observer_) caption_observer_(mixer_, world_.kismet());
        char buf[512];
        std::snprintf(buf, sizeof buf, "audio f%d stop cue=%s", frame_, e.cue.c_str());
        trace_line(buf);
    }
}

// VehiclePack_02 and _03 are sibling cues in one cooked group. Treat
// overlapping placements of a group as alternative sources for each pulse.
static bool same_ambient_group(Object* a, Object* b) {
    return a && b && (a == b || (a->outer && a->outer == b->outer && a->outer->outer));
}

// A wave has ended for want of a channel. Its loop is over, and so is the whole sound when nothing else of it plays or waits.
void AudioRuntime::lose_channel(uint32_t instance, int leaf) {
    const auto it = bindings_.find(instance);
    if (it == bindings_.end()) return;
    auto& b = it->second;
    b.dropped = true;
    auto* state = b.ambient && b.component ? &components_.at(b.component) : nullptr;
    for (auto& round : b.rounds) {
        if (round.left < 0 || std::find(round.leaves.begin(), round.leaves.end(), leaf) == round.leaves.end()) continue;
        round.left = -1;
        if (state) state->lost_loops.push_back(round.loop.node);
    }
    if (!b.rounds.empty() && std::all_of(b.rounds.begin(), b.rounds.end(), [](const auto& round) { return round.left < 0; }))
        mixer_.end_rounds(instance);
    if (!b.ambient || b.component) return;
    for (auto& ranged : ranged_ambients_)
        for (auto& cycle : ranged.state->cycles) {
            if (cycle.instance != instance) continue;
            cycle.instance = 0;
            cycle.wait = std::numeric_limits<double>::infinity();
            ranged.state->lost_loops.push_back(cycle.node);
        }
}

// Nothing starts this placed sound again, near or far.
void AudioRuntime::forget_placed(Object* component) {
    ranged_ambients_.erase(std::remove_if(ranged_ambients_.begin(), ranged_ambients_.end(),
        [&](const auto& ranged) { return ranged.component == component; }), ranged_ambients_.end());
}

void AudioRuntime::finish_binding(uint32_t instance) {
    auto it = bindings_.find(instance);
    if (it == bindings_.end()) return;
    Binding b = it->second;
    bindings_.erase(it);
    end_voice(b.cue, b.component, instance);
    if (b.dropped && b.ambient && b.component && components_.at(b.component).cycles.empty()) forget_placed(b.component);
    if (b.ambient && !b.component && !own_sounds_) {
        // Rearm from the end of the sample, including the other placements.
        // Otherwise another nearby actor can immediately repeat the sound.
        for (auto& ranged : ranged_ambients_) {
            auto& state = *ranged.state;
            if (state.cycles.empty() || !same_ambient_group(state.cue, b.cue)) continue;
            const auto& nodes = cues_.at(state.cue).info.nodes;
            for (auto& cycle : state.cycles) {
                if (cycle.instance && cycle.instance != instance) continue;
                const auto& node = nodes[cycle.node];
                cycle.instance = 0;
                cycle.wait = std::max(0.f, rng_.range(node.delay_min, node.delay_max));
            }
        }
    }
    if (b.component) {
        components_[b.component].instance = 0;
        world_.set_bool(b.component, "bIsPlaying", false);
        world_.event(b.component, "OnAudioFinished");
        if (b.owner) world_.set_bool(b.owner, "bIsPlaying", false);
        char buf[512];
        std::snprintf(buf, sizeof buf, "audio f%d callback cue=%s output=OnAudioFinished", frame_,
                      b.cue_label.c_str());
        trace_line(buf);
    } else if (b.owner) {
        world_.set_bool(b.owner, "bIsPlaying", false);
    }
    if (b.op) {
        if (Kismet* k = world_.kismet()) k->activate_named_output_link(b.op, "Finished");
        char buf[512];
        std::snprintf(buf, sizeof buf, "audio f%d callback cue=%s output=Finished", frame_,
                      b.cue_label.c_str());
        trace_line(buf);
    }
    ++stats_.finishes;
}

void AudioRuntime::stop_binding(uint32_t instance, bool stopped) {
    auto it = bindings_.find(instance);
    if (it == bindings_.end()) return;
    Binding b = it->second;
    bindings_.erase(it);
    // A placed sound out of reach goes on in silence on the PC, and counts.
    if (!b.ambient) end_voice(b.cue, b.component, instance);
    if (b.component) {
        components_[b.component].instance = 0;
        world_.set_bool(b.component, "bIsPlaying", false);
        if (b.owner) world_.set_bool(b.owner, "bIsPlaying", false);
    } else if (b.owner) {
        world_.set_bool(b.owner, "bIsPlaying", false);
    }
    if (stopped && b.op) {
        if (Kismet* k = world_.kismet()) k->activate_named_output_link(b.op, "Stopped");
    }
    ++stats_.stops;
}

namespace {
void retire_warm_plans(std::vector<std::shared_ptr<AudioPrefetch>>& plans) {
    plans.erase(std::remove_if(plans.begin(), plans.end(), [](const auto& plan) {
        return plan->finished() && !plan->reserved();
    }), plans.end());
}
}  // namespace

// The same wave, with only its first chunk resident until it plays.
AudioAsset AudioRuntime::planned(const AudioAsset& asset) const {
    AudioAsset out = asset;
    out.head = mixer_.feed_ ? AudioStream::head_bytes(asset) : 0;
    return out;
}

bool AudioRuntime::load_encoded(const AudioAsset& asset, Use use) {
    if (asset.codec != "ima") return true;
    if (loaded_assets_.count(asset.key())) return true;
    std::vector<uint8_t> bytes;
    const auto reads = options_.startup_reads.lock();
    if (mixer_.bank_) {
        auto& warm = mixer_.warm_;
        const auto key = asset.key();
        const auto want = planned(asset);
        const bool hit = std::any_of(warm.begin(), warm.end(), [&](const auto& plan) {
            return plan->take(key, want.resident(), bytes);
        });
        retire_warm_plans(warm);
        if (mixer_.feed_) {
            // The game only asks. The mixer plays when the data is there.
            bool ready = false;
            auto wave = mixer_.feed_->take(want, ready, hit ? &bytes : nullptr, use == Use::Sound);
            if (!ready && use != Use::NextTurn) {
                ++stats_.bank_fallback_reads;
                cold_reads_.push_back(key);
            }
            const size_t rest = use == Use::Sound && want.head && !AudioStream::streams(want) ? want.bytes - want.head : 0;
            mixer_.add_asset(want, std::move(wave), want.resident() + rest);
            loaded_assets_.insert(key);
            stats_.encoded_bytes = mixer_.stats().encoded_bytes;
            stats_.assets_resident = stats_.assets;
            return true;
        }
        if (!hit && asset.bytes > AudioFeed::kMaxBytes) {
            // Without the read thread it would sit whole in memory, more than all the sounds may have: silent instead.
            world_.note_once("audio: no read thread for a wave over 16 MiB, it stays silent: " + key);
            ++stats_.errors;
            return false;
        }
        if (!hit) {
            ++stats_.bank_fallback_reads;
            ++stats_.game_thread_reads;
            cold_reads_.push_back(key);
            if (!mixer_.bank_->read(asset, bytes)) {
                ++stats_.errors;
                return false;
            }
        }
    } else if (!reads || !reads->take(asset.file, asset.bytes, bytes)) {
        cold_reads_.push_back(asset.key());
        if (!read_file(asset.file, &bytes)) {
            ++stats_.errors;
            return false;
        }
    }
#ifndef __vita__
    // Trace actual requests, including leaves stopped before their first mix.
    // Keep these separate from the sample-accurate playback event stream.
    if (trace_ && world_.frame() <= 2)
        trace_line("ima startup f" + std::to_string(world_.frame()) + " " +
                   (mixer_.bank_ ? asset.key() : asset.file.substr(options_.asset_dir.size() + 1)));
#endif
    if (options_.level_trace) {
        std::vector<int16_t> pcm;
        if (ima_decode(bytes.data(), bytes.size(), asset.channels, asset.frames, &pcm)) {
            for (int c = 0; c < asset.channels; ++c) {
                double sum = 0, peak = 0;
                for (size_t i = c; i < pcm.size(); i += asset.channels) {
                    sum += double(pcm[i])*pcm[i]; peak = std::max(peak, std::fabs(double(pcm[i])));
                }
                char line[1024];
                std::snprintf(line, sizeof line, "level asset name=%s channel=%d frames=%u rms=%.9g peak=%.9g",
                    asset.key().c_str(), c, asset.frames, std::sqrt(sum/asset.frames), peak);
                trace_line(line);
            }
        }
    }
    mixer_.add_asset(asset, std::move(bytes));
    loaded_assets_.insert(asset.key());
    stats_.encoded_bytes = mixer_.stats().encoded_bytes;
    stats_.assets_resident = stats_.assets;
    return true;
}

static AudioSubtitlePolicy subtitle_policy(Object* component, Object* origin, float default_priority = 1.f) {
    const float priority = obj_float(component, "SubtitlePriority", obj_float(origin, "SubtitlePriority", default_priority));
    return {priority, !std::isfinite(priority) || priority <= 0 ||
            obj_bool(component, "bSuppressSubtitles", false) || obj_bool(origin, "bSuppressSubtitles", false)};
}

// The row of the group replaces both bits of the component (0x00b6fc54, 0x00b6fc66).
void AudioRuntime::channel_rules(AudioPlan& plan, Object* component, uint8_t group) const {
    plan.always = group ? groups_.always >> group & 1 : obj_bool(component, "bAlwaysPlay", false);
    plan.endless = group ? groups_.endless >> group & 1 : obj_bool(component, "bUberAlwaysPlay", false);
    plan.remains = obj_bool(component, "bShouldRemainActiveIfDropped", false);
}

uint32_t AudioRuntime::start_cue(Object* cue, Object* owner, Object* component, Object* op,
                                 const Vec3* location, float volume, float pitch, bool spatial,
                                 bool ambient, const char* label, Object* origin, bool ui, float default_priority) {
    if (!ready_ || !cue || !mix_ ) return 0;
    CueEntry* entry = cue_entry(cue);
    if (!entry || !entry->captured) return 0;
    if (options_.level_trace) {
        char line[2048];
        const Vec3 cp = component ? world_.get_vec(component, "Location") : Vec3{0,0,0};
        const Vec3 source = location ? *location : Vec3{0,0,0};
        std::snprintf(line, sizeof line,
            "level placement cue=%s owner=%s component=%s source=%.9g,%.9g,%.9g "
            "component_location=%.9g,%.9g,%.9g use_owner=%d allow_spatial=%d origin=%s source_object=%s source_level=%s op=%s instigator=%s",
            cue_label(cue).c_str(), owner ? object_label(owner).c_str() : "none",
            component ? object_label(component).c_str() : "none", double(source.x),double(source.y),double(source.z),
            double(cp.x),double(cp.y),double(cp.z), int(obj_bool(component,"bUseOwnerLocation",true)),
            int(obj_bool(component,"bAllowSpatialization",true)), label,
            owner ? object_label(owner).c_str() : "None",
            owner && owner->outer ? object_label(owner->outer).c_str() : "None",
            origin ? object_label(origin).c_str() : (op ? object_label(op).c_str() : "None"),
            origin && obj_object(origin,"Instigator") ? object_label(obj_object(origin,"Instigator")).c_str() : "None");
        trace_line(line);
        std::snprintf(line, sizeof line, "level cue name=%s volume=%.9g pitch=%.9g instance=%.9g sound_class=%s class=%.9g",
            cue_label(cue).c_str(), double(entry->info.volume_multiplier), double(entry->info.pitch_multiplier),
            double(volume), entry->info.sound_class.c_str(), double(mixer_.sound_class_volume(entry->info.sound_class)));
        trace_line(line);
        for (const auto& n : entry->info.nodes) {
            std::snprintf(line, sizeof line,
                "level node name=%s type=%s volume_min=%.9g volume_max=%.9g wave_volume=%.9g "
                "attenuate=%d spatial=%d radius_min=%.9g radius_max=%.9g db_at_max=%.9g model=%d algorithm=%d",
                n.path.c_str(), n.cls.c_str(), double(n.volume_min), double(n.volume_max), double(n.wave_volume),
                int(n.attenuate), int(n.spatialize), double(n.radius_min), double(n.radius_max), double(n.db_attenuation_at_max),
                n.distance_model, n.distance_algorithm);
            trace_line(line);
            for (size_t i = 0; i < n.input_volume.size(); ++i)
                trace_line("level mixer name=" + n.path + " input=" + std::to_string(i) + " factor=" + std::to_string(n.input_volume[i]));
        }
    }
    AudioPlan plan;
    std::string why;
    AudioAssetLookup lookup = [this](const std::string& pkg, const std::string& obj) {
        return lookup_asset(pkg, obj);
    };
    SoundStart start;
    if (entry->info.pc_audio && location) {
        if (have_listener_) start.distance = float(sound_distance(*location, {listener_.x, listener_.y, listener_.z}));
        const auto& nodes = entry->info.nodes;
        if (std::any_of(nodes.begin(), nodes.end(), [](const auto& n) { return n.cls == "TdSoundNodeInsideOutside"; }))
            if (auto* zone = zone_at(*location)) start.side = world_.get_byte(zone, "vType");
    }
    audio_plan_build(entry->info, lookup, &rng_, &entry->random_used, &plan, &why, start);
    channel_rules(plan, component, entry->info.group_index);
    for (const auto& duck : plan.ducks) mix_groups_.duck(duck);
    if (plan.leaves.empty()) {
        if (!why.empty()) {
            char buf[512];
            std::snprintf(buf, sizeof buf, "audio f%d empty cue=%s (%s)", frame_, cue_label(cue).c_str(),
                          why.c_str());
            trace_line(buf);
        }
        return 0;
    }
    // Match the component gate in sub_824A8A38, not the node's bSpatialize:
    // a 2D/no-target request and an explicitly suppressed component bypass
    // distance evaluation; a non-panned but located node still attenuates.
    // The Edge intro targets the player pawn. Its stereo score must retain
    // the authored balance as the cutscene camera moves past the pawn.
    const bool score = lk_.profile() == GameProfile::MirrorsEdge && entry->info.sound_class == "Music";
    const bool allow_spatialization = !score && location &&
                                      (!component || obj_bool(component, "bAllowSpatialization", true));
    audio_plan_allow_spatialization(&plan, allow_spatialization);
#ifdef AMR_TEST_SWITCHES
    if (test_switch::silent_voices && entry->info.category == "dialogue")
        for (auto& leaf : plan.leaves) leaf.volume = 0.f;
#endif
    if (options_.level_trace)
        trace_line(std::string("level policy cue=") + cue_label(cue) + " allow_spatial=" +
            (allow_spatialization ? "1" : "0") + " source_rule=" +
            (!location ? "listener-relative" : (allow_spatialization ? "located" : "component-2d")));
    // SP00 auto-plays 81 emitters before the first mix. A silent emitter
    // must not evict a nearby voice or load its IMA data from the card.
    if (ambient && component && lk_.profile() == GameProfile::MirrorsEdge) {
        auto& state = components_.at(component);
        float radius = 0.f;
        for (const auto& leaf : plan.leaves) {
            if (!leaf.attenuate || !std::isfinite(leaf.radius_max)) { radius = 0.f; break; }
            float reach = leaf.radius_max;
            for (const auto& node : leaf.outer) if (node.attenuate) reach = std::min(reach, node.radius_max);
            radius = std::max(radius, reach);
        }
        state.ambient_radius_sq = radius * radius;
        if (radius > 0.f) {
            const auto dx = location->x - listener_.x, dy = location->y - listener_.y, dz = location->z - listener_.z;
            if (!have_listener_ || dx*dx + dy*dy + dz*dz >= state.ambient_radius_sq) {
                state.ambient_pending = true;
                return 0;
            }
        }
        // VehiclePack uses Looping -> Delay -> Modulator -> Random. Reserve
        // no mixer slot during the delay. WindHard also has continuous mixer
        // siblings, which must keep playing while the delayed branch sleeps.
        plan.leaves.erase(std::remove_if(plan.leaves.begin(), plan.leaves.end(),
            [&](const AudioLeaf& leaf) {
                const int loop = leaf.ambient_cycle < 0 ? leaf.round : leaf.ambient_cycle;
                if (std::count(state.lost_loops.begin(), state.lost_loops.end(), loop)) return true;
                if (leaf.ambient_cycle < 0) return false;
                if (std::none_of(state.cycles.begin(), state.cycles.end(),
                    [&](const AmbientCycle& c) { return c.node == leaf.ambient_cycle; }))
                    state.cycles.push_back({leaf.ambient_cycle, leaf.delay});
                return true;
            }), plan.leaves.end());
        if (plan.leaves.empty()) return 0;
        plan.rounds.erase(std::remove_if(plan.rounds.begin(), plan.rounds.end(), [&](const auto& round) {
            return std::none_of(plan.leaves.begin(), plan.leaves.end(), [&](const auto& leaf) { return leaf.round == round.node; });
        }), plan.rounds.end());
    }
    for (const AudioLeaf& leaf : plan.leaves) {
        const auto* asset = asset_by_key(leaf.asset_key);
        if (asset && !load_encoded(*asset, leaf.round >= 0 ? Use::Turn : Use::Sound)) {
            char buf[512];
            std::snprintf(buf, sizeof buf, "audio f%d missing file cue=%s", frame_,
                          cue_label(cue).c_str());
            trace_line(buf);
            return 0;
        }
    }
    plan.marker = marker_;
    ui |= (groups_.ui >> entry->info.group_index & 1) != 0;
    const uint32_t id = mixer_.play(plan, cue_label(cue), entry->info.sound_class, location, volume,
                                    pitch, ui || (component && world_.get_bool(component, "bIsUISound")),
                                    ambient, subtitle_policy(component, origin, default_priority));
    if (id == 0) return 0;
    Binding b;
    b.instance = id;
    b.cue = cue;
    b.component = component;
    b.op = op;
    b.owner = owner;
    b.cue_label = cue_label(cue);
    b.sound_class = entry->info.sound_class;
    b.spatial = spatial;
    b.ambient = ambient;
    b.max_audible_distance = entry->info.max_audible_distance;
    b.start = start;
    b.spatial_allowed = allow_spatialization;
    b.has_place = location != nullptr;
    b.cycles_apart = ambient && component && lk_.profile() == GameProfile::MirrorsEdge;
    for (const auto& loop : plan.rounds) {
        Binding::Round round;
        round.loop = loop;
        for (size_t i = 0; i < plan.leaves.size(); ++i)
            if (plan.leaves[i].round == loop.node) round.leaves.push_back(int(i));
        round.left = int(round.leaves.size());
        if (!round.left) continue;
        draw_round(*entry, b, round);
        b.rounds.push_back(std::move(round));
    }
    b.keep_nodes(plan, location);
    if (options_.heard && entry->info.category == "dialogue") {
        // Speech in a level that leaves is never heard: keep the last ones only.
        if (speech_.size() == AudioHeardRing::capacity) speech_.erase(speech_.begin());
        auto* speaker = owner ? owner : component ? component->outer : nullptr;
        speech_[id] = {b.cue_label, speaker ? speaker->path() : "-"};
    }
    bindings_[id] = std::move(b);
    if (component) {
        ComponentState& c = components_[component];
        c.instance = id;
        c.cue = cue;
        c.owner = owner;
        if (location) {
            c.location = *location;
            c.use_location = true;
        }
    }
    if (owner) world_.set_bool(owner, "bIsPlaying", true);
    ++stats_.requests;
    (void)label;
    // A placed sound counts from the start of its level, heard or not.
    if (!ambient && !count_voice(*entry, voice_key(component, id))) return 0;
    return id;
}

// A component is one sound, however often it plays.
uint64_t AudioRuntime::voice_key(const Object* component, uint32_t instance) {
    return component ? uint64_t(reinterpret_cast<uintptr_t>(component)) : uint64_t(1) << 63 | instance;
}

// False when the limit of the cue stops the sound that starts here.
bool AudioRuntime::count_voice(CueEntry& entry, uint64_t key) {
    if (lk_.profile() != GameProfile::MirrorsEdge) return true;
    const auto& info = entry.info;
    const auto over = entry.voices.play(key, float(real_time_), info.max_concurrent, info.time_to_live, info.never_above);
    if (!over) return true;
    entry.voices.end(over);
    ++stats_.limited;
    trace_line("audio f" + std::to_string(frame_) + " limit of cue=" + info.package + "." + info.path +
               " playing=" + std::to_string(entry.voices.playing() + 1) + (over == key ? " new" : " first"));
    if (over >> 63) {
        const auto id = uint32_t(over);
        if (auto it = bindings_.find(id); it != bindings_.end()) it->second.op = nullptr;
        mixer_.stop(id);
        stop_binding(id, false);
    } else {
        auto* component = reinterpret_cast<Object*>(uintptr_t(over));
        component_stop(component);
        forget_placed(component);
    }
    return over != key;
}

void AudioRuntime::end_voice(Object* cue, Object* component, uint32_t instance) {
    if (auto it = cues_.find(cue); it != cues_.end()) it->second.voices.end(voice_key(component, instance));
}

void AudioRuntime::scan_ambients() {
    // Streaming can replace a set of actors without changing its size.
    // Use the world's ordered slots, avoiding name walks on non-audio actors.
    const auto revision = world_.actor_list_revision();
    if (scanned_ambients_ && revision == ambient_actor_revision_) return;
    scanned_ambients_ = true;
    ambient_actor_revision_ = revision;
    auto* ambient = lk_.find_class("Engine.AmbientSound");
    size_t cursor = 0;
    while (cursor < world_.actors().size()) {
        auto* actor = world_.next_actor_of_class(ambient, &cursor);
        if (!actor || !actor->props || (!ambient && !class_has(actor, "AmbientSound"))) continue;
        Object* comp = obj_object(actor, "AudioComponent");
        if (!comp) continue;
        auto known = components_.find(comp);
        if (known != components_.end() && known->second.instance != 0) continue;
        const bool auto_play = obj_bool(actor, "bAutoPlay", obj_bool(comp, "bAutoPlay", false));
        if (!auto_play) continue;
        Object* cue = obj_object(comp, "SoundCue");
        if (!cue) continue;
        ComponentState& state = components_[comp];
        if (state.ambient_checked) continue;
        state.ambient_checked = true;
        state.cue = cue;
        auto* entry = cue_entry(cue);
        if (entry && entry->captured && !count_voice(*entry, voice_key(comp, 0))) continue;
        Vec3 loc = world_.get_vec(actor, "Location");
        const float volume = obj_float(comp, "VolumeMultiplier", 1.0f);
        const uint32_t id = start_cue(cue, actor, comp, nullptr, &loc, volume, 1.0f, true, true,
                                      "ambient");
        if (state.ambient_radius_sq > 0.f || !state.cycles.empty()) {
            state.cue = cue;
            state.owner = actor;
            state.location = loc;
            state.volume = volume;
            ranged_ambients_.push_back({comp, &state, loc, state.ambient_radius_sq});
            if (mixer_.feed_ && state.ambient_radius_sq > 0) {
                const float reach = std::sqrt(state.ambient_radius_sq) + 256.f;
                ranged_ambients_.back().approach_sq = reach * reach;
            }
        }
        if (id) {
            ++stats_.ambient_started;
            ComponentState& c = components_[comp];
            c.cue = cue;
            c.owner = actor;
            c.location = loc;
            c.use_location = true;
            c.volume = volume;
            world_.set_bool(actor, "bIsPlaying", true);
            world_.set_bool(comp, "bIsPlaying", true);
        }
    }
}

// Draws the next turn of a loop and asks for its waves, while the last turn still plays.
void AudioRuntime::draw_round(CueEntry& entry, Binding& b, Binding::Round& round) {
    audio_plan_round(entry.info, round.loop, [this](const std::string& p, const std::string& o) { return lookup_asset(p, o); },
                     &rng_, &entry.random_used, &round.next, b.start);
    if (b.cycles_apart)
        round.next.leaves.erase(std::remove_if(round.next.leaves.begin(), round.next.leaves.end(),
            [](const AudioLeaf& leaf) { return leaf.ambient_cycle >= 0; }), round.next.leaves.end());
    audio_plan_allow_spatialization(&round.next, b.spatial_allowed);
#ifdef AMR_TEST_SWITCHES
    if (test_switch::silent_voices && entry.info.category == "dialogue")
        for (auto& leaf : round.next.leaves) leaf.volume = 0.f;
#endif
    for (const auto& leaf : round.next.leaves)
        if (const auto* asset = asset_by_key(leaf.asset_key)) load_encoded(*asset, Use::NextTurn);
}

// 00B7FE50: when all the waves below a loop have ended, the nodes there begin anew in the next tick.
void AudioRuntime::start_rounds() {
    for (const uint32_t id : std::exchange(due_rounds_, {})) {
        const auto it = bindings_.find(id);
        if (it == bindings_.end()) continue;
        auto& b = it->second;
        const auto cue = cues_.find(b.cue);
        if (cue == cues_.end()) continue;
        for (auto& round : b.rounds) {
            if (round.left) continue;
            if (round.next.leaves.empty()) {
                // An empty slot: nothing plays, so nothing ends and the loop does not turn again.
                if (std::none_of(b.rounds.begin(), b.rounds.end(), [](const auto& other) { return other.left > 0; })) mixer_.end_rounds(id);
                continue;
            }
            AudioPlan plan = std::exchange(round.next, {});
            // A wave that nobody played yet may have left memory since.
            for (const auto& leaf : plan.leaves)
                if (const auto* asset = asset_by_key(leaf.asset_key)) {
                    // Asked for a whole turn ago. Late is a wave that is still on its way now.
                    if (loaded_assets_.count(leaf.asset_key) && mixer_.on_its_way(leaf.asset_key)) {
                        ++stats_.bank_fallback_reads;
                        cold_reads_.push_back(leaf.asset_key);
                    }
                    load_encoded(*asset, Use::Turn);
                }
            while (round.leaves.size() < plan.leaves.size()) round.leaves.push_back(b.leaves++);
            std::vector<int> leaves(round.leaves.begin(), round.leaves.begin() + std::ptrdiff_t(plan.leaves.size()));
            if (!mixer_.add(id, plan, leaves)) continue;
            // The nodes over the loop keep what they remember.
            std::optional<Binding::SpeedPath> before;
            for (auto path = b.speed_paths.begin(); path != b.speed_paths.end();) {
                if (std::find(round.leaves.begin(), round.leaves.end(), path->leaf) == round.leaves.end()) { ++path; continue; }
                before = std::move(*path);
                path = b.speed_paths.erase(path);
            }
            for (size_t i = 0; i < plan.leaves.size(); ++i) {
                auto& leaf = plan.leaves[i];
                if (!b.has_place || (!leaf.spatial && !leaf.attenuate)) leaf.nodes.place.reset();
                b.placed |= leaf.nodes.place.has_value();
                if (leaf.velocity.empty() && leaf.nodes.empty()) continue;
                if (before) {
                    for (size_t n = 0; n < round.loop.above.velocity.size() && n < before->nodes.size(); ++n)
                        leaf.velocity[n].previous = before->nodes[n].previous;
                    if (round.loop.above.nodes.place && leaf.nodes.place && before->more.place) leaf.nodes.place = before->more.place;
                }
                b.speed_paths.push_back({leaves[i], std::move(leaf.velocity), std::move(leaf.nodes)});
            }
            round.left = int(plan.leaves.size());
            draw_round(cue->second, b, round);
        }
    }
}

void AudioRuntime::stop_cycles(ComponentState& state) {
    for (const auto& cycle : state.cycles)
        if (cycle.instance) mixer_.stop(cycle.instance);
    state.cycles.clear();
}

void AudioRuntime::update_cycles(Object* component, ComponentState& state, float dt) {
    for (auto& cycle : state.cycles) {
        if (cycle.instance && mixer_.playing(cycle.instance)) continue;
        if (!cycle.instance && (cycle.wait -= dt) > 0) continue;
        auto& entry = cues_.at(state.cue);
        const auto& node = entry.info.nodes[cycle.node];
        cycle.wait = std::max(0.f, rng_.range(node.delay_min, node.delay_max));
        if (cycle.instance) {
            // Count the next gap from the actual end, including pitch changes.
            cycle.instance = 0;
            continue;
        }
        if (!own_sounds_ && std::any_of(bindings_.begin(), bindings_.end(), [&](const auto& item) {
            const auto& b = item.second;
            return b.ambient && !b.component && same_ambient_group(b.cue, state.cue);
        })) continue;
        AudioPlan plan;
        audio_plan_build(entry.info, [this](const std::string& p, const std::string& o) {
            return lookup_asset(p, o);
        }, &rng_, &entry.random_used, &plan, nullptr);
        plan.leaves.erase(std::remove_if(plan.leaves.begin(), plan.leaves.end(),
            [&](const AudioLeaf& leaf) { return leaf.ambient_cycle != cycle.node; }), plan.leaves.end());
        channel_rules(plan, component, entry.info.group_index);
        plan.rounds.clear();
        if (plan.leaves.empty()) continue;
        bool loaded = true;
        for (auto& leaf : plan.leaves) {
            leaf.delay = 0;
            leaf.loop_count = 1;
            auto* asset = asset_by_key(leaf.asset_key);
            if (!asset || !load_encoded(*asset)) loaded = false;
        }
        if (!loaded) continue;
        audio_plan_allow_spatialization(&plan, obj_bool(component, "bAllowSpatialization", true));
        const auto label = cue_label(state.cue);
        cycle.instance = mixer_.play(plan, label, entry.info.sound_class, &state.location,
                                     state.volume, state.pitch, false, true, subtitle_policy(component, nullptr));
        if (!cycle.instance) continue;
        // The cycle owns this voice. Its completion must not finish the
        // component, fire a script callback or stop a continuous sibling.
        auto& binding = bindings_[cycle.instance];
        binding.instance = cycle.instance;
        binding.cue = state.cue;
        binding.cue_label = label;
        binding.sound_class = entry.info.sound_class;
        binding.keep_nodes(plan, &state.location);
        binding.ambient = true;
        ++stats_.requests;
        ++stats_.ambient_started;
    }
}

void AudioRuntime::update_ambient_ranges(float dt) {
    if (!have_listener_) return;
    // Keep actor-list order when several emitters come into range together.
    if (std::exchange(ambient_touched_, false))
        for (auto& ranged : ranged_ambients_) ranged.far = false;
    const auto distance = [&](const Vec3& at) {
        const float dx = at.x - listener_.x, dy = at.y - listener_.y, dz = at.z - listener_.z;
        return dx*dx + dy*dy + dz*dz;
    };
    for (auto& ranged : ranged_ambients_) {
        // Most of the hundreds of machines of a level are asleep, far away.
        if (ranged.far) {
            const float d = distance(ranged.at);
            if (d >= ranged.radius_sq) {
                // Read only a wave of the captured cue. Building another
                // plan here would advance the random choices and the ducks.
                if (d >= ranged.approach_sq) ranged.hinted = false;
                else if (!ranged.hinted && mixer_.feed_ && ranged.state->ambient_pending) {
                    ranged.hinted = true;
                    auto cue = cues_.find(ranged.state->cue);
                    if (cue != cues_.end()) for (const auto& node : cue->second.info.nodes) {
                        if (node.wave_object.empty() || node.wave_package.empty()) continue;
                        mixer_.feed_->approach(node.wave_package + "|" + node.wave_object);
                        break;
                    }
                }
                continue;
            }
            ranged.hinted = false;
        }
        auto* comp = ranged.component;
        auto& state = *ranged.state;
        ranged.far = false;
        if (!state.ambient_pending && !state.instance && state.cycles.empty()) continue;
        if (!world_.is_live(state.owner)) continue;
        const auto& p = state.location;
        const bool inside = !state.ambient_radius_sq || distance(p) < state.ambient_radius_sq;
        ranged.far = !inside;
        ranged.at = p;
        ranged.radius_sq = state.ambient_radius_sq;
        if (!inside && !state.ambient_pending) {
            stop_cycles(state);
            if (state.instance) mixer_.stop(state.instance);
            state.ambient_pending = true;
        } else if (inside && !state.cycles.empty()) {
            update_cycles(comp, state, dt);
        } else if (inside && state.ambient_pending) {
            state.ambient_pending = false;
            if (start_cue(state.cue, state.owner, comp, nullptr, &p, state.volume, 1.f, true, true, "ambient")) {
                ++stats_.ambient_started;
                state.use_location = true;
                world_.set_bool(comp, "bIsPlaying", true);
            }
        }
    }
}

void AudioRuntime::make_listener() {
    if (external_listener_) return;
    LocalPlayer* lp = world_.local_player();
    Object* cam = lp ? lp->player_camera() : nullptr;
    Vec3 pos{0, 0, 0};
    Rot3 rot{0, 0, 0};
    bool got = false;
    if (cam && cam->props) {
        Property* cc = prop_of(cam, "CameraCache");
        if (cc && cc->pk == PropKind::Struct) {
            Struct* cs = prop_struct_type(cc);
            Property* pov = cs ? cs->find_prop(names().make("POV")) : nullptr;
            if (pov && pov->pk == PropKind::Struct) {
                Struct* ps = prop_struct_type(pov);
                Property* loc = ps ? ps->find_prop(names().make("Location")) : nullptr;
                Property* rotp = ps ? ps->find_prop(names().make("Rotation")) : nullptr;
                if (loc && rotp) {
                    const uint8_t* base = cam->props + cc->offset + pov->offset;
                    std::memcpy(&pos, base + loc->offset, sizeof pos);
                    std::memcpy(&rot, base + rotp->offset, sizeof rot);
                    got = true;
                }
            }
        }
    }
    if (!got) {
        Object* controller = lp ? lp->controller() : nullptr;
        Object* pawn = controller ? obj_object(controller, "Pawn") : nullptr;
        if (pawn) {
            pos = world_.get_vec(pawn, "Location");
            pos.z += world_.get_float(pawn, "BaseEyeHeight");
            rot = controller ? world_.get_rot(controller, "Rotation") : world_.get_rot(pawn, "Rotation");
            got = true;
        }
    }
    if (!got) {
        have_listener_ = false;
        mixer_.clear_listener();
        return;
    }
    listener_ = pos;
    listener_yaw_ = float(double(rot.yaw) * 2.0 * kPi / 65536.0);
    listener_pitch_ = float(double(rot.pitch) * 2.0 * kPi / 65536.0);
    mixer_.set_listener(listener_, listener_yaw_, listener_pitch_, float(double(rot.roll) * 2.0 * kPi / 65536.0));
    have_listener_ = true;
}

void AudioRuntime::set_listener(const Vec3& position, float yaw, float pitch) {
    external_listener_ = true;
    listener_ = position;
    listener_yaw_ = yaw;
    listener_pitch_ = pitch;
    have_listener_ = true;
    mixer_.set_listener(position, yaw, pitch);
}

void AudioRuntime::invalidate_captions() {
    mixer_.invalidate_captions();
    if (auto* sequence = world_.kismet()) sequence->clear_subtitles();
    if (caption_observer_) caption_observer_(mixer_, world_.kismet());
}

void AudioRuntime::take_heard(
    const std::function<void(const std::string& cue, const std::string& speaker, float energy)>& fn) {
    if (!options_.heard) return;
    AudioHeard row{};
    while (options_.heard->pop(row)) {
        const auto it = speech_.find(row.instance);
        if (it == speech_.end()) continue;
        fn(it->second.cue, it->second.speaker, row.energy);
        speech_.erase(it);
    }
}

void AudioRuntime::tick(float dt, bool paused) {
    retire_warm_plans(mixer_.warm_);
    if (!ready_) {
        if (auto reads = options_.startup_reads.lock()) reads->discard();
        options_.startup_reads.reset();
        if (caption_observer_) caption_observer_(mixer_, world_.kismet());
        return;
    }
    frame_ = world_.frame() > 0 ? world_.frame() - 1 : 0;
    paused_ = paused;
    // WorldInfo.RealTimeSeconds of the PC: the length of the frame before the dilation.
    const float slower = obj_float(world_.world_info(), "TimeDilation", 1.f);
    real_time_ += slower > 0.f ? dt / slower : dt;
    if (paused) {
        mixer_.tick(dt, true);
        stats_.frames = mixer_.stats().frames;
        return;
    }
    for (uint32_t instance : deferred_finishes_) finish_binding(instance);
    deferred_finishes_.clear();
    if (!due_rounds_.empty()) start_rounds();
    make_listener();
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        groups_.update(device_object_, world_.time(), mixer_.group_gains_);
        mixer_.group_high_ = groups_.high;
        tick_echo();
    }
    if (!level_music_checked_ && lk_.profile() == GameProfile::MirrorsEdge && world_.world_info()) {
        level_music_checked_ = true;
        start_level_music();
    }
    update_ambient_ranges(dt);
    scan_ambients();
    if (frame_ >= 1) {
        if (auto reads = options_.startup_reads.lock()) {
            reads->discard();
            options_.startup_reads.reset();
        }
    }
    if (!test_cue_.empty() && !test_played_ && test_frame_ >= 0 && frame_ >= test_frame_) {
        test_played_ = true;
        if (Object* cue = find_cue(test_cue_)) {
            Object* comp = create_component(nullptr, cue, false, false, nullptr);
            if (!comp) {
                Vec3 loc{listener_.x, listener_.y, listener_.z};
                start_cue(cue, nullptr, nullptr, nullptr, &loc, 1.0f, 1.0f, false, false, "test");
            } else {
                component_play(comp);
            }
        } else {
            char buf[512];
            std::snprintf(buf, sizeof buf, "audio f%d test cue %s not found", frame_,
                          test_cue_.c_str());
            trace_line(buf);
        }
    }
    if (test_request_ && !test_request_done_ && test_frame_ >= 0 && frame_ >= test_frame_) {
        test_request_done_ = true;
        Object* chosen = nullptr;
        for (Object* o : lk_.objects()) {
            if (!o || !o->cls || !o->props || o->kind != ObjKind::Object) continue;
            if (!o->package || o->package->name().rfind("Chapter1_", 0) != 0) continue;
            if (o->cls->path() != "Engine.SeqAct_PlaySound") continue;
            Object* cue = obj_object(o, "PlaySound");
            if (!cue) continue;
            if (!chosen) chosen = o;
            const std::string cue_path = object_path(cue);
            if (cue_path.find("architects01") != std::string::npos ||
                cue_path.find("architects02") != std::string::npos) {
                chosen = o;
                break;
            }
            if (obj_float(cue, "Duration", 0.0f) > 0.0f) chosen = o;
        }
        if (chosen) {
            char buf[512];
            std::snprintf(buf, sizeof buf, "audio f%d request %s", frame_,
                          object_label(chosen).c_str());
            trace_line(buf);
            if (Kismet* k = world_.kismet()) k->activate_input(chosen, 0);
        }
    }
    auto* info = world_.world_info();
    const float dilation = info ? obj_float(info, "TimeDilation", 1.f) : 1.f;
    const float world_dt = info ? obj_float(info, "DeltaSeconds", dt) : dt;
    for (auto& item : bindings_) {
        auto& b = item.second;
        const bool walls = b.occlusion.interval > 0.f;
        if (!b.follow_owner && b.speed_paths.empty() && !walls) continue;
        const bool live = world_.is_live(b.owner);
        if (b.follow_owner && live) {
            b.location = world_.get_vec(b.owner, "Location");
            if (b.beside.x != 0.f || b.beside.y != 0.f || b.beside.z != 0.f) {  // 00B6F5C4
                const Rot3 turn = world_.get_rot(b.owner, "Rotation");
                b.location = SoundPlace{false, false, b.beside}.place(b.location, &turn);
            }
            if (!b.placed) mixer_.move_source(item.first, b.location);
        }
        if (b.placed) {
            Rot3 turn = live ? world_.get_rot(b.owner, "Rotation") : Rot3{}, look{};
            Vec3 eyes = b.location;
            bool asked = false;
            for (int leaf = 0; leaf < b.leaves; ++leaf) {
                const auto path = std::find_if(b.speed_paths.begin(), b.speed_paths.end(), [&](const auto& p) { return p.leaf == leaf; });
                Vec3 at = b.location;
                if (path != b.speed_paths.end() && path->more.place) {
                    auto& place = *path->more.place;
                    if (place.eyes && live && !asked) {
                        sound_eyes(world_, b.owner, eyes, look);
                        asked = true;
                    }
                    at = place.place(place.eyes ? eyes : at, live ? place.eyes ? &look : &turn : nullptr);
                }
                mixer_.move_source(item.first, at, leaf);
            }
        }
        float through = 1.f, tones = 1.f;
        if (walls) {
            auto& o = b.occlusion;
            if (have_listener_ && o.due(float(world_.time()), b.max_audible_distance) &&
                o.saw(fast_trace_blocked(world_, live ? b.owner : nullptr, b.location, listener_, {}, false))) {
                o.volume.adjust(b.played, o.fade, o.occluded ? o.level : 1.f);
                o.high.adjust(b.played, o.fade, o.occluded ? o.high_level : 1.f);
            }
            through = o.volume.at(b.played);
            tones = o.high.at(b.played);
            if (b.speed_paths.empty())
                for (int leaf = 0; leaf < b.leaves; ++leaf) mixer_.modulate(item.first, leaf, through, 1.f, tones);
        }
        // The clock of a sound is that of the player, not of the slow world (00B6F5A9, 00B7020E).
        const float played = b.played;
        b.played += dt;
        if (b.speed_paths.empty()) continue;
        // 0xb42dbb..0xb42e19 -> 0xb687f0 copies Pawn.Velocity (or
        // zero) to FListener +34. 0x122beb9..0x122bf60 selects owner,
        // listener, relative velocity or TdPawn.CustomSoundInput (+744).
        auto* lp = world_.local_player();
        auto* pawn = lp ? obj_object(lp->controller(), "Pawn") : nullptr;
        const auto listener = pawn ? world_.get_vec(pawn, "Velocity") : Vec3{};
        const auto owner = live ? world_.get_vec(b.owner, "Velocity") : Vec3{};
        for (auto& path : b.speed_paths) {
            float gain = 1.f, pitch = 1.f, high = 1.f;
            for (auto& node : path.nodes) {
                const float input = live && node.source == 3 ? obj_float(b.owner, "CustomSoundInput", 0.f) : 0.f;
                node.apply(sound_speed(node.source, owner, listener, input), world_dt, gain, pitch);
            }
            path.more.apply(mix_groups_, played, dilation, gain, pitch, high);
            mixer_.modulate(item.first, path.leaf, gain * through, pitch, high * tones);
        }
    }
    // After the nodes, as 00B70440 does: a sound that lowers others is heard one tick before them.
    mix_groups_.tick(dt, dilation);
    if (options_.level_trace) {
        for (const auto& item : bindings_) {
            const auto& b = item.second;
            if (!b.owner) continue;
            const Vec3 now = world_.get_vec(b.owner, "Location");
            char line[1024];
            std::snprintf(line, sizeof line, "level owner tick=%d id=%u name=%s source=%.9g,%.9g,%.9g listener=%.9g,%.9g,%.9g",
                frame_, item.first, object_label(b.owner).c_str(), double(now.x),double(now.y),double(now.z),
                double(listener_.x),double(listener_.y),double(listener_.z));
            trace_line(line);
        }
    }
    update_music(dt);
    mixer_.tick(dt);
    if (caption_observer_) caption_observer_(mixer_, world_.kismet());
    stats_.frames = mixer_.stats().frames;
}

// The game thread of the PC blocks in UGameEngine::Tick (0x00ecde90) until the levels are in. Its sounds play on, and
// what script hears of their end comes with the next tick of the world.
void AudioRuntime::play_on(float dt) {
    if (!ready_) return;
    paused_ = true;
    mixer_.tick(dt);
    if (caption_observer_) caption_observer_(mixer_, world_.kismet());
    stats_.frames = mixer_.stats().frames;
}

void AudioRuntime::hold_output(bool on) { mixer_.hold_output(on); }

void AudioRuntime::flush_output() {
    mixer_.flush_output();
    stats_.frames = mixer_.stats().frames;
    stats_.mix_ms = mixer_.stats().mix_ms;
    stats_.encoded_bytes = mixer_.stats().encoded_bytes;
    stats_.assets_resident = mixer_.stats().assets_resident;
    stats_.vorbis_streams = mixer_.stats().vorbis_streams;
    stats_.vorbis_refills = mixer_.stats().vorbis_refills;
    stats_.vorbis_frames = mixer_.stats().vorbis_frames;
    stats_.vorbis_decode_ms = mixer_.stats().vorbis_decode_ms;
    stats_.vorbis_render_ms = mixer_.stats().vorbis_render_ms;
    stats_.vorbis_inline = mixer_.stats().vorbis_inline;
    stats_.voice_frames = mixer_.stats().voice_frames;
    stats_.silent_frames = mixer_.stats().silent_frames;
    stats_.ima_blocks = mixer_.stats().ima_blocks;
    stats_.late_voices = mixer_.stats().late_voices;
    stats_.late_frames = mixer_.stats().late_frames;
    stats_.late_worst = mixer_.stats().late_worst;
    stats_.mix_cpu_ms = mixer_.stats().mix_cpu_ms;
    stats_.output_failed = mixer_.stats().output_failed;
    stats_.output_threaded = mixer_.stats().output_threaded;
    stats_.output_queue_high_water = mixer_.stats().output_queue_high_water;
    stats_.output_run_clocks = mixer_.stats().output_run_clocks;
}

void AudioRuntime::set_test_cue(const std::string& name, int frame) {
    test_cue_ = name;
    test_frame_ = frame;
    test_played_ = false;
}

bool AudioRuntime::preload_cue(Object* cue) {
    auto* entry = cue_entry(cue);
    if (!entry || !entry->captured) return false;
    bool found = false;
    for (const auto& node : entry->info.nodes) {
        if (node.wave_package.empty() || node.wave_object.empty()) continue;
        const auto* asset = lookup_asset(node.wave_package, node.wave_object);
        if (!asset || !load_encoded(*asset)) return false;
        found = true;
    }
    return found;
}

// A zone swap replaces the mixer while the music sequence survives. Both
// warming and playback must use the selected track, which can differ from
// the default for a direct start at the same checkpoint.
static Object* resumed_music_track(Linker& lk, World& world, Object** action = nullptr) {
    auto* info = world.world_info();
    if (world.frame() <= 1 || !info || !info->package || info->package->name() != "Edge_p")
        return nullptr;
    auto* op = lk.find("Edge_SB01_Mus_.TheWorld.PersistentLevel.Main_Sequence.SeqAct_CrossFadeMusicTracks_2");
    if (!op || !op->props || float(world.time()) <= world.get_float(op, "NextTrackToPlayAt") ||
        world.get_name(op, "CurrTrackType").none()) return nullptr;
    if (action) *action = op;
    auto* track = prop_of(op, "NextTrackToPlay");
    auto* type = track && track->pk == PropKind::Struct ? prop_struct_type(track) : nullptr;
    auto* field = type ? type->find_prop(names().make("TheSoundCue")) : nullptr;
    Object* cue = nullptr;
    if (field && field->pk == PropKind::Object)
        std::memcpy(&cue, op->props + track->offset + field->offset, sizeof cue);
    return cue;
}

void AudioRuntime::preload_optional_cues(std::set<std::string> labels) {
    if (!ready_) return;
    if (mixer_.bank_) {
        std::vector<std::string> keys;
        for (const auto& label : labels) {
            if (!mixer_.bank_->cue(label, keys)) world_.note_once("optional audio preload missed " + label);
        }
        warm_bank(std::move(keys), {}, false);
        return;
    }
    // The linker indexes object paths without the cooked package name.
    // Scan once so that each ambient warms its actual package's wave keys.
    const auto* type = lk_.find_class("Engine.SoundCue");
    for (auto* object : lk_.objects()) {
        if (labels.empty()) break;
        if (!object || !object->is_a(type)) continue;
        auto it = labels.find(cue_label(object));
        if (it != labels.end() && preload_cue(object)) labels.erase(it);
    }
    for (const auto& label : labels)
        world_.note_once("optional audio preload missed " + label);
}

bool AudioRuntime::preload_priority_cues(const std::set<std::string>& required,
                                         const std::set<std::string>& optional, bool replace) {
    if (!ready_ || !mixer_.bank_) return false;
    std::vector<std::string> keys;
    for (const auto& label : required) {
        const size_t before = keys.size();
        if (!mixer_.bank_->cue(label, keys) || keys.size() == before) return false;
    }
    std::set<std::string> reserved(keys.begin(), keys.end());
    for (const auto& label : optional) mixer_.bank_->cue(label, keys);
    // A direct Continue skips whole levels. Cancel only unconsumed reads,
    // keeping every playing asset and its caption owned by the mixer.
    if (replace) mixer_.warm_.clear();
    return warm_bank(std::move(keys), std::move(reserved), true);
}

bool AudioRuntime::preload_zone(unsigned zone) {
    auto& bank = mixer_.bank_;
    if (!ready_ || !bank) return false;
    const auto label = "@warm." + std::to_string(zone);
    if (mixer_.feed_) {
        // Only the reader needs the wave list. A missing label keeps the old plan.
        if (!bank->has_cue(label)) return false;
        for (const auto& plan : mixer_.warm_) plan->discard();
        mixer_.feed_->warm(label);
        return true;
    }
    std::vector<std::string> keys;
    if (!bank->cue(label, keys)) return false;
    // Keep the cook's order, even when a previous level has already consumed
    // part of the budget. A missed large wave leaves room for shorter ones.
    mixer_.warm_.clear();
    size_t available = AudioPrefetch::kMaxBankWarm;
    available -= std::min(available, mixer_.encoded_bytes());
    std::vector<AudioAsset> plan;
    std::set<std::string> seen;
    for (const auto& key : keys) {
        AudioAsset asset;
        if (loaded_assets_.count(key) || !bank->find(key, &asset)) continue;
        asset = planned(asset);
        if (asset.resident() > available || !seen.insert(key).second) continue;
        available -= asset.resident();
        plan.push_back(std::move(asset));
    }
    return start_warm_plan(std::move(plan), true);
}

size_t AudioRuntime::release_waves(const std::unordered_set<std::string>& left) {
    // Without a bank every wave was read at startup from its own file.
    if (!ready_ || !mixer_.bank_) return 0;
    // A package that was never loaded keeps its waves: the bank reads the
    // start of the next zone early.
    std::unordered_set<std::string> gone;
    for (const auto& name : left) gone.insert(NameTable::lower(name));
    for (const auto& p : lk_.packages()) gone.erase(NameTable::lower(p->name()));
    if (gone.empty()) return 0;
    std::unordered_map<std::string, bool> known;  // few packages have many waves
    const auto leaves = [&](const std::string& name) {
        const auto [it, added] = known.try_emplace(name);
        if (!added) return it->second;
        // The spoken lines of a level are in a package of their own.
        auto package = NameTable::lower(name);
        if (const auto at = package.rfind("_loc"); at != package.npos && (at + 4 == package.size() || package[at + 4] == '_'))
            package.resize(at);
        return it->second = gone.count(package) != 0;
    };
    // A cue of one package can name a wave of another one.
    std::unordered_set<std::string> named;
    bool listed = false;
    const auto keep = [&](const AudioAsset& a) {
        if (!leaves(a.package)) return true;
        if (!std::exchange(listed, true))
            for (const auto& [cue, entry] : cues_)
                for (const auto& node : entry.info.nodes)
                    if (!node.wave_object.empty() && leaves(node.wave_package))
                        named.insert(node.wave_package + "|" + node.wave_object);
        return named.count(a.key()) != 0;
    };
    size_t bytes = 0;
    for (const auto& plan : mixer_.warm_) bytes += plan->release(keep);
    retire_warm_plans(mixer_.warm_);
    bytes += mixer_.release_assets(keep, [&](const std::string& key) { loaded_assets_.erase(key); });
    stats_.encoded_bytes = mixer_.stats().encoded_bytes;
    return bytes;
}

bool AudioRuntime::warm_bank(std::vector<std::string> keys, std::set<std::string> required, bool priority) {
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    auto& warm = mixer_.warm_;
    retire_warm_plans(warm);
    std::vector<AudioAsset> plan;
    // The feed keeps one copy of a payload, whatever its names.
    const bool share = bool(mixer_.feed_);
    const auto held = share ? mixer_.payloads() : std::unordered_set<uint64_t>{};
    const auto warmed = [&](const std::string& key) {
        return loaded_assets_.count(key) || std::any_of(warm.begin(), warm.end(),
                                                        [&](const auto& w) { return w->contains(key); });
    };
    for (const auto& key : keys) {
        if (warmed(key)) {
            required.erase(key);
        } else if (auto* a = asset_by_key(key)) {
            if (held.count(a->payload())) required.erase(key);
            else plan.push_back(planned(*a));
        }
    }
    if (!AudioPrefetch::plan_bank(plan, required, mixer_.encoded_bytes(), share)) return false;
    return start_warm_plan(std::move(plan), priority);
}

bool AudioRuntime::start_warm_plan(std::vector<AudioAsset> plan, bool priority) {
    auto& warm = mixer_.warm_;
    if (plan.empty()) return true;
    // Keep completed batches alive until playback takes their buffers. Only
    // one worker reads at a time. Legacy checkpoints retain inline fallback.
    if (options_.threaded && (warm.empty() || priority)) {
        if (!warm.empty() && !mixer_.prefetch_finished()) return false;
        if (auto worker = AudioPrefetch::start_bank(mixer_.bank_, plan, bool(mixer_.feed_))) {
            warm.push_back(std::move(worker));
            return true;
        }
        if (priority) return false;
    }
    bool ok = true;
    for (const auto& a : plan) if (!load_encoded(a)) ok = false;
    return ok;
}

Object* AudioRuntime::find_cue(const std::string& name) const {
    const std::string want = lower(name);
    for (Object* o : lk_.objects()) {
        if (!o || !o->cls || !class_has(o, "SoundCue")) continue;
        const std::string path = lower(object_path(o));
        const std::string full = lower(object_label(o));
        const std::string short_name = lower(names().str(o->name));
        if (path == want || full == want || short_name == want) return o;
    }
    return nullptr;
}

bool AudioRuntime::hears(Object* actor, Object* cue, const Vec3& from) {
    auto* player = world_.local_player();
    auto* controller = player ? player->controller() : nullptr;
    if (!controller || controller == actor) return true;
    const auto* entry = cue_entry(cue);
    if (!entry || !entry->captured) return true;
    auto* view = world_.get_object(controller, "ViewTarget");
    return sound_in_reach(entry->info.max_audible_distance, from, world_.get_vec(view ? view : controller, "Location"));
}

Object* AudioRuntime::actor_play_sound(Object* actor, Object* cue, const Vec3* location,
                                       bool use_location, bool* started, SoundTie tie, float subtitle_priority) {
    ++stats_.native_calls;
    if (started) *started = false;
    if (!ready_ || !cue) return nullptr;
    Vec3 loc{0, 0, 0};
    const Vec3* src = nullptr;
    if (use_location && location) {
        loc = *location;
        src = &loc;
    } else if (actor) {
        loc = world_.get_vec(actor, "Location");
        src = &loc;
    }
    const uint32_t id = start_cue(cue, actor, nullptr, nullptr, src, 1.0f, 1.0f, src != nullptr,
                                  false, "PlaySound", nullptr, false, subtitle_priority);
    if (id && actor && !use_location && lk_.profile() == GameProfile::MirrorsEdge)
        bindings_.at(id).follow_owner = true;
    if (id) bindings_.at(id).tie = tie;
    if (id && started) *started = true;
    return nullptr;  // AActor::PlaySound returns nothing in this cook
}

bool me_notify_follows(World& world, Object* notify) {
    return world.get_name(notify, "BoneName").none() && world.get_bool(notify, "bFollowActor");
}

Object* me_character_cue(World& world, Object* owner, Object* notify) {
    if (!world.is_live(owner) || !apt::is_a(owner, "TdPawn") ||
        !apt::is_a(world.get_object(owner, "Controller"), "PlayerController") ||
        world.get_bool(owner, "bDisableCharacterSounds")) return nullptr;
    const int trigger = world.get_byte(notify, "TriggerType");
    const int pairs = world.get_byte(owner, "NoOfBreathingSounds");
    int index = trigger + pairs;
    if (trigger < pairs) {
        // Her own flag. bAlternateSound belongs to the steps and falls of the scripts.
        const bool in = world.get_bool(owner, "bCharacterInhaling");
        index = 2 * trigger + !in;
        world.set_bool(owner, "bCharacterInhaling", !in);
    }
    const auto cues = apt::property(owner, "CharacterSoundCues");
    return index < cues.array().num ? cues.element(index).object() : nullptr;
}

bool audio_anim_notify(World& world, Object* owner, Object* component, Object* notify, Object* node, int key) {
    if (!notify || !notify->cls || world.linker().profile() != GameProfile::MirrorsEdge) return false;
    const bool footstep = apt::is_a(notify, "AnimNotify_Footstep");
    const bool character = apt::is_a(notify, "TdAnimNotify_CharacterSound");
    if (!footstep && !character && !apt::is_a(notify, "AnimNotify_Sound")) return false;
    auto* audio = audio_instance(world.vm());
    // Footsteps may synchronously enter PlaySound via UnrealScript.
    // Restore the outer marker even for nested callbacks and skipped cues.
    struct Scope {
        AudioMarker* active = nullptr;
        AudioMarker saved;
        ~Scope() { if (active) *active = saved; }
    } scope;
    if (audio && audio->options_.contacts) {
        scope.active = &audio->marker_;
        scope.saved = *scope.active;
        *scope.active = {node ? world.get_name(node, "AnimSeqName").index : 0,
                         world.get_name(notify, "BoneName").index, uint8_t(std::clamp(key, 0, 255))};
    }
    // UAnimNotify_Footstep::Notify (PC 0xd08570) passes the signed contact
    // code to the pawn. TdPawn traces the material and resolves hands, feet
    // and body impacts (including 34, BodyLandRoll) in script.
    if (footstep) {
        const auto foot = obj_int(notify, "FootDown", 0);
        if (world.is_live(owner)) world.event_parms(owner, "PlayFootStepSound", [&](Function* fn, uint8_t* parms) {
            if (auto* p = fn->find_prop(names().make("FootDown")); p && p->pk == PropKind::Int)
                std::memcpy(parms + p->offset, &foot, sizeof foot);
        });
        return true;
    }

    if (!character && !world.is_live(owner)) return true;
    Object* cue = character ? me_character_cue(world, owner, notify) : obj_object(notify, "SoundCue");
    if (!audio || !cue) return true;
    if (!component) component = obj_object(node, "SkelComponent");
    const Name bone = world.get_name(notify, "BoneName");
    Vec3 location{};
    // PC 0xd08330 (+44 BoneName, +40 follow) and 0x12126c0 (+40,
    // +3c) request GetBoneLocation(space=0) once, including on Mesh1p.
    // 0xd1a9d0 -> 0xd19c70 composes SpaceBases with LocalToWorld
    // (+70), returning W (+30). Missing bone returns zero (0xd1aa00).
    // No local-player exception at 0xd083f6/0x121280f (+6c bits 11/12).
    const bool follow = me_notify_follows(world, notify);
    if (!bone.none()) {
        const auto* cast = world.vm().me_state ? world.vm().me_state->matinee_cast : nullptr;
        const auto* rig = cast ? cast->find(component) : nullptr;
        auto* tree = rig ? nullptr : animtree_runtime(world, component);
        if (BoneXform place; rig && rig->bone_transform(world, bone, 0, place)) {
            location = place.pos;
        } else if (tree && obj_object(component, "ParentAnimComponent")) {
            int index = -1;
            if (tree->find_bone_index(bone, &index)) {
                const auto matrix = tree->bone_matrix(index); // respects ParentBoneMap
                location = {matrix.m[12], matrix.m[13], matrix.m[14]};
            }
        } else if (tree) {
            tree->bone_transform(bone, 0, &location, nullptr);
        }
    } else if (!follow) {
        // 0xd083ae / 0x1212785 copy LocalToWorld.W (+a0..a8).
        // v536 serializes Origin and RotOrigin in the native mesh tail,
        // outside the reflected property block. Use the same rig as rendering.
        // The mesh of a level prop leaves with its package. The sound then has the place of the component.
        const auto* mesh = animtree_kept_mesh(world.linker(), obj_object(component, "SkeletalMesh"));
        Mat4 matrix;
        if (mesh && animtree_mesh_matrix(world, component, mesh->mesh_origin,
                {mesh->rot_origin[0], mesh->rot_origin[1], mesh->rot_origin[2]}, matrix))
            location = {matrix.m[12], matrix.m[13], matrix.m[14]};
        else if (!animtree_component_to_world(world, component, owner, &location))
            location = world.get_vec(owner, "Location");
    }
    // 0xd0834f makes the component a part of the owner. What 0x12b5e30 does was not read.
    audio->actor_play_sound(owner, cue, &location, !follow, nullptr, character ? SoundTie::Unknown : SoundTie::Part,
                            character ? 1.f : me_notify_subtitle_priority);
    return true;
}

uint32_t AudioRuntime::play_director_cue(Object* cue, float volume, float pitch, Object* source, Object* track) {
    const Vec3 loc = source ? world_.get_vec(source, "Location") : Vec3{};
    const auto id = start_cue(cue, source, nullptr, nullptr, source ? &loc : nullptr, volume, pitch, source != nullptr,
                              false, "Matinee", track, false, 10000.f);
    if (id) bindings_.at(id).tie = SoundTie::Part;  // 0xe4ef9d
    return id;
}

void AudioRuntime::set_group_volume(const std::string& group, float gain) {
    if (on_group_volume) on_group_volume(group, gain);
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        const auto name = names().make(group);
        const bool master = name == names().make("Master");
        // 0xb6dd5e compares Master to [0x1aa2e60] (0.05). Below it
        // device +164 mutes AL_GAIN outright at 0x10d71ce.
        if (groups_.set_volume(name, master ? std::max(.05f, gain) : gain)) {
            if (master) mixer_.set_master_volume(gain < .05f ? 0.f : 1.f);
            groups_.update(device_object_, world_.time(), mixer_.group_gains_);
            mixer_.group_high_ = groups_.high;
            return;
        }
    }
    if (group == "Master") mixer_.set_master_volume(gain);
    else mixer_.set_sound_class_volume(group, gain);
}

SoundDeviceState AudioRuntime::device_state() const {
    return {device_object_, groups_, mixer_.group_gains_, mixer_.group_high_, mix_groups_, mixer_.master_volume()};
}

void AudioRuntime::continue_from(const SoundDeviceState& state) {
    device_object_ = state.object;
    groups_ = state.groups;
    mixer_.group_gains_ = state.gains;
    mixer_.group_high_ = state.high;
    mix_groups_ = state.mix;
    mixer_.set_master_volume(state.master);
}

void AudioRuntime::stop_group(Name group, float fade_seconds) {
    // Mixer stop events can erase the binding synchronously.
    std::vector<uint32_t> ids;
    for (const auto& item : bindings_)
        if (group.none() || names().make(item.second.sound_class) == group) ids.push_back(item.first);
    for (auto id : ids) {
        if (fade_seconds > 0) mixer_.fade(id, fade_seconds, 0);
        else mixer_.stop(id);
    }
}

void AudioRuntime::stop_controller_sounds(Object* controller, Name group, float fade_seconds) {
    std::vector<uint32_t> ids;
    for (const auto& [id, b] : bindings_) {
        // A Kismet sound without a target plays on the controller.
        if (b.owner ? b.owner != controller : !b.sound_action) continue;
        if (group.none() || names().make(b.sound_class) == group) ids.push_back(id);
    }
    for (auto id : ids) {
        if (fade_seconds > 0) mixer_.fade(id, fade_seconds, 0);
        else mixer_.stop(id);
    }
}

void AudioRuntime::stop_director_cue(uint32_t instance) {
    if (!instance || !bindings_.count(instance)) return;
    mixer_.stop(instance);
    stop_binding(instance, true);
}

void AudioRuntime::play_ui_sound(Object* cue) {
    start_cue(cue, nullptr, nullptr, nullptr, nullptr, 1.f, 1.f, false, false,
              "PlayMenuSound", nullptr, true);
}

Object* AudioRuntime::create_component(Object* actor, Object* cue, bool play, bool use_location,
                                       const Vec3* location) {
    ++stats_.native_calls;
    if (!ready_ || !cue) return nullptr;
    Class* comp_class = lk_.find_class("Engine.AudioComponent");
    if (!comp_class) return nullptr;
    char name_buf[64];
    std::snprintf(name_buf, sizeof name_buf, "AudioComponent_%d", int(components_.size()));
    Object* comp = vm_.new_object(comp_class, actor, names().make(name_buf));
    if (!comp) return nullptr;
    Property* sc = prop_of(comp, "SoundCue");
    if (sc && comp->props) store_reference(comp, sc->offset, cue);
    if (location) {
        Property* lp = prop_of(comp, "ComponentLocation");
        if (lp && lp->pk == PropKind::Struct && comp->props) {
            Struct* s = prop_struct_type(lp);
            Property* x = s ? s->find_prop(names().make("X")) : nullptr;
            Property* y = s ? s->find_prop(names().make("Y")) : nullptr;
            Property* z = s ? s->find_prop(names().make("Z")) : nullptr;
            if (x) std::memcpy(comp->props + lp->offset + x->offset, &location->x, 4);
            if (y) std::memcpy(comp->props + lp->offset + y->offset, &location->y, 4);
            if (z) std::memcpy(comp->props + lp->offset + z->offset, &location->z, 4);
        }
    }
    ComponentState& c = components_[comp];
    c.cue = cue;
    c.owner = actor;
    if (location) {
        c.location = *location;
        c.use_location = true;
    }
    if (play) component_play(comp);
    (void)use_location;
    return comp;
}

Object* AudioRuntime::pooled_component(Object* actor, Object* cue, const Vec3* location) {
    if (!ready_ || !cue) return nullptr;
    Object* pooled = nullptr;
    for (const auto& [object, state] : components_) {
        if (!state.pooled || state.owner != actor || state.cue != cue) continue;
        if (!pooled || world_.vm().object_order(object) < world_.vm().object_order(pooled)) pooled = object;
    }
    if (pooled) {
        auto& state = components_.at(pooled);
        state.use_location = location != nullptr;
        if (location) state.location = *location;
        return pooled;
    }
    Object* component = create_component(actor, cue, false, location != nullptr, location);
    if (component) components_.at(component).pooled = true;
    return component;
}

void AudioRuntime::component_play(Object* component) {
    ++stats_.native_calls;
    if (!ready_ || !component) return;
    ComponentState& c = components_[component];
    Object* cue = obj_object(component, "SoundCue");
    if (!cue) return;
    c.ambient_pending = false;
    ambient_touched_ |= c.ambient_checked;
    c.lost_loops.clear();
    stop_cycles(c);
    c.ambient_radius_sq = 0.f;
    if (c.instance) {
        mixer_.stop(c.instance);
        bindings_.erase(c.instance);
        c.instance = 0;
    }
    Vec3 loc = c.location;
    const bool ui = world_.get_bool(component, "bIsUISound");
    const Vec3* src = c.use_location && !ui ? &loc : nullptr;
    const auto attachment = world_.skeletal_attachment(component);
    if (!ui && attachment.parent && !attachment.socket.none()) {
        auto* tree = animtree_runtime(world_, attachment.parent);
        if (tree && tree->socket_transform(attachment.socket, 0, &loc, nullptr)) src = &loc;
    }
    Object* owner = c.owner ? c.owner : obj_object(component, "Owner");
    const bool follow = !ui && !src && owner && obj_bool(component, "bUseOwnerLocation", true);
    if (follow) {
        loc = world_.get_vec(owner, "Location");
        src = &loc;
    }
    const float volume = obj_float(component, "VolumeMultiplier", c.volume);
    const float pitch = obj_float(component, "PitchMultiplier", c.pitch);
    const uint32_t id = start_cue(cue, owner, component, nullptr, src, volume, pitch,
                                  src && obj_bool(component, "bAllowSpatialization", true),
                                  false, "AudioComponent.Play");
    if (id) {
        // 0xb6477e..0xb647c9 tests +6c bit 0 every update and selects
        // moving +118 or fixed +10c. TdGame #13084 attaches the slide
        // component to the pawn. Replaying it must not freeze the old point.
        if (follow && lk_.profile() == GameProfile::MirrorsEdge) {
            c.use_location = false;
            bindings_.at(id).follow_owner = true;
        }
        c.instance = id;
        world_.set_bool(component, "bIsPlaying", true);
    }
}

void AudioRuntime::component_stop(Object* component) {
    ++stats_.native_calls;
    if (!component) return;
    auto it = components_.find(component);
    if (it == components_.end()) return;
    it->second.ambient_pending = false;
    ambient_touched_ |= it->second.ambient_checked;
    stop_cycles(it->second);
    end_voice(it->second.cue, component, 0);
    if (it->second.instance == 0) return;
    const uint32_t id = it->second.instance;
    mixer_.stop(id);
    bindings_.erase(id); // Also cancel a finish deferred from a paused UI frame.
    it->second.instance = 0;
    world_.set_bool(component, "bIsPlaying", false);
}

bool AudioRuntime::component_is_playing(Object* component) {
    ++stats_.native_calls;
    auto it = components_.find(component);
    if (it == components_.end() || it->second.instance == 0) return false;
    return mixer_.playing(it->second.instance);
}

void AudioRuntime::component_fade_in(Object* component, float duration, float target) {
    // When the cooked caller has stopped the component, FadeIn starts it again.
    component_play(component);
    auto it = components_.find(component);
    if (duration >= 0.f && it != components_.end() && it->second.instance)
        mixer_.fade_in(it->second.instance, duration, target);
}

void AudioRuntime::component_fade_out(Object* component, float duration, float target) {
    if (duration < 0.f) {
        component_stop(component);
        return;
    }
    ++stats_.native_calls;
    auto it = components_.find(component);
    if (it != components_.end() && it->second.instance)
        mixer_.fade(it->second.instance, duration, target);
}

void AudioRuntime::component_adjust(Object* component, float duration, float target) {
    ++stats_.native_calls;
    auto it = components_.find(component);
    if (it == components_.end() || it->second.instance == 0) return;
    mixer_.adjust_volume(it->second.instance, duration, target);
}

// 00B42E24 asks for the place of the view in every frame, 00C10960 answers with its settings or those of the level.
// We ask ten times in a second: the change takes two.
void AudioRuntime::tick_echo() {
    if (sound_no_echo) return;
    if (have_listener_ && !(real_time_ < echo_due_)) {
        echo_due_ = real_time_ + .1;
        auto* zone = zone_at({listener_.x, listener_.y, listener_.z});
        const auto settings = zone ? apt::property(zone, "Settings") : apt::property(world_.world_info(), "DefaultReverbSettings");
        echo_.go(settings.field("ReverbType").as<uint8_t>(PropKind::Byte), settings.field("Volume").as<float>(PropKind::Float),
                 settings.field("FadeTime").as<float>(PropKind::Float), real_time_);
    }
    mixer_.set_place(echo_.at(real_time_), groups_.dry);
}

// 00C0F170. The list of the PC goes down in priority, and of two equal ones the first that came stays first (00FE10C0).
Object* AudioRuntime::zone_at(Vec3 point) {
    const auto* type = lk_.find_class("TdGame.TdReverbVolume");
    Object* best = nullptr;
    float highest = 0.f;
    if (!type) return nullptr;
    for (size_t next = 0; auto* zone = world_.next_actor_of_class(type, &next);) {
        const float priority = obj_float(zone, "Priority", 0.f);
        if ((best && priority <= highest) || !world_.is_live(zone) || !volume_contains_point(world_, zone, point)) continue;
        best = zone;
        highest = priority;
    }
    return best;
}

Object* AudioRuntime::component(Object* zone) {
    auto* own = obj_object(zone, "AmbientSoundComponent");
    if (own && own->outer == zone) return own;
    // The class holds the only one until the place is first heard.
    auto* made = create_component(zone, apt::property(zone, "StereoAmbient").field("AmbientSound").object(), false, false, nullptr);
    if (!made) return nullptr;
    world_.set_bool(made, "bAllowSpatialization", false);
    world_.set_object(zone, "AmbientSoundComponent", made);
    return made;
}

void AudioRuntime::fade_in(Object* component, float seconds, float level) {
    auto it = components_.find(component);
    if (it != components_.end() && it->second.instance && mixer_.playing(it->second.instance)) {
        // Still heard: the PC turns another volume of the sound to this level, on top of the first, and lets a fade
        // to silence go on. Who comes back within those two seconds hears no background until the next place.
        if (!it->second.leaving) mixer_.fade(it->second.instance, seconds, level * level);
        return;
    }
    component_fade_in(component, seconds, level);
    components_[component].leaving = false;
}

void AudioRuntime::fade_out(Object* component, float seconds) {
    component_fade_out(component, seconds, 0.f);
    components_[component].leaving = true;
}

void AudioRuntime::levels(float indoor, float outdoor, float seconds) {
    groups_.set_places(indoor, outdoor, world_.time(), seconds, mixer_.group_gains_);
    // The mix groups of the same name go with them, 012C41DA to 012C424D.
    if (const int group = mix_groups_.index(names().make("Indoor")); group >= 0) mix_groups_.fade(group, indoor, seconds);
    if (const int group = mix_groups_.index(names().make("Outdoor")); group >= 0) mix_groups_.fade(group, outdoor, seconds);
}

void AudioRuntime::set_wave_parameter(Object* component, Name name, Object* wave) {
    ++stats_.native_calls;
    if (!component) return;
    components_[component].wave_parameters[names().str(name)] = wave;
}

void AudioRuntime::set_sound_mode(const std::string& mode) {
    (void)mode;
    world_.note_once("audio: SeqAct_SetSoundMode names " + mode +
                     "; the SoundClassesAndModes asset is not in the cook, so the class volume "
                     "table stays at 1.0");
}

float AudioRuntime::cue_duration(Object* cue) {
    CueEntry* entry = cue_entry(cue);
    if (!entry || !entry->captured) return 0.0f;
    if (entry->info.duration > 0.0f) return entry->info.duration;
    AudioPlan plan;
    AudioRandom rng(1);
    AudioRandomUsed used;
    audio_plan_build(entry->info,
                     [this](const std::string& pkg, const std::string& obj) {
                         return lookup_asset(pkg, obj);
                     },
                     &rng, &used, &plan, nullptr);
    return float(plan.duration);
}

Object* me_sound_speaker(World& w, Object* op, const std::vector<Object*>& controllers) {
    const auto* player_class = w.linker().find_class("GameFramework.GamePlayerController");
    const auto* guard_class = w.linker().find_class("TdGame.TdAIController");
    const auto player = std::find_if(controllers.begin(), controllers.end(), [&](Object* c) { return c->is_a(player_class); });
    auto* faith = player == controllers.end() ? nullptr : w.get_object(*player, "Pawn");
    if (!faith) return nullptr;
    const Vec3 at = w.get_vec(faith, "Location");
    const float low = w.get_float(op, "MinDistanceToPlayer"), high = w.get_float(op, "MaxDistanceToPlayer");
    for (auto* c : controllers) {
        auto* pawn = c->is_a(guard_class) ? w.get_object(c, "Pawn") : nullptr;
        if (!pawn) continue;
        const Vec3 to = w.get_vec(pawn, "Location");
        const double x = double(at.x) - to.x, y = double(at.y) - to.y;  // the height does not count
        const double distance = std::sqrt(y * y + x * x);
        if (distance > low && high > float(distance)) return pawn;
    }
    return nullptr;
}

std::vector<Object*> AudioRuntime::sound_targets(Object* op, bool* linked) const {
    std::vector<Object*> targets = obj_objects(op, "Targets");
    *linked = !targets.empty();
    if (lk_.profile() != GameProfile::MirrorsEdge) return targets;
    // 01259910: the sound of a controller is on his pawn.
    for (auto*& target : targets)
        if (target && apt::is_a(target, "Controller"))
            if (auto* pawn = obj_object(target, "Pawn")) target = pawn;
    targets.erase(std::remove(targets.begin(), targets.end(), nullptr), targets.end());
    return targets;
}

// The end of TdPlayerController.Kismet_ClientTdPlaySound: while a scripted line is spoken, the other sounds are lower.
void AudioRuntime::lower_for_speech(Object* cue) {
    auto* p = cue->cls->find_prop(names().make("SoundGroup"));
    if (!p || p->pk != PropKind::Name) return;
    const auto group = names().str(world_.get_name(cue, "SoundGroup"));
    if (group != "VOMain" && group != "DialogueRadio" && group != "DialogueFaith" && group != "DialogueOther") return;
    auto* info = world_.world_info();
    auto* game = info ? obj_object(info, "Game") : nullptr;
    if (!game || apt::is_a(game, "TdSPTimeTrialGame")) return;
    auto* lp = world_.local_player();
    if (!lp || !lp->controller()) return;
    const uint8_t speech = 2;
    const float seconds = cue_duration(cue) + .3f;
    world_.event_parms(lp->controller(), "SetSoundMode", [&](Function* fn, uint8_t* args) {
        for (Property* q : fn->own_props) {
            if (!(q->prop_flags & CPF_Parm)) continue;
            if (q->name == names().make("SoundMode")) std::memcpy(args + q->offset, &speech, sizeof speech);
            if (q->name == names().make("Duration")) std::memcpy(args + q->offset, &seconds, sizeof seconds);
        }
    });
}

void AudioRuntime::kismet_play_sound(Object* op, const std::vector<Vec3>& offsets) {
    if (!op) return;
    Object* cue = obj_object(op, "PlaySound");
    if (!cue) {
        trace_line("audio f" + std::to_string(frame_) + " unsimulated PlaySound (no cue) " +
                   object_label(op));
        return;
    }
    float volume = obj_float(op, "VolumeMultiplier", 1.0f);
    const float pitch = obj_float(op, "PitchMultiplier", 1.0f);
    bool linked = false;
    std::vector<Object*> targets = sound_targets(op, &linked);
    // The linked actors only say that the sound has a place: a guard near the player speaks, or nobody.
    if (linked && op->cls->path() == "TdGame.SeqAct_TdPlaySoundOnRandomAI") {
        auto* speaker = me_sound_speaker(world_, op, world_.controller_list());
        if (!speaker) return;
        targets.assign(1, speaker);
    }
    if (options_.level_trace) {
        trace_line("level kismet op=" + object_label(op) + " cue=" + cue_label(cue) + " targets=" + std::to_string(targets.size()));
        for (Object* target : targets) {
            const Vec3 loc = target ? world_.get_vec(target,"Location") : Vec3{0,0,0};
            char line[2048];
            std::snprintf(line,sizeof line,"level target object=%s level=%s location=%.9g,%.9g,%.9g",
                target ? object_label(target).c_str() : "None",
                target && target->outer ? object_label(target->outer).c_str() : "None",
                double(loc.x),double(loc.y),double(loc.z));
            trace_line(line);
        }
    }
    const bool me = lk_.profile() == GameProfile::MirrorsEdge;
    if (me && linked && targets.empty()) return;
    // Mirror's Edge plays the cue once on each target (0125C030).
    if (targets.empty()) targets.push_back(nullptr);
    else if (!me) targets.resize(1);
    // The exact Engine.SeqAct_PlaySound instances are swapped by the shim to a
    // class without SeqAct_Latent, so this runtime owns their Finished output.
    // A subclass (AliceGame.SeqAct_Speak) keeps the shared Kismet wait and must
    // still fire its own Finished; only the sound is started here.
    Class* latent = lk_.find_class("Engine.SeqAct_Latent");
    const bool own_finished = !(latent && op->is_a(latent));
    const bool speaks = me && op->cls->path().rfind("TdGame.", 0) == 0;
    // 0125C300: a target is heard once at each linked offset. Without a target nothing reads them.
    const std::vector<Vec3> middle(1);
    for (Object* target : targets)
    for (const Vec3& beside : target && !offsets.empty() ? offsets : middle) {
        Vec3 loc = target ? world_.get_vec(target, "Location") : Vec3{};
        if (target && !offsets.empty()) {
            const Rot3 turn = world_.get_rot(target, "Rotation");
            loc = SoundPlace{false, false, beside}.place(loc, &turn);
        }
        const auto id = start_cue(cue, target, nullptr, own_finished && target == targets.front() && &beside == &(offsets.empty() ? middle : offsets).front() ? op : nullptr,
                                  target ? &loc : nullptr, volume, pitch, target != nullptr, false,
                                  "SeqAct_PlaySound", op, false, 10000.f);
        if (speaks) lower_for_speech(cue);
        if (!id || !me) continue;
        auto& b = bindings_.at(id);
        b.sound_action = op;
        b.beside = beside;
        if (target) {
            // The pooled component of the PC is attached to the target.
            b.follow_owner = true;
            b.occlusion.interval = obj_float(op, "OcclusionCheckInterval", 0.f);
            b.occlusion.level = obj_float(op, "OcclusionVolumeDuckLevel", 1.f);
            b.occlusion.high_level = obj_float(op, "OcclusionFilterDuckLevel", 1.f);
            b.occlusion.fade = obj_float(op, "OcclusionFadeTime", 0.f);
        }
        const float fade = obj_float(op, "FadeInTime", 0.f);
        if (fade > 0) mixer_.fade_in(id, fade, 1.f);
    }
}

void AudioRuntime::kismet_stop_sound(Object* op) {
    if (!op) return;
    const float fade = obj_float(op, "FadeOutTime", 0.f);
    std::vector<uint32_t> ids;
    if (lk_.profile() == GameProfile::MirrorsEdge) {
        // 0125C570 and PlayerController.Kismet_ClientStopSound: on each target the oldest sound of this cue, whoever
        // started it.
        auto* cue = obj_object(op, "PlaySound");
        bool linked = false;
        auto targets = sound_targets(op, &linked);
        if (!linked) targets.push_back(nullptr);
        for (auto* target : targets)
            for (const auto& [id, b] : bindings_)
                if (cue && b.cue == cue && b.owner == target && mixer_.playing(id)) {
                    ids.push_back(id);
                    break;
                }
    } else {
        for (const auto& item : bindings_)
            if (item.second.sound_action == op) ids.push_back(item.first);
    }
    for (auto id : ids) {
        if (fade > 0) mixer_.fade(id, fade, 0.f);
        else mixer_.stop(id);
    }
}

void AudioRuntime::start_level_music() {
    auto* package = world_.world_info()->package;
    if (!package || !mix_ || !checkpoint_music().empty()) return;
    Object* action = nullptr;
    auto* cue = resumed_music_track(lk_, world_, &action);
    if (!cue) return;
    // The action believes that its track plays, and later fades it.
    collect_music();
    music_start(action, cue, {0.f, 1.f, 0.f, 0.f});
}

void AudioRuntime::adjust_music(float duration, float level) {
    for (const auto& item : bindings_)
        if (item.second.sound_class == "Music" || item.second.sound_class == "GameMusic")
            mixer_.adjust_volume(item.first, duration, level);
}

std::string AudioRuntime::checkpoint_music() const {
    for (auto it = bindings_.rbegin(); it != bindings_.rend(); ++it)
        if ((it->second.sound_class == "GameMusic" || it->second.sound_class == "Music") &&
            mixer_.playing(it->first) && mixer_.instance_volume(it->first) > 0.f)
            return it->second.cue ? it->second.cue->path() : it->second.cue_label;
    return {};
}

void AudioRuntime::restore_checkpoint_music(Object* cue) {
    auto* type = lk_.find_class("Engine.SoundCue");
    if (cue && type && cue->is_a(type))
        start_cue(cue, nullptr, nullptr, nullptr, nullptr, 1.f, 1.f, false, false,
                  "CheckpointMusic");
}

void AudioRuntime::kismet_music(Object* op) {
    if (!op) return;
    Object* cue = nullptr;
    Property* mt = prop_of(op, "MusicTrack");
    const bool crossfade = !mt;
    if (crossfade) mt = prop_of(op, "NextTrackToPlay");
    if (mt && mt->pk == PropKind::Struct && op->props) {
        Struct* s = prop_struct_type(mt);
        Property* sc = s ? s->find_prop(names().make("TheSoundCue")) : nullptr;
        if (sc && (sc->pk == PropKind::Object || sc->pk == PropKind::Component))
            std::memcpy(&cue, op->props + mt->offset + sc->offset, sizeof cue);
    }
    if (!cue) {
        stop_group(names().make(lk_.profile() == GameProfile::MirrorsEdge ? "Music" : "GameMusic"), 0.f);
        return;
    }
    // CrossFadeMusicTracks fires its own Out link at activation.
    const uint32_t id = start_cue(cue, nullptr, nullptr, crossfade ? nullptr : op,
                                  nullptr, 1.0f, 1.0f, false, false,
                                  "SeqAct_PlayMusic");
    auto track_float = [&](const char* name, float fallback) {
        Struct* s = mt ? prop_struct_type(mt) : nullptr;
        const auto* base = op->props + mt->offset;
        auto* params = s ? s->find_prop(names().make("Params")) : nullptr;
        auto* nested = params && params->pk == PropKind::Struct ? prop_struct_type(params) : nullptr;
        auto* p = nested ? nested->find_prop(names().make(name)) : nullptr;
        if (p) base += params->offset;
        else if (s) p = s->find_prop(names().make(name));
        float value = fallback;
        if (p && p->pk == PropKind::Float)
            std::memcpy(&value, base + p->offset, sizeof value);
        return value;
    };
    // WorldInfo.UpdateMusicTrack -> sub_82783EB8 -> AudioComponent.FadeIn.
    mixer_.fade_in(id, track_float("FadeInTime", 0.f), track_float("FadeInVolumeLevel", 1.f));
}

void AudioRuntime::kismet_sound_mode(Object* op) {
    if (!op) return;
    Object* mode = obj_object(op, "SoundMode");
    set_sound_mode(mode ? object_label(mode) : std::string("None"));
}

void AudioRuntime::shutdown_output() {
    mixer_.shutdown_output();
    flush_output();
}

void AudioRuntime::set_output_sink(AudioMixer::OutputSink sink, AudioMixer::OutputReserve reserve,
                                   AudioMixer::OutputFinish finish) {
    if (ready_) mixer_.set_output_sink(std::move(sink), std::move(reserve), std::move(finish));
    else sink_ = std::move(sink);
}

void AudioRuntime::set_capture(bool on) {
    mixer_.set_capture(on);
    if (on) mixer_.clear_capture();
}

bool AudioRuntime::write_wav(const std::string& path) {
    flush_output();
    const std::vector<int16_t>& pcm = mixer_.captured();
    if (pcm.empty()) return false;
    return audio_write_wav_samples(path, pcm.data(), pcm.size() / 2, 48000, 2);
}

// ---------------------------------------------------------------------------
// Process-wide instance and host helpers
// ---------------------------------------------------------------------------
namespace {
std::unique_ptr<AudioRuntime> g_audio;
AudioRuntimeOptions g_options;
std::function<void(const int16_t*, size_t)> g_output_sink;
}  // namespace

void core_start_random(uint32_t counter) {
    core_natives_seed(counter);
    AudioRuntimeOptions::start_seed = counter;
}

void audio_set_options(const AudioRuntimeOptions& options) { g_options = options; }
const AudioRuntimeOptions& audio_options() { return g_options; }
std::shared_ptr<AudioPrefetch> start_audio_prefetch() {
    auto reads = AudioPrefetch::start(g_options.asset_dir);
    g_options.startup_reads = reads;
    return reads;
}
void audio_set_output_sink(std::function<void(const int16_t*, size_t)> sink) {
    g_output_sink = std::move(sink);
}
AudioRuntime* audio_instance() { return g_audio.get(); }

AudioRuntime* audio_instance(const Vm& vm) {
    return g_audio && &g_audio->vm() == &vm && &g_audio->world() == vm.world
               ? g_audio.get() : nullptr;
}

void release_world_audio(const World& world) {
    if (!g_audio || &g_audio->world() != &world) return;
    g_audio.reset();
    audio_clear_kismet_poll();
}

void register_audio_runtime(Vm& vm, World& world) {
    // Registration begins a new scenario. Keep the previous capture/summary
    // available until here, then retire its references to the old world/linker.
    g_audio.reset();
    g_audio = std::unique_ptr<AudioRuntime>(new AudioRuntime(vm.linker(), world, vm));
    if (g_output_sink) g_audio->set_output_sink(g_output_sink);
    std::string why;
    if (!g_audio->initialize(g_options, &why) && !why.empty())
        world.note_once("audio: " + why + " (sound is silent)");
}

void audio_tick(float dt, bool paused) {
    if (g_audio) g_audio->tick(dt, paused);
    if (!paused && g_audio && g_audio->needs_kismet_poll()) audio_poll_kismet();
}

void audio_play_on(float dt) {
    if (g_audio) g_audio->play_on(dt);
}

void audio_remove_level(const World& world, const ObjectSet& removed) {
    if (g_audio && g_audio->owns_world(world)) {
        g_audio->remove_level(removed);
        audio_forget_native_objects(removed);
    }
}

size_t audio_release_waves(const World& world, const std::unordered_set<std::string>& left) {
    return g_audio && g_audio->owns_world(world) ? g_audio->release_waves(left) : 0;
}

bool audio_output_rests(const World& world) {
    return !g_audio || !g_audio->owns_world(world) || g_audio->output_rests();
}

void audio_visit_objects(const World& world, const std::function<void(Object*)>& visit) {
    if (g_audio && g_audio->owns_world(world)) g_audio->visit_objects(visit);
}

void audio_collect_dead(const World& world, const std::function<bool(Object*)>& dead) {
    if (g_audio && g_audio->owns_world(world)) g_audio->collect_dead(dead);
}

void audio_shutdown_output() {
    if (g_audio) g_audio->shutdown_output();
}

void audio_print_trace() {
    if (!g_audio) return;
    g_audio->flush_output();
    for (const std::string& line : g_audio->trace_lines()) std::printf("%s\n", line.c_str());
}

bool audio_write_wav(const std::string& path) {
    if (!g_audio) return false;
    return g_audio->write_wav(path);
}

bool audio_wav_stats(const std::string& path, AudioWavStats* out, std::string* error) {
    if (!out) return false;
    std::vector<int16_t> samples;
    int rate = 0, channels = 0;
    if (!audio_read_wav(path, &samples, &rate, &channels, error)) return false;
    *out = AudioWavStats();
    out->rate = rate;
    out->channels = channels;
    out->frames = uint32_t(channels > 0 ? samples.size() / size_t(channels) : 0);
    out->seconds = rate > 0 ? double(out->frames) / double(rate) : 0.0;
    int peak = 0;
    const size_t per_second = rate > 0 ? size_t(rate) : 1;
    size_t at = 0;
    while (at < samples.size()) {
        const size_t end = std::min(samples.size(), at + per_second * size_t(std::max(1, channels)));
        double s = 0;
        for (size_t i = at; i < end; ++i) {
            const int v = samples[i];
            s += double(v) * double(v);
            if (std::abs(v) > peak) peak = std::abs(v);
        }
        out->rms_per_second.push_back(
            end > at ? std::sqrt(s / double(end - at)) / 32768.0 : 0.0);
        at = end;
    }
    double s = 0;
    for (int16_t v : samples) s += double(v) * double(v);
    out->rms = samples.empty() ? 0.0 : std::sqrt(s / double(samples.size())) / 32768.0;
    out->peak = double(peak) / 32768.0;
    out->silent = out->peak < 1.0 / 32768.0;
    return true;
}

// WAV helpers
// ---------------------------------------------------------------------------
namespace {
void put_le16(std::FILE* f, uint16_t v) {
    uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)};
    std::fwrite(b, 1, 2, f);
}
void put_le32(std::FILE* f, uint32_t v) {
    uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
    std::fwrite(b, 1, 4, f);
}
bool read_exact(std::FILE* f, void* p, size_t n) { return std::fread(p, 1, n, f) == n; }
}  // namespace

bool audio_write_wav_samples(const std::string& path, const int16_t* samples, size_t frames,
                            int rate, int channels) {
    if (path.empty() || !samples) return false;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t data_bytes = uint32_t(frames * size_t(channels) * 2);
    std::fwrite("RIFF", 1, 4, f);
    put_le32(f, 36 + data_bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16);
    put_le16(f, 1);
    put_le16(f, uint16_t(channels));
    put_le32(f, uint32_t(rate));
    put_le32(f, uint32_t(rate * channels * 2));
    put_le16(f, uint16_t(channels * 2));
    put_le16(f, 16);
    std::fwrite("data", 1, 4, f);
    put_le32(f, data_bytes);
    std::fwrite(samples, 2, frames * size_t(channels), f);
    std::fclose(f);
    return true;
}

bool audio_read_wav(const std::string& path, std::vector<int16_t>* samples, int* rate,
                    int* channels, std::string* error) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    char hdr[12];
    if (!read_exact(f, hdr, 12) || std::memcmp(hdr, "RIFF", 4) || std::memcmp(hdr + 8, "WAVE", 4)) {
        std::fclose(f);
        if (error) *error = "not a RIFF/WAVE file";
        return false;
    }
    int fmt = 0, ch = 0, bits = 0;
    uint32_t rate_v = 0;
    std::vector<int16_t> data;
    for (;;) {
        char id[4];
        uint8_t szb[4];
        if (!read_exact(f, id, 4) || !read_exact(f, szb, 4)) break;
        const uint32_t sz = uint32_t(szb[0]) | uint32_t(szb[1]) << 8 | uint32_t(szb[2]) << 16 |
                            uint32_t(szb[3]) << 24;
        if (!std::memcmp(id, "fmt ", 4)) {
            uint8_t b[16];
            if (sz < 16 || !read_exact(f, b, 16)) break;
            fmt = b[0] | b[1] << 8;
            ch = b[2] | b[3] << 8;
            rate_v = uint32_t(b[4]) | uint32_t(b[5]) << 8 | uint32_t(b[6]) << 16 |
                     uint32_t(b[7]) << 24;
            bits = b[14] | b[15] << 8;
            if (sz > 16) std::fseek(f, long(sz - 16), SEEK_CUR);
        } else if (!std::memcmp(id, "data", 4)) {
            data.resize(sz / 2);
            if (std::fread(data.data(), 2, data.size(), f) != data.size()) break;
        } else {
            std::fseek(f, long(sz + (sz & 1)), SEEK_CUR);
        }
    }
    std::fclose(f);
    if (fmt != 1 || bits != 16 || ch <= 0) {
        if (error) *error = "expected 16-bit PCM";
        return false;
    }
    *samples = std::move(data);
    if (rate) *rate = int(rate_v);
    if (channels) *channels = ch;
    return true;
}


void AudioRuntime::visit_objects(const std::function<void(Object*)>& visit) const {
    for (const auto& [id, b] : bindings_)
        for (auto* o : {b.cue, b.component, b.op, b.sound_action, b.owner}) if (o) visit(o);
    // A looping ambient sound sleeps between two voices.
    for (const auto& [component, state] : components_)
        if (state.instance || state.ambient_pending || !state.cycles.empty()) visit(component);
}

bool dead_sounds_stay = std::getenv("ME_DEAD_SOUNDS_STAY") != nullptr;

// A component counts as destroyed when its Outer does (0x010f4350). Its end
// stops the voice at once, without a fade: 0x00b70790, 0x00b6f130, 0x00b6b490,
// then alSourceStop at 0x010da5d0.
// Actor.PlaySound is another matter. HearSound (0x00ef4480) takes a pooled
// component, which GetPooledAudioComponent (0x00ef6a79) makes without an actor
// and the player controller holds. The end of the actor only takes it off that
// component (0x00b707d4), and the sound goes on.
void AudioRuntime::collect_dead(const std::function<bool(Object*)>& dead) {
    std::vector<Object*> components;
    for (const auto& [object, state] : components_) {
        const bool sleeps = state.ambient_pending || !state.cycles.empty();
        const bool goes = state.instance && !dead_sounds_stay && !state.pooled;
        if ((sleeps || goes || mixer_.endless(state.instance)) && dead(object)) components.push_back(object);
    }
    std::vector<uint32_t> sounds;
    if (!dead_sounds_stay) for (auto& [id, b] : bindings_) {
        if (b.component || !b.owner || b.tie == SoundTie::Unknown || !dead(b.owner)) continue;
        if (b.tie == SoundTie::Part) sounds.push_back(id);
        else b.owner = nullptr;
    }
    const auto cut = [&](uint32_t id) {
        auto it = bindings_.find(id);
        if (it == bindings_.end()) return;
        char line[512];
        std::snprintf(line, sizeof line, "audio f%d cut with its actor cue=%s left=%.2f", frame_,
                      it->second.cue_label.c_str(), double(mixer_.seconds_left(id)));
        trace_line(line);
        if (destroy_check) std::fprintf(stderr, "%s\n", line);
    };
    for (auto* object : components) { cut(components_.at(object).instance); component_stop(object); }
    for (uint32_t id : sounds) { cut(id); mixer_.stop(id); }
}

void AudioRuntime::remove_level(const ObjectSet& removed) {
    ranged_ambients_.erase(std::remove_if(ranged_ambients_.begin(), ranged_ambients_.end(),
        [&](const auto& ranged) {
            auto* comp = ranged.component;
            auto& state = *ranged.state;
            if (!removed.count(comp) && !removed.count(state.owner) && !removed.count(state.cue))
                return false;
            stop_cycles(state);
            end_voice(state.cue, comp, 0);
            return true;
        }), ranged_ambients_.end());
    music_level_leaves(removed);
    std::vector<uint32_t> stop;
    for (auto& kv : bindings_) {
        auto& b = kv.second;
        if (music_plays_on(kv.first)) {
            if (removed.count(b.cue)) b.cue = nullptr;
            continue;
        }
        if (removed.count(b.cue) || removed.count(b.component) || removed.count(b.op) ||
            removed.count(b.sound_action) || removed.count(b.owner)) {
            b.op = nullptr; // unloading must never fire a stopped output into this sequence
            stop.push_back(kv.first);
        }
    }
    for (uint32_t id : stop) { mixer_.stop(id); stop_binding(id, false); }
    for (auto it = components_.begin(); it != components_.end(); ) {
        if (removed.count(it->first)) it = components_.erase(it);
        else {
            auto& c = it->second;
            if (removed.count(c.cue)) c.cue = nullptr;
            if (removed.count(c.owner)) c.owner = nullptr;
            for (auto& kv : c.wave_parameters) if (removed.count(kv.second)) kv.second = nullptr;
            ++it;
        }
    }
    erase_keys(cues_, removed);
    if (caption_observer_) caption_observer_(mixer_, world_.kismet());
    scanned_ambients_ = false;
}

}  // namespace amr
