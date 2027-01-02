// Audio runtime: cue graph evaluation, voices, the software mixer and the
// native surface the game's scripts call. The first level's 355 SoundCues are
// read from the live linked objects (the same tagged fields the converter
// reads), and the samples come from the converted files under
// ../amr-data/vita-audio (audio-manifest.txt). The mixer is platform-neutral:
// the host records its output to a WAV, the Vita app pushes it to
// src/vita/audio_out.cpp.
//
// Determinism: every random choice (SoundNodeRandom, SoundNodeModulator,
// SoundNodeDelay) uses the runtime's own integer generator, seeded once, so
// the host and the ARM build produce the same decisions and the same
// --audio-trace lines.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "audio_data.h"
#include "audio_echo.h"
#include "audio_limit.h"
#include "audio_prefetch.h"
#include "audio_stream.h"
#include "scripted_sound.h"
#include "vm.h"
#include "zone_ambience.h"

namespace amr {

class Linker;
class World;
class Kismet;
class Vm;
class ObjectSet;
struct Object;

// One resolved wave leaf of a cue graph.
struct AudioLeaf {
    std::string asset_key;
    float volume = 1.0f;
    float pitch = 1.0f;
    double delay = 0.0;          // seconds after the instance starts
    int ambient_cycle = -1;      // delay/slot node to revisit after playback
    uint32_t loop_count = 1;     // 0 = indefinitely
    bool spatial = true;
    bool attenuate = true;
    float radius_min = 1.0f;
    float radius_max = 100000.0f;
    float db_at_max = -60.0f;
    int distance_model = 0;
    bool low_pass = false;       // the high tones fall between the next two
    float lpf_radius_min = 0.0f;
    float lpf_radius_max = 0.0f;
    std::vector<SoundFalloff> outer;  // of the attenuation nodes above the last one
    std::vector<AudioVelocity> velocity;
    SoundLeafNodes nodes;
    bool waits = false;          // SoundNodeAmbient: without a channel it goes on unheard, any other wave ends
    int round = -1;              // the loop that starts this part of the cue again, or none
    SoundFalloff falloff() const {
        return {attenuate, radius_min, radius_max, db_at_max, distance_model, low_pass, lpf_radius_min, lpf_radius_max};
    }
    bool looping() const { return loop_count == 0 || loop_count > 1; }
};

// Name-table indices and notify array index captured on the game thread.
// (instance, leaf) joins to Event::wave without touching strings in render.
struct AudioMarker {
    uint32_t sequence = 0, bone = 0;
    uint8_t key = 0;
};

struct AudioContact {
    uint32_t sequence, bone, instance;
    int16_t pan;                    // signed direction x 32767
    uint16_t distance16;            // world units x 16
    uint16_t attenuation, gain;     // Q15, gain includes peak envelope and master
    uint16_t rms[2], peak[2];       // PCM16 units, before summation
    uint8_t key, leaf, steals, underruns; // saturating counters
};
static_assert(sizeof(AudioContact) == 32);

// Optional caller-owned SPSC. Install before playback and retain through
// shutdown. Drop newest on overflow so unread records are never overwritten.
template<class Row> class AudioRowRing {
public:
    static constexpr uint32_t capacity = 128;
    bool pop(Row& out) {
        const auto n = read_.load(std::memory_order_relaxed);
        if (n == write_.load(std::memory_order_acquire)) return false;
        out = rows_[n % capacity];
        read_.store(n + 1, std::memory_order_release);
        return true;
    }
    void push(const Row& row) {
        const auto n = write_.load(std::memory_order_relaxed);
        if (n - read_.load(std::memory_order_acquire) == capacity) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        rows_[n % capacity] = row;
        write_.store(n + 1, std::memory_order_release);
    }
    uint32_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

private:
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    Row rows_[capacity];
    std::atomic<uint32_t> read_{0}, write_{0}, dropped_{0};
};
class AudioContactRing : public AudioRowRing<AudioContact> {};

// The first block of a voice that is not silent after every gain. A voice that nobody can hear has none.
struct AudioHeard {
    uint32_t instance;
    float energy;  // RMS of the louder channel, PCM16 units, before summation
};
class AudioHeardRing : public AudioRowRing<AudioHeard> {};

struct AudioPlan {
    std::vector<AudioLeaf> leaves;
    bool pc_audio = false;
    uint8_t group_index = 0;
    float group_max_distance = 0.f;
    AudioMarker marker;
    bool always = false;   // bAlwaysPlay: before the others when channels are short
    bool endless = false;  // bUberAlwaysPlay: never ends without a channel, and has its place in the ranking also in silence
    bool remains = false;  // bShouldRemainActiveIfDropped: does not end without a channel
    // A loop with something to draw below it. When all its waves have ended, that part starts again, with new draws
    // (00B7FE50, 00B7FD90). `above` is what the nodes over the loop gave: it stays.
    struct Round { int node; AudioLeaf above; };
    std::vector<Round> rounds;
    std::vector<SoundDuck> ducks;  // what the cue asks of the other sounds when it starts
    double duration = 0.0;  // longest leaf path, seconds; 0 = infinite/unknown
};

using AudioAssetLookup =
    std::function<const AudioAsset*(const std::string& package, const std::string& object)>;

// Small deterministic generator (splitmix64). Integer arithmetic only, so the
// host and the Vita produce the same stream.
class AudioRandom {
public:
    explicit AudioRandom(uint64_t seed = 0x9E3779B97F4A7C15ull) : state_(seed) {}
    uint64_t next();
    // [0,1) with 24 bits of mantissa.
    float uniform();
    float range(float lo, float hi);
    int weighted(const std::vector<float>& weights, const std::vector<uint8_t>* used,
                 std::vector<uint8_t>* next_used);

private:
    uint64_t state_;
};

// What the nodes of Mirror's Edge ask of the place where a sound starts.
struct SoundStart {
    int side = 0;          // vType of the TdReverbVolume there, 0 without one (0122B7D0)
    float distance = 0.f;  // to the listener (0122AF51)
};

// Of the random nodes of a cue, by the number of the node.
using AudioRandomUsed = std::map<int, SoundRandomMemory>;

// Builds the leaf plan of one cue. `used` is the state of the cue for
// bRandomizeWithoutReplacement (null when not needed); `rng` is consumed in a
// fixed node order. Returns false only for a malformed node graph.
bool audio_plan_build(const AudioCueInfo& cue, const AudioAssetLookup& lookup, AudioRandom* rng,
                      AudioRandomUsed* used, AudioPlan* out, std::string* why, SoundStart start = {});
// The next turn of one loop of that cue.
bool audio_plan_round(const AudioCueInfo& cue, const AudioPlan::Round& round, const AudioAssetLookup& lookup, AudioRandom* rng,
                      AudioRandomUsed* used, AudioPlan* out, SoundStart start = {});

// Component-level 2D playback suppresses both attenuation and panning. A
// SoundNode's bSpatialize=false alone only suppresses panning.
void audio_plan_allow_spatialization(AudioPlan* plan, bool allow);

// own_sounds.flag, ME_OWN_SOUNDS turn it on: each placed sound is its own, and the 32 loudest waves have the channels, as on the PC.
// Off until its cost on the console is measured: the placed sounds of a prefab are one sound, and the 33rd stops an old one.
extern bool own_sounds;
// Trial switch of the console: distant sounds keep their high tones, as before.
extern bool sound_far_tones_stay;
// The same for the places: no echo.
extern bool sound_no_echo;

// The mixer consumes AudioPlan leaves and produces stereo s16 at 48 kHz.
struct AudioSubtitlePolicy {
    float priority = 1.f;
    bool suppressed = false;
};

class AudioMixer {
public:
#ifdef AMR_TEST_SWITCHES
    inline static uint64_t frames_by_loop[4]{};  // short, vorbis, fading, muffled
    const std::vector<float>& mixed(bool right) const { return right ? mix_r_ : mix_l_; }
#endif
    struct Event {
        enum class Kind { Start, Finish, Stop } kind = Kind::Start;
        uint32_t instance = 0;
        int leaf = -1;
        std::string cue;
        std::string package;
        AudioSubtitlePolicy subtitle;
        std::string wave;      // asset object path for the trace
        float volume = 0.0f;   // base gain at the start, after cue/class volumes
        double duration = 0.0; // leaf duration, seconds
        bool spatial = true;
        bool dropped = false;  // Finish: louder waves have all the channels, and the loop above it never turns again
    };
    struct Caption {
        uint32_t instance = 0;
        int leaf = -1;
        float priority = 0, position = 0, remaining = 0;
        uint32_t flags = 0;
        std::string_view text, key;
    };
    // Read the game-side source cursors only. No output-worker access.
    Caption caption() const;
    uint32_t first_caption_instance() const { return first_caption_instance_; }
    void invalidate_captions() { first_caption_instance_ = next_instance_; }
    const AudioCaptions& captions() const { return captions_; }
    bool load_captions(const std::string& path);
    struct Stats {
        int instances_started = 0;
        int instances_finished = 0;
        int voices_started = 0;
        int voices_finished = 0;
        int voices_stopped = 0;
        int voice_steals = 0;
        int dropped = 0;  // waves that ended without a channel
        int max_active = 0;
        uint64_t frames = 0;
        double mix_ms = 0.0;
        // Vorbis cost split: decoded blocks, the source frames they carried,
        // the decoder's CPU time (the thread's own CPU time on the host,
        // process CPU time on the Vita) and the CPU time of the voice loop.
        // The counts are exact and deterministic; the times are not.
        uint64_t vorbis_refills = 0;
        uint64_t vorbis_frames = 0;
        double vorbis_decode_ms = 0.0;
        double vorbis_render_ms = 0.0;
        // Blocks the mixer had to decode itself because the queue was empty.
        uint64_t vorbis_inline = 0;
        // Output frames a voice was asked for, and how many of them a zero-gain
        // voice skipped (the mixer still advanced its cursor and its frame
        // count, so the audio and the events are unchanged).
        uint64_t voice_frames = 0;
        uint64_t silent_frames = 0;
        uint64_t ima_blocks = 0;
        // Mixer CPU time (not wall time): the frame-budget number when the
        // host or the console is busy with something else.
        double mix_cpu_ms = 0.0;
        bool output_failed = false;
        bool output_threaded = false;
        size_t output_queue_high_water = 0;
        uint64_t output_run_clocks = 0;
        size_t encoded_bytes = 0;
        size_t rest_bytes = 0;  // of those, read because the wave played
        int assets_resident = 0;
        int vorbis_streams = 0;
        // Voices that waited for their data, and for how long. Only the sound
        // is late: the game side of the mixer never looks at the data.
        uint64_t late_voices = 0, late_frames = 0, late_worst = 0;
    };
    struct Late {
        std::string wave;
        uint32_t frames = 0;
        bool start = true;  // false: a gap in a sound that already played
    };
    // Since the last call. Never waits for the mix.
    std::vector<Late> take_late();

    AudioMixer();
    ~AudioMixer();

    void set_timing(bool enabled) { timing_ = enabled; }
    void set_output_rate(int rate) { rate_ = rate > 0 ? rate : 48000; }
    int output_rate() const { return rate_; }
    void set_max_voices(int n) { max_voices_ = n > 0 ? n : 32; }
    // How many waves sound at once, the loudest first (UAudioDevice 0x00b70200). 0: all that play.
    void set_channels(int n) { channels_ = n; }
    int without_channel() const { return without_channel_; }
    void set_seed(uint64_t seed) { rng_ = AudioRandom(seed); }
    void set_sound_class_volume(const std::string& name, float volume);
    float sound_class_volume(const std::string& name) const;
    void set_master_volume(float volume) { master_ = volume; }
    float master_volume() const { return master_; }
    void set_level_sink(std::function<void(const std::string&)> sink) { level_sink_ = std::move(sink); }

    // Adds an asset; `encoded` must stay with the mixer (it moves it).
    void add_asset(const AudioAsset& asset, std::vector<uint8_t> encoded = {});
    void add_asset(const AudioAsset& asset, std::shared_ptr<AudioWave> wave, size_t bytes);
    // Reads on a thread of its own what is not in memory at the first request.
    // Call after configure_output. `wait`: the mix stands still for the data
    // (the same samples on every host run) instead of starting the voice late.
    bool start_feed(bool wait);
    AudioFeed* feed() const { return feed_.get(); }
    bool has_asset(const std::string& key) const;
    bool on_its_way(const std::string& key) const;  // asked for, and its first part is not read yet
    // Frees the encoded data that `keep` refuses and that no voice reads, and
    // reports each key. Call between ticks. Returns the bytes freed.
    bool output_rests() const;  // the output thread has nothing to do
    size_t release_assets(const std::function<bool(const AudioAsset&)>& keep,
                          const std::function<void(const std::string&)>& freed);
    const AudioBank* bank() const { return bank_.get(); }
    void set_bank(std::shared_ptr<AudioBank> bank) { bank_ = std::move(bank); }
    size_t encoded_bytes() const;
    std::unordered_set<uint64_t> payloads() const;  // of the resident waves
    bool prefetch_finished() const;

    // Starts a plan at `source` (null = 2D). `cue` is the trace label.
    uint32_t play(const AudioPlan& plan, const std::string& cue, const std::string& sound_class,
                  const Vec3* source, float volume = 1.0f, float pitch = 1.0f, bool ui = false,
                  bool ambient = false, AudioSubtitlePolicy subtitle = {});
    // More voices for a sound that plays, with the numbers `leaves`. A voice that has ended gives up its number.
    bool add(uint32_t instance, const AudioPlan& plan, const std::vector<int>& leaves);
    void end_rounds(uint32_t instance);  // no more of them: the sound ends with the voices it has
    bool playing(uint32_t instance) const;
    // Plays until somebody stops it.
    bool endless(uint32_t instance) const;
    float seconds_left(uint32_t instance) const;  // of its longest voice, one pass of a loop
    void stop(uint32_t instance);
    void fade(uint32_t instance, float duration, float target_volume);
    void fade_in(uint32_t instance, float duration, float target_volume);
    void adjust_volume(uint32_t instance, float duration, float target_volume);
    // `high`: what is left of the high tones, 1 for all.
    void modulate(uint32_t instance, int leaf, float gain, float pitch, float high = 1.f);
    float instance_volume(uint32_t instance) const;

    void set_listener(const Vec3& position, float yaw_radians, float pitch_radians, float roll_radians = 0);
    // Configure before playback. The caller owns the ring through shutdown.
    void set_heard(AudioHeardRing* ring) { heard_ = ring; }
    void set_contacts(AudioContactRing* ring, uint64_t (*underruns)() = nullptr) {
        contacts_ = ring;
        underruns_ = underruns;
    }
    void clear_listener();
    // The echo of the place where the listener is, and a bit for every group of sounds that never echoes.
    void set_place(const EchoValues& values, uint32_t dry_groups) { place_ = values, dry_groups_ = dry_groups; }
    const EchoValues& place() const { return place_; }

    // Renders the next dt worth of frames into `block()` (stereo interleaved).
    void tick(float dt, bool paused = false);
    const std::vector<int16_t>& block() const { return block_; }
    size_t block_frames() const { return block_frames_; }

    using OutputSink = std::function<void(const int16_t*, size_t)>;
    // Call before playback. Inline and threaded output use the same commands.
    bool configure_output(bool threaded, OutputSink sink);
    // The output keeps the ticks and mixes nothing until it is let go. flush_output lets go too.
    void hold_output(bool on);
    void flush_output();
    void shutdown_output();
    // Extra frames to mix with a tick of `frames`, while later ticks of `waiting` frames are already there.
    using OutputReserve = std::function<uint32_t(uint32_t frames, uint32_t waiting)>;
    // Paired with a non-idle reserve, even if the block throws before reaching the sink.
    using OutputFinish = std::function<void()>;
    void set_output_sink(OutputSink sink, OutputReserve reserve = {}, OutputFinish finish = {});
    void set_capture(bool on);
    const std::vector<int16_t>& captured() const;
    void clear_capture();

    const Stats& stats() const { return stats_; }
    void set_event_sink(std::function<void(const Event&)> sink) { events_ = std::move(sink); }

private:
    struct Asset {
        AudioAsset info;
        AudioCaptions::Track track;
        std::shared_ptr<AudioWave> wave;
        size_t bytes = 0;  // of the wave in encoded_bytes, also while it is read
    };
    size_t let_go(const Asset& asset);  // the bytes that nobody holds any more
    enum class Encoded : uint8_t { Ready, Wait, Failed };
    struct VorbisState;
    struct Voice {
        uint32_t instance = 0;
        int leaf = -1;
        std::string asset_key;
        const Asset* asset = nullptr;
        int channels = 0;
        uint32_t frames = 0;
        bool is_ima = false;
        bool pc_audio = false;
        uint8_t group_index = 0;
        float group_max_distance = 0.f;
        float volume = 1.0f;
        float pitch = 1.0f;
        double delay = 0.0;
        double cursor = 0.0;   // source sample frame, fractional
        double step = 1.0;
        uint32_t loop_begin = 0;
        uint32_t loop_end = 0;
        uint32_t loops_left = 1;  // 0 = infinite
        bool started = false;
        bool finished = false;
        bool spatial = true;
        SoundFalloff falloff{true, 1, 100000, -60};
        std::vector<SoundFalloff> outer;
        Vec3 source{0, 0, 0};
        bool has_source = false;
        float fade_from = 1, fade_to = 1, fade_time = 0, fade_t = 0;
        float base_gain = 1, velocity_gain = 1;
        float high = 1;           // what is left of the high tones
        bool muffled = false;     // the filter ran in the last block
        float low[2] = {};        // its memory
        // IMA block cache: one 512-frame block decoded on demand.
        uint32_t block_index = UINT32_MAX;
        std::vector<int16_t> block;
        // The encoded block after it, for the interpolation across the edge.
        const uint8_t* next_block = nullptr;
        size_t next_stride = 0;
        std::shared_ptr<AudioStream> stream;  // output side, long waves only
        uint64_t held = 0, held_told = 0;     // output frames without data
        VorbisState* vorbis = nullptr;
        std::vector<float> vbuf;
        std::vector<float> vprevious;  // last frame before a lookahead refill
        double vprevious_frame = -1.0;
        double vstart = 0.0;   // absolute source frame at vbuf[0]
        double vpos = 0.0;     // next source frame the decoder will return
        size_t vbuf_frames = 0;
        bool vorbis_eof = false;
        uint64_t frames_played = 0;
        bool heard = false;
        bool channel = true;   // false: it goes on, but nobody hears it
        bool always = false, waits = false, endless = false;
    };
    struct Instance {
        AudioMarker marker;
        bool ui = false;
        int priority = 0;
        AudioSubtitlePolicy subtitle;
        std::string cue;
        std::string sound_class;
        std::vector<Voice> voices;
        bool finished = false;
        bool rounds = false;      // goes on without a voice until somebody stops it
        float volume = 1.0f;
        float start_volume = 1.0f;
        float pitch = 1.0f;
    };

    struct Output;
    uint32_t frames_for_dt(float dt, bool paused);
    void tick_frames(uint32_t frames, bool paused);
    size_t skip_delay(Voice& v, size_t frames) const;
    void choose_channels();
    void set_channel(uint32_t instance, int leaf, bool on, bool end);
    std::vector<std::pair<float, Voice*>> ranked_;
    void advance_voice(Voice& v, size_t frames);
    void voice_event(Voice& v, Event::Kind kind, bool dropped = false);
    Voice make_voice(const AudioLeaf& leaf, const AudioPlan& plan, const Asset* asset, const Instance& inst) const;
    void prepare_output(Voice& v);
    void take_voices(uint32_t instance, std::vector<Voice>& voices);
    static bool goes_on(const Instance& inst);
    // `echo`: what the place gets of the voice, null for nothing.
    void render_voice(Voice& v, float* out_l, float* out_r, float* echo, size_t frames);
    Encoded encoded_block(Voice& v, uint32_t block, uint32_t current, const uint8_t** data, size_t* stride);
    Encoded try_block(Voice& v, uint32_t frame);
    Encoded ensure_block(Voice& v, uint32_t frame);
    void hold(Voice& v, size_t frames);
    // The game ended this instance. A late voice plays its rest.
    void end(uint32_t instance);
    bool ensure_vorbis(Voice& v, double frame);
    bool open_vorbis(Voice& v, const std::string& path);
    void close_vorbis(Voice& v);
    float distance_of(const Voice& v) const;  // negative without a place
    float distance_gain(const Voice& v) const;
    float distance_high(const Voice& v) const;
    float pan_of(const Voice& v) const;
    void emit(const Event& e);

    std::function<void(const std::string&)> level_sink_;
    bool timing_ = true;
    int rate_ = 48000;
    int max_voices_ = 32;
    int channels_ = 0;
    int without_channel_ = 0;
    float master_ = 1.0f;
    double sample_accum_ = 0.0, pause_sample_accum_ = 0.0;
    uint64_t frame_counter_ = 0;
    AudioRandom rng_;
    friend class AudioRuntime;
    AudioContactRing* contacts_ = nullptr;
    AudioHeardRing* heard_ = nullptr;
    uint64_t (*underruns_)() = nullptr;
    // `leaf` is one wave of the sound, -1 all of them.
    void move_source(uint32_t instance, const Vec3& location, int leaf = -1);
    AudioCaptions captions_;
    std::shared_ptr<AudioBank> bank_;
    std::vector<std::shared_ptr<AudioPrefetch>> warm_;
    std::shared_ptr<AudioFeed> feed_;
    bool wait_for_data_ = false;
    std::vector<Late> late_;
    std::map<std::string, const Asset*> assets_;
    // Immutable assets outlive every queued or playing voice. Only the game
    // thread accesses the registry; the mixer reads the published assets.
    std::vector<std::unique_ptr<const Asset>> asset_storage_;
    std::map<uint32_t, Instance> instances_;
    uint32_t next_instance_ = 1, first_caption_instance_ = 1;
    std::map<std::string, float> class_volume_;
    std::vector<int16_t> block_;
    size_t block_frames_ = 0;
    // Per-tick mix scratch, kept across ticks so a tick does not allocate.
    std::vector<float> mix_l_, mix_r_;
    bool capture_ = false;
    std::vector<int16_t> captured_;
    Stats stats_;
    std::function<void(const Event&)> events_;
    std::vector<Event> pending_;
    std::vector<uint32_t> done_;
    std::unique_ptr<Output> output_;
    bool inline_vorbis_ = false;
    bool in_tick_ = false;
    Vec3 listener_{0, 0, 0};
    float listener_yaw_ = 0;
    float listener_pitch_ = 0;
    float listener_roll_ = 0;
    Vec3 listener_right_{0, 1, 0};
    AudioGroups::Gains group_gains_{}, group_high_{};
    EchoValues place_;             // where the listener is
    uint32_t dry_groups_ = 0;      // the groups that never echo
    std::unique_ptr<Echo> echo_;   // made for the first place that has one
    std::vector<float> to_echo_;
    bool have_listener_ = false;
};

// ---------------------------------------------------------------------------
// World-facing runtime
// ---------------------------------------------------------------------------

struct AudioRuntimeOptions {
    std::string asset_dir;    // directory holding audio-manifest.txt
    std::string menus;        // the folder of the bank of the menus, beside the one of asset_dir: it can be missing
    std::string captions;     // the audio.vst of another language than the voices; else the one of asset_dir
    uint32_t seed = next_seed();
    // On the PC rand() runs on from level to level (0x00b101ad). Here every level has its own mixer, so once a
    // program has given a seed each mixer takes the next one. Without a seed each starts the same, for the tests.
    inline static std::optional<uint32_t> start_seed;
    static uint32_t next_seed() {
        if (!start_seed) return 0x51ED2701u;
        return *start_seed = *start_seed * 1664525u + 1013904223u;
    }
    int max_voices = 32;
    bool trace = false;
    bool level_trace = false;
    bool listener_override = false;
    Vec3 listener_position{0, 0, 0};
    bool mix = true;
    bool timing = true;
    bool threaded = false;
    // A sound whose data is not there: the mix waits for it, so that every run
    // gives the same samples, or the voice starts late. The game never waits.
#ifdef __vita__
    bool wait_for_sound = false;
#else
    inline static bool host_waits = true;  // false: a late sound starts late here too
    bool wait_for_sound = host_waits;
#endif
    // Host diagnostic: play this cue at this frame (empty = none).
    std::string test_cue;
    int test_frame = -1;
    bool test_request = false;  // host: activate the first SeqAct_PlaySound at test_frame
    bool capture = false;  // host: keep the mixed blocks for write_wav
    AudioHeardRing* heard = nullptr;       // first audible block per leaf
    AudioContactRing* contacts = nullptr;  // first rendered block per leaf, including non-notify voices
    uint64_t (*underruns)() = nullptr;
    std::weak_ptr<AudioPrefetch> startup_reads;  // owned by the scenario caller
};

struct AudioRuntimeStats {
    int cues = 0;
    int cue_nodes = 0;
    int assets = 0;
    int ambient_started = 0;
    int requests = 0;
    int finishes = 0;
    int limited = 0;  // stopped by the limit of their cue
    int stops = 0;
    int native_calls = 0;
    uint64_t frames = 0;
    double mix_ms = 0.0;
    uint64_t vorbis_refills = 0;
    uint64_t vorbis_frames = 0;
    double vorbis_decode_ms = 0.0;
    double vorbis_render_ms = 0.0;
    uint64_t vorbis_inline = 0;
    uint64_t voice_frames = 0;
    uint64_t silent_frames = 0;
    uint64_t ima_blocks = 0;
    double mix_cpu_ms = 0.0;
    bool output_failed = false;
    bool output_threaded = false;
    size_t output_queue_high_water = 0;
    uint64_t output_run_clocks = 0;
    size_t encoded_bytes = 0;
    int assets_resident = 0;
    int vorbis_streams = 0;
    int bank_fallback_reads = 0;
    int game_thread_reads = 0;  // of those, the ones that the tick waited for
    uint64_t late_voices = 0, late_frames = 0, late_worst = 0;
    int bank_opens = 0;
    int errors = 0;
};

// A/B control: the sound of a collected actor plays to its end and holds the actor. dead_sounds_stay.flag
extern bool dead_sounds_stay;

// Whose the component is that the PC makes for a sound with an actor.
enum class SoundTie : uint8_t {
    Unknown,  // not read in the PC game: the sound goes on and holds the actor
    Part,     // the actor's: it goes with the actor
    Loose,    // nobody's: the sound goes on without the actor
};

// The cue of TdAnimNotify_CharacterSound (012126c0, 012b5e30), or nothing for a pawn that no player controls. A breath has two
// cues, in and out, which take turns. The other sounds have one.
Object* me_character_cue(World& world, Object* owner, Object* notify);
// The sound of a clip moves with the actor, and does not stay where it began.
bool me_notify_follows(World& world, Object* notify);
// UAnimNotify_Sound::Notify gives every sound of a clip this priority (00d0841c). A character sound (012126c0) keeps 1.
constexpr float me_notify_subtitle_priority = 10000.f;

// Who speaks for SeqAct_TdPlaySoundOnRandomAI (01259a60): the first guard that stands between the two distances of the
// action from the player. `controllers` is WorldInfo.ControllerList: the newest first.
Object* me_sound_speaker(World& world, Object* op, const std::vector<Object*>& controllers);

// What the game has set on the sound device: the volumes of the player, the sound mode, how loud the street is from a
// room. The PC has one device from start to end (0x00fa2e7b writes in it), we make a runtime for every bank. The one that
// takes the place of another in the same world goes on from the state of the old one.
struct SoundDeviceState {
    Object* object = nullptr;
    AudioGroups groups;
    AudioGroups::Gains gains{}, high{};
    SoundMixGroups mix;
    float master = 1.f;
};

class AudioRuntime final : public ZoneSounds {
public:
    AudioRuntime(Linker& lk, World& world, Vm& vm);
    ~AudioRuntime();

    bool initialize(const AudioRuntimeOptions& options, std::string* error);
    bool ready() const { return ready_; }
    bool needs_kismet_poll() const { return needs_kismet_poll_; }
    const std::string& error() const { return error_; }

    // Native surface.
    Object* actor_play_sound(Object* actor, Object* cue, const Vec3* location, bool use_location,
                             bool* started, SoundTie tie = SoundTie::Unknown, float subtitle_priority = 1.f);
    // PlayerController.HearSound (PC 0x00ef4480): a sound out of the reach of its cue does not start at all.
    bool hears(Object* actor, Object* cue, const Vec3& from);
    void play_ui_sound(Object* cue);
    // Listener-relative unless a Matinee actor supplies the source.
    uint32_t play_director_cue(Object* cue, float volume, float pitch, Object* source = nullptr,
                               Object* track = nullptr);
    void stop_director_cue(uint32_t instance);
    void stop_group(Name group, float fade_seconds);
    // TdPlayerController.StopSounds (PC 0x11c3470): only what is attached to the controller.
    // Sounds of other actors, ambients, music and Matinee tracks go on. None means every group.
    void stop_controller_sounds(Object* controller, Name group, float fade_seconds);
    Object* create_component(Object* actor, Object* cue, bool play, bool use_location,
                             const Vec3* location);
    Object* pooled_component(Object* actor, Object* cue, const Vec3* location);
    void component_play(Object* component);
    void component_stop(Object* component);
    bool component_is_playing(Object* component);
    void component_fade_in(Object* component, float duration, float target);
    void component_fade_out(Object* component, float duration, float target);
    void component_adjust(Object* component, float duration, float target);
    // The background sounds of the places.
    Object* zone_at(Vec3 point) override;
    Object* component(Object* zone) override;
    void fade_in(Object* component, float seconds, float level) override;
    void fade_out(Object* component, float seconds) override;
    void levels(float indoor, float outdoor, float seconds) override;
    void set_wave_parameter(Object* component, Name name, Object* wave);
    void set_sound_mode(const std::string& mode);
    void set_group_volume(const std::string& group, float gain);
    std::function<void(const std::string&, float)> on_group_volume;  // a test listens here
    float cue_duration(Object* cue);

    // Kismet audio actions: the SeqAct_* classes are engine C++ in the game, so
    // the script bodies are empty; these entries reproduce their Activated
    // behavior and keep the Finished output for the natural end of the sound.
    // `offsets` are the vectors linked to a scripted sound: it plays once at each, turned with its target.
    void kismet_play_sound(Object* op, const std::vector<Vec3>& offsets = {});
    void kismet_stop_sound(Object* op);
    std::string checkpoint_music() const;
    void restore_checkpoint_music(Object* cue);
    void kismet_music(Object* op);
    void adjust_music(float duration, float level);
    // The track that a SeqAct_CrossFadeMusicTracks plays, in music_tracks.cpp. Each action has its own.
    bool music_has_track(const Object* op) const;
    bool music_plays(const Object* op, const Object* cue) const;
    void music_queued(const Object* op);
    struct MusicFade { float in_time, in_level, out_time, out_level; };
    void music_start(Object* op, Object* cue, const MusicFade& fade);
    void music_fade_out(const Object* op, float duration, float level);
    void music_adjust(const Object* op, float duration, float level);
    void collect_music();
    void kismet_sound_mode(Object* op);

    void tick(float dt, bool paused = false);
    void remove_level(const ObjectSet& removed);
    // The actors that these objects belong to are destroyed and collected.
    void collect_dead(const std::function<bool(Object*)>& dead);
    // What a sound that plays uses. It goes on after its actor is destroyed.
    void visit_objects(const std::function<void(Object*)>& visit) const;
    void set_listener(const Vec3& position, float yaw, float pitch);
    void set_output_sink(AudioMixer::OutputSink sink, AudioMixer::OutputReserve reserve = {},
                         AudioMixer::OutputFinish finish = {});
    // Game-thread notification; does not replace the mixer's finish callbacks.
    void set_voice_observer(std::function<void(const AudioMixer::Event&)> fn) {
        voice_observer_ = std::move(fn);
    }
    // Game thread. The speech that became audible since the last call.
    void take_heard(const std::function<void(const std::string& cue, const std::string& speaker, float energy)>& fn);
    using CaptionObserver = std::function<void(const AudioMixer&, const Kismet*)>;
    void invalidate_captions();
    void set_caption_observer(CaptionObserver fn) { caption_observer_ = std::move(fn); }
    void set_trace(bool on) { trace_ = on; }
    const std::vector<std::string>& trace_lines() const { return trace_lines_; }
    void clear_trace() { trace_lines_.clear(); }
    const AudioRuntimeStats& stats() const { return stats_; }
    // The waves that were not in memory when a sound asked for them, in order.
    const std::vector<std::string>& cold_waves() const { return cold_reads_; }
    std::vector<AudioMixer::Late> take_late() { return mixer_.take_late(); }
    // Trace followed by the console parser's mixer counters.
    void log_summary(const std::function<void(const char*)>& log) const;
    const AudioMixer& mixer() const { return mixer_; }
    const AudioGroups& groups() const { return groups_; }
    int echo_type() const { return echo_.type(); }  // ReverbVolume.EReverbPreset
    Linker& linker() const { return lk_; }
    const World& world() const { return world_; }
    const Vm& vm() const { return vm_; }
    bool owns_world(const World& world) const { return &world_ == &world; }

    // Diagnostics for the host run: play a named first-level cue once, a few
    // frames after startup, and show the finish callback in the trace/WAV.
    void set_test_cue(const std::string& name, int frame);
    // Capture (host WAV): the mixed blocks of the run.
    void set_capture(bool on);
    bool write_wav(const std::string& path);
    void play_on(float dt);
    void hold_output(bool on);
    void flush_output();
    void shutdown_output();

    // Cue lookup by asset path (package-prefixed or bare), for diagnostics.
    Object* find_cue(const std::string& name) const;
    // Warm the authored alternatives without playing a voice or advancing RNG.
    bool preload_cue(Object* cue);
    // Resolve package-qualified labels together, including same-path exports
    // in different streamed levels. Missing optional cues remain nonfatal.
    void preload_optional_cues(std::set<std::string> labels);
    // Packed chapter plans reserve every required cue (including all music
    // and localized variants) before optional foley. False means no new plan
    // was scheduled. Retry after an in-flight worker finishes. During
    // checkpoint loading only, replace can retire unused intro reservations.
    bool preload_priority_cues(const std::set<std::string>& required,
                               const std::set<std::string>& optional, bool replace = false);

    // Read the chapter bank's ordered wave list for a direct start.
    bool preload_zone(unsigned zone);
    // Frees each encoded wave of the packages in `left`, unless the package is
    // linked again, a used cue of a loaded package names the wave or a voice
    // plays it. The next request reads it again. Returns the bytes freed.
    size_t release_waves(const std::unordered_set<std::string>& left);
    bool output_rests() const { return mixer_.output_rests(); }

    // The Engine.AudioDevice object Engine.Engine.GetAudioDevice hands out
    // while this runtime exists. The VM owns the object and the runtime is
    // released when its world is destroyed.
    Object* device_object() const { return device_object_; }
    void set_device_object(Object* o) { device_object_ = o; }

    SoundDeviceState device_state() const;
    void continue_from(const SoundDeviceState& state);

private:
    friend bool audio_anim_notify(World&, Object*, Object*, Object*, Object*, int);
    AudioGroups groups_;
    SoundMixGroups mix_groups_;
    AudioMarker marker_;
    struct CueEntry {
        AudioCueInfo info;
        AudioRandomUsed random_used;
        CueVoices voices;
        bool captured = false;
    };
    struct Binding {
        uint32_t instance = 0;
        Object* cue = nullptr;
        Object* component = nullptr;
        Object* op = nullptr;
        Object* sound_action = nullptr; // latent action, Kismet owns its outputs
        Object* owner = nullptr;
        std::string cue_label;
        std::string sound_class;
        bool spatial = false;
        bool follow_owner = false;
        SoundTie tie = SoundTie::Unknown;
        struct SpeedPath {
            int leaf;
            std::vector<AudioVelocity> nodes;
            SoundLeafNodes more;
        };
        std::vector<SpeedPath> speed_paths;
        bool ambient = false;
        // Of a scripted sound: where it is, the walls, and the time it has played.
        Vec3 location{};
        Vec3 beside{};  // UAudioComponent.LocationOffset
        SoundOcclusion occlusion;
        float played = 0.f, max_audible_distance = 0.f;
        int leaves = 0;
        bool placed = false;  // a leaf is beside its actor
        // The loops of the cue that draw again. `next` is drawn and read ahead while this turn plays.
        struct Round {
            AudioPlan::Round loop;
            std::vector<int> leaves;
            int left = 0;  // voices of this turn that still play, -1: the loop has lost its channel and is over
            AudioPlan next;
        };
        std::vector<Round> rounds;
        SoundStart start;
        bool spatial_allowed = true, has_place = false;
        bool dropped = false;       // a wave of it has lost its channel
        bool cycles_apart = false;  // a placed actor waits its delays itself (update_cycles)
        void keep_nodes(AudioPlan& plan, const Vec3* at);
    };
    // Speech that nobody heard yet, for take_heard().
    struct Speech { std::string cue, speaker; };
    std::map<uint32_t, Speech> speech_;
    struct AmbientCycle {
        int node;
        double wait;
        uint32_t instance = 0;
    };
    struct ComponentState {
        Object* cue = nullptr;
        Object* owner = nullptr;
        Vec3 location{0, 0, 0};
        bool pooled = false;
        bool use_location = false;
        uint32_t instance = 0;
        bool ambient_checked = false;
        bool ambient_pending = false;
        bool leaving = false;  // the background of a place, on its way to silence
        float ambient_radius_sq = 0;
        std::vector<AmbientCycle> cycles;
        std::vector<int> lost_loops;  // nodes of its cue that are over for good without a channel
        std::map<std::string, Object*> wave_parameters;
        float volume = 1.0f;
        float pitch = 1.0f;
    };

    std::vector<Object*> sound_targets(Object* op, bool* linked) const;
    void lower_for_speech(Object* cue);
    CueEntry* cue_entry(Object* cue);
    const AudioAsset* lookup_asset(const std::string& package, const std::string& object) const;
    // A turn of a loop that draws again keeps only the first part of its wave: another wave plays next, and in the end
    // all of them would stay. Nothing plays the next turn yet, so it is not late when it has to be read first.
    enum class Use : uint8_t { Sound, Turn, NextTurn };
    bool load_encoded(const AudioAsset& asset, Use use = Use::Sound);
    AudioAsset planned(const AudioAsset& asset) const;
    void channel_rules(AudioPlan& plan, Object* component, uint8_t group) const;
    uint32_t start_cue(Object* cue, Object* owner, Object* component, Object* op,
                       const Vec3* location, float volume, float pitch, bool spatial, bool ambient,
                       const char* label, Object* origin = nullptr, bool ui = false,
                       float default_priority = 1.f);
    void scan_ambients();
    void start_level_music();
    void update_ambient_ranges(float dt);
    void update_cycles(Object* component, ComponentState& state, float dt);
    void stop_cycles(ComponentState& state);
    void draw_round(CueEntry& entry, Binding& b, Binding::Round& round);
    void start_rounds();
    std::vector<uint32_t> due_rounds_;  // instances with a loop whose waves have ended
    void make_listener();
    std::string cue_label(Object* cue) const;
    std::string wave_name(const std::string& asset_key) const;
    void trace_line(const std::string& line);
    void on_audio_event(const AudioMixer::Event& e);
    void finish_binding(uint32_t instance);
    static uint64_t voice_key(const Object* component, uint32_t instance);
    bool count_voice(CueEntry& entry, uint64_t key);
    void end_voice(Object* cue, Object* component, uint32_t instance);
    void stop_binding(uint32_t instance, bool stopped);
    void apply_action(Object* op, Object* cue, float volume, float pitch, bool spatial,
                      const Vec3* location);

    Linker& lk_;
    World& world_;
    Vm& vm_;
    Object* device_object_ = nullptr;
    AudioRuntimeOptions options_;
    AudioMixer mixer_;
    bool ready_ = false;
    bool needs_kismet_poll_ = true;
    bool trace_ = false;
    bool mix_ = true;
    std::string error_;
    std::map<Object*, CueEntry> cues_;
    std::map<Object*, ComponentState> components_;
    std::map<uint32_t, Binding> bindings_;
    // The three volumes of a component, which the PC multiplies (0x00b6f570). Times in seconds of playing, -1: no fade.
    struct MusicVolume {
        float time = 0.f;
        bool fresh = true;  // the first update leaves the time at 0
        float in_stop = -1.f, in_level = 1.f;
        float out_start = 0.f, out_stop = -1.f, out_level = 1.f;
        float adjust_start = 0.f, adjust_stop = -1.f, adjust_level = 1.f, adjust_from = 1.f;
        float next(float dt);
        bool over() const { return out_stop != -1.f && out_stop < time; }
    };
    struct MusicTrack {
        const Object* op;  // null: no action refers to it
        bool last;         // the level of its action left, but WorldInfo.LastMusicAction still holds it
        std::string cue;
        uint32_t instance;
        MusicVolume volume;
        float heard;  // the last volume that the mixer got
    };
    std::vector<MusicTrack> music_;
    const Object* last_music_ = nullptr;  // WorldInfo.LastMusicAction
    bool last_music_left_ = false;        // that action went with its level
    void music_level_leaves(const ObjectSet& removed);
    bool music_plays_on(uint32_t instance) const;
    void update_music(float dt);
    std::vector<uint32_t> deferred_finishes_;
    bool paused_ = false;
    mutable std::map<std::string, AudioAsset> assets_;
    const AudioAsset* asset_by_key(const std::string& key) const;
    bool start_warm_plan(std::vector<AudioAsset> plan, bool priority);
    bool warm_bank(std::vector<std::string> keys, std::set<std::string> required, bool priority);
    std::set<std::string> loaded_assets_;
    std::vector<std::string> cold_reads_;
    std::vector<std::string> trace_lines_;
    AudioRuntimeStats stats_;
    AudioRandom rng_{0x51ED2701u};
    bool scanned_ambients_ = false;
    bool level_music_checked_ = false;
    uint64_t ambient_actor_revision_ = 0;
    bool own_sounds_ = false;  // Mirror's Edge, with own_sounds
    void lose_channel(uint32_t instance, int leaf);
    void forget_placed(Object* component);
    struct RangedAmbient {
        Object* component;
        ComponentState* state;
        Vec3 at;
        float radius_sq;
        bool far = false;  // out of reach: only its distance is looked at
        float approach_sq = 0;
        bool hinted = false;
    };
    std::vector<RangedAmbient> ranged_ambients_;
    bool ambient_touched_ = false;  // a script has started or stopped one of them
    double real_time_ = 0;
    EchoFade echo_;
    double echo_due_ = 0;
    void tick_echo();
    int frame_ = 0;
    AudioMixer::OutputSink sink_;
    CaptionObserver caption_observer_;
    std::function<void(const AudioMixer::Event&)> voice_observer_;
    std::string test_cue_;
    int test_frame_ = -1;
    bool test_played_ = false;
    bool test_request_ = false;
    bool test_request_done_ = false;
    Vec3 listener_{0, 0, 0};
    float listener_yaw_ = 0;
    float listener_pitch_ = 0;
    bool have_listener_ = false;
    bool external_listener_ = false;
};

// One registration call from the scenario: creates the runtime, registers the
// natives and installs the Kismet audio entries. The per-frame hook is
// audio_tick(dt).
void register_audio_runtime(Vm& vm, World& world);  // audio_runtime.cpp
void register_audio_natives(Vm& vm, World& world);  // natives_audio.cpp
// Returns true for native v536 sound markers, including silent/disabled keys.
bool audio_anim_notify(World& world, Object* owner, Object* component, Object* notify, Object* node, int key = 0);
void audio_remove_level(const World& world, const ObjectSet& removed);
// Frees the encoded sounds that only a zone that left could play.
size_t audio_release_waves(const World& world, const std::unordered_set<std::string>& left);
bool audio_output_rests(const World& world);  // a release would not wait for the mix
void audio_visit_objects(const World& world, const std::function<void(Object*)>& visit);
// At the collection after levels have left: the music that ended or lost its action.
void audio_collect_music(const World& world);
void audio_collect_dead(const World& world, const std::function<bool(Object*)>& dead);
void audio_forget_native_objects(const ObjectSet& removed);
void audio_poll_kismet();                           // natives_audio.cpp
AudioRuntime* audio_instance();
AudioRuntime* audio_instance(const Vm& vm);
void release_world_audio(const World& world);
void audio_clear_kismet_poll();
void audio_tick(float dt, bool paused);
void audio_play_on(float dt);  // the world waits for its levels, the sounds do not
void audio_shutdown_output();
void audio_set_options(const AudioRuntimeOptions& options);
const AudioRuntimeOptions& audio_options();
// Keep the handle alive across run_scenario. No plan means no worker.
std::shared_ptr<AudioPrefetch> start_audio_prefetch();
// Installs the platform output (Vita audio_out.cpp). Safe before the runtime
// exists: the sink is applied when register_audio_runtime creates it.
void audio_set_output_sink(std::function<void(const int16_t*, size_t)> sink);

// Host helpers for WAV output and statistics.
bool audio_write_wav_samples(const std::string& path, const int16_t* samples, size_t frames,
                             int rate, int channels);
bool audio_read_wav(const std::string& path, std::vector<int16_t>* samples, int* rate,
                    int* channels, std::string* error);
struct AudioWavStats {
    uint32_t frames = 0;
    int rate = 0;
    int channels = 0;
    double seconds = 0;
    double rms = 0;
    std::vector<double> rms_per_second;
    double peak = 0;
    bool silent = true;
};
bool audio_wav_stats(const std::string& path, AudioWavStats* out, std::string* error);

}  // namespace amr
