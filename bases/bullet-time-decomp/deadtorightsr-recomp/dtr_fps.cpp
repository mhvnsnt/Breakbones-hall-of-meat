// Dead to Rights: Retribution: frame rate and game speed.
//
// The game goes by the clock. Its main loop (sub_8291E168) ends every frame in sub_828A4828 (the
// main object), which measures the frame and leaves behind
//     8306CF3C  frames a second as measured
//     8306CF94  the step in seconds, no longer than the slowest rate allows, times the game's scale
//     8306CF7C  the same step in 60ths of a second,  8306CF90 the measured rate over 60
//     8306CF84  all steps so far in seconds,         8306CF9C all steps so far in 60ths
// so any frame rate runs at the right speed. What is done here: the measured time wobbles by a
// millisecond while pictures are shown evenly, which makes everything that moves tremble a
// little; near the wanted rate the game moves on by the even step instead, and the difference is
// made up bit by bit.
#include "game.h"

#if GAME_DTR
#include "log.h"
#include "options.h"
#include "gpu/renderer.h"

#include "ppc_context.h"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace dtr::cheats { void Tick(PPCContext& ctx, uint8_t* base); }   // dtr_cheats.cpp

namespace
{
    constexpr uint32_t kRate = DTR_ADDR(0x8306CF3C, 0x8309FEFC), kStep = DTR_ADDR(0x8306CF94, 0x8309FF54);
    constexpr uint32_t kStep60 = DTR_ADDR(0x8306CF7C, 0x8309FF3C), kRate60 = DTR_ADDR(0x8306CF90, 0x8309FF50);
    constexpr uint32_t kTotal = DTR_ADDR(0x8306CF84, 0x8309FF44), kTotal60 = DTR_ADDR(0x8306CF9C, 0x8309FF5C);
    std::atomic<double> s_gameSeconds{ 0 }, s_realSeconds{ 0 };

    float LoadF(uint8_t* base, uint32_t a)
    {
        uint32_t u = PPC_LOAD_U32(a);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }
    void StoreF(uint8_t* base, uint32_t a, float f)
    {
        uint32_t u;
        std::memcpy(&u, &f, 4);
        PPC_STORE_U32(a, u);
    }
}

extern "C" void __imp__sub_828A4828(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_828A4828)
{
    __imp__sub_828A4828(ctx, base);

    static const bool s_raw = std::getenv("DTR_OLD_PACING") != nullptr;
    const float rate = LoadF(base, kRate);
    if (!(rate > 0) || !std::isfinite(rate))
        return;
    const float real = 1 / rate;
    float used = real;
    static float s_owed = 0;
    const float fps = dtr::options::PacedFps() > 0 ? dtr::options::PacedFps() : float(dtr::options::Fps());
    const float even = fps > 0 ? 1 / fps : 0;
    if (!s_raw && even > 0 && std::fabs(real - even) < even * 0.45f)
    {
        s_owed += real - even;
        const float back = s_owed * 0.05f;
        s_owed -= back;
        used = even + back;
        const float k = used / real, step = LoadF(base, kStep), step60 = LoadF(base, kStep60);
        StoreF(base, kStep, step * k);
        StoreF(base, kStep60, step60 * k);
        StoreF(base, kRate, rate / k);
        StoreF(base, kRate60, LoadF(base, kRate60) / k);
        StoreF(base, kTotal, LoadF(base, kTotal) + step * (k - 1));
        StoreF(base, kTotal60, LoadF(base, kTotal60) + step60 * (k - 1));
    }
    else
        s_owed = 0;
    dtr::renderer::NotePace(0, used * 1000);
    s_realSeconds = s_realSeconds + real;
    s_gameSeconds = s_gameSeconds + LoadF(base, kStep);
    PPCContext saved = ctx;
    dtr::cheats::Tick(saved, base);
}

// A picture that is ready to be shown: r3 = its address, and in bits 8 to 11 how many vblanks after
// the one before it goes up. The game asks for two, but for one while it loads and in some films,
// so those ran at twice the chosen frame rate (240 at 120 FPS, 60 at the console's 30). Two for
// all of them, as options.cpp sets the vblank to twice the frame rate. DTR_ONE_VBLANK=1: as it was.
extern "C" void __imp__sub_8296AF00(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_8296AF00)
{
    static const bool s_asItWas = std::getenv("DTR_ONE_VBLANK") != nullptr;
    static uint32_t s_before = 2;
    const uint32_t interval = (ctx.r3.u32 >> 8) & 15;
    if (interval != s_before)
    {
        static int s_logged = 0;
        if (s_logged++ < 40)
            dtr::Log("Frame rate: the game asks for %u vblanks a picture%s", interval, interval < 2 && !s_asItWas ? ", gets 2" : "");
        s_before = interval;
    }
    if (interval < 2 && !s_asItWas)
        ctx.r3.u64 = (ctx.r3.u32 & ~0xF00u) | 0x200;
    __imp__sub_8296AF00(ctx, base);
}

namespace dtr::options
{
    double GameSpeed()
    {
        double game = s_gameSeconds.exchange(0), real = s_realSeconds.exchange(0);
        return real > 0 ? game / real : 0;
    }
}
#endif
