// The echo of a place: one for all the sounds, on the thread of the mixer.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace amr {

// What a place asks for. The names are those of ReverbVolume.EReverbPreset, the numbers those of the PC at 01F6C230.
struct EchoValues {
    float level = 0.f;       // of the whole echo
    float diffusion = 1.f, gain = 0.f, high = 0.f;
    float decay = 1.f;       // seconds for 60 dB
    float decay_high = .5f;  // the same for 5 kHz, as a part of it
    float early = 0.f, early_delay = .02f, late = 0.f, late_delay = .04f;
    float air = 1.f;         // what a metre of air leaves of 5 kHz
    bool operator==(const EchoValues& o) const;
};
constexpr int kEchoPresets = 23;
const EchoValues& echo_preset(int type);  // level 1. A number out of the list is Default, without an echo.

// From the echo of one place to that of the next (01029CA0, 01029F10).
class EchoFade {
public:
    // Another level or time for the type that is there already changes nothing.
    void go(int type, float volume, float seconds, double now);
    const EchoValues& at(double now);
    int type() const { return type_; }

private:
    int type_ = 0;
    double start_ = 0, end_ = 0;
    EchoValues from_, to_, now_;
};

// Runs at half the rate of the mixer: above 10 kHz the echo of a place has next to nothing.
class Echo {
public:
    explicit Echo(int rate);
    void set(const EchoValues& values);
    // Adds the echo of `in` to both sides. `in` null is silence.
    void render(const float* in, float* left, float* right, size_t frames);
    bool rests() const { return rests_; }
    size_t bytes() const { return sizeof *this + memory_.size() * sizeof(float); }

private:
    static constexpr size_t kBlock = 32, kWide = 2 * kBlock, kReach = 14;  // kReach: what the half rate filter looks back
    static constexpr int kStages = 5, kTail = 8;
    // A ring of samples. The first block is there twice, so that a read never has to go around.
    struct Line {
        float* data = nullptr;
        uint32_t size = 0, delay = 0, clock = 0;
        const float* read(uint32_t back) const {
            const uint32_t at = clock + size - back;
            return data + (at >= size ? at - size : at);
        }
        void write(const float* x);
        void step() { if ((clock += kBlock) == size) clock = 0; }
    };
    // What the way through four lines leaves of a sound: less of all, and less still of the high tones.
    struct Loss { float keep[4] = {}, open[4] = {}, held[4] = {}; };
    using Four = float[4][kBlock];
    static void lose(Loss& loss, const Line* lines, Four& out);
    // Four sounds wait for four times and are mixed: each click becomes four.
    void through(Line* lines, Four& x, Loss* loss);
    void tap(uint32_t from, uint32_t to, Four& x) const;
    void block();

    float rate_;
    std::vector<float> memory_;
    Line before_, stages_[kStages][4], tail_[kTail];
    Loss late_loss_, tail_loss_[2];
    struct Gains { float early = 0, late = 0, tail = 0; uint32_t early_delay = 0, late_delay = 0; };
    Gains now_, next_;
    float in_step_ = 1, in_held_ = 0, turn_cos_ = 1, turn_sin_ = 0;
    EchoValues values_;
    float in_[kReach + kWide] = {}, half_[2][kReach / 2 + kBlock] = {}, out_[2][kWide] = {};
    size_t filled_ = 0;
    uint32_t still_ = 0;
    bool rests_ = true;
};

// A filter of one pole, y += step * (x - y), that leaves `high` of a tone of 5 kHz.
inline float low_pass_step(float high, float rate) {
    const float m = (1.f - std::cos(2.f * 3.14159265358979323846f * 5000.f / rate)) * high * high;
    const float rest = 1.f - high * high;
    if (!(rest > 1e-4f)) return 1.f;
    return std::min(1.f, (std::sqrt(m * m + 2.f * m * rest) - m) / rest);
}

}  // namespace amr
