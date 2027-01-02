// The echo of a place: how close it is to that of the PC's sound library, the change from place to place, and which
// sounds go into it. No game data: the reference is a summary of energies that we computed from measured answers.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "core/audio_echo.h"
#include "core/audio_pcm.h"
#include "core/audio_runtime.h"
#include "test.h"

using namespace amr;

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 48000;

struct Stereo { std::vector<float> left, right; };

// What a place answers to one click of 1, at level 1.
Stereo click(int type, size_t frames, size_t part = 800) {
    Echo echo(kRate);
    EchoValues values = echo_preset(type);
    values.level = 1.f;
    echo.set(values);
    std::vector<float> in(256 + frames);
    Stereo out{std::vector<float>(in.size()), std::vector<float>(in.size())};
    in[256] = 1.f;  // after the block in which the level comes up
    for (size_t at = 0; at < in.size(); at += part)
        echo.render(in.data() + at, out.left.data() + at, out.right.data() + at, std::min(part, in.size() - at));
    for (auto* side : {&out.left, &out.right}) side->erase(side->begin(), side->begin() + 256);
    return out;
}

// Energy in dB of a band around `tone`, from second `a` to second `b`.
void windows(const Stereo& answer, double tone, double from, float (&out)[4]) {
    constexpr double edges[5] = {0, .05, .15, .4, .8};
    const double w = 2 * kPi * tone / kRate, alpha = std::sin(w) / 2;
    double sum[4] = {};
    for (const auto* side : {&answer.left, &answer.right}) {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        int window = -1;
        for (size_t n = 0; n < side->size(); ++n) {
            const double x = double((*side)[n]);
            const double y = (alpha * (x - x2) + 2 * std::cos(w) * y1 - (1 - alpha) * y2) / (1 + alpha);
            x2 = x1, x1 = x, y2 = y1, y1 = y;
            while (window < 4 && double(n) >= (from + edges[window + 1]) * kRate) ++window;
            if (window >= 0 && window < 4) sum[window] += y * y;
        }
    }
    for (int i = 0; i < 4; ++i) out[i] = float(10 * std::log10(sum[i] + 1e-12));
}

// The answers of the PC's library in the places of the game that have ten volumes or more, summed up in the same way:
// at 300, 1000 and 3000 Hz, from the early delay on to 50, 150, 400 and 800 ms.
struct Measured { int type; float energy[3][4]; };
const Measured kLibrary[] = {
    {6, {{-31.7f, -33.3f, -41.8f, -49.7f}, {-28.1f, -31.2f, -39.3f, -47.7f}, {-26.8f, -32.4f, -41.0f, -51.6f}}},
    {10, {{-38.2f, -45.5f, -53.3f, -60.8f}, {-35.3f, -45.8f, -52.0f, -62.9f}, {-35.2f, -50.6f, -56.6f, -70.6f}}},
    {19, {{-32.0f, -28.2f, -38.5f, -45.4f}, {-27.9f, -24.6f, -34.8f, -41.5f}, {-26.6f, -24.1f, -34.8f, -42.1f}}},
    {17, {{-23.2f, -29.0f, -40.2f, -51.0f}, {-19.3f, -25.8f, -36.7f, -47.3f}, {-18.4f, -25.9f, -37.1f, -48.7f}}},
    {15, {{-16.6f, -37.1f, -42.1f, -53.0f}, {-13.3f, -40.3f, -48.0f, -62.1f}, {-13.4f, -44.0f, -57.0f, -71.9f}}},
    {7, {{-30.3f, -29.3f, -34.7f, -37.7f}, {-25.7f, -25.5f, -30.7f, -33.6f}, {-23.2f, -23.8f, -29.3f, -33.1f}}},
    {18, {{-26.0f, -25.2f, -35.4f, -44.0f}, {-21.9f, -22.0f, -31.8f, -40.2f}, {-20.9f, -21.7f, -31.9f, -41.1f}}},
    {20, {{-29.9f, -27.6f, -36.7f, -42.2f}, {-26.1f, -24.3f, -33.4f, -38.9f}, {-24.9f, -24.4f, -34.2f, -40.8f}}},
    {1, {{-24.2f, -41.2f, -47.0f, -61.0f}, {-21.6f, -44.0f, -50.1f, -67.7f}, {-22.5f, -50.0f, -58.1f, -77.3f}}},
    {21, {{-37.4f, -32.3f, -41.3f, -47.1f}, {-33.5f, -28.9f, -38.3f, -43.7f}, {-32.1f, -28.8f, -39.0f, -45.5f}}},
    {2, {{-29.6f, -30.3f, -36.1f, -40.2f}, {-25.4f, -27.1f, -32.6f, -36.7f}, {-23.4f, -26.6f, -32.6f, -38.0f}}},
};

AudioAsset wave(int channels, uint32_t frames) {
    AudioAsset a;
    a.package = "P";
    a.object = "noise";
    a.codec = "ima";
    a.sample_rate = kRate;
    a.channels = channels;
    a.frames = a.loop_length = frames;
    return a;
}

struct Sound {
    int channels = 1;
    bool spatial = true, low_tones = false, slow = false;
    uint8_t group = 0;
    float side = 0.f, level = 1.f;
    int place = 0;
    uint32_t dry_groups = 0;
};

// A short sound and the second after it.
std::vector<int16_t> heard(const Sound& s) {
    const uint32_t frames = 4800;
    std::vector<int16_t> pcm(size_t(frames) * size_t(s.channels));
    uint32_t seed = 1;
    for (auto& v : pcm) v = int16_t(int32_t((seed = seed * 1664525u + 1013904223u) >> 18) - 8192);
    std::vector<uint8_t> packed;
    ima_encode(pcm.data(), frames, s.channels, &packed);
    AudioMixer mixer;
    const auto asset = wave(s.channels, frames);
    mixer.add_asset(asset, packed);
    mixer.set_capture(true);
    mixer.set_listener({0.f, 0.f, 0.f}, 0.f, 0.f);
    EchoValues place = echo_preset(s.place);
    place.level = s.place ? s.level : 0.f;
    mixer.set_place(place, s.dry_groups);
    AudioPlan plan;
    plan.pc_audio = true;
    plan.group_index = s.group;
    AudioLeaf leaf{asset.key()};
    leaf.spatial = s.spatial;
    leaf.attenuate = false;
    plan.leaves.push_back(leaf);
    const Vec3 source{200.f, s.side, 0.f};
    mixer_slow = s.slow;
    mixer.tick(1.f / 60.f);
    const uint32_t id = mixer.play(plan, "cue", "Default", &source, .5f, 1.f);
    if (s.low_tones) mixer.modulate(id, 0, 1.f, 1.f, .2f);
    for (int i = 0; i < 70; ++i) mixer.tick(1.f / 60.f);
    mixer_slow = false;
    return mixer.captured();
}

double loudness(const std::vector<int16_t>& pcm, double from, double to) {
    double sum = 0;
    for (size_t i = size_t(from * kRate) * 2; i < size_t(to * kRate) * 2 && i < pcm.size(); ++i) sum += double(pcm[i]) * pcm[i];
    return std::sqrt(sum);
}
}  // namespace

TEST(audio_echo_is_near_the_library_of_the_pc) {
    double all = 0;
    int count = 0;
    for (const auto& place : kLibrary) {
        const auto answer = click(place.type, size_t(kRate));
        double worst = 0, off = 0;
        for (int band = 0; band < 3; ++band) {
            float ours[4];
            windows(answer, band == 0 ? 300. : band == 1 ? 1000. : 3000., double(echo_preset(place.type).early_delay), ours);
            double total = 0, wanted = 0;
            for (int i = 0; i < 4; ++i) {
                const double d = double(ours[i] - place.energy[band][i]);
                all += d * d;
                ++count;
                worst = std::max(worst, std::fabs(d));
                total += std::pow(10., double(ours[i]) / 10);
                wanted += std::pow(10., double(place.energy[band][i]) / 10);
            }
            off = std::max(off, std::fabs(10 * std::log10(total / wanted)));
        }
        std::printf("    place %2d: a band is %.1f dB off, a part of it %.1f dB\n", place.type, off, worst);
        CHECK(off < 3.);
    }
    std::printf("    all parts: %.2f dB\n", std::sqrt(all / count));
    CHECK(std::sqrt(all / count) < 4.);
}

TEST(audio_echo_does_not_depend_on_the_length_of_a_tick) {
    const auto one = click(6, 9000, 800), other = click(6, 9000, 37);
    CHECK(one.left == other.left);
    CHECK(one.right == other.right);
    // The two sides are different sounds, so that the echo is wide.
    double cross = 0, left = 0, right = 0;
    for (size_t i = 0; i < one.left.size(); ++i) {
        cross += double(one.left[i]) * double(one.right[i]);
        left += double(one.left[i]) * double(one.left[i]);
        right += double(one.right[i]) * double(one.right[i]);
    }
    CHECK(std::fabs(cross / std::sqrt(left * right)) < .2);
}

TEST(audio_echo_dies_out_and_rests) {
    for (int type = 0; type < kEchoPresets; ++type) {
        Echo echo(kRate);
        auto values = echo_preset(type);
        values.level = 1.8f;  // Volume .9 of the maps: no louder than 1
        echo.set(values);
        CHECK(echo.rests() && echo.bytes() < 256 * 1024);
        std::vector<float> in(4800), left(4800), right(4800);
        uint32_t seed = 7;
        for (auto& v : in) v = float((seed = seed * 1664525u + 1013904223u) >> 16) / 65536.f - .5f;
        echo.render(in.data(), left.data(), right.data(), in.size());
        CHECK_EQ(echo.rests(), type == 0);
        float last = 0;
        for (int i = 0; i < 100 && !echo.rests(); ++i) {
            std::fill(left.begin(), left.end(), 0.f);
            std::fill(right.begin(), right.end(), 0.f);
            echo.render(nullptr, left.data(), right.data(), left.size());
            last = 0;
            for (size_t n = 0; n < left.size(); ++n) last = std::max({last, std::fabs(left[n]), std::fabs(right[n])});
        }
        CHECK(echo.rests());
        CHECK(last < 1e-4f);
    }
}

// 01029CA0 and 01029F10
TEST(audio_echo_goes_from_place_to_place_in_a_straight_line) {
    EchoFade fade;
    CHECK_EQ(fade.at(0.).level, 0.f);
    fade.go(6, .5f, 2.f, 10.);
    CHECK_EQ(fade.at(10.).level, 0.f);
    CHECK_NEAR(fade.at(11.).level, .5f, 1e-6);
    CHECK_NEAR(fade.at(11.).decay, (echo_preset(0).decay + echo_preset(6).decay) / 2, 1e-6);
    CHECK_NEAR(fade.at(11.).early_delay, (echo_preset(0).early_delay + echo_preset(6).early_delay) / 2, 1e-6);
    // The same type with another level: nothing happens.
    fade.go(6, .9f, 2.f, 11.);
    CHECK_NEAR(fade.at(11.5).level, .75f, 1e-6);
    // On the way, somewhere else: from what is heard now.
    fade.go(15, .9f, 2.f, 11.5);
    CHECK_NEAR(fade.at(12.5).level, (.75f + 1.8f) / 2, 1e-6);
    CHECK_NEAR(fade.at(13.5).level, 1.8f, 1e-6);
    CHECK_EQ(fade.at(20.).early, echo_preset(15).early);
    // Default is silence, whatever its volume says.
    fade.go(0, .5f, 2.f, 20.);
    CHECK_EQ(fade.at(22.).level, 0.f);
    CHECK_EQ(fade.type(), 0);
}

// 010D7273
TEST(audio_mixer_sends_the_right_sounds_to_the_place) {
    Sound mono;
    const auto dry = heard(mono);
    mono.place = 6;
    const auto hall = heard(mono);
    CHECK_EQ(dry.size(), hall.size());
    CHECK_EQ(loudness(dry, .2, 1.1), 0.);
    CHECK(loudness(hall, .2, 1.1) > 1000.);
    // The echo has the same level from every side.
    mono.side = 5000.f;
    CHECK(heard(mono) != hall);
    CHECK_NEAR(loudness(heard(mono), .2, 1.1) / loudness(hall, .2, 1.1), 1., .001);
    mono.side = 0.f;
    // Both ways through the mixer give the same.
    mono.slow = true;
    CHECK(heard(mono) == hall);
    mono.slow = false;
    // Less high tones in the sound, less in its echo.
    mono.low_tones = true;
    CHECK(loudness(heard(mono), .2, 1.1) < .8 * loudness(hall, .2, 1.1));
    mono.low_tones = false;
    // One channel without a place goes in too.
    mono.spatial = false;
    CHECK(loudness(heard(mono), .2, 1.1) > 1000.);
    // bNoReverb
    mono.group = 3;
    mono.dry_groups = 1u << 3;
    CHECK_EQ(loudness(heard(mono), .2, 1.1), 0.);
    mono.dry_groups = 1u << 4;
    CHECK(loudness(heard(mono), .2, 1.1) > 1000.);

    Sound music;
    music.channels = 2;
    music.spatial = false;
    const auto before = heard(music);
    music.place = 6;
    CHECK(heard(music) == before);
    music.spatial = true;
    CHECK(loudness(heard(music), .2, 1.1) > 1000.);
    music.slow = true;
    const auto slow = heard(music);
    music.slow = false;
    CHECK(slow == heard(music));
}
