// Audio data model, cooked XMA2 and PS3 MSF headers, IMA ADPCM and cue
// categories. Synthetic buffers only.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "core/audio_data.h"
#include "test.h"

using namespace amr;

TEST(audio_category_mapping) {
    CHECK(audio_category_for_class("Ambient") == "ambience");
    CHECK(audio_category_for_class("Music") == "music");
    CHECK(audio_category_for_class("ActVO") == "dialogue");
    CHECK(audio_category_for_class("VO_Londoners") == "dialogue");
    CHECK(audio_category_for_class("SFX") == "sfx");
    CHECK(audio_category_for_class("") == "sfx");
}

TEST(audio_ima_silence_roundtrip) {
    const size_t frames = 1000;
    std::vector<int16_t> pcm(frames * 2, 0);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 2, &enc));
    CHECK_EQ(int(enc.size()), int(ima_encoded_size(frames, 2)));
    std::vector<int16_t> back;
    CHECK(ima_decode(enc.data(), enc.size(), 2, frames, &back));
    CHECK_EQ(int(back.size()), int(pcm.size()));
    for (int16_t s : back) CHECK_EQ(int(s), 0);
}

TEST(audio_ima_sine_roundtrip) {
    const size_t frames = 4400;
    std::vector<int16_t> pcm(frames);
    for (size_t i = 0; i < frames; ++i)
        pcm[i] = int16_t(std::lround(12000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 *
                                                          double(i) / 22050.0)));
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    CHECK_EQ(int(enc.size()), int(ima_encoded_size(frames, 1)));
    std::vector<int16_t> back;
    CHECK(ima_decode(enc.data(), enc.size(), 1, frames, &back));
    CHECK_EQ(int(back.size()), int(frames));
    // The block header carries the exact first sample of every block.
    for (size_t b = 0; b < (frames + 511) / 512; ++b)
        CHECK_EQ(int(back[b * 512]), int(pcm[b * 512]));
    double se = 0, sp = 0;
    for (size_t i = 1; i < frames; ++i) {
        se += double(back[i] - pcm[i]) * double(back[i] - pcm[i]);
        sp += double(pcm[i]) * double(pcm[i]);
    }
    const double snr = 10.0 * std::log10(sp / std::max(1e-9, se));
    CHECK(snr > 30.0);
}

TEST(audio_ima_stereo_layout) {
    const size_t frames = 700;
    std::vector<int16_t> pcm(frames * 2);
    for (size_t i = 0; i < frames; ++i) {
        pcm[i * 2] = int16_t((int(i) * 7) % 3000 - 1500);
        pcm[i * 2 + 1] = int16_t((int(i) * 11) % 2000 - 1000);
    }
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 2, &enc));
    // Channel blocks are channel-major.
    const size_t blocks = (frames + 511) / 512;
    CHECK_EQ(int(enc.size()), int(blocks * 2 * 260));
    std::vector<int16_t> back;
    CHECK(ima_decode(enc.data(), enc.size(), 2, frames, &back));
    CHECK_EQ(int(back.size()), int(pcm.size()));
    CHECK_EQ(int(back[0]), int(pcm[0]));
    CHECK_EQ(int(back[1]), int(pcm[1]));
    CHECK(std::abs(int(back[2]) - int(pcm[2])) < 2000);
}

TEST(audio_ima_short_input) {
    const size_t frames = 513;
    std::vector<int16_t> pcm(frames);
    for (size_t i = 0; i < frames; ++i) pcm[i] = int16_t(int(i) * 13 - 3000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 1, &enc));
    CHECK_EQ(int(enc.size()), int(2 * 260));
    std::vector<int16_t> back;
    CHECK(ima_decode(enc.data(), enc.size(), 1, frames, &back));
    CHECK_EQ(int(back.size()), int(frames));
    CHECK_EQ(int(back[512]), int(pcm[512]));
    std::vector<int16_t> too_short;
    CHECK(!ima_decode(enc.data(), enc.size() - 1, 1, frames, &too_short));
}

TEST(audio_pcm16le_values) {
    const int16_t samples[] = {0, 1, -1, 0x1234, -32768, 32767};
    const std::vector<uint8_t> bytes = audio_pcm16le(samples, 6);
    CHECK_EQ(int(bytes.size()), 12);
    CHECK_EQ(int(bytes[0]), 0);
    CHECK_EQ(int(bytes[2]), 1);
    CHECK_EQ(int(bytes[4]), 0xFF);
    CHECK_EQ(int(bytes[5]), 0xFF);
    CHECK_EQ(int(bytes[10]), 0xFF);
    CHECK_EQ(int(bytes[11]), 0x7F);
}

namespace {
void put_be16v(std::vector<uint8_t>* v, uint16_t x) {
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}
void put_be32v(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x >> 24));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}

std::vector<uint8_t> make_tail(uint16_t channels, uint32_t rate, uint32_t samples,
                               uint32_t data_size) {
    std::vector<uint8_t> t(48, 0);  // bulk record
    put_be32v(&t, 52);              // WaveFormatLength
    put_be32v(&t, 0);               // SeekTableSize
    put_be32v(&t, data_size);       // CompressedDataSize
    put_be16v(&t, 0x0166);
    put_be16v(&t, channels);
    put_be32v(&t, rate);
    put_be32v(&t, 16000);
    put_be16v(&t, uint16_t(channels * 2));
    put_be16v(&t, 16);
    put_be16v(&t, 34);
    put_be16v(&t, 1);
    put_be32v(&t, 0);        // ChannelMask
    put_be32v(&t, samples);  // SamplesEncoded
    put_be32v(&t, 2048);     // BytesPerBlock
    put_be32v(&t, 0);        // PlayBegin
    put_be32v(&t, samples);  // PlayLength
    put_be32v(&t, 0);        // LoopBegin
    put_be32v(&t, samples);  // LoopLength
    put_be32v(&t, 0);        // LoopCount
    t.resize(t.size() + data_size + 16, 0xAA);  // payload + 16-byte trailer
    return t;
}
}  // namespace

TEST(audio_parse_xma_header_fields) {
    const std::vector<uint8_t> tail = make_tail(2, 44100, 3604108, 4096);
    AudioXmaHeader h;
    uint32_t off = 0, bytes = 0;
    std::string err;
    CHECK(audio_parse_xma_header(tail.data(), tail.size(), &h, &off, &bytes, &err));
    CHECK_EQ(int(h.format_tag), 0x0166);
    CHECK_EQ(int(h.channels), 2);
    CHECK_EQ(int(h.sample_rate), 44100);
    CHECK_EQ(int(h.samples_encoded), 3604108);
    CHECK_EQ(int(h.bytes_per_block), 2048);
    CHECK_EQ(int(h.play_length), 3604108);
    CHECK_EQ(int(off), 112);
    CHECK_EQ(int(bytes), 4096);
    AudioXmaHeader bad;
    CHECK(!audio_parse_xma_header(tail.data(), 100, &bad, &off, &bytes, &err));
}

namespace {
// Two variable-rate frame headers, the second with the padding bit set.
// Zero-filled packet bodies exercise the inventory only, without FFmpeg.
std::vector<uint8_t> ps3_wave(unsigned channels, bool mpeg2 = false, bool short_last = false) {
    std::vector<uint8_t> t;
    const uint32_t first = mpeg2 ? 208 : 417, second = mpeg2 ? 262 : 523;
    const uint32_t size = 64 + first + second;
    const uint32_t slots[] = {size, channels == 6 ? size : 0,
                              channels > 2 ? size - (short_last ? second : 0) : 0, 0};
    for (unsigned i = 0; i < 4; ++i) {
        const uint32_t n = i == 3 ? 16 + slots[0] + slots[1] + slots[2] : 0;
        put_be32v(&t, 0);
        put_be32v(&t, n);
        put_be32v(&t, n);
        put_be32v(&t, 4096 + (i + 1) * 16);
    }
    for (auto n : slots) put_be32v(&t, n);
    for (auto n : slots) {
        if (!n) continue;
        t.insert(t.end(), {'M', 'S', 'F', 'C'});
        put_be32v(&t, 7);
        put_be32v(&t, channels == 1 ? 1 : 2);
        put_be32v(&t, n - 64);
        put_be32v(&t, mpeg2 ? 22050 : 44100);
        put_be32v(&t, channels == 1 ? 0x30 : 0x70);
        put_be32v(&t, 0);
        put_be32v(&t, n - 64);
        t.resize(t.size() + 32, 0xff);
        for (auto bytes : {first, second}) {
            if (bytes == second && n < size) break;
            t.push_back(0xff);
            t.push_back(mpeg2 ? 0xf2 : 0xfa);
            t.push_back(bytes == first ? (mpeg2 ? 0x80 : 0x90) : (mpeg2 ? 0x92 : 0xa2));
            t.push_back(channels == 1 ? 0xc0 : 0x40);
            t.resize(t.size() + bytes - 4, 0);
        }
    }
    return t;
}
}  // namespace

TEST(audio_ps3_msfs_keep_sparse_channel_groups_and_counts) {
    for (int channels : {1, 2, 4, 6}) {
        for (bool mpeg2 : {false, true}) {
            auto t = ps3_wave(channels, mpeg2);
            if (channels == 1 && !mpeg2) t[83] = 'D';
            const int groups = std::max(1, channels / 2);
            const int payload = mpeg2 ? 470 : 940;
            AudioWaveInfo w;
            w.raw_pcm_bytes = channels * 2 * (mpeg2 ? 734 : 1547);
            CHECK(audio_parse_ps3_wave(t.data(), t.size(), 4096, &w, nullptr));
            CHECK(w.codec == AudioCodec::Mp3);
            CHECK_EQ(w.channels, channels);
            CHECK_EQ(w.sample_rate, mpeg2 ? 22050 : 44100);
            CHECK_EQ(int(w.payload_offset), 4096 + 144);
            CHECK_EQ(int(w.payload_bytes), groups * payload);
            CHECK_EQ(int(w.mp3_frames), mpeg2 ? 1152 : 2304);
            CHECK_EQ(int(w.mp3_streams.size()), groups);
            for (size_t i = 0; i < w.mp3_streams.size(); ++i) {
                CHECK_EQ(int(w.mp3_streams[i].offset), 4096 + 144 + int(i) * (payload + 64));
                CHECK_EQ(int(w.mp3_streams[i].bytes), payload);
            }
        }
    }
}

TEST(audio_ps3_rejects_bad_bulk_msf_and_late_mp3_frames) {
    const auto t = ps3_wave(4);
    AudioWaveInfo w;
    std::string err;
    for (int at : {0, 15, 52, 59, 63, 67, 71, 75, 79, 80, 87, 91, 95, 99, 103, 107, 111,
                   144, 145, 146, 144 + 417, 144 + 417 + 2, 144 + 1004 + 417}) {
        auto b = t;
        b[at] ^= 0xff;
        CHECK(!audio_parse_ps3_wave(b.data(), b.size(), 4096, &w, &err));
        CHECK(!err.empty());
    }
    for (size_t bytes : {size_t(0), size_t(143), t.size() - 1})
        CHECK(!audio_parse_ps3_wave(t.data(), bytes, 4096, &w, nullptr));
    CHECK(!audio_parse_ps3_wave(t.data(), t.size(), UINT32_MAX, &w, nullptr));
    const auto bad = ps3_wave(4, false, true);
    CHECK(!audio_parse_ps3_wave(bad.data(), bad.size(), 4096, &w, &err));
    CHECK(err.find("unaligned") != std::string::npos);
    w.channels = 2;
    CHECK(!audio_parse_ps3_wave(t.data(), t.size(), 4096, &w, nullptr));
    w.channels = 4;
    w.sample_rate = 22050;
    CHECK(!audio_parse_ps3_wave(t.data(), t.size(), 4096, &w, nullptr));
    w.sample_rate = 44100;
    for (int raw : {-1, 16, 2304 * 8 + 1, 2305 * 8}) {
        w.raw_pcm_bytes = raw;
        CHECK(!audio_parse_ps3_wave(t.data(), t.size(), 4096, &w, nullptr));
    }
    CHECK(w.mp3_streams.empty());
    CHECK(w.codec == AudioCodec::Unknown);
}

TEST(audio_ima_four_channels) {
    const size_t frames = 1500;
    std::vector<int16_t> pcm(frames * 4);
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < 4; ++c)
            pcm[i * 4 + size_t(c)] = int16_t((int(i) * (c + 3) * 5) % 8000 - 4000);
    std::vector<uint8_t> enc;
    CHECK(ima_encode(pcm.data(), frames, 4, &enc));
    CHECK_EQ(int(enc.size()), int(ima_encoded_size(frames, 4)));
    std::vector<int16_t> back;
    CHECK(ima_decode(enc.data(), enc.size(), 4, frames, &back));
    CHECK_EQ(int(back.size()), int(pcm.size()));
    for (int c = 0; c < 4; ++c) {
        CHECK_EQ(int(back[size_t(c)]), int(pcm[size_t(c)]));
        CHECK(std::abs(int(back[size_t(c)]) - int(pcm[size_t(c)])) < 1000);
    }
}

TEST(audio_ima_each_index_and_packed_byte) {
    // Each three-frame block exercises both transitions, including saturation
    // and the change in step between the low and high nibbles.
    uint8_t block[260]{};
    std::vector<int16_t> pcm, reference;
    for (int index = 0; index <= 88; ++index) {
        block[2] = uint8_t(index);
        for (int pair = 0; pair < 256; ++pair) {
            block[4] = uint8_t(pair);
            const int predictor = (pair & 8) ? -32000 : 32000;
            block[0] = uint8_t(predictor);
            block[1] = uint8_t(uint16_t(predictor) >> 8);
            const bool saved = mixer_slow;
            mixer_slow = true;
            const bool decoded = ima_decode(block, sizeof block, 1, 3, &reference);
            mixer_slow = saved;
            CHECK(decoded);
            CHECK(ima_decode(block, sizeof block, 1, 3, &pcm));
            CHECK(pcm == reference);
            CHECK_EQ(pcm.size(), 3u);
            CHECK_EQ(pcm[0], predictor);
            if (index == 88 && pair == 0xf7) {
                CHECK_EQ(pcm[1], 32767);
                CHECK_EQ(pcm[2], 32767 - 61436);
            }
            if (index == 88 && pair == 0x7f) {
                CHECK_EQ(pcm[1], -32768);
                CHECK_EQ(pcm[2], -32768 + 61436);
            }
        }
    }
}
