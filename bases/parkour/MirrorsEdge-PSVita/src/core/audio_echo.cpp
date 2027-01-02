#include "audio_echo.h"

#include <cstring>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

namespace amr {
namespace {
// 01F6C230, 72 bytes each. The level is not in the table: it is the Volume of the place.
//                 diff  gain    high    decay  part  early   delay  late    delay  air
constexpr EchoValues kPresets[kEchoPresets] = {
    {1.f, 1.00f, .0000f, .0000f, 1.00f, 0.50f, .0000f, .020f, .0000f, .040f, 1.000f},   // Default
    {1.f, 1.00f, .6666f, .2511f, 1.49f, 0.54f, .6531f, .007f, .3055f, .011f, 0.950f},   // Bathroom
    {1.f, 1.00f, .3333f, .7079f, 2.31f, 0.64f, .4411f, .012f, .9089f, .017f, 0.994f},   // StoneRoom
    {1.f, 1.00f, .6666f, .5781f, 4.32f, 0.59f, .4032f, .020f, .7170f, .030f, 0.960f},   // Auditorium
    {1.f, 1.00f, .3000f, .5623f, 3.92f, 0.70f, .2427f, .020f, .9977f, .029f, 0.994f},   // ConcertHall
    {1.f, 1.00f, .5333f, 1.000f, 2.91f, 1.30f, .5000f, .015f, .7063f, .022f, 0.960f},   // Cave
    {1.f, 1.00f, .4000f, .7079f, 1.49f, 0.59f, .2458f, .007f, .6019f, .011f, 0.994f},   // Hallway
    {1.f, 1.00f, .5000f, .7612f, 2.70f, 0.79f, .2472f, .013f, .6346f, .020f, 0.990f},   // StoneCorridor
    {1.f, 1.00f, .6333f, .7328f, 1.49f, 0.86f, .2500f, .007f, .9954f, .011f, 0.970f},   // Alley
    {1.f, 0.79f, 1.000f, .0224f, 1.49f, 0.54f, .0525f, .162f, .4937f, .088f, 0.940f},   // Forest
    {1.f, 0.50f, 1.000f, .3981f, 1.49f, 0.67f, .0730f, .007f, .0779f, .011f, 0.970f},   // City
    {1.f, 0.27f, 1.000f, .0562f, 1.49f, 0.21f, .0407f, .300f, .0984f, .100f, 0.960f},   // Mountains
    {1.f, 1.00f, 1.000f, .3162f, 1.49f, 0.83f, .0000f, .061f, .5623f, .025f, 0.960f},   // Quarry
    {1.f, 0.21f, 1.000f, .1000f, 1.49f, 0.50f, .0585f, .179f, .0553f, .100f, 1.000f},   // Plain
    {1.f, 1.00f, .8000f, 1.000f, 1.65f, 1.50f, .2082f, .008f, .2652f, .012f, 0.970f},   // ParkingLot
    {1.f, 0.80f, .6666f, .3162f, 2.81f, 0.14f, 1.6387f, .014f, .4742f, .021f, 0.940f},  // SewerPipe
    {1.f, 1.00f, 1.000f, .0100f, 1.49f, 0.10f, .5963f, .007f, .1412f, .011f, 1.000f},   // Underwater
    {1.f, 1.00f, .6666f, .5011f, 1.10f, 0.83f, .6310f, .005f, .5623f, .010f, 0.994f},   // SmallRoom
    {1.f, 1.00f, .6666f, .5011f, 1.30f, 0.83f, .3162f, .010f, .7943f, .020f, 0.994f},   // MediumRoom
    {1.f, 1.00f, 1.000f, .5011f, 1.50f, 0.83f, .1585f, .020f, .3162f, .040f, 0.994f},   // LargeRoom
    {1.f, 1.00f, .8666f, .5011f, 1.80f, 0.70f, .2239f, .015f, .3981f, .030f, 0.994f},   // MediumHall
    {1.f, 1.00f, 1.000f, .5011f, 1.80f, 0.70f, .1000f, .030f, .1885f, .060f, 0.994f},   // LargeHall
    {1.f, 1.00f, .6666f, .7943f, 1.30f, 0.90f, 1.000f, .002f, 1.000f, .010f, 1.000f},   // Plate
};

// Own design, in milliseconds. The levels and the lengths are fitted to the measured answers of the PC's library.
constexpr float kStageMs[5][4] = {{0.0f, 5.9f, 13.7f, 23.3f}, {0.9f, 3.4f, 6.2f, 10.0f}, {0.6f, 1.5f, 2.9f, 4.8f},
                                  {1.9f, 8.1f, 15.0f, 22.6f}, {2.2f, 22.9f, 42.2f, 61.4f}};
constexpr int kEarlyStages = 3;
constexpr float kTailMs[8] = {82.8f, 109.4f, 127.9f, 149.0f, 166.8f, 190.7f, 213.4f, 240.4f};
constexpr float kLongestDelay = .42f;  // Mountains waits .3 and .1
constexpr float kSpeedOfSound = 343.3f;
constexpr float kEarly = 1.62f, kLate = 1.27f, kTailOut = 0.90f;

// Half the rate and back: every second one of these is 0, the middle one is a half.
constexpr float kHalf[4] = {.312454f, -.084708f, .032343f, -.010089f};

#ifdef __ARM_NEON
struct F4 { float32x4_t v; };
inline F4 load(const float* p) { return {vld1q_f32(p)}; }
inline void store(float* p, F4 a) { vst1q_f32(p, a.v); }
inline F4 all(float x) { return {vdupq_n_f32(x)}; }
inline F4 operator+(F4 a, F4 b) { return {vaddq_f32(a.v, b.v)}; }
inline F4 operator-(F4 a, F4 b) { return {vsubq_f32(a.v, b.v)}; }
inline F4 operator*(F4 a, F4 b) { return {vmulq_f32(a.v, b.v)}; }
inline void turn_over(F4 (&x)[4]) {
    const float32x4x2_t a = vtrnq_f32(x[0].v, x[1].v), b = vtrnq_f32(x[2].v, x[3].v);
    x[0].v = vcombine_f32(vget_low_f32(a.val[0]), vget_low_f32(b.val[0]));
    x[1].v = vcombine_f32(vget_low_f32(a.val[1]), vget_low_f32(b.val[1]));
    x[2].v = vcombine_f32(vget_high_f32(a.val[0]), vget_high_f32(b.val[0]));
    x[3].v = vcombine_f32(vget_high_f32(a.val[1]), vget_high_f32(b.val[1]));
}
#else
struct F4 { float v[4]; };
inline F4 load(const float* p) { return {{p[0], p[1], p[2], p[3]}}; }
inline void store(float* p, F4 a) { std::memcpy(p, a.v, sizeof a.v); }
inline F4 all(float x) { return {{x, x, x, x}}; }
inline F4 operator+(F4 a, F4 b) { return {{a.v[0] + b.v[0], a.v[1] + b.v[1], a.v[2] + b.v[2], a.v[3] + b.v[3]}}; }
inline F4 operator-(F4 a, F4 b) { return {{a.v[0] - b.v[0], a.v[1] - b.v[1], a.v[2] - b.v[2], a.v[3] - b.v[3]}}; }
inline F4 operator*(F4 a, F4 b) { return {{a.v[0] * b.v[0], a.v[1] * b.v[1], a.v[2] * b.v[2], a.v[3] * b.v[3]}}; }
inline void turn_over(F4 (&x)[4]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < i; ++j) std::swap(x[i].v[j], x[j].v[i]);
}
#endif
}  // namespace

bool EchoValues::operator==(const EchoValues& o) const {
    return level == o.level && diffusion == o.diffusion && gain == o.gain && high == o.high && decay == o.decay &&
           decay_high == o.decay_high && early == o.early && early_delay == o.early_delay && late == o.late &&
           late_delay == o.late_delay && air == o.air;
}

const EchoValues& echo_preset(int type) { return kPresets[type > 0 && type < kEchoPresets ? type : 0]; }

void EchoFade::go(int type, float volume, float seconds, double now) {
    if (type == type_) return;
    from_ = at(now);
    type_ = type;
    to_ = echo_preset(type);
    to_.level = type ? volume * 2.f : 0.f;
    start_ = now;
    end_ = now + seconds;
}

const EchoValues& EchoFade::at(double now) {
    if (now >= end_) return now_ = to_;
    const float t = float(std::max(0., now - start_) / (end_ - start_));
    const auto mix = [t](float a, float b) { return a + (b - a) * t; };
    now_.level = mix(from_.level, to_.level);
    now_.diffusion = mix(from_.diffusion, to_.diffusion);
    now_.gain = mix(from_.gain, to_.gain);
    now_.high = mix(from_.high, to_.high);
    now_.decay = mix(from_.decay, to_.decay);
    now_.decay_high = mix(from_.decay_high, to_.decay_high);
    now_.early = mix(from_.early, to_.early);
    now_.early_delay = mix(from_.early_delay, to_.early_delay);
    now_.late = mix(from_.late, to_.late);
    now_.late_delay = mix(from_.late_delay, to_.late_delay);
    now_.air = mix(from_.air, to_.air);
    return now_;
}

void Echo::Line::write(const float* x) {
    std::memcpy(data + clock, x, kBlock * sizeof(float));
    if (!clock) std::memcpy(data + size, x, kBlock * sizeof(float));
}

Echo::Echo(int rate) : rate_(float(rate) * .5f) {
    size_t total = 0;
    // Room for the wait, for the block that is written and for the copy of the first one.
    const auto plan = [&](Line& line, float seconds) {
        line.delay = uint32_t(seconds * rate_ + .5f);
        line.size = (line.delay / uint32_t(kBlock) + 2) * uint32_t(kBlock);
        total += line.size + kBlock;
    };
    const auto each = [&](auto&& f) {
        f(before_, kLongestDelay);
        for (int s = 0; s < kStages; ++s)
            for (int i = 0; i < 4; ++i) f(stages_[s][i], kStageMs[s][i] * .001f);
        for (int i = 0; i < kTail; ++i) f(tail_[i], kTailMs[i] * .001f);
    };
    each(plan);
    memory_.assign(total, 0.f);
    float* at = memory_.data();
    each([&](Line& line, float) { line.data = at; at += line.size + kBlock; });
    next_.late_delay = 1;
    now_ = next_;
}

void Echo::set(const EchoValues& v) {
    if (v == values_) return;
    values_ = v;
    // Above 1 the PC's library refuses the level and keeps the last one.
    const float gain = std::clamp(v.level, 0.f, 1.f) * v.gain;
    in_step_ = low_pass_step(v.high, rate_);
    turn_cos_ = std::cos(v.diffusion * .78539816f);
    turn_sin_ = std::sin(v.diffusion * .78539816f);
    next_.early = gain * v.early * kEarly;
    next_.late = gain * v.late * kLate;
    next_.tail = gain * v.late * kTailOut;
    next_.early_delay = uint32_t(std::min(v.early_delay, kLongestDelay) * rate_);
    next_.late_delay = uint32_t(std::min(v.early_delay + v.late_delay, kLongestDelay) * rate_);
    // Air takes its part of the high tones for every metre, in all the presets.
    const float decay = std::max(v.decay, .1f);
    float high = decay * v.decay_high;
    if (v.air < 1.f) high = std::min(high, -3.f / (std::log10(v.air) * kSpeedOfSound));
    high = std::clamp(high, .05f, decay);
    const auto loss = [&](Loss& l, const Line* lines) {
        for (int i = 0; i < 4; ++i) {
            const float seconds = float(lines[i].delay) / rate_;
            l.keep[i] = std::pow(10.f, -3.f * seconds / decay);
            l.open[i] = low_pass_step(std::pow(10.f, -3.f * seconds * (1.f / high - 1.f / decay)), rate_);
        }
    };
    loss(late_loss_, stages_[kStages - 1]);
    loss(tail_loss_[0], tail_);
    loss(tail_loss_[1], tail_ + 4);
}

void Echo::lose(Loss& loss, const Line* lines, Four& out) {
    const float* y[4];
    for (int i = 0; i < 4; ++i) y[i] = lines[i].read(lines[i].delay);
    const F4 keep = load(loss.keep), open = load(loss.open);
    F4 held = load(loss.held);
    for (size_t n = 0; n < kBlock; n += 4) {
        F4 x[4] = {load(y[0] + n), load(y[1] + n), load(y[2] + n), load(y[3] + n)};
        turn_over(x);  // now each holds one moment of the four lines
        for (F4& at : x) {
            held = held + open * (at - held);
            at = keep * held;
        }
        turn_over(x);
        for (int i = 0; i < 4; ++i) store(out[i] + n, x[i]);
    }
    store(loss.held, held);
}

void Echo::through(Line* lines, Four& x, Loss* loss) {
    const float* y[4];
    for (int i = 0; i < 4; ++i) {
        lines[i].write(x[i]);
        y[i] = loss ? x[i] : lines[i].read(lines[i].delay);
    }
    if (loss) lose(*loss, lines, x);
    for (int i = 0; i < 4; ++i) lines[i].step();
    // Two turns of 45 degrees mix all four; a smaller angle leaves more of each sound alone.
    const F4 c = all(turn_cos_), s = all(turn_sin_);
    for (size_t n = 0; n < kBlock; n += 4) {
        const F4 p = load(y[0] + n), q = load(y[1] + n), r = load(y[2] + n), t = load(y[3] + n);
        const F4 a = c * p + s * q, b = c * q - s * p, d = c * r + s * t, e = c * t - s * r;
        store(x[0] + n, c * a + s * d);
        store(x[1] + n, c * b + s * e);
        store(x[2] + n, c * d - s * a);
        store(x[3] + n, c * e - s * b);
    }
}

// The input of a stage. A wait that changes goes over from the old place to the new one within a block.
void Echo::tap(uint32_t from, uint32_t to, Four& x) const {
    const float *a = before_.read(from), *b = before_.read(to);
    for (size_t n = 0; n < kBlock; ++n) {
        const float v = .5f * (a[n] + (b[n] - a[n]) * (float(n) / float(kBlock)));
        x[0][n] = x[1][n] = x[3][n] = v;
        x[2][n] = -v;
    }
}

void Echo::block() {
    alignas(16) Four x, tail[2];
    float* const left = half_[0] + kReach / 2;
    float* const right = half_[1] + kReach / 2;
    // 1: half the rate, the tone of the place, and the wait.
    for (size_t n = 0; n < kBlock; ++n) {
        const float* m = in_ + 2 * n + kReach / 2;
        const float v = .5f * m[0] + kHalf[0] * (m[-1] + m[1]) + kHalf[1] * (m[-3] + m[3]) +
                        kHalf[2] * (m[-5] + m[5]) + kHalf[3] * (m[-7] + m[7]);
        x[0][n] = in_held_ += in_step_ * (v - in_held_);
    }
    std::memmove(in_, in_ + kWide, kReach * sizeof(float));
    before_.write(x[0]);

    // Levels go to their new value within a block.
    constexpr float kSteps[4] = {0.f, 1.f / float(kBlock), 2.f / float(kBlock), 3.f / float(kBlock)};
    const auto level = [&](float from, float to, size_t n) {
        return all(from) + all(to - from) * (load(kSteps) + all(float(n) / float(kBlock)));
    };
    // 2: the first echoes.
    tap(now_.early_delay, next_.early_delay, x);
    for (int s = 0; s < kEarlyStages; ++s) through(stages_[s], x, nullptr);
    for (size_t n = 0; n < kBlock; n += 4) {
        const F4 g = level(now_.early, next_.early, n);
        store(left + n, g * load(x[0] + n));
        store(right + n, g * load(x[1] + n));
    }
    // 3: the late ones, and eight lines that feed each other.
    tap(now_.late_delay, next_.late_delay, x);
    for (int s = kEarlyStages; s < kStages; ++s) through(stages_[s], x, s == kStages - 1 ? &late_loss_ : nullptr);
    lose(tail_loss_[0], tail_, tail[0]);
    lose(tail_loss_[1], tail_ + 4, tail[1]);
    const F4 eighth = all(.35355339f), half = all(.70710678f);  // the roots of 1/8 and 1/2: the energy stays
    for (size_t n = 0; n < kBlock; n += 4) {
        // Every line gets a part of all eight, with the signs of a Hadamard matrix.
        F4 v[8];
        for (int i = 0; i < 4; ++i) {
            const F4 a = load(tail[0][i] + n), b = load(tail[1][i] + n);
            v[i] = a + b;
            v[i + 4] = a - b;
        }
        for (int k = 0; k < 8; k += 4) {
            const F4 a = v[k] + v[k + 2], b = v[k + 1] + v[k + 3], c = v[k] - v[k + 2], d = v[k + 1] - v[k + 3];
            v[k] = eighth * (a + b);
            v[k + 1] = eighth * (a - b);
            v[k + 2] = eighth * (c + d);
            v[k + 3] = eighth * (c - d);
        }
        const F4 g = level(now_.late, next_.late, n), h = level(now_.tail, next_.tail, n);
        store(left + n, load(left + n) + g * load(x[0] + n) + h * v[1]);
        store(right + n, load(right + n) + g * load(x[1] + n) + h * v[2]);
        for (int i = 0; i < 4; ++i) {
            const F4 more = half * load(x[i] + n);
            store(tail[0][i] + n, v[i] + more);
            store(tail[1][i] + n, v[i + 4] - more);
        }
    }
    for (int i = 0; i < kTail; ++i) {
        tail_[i].write(tail[i / 4][i % 4]);
        tail_[i].step();
    }
    before_.step();
    now_ = next_;
    // 4: back to the rate of the mixer.
    for (int side = 0; side < 2; ++side) {
        float* const from = half_[side];
        for (size_t n = 0; n < kBlock; ++n) {
            const float* m = from + n + 3;
            out_[side][2 * n] = m[0];
            out_[side][2 * n + 1] = 2.f * (kHalf[0] * (m[0] + m[1]) + kHalf[1] * (m[-1] + m[2]) +
                                           kHalf[2] * (m[-2] + m[3]) + kHalf[3] * (m[-3] + m[4]));
        }
        std::memmove(from, from + kBlock, kReach / 2 * sizeof(float));
    }
}

void Echo::render(const float* in, float* left, float* right, size_t frames) {
    // A place without an echo hears nothing. What is on its way still dies out before the work stops.
    if (next_.early == 0.f && next_.tail == 0.f) in = nullptr;
    if (in) {
        still_ = 0;
        rests_ = false;
    } else if (rests_) return;
    for (size_t done = 0; done < frames;) {
        const size_t part = std::min(frames - done, kWide - filled_);
        for (size_t n = 0; n < part; ++n) {
            left[done + n] += out_[0][filled_ + n];
            right[done + n] += out_[1][filled_ + n];
            in_[kReach + filled_ + n] = in ? in[done + n] : 0.f;
        }
        filled_ += part;
        done += part;
        if (filled_ < kWide) continue;
        block();
        filled_ = 0;
    }
    if (in) return;
    still_ += uint32_t(frames);
    if (float(still_) < (1.5f * values_.decay + kLongestDelay) * 2.f * rate_) return;  // 90 dB down
    rests_ = true;
    std::fill(memory_.begin(), memory_.end(), 0.f);
    std::memset(in_, 0, sizeof in_);
    std::memset(half_, 0, sizeof half_);
    std::memset(out_, 0, sizeof out_);
    for (Loss* l : {&late_loss_, &tail_loss_[0], &tail_loss_[1]}) std::memset(l->held, 0, sizeof l->held);
    in_held_ = 0.f;
}
}  // namespace amr
