#include "core/vfs.h"
// Audio data model: SoundNodeWave cooked payloads, SoundCue graphs and the
// first level's audio inventory. See audio_data.h for the format notes.
#include "audio_data.h"
#include "audio_stream.h"
#include "body_blob.h"
#include "lz_block.h"
#include <cerrno>
#if defined(__arm__) && defined(__ARM_FEATURE_SAT)
#include <arm_acle.h>
#endif
#ifdef __vita__
#include <psp2/io/fcntl.h>
#else
#include <lz4hc.h>
#include <fcntl.h>
#include <unistd.h>
#include <fstream>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "linker.h"
#include "objects.h"
#include "package.h"
#include "props.h"
#include "particle_source.h"

namespace amr {

namespace {

uint16_t be16(const uint8_t* p) { return uint16_t(uint16_t(p[0]) << 8 | p[1]); }
uint32_t be32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
uint16_t le16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
uint32_t le32(const uint8_t* p) { return le16(p) | (uint32_t(le16(p + 2)) << 16); }
void put_le16(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x));
    v->push_back(uint8_t(x >> 8));
}

// ---------------------------------------------------------------- properties

Property* find_prop(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

bool get_bool(Object* o, const char* name, bool def = false) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return def;
    return bool_get(p, o->props + p->offset);
}

int32_t get_int(Object* o, const char* name, int32_t def = 0) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return def;
    if (p->pk == PropKind::Byte) return o->props[p->offset];
    if (p->pk != PropKind::Int) return def;
    int32_t v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

float get_float(Object* o, const char* name, float def = 0.0f) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

std::string get_name(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Name || !o->props) return std::string();
    Name n;
    std::memcpy(&n, o->props + p->offset, sizeof n);
    return names().str(n);
}

std::string get_str(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Str || !o->props) return std::string();
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset));
}

Object* get_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Class &&
        p->pk != PropKind::Component)
        return nullptr;
    Object* r = nullptr;
    std::memcpy(&r, o->props + p->offset, sizeof r);
    return r;
}

Property* find_struct_field(Object* o, const char* prop, const char* field) {
    Property* p = find_prop(o, prop);
    if (!p || p->pk != PropKind::Struct) return nullptr;
    Struct* s = prop_struct_type(p);
    return s ? s->find_prop(names().make(field)) : nullptr;
}

float struct_float(Object* o, const char* prop, const char* field, float def = 0.0f) {
    Property* p = find_prop(o, prop);
    Property* f = find_struct_field(o, prop, field);
    if (!p || !f || f->pk != PropKind::Float || !o->props) return def;
    float v = def;
    std::memcpy(&v, o->props + p->offset + f->offset, 4);
    return v;
}

bool struct_bool(Object* o, const char* prop, const char* field, bool def = false) {
    Property* p = find_prop(o, prop);
    Property* f = find_struct_field(o, prop, field);
    if (!p || !f || f->pk != PropKind::Bool || !o->props) return def;
    return bool_get(f, o->props + p->offset + f->offset);
}

Object* struct_object(Object* o, const char* prop, const char* field) {
    Property* p = find_prop(o, prop);
    Property* f = find_struct_field(o, prop, field);
    if (!p || !f || !o->props) return nullptr;
    if (f->pk != PropKind::Object && f->pk != PropKind::Class &&
        f->pk != PropKind::Component)
        return nullptr;
    Object* r = nullptr;
    std::memcpy(&r, o->props + p->offset + f->offset, sizeof r);
    return r;
}

std::vector<Object*> object_array(Object* o, const char* name) {
    std::vector<Object*> out;
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return out;
    auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    Property* inner = prop_inner(p);
    if (!a->data || !inner || inner->pk != PropKind::Object) return out;
    const int32_t stride = prop_element_stride(inner);
    if (stride <= 0) return out;
    for (int32_t i = 0; i < a->num; ++i) {
        Object* r = nullptr;
        std::memcpy(&r, static_cast<uint8_t*>(a->data) + size_t(i) * size_t(stride),
                    sizeof r);
        out.push_back(r);
    }
    return out;
}

std::vector<float> float_array(Object* o, const char* name) {
    std::vector<float> out;
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return out;
    auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    Property* inner = prop_inner(p);
    if (!a->data || !inner || inner->pk != PropKind::Float) return out;
    const int32_t stride = prop_element_stride(inner);
    if (stride <= 0) return out;
    out.resize(size_t(std::max(0, a->num)));
    for (int32_t i = 0; i < a->num; ++i)
        std::memcpy(&out[size_t(i)], static_cast<uint8_t*>(a->data) + size_t(i) * size_t(stride),
                    4);
    return out;
}

int array_count(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Array || !o->props) return 0;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset)->num;
}

std::string class_name(Object* o) {
    return o && o->cls ? names().str(o->cls->name) : std::string();
}

// ---------------------------------------------------------------- XMA / tail

bool walk_tag_list(const Package& pkg, Reader r, size_t* end) {
    const uint32_t struct_idx = names().find("StructProperty");
    const uint32_t bool_idx = names().find("BoolProperty");
    const uint32_t byte_idx = names().find("ByteProperty");
    static const char* kTypes[] = {
        "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty",
        "ClassProperty", "ComponentProperty", "NameProperty", "StrProperty", "StructProperty",
        "ArrayProperty", "MapProperty", "DelegateProperty", "InterfaceProperty"};
    std::set<uint32_t> known;
    for (const char* t : kTypes) {
        const uint32_t i = names().find(t);
        if (i != UINT32_MAX) known.insert(i);
    }
    for (int guard = 0; guard < 100000; ++guard) {
        const Name tag = pkg.read_name(r);
        if (!r.ok()) return false;
        if (tag.none()) {
            *end = r.pos();
            return true;
        }
        const Name type = pkg.read_name(r);
        if (!known.count(type.index)) return false;
        const int32_t size = r.i32();
        r.i32();  // ArrayIndex
        if (type.index == struct_idx || (type.index == byte_idx && !pkg.summary().is_me()))
            r.skip(8);
        else if (type.index == bool_idx) r.skip(pkg.summary().bool_tag_bytes());
        if (!r.ok() || size < 0 || size_t(size) > r.remaining()) return false;
        r.skip(size_t(size));
    }
    return false;
}

// The PS3 cook uses CRC-protected MPEG-1 or MPEG-2 Layer III frames with
// variable bit rates. MSF lengths are in bytes and include no ID3 tags.
uint32_t mp3_frame_count(const uint8_t* p, size_t bytes, unsigned channels, unsigned rate) {
    static constexpr unsigned rates[] = {44100, 48000, 32000, 0};
    static constexpr unsigned kbps[2][16] = {
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0},
        {0,  8, 16, 24, 32, 40, 48, 56, 64,  80,  96, 112, 128, 144, 160, 0}
    };
    uint64_t frames = 0;
    while (bytes) {
        if (bytes < 4 || p[0] != 0xff || (p[1] != 0xfa && p[1] != 0xf2)) return 0;
        const unsigned mpeg2 = p[1] == 0xf2;
        const unsigned bitrate = kbps[mpeg2][p[2] >> 4];
        const unsigned hz = rates[(p[2] >> 2) & 3] >> mpeg2;
        if (!bitrate || !hz || hz != rate || ((p[3] >> 6) == 3 ? 1u : 2u) != channels) return 0;
        const unsigned size = ((144000u >> mpeg2) * bitrate / hz) + ((p[2] >> 1) & 1);
        if (size > bytes) return 0;
        frames += 1152u >> mpeg2;
        bytes -= size;
        p += size;
    }
    return frames <= UINT32_MAX ? uint32_t(frames) : 0;
}

}  // namespace

const char* audio_codec_name(AudioCodec c) {
    switch (c) {
    case AudioCodec::Xma2: return "xma2";
    case AudioCodec::Pcm16: return "pcm16";
    case AudioCodec::OggVorbis: return "vorbis";
    case AudioCodec::Mp3: return "mp3";
    default: return "unknown";
    }
}

static bool read_audio_body(const Package& pkg, int32_t export_index, std::vector<uint8_t>& body,
                            size_t* tail, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (export_index < 0 || size_t(export_index) >= pkg.exports().size())
        return fail("export index out of range");
    const ExportEntry& ex = pkg.exports()[size_t(export_index)];
    if (ex.serial_size <= 0) return fail("empty export body");
    body.resize(size_t(ex.serial_size));
    if (!pkg.read_range(uint64_t(ex.serial_offset), body.data(), body.size()))
        return fail("short read of the export body");
    if (body.size() < 4) return fail("body shorter than NetIndex");
    Reader r(body.data(), body.size(), pkg.summary().big_endian());
    if (pkg.summary().has_state_frame(ex.object_flags)) {
        const int32_t node = r.i32();
        r.skip(12 + pkg.summary().latent_bytes());
        const int32_t stack = r.i32();
        if (!r.ok() || stack < 0 || stack > 4096) return fail("state stack count out of range");
        r.skip(size_t(stack) * 12 + (node ? 4 : 0));
    }
    r.skip(4);  // NetIndex
    if (!r.ok() || r.remaining() < 8) return fail("no room for a tagged list");
    // Level subobjects carry a small template record before the tagged list.
    for (int i = 0; i <= 4 && r.remaining() >= 8; ++i) {
        if (walk_tag_list(pkg, r, tail)) return true;
        r.skip(4);
    }
    return fail("no terminated tagged property list");
}

bool audio_native_tail_offset(const Package& pkg, int32_t export_index, size_t* tail,
                              std::string* error) {
    std::vector<uint8_t> body;
    return tail && read_audio_body(pkg, export_index, body, tail, error);
}

bool audio_parse_xma_header(const uint8_t* tail, size_t bytes, AudioXmaHeader* header,
                            uint32_t* payload_offset, uint32_t* payload_bytes,
                            std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!tail || !header) return fail("null input");
    if (bytes < 128) return fail("native tail shorter than 128 bytes");
    // The 48-byte prefix is the cooked FUntypedBulkData record; FXmaInfoHeader
    // follows it. The cooker's values for every first-level wave are 52, 0,
    // size.
    const uint32_t wave_format_length = be32(tail + 48);
    const uint32_t seek_table_size = be32(tail + 52);
    const uint32_t compressed_size = be32(tail + 56);
    if (wave_format_length != 52)
        return fail("unsupported FSoundNodeWave format length " +
                    std::to_string(wave_format_length) + " (expected 52)");
    if (seek_table_size > bytes || compressed_size == 0)
        return fail("bad XMA2 sizes");
    const uint64_t fmt_at = 60;
    const uint64_t data_at = fmt_at + wave_format_length + seek_table_size;
    if (data_at + compressed_size > bytes)
        return fail("XMA2 data runs past the native tail");
    const uint8_t* f = tail + fmt_at;
    if (be16(f) != 0x0166) return fail("wave format tag is not XMA2 (0x0166)");
    AudioXmaHeader h;
    h.format_tag = be16(f);
    h.channels = be16(f + 2);
    h.sample_rate = be32(f + 4);
    h.avg_bytes_per_sec = be32(f + 8);
    h.block_align = be16(f + 12);
    h.bits_per_sample = be16(f + 14);
    h.cb_size = be16(f + 16);
    h.num_streams = be16(f + 18);
    h.channel_mask = be32(f + 20);
    h.samples_encoded = be32(f + 24);
    h.bytes_per_block = be32(f + 28);
    h.play_begin = be32(f + 32);
    h.play_length = be32(f + 36);
    h.loop_begin = be32(f + 40);
    h.loop_length = be32(f + 44);
    h.loop_count = be32(f + 48);
    if (h.channels == 0 || h.channels > 8) return fail("XMA2 channel count out of range");
    if (h.sample_rate == 0) return fail("XMA2 sample rate is zero");
    *header = h;
    if (payload_offset) *payload_offset = uint32_t(data_at);
    if (payload_bytes) *payload_bytes = compressed_size;
    return true;
}

bool audio_parse_ps3_wave(const uint8_t* tail, size_t bytes, size_t tail_offset,
                          AudioWaveInfo* wave, std::string* error) {
    auto fail = [&](const char* reason) {
        if (error) *error = reason;
        return false;
    };
    if (!tail || !wave || bytes < 144 || bytes > UINT32_MAX || tail_offset > UINT32_MAX - bytes)
        return fail("invalid CookedPS3 wave range");
    // The first three FUntypedBulkData records are empty. The fourth
    // contains four big-endian byte lengths, followed by the nonempty MSFs.
    for (size_t i = 0; i < 64; i += 16) {
        const size_t count = i == 48 ? bytes - 64 : 0;
        if (be32(tail + i) || be32(tail + i + 4) != count || be32(tail + i + 8) != count ||
            be32(tail + i + 12) != tail_offset + i + 16)
            return fail("invalid CookedPS3 wave bulk record");
    }
    // Mono/stereo use slot 0. Quad uses 0 and 2, surround uses 0, 1 and 2.
    if (!be32(tail + 64) || (be32(tail + 68) && !be32(tail + 72)) || be32(tail + 76))
        return fail("unsupported CookedPS3 channel layout");
    const bool paired = be32(tail + 72) != 0;
    std::vector<AudioMp3Stream> streams;
    uint32_t total = 0, frames = 0, channels = 0, rate = 0;
    size_t pos = 80;
    for (size_t i = 64; i < 76; i += 4) {
        const uint32_t size = be32(tail + i);
        if (!size) continue;
        if (size <= 64 || size > bytes - pos) return fail("invalid CookedPS3 MSF length");
        const uint8_t* msf = tail + pos;
        if ((std::memcmp(msf, "MSFC", 4) && std::memcmp(msf, "MSFD", 4)) || be32(msf + 4) != 7)
            return fail("expected CookedPS3 MSF type 7");
        const uint32_t ch = be32(msf + 8), hz = be32(msf + 16), payload = size - 64;
        if ((ch != 2 && (ch != 1 || paired)) || (rate && hz != rate) ||
            be32(msf + 12) != payload || be32(msf + 20) != (ch == 1 ? 0x30u : 0x70u) ||
            be32(msf + 24) != 0 || be32(msf + 28) != payload)
            return fail("inconsistent CookedPS3 MSF header");
        const uint32_t count = mp3_frame_count(msf + 64, payload, ch, hz);
        if (!count || (frames && frames != count))
            return fail("invalid or unaligned CookedPS3 MP3 stream");
        streams.push_back({tail_offset + pos + 64, payload});
        channels += ch;
        rate = hz;
        total += payload;
        frames = count;
        pos += size;
    }
    if (pos != bytes || uint64_t(frames) * channels * 2 > UINT32_MAX)
        return fail("invalid CookedPS3 payload size");
    if ((wave->channels && wave->channels != int(channels)) ||
        (wave->sample_rate && wave->sample_rate != int(rate)))
        return fail("CookedPS3 channel count or sample rate differs from tags");
    if (wave->raw_pcm_bytes) {
        const uint32_t stride = channels * 2;
        const uint32_t expected = uint32_t(wave->raw_pcm_bytes) / stride;
        if (wave->raw_pcm_bytes < 0 || wave->raw_pcm_bytes % stride ||
            frames < expected || frames - expected > 2048)
            return fail("CookedPS3 MP3 frame count differs from RawPCMDataSize");
    }
    wave->codec = AudioCodec::Mp3;
    wave->xma = {};
    wave->format.clear();
    wave->sample_rate = int(rate);
    wave->channels = int(channels);
    wave->payload_offset = streams.front().offset;
    wave->payload_bytes = total;
    wave->mp3_streams = std::move(streams);
    wave->mp3_frames = frames;
    wave->problem.clear();
    return true;
}

static bool parse_pc_wave(const uint8_t* tail, size_t bytes, size_t base, AudioWaveInfo& wave) {
    auto fail = [&](const char* why) {
        wave.problem = why;
        return false;
    };
    if (bytes > UINT32_MAX || base > UINT32_MAX - bytes) return fail("PC wave range overflow");
    // FByteBulkData: RawData, CompressedPCData, Xbox360, PS3. Offsets are
    // absolute in the expanded package, including for zero-length records.
    size_t pos = 0, start = 0, size = 0;
    for (int i = 0; i < 4; ++i) {
        if (bytes - pos < 16) return fail("short PC wave bulk header");
        const uint8_t* h = tail + pos;
        const uint32_t n = le32(h + 8);
        pos += 16;
        if (le32(h) || le32(h + 4) != n || le32(h + 12) != base + pos || n > bytes - pos)
            return fail("invalid PC wave inline bulk");
        if (i < 2 && n) {
            start = pos;
            size = n;
        }
        pos += n;
    }
    if (pos != bytes || !size) return fail("invalid PC wave tail extent");
    const uint8_t* p = tail + start;
    int channels = 0, rate = 0;
    AudioCodec codec;
    if (size >= 58 && !std::memcmp(p, "OggS", 4)) {
        if (p[4] || !(p[5] & 2) || p[26] != 1 || p[27] != 30 ||
            std::memcmp(p + 28, "\x01vorbis", 7) || le32(p + 35))
            return fail("invalid Vorbis identification packet");
        channels = p[39];
        rate = int(le32(p + 40));
        codec = AudioCodec::OggVorbis;
    } else if (size >= 12 && !std::memcmp(p, "RIFF", 4) && le32(p + 4) == size - 8 &&
               !std::memcmp(p + 8, "WAVE", 4)) {
        size_t data = 0, length = 0;
        for (size_t at = 12; at < size;) {
            if (size - at < 8) return fail("short WAV chunk");
            const uint8_t* chunk = p + at;
            const size_t n = le32(chunk + 4);
            at += 8;
            if (n > size - at || (n & 1) > size - at - n) return fail("invalid WAV chunk");
            if (!std::memcmp(chunk, "fmt ", 4)) {
                if (n < 16 || le16(p + at) != 1 || le16(p + at + 14) != 16)
                    return fail("expected PCM16 WAV");
                channels = le16(p + at + 2);
                rate = int(le32(p + at + 4));
                if (le16(p + at + 12) != channels * 2) return fail("invalid PCM16 block alignment");
            } else if (!std::memcmp(chunk, "data", 4)) {
                data = at;
                length = n;
            }
            at += n + (n & 1);
        }
        if (!channels || !length || length % (channels * 2)) return fail("invalid PCM16 frames");
        start += data;
        size = length;
        codec = AudioCodec::Pcm16;
    } else {
        return fail("unknown PC wave container");
    }
    if (channels < 1 || channels > 8 || rate <= 0 ||
        (wave.channels && channels != wave.channels) || (wave.sample_rate && rate != wave.sample_rate))
        return fail("PC wave channel count or sample rate mismatch");
    wave.channels = channels;
    wave.sample_rate = rate;
    wave.codec = codec;
    wave.payload_offset = base + start;
    wave.payload_bytes = uint32_t(size);
    wave.problem.clear();
    return true;
}

bool audio_read_wave_payload(const Package& pkg, int32_t export_index, AudioWaveInfo* wave,
                             std::string* error) {
    if (!wave) return false;
    wave->mp3_streams.clear();
    wave->mp3_frames = 0;
    size_t tail = 0;
    std::string why;
    std::vector<uint8_t> body;
    if (!read_audio_body(pkg, export_index, body, &tail, &why)) {
        wave->problem = why;
        if (error) *error = why;
        return false;
    }
    const ExportEntry& ex = pkg.exports()[size_t(export_index)];
    wave->tail_offset = tail;
    const uint8_t* t = body.data() + tail;
    const size_t n = body.size() - tail;
    if (pkg.summary().is_me()) {
        const bool ok = parse_pc_wave(t, n, size_t(ex.serial_offset) + tail, *wave);
        if (!ok && error) *error = wave->problem;
        return ok;
    }
    AudioXmaHeader h;
    uint32_t off = 0, count = 0;
    if (audio_parse_xma_header(t, n, &h, &off, &count, &why)) {
        wave->codec = AudioCodec::Xma2;
        wave->xma = h;
        wave->format.assign(t + 60, t + 112);
        wave->payload_offset = size_t(ex.serial_offset) + tail + off;
        wave->payload_bytes = count;
        wave->problem.clear();
        return true;
    }
    if (n >= 84 && !std::memcmp(t + 80, "MSF", 3)) {
        if (audio_parse_ps3_wave(t, n, size_t(ex.serial_offset) + tail, wave, &why)) return true;
        wave->problem = why;
        if (error) *error = why;
        return false;
    }
    if (n == 64 && be32(t + 52) == 0 && be32(t + 56) == 0) {
        wave->problem = "empty SoundNodeWave bulk data";
        if (error) *error = wave->problem;
        return false;
    }
    if (n >= 4 && !std::memcmp(t, "OggS", 4)) {
        wave->codec = AudioCodec::OggVorbis;
        wave->payload_offset = size_t(ex.serial_offset) + tail;
        wave->payload_bytes = uint32_t(n);
        wave->problem.clear();
        return true;
    }
    if (n >= 4 && (!std::memcmp(t, "RIFF", 4) || !std::memcmp(t, "FSB4", 4) ||
                   !std::memcmp(t, "MSFC", 4))) {
        wave->codec = AudioCodec::Unknown;
        wave->payload_offset = size_t(ex.serial_offset) + tail;
        wave->payload_bytes = uint32_t(n);
        wave->problem = "unhandled cooked container at the native tail";
        return false;
    }
    wave->problem = why.empty() ? "no XMA2 or recognised container in the native tail" : why;
    return false;
}

// ---------------------------------------------------------------- IMA ADPCM

namespace {
const int16_t kImaStep[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55,
    60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
    1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
    20350, 22385, 24623, 27086, 29794, 32767};
const int8_t kImaIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

int16_t clamp_i16(int32_t v) {
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return int16_t(v);
}

int16_t ima_step_sample(int16_t predictor, int index, int nibble, int* next_index) {
    const int step = kImaStep[index];
    int diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    int32_t p = predictor;
    p += (nibble & 8) ? -diff : diff;
    *next_index = index + kImaIndex[nibble & 15];
    if (*next_index < 0) *next_index = 0;
    if (*next_index > 88) *next_index = 88;
    return clamp_i16(p);
}

// A signed delta above bit 11 and the next row offset in bits 4..10.
// The largest delta (61436) still fits after scaling. The low four bits
// are free for the next nibble, so no row multiply is needed per sample.
struct ImaSteps {
    int32_t entry[89 * 16];
    ImaSteps() {
        for (int index = 0; index < 89; ++index)
            for (int nibble = 0; nibble < 16; ++nibble) {
                const int step = kImaStep[index];
                int diff = step >> 3;
                if (nibble & 1) diff += step >> 2;
                if (nibble & 2) diff += step >> 1;
                if (nibble & 4) diff += step;
                const int next = std::clamp(index + int(kImaIndex[nibble]), 0, 88);
                entry[index * 16 + nibble] = ((nibble & 8) ? -diff : diff) * 4096 + next * 16;
            }
    }
};
const ImaSteps ima_steps;

int ima_best_nibble(int16_t predictor, int index, int16_t target) {
    int best = 0;
    int best_err = 1 << 30;
    for (int n = 0; n < 16; ++n) {
        int next = index;
        const int16_t s = ima_step_sample(predictor, index, n, &next);
        const int err = std::abs(int(s) - int(target));
        if (err < best_err) {
            best_err = err;
            best = n;
        }
    }
    return best;
}
}  // namespace

size_t ima_samples_per_block() { return kImaSamplesPerBlock; }

size_t ima_encoded_size(size_t frames, int channels) {
    if (frames == 0 || channels <= 0) return 0;
    const size_t blocks = (frames + ima_samples_per_block() - 1) / ima_samples_per_block();
    // 4-byte header + 256 nibble bytes = 260 bytes per channel block.
    return blocks * size_t(channels) * 260;
}

bool ima_encode(const int16_t* pcm, size_t frames, int channels, std::vector<uint8_t>* out) {
    if (!out || (!pcm && frames != 0) || channels <= 0 || channels > 8) return false;
    out->clear();
    out->reserve(ima_encoded_size(frames, channels));
    const size_t blocks = (frames + 511) / 512;
    std::vector<int> state_index(size_t(channels), 0);
    for (int c = 0; c < channels; ++c) {
        for (size_t b = 0; b < blocks; ++b) {
            const size_t start = b * 512;
            const size_t count = std::min<size_t>(512, frames - start);
            if (count == 0) break;
            int16_t predictor = pcm[start * size_t(channels) + size_t(c)];
            int index = state_index[size_t(c)];
            put_le16(out, uint16_t(predictor));
            out->push_back(uint8_t(index));
            out->push_back(0);
            uint8_t packed = 0;
            for (size_t i = 1; i < 512; ++i) {
                int nibble = 0;
                if (i < count) {
                    const int16_t target = pcm[(start + i) * size_t(channels) + size_t(c)];
                    nibble = ima_best_nibble(predictor, index, target);
                    int next = index;
                    predictor = ima_step_sample(predictor, index, nibble, &next);
                    index = next;
                }
                if ((i & 1) == 1) {
                    packed = uint8_t(nibble);
                } else {
                    packed |= uint8_t(nibble << 4);
                    out->push_back(packed);
                }
            }
            out->push_back(packed);  // nibble 511 starts the last byte
            state_index[size_t(c)] = index;
        }
    }
    return true;
}

static bool ima_decode_slow(const uint8_t* data, size_t blocks, int channels, size_t frames, std::vector<int16_t>* pcm) {
    pcm->assign(frames * size_t(channels), 0);
    size_t at = 0;
    for (int c = 0; c < channels; ++c) {
        for (size_t b = 0; b < blocks; ++b) {
            const size_t start = b * kImaSamplesPerBlock;
            const size_t count = std::min<size_t>(kImaSamplesPerBlock, frames - start);
            int16_t predictor = int16_t(le16(data + at));
            int index = data[at + 2];
            if (index > 88) return false;
            at += 4;
            (*pcm)[start * size_t(channels) + size_t(c)] = predictor;
            for (size_t i = 1; i < kImaSamplesPerBlock; ++i) {
                const uint8_t packed = data[at + (i - 1) / 2];
                int next = index;
                predictor = ima_step_sample(predictor, index, ((i - 1) & 1) ? (packed >> 4) : (packed & 15), &next);
                index = next;
                if (i < count) (*pcm)[(start + i) * size_t(channels) + size_t(c)] = predictor;
            }
            at += 256;
        }
    }
    return true;
}

bool ima_decode(const uint8_t* data, size_t bytes, int channels, size_t frames,
                std::vector<int16_t>* pcm) {
    if (!pcm || (!data && bytes != 0) || channels <= 0 || channels > 8) return false;
    if (frames == 0) {
        pcm->clear();
        return true;
    }
    const size_t blocks = (frames + kImaSamplesPerBlock - 1) / kImaSamplesPerBlock;
    if (bytes < blocks * size_t(channels) * 260) return false;
    if (mixer_slow) return ima_decode_slow(data, blocks, channels, frames, pcm);
    pcm->resize(frames * size_t(channels));
    size_t at = 0;
    for (int c = 0; c < channels; ++c) {
        for (size_t b = 0; b < blocks; ++b) {
            const size_t start = b * kImaSamplesPerBlock;
            const size_t count = std::min<size_t>(kImaSamplesPerBlock, frames - start);
            if (count == 0) break;
            int32_t predictor = int16_t(le16(data + at));
            int32_t index = data[at + 2];
            if (index > 88) return false;
            const uint8_t* packed = data + at + 4;
            int16_t* out = pcm->data() + start * size_t(channels) + size_t(c);
            *out = int16_t(predictor);
            int offset = index * 16;
            const auto step = [&](int nibble) {
                const int32_t row = ima_steps.entry[offset + nibble];
                offset = row & 0x7f0;
                const int32_t sample = predictor + (row >> 12);
#if defined(__arm__) && defined(__ARM_FEATURE_SAT)
                predictor = __ssat(sample, 16);
#else
                predictor = clamp_i16(sample);
#endif
                *(out += channels) = int16_t(predictor);
            };
            size_t left = count - 1;
            for (; left >= 2; left -= 2, ++packed) {
                const uint8_t pair = *packed;
                step(pair & 15);
                step(pair >> 4);
            }
            if (left) step(*packed & 15);
            at += 260;
        }
    }
    return true;
}

std::vector<uint8_t> audio_pcm16le(const int16_t* pcm, size_t samples) {
    std::vector<uint8_t> out(samples * 2);
    for (size_t i = 0; i < samples; ++i) {
        out[i * 2] = uint8_t(uint16_t(pcm[i]) & 0xFF);
        out[i * 2 + 1] = uint8_t(uint16_t(pcm[i]) >> 8);
    }
    return out;
}

// ---------------------------------------------------------------- categories

std::string audio_category_for_class(const std::string& sound_class) {
    std::string lower;
    lower.reserve(sound_class.size());
    for (char c : sound_class) lower.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    if (lower.find("music") != std::string::npos) return "music";
    if (lower.find("ambient") != std::string::npos) return "ambience";
    if (lower.find("vo") != std::string::npos || lower.find("voice") != std::string::npos ||
        lower.find("dialog") != std::string::npos || lower.find("speech") != std::string::npos)
        return "dialogue";
    return "sfx";
}

// ---------------------------------------------------------------- manifest

std::string audio_manifest_header() {
    return "kind\tpackage\tobject\tcodec\tsample_rate\tchannels\tframes\tbytes\tfile\t"
           "category\tloop_begin\tloop_length\tvolume\tpitch\n";
}

std::string audio_manifest_line(const AudioWaveInfo& wave, const std::string& codec,
                                const std::string& category, const std::string& file,
                                uint32_t bytes_on_disk) {
    char buf[512];
    std::snprintf(buf, sizeof buf, "wave\t%s\t%s\t%s\t%d\t%d\t%u\t%u\t%s\t%s\t%u\t%u\t%.4f\t%.4f\n",
                  wave.package.c_str(), wave.path.c_str(), codec.c_str(), wave.sample_rate,
                  wave.channels, wave.pcm_frames, bytes_on_disk, file.c_str(),
                  category.c_str(), wave.xma.loop_begin, wave.xma.loop_length,
                  double(wave.volume), double(wave.pitch));
    return buf;
}

std::string audio_cue_tree(const AudioCueInfo& cue, const AudioInventory& inv) {
    std::string out;
    char head[256];
    std::snprintf(head, sizeof head, "%s.%s class=%s category=%s nodes=%llu waves=%llu",
                  cue.package.c_str(), cue.path.c_str(), cue.sound_class.c_str(),
                  cue.category.c_str(), static_cast<unsigned long long>(cue.nodes.size()),
                  static_cast<unsigned long long>(cue.waves.size()));
    out += head;
    out += "\n";
    for (const AudioNodeInfo& n : cue.nodes) {
        std::string line(size_t(n.depth + 1) * 2, ' ');
        line += n.cls;
        if (n.wave_index >= 0 && size_t(n.wave_index) < inv.waves.size())
            line += " wave=" + inv.waves[size_t(n.wave_index)].name;
        if (n.cls == "SoundNodeRandom") {
            char b[96];
            std::snprintf(b, sizeof b, " weights=%llu",
                          static_cast<unsigned long long>(n.weights.size()));
            line += b;
        } else if (n.cls == "SoundNodeMixer" || n.cls == "SoundNodeConcatenator") {
            char b[96];
            std::snprintf(b, sizeof b, " inputs=%llu",
                          static_cast<unsigned long long>(n.input_volume.size()));
            line += b;
        } else if (n.cls == "SoundNodeAttenuation" || n.cls == "SoundNodeAmbient") {
            char b[160];
            std::snprintf(b, sizeof b, " radius=%.0f..%.0f dBmax=%.0f model=%d",
                          double(n.radius_min), double(n.radius_max),
                          double(n.db_attenuation_at_max), n.distance_model);
            line += b;
        } else if (n.cls == "SoundNodeLooping") {
            char b[96];
            std::snprintf(b, sizeof b, " indefinite=%d count=%.1f", n.loop_indefinitely ? 1 : 0,
                          double(n.loop_count));
            line += b;
        } else if (n.cls == "SoundNodeModulator") {
            char b[128];
            std::snprintf(b, sizeof b, " volume=%.2f..%.2f pitch=%.2f..%.2f",
                          double(n.volume_min), double(n.volume_max), double(n.pitch_min),
                          double(n.pitch_max));
            line += b;
        }
        out += line;
        out += "\n";
    }
    return out;
}

// ---------------------------------------------------------------- inventory

namespace {

// The runtime-side reference of a wave leaf: package name and object path with
// the package prefix removed (the audio-manifest.txt key).
void fill_wave_ref(Object* o, AudioNodeInfo* n) {
    if (!o) return;
    n->wave_package = o->package ? o->package->name() : std::string();
    std::string path = o->path();
    if (!n->wave_package.empty() && path.rfind(n->wave_package + ".", 0) == 0)
        path = path.substr(n->wave_package.size() + 1);
    n->wave_object = path;
    n->wave_volume = get_float(o, "Volume", 1.0f);
    n->wave_pitch = get_float(o, "Pitch", 1.0f);
    n->wave_duration = get_float(o, "Duration", 0.0f);
    n->wave_looping = get_bool(o, "bLoopingSound", false);
}

bool pc_audio(const Object* o) {
    return o->package && o->package->summary().is_me();
}

bool read_subtitles(Object* o, const char* field, AudioWaveInfo& w) {
    Property* p = find_prop(o, field);
    if (!p) return true;
    if (!o->props || p->pk != PropKind::Array) return false;
    const auto* a = reinterpret_cast<const ScriptArray*>(o->props + p->offset);
    w.subtitle_count = a->num;
    if (!a->num) return true;
    if (a->num < 0 || !a->data) return false;
    Property* inner = prop_inner(p);
    if (!inner || inner->pk != PropKind::Struct) return false;
    Struct* type = prop_struct_type(inner);
    const int stride = prop_element_stride(inner);
    if (!type || stride <= 0) return false;
    const Property* text = type->find_prop(names().make("Text"));
    const Property* time = type->find_prop(names().make("Time"));
    if (!text || text->pk != PropKind::Str || !time || time->pk != PropKind::Float) return false;
    if (text->offset < 0 || text->offset > stride - int(sizeof(ScriptArray)) ||
        time->offset < 0 || time->offset > stride - int(sizeof(float))) return false;
    for (int i = 0; i < a->num; ++i) {
        const auto* entry = static_cast<const uint8_t*>(a->data) + size_t(i) * stride;
        AudioSubtitle sub;
        sub.text = str_get(*reinterpret_cast<const ScriptArray*>(entry + text->offset));
        std::memcpy(&sub.time, entry + time->offset, sizeof sub.time);
        w.subtitles.push_back(std::move(sub));
    }
    return true;
}

void read_sound_group(Object* o, AudioCueInfo& cue) {
    cue.sound_group = get_name(o, "SoundGroup");
    cue.sound_class = get_name(o, "SoundClass");
    cue.category = audio_category_for_class(cue.sound_class);
    if (!pc_audio(o)) return;
    // v536 has leaf groups, not SoundClass. Login adjusts the parent gain.
    const auto group = NameTable::lower(cue.sound_group);
    cue.pc_audio = true;
    if (group.find("music") != std::string::npos) {
        cue.sound_class = "Music";
        cue.category = "music";
    } else if (group.rfind("dialogue", 0) == 0 || group.rfind("vo", 0) == 0) {
        cue.sound_class = "VO";
        cue.category = "dialogue";
    } else {
        cue.sound_class = "SFX";
        cue.category = group.find("ambient") != std::string::npos ? "ambience" : "sfx";
    }
}

// SP00 uses FRawDistributionFloat pointing at DistributionFloatUniform
// objects, not the later scalar Min/Max tags.
void pc_range(Object* o, const char* key, float& low, float& high) {
    Object* dist = struct_object(o, key, "Distribution");
    if (!dist) return;
    const float constant = get_float(dist, "Constant", low);
    low = get_float(dist, "Min", constant);
    high = get_float(dist, "Max", constant);
    if (high < low) std::swap(low, high);
}

float pc_midpoint(Object* o, const char* key) {
    float low = 0, high = 0;
    pc_range(o, key, low, high);
    return (low + high) * 0.5f;
}

// v536 embeds FSoundSlot structs, not object pointers. Return the waves as
// normal children so inventory, bank warming and live capture agree.
std::vector<Object*> ambient_slots(Object* o, AudioNodeInfo& n, int* empty_slots) {
    std::vector<Object*> waves;
    Property* p = find_prop(o, "SoundSlots");
    if (!p || p->pk != PropKind::Array || !o->props) return waves;
    Property* inner = prop_inner(p);
    Struct* type = prop_struct_type(inner);
    if (!type) return waves;
    auto* wave = type->find_prop(names().make("Wave"));
    if (!wave || wave->pk != PropKind::Object) return waves;
    const auto* slots = reinterpret_cast<const ScriptArray*>(o->props + p->offset);
    const int stride = prop_element_stride(inner);
    n.weights.clear();
    n.input_volume.clear();
    for (int i = 0; slots->data && stride > 0 && i < slots->num; ++i) {
        const auto* slot = static_cast<const uint8_t*>(slots->data) + size_t(i) * stride;
        Object* child = nullptr;
        std::memcpy(&child, slot + wave->offset, sizeof child);
        if (!child) {
            if (empty_slots) ++*empty_slots;
            continue;
        }
        auto scalar = [&](const char* name) {
            auto* field = type->find_prop(names().make(name));
            float value = 1.f;
            if (field && field->pk == PropKind::Float)
                std::memcpy(&value, slot + field->offset, sizeof value);
            return value;
        };
        waves.push_back(child);
        n.weights.push_back(scalar("Weight"));
        n.input_volume.push_back(scalar("VolumeScale"));
        n.slot_pitch.push_back(scalar("PitchScale"));
    }
    return waves;
}

std::vector<Object*> read_node(Object* o, AudioNodeInfo& n, int* empty_slots, bool pc) {
    n.weights = float_array(o, "Weights");
    n.input_volume = float_array(o, "InputVolume");
    n.randomize_without_replacement = get_bool(o, "bRandomizeWithoutReplacement", false);
    n.cross_fade_inputs = array_count(o, "CrossFadeInput");
    n.loop_indefinitely = get_bool(o, "bLoopIndefinitely", false);
    n.falloff_distance = get_float(o, "FalloffDistance", 0);
    n.db_attenuation_at_max = get_float(o, "dBAttenuationAtMax", 0);
    n.attenuate = get_bool(o, "bAttenuate", true);
    n.spatialize = get_bool(o, "bSpatialize", true);
    n.wave_parameter = get_name(o, "WaveParameterName");
    auto children = object_array(o, "ChildNodes");
    if (!pc) {
        n.volume_min = get_float(o, "VolumeMin", n.volume_min);
        n.volume_max = get_float(o, "VolumeMax", n.volume_max);
        n.pitch_min = get_float(o, "PitchMin", n.pitch_min);
        n.pitch_max = get_float(o, "PitchMax", n.pitch_max);
        n.loop_count = get_float(o, "LoopCountMax", get_float(o, "LoopCountMin", 0));
        n.delay_min = get_float(o, "DelayMin", 0);
        n.delay_max = get_float(o, "DelayMax", 0);
        n.radius_min = get_float(o, "RadiusMin", 0);
        n.radius_max = get_float(o, "RadiusMax", 0);
        n.lpf_radius_min = get_float(o, "LPFRadiusMin", 0);
        n.lpf_radius_max = get_float(o, "LPFRadiusMax", 0);
        n.distance_model = n.distance_algorithm = get_int(o, "DistanceAlgorithm", 0);
        return children;
    }
    const bool ambient = n.cls == "SoundNodeAmbient" || n.cls == "SoundNodeAmbientNonLoop";
    if (n.cls == "SoundNodeModulator" || ambient) {
        pc_range(o, "VolumeModulation", n.volume_min, n.volume_max);
        pc_range(o, "PitchModulation", n.pitch_min, n.pitch_max);
    }
    if (n.cls == "TdSoundNodeVelocity") {
        auto& v = n.velocity;
        v.min_speed = get_float(o, "MinSpeed");
        v.max_speed = get_float(o, "MaxSpeed");
        v.rise = get_float(o, "FadeInTimeFilter");
        v.fall = get_float(o, "FadeOutTimeFilter");
        v.source = uint8_t(get_int(o, "TypeOfSpeed"));
        v.curve = uint8_t(get_int(o, "InterpolationMethod"));
        if (get_bool(o, "bModulateVolume")) {
            v.min_volume = get_float(o, "VolumeAtMinSpeed");
            v.max_volume = get_float(o, "VolumeAtMaxSpeed");
        }
        if (get_bool(o, "bModulatePitch")) {
            v.min_pitch = get_float(o, "PitchAtMinSpeed");
            v.max_pitch = get_float(o, "PitchAtMaxSpeed");
        }
    } else if (n.cls == "SoundNodeDelay") {
        pc_range(o, "DelayDuration", n.delay_min, n.delay_max);
    } else if (n.cls == "TdSoundNodeADSR") {
        auto& e = n.envelope;
        e.attack_curve = uint8_t(get_int(o, "AttackInterpolationMethod"));
        e.decay_curve = uint8_t(get_int(o, "DecayInterpolationMethod"));
        e.release_curve = uint8_t(get_int(o, "ReleaseInterpolationMethod"));
        e.volume = get_bool(o, "bModulateVolume");
        e.pitch = get_bool(o, "bModulatePitch");
        const char* parts[] = {"Attack", "Decay", "Sustain", "Release"};
        for (int i = 0; i < 4; ++i) pc_range(o, parts[i], n.envelope_range[i][0], n.envelope_range[i][1]);
    } else if (n.cls == "TdSoundNodeMixGroup" || n.cls == "TdSoundNodeDuckTrigger") {
        const auto rows = apt::property(o, "MixGroups");
        for (int i = 0; i < rows.array().num; ++i) n.mix_names.push_back(rows.element(i).as<Name>(PropKind::Name));
        // The numbers that the editor left in the node count too, once each: they are saved with it (0122930F adds to them).
        const auto numbers = apt::property(o, "MixGroupIDs");
        for (int i = 0; i < numbers.array().num; ++i) n.mix_groups.push_back(numbers.element(i).as<int32_t>(PropKind::Int));
        n.duck_others = get_bool(o, "bInvertMixGroupSelection");
        n.duck_level = get_float(o, "DuckLevel");
        n.duck_seconds = get_float(o, "DuckDuration");
    } else if (n.cls == "TdSoundNodeSlowMotion") {
        n.slow = {uint8_t(get_int(o, "PitchInterpolationMethod")), get_bool(o, "bModulateVolume"), get_bool(o, "bModulatePitch")};
    } else if (n.cls == "TdSoundNodeRelativePosition") {
        n.place.once = get_bool(o, "bCalculateOnce");
        n.place.eyes = get_bool(o, "bRelativeToCamera");
        n.place.beside = apt::property(o, "RelativePos").as<Vec3>(PropKind::Struct);
    } else if (n.cls == "SoundNodeOscillator") {
        n.oscillator.volume = get_bool(o, "bModulateVolume");
        n.oscillator.pitch = get_bool(o, "bModulatePitch");
        const char* parts[] = {"Amplitude", "Frequency", "Offset", "Center"};
        for (int i = 0; i < 4; ++i) pc_range(o, parts[i], n.oscillator_range[i][0], n.oscillator_range[i][1]);
    } else if (n.cls == "SoundNodeLooping") {
        n.loop_count = pc_midpoint(o, "LoopCount");
        float least = 0.f;
        pc_range(o, "LoopCount", least, n.loop_max);
    } else if (n.cls == "SoundNodeAttenuation" || n.cls == "TdSoundNodeAttenuation" || ambient) {
        const auto radius = [&](int which, const char* key) {
            float low = 0, high = 0;
            pc_range(o, key, low, high);
            n.radius_spread[which] = (high - low) * 0.5f;
            return (low + high) * 0.5f;
        };
        n.radius_min = radius(0, "MinRadius");
        n.radius_max = radius(1, "MaxRadius");
        n.low_pass = get_bool(o, "bAttenuateWithLowPassFilter");
        if (n.low_pass) {
            n.lpf_radius_min = radius(2, "LPFMinRadius");
            n.lpf_radius_max = radius(3, "LPFMaxRadius");
        }
        n.distance_model = n.distance_algorithm = get_int(o, "DistanceModel");
        if (n.cls == "SoundNodeAmbientNonLoop") {
            pc_range(o, "DelayTime", n.delay_min, n.delay_max);
            return ambient_slots(o, n, empty_slots);
        }
    }
    // Silent input sockets are serialized as index 0. Compact their matching
    // coefficients too, otherwise Random can pick a nonexistent child.
    if (n.cls == "SoundNodeRandom") {
        // 00B7F0EF: the PC picks an empty slot like another one, and that play is silent.
        n.weights.resize(children.size(), 1.f);
        if (empty_slots) *empty_slots += int(std::count(children.begin(), children.end(), nullptr));
        return children;
    }
    if (!n.input_volume.empty()) n.input_volume.resize(children.size(), 1.f);
    for (size_t i = children.size(); i-- > 0;) {
        if (children[i]) continue;
        if (empty_slots) ++*empty_slots;
        children.erase(children.begin() + i);
        if (i < n.weights.size()) n.weights.erase(n.weights.begin() + i);
        if (i < n.input_volume.size()) n.input_volume.erase(n.input_volume.begin() + i);
    }
    return children;
}

struct Builder {
    explicit Builder(Linker& l) : lk(l) {}
    Linker& lk;
    AudioInventory* out = nullptr;
    std::unordered_set<std::string> level;
    std::unordered_map<Object*, int> wave_index;
    std::unordered_map<Object*, int> cue_index;
    std::unordered_set<Object*> visited_nodes;

    Class* wave_class = nullptr;
    Class* cue_class = nullptr;
    Class* node_class = nullptr;
    Class* ambient_class = nullptr;
    Class* audio_component_class = nullptr;
    Class* play_sound_class = nullptr;
    Class* play_music_class = nullptr;
    Class* set_mode_class = nullptr;

    bool in_level(Object* o) const {
        return o && o->package && level.count(o->package->name()) != 0;
    }

    std::string pkg_of(Object* o) const {
        return o && o->package ? o->package->name() : std::string();
    }

    std::string object_path(Object* o) const {
        if (!o) return std::string();
        std::string p = o->path();
        const std::string pkg = pkg_of(o);
        if (!pkg.empty() && p.rfind(pkg + ".", 0) == 0) p = p.substr(pkg.size() + 1);
        return p;
    }

    int add_wave(Object* o) {
        if (!o || !o->package) return -1;
        auto it = wave_index.find(o);
        if (it != wave_index.end()) return it->second;
        if (o->export_index < 0) return -1;
        AudioWaveInfo w;
        w.package = pkg_of(o);
        w.path = object_path(o);
        w.name = names().str(o->name);
        w.export_index = o->export_index;
        w.sample_rate = int(get_int(o, "SampleRate", 0));
        w.channels = int(get_int(o, "NumChannels", 0));
        w.duration = get_float(o, "Duration", 0);
        w.raw_pcm_bytes = get_int(o, pc_audio(o) ? "SampleDataSize" : "RawPCMDataSize", 0);
        w.looping_sound = get_bool(o, "bLoopingSound", false);
        w.procedural = get_bool(o, "bProcedural", false);
        w.mature = get_bool(o, "bMature", false);
        w.volume = get_float(o, "Volume", 1.0f);
        w.pitch = get_float(o, "Pitch", 1.0f);
        w.compression_quality = get_int(o, "CompressionQuality", 0);
        w.spoken_text = get_str(o, "SpokenText");
        if (w.channels <= 0 && w.xma.channels > 0) w.channels = w.xma.channels;
        std::string err;
        const bool payload_ok = audio_read_wave_payload(*o->package, o->export_index, &w, &err);
        if (!payload_ok && w.problem.empty()) w.problem = err;
        bool subtitles_ok = true;
        if (pc_audio(o)) {
            w.manual_wrap = get_bool(o, "bManualWordWrap");
            w.single_line = get_bool(o, "bSingleLine");
            w.suppress_subtitles = get_bool(o, "bSuppressSubtitles");
            // Parse after the native payload, which resets the diagnostic.
            // LocalizedSubtitles is an alternative, never a second timeline.
            subtitles_ok = read_subtitles(o, "Subtitles", w) &&
                           (w.subtitle_count || read_subtitles(o, "LocalizedSubtitles", w));
            if (!subtitles_ok) w.problem = "unsupported subtitle array layout";
        } else {
            w.subtitle_count = array_count(o, "Subtitles") + array_count(o, "LocalizedSubtitles");
        }
        if (!payload_ok || !subtitles_ok) ++out->wave_problems;
        if (w.sample_rate <= 0 && w.xma.sample_rate > 0) w.sample_rate = int(w.xma.sample_rate);
        if (w.sample_rate <= 0) w.sample_rate = w.xma.sample_rate;
        if (w.channels <= 0) w.channels = w.xma.channels;
        const int index = int(out->waves.size());
        out->waves.push_back(std::move(w));
        wave_index[o] = index;
        ++out->waves_per_package[pkg_of(o)];
        ++out->codec_counts[audio_codec_name(out->waves.back().codec)];
        if (!in_level(o)) ++out->shared_waves;
        return index;
    }

    int capture_node(Object* o, int parent, int depth, AudioCueInfo* cue) {
        if (!o || depth > 64) return -1;
        // The offline cook streams localization after MeRuntime::boot. The
        // original child still points at the linker's import placeholder.
        if (o->synthesized && lk.profile() == GameProfile::MirrorsEdge) {
            Object* wave = lk.find(o->path(), "SoundNodeWave");
            if (wave && wave->is_a(wave_class)) o = wave;
        }
        if (visited_nodes.count(o)) return -1;
        visited_nodes.insert(o);
        if (!o->cls) { ++out->graph_missing; return -1; }
        AudioNodeInfo n;
        n.path = object_path(o);
        n.cls = class_name(o);
        n.parent = parent;
        n.depth = depth;
        const auto children = read_node(o, n, &out->empty_slots, pc_audio(o));

        if (!n.loop_indefinitely && n.loop_count > 0 && cue->loop_count < 0)
            cue->loop_count = int32_t(n.loop_count);

        if (o->cls == wave_class || (wave_class && o->is_a(wave_class))) {
            n.wave_index = add_wave(o);
            if (n.wave_index >= 0) cue->waves.push_back(n.wave_index);
            fill_wave_ref(o, &n);
        } else if (n.cls == "SoundNodeAmbient" ||
                   (n.cls == "SoundNodeAmbientNonLoop" && children.empty())) {
            if (Object* w = get_object(o, "Wave")) {
                n.wave_index = add_wave(w);
                if (n.wave_index >= 0) cue->waves.push_back(n.wave_index);
                fill_wave_ref(w, &n);
            }
        } else if (cue_class && o->is_a(cue_class)) {
            // A cue nested as a node: traverse its FirstNode.
            if (Object* first = get_object(o, "FirstNode"))
                capture_node(first, parent, depth, cue);
        }

        const int index = int(cue->nodes.size());
        cue->nodes.push_back(n);
        ++cue->node_classes[n.cls];
        ++out->cue_node_classes[n.cls];
        ++out->graph_nodes;
        cue->max_depth = std::max(cue->max_depth, depth);

        for (Object* child : children) {
            if (!child) {
                // The PC keeps an empty slot of a choice, and read_node has counted it: no sound is missing there.
                if (n.cls == "SoundNodeRandom" && pc_audio(o)) cue->nodes[size_t(index)].children.push_back(-1);
                else ++out->graph_missing;
                continue;
            }
            const int ci = capture_node(child, index, depth + 1, cue);
            if (ci >= 0) cue->nodes[size_t(index)].children.push_back(ci);
        }
        if (pc_audio(o)) visited_nodes.erase(o);  // shared leaves can occupy multiple slots
        return index;
    }

    void parse_cue(Object* o) {
        if (cue_index.count(o)) return;
        AudioCueInfo c;
        c.package = pkg_of(o);
        c.path = object_path(o);
        c.name = names().str(o->name);
        read_sound_group(o, c);
        c.volume_multiplier = get_float(o, "VolumeMultiplier", 1.0f);
        c.pitch_multiplier = get_float(o, "PitchMultiplier", 1.0f);
        c.duration = get_float(o, "Duration", 0);
        c.max_concurrent = get_int(o, "MaxConcurrentPlayCount", 0);
        c.never_above = get_int(o, "AbsoluteMaxConcurrentPlayCount", 0);
        c.time_to_live = get_float(o, "timeToLive", 0.f);
        c.max_audible_distance = get_float(o, "MaxAudibleDistance", 0);
        c.override_attenuation = get_bool(o, "bOverrideAttenuation", false);
        c.facefx_group = get_str(o, "FaceFXGroupName");
        c.facefx_anim = get_str(o, "FaceFXAnimName");
        visited_nodes.clear();
        if (Object* first = get_object(o, "FirstNode")) {
            c.first_node = capture_node(first, -1, 0, &c);
        }
        std::sort(c.waves.begin(), c.waves.end());
        c.waves.erase(std::unique(c.waves.begin(), c.waves.end()), c.waves.end());
        const int index = int(out->cues.size());
        out->cues.push_back(std::move(c));
        cue_index[o] = index;
        ++out->cues_per_package[pkg_of(o)];
        ++out->sound_classes[out->cues.back().sound_class];
        ++out->category_cues[out->cues.back().category];
    }

    void add_referenced_cue(Object* cue_obj, const char* field, int* cue_idx,
                            std::string* cue_path) {
        (void)field;
        if (!cue_obj) return;
        if (!cue_index.count(cue_obj) && !in_level(cue_obj) && cue_class &&
            cue_obj->is_a(cue_class))
            parse_cue(cue_obj);
        *cue_path = object_path(cue_obj);
        auto it = cue_index.find(cue_obj);
        if (it != cue_index.end()) *cue_idx = it->second;
    }

    void parse_ambient(Object* o) {
        AudioAmbientInfo a;
        a.package = pkg_of(o);
        a.path = object_path(o);
        Property* loc = find_prop(o, "Location");
        if (loc && loc->pk == PropKind::Struct && o->props) {
            Struct* s = prop_struct_type(loc);
            if (s) {
                auto read = [&](const char* n) {
                    Property* f = s->find_prop(names().make(n));
                    float v = 0;
                    if (f && f->pk == PropKind::Float)
                        std::memcpy(&v, o->props + loc->offset + f->offset, 4);
                    return v;
                };
                a.x = read("X");
                a.y = read("Y");
                a.z = read("Z");
            }
        }
        a.auto_play = get_bool(o, "bAutoPlay", false);
        a.is_playing = get_bool(o, "bIsPlaying", false);
        Object* comp = get_object(o, "AudioComponent");
        if (comp) {
            a.component_path = object_path(comp);
            Object* cue = get_object(comp, "SoundCue");
            if (cue) {
                add_referenced_cue(cue, "SoundCue", &a.cue_index, &a.cue_path);
            }
        }
        out->ambients.push_back(std::move(a));
    }

    void parse_seq_op(Object* o) {
        AudioSeqOpInfo s;
        s.package = pkg_of(o);
        s.path = object_path(o);
        s.cls = class_name(o);
        if (play_sound_class && o->is_a(play_sound_class)) {
            s.volume_multiplier = get_float(o, "VolumeMultiplier", 1.0f);
            s.pitch_multiplier = get_float(o, "PitchMultiplier", 1.0f);
            s.suppress_subtitles = get_bool(o, "bSuppressSubtitles", false);
            Object* cue = get_object(o, "PlaySound");
            add_referenced_cue(cue, "PlaySound", &s.cue_index, &s.cue_path);
        } else if (play_music_class && o->is_a(play_music_class)) {
            Object* cue = struct_object(o, "MusicTrack", "TheSoundCue");
            s.music_auto_play = struct_bool(o, "MusicTrack", "bAutoPlay", false);
            add_referenced_cue(cue, "MusicTrack", &s.cue_index, &s.cue_path);
            s.fade_in = struct_float(o, "MusicTrack", "FadeInTime", 0);
            s.fade_out = struct_float(o, "MusicTrack", "FadeOutTime", 0);
        } else if (set_mode_class && o->is_a(set_mode_class)) {
            Object* mode = get_object(o, "SoundMode");
            if (mode) s.sound_mode = object_path(mode);
        }
        out->seq_ops.push_back(std::move(s));
    }
};

// Live cue capture for the audio runtime. The same fields as the offline
// inventory; no payload is read (the converter's files carry the samples) and
// every node keeps its wave object reference in wave_package/wave_object.
struct LiveCapture {
    AudioCueInfo* cue = nullptr;
    const Package* package = nullptr;
    AudioImportedWave resolve;
    std::unordered_set<Object*> visited;

    static bool class_chain_has(const Object* o, const char* name) {
        if (!o || !o->cls) return false;
        for (const Class* c = o->cls; c; c = c->super_class())
            if (same_name(names().str(c->name), name)) return true;
        return false;
    }
    static bool is_wave(const Object* o) { return class_chain_has(o, "SoundNodeWave"); }
    static bool is_cue(const Object* o) { return class_chain_has(o, "SoundCue"); }

    std::string object_path(Object* o) const {
        if (!o) return std::string();
        std::string path = o->path();
        const std::string pkg = o->package ? o->package->name() : std::string();
        if (!pkg.empty() && path.rfind(pkg + ".", 0) == 0) path = path.substr(pkg.size() + 1);
        return path;
    }

    // Streaming leaves a synthesized, classless import when the localized
    // UPK is absent. Its outer chain still carries the full wave path. Check
    // the import class before looking it up. PC selects the language by
    // manifest directory; both languages use the same logical LOC key.
    int imported_wave(Object* o, int parent, int depth) {
        if (!resolve || !package || !o->synthesized || o->package ||
            o->kind != ObjKind::Object) return -1;
        const auto& imports = package->imports();
        const auto path = o->path();
        for (size_t i = 0; i < imports.size(); ++i) {
            const auto& im = imports[i];
            if (im.name != o->name || !same_name(names().str(im.class_package), "Engine") ||
                !same_name(names().str(im.class_name), "SoundNodeWave") ||
                package->path_of(-int32_t(i) - 1) != path) continue;
            AudioNodeInfo n;
            n.cls = "SoundNodeWave";
            n.depth = depth;
            n.parent = parent;
            n.wave_package = cue->package + (package->summary().is_me() ? "_LOC" : "_LOC_INT");
            n.path = n.wave_object = path;
            if (!resolve(n)) {
                // Standalone ME voice imports (e.g. the static TV spot)
                // use their original package, not the map's LOC namespace.
                const auto dot = path.find('.');
                if (!package->summary().is_me() || dot == path.npos) return -1;
                n.wave_package = path.substr(0, dot);
                n.path = n.wave_object = path.substr(dot + 1);
                if (!resolve(n)) return -1;
            }
            ++cue->node_classes[n.cls];
            cue->max_depth = std::max(cue->max_depth, depth);
            cue->nodes.push_back(std::move(n));
            return int(cue->nodes.size()) - 1;
        }
        return -1;
    }

    int capture(Object* o, int parent, int depth) {
        if (!o || depth > 64) return -1;
        if (visited.count(o)) return -1;
        visited.insert(o);
        if (!o->cls) {
            if (package && package->summary().is_me()) visited.erase(o);
            return imported_wave(o, parent, depth);
        }
        AudioNodeInfo n;
        n.path = object_path(o);
        n.cls = class_name(o);
        n.parent = parent;
        n.depth = depth;
        const auto children = read_node(o, n, nullptr, pc_audio(o));
        if (!n.loop_indefinitely && n.loop_count > 0 && cue->loop_count < 0)
            cue->loop_count = int32_t(n.loop_count);
        if (is_wave(o)) {
            fill_wave_ref(o, &n);
        } else if (n.cls == "SoundNodeAmbient" ||
                   (n.cls == "SoundNodeAmbientNonLoop" && children.empty())) {
            if (Object* w = get_object(o, "Wave")) fill_wave_ref(w, &n);
        } else if (is_cue(o)) {
            if (Object* first = get_object(o, "FirstNode")) capture(first, parent, depth);
        }
        const int index = int(cue->nodes.size());
        cue->nodes.push_back(n);
        ++cue->node_classes[n.cls];
        cue->max_depth = std::max(cue->max_depth, depth);
        for (Object* child : children) {
            if (!child) {
                if (n.cls == "SoundNodeRandom" && pc_audio(o)) cue->nodes[size_t(index)].children.push_back(-1);
                continue;
            }
            const int ci = capture(child, index, depth + 1);
            if (ci >= 0) cue->nodes[size_t(index)].children.push_back(ci);
        }
        if (pc_audio(o)) visited.erase(o);
        return index;
    }
};

}  // namespace

// GOG 41238 TdGame/Config/DefaultEngine.ini [Engine.AudioDevice] is
// imported into the Engine.u CDO before audio startup. PC 0xb6ef20 maps
// GroupName (+1c, stride 30h) to its row. Resolve once per cached cue.
uint8_t AudioGroups::index(Name group) const {
    for (size_t i = 1; i < groups.size(); ++i)
        if (group == groups[i] && !group.none()) return uint8_t(i);
    return 0;
}

void AudioGroups::load(const Object* device) {
    *this = {};
    local.fill(1.f);
    for (auto* gains : {&high, &high_start, &high_target}) gains->fill(1.f);
    const auto rows = apt::property(device, "SoundGroups");
    const int count = std::min(int(groups.size()) - 1, rows.array().num);
    for (int i = 1; i <= count; ++i) {
        const auto row = rows.element(i - 1);
        groups[i] = row.field("GroupName").as<Name>(PropKind::Name);
        const auto props = row.field("Properties");
        local[i] = props.field("Volume").as<float>(PropKind::Float, 1.f);
        max_distance[i] = props.field("MaxUpdateDistance").as<float>(PropKind::Float);
        if (props.field("bNoReverb").flag()) dry |= 1u << i;
        if (props.field("bIsUISound").flag()) ui |= 1u << i;
        if (props.field("bAlwaysPlay").flag()) always |= 1u << i;
        if (props.field("bUberAlwaysPlay").flag()) endless |= 1u << i;
    }
    // 0xb6db90 -> 0xb6b208 recursively multiplies child by parent.
    for (int i = 1; i <= count; ++i) {
        const auto children = rows.element(i - 1).field("ChildGroupNames");
        for (int j = 0; j < children.array().num; ++j)
            parent[index(children.element(j).as<Name>(PropKind::Name))] = uint8_t(i);
    }
    inherit();
    start = target = volume;
}

void AudioGroups::inherit() {
    volume = local;
    for (size_t i = 1; i < groups.size(); ++i) {
        int p = parent[i];
        for (size_t depth = 1; p && depth < groups.size(); ++depth, p = parent[p]) volume[i] *= local[p];
    }
}

// 0xfa2e7b -> 0xb6dd00 writes the named row, then rebuilds all targets.
// Login and settings changes therefore affect already playing voices.
bool AudioGroups::set_volume(Name group, float gain) {
    const auto slot = index(group);
    if (!slot) return false;
    if (local[slot] != gain) {
        local[slot] = gain;
        inherit();
        dirty = true;
    }
    return true;
}

void AudioGroups::set_places(float indoor, float outdoor, double now, float seconds, const Gains& gains) {
    const auto put = [&](const char* group, float gain) {
        if (const auto slot = index(names().make(group))) local[slot] = gain;
    };
    put("IndoorAmbient", indoor);
    for (const char* group : {"OutdoorAmbient", "OutdoorAmbientProps", "Helicopter"}) put(group, outdoor);
    inherit();
    dirty = true;
    start = gains;
    high_start = high;
    begin = now;
    end = now + seconds;
}

void AudioGroups::update(const Object* device, double now, Gains& gains) {
    // TdPlayerController.SetSoundModeNative 0x11c2980 -> 0xb6dc10
    // snapshots current values even mid-fade. Mode zero has no adjusters.
    const auto next = apt::property(device, "CurrentMode").as<uint8_t>(PropKind::Byte);
    if (mode != next) {
        mode = next;
        start = gains;
        high_start = high;
        // These are double-sized native properties in Engine.u.
        const auto clock = [](apt::Value value) {
            double t = 0;
            if (value.data && value.property->size() == sizeof t) std::memcpy(&t, value.data, sizeof t);
            return t;
        };
        begin = clock(apt::property(device, "SoundModeStartTime"));
        end = clock(apt::property(device, "SoundModeEndTime"));
        dirty = true;
    }
    if (now < begin) {  // the clock started again at zero: the fade keeps the time it had left
        end += now - begin;
        begin = now;
    }
    if (!dirty && end <= begin) return;
    if (dirty) {
        dirty = false;
        target = volume;
        high_target.fill(1.f);
        // 0xb6b260..0xb6b301 applies effects to *named* rows after
        // inheritance, without reapplying a parent's mode to descendants.
        if (mode) {
            const auto effects = apt::property(device, "SoundGroupEffects").element(mode).field("GroupEffect");
            for (int i = 0; i < effects.array().num; ++i) {
                const auto row = effects.element(i);
                if (auto slot = index(row.field("GroupName").as<Name>(PropKind::Name))) {
                    target[slot] *= row.field("VolumeAdjuster").as<float>(PropKind::Float, 1.f);
                    high_target[slot] *= row.field("LowPassAdjuster").as<float>(PropKind::Float, 1.f);
                }
            }
        }
    }
    // 0xb65130..0xb65222 interpolates previous to target once per update.
    if (end <= begin || now >= end) {
        gains = target;
        high = high_target;
        begin = end;
    } else {
        const float t = float(std::max(0., (now - begin) / (end - begin)));
        for (size_t i = 0; i < gains.size(); ++i) {
            gains[i] = start[i] * (1.f - t) + target[i] * t;
            high[i] = high_start[i] * (1.f - t) + high_target[i] * t;
        }
    }
}

AudioNodeInfo audio_node_info(Object* node) {
    AudioNodeInfo n;
    n.cls = names().str(node->cls->name);
    read_node(node, n, nullptr, true);
    return n;
}

bool audio_capture_cue(Object* cue, AudioCueInfo* out, const AudioImportedWave& resolve) {
    if (!cue || !cue->cls || !out) return false;
    if (!LiveCapture::is_cue(cue)) return false;
    *out = AudioCueInfo();
    out->package = cue->package ? cue->package->name() : std::string();
    std::string path = cue->path();
    if (!out->package.empty() && path.rfind(out->package + ".", 0) == 0)
        path = path.substr(out->package.size() + 1);
    out->path = path;
    out->name = names().str(cue->name);
    read_sound_group(cue, *out);
    out->volume_multiplier = get_float(cue, "VolumeMultiplier", 1.0f);
    out->pitch_multiplier = get_float(cue, "PitchMultiplier", 1.0f);
    out->duration = get_float(cue, "Duration", 0);
    out->max_concurrent = get_int(cue, "MaxConcurrentPlayCount", 0);
    out->never_above = get_int(cue, "AbsoluteMaxConcurrentPlayCount", 0);
    out->time_to_live = get_float(cue, "timeToLive", 0.f);
    out->max_audible_distance = get_float(cue, "MaxAudibleDistance", 0);
    out->override_attenuation = get_bool(cue, "bOverrideAttenuation", false);
    out->facefx_group = get_str(cue, "FaceFXGroupName");
    out->facefx_anim = get_str(cue, "FaceFXAnimName");
    LiveCapture cap;
    cap.cue = out;
    cap.package = cue->package;
    cap.resolve = resolve;
    if (Object* first = get_object(cue, "FirstNode")) out->first_node = cap.capture(first, -1, 0);
    if (out->pc_audio) out->max_audible_distance = sound_reach(*out);
    return true;
}

float sound_reach(const AudioCueInfo& cue) {
    if (cue.first_node < 0) return 0.f;
    float reach = 0.f;
    for (const auto& n : cue.nodes) {
        if (n.cls == "SoundNodeLooping") reach = kHeardEverywhere;
        else if (n.radius_max > reach) reach = n.radius_max;
    }
    return reach == 0.f ? kHeardEverywhere : reach;
}

bool sound_in_reach(float reach, const Vec3& from, const Vec3& listener) {
    const float x = listener.x - from.x, y = listener.y - from.y, z = listener.z - from.z;
    return reach * reach >= (x * x + z * z) + y * y;
}

bool audio_build_inventory(Linker& lk, const std::vector<std::string>& level_packages,
                           AudioInventory* out, std::string* error) {
    if (!out) return false;
    *out = AudioInventory();
    Builder b(lk);
    b.out = out;
    for (const std::string& p : level_packages) b.level.insert(p);
    b.wave_class = lk.find_class("Engine.SoundNodeWave");
    b.cue_class = lk.find_class("Engine.SoundCue");
    b.node_class = lk.find_class("Engine.SoundNode");
    b.ambient_class = lk.find_class("Engine.AmbientSound");
    b.audio_component_class = lk.find_class("Engine.AudioComponent");
    b.play_sound_class = lk.find_class("Engine.SeqAct_PlaySound");
    b.play_music_class = lk.find_class("Engine.SeqAct_PlayMusicTrack");
    b.set_mode_class = lk.find_class("Engine.SeqAct_SetSoundMode");
    if (!b.wave_class || !b.cue_class) {
        if (error) *error = "Engine.SoundNodeWave / Engine.SoundCue are not linked";
        return false;
    }
    out->level_packages = int(level_packages.size());

    // Pass 1: every wave exported by the level packages.
    for (Object* o : lk.objects()) {
        if (!b.in_level(o) || !o->cls) continue;
        if (o->is_a(b.wave_class) && o->export_index >= 0) b.add_wave(o);
    }
    // Pass 2: cues (their graphs pull shared waves in).
    for (Object* o : lk.objects()) {
        if (!b.in_level(o) || !o->cls) continue;
        if (o->is_a(b.cue_class)) b.parse_cue(o);
    }
    // Pass 3: ambient actors and Kismet audio actions.
    for (Object* o : lk.objects()) {
        if (!b.in_level(o) || !o->cls) continue;
        if (b.ambient_class && o->is_a(b.ambient_class)) b.parse_ambient(o);
        if ((b.play_sound_class && o->is_a(b.play_sound_class)) ||
            (b.play_music_class && o->is_a(b.play_music_class)) ||
            (b.set_mode_class && o->is_a(b.set_mode_class)))
            b.parse_seq_op(o);
    }

    // Unique waves per category: a wave in several cues takes the strongest
    // category (music > dialogue > ambience > sfx), which keeps the budget
    // conservative for the long assets.
    std::map<int, std::string> wave_cat;
    auto rank = [](const std::string& c) {
        if (c == "music") return 4;
        if (c == "dialogue") return 3;
        if (c == "ambience") return 2;
        return 1;
    };
    for (const AudioCueInfo& c : out->cues) {
        for (int wi : c.waves) {
            auto it = wave_cat.find(wi);
            if (it == wave_cat.end() || rank(c.category) > rank(it->second))
                wave_cat[wi] = c.category;
        }
    }
    for (size_t i = 0; i < out->waves.size(); ++i) {
        auto it = wave_cat.find(int(i));
        const std::string cat = it == wave_cat.end() ? "sfx" : it->second;
        out->waves[i].category = cat;
        ++out->category_waves[cat];
    }
    out->wave_objects = int(out->waves.size());
    out->cue_objects = int(out->cues.size());
    out->ambient_objects = int(out->ambients.size());
    out->seq_objects = int(out->seq_ops.size());
    return true;
}

const AudioWaveInfo* AudioInventory::wave_by_path(const std::string& pkg,
                                                  const std::string& path) const {
    for (const AudioWaveInfo& w : waves)
        if (w.package == pkg && w.path == path) return &w;
    return nullptr;
}

const AudioCueInfo* AudioInventory::cue_by_path(const std::string& pkg,
                                                const std::string& path) const {
    for (const AudioCueInfo& c : cues)
        if (c.package == pkg && c.path == path) return &c;
    return nullptr;
}


// VAP1 little endian. Header: magic, LZ4 bytes, payload bytes, CRC32 of
// the uncompressed index, uncompressed index bytes. Only the index uses LZ4.
// Index: wave and cue counts, then sorted length-prefixed key/record pairs.
// Wave records contain ten words (see audio_write_bank). Cue records hold
// indices into the sorted wave table so warming never scans linker objects.
namespace {
constexpr uint32_t header_bytes = 20, max_index = 4 << 20, max_wave = 32 << 20;
// A longer wave than this may only play from the ring of a stream, never whole in memory.
constexpr uint32_t max_whole_wave = 16 << 20;
constexpr const char* categories[] = {"sfx", "dialogue", "music", "ambience"};
uint32_t word(const uint8_t* p) {
    return p[0] | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
float scalar(const uint8_t* p) {
    uint32_t bits = word(p);
    float v;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}
}  // namespace

struct AudioBank::Stream {
    uint32_t payload_offset = 0, payload_bytes = 0;
    std::unique_ptr<vfs::File> file;
    bool open(const char* path, bool& missing) {
        file = vfs::File::open(path);
        missing = !file && !vfs::exists(path);
        return bool(file);
    }
    int64_t size() const { return file->size(); }
    bool read(uint8_t* data, uint32_t n, uint32_t at) const {
        return file->read_at(at,data,n);
    }
};

// VST1, little endian: magic, three-byte locale + NUL, track count,
// sorted track offsets. Each record contains flags, count, (seconds,
// record-relative text offset) pairs, then NUL-terminated key and lines.
uint32_t AudioCaptions::size() const { return data_.empty() ? 0 : word(data_.data() + 8); }
std::string_view AudioCaptions::language() const {
    return data_.empty() ? std::string_view{} :
        std::string_view(reinterpret_cast<const char*>(data_.data() + 4), 3);
}
uint32_t AudioCaptions::Track::flags() const { return record ? word(record) : 0; }
uint32_t AudioCaptions::Track::count() const { return record ? word(record + 4) : 0; }
std::string_view AudioCaptions::Track::key() const {
    return record ? reinterpret_cast<const char*>(record + 8 + count() * 8) : "";
}
float AudioCaptions::Track::time(uint32_t i) const {
    return i < count() ? scalar(record + 8 + i * 8) : 0.f;
}
std::string_view AudioCaptions::Track::text(uint32_t i) const {
    return i < count() ? reinterpret_cast<const char*>(record + word(record + 12 + i * 8)) : "";
}
AudioCaptions::Track AudioCaptions::at(uint32_t i) const {
    if (i >= size()) return {};
    return {data_.data() + word(data_.data() + 12 + i * 4)};
}
AudioCaptions::Track AudioCaptions::find(std::string_view key) const {
    uint32_t lo = 0, hi = size();
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        const auto row = at(mid);
        const int cmp = row.key().compare(key);
        if (!cmp) return row;
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return {};
}

static bool caption_language(std::string_view lang) {
    return lang.size() == 3 && std::all_of(lang.begin(), lang.end(), [](char c) {
        return c >= 'A' && c <= 'Z';
    });
}

bool AudioCaptions::load(const std::string& path) {
    data_.clear();
    AudioBank::Stream file;
    bool missing = false;
    if (!file.open(path.c_str(), missing)) return false;
    const auto n = file.size();
    if (n < 12 || n > max_index) return false;
    AudioCaptions tmp;
    auto& bytes = tmp.data_;
    bytes.resize(size_t(n));
    if (!file.read(bytes.data(), uint32_t(n), 0) || std::memcmp(bytes.data(), "VST1", 4) ||
        bytes[7] || !caption_language(tmp.language()) || tmp.size() > (bytes.size() - 12) / 4) return false;
    size_t pos = 12 + 4 * tmp.size();
    auto string = [&]() {
        auto end = std::find(bytes.begin() + pos, bytes.end(), 0);
        if (end == bytes.end()) return false;
        pos = size_t(end - bytes.begin()) + 1;
        return true;
    };
    std::string_view previous;
    for (uint32_t i = 0; i < tmp.size(); ++i) {
        const size_t base = pos;
        if (word(bytes.data() + 12 + 4 * i) != base || bytes.size() - pos < 8) return false;
        const auto row = tmp.at(i);
        if (row.count() > (bytes.size() - pos - 8) / 8) return false;
        pos += 8 + 8 * row.count();
        if (!string()) return false;
        const auto key = row.key();
        const auto bar = key.find('|');
        if (key <= previous || !bar || bar == key.npos || bar + 1 == key.size()) return false;
        previous = key;
        float last = 0.f;
        for (uint32_t j = 0; j < row.count(); ++j) {
            const float time = row.time(j);
            if (!std::isfinite(time) || time < last ||
                word(row.record + 12 + j * 8) != pos - base || !string()) return false;
            last = time;
        }
    }
    if (pos != bytes.size()) return false;
    data_.swap(bytes);
    return true;
}

#ifndef __vita__
// Runtime FStrings retain the low 8 bits of Latin-1 text. Emit UTF-8 so
// French captions survive ordinary text readers, including nonbreaking spaces.
std::string audio_caption_utf8(const std::string& text) {
    std::string result;
    for (unsigned char c : text) {
        if (c < 128) result.push_back(char(c));
        else {
            result.push_back(char(0xc0 | (c >> 6)));
            result.push_back(char(0x80 | (c & 63)));
        }
    }
    return result;
}

bool audio_write_captions(const std::string& path, const std::string& language,
                          const std::vector<AudioWaveInfo>& waves, bool utf8) {
    if (!caption_language(language)) return false;
    std::map<std::string, const AudioWaveInfo*> order;
    for (const auto& w : waves) {
        if (w.package.empty() || w.path.empty() || w.package.find('\0') != w.package.npos ||
            w.path.find('\0') != w.path.npos) return false;
        if (w.subtitles.empty() && !w.suppress_subtitles && !w.manual_wrap &&
            !w.single_line && !w.mature) continue;
        if (!order.emplace(w.package + "|" + w.path, &w).second) return false;
    }
    std::vector<uint8_t> bytes{'V','S','T','1'};
    auto append = [&](const std::string& s) {
        bytes.insert(bytes.end(), s.begin(), s.end());
        bytes.push_back(0);
    };
    auto put = [&](size_t at, uint32_t x) {
        for (int i = 0; i < 4; ++i) bytes[at + i] = uint8_t(x >> (8 * i));
    };
    append(language);
    bytes.resize(12 + 4 * order.size());
    put(8, order.size());
    size_t offset = 12;
    for (const auto& [key, w] : order) {
        const auto base = bytes.size();
        put(offset, base);
        offset += 4;
        auto cues = w->subtitles;
        for (const auto& cue : cues)
            if (!std::isfinite(cue.time) || cue.time < 0.f || cue.text.find('\0') != cue.text.npos) return false;
        std::stable_sort(cues.begin(), cues.end(), [](const auto& a, const auto& b) {
            return a.time < b.time;
        });
        bytes.resize(base + 8 + 8 * cues.size());
        put(base, w->suppress_subtitles * AudioCaptions::Suppress |
                  w->manual_wrap * AudioCaptions::ManualWrap |
                  w->single_line * AudioCaptions::SingleLine | w->mature * AudioCaptions::Mature);
        put(base + 4, cues.size());
        append(key);
        size_t at = base + 8;
        for (const auto& cue : cues) {
            uint32_t bits;
            std::memcpy(&bits, &cue.time, sizeof bits);
            put(at, bits);
            put(at + 4, bytes.size() - base);
            append(utf8 ? cue.text : audio_caption_utf8(cue.text));
            at += 8;
        }
        if (bytes.size() > max_index) return false;
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    out.close();
    return bool(out);
}
#endif

std::shared_ptr<AudioBank> AudioBank::open(const std::string& path, std::string& error) {
    auto bank = std::make_shared<AudioBank>();
    bank->stream_ = std::make_shared<Stream>();
    auto& file = bank->stream_;
    bool missing = false;
    error.clear();
    if (!file->open(path.c_str(), missing)) {
        if (!missing) error = "cannot open " + path;
        return {};
    }
    error = "invalid VAP1 index or size in " + path;
    uint8_t header[header_bytes];
    if (!file->read(header, sizeof header, 0) || std::memcmp(header, "VAP1", 4)) return {};
    const uint32_t packed = word(header + 4), bytes = word(header + 8), n = word(header + 16);
    if (n < 8 || n > max_index || !packed || packed > max_index || bytes > INT32_MAX ||
        file->size() != int64_t(header_bytes + packed) + bytes) return {};
    file->payload_offset = header_bytes + packed;
    file->payload_bytes = bytes;
    bank->index_.resize(n);
    std::vector<uint8_t> block(packed);
    if (!file->read(block.data(), packed, header_bytes) ||
        !lz4_block_decode(block.data(), packed, bank->index_.data(), n) ||
        body_blob_crc32(bank->index_.data(), n) != word(header + 12)) return {};
    const auto* p = bank->index_.data();
    const auto* end = p + n;
    const uint32_t waves = word(p), cues = word(p + 4);
    if (!waves || waves > 32768 || cues > 32768) return {};
    p += 8;
    bank->waves_.reserve(waves);
    bank->cues_.reserve(cues);
    for (uint32_t i = 0; i < waves + cues; ++i) {
        if (end - p < 4) return {};
        const auto len = word(p);
        p += 4;
        if (!len || len > 1024 || size_t(end - p) < len) return {};
        std::string_view key(reinterpret_cast<const char*>(p), len);
        p += len;
        auto& rows = i < waves ? bank->waves_ : bank->cues_;
        if ((!rows.empty() && key <= rows.back().key) || key.find('\0') != key.npos) return {};
        rows.push_back({key, p});
        if (i < waves) {
            const size_t bar = key.find('|');
            if (!bar || bar == key.npos || bar + 1 == len || end - p < 40) return {};
            const auto off = word(p), size = word(p+4), rate = word(p+12);
            const auto format = word(p+16), channels = format & 255, frames = word(p+20);
            const auto start = word(p+24), loop = word(p+28);
            if (off > bytes || size > bytes - off || size > max_wave ||
                rate < 8000 || rate > 48000 || !channels || channels > 2 ||
                (format >> 8) >= std::size(categories) || !frames || frames > 33554432 ||
                ima_encoded_size(frames, channels) != size || start > frames || loop > frames - start ||
                !std::isfinite(scalar(p+32)) || scalar(p+32) < 0 ||
                !std::isfinite(scalar(p+36)) || scalar(p+36) <= 0) return {};
            if (size > max_whole_wave) {
                AudioAsset wave;
                wave.codec = "ima", wave.channels = int(channels), wave.frames = frames, wave.bytes = size;
                wave.loop_length = loop, wave.head = AudioStream::head_bytes(wave);
                if (!AudioStream::streams(wave)) return {};
            }
            p += 40;
        } else {
            if (end - p < 4) return {};
            const auto count = word(p);
            p += 4;
            if (count > waves || size_t(end - p) < 4 * count) return {};
            for (uint32_t j = 0; j < count; ++j, p += 4)
                if (word(p) >= waves) return {};
        }
    }
    if (p != end) return {};
    error.clear();
    return bank;
}

bool AudioBank::find(std::string_view key, AudioAsset* out) const {
    auto it = std::lower_bound(waves_.begin(), waves_.end(), key,
                               [](const Row& row, auto k) { return row.key < k; });
    if (it == waves_.end() || it->key != key) return next_ && next_->find(key, out);
    if (!out) return true;
    out->bank = this;
    out->followed = followed_;
    const auto* p = it->fields;
    const auto bar = key.find('|');
    out->package = key.substr(0, bar);
    out->object = key.substr(bar + 1);
    out->codec = "ima";
    out->file.clear();
    out->offset = word(p);
    out->bytes = word(p+4);
    out->crc = word(p+8);
    out->sample_rate = word(p+12);
    out->channels = word(p+16) & 255;
    out->category = categories[word(p+16) >> 8];
    out->frames = word(p+20);
    out->loop_begin = word(p+24);
    out->loop_length = word(p+28);
    out->volume = scalar(p+32);
    out->pitch = scalar(p+36);
    return true;
}

const uint8_t* AudioBank::cue_fields(std::string_view label) const {
    auto it = std::lower_bound(cues_.begin(), cues_.end(), label,
                               [](const Row& row, auto k) { return row.key < k; });
    return it != cues_.end() && it->key == label ? it->fields : nullptr;
}

bool AudioBank::has_cue(std::string_view label) const {
    return cue_fields(label) || (next_ && next_->has_cue(label));
}

template <class Keys>
bool AudioBank::cue_keys(std::string_view label, Keys& keys) const {
    const auto* p = cue_fields(label);
    if (!p) return next_ && next_->cue_keys(label, keys);
    for (uint32_t i = 0; i < word(p); ++i)
        keys.emplace_back(waves_[word(p + 4 + 4*i)].key);
    return true;
}

bool AudioBank::cue(std::string_view label, std::vector<std::string>& keys) const { return cue_keys(label, keys); }
bool AudioBank::cue(std::string_view label, std::vector<std::string_view>& keys) const { return cue_keys(label, keys); }

bool AudioBank::read(const AudioAsset& a, std::vector<uint8_t>& data,
                     const std::function<bool()>& cancelled) const {
    if (a.bank && a.bank != this) return a.bank->read(a, data, cancelled);
    data.clear();
    if (!stream_ || !a.bytes || a.bytes > max_wave || a.offset > stream_->payload_bytes ||
        a.bytes > stream_->payload_bytes - a.offset) return false;
    if (a.head) {
        if (cancelled && cancelled()) return false;
        std::vector<uint8_t> first(a.head);
        if (!read_chunk(a, 0, first.data())) return false;
        data.swap(first);
        return true;
    }
    // Keep partial or corrupt samples private. Dropping the temporary
    // also releases the allocation when the prefetch owner cancels a wave.
    std::vector<uint8_t> buffer;
    uint32_t crc = 0;
    while (buffer.size() < a.bytes)
        if ((cancelled && cancelled()) || !read_more(a, buffer, crc)) return false;
    data.swap(buffer);
    return true;
}

bool AudioBank::read_more(const AudioAsset& a, std::vector<uint8_t>& data, uint32_t& crc) const {
    if (a.bank && a.bank != this) return a.bank->read_more(a, data, crc);
    const auto pos = uint32_t(data.size());
    if (!stream_ || a.bytes > max_wave || pos >= a.bytes || a.offset > stream_->payload_bytes ||
        a.bytes > stream_->payload_bytes - a.offset) return false;
    const auto n = std::min(65536u, a.bytes - pos);
    if (!pos) data.reserve(a.bytes);
    data.resize(pos + n);
    if (!stream_->read(data.data() + pos, n, stream_->payload_offset + a.offset + pos)) return false;
    crc = body_blob_crc32(data.data() + pos, n, crc);
    return pos + n < a.bytes || crc == a.crc;
}

bool AudioBank::read_rest(const AudioAsset& a, std::vector<uint8_t>& data, uint32_t& at, uint32_t& crc) const {
    if (a.bank && a.bank != this) return a.bank->read_rest(a, data, at, crc);
    if (!stream_ || a.channels < 1 || a.bytes > max_wave || at >= a.bytes || a.offset > stream_->payload_bytes ||
        a.bytes > stream_->payload_bytes - a.offset) return false;
    const uint32_t channel = a.bytes / uint32_t(a.channels), head = a.head / uint32_t(a.channels), in = at % channel;
    if (2 * head > channel) return false;
    const bool known = in < head;
    const auto n = std::min(65536u, (known ? head : channel) - in);
    const size_t size = data.size();
    if (!at) data.reserve(a.bytes - a.head);
    // The check covers the whole wave. The first part of a channel is read to where its rest goes next.
    data.resize(size + n);
    if (!stream_->read(data.data() + size, n, stream_->payload_offset + a.offset + at)) return false;
    crc = body_blob_crc32(data.data() + size, n, crc);
    if (known) data.resize(size);
    at += n;
    return at < a.bytes || crc == a.crc;
}

bool AudioBank::read_chunk(const AudioAsset& a, uint32_t chunk, uint8_t* data) const {
    if (a.bank && a.bank != this) return a.bank->read_chunk(a, chunk, data);
    constexpr uint32_t block = 260;
    const uint32_t samples = uint32_t(kImaSamplesPerBlock);
    const uint32_t blocks = a.frames / samples + (a.frames % samples != 0);
    if (!stream_ || a.channels < 1 || chunk >= blocks / kChunkBlocks + (blocks % kChunkBlocks != 0) ||
        uint64_t(blocks) * block * a.channels != a.bytes || a.offset > stream_->payload_bytes ||
        a.bytes > stream_->payload_bytes - a.offset) return false;
    const uint32_t first = chunk * kChunkBlocks, count = std::min(kChunkBlocks, blocks - first);
    for (uint32_t c = 0; c < uint32_t(a.channels); ++c)
        if (!stream_->read(data + c * kChunkBlocks * block, count * block,
                           stream_->payload_offset + a.offset + (c * blocks + first) * block)) return false;
    return true;
}

#ifndef __vita__
bool audio_write_bank(const std::string& path, const std::vector<AudioAsset>& waves,
                      const std::vector<AudioCueInfo>& cues, const std::vector<uint8_t>& data) {
    if (waves.empty()) return false;
    std::map<std::string, size_t> order;
    for (size_t i = 0; i < waves.size(); ++i)
        if (!order.emplace(waves[i].key(), i).second) return false;
    std::map<std::string, const AudioCueInfo*> labels;
    for (const auto& c : cues)
        if (!c.waves.empty() && !labels.emplace(c.package + "." + c.path, &c).second) return false;
    std::vector<uint8_t> index;
    auto put = [&](uint32_t x) {
        for (int i = 0; i < 4; ++i) index.push_back(uint8_t(x >> (8*i)));
    };
    auto key = [&](const std::string& s) {
        put(s.size());
        index.insert(index.end(), s.begin(), s.end());
    };
    auto number = [&](float f) {
        uint32_t bits;
        std::memcpy(&bits, &f, sizeof bits);
        put(bits);
    };
    put(waves.size());
    put(labels.size());
    std::vector<uint32_t> ids(waves.size());
    uint32_t id = 0;
    for (const auto& [name, i] : order) {
        ids[i] = id++;
        const auto& a = waves[i];
        auto cat = std::find(std::begin(categories), std::end(categories), a.category);
        if (cat == std::end(categories) || a.offset > data.size() || a.bytes > data.size() - a.offset)
            return false;
        key(name);
        put(a.offset); put(a.bytes); put(body_blob_crc32(data.data()+a.offset, a.bytes));
        put(a.sample_rate); put(a.channels | ((cat - categories) << 8)); put(a.frames);
        put(a.loop_begin); put(a.loop_length); number(a.volume); number(a.pitch);
    }
    for (const auto& [name, c] : labels) {
        key(name);
        put(c->waves.size());
        for (int i : c->waves) {
            if (size_t(i) >= ids.size()) return false;
            put(ids[i]);
        }
    }
    if (data.size() > INT32_MAX || index.size() > max_index) return false;
    std::vector<char> packed(LZ4_compressBound(int(index.size())));
    const int size = LZ4_compress_HC(reinterpret_cast<const char*>(index.data()), packed.data(),
                                     int(index.size()), int(packed.size()), 12);
    if (size <= 0 || uint32_t(size) > max_index) return false;
    const auto crc = body_blob_crc32(index.data(), index.size());
    const auto decoded = index.size();
    index.clear();
    put(0x31504156); put(size); put(data.size()); put(crc); put(decoded);
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(index.data()), index.size());
    out.write(packed.data(), size);
    out.write(reinterpret_cast<const char*>(data.data()), data.size());
    out.close();
    return bool(out);
}

static bool voice_or_effect(const AudioWaveInfo& w) {
    if (w.category != "sfx" && w.category != "dialogue") return false;
    // Some unreferenced forced exports have no group and default to SFX.
    const auto name = NameTable::lower(w.path);
    return name.rfind("a_ambience_", 0) != 0 && name.rfind("a_m_", 0) != 0 &&
           name.find(".music.") == std::string::npos;
}

// Offline 24 kHz voice/effect profile. A windowed sinc low pass before
// decimation keeps high frequency content from aliasing into the voice band.
void resample_mono(AudioWaveInfo& w, std::vector<int16_t>& pcm) {
    constexpr int target = 24000, radius = 24, phases = 320;
    constexpr double pi = 3.141592653589793;
    if (w.channels != 1 || w.sample_rate <= target || !voice_or_effect(w)) return;
    const double cutoff = 0.94 * std::min(1., double(target) / w.sample_rate);
    static std::map<int, std::vector<float>> tables;
    auto& taps = tables[w.sample_rate];
    if (taps.empty()) {
        for (int j = 0; j < phases; ++j) {
            double sum = 0;
            for (int k = 1-radius; k <= radius; ++k) {
                const double x = pi * (k - double(j)/phases);
                const double sinc = x == 0 ? cutoff : std::sin(x*cutoff)/x;
                const double tap = sinc * (0.5 + 0.5 * std::cos(x/radius));
                taps.push_back(float(tap));
                sum += tap;
            }
            for (size_t i = taps.size()-2*radius; i < taps.size(); ++i) taps[i] /= sum;
        }
    }
    const auto scale = [&](uint32_t n) {
        return uint32_t((uint64_t(n)*target + w.sample_rate/2) / w.sample_rate);
    };
    std::vector<int16_t> dst(std::max(1u, scale(w.pcm_frames)));
    for (size_t i = 0; i < dst.size(); ++i) {
        const uint64_t t = uint64_t(i) * w.sample_rate;
        const int base = int(t / target);
        const auto* tap = taps.data() + (t % target * phases / target) * 2 * radius;
        double sample = 0;
        for (int k = 1-radius; k <= radius; ++k)
            sample += *tap++ * pcm[std::clamp(base+k, 0, int(pcm.size())-1)];
        dst[i] = int16_t(std::clamp(std::lround(sample), -32768L, 32767L));
    }
    const auto end = scale(w.xma.loop_begin + w.xma.loop_length);
    w.xma.loop_begin = scale(w.xma.loop_begin);
    w.xma.loop_length = end - w.xma.loop_begin;
    w.sample_rate = target;
    w.pcm_frames = uint32_t(dst.size());
    pcm.swap(dst);
}

void audio_cook_channels(AudioWaveInfo& w, std::vector<int16_t>& pcm) {
    if (w.channels != 2 || !voice_or_effect(w)) return;
    for (size_t i = 0; i < pcm.size()/2; ++i)
        pcm[i] = int16_t((int32_t(pcm[2*i]) + pcm[2*i+1]) / 2);
    pcm.resize(pcm.size()/2);
    w.channels = 1;
}
#endif

}  // namespace amr
