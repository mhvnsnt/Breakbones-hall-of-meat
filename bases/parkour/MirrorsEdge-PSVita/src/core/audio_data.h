// Audio data model for the first level: SoundNodeWave payloads, SoundCue node
// graphs and the inventory the Vita runtime will consume.
//
// The Xbox 360 cook stores each wave as a tagged property list followed by a
// cooked native tail (the SoundNodeWave::Serialize data). Every wave of the
// first level found so far carries an XMA2 block there: a 48-byte bulk record,
// the 12-byte FXmaInfoHeader from the XBox 360 cooker, a 52-byte
// XMA2WAVEFORMATEX and the XMA2 bitstream, then a 16-byte trailer. The header
// fields are big-endian; the sample rate in the header differs by a few Hz from
// the tagged SampleRate, and the tagged value is the one the WAVEFORMATEX was
// built from, so the decoder uses it.
//
// CookedPS3 has a fourth inline bulk record with one or more MSF containers.
// Each type-7 MSF holds an independent MP3 bitstream. Decoding both platforms
// is an offline host job (amr_audio calls FFmpeg). The Vita side sees only the
// converted files and the cue graph below. Mirror's Edge PC v536/43 instead
// uses four inline LE byte bulks. For Vorbis the payload includes the Ogg
// container; for a PCM16 WAVE it is just the interleaved LE sample data.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <map>
#include <string>
#include <vector>

#include "names.h"

#include "sound_nodes.h"

namespace amr {

// One converted wave from VAP1 or audio-manifest.txt.
struct AudioAsset {
    std::string package;
    std::string object;   // path inside the package
    std::string codec;    // "ima" or "vorbis"
    std::string file;     // path relative to the asset directory
    std::string category;
    int sample_rate = 0;
    int channels = 0;
    uint32_t frames = 0;
    uint32_t bytes = 0;
    uint32_t loop_begin = 0;
    uint32_t loop_length = 0;
    float volume = 1.0f;
    float pitch = 1.0f;

    uint32_t offset = 0, crc = 0; // VAP1 only
    const class AudioBank* bank = nullptr;  // the bank that holds it
    bool followed = false;                  // which is not the first one
    // Bytes of the first chunk when the rest is only read once it plays, or 0.
    uint32_t head = 0;
    uint32_t resident() const { return head ? head : bytes; }

    std::string key() const { return package + "|" + object; }
    // VAP1 only: the same for every key of one payload. Each package that
    // embeds a sound has a key of its own for it.
    uint64_t payload() const { return uint64_t(followed) << 63 | uint64_t(offset) << 32 | bytes; }  // the offset has 31 bits
};

class Linker;
struct Object;
class Package;

enum class AudioCodec : uint8_t {
    Unknown = 0,
    Xma2 = 1,
    Pcm16 = 2,
    OggVorbis = 3,
    Mp3 = 4,
};

const char* audio_codec_name(AudioCodec c);

// The XMA2WAVEFORMATEX fields the cooker writes after FXmaInfoHeader.
struct AudioXmaHeader {
    uint16_t format_tag = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;       // header value; the tagged SampleRate wins
    uint32_t avg_bytes_per_sec = 0;
    uint16_t block_align = 0;
    uint16_t bits_per_sample = 0;
    uint16_t cb_size = 0;
    uint16_t num_streams = 0;
    uint32_t channel_mask = 0;
    uint32_t samples_encoded = 0;
    uint32_t bytes_per_block = 0;
    uint32_t play_begin = 0;
    uint32_t play_length = 0;       // samples the game plays
    uint32_t loop_begin = 0;
    uint32_t loop_length = 0;
    uint32_t loop_count = 0;
};

struct AudioMp3Stream {
    size_t offset;   // absolute package offset, excluding the MSF header
    uint32_t bytes;
};

struct AudioSubtitle {
    std::string text;
    float time = 0;
};

// One SoundNodeWave object and its cooked payload.
struct AudioWaveInfo {
    std::string package;
    std::string path;   // object path without the package prefix
    std::string name;
    int32_t export_index = -1;

    int sample_rate = 0;
    int channels = 0;
    float duration = 0;         // seconds, tagged
    int32_t raw_pcm_bytes = 0;  // tagged RawPCMDataSize
    bool looping_sound = true;
    bool procedural = false;
    bool mature = false;
    bool manual_wrap = false, single_line = false, suppress_subtitles = false;
    float volume = 1.0f;
    float pitch = 1.0f;
    int32_t compression_quality = 0;
    std::string spoken_text;
    int32_t subtitle_count = 0;
    std::vector<AudioSubtitle> subtitles;

    AudioCodec codec = AudioCodec::Unknown;
    AudioXmaHeader xma;
    std::vector<uint8_t> format;  // 52-byte XMA2WAVEFORMATEX, big-endian, as cooked
    size_t tail_offset = 0;     // from the export body start
    size_t payload_offset = 0;  // absolute offset of the first encoded byte
    uint32_t payload_bytes = 0; // total encoded bytes, excluding all headers
    std::vector<AudioMp3Stream> mp3_streams;  // ordered channel groups for CookedPS3
    uint32_t mp3_frames = 0;    // expected decoded sample frames per channel
    std::string problem;        // why the codec is Unknown
    std::string category;       // music / ambience / dialogue / sfx

    // Filled by the converter when it decodes and re-encodes the wave.
    uint32_t pcm_frames = 0;
    uint32_t pcm_bytes = 0;
    double rms = 0;
    int32_t peak = 0;
    uint32_t clipped = 0;
    bool decoded = false;
};

// TdSoundNodeVelocity, copied from the graph for each active wave path.
// Only the game thread evaluates the speed filter.
struct AudioVelocity {
    float min_speed = 0, max_speed = 0, rise = 0, fall = 0;
    float min_volume = 1, max_volume = 1, min_pitch = 1, max_pitch = 1;
    uint8_t source = 0, curve = 0;
    float previous = -1;
    void apply(float speed, float dt, float& volume, float& pitch);
};

// One node of a cue graph (a SoundNodeWave is a node too).
struct AudioNodeInfo {
    std::string path;
    std::string cls;  // class name, e.g. "SoundNodeAttenuation"
    int parent = -1;
    std::vector<int> children;
    int depth = 0;

    float volume_min = 1.0f, volume_max = 1.0f;
    float pitch_min = 1.0f, pitch_max = 1.0f;
    std::vector<float> weights;       // SoundNodeRandom
    std::vector<float> input_volume;  // Mixer / Concatenator
    std::vector<float> slot_pitch;    // AmbientNonLoop slots use input_volume and weights too
    bool randomize_without_replacement = false;  // SoundNodeRandom
    bool loop_indefinitely = false;
    float loop_count = 0;
    float delay_min = 0, delay_max = 0;
    float radius_min = 0, radius_max = 0;
    float lpf_radius_min = 0, lpf_radius_max = 0;
    bool low_pass = false;       // the high tones fall between these two
    float radius_spread[4]{};    // how far a play may draw from the four radii, in their order
    float falloff_distance = 0;
    float db_attenuation_at_max = 0;
    int distance_algorithm = 0;
    int distance_model = 0;
    bool attenuate = true;
    bool spatialize = true;
    std::string wave_parameter;
    int32_t cross_fade_inputs = 0;
    int wave_index = -1;  // index into AudioInventory::waves
    // Live reference for the runtime (the converter leaves these empty): the
    // wave object's package and path-without-package, plus the tagged wave
    // fields the runtime needs without reading the cooked payload again.
    std::string wave_package;
    std::string wave_object;
    float wave_volume = 1.0f;
    float wave_pitch = 1.0f;
    float wave_duration = 0.0f;
    bool wave_looping = false;
    AudioVelocity velocity;
    // The other nodes of Mirror's Edge, sound_nodes.h.
    SoundEnvelope envelope;
    float envelope_range[4][2]{};  // attack, decay, sustain, release
    SoundSlowMotion slow;
    SoundPlace place;
    SoundOscillator oscillator;
    float oscillator_range[4][2]{};  // amplitude, frequency, offset, center
    std::vector<Name> mix_names;   // of a mix group node or a duck trigger
    std::vector<int> mix_groups;
    bool duck_others = false;
    float duck_level = 1.f, duck_seconds = 0.f;
    float loop_max = 0;
};

// v536 Engine.AudioDevice has 30 groups. Slot zero is the unity fallback
// for uncategorized waves and other titles. Only gains cross to the worker.
struct AudioGroups {
    using Gains = std::array<float, 32>;
    void load(const Object* device);
    uint8_t index(Name group) const;
    bool set_volume(Name group, float gain);
    // Seen from a room or from the street: the sounds of the other side go down, 012C3E60.
    void set_places(float indoor, float outdoor, double now, float seconds, const Gains& gains);
    void update(const Object* device, double now, Gains& gains);
    Gains volume{}, max_distance{};
    uint32_t dry = 0;  // bNoReverb: a bit for every group that no place echoes
    uint32_t ui = 0;   // bIsUISound: the groups that play on while the game stands still (0x00b6fc7f, 0x00b70329)
    uint32_t always = 0, endless = 0;  // bAlwaysPlay, bUberAlwaysPlay: they replace the bits of the component
    Gains high{};  // what is left of the high tones now: the LowPassAdjuster of the sound mode
private:
    std::array<Name, 32> groups{};
    std::array<uint8_t, 32> parent{};
    Gains local{}, start{}, target{}, high_start{}, high_target{};
    void inherit();
    bool dirty = false;
    uint8_t mode = 0;
    double begin = 0, end = 0;
};

// One SoundCue asset and the graph reachable from FirstNode.
struct AudioCueInfo {
    std::string package;
    std::string path;
    std::string name;
    std::string sound_class;
    std::string sound_group;
    bool pc_audio = false;
    uint8_t group_index = 0;
    float group_max_distance = 0.f;
    float volume_multiplier = 1.0f;
    float pitch_multiplier = 1.0f;
    float duration = 0;
    int32_t max_concurrent = 0, never_above = 0;  // AbsoluteMaxConcurrentPlayCount
    float time_to_live = 0.f;
    float max_audible_distance = 0;
    bool override_attenuation = false;
    int32_t loop_count = -1;  // -1: no looping node
    int first_node = -1;
    std::vector<AudioNodeInfo> nodes;
    std::map<std::string, int> node_classes;
    std::vector<int> waves;  // unique wave indices reachable
    int max_depth = 0;
    std::string facefx_group;
    std::string facefx_anim;
    std::string category;  // music / ambience / dialogue / sfx

    bool has_graph() const { return first_node >= 0; }
};

// USoundCue::CalculateMaxAudibleDistance (PC 0x00b76c80): the widest radius of the nodes. A cue that loops, or has no
// radius, is heard everywhere.
constexpr float kHeardEverywhere = 524288.f;
float sound_reach(const AudioCueInfo& cue);
// USoundCue::IsAudible (PC 0x00b76d90)
bool sound_in_reach(float reach, const Vec3& from, const Vec3& listener);

// One placed ambient sound actor.
struct AudioAmbientInfo {
    std::string package;
    std::string path;
    float x = 0, y = 0, z = 0;
    bool auto_play = false;
    bool is_playing = false;
    std::string component_path;
    std::string cue_path;
    int cue_index = -1;
};

// One Kismet audio action (PlaySound, PlayMusicTrack, SetSoundMode).
struct AudioSeqOpInfo {
    std::string package;
    std::string path;
    std::string cls;
    std::string cue_path;
    int cue_index = -1;
    std::string sound_mode;
    float volume_multiplier = 1;
    float pitch_multiplier = 1;
    float fade_in = 0;
    float fade_out = 0;
    float sound_duration = 0;
    bool music_auto_play = false;
    bool suppress_subtitles = false;
};

struct AudioInventory {
    std::vector<AudioWaveInfo> waves;
    std::vector<AudioCueInfo> cues;
    std::vector<AudioAmbientInfo> ambients;
    std::vector<AudioSeqOpInfo> seq_ops;

    int level_packages = 0;
    int linked_packages = 0;
    int wave_objects = 0;  // SoundNodeWave objects seen in level packages
    int cue_objects = 0;
    int ambient_objects = 0;
    int seq_objects = 0;
    int wave_problems = 0;
    int graph_nodes = 0;
    int graph_missing = 0;  // graph edges to None or to a missing object
    int empty_slots = 0;    // explicit null PC ChildNodes, not unresolved references
    int shared_waves = 0;   // waves pulled in from outside the level packages

    std::map<std::string, int> waves_per_package;
    std::map<std::string, int> cues_per_package;
    std::map<std::string, int> codec_counts;
    std::map<std::string, int> cue_node_classes;
    std::map<std::string, int> sound_classes;
    std::map<std::string, int> category_waves;  // unique waves per category
    std::map<std::string, int> category_cues;
    std::map<std::string, int> category_bytes;  // encoded bytes per category

    const AudioWaveInfo* wave_by_path(const std::string& pkg, const std::string& path) const;
    const AudioCueInfo* cue_by_path(const std::string& pkg, const std::string& path) const;
};

// Builds the model after Linker::link() and instantiate_all(). `level_packages`
// names the packages whose objects form the level; waves referenced by their
// cues are added even when the wave export lives in a shared package
// (AliceGame). Returns false only when no package was linked.
bool audio_build_inventory(Linker& lk, const std::vector<std::string>& level_packages,
                           AudioInventory* out, std::string* error);

// Reads one SoundNodeWave export's cooked tail and fills the codec fields.
// `export_index` is the export in `pkg`; the object properties are the caller's
// job. Exposed separately so the converter can re-read a wave without a linker.
bool audio_read_wave_payload(const Package& pkg, int32_t export_index, AudioWaveInfo* wave,
                             std::string* error);

// Captures the live cue graph of `cue` after linking and instantiation, using
// the same AudioCueInfo layout as the offline inventory. The wave leaves carry
// `wave_package`/`wave_object` (plus volume, pitch, duration and the looping
// flag) instead of an inventory index, so the runtime can resolve them against
// audio-manifest.txt. Returns false when `cue` is not an Engine.SoundCue.
// For an imported Engine.SoundNodeWave with no loaded export, the resolver
// receives the exact localized package and object path. Return false to leave
// the import unresolved. It must not retain pointers into the level.
using AudioImportedWave = std::function<bool(AudioNodeInfo&)>;
// The settings of one node of a Mirror's Edge cue.
AudioNodeInfo audio_node_info(Object* node);
bool audio_capture_cue(Object* cue, AudioCueInfo* out, const AudioImportedWave& resolve = {});

// Locates the end of the tagged property list inside an instance body and
// returns the offset of the cooked native tail. Handles the state frame of
// RF_HasStack objects and the 4/8/12/16-byte subobject template records.
bool audio_native_tail_offset(const Package& pkg, int32_t export_index, size_t* tail,
                              std::string* error);

// Parses the native tail: a 48-byte bulk record, then FXmaInfoHeader, then the
// 52-byte XMA2WAVEFORMATEX, then the XMA2 bitstream, then a 16-byte trailer.
// `payload_offset` and `payload_bytes` are relative to the tail start.
bool audio_parse_xma_header(const uint8_t* tail, size_t bytes, AudioXmaHeader* header,
                            uint32_t* payload_offset, uint32_t* payload_bytes,
                            std::string* error);

// Check the absolute bulk offsets, MSF spans and every MPEG frame before
// handing any compressed data to the offline decoder. Validate tagged
// SampleRate, NumChannels and RawPCMDataSize when supplied by the caller.
bool audio_parse_ps3_wave(const uint8_t* tail, size_t bytes, size_t tail_offset,
                          AudioWaveInfo* wave, std::string* error);

// Category from a cue's SoundClass name: "music", "ambience", "dialogue" or
// "sfx". The engine's own class names are Ambient, Music, ActVO, VO, ...
std::string audio_category_for_class(const std::string& sound_class);

// IMA ADPCM: 4-bit differential, 4-byte header per block per channel
// (little-endian predictor int16, step index u8, zero u8), 512 sample frames per
// block. Channel blocks are stored channel-major. 4:1 against s16 PCM.
// The mixer keeps its own pointer to this constant in the per-sample loop.
constexpr size_t kImaSamplesPerBlock = 512;
size_t ima_samples_per_block();
size_t ima_encoded_size(size_t frames, int channels);
bool ima_encode(const int16_t* pcm, size_t frames, int channels, std::vector<uint8_t>* out);
// Trial: the voice loop and the decoder of before, for a comparison on the console. The samples are the same.
inline bool mixer_slow = false;
bool ima_decode(const uint8_t* data, size_t bytes, int channels, size_t frames,
                std::vector<int16_t>* pcm);

// Little-endian s16 PCM conversion for the container (the Vita is little-endian;
// the packages are big-endian).
std::vector<uint8_t> audio_pcm16le(const int16_t* pcm, size_t samples);

// One line of audio-manifest.txt, tab separated. The tool writes the header.
std::string audio_manifest_line(const AudioWaveInfo& wave, const std::string& codec,
                                const std::string& category, const std::string& file,
                                uint32_t bytes_on_disk);
std::string audio_manifest_header();

// Text tree of one cue, used in the converter report and docs.
std::string audio_cue_tree(const AudioCueInfo& cue, const AudioInventory& inv);


// VST1 owns one validated byte buffer. Tracks and UTF-8 views borrow it.
// No per-key string allocations, including for scheduled blank lines.
class AudioCaptions {
public:
    enum Flag : uint32_t { Suppress = 1, ManualWrap = 2, SingleLine = 4, Mature = 8 };
    struct Track {
        const uint8_t* record = nullptr;
        explicit operator bool() const { return record != nullptr; }
        uint32_t flags() const;
        uint32_t count() const;
        std::string_view key() const;
        float time(uint32_t i) const;
        std::string_view text(uint32_t i) const;
    };
    bool load(const std::string& path);
    size_t bytes() const { return data_.size(); }
    uint32_t size() const;
    std::string_view language() const;
    Track at(uint32_t i) const;
    Track find(std::string_view key) const;
private:
    std::vector<uint8_t> data_;
};

#ifndef __vita__
bool audio_write_captions(const std::string& path, const std::string& language,
                          const std::vector<AudioWaveInfo>& waves, bool utf8 = false);  // else the bytes of a package
std::string audio_caption_utf8(const std::string& text);
#endif

// Sorted, immutable index. Payloads stay on disk until requested.
class AudioBank {
public:
    AudioBank() = default;
    // Row keys and field pointers refer directly to index_.
    AudioBank(const AudioBank&) = delete;
    AudioBank& operator=(const AudioBank&) = delete;
    AudioBank(AudioBank&&) = delete;
    AudioBank& operator=(AudioBank&&) = delete;
    static std::shared_ptr<AudioBank> open(const std::string& path, std::string& error);
    // Another bank answers for what this one does not hold. Before anybody reads, and never a ring.
    void follow(std::shared_ptr<AudioBank> next) { next_ = std::move(next), next_->followed_ = true; }
    size_t size() const { return waves_.size(); }
    size_t cue_count() const { return cues_.size(); }
    std::string_view wave_key(size_t i) const { return waves_.at(i).key; }
    std::string_view cue_label(size_t i) const { return cues_.at(i).key; }
    bool find(std::string_view key, AudioAsset* out = nullptr) const;
    bool has_cue(std::string_view label) const;
    bool cue(std::string_view label, std::vector<std::string>& keys) const;
    // The same keys, valid as long as the bank.
    bool cue(std::string_view label, std::vector<std::string_view>& keys) const;
    bool read(const AudioAsset& asset, std::vector<uint8_t>& data,
              const std::function<bool()>& cancelled = {}) const;
    // IMA blocks per channel in a chunk. `data` receives the channels one
    // after the other, each padded to a full chunk. The wave's checksum
    // covers all of it, so a chunk alone is not checked.
    static constexpr uint32_t kChunkBlocks = 64;
    bool read_chunk(const AudioAsset& asset, uint32_t chunk, uint8_t* data) const;
    // The next piece of a whole wave after `data`. The last one checks the wave.
    bool read_more(const AudioAsset& asset, std::vector<uint8_t>& data, uint32_t& crc) const;
    // The same without the first part (`asset.head`), which the caller has: `data` gets the blocks after it, channel by
    // channel. `at` counts what was read of the payload.
    bool read_rest(const AudioAsset& asset, std::vector<uint8_t>& data, uint32_t& at, uint32_t& crc) const;
private:
    const uint8_t* cue_fields(std::string_view label) const;
    template <class Keys> bool cue_keys(std::string_view label, Keys& keys) const;
    struct Row { std::string_view key; const uint8_t* fields; };
    std::vector<uint8_t> index_;
    std::vector<Row> waves_, cues_;
    friend class AudioCaptions;
    struct Stream;
    std::shared_ptr<Stream> stream_;
    std::shared_ptr<AudioBank> next_;
    bool followed_ = false;
};

#ifndef __vita__
// Payload offsets in the input are relative to the start of the data blob.
bool audio_write_bank(const std::string& path, const std::vector<AudioAsset>& waves,
                      const std::vector<AudioCueInfo>& cues, const std::vector<uint8_t>& data);
void audio_cook_channels(AudioWaveInfo& wave, std::vector<int16_t>& pcm);
void resample_mono(AudioWaveInfo& wave, std::vector<int16_t>& pcm);
#endif

}  // namespace amr
