// Dead to Rights: Retribution: the cheats.
//
// Everybody is one kind of object: +24 is 1 when the player controls them, +740 their health,
// +1504 their focus (the slow motion), and slot 384 of their function table gives what they carry.
// Nearly all of it is the game's own: its level scripts use the same functions for scenes in
// which nobody may die (faSetInvincibility) or run dry (FaSetInfiniteAmmo).
#include "game.h"

#if GAME_DTR
#include "dtr_player.h"
#include "log.h"
#include "memory.h"
#include "options.h"

#include "ppc_context.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

extern "C" void __imp__sub_825E0A28(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__sub_825C9BA8(PPCContext& ctx, uint8_t* base);
PPC_EXTERN_FUNC(sub_82535F78);   // what they carry, weapon slot (6 = both), endless ammunition or not
PPC_EXTERN_FUNC(sub_8231CAB0);   // health -> f1, the full amount

namespace
{
    constexpr uint32_t kControl = 24, kHealth = 740, kFocus = 1504;
    constexpr uint32_t kHumanTable = DTR_ADDR(0x8200AA08, 0x8200AB38), kPlayerTable = DTR_ADDR(0x8200ACB0, 0x8200ADD0),
                       kDogTable = DTR_ADDR(0x820149D0, 0x82014D18), kCarriesSlot = DTR_ADDR(384, 380);

    float LoadF(uint8_t* base, uint32_t a)
    {
        uint32_t u = PPC_LOAD_U32(a);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }

    void Once(std::atomic<bool>& said, const char* what)
    {
        if (!said.exchange(true))
            dtr::Log("Cheats: %s", what);
    }

    std::atomic<uint32_t> s_player{ 0 };
    const bool s_log = std::getenv("DTR_HIT_LOG") != nullptr;
    uint32_t s_ammoFor = 0;   // who was given endless ammunition

    bool IsDog(uint8_t* base, uint32_t who) { return PPC_LOAD_U32(who) == kDogTable; }
    bool Ours(uint8_t* base, uint32_t who) { return who && (PPC_LOAD_U32(who + kControl) == 1 || IsDog(base, who)); }

    void EndlessAmmo(PPCContext ctx, uint8_t* base, uint32_t who, bool on)
    {
        ctx.r3.u64 = who;
        PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(who) + kCarriesSlot));
        if (!ctx.r3.u32)
            return;
        ctx.r4.u64 = 6;
        ctx.r5.u64 = on;
        sub_82535F78(ctx, base);
    }
}

uint32_t dtr::player::Current() { return s_player; }

namespace
{
    std::atomic<int> s_doing{ 0 };
    std::atomic<int64_t> s_doingAt{ 0 };
    int64_t NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    // What they carry holds two places for a gun, in the hand and put away.
    bool HasGun(PPCContext ctx, uint8_t* base, uint32_t who)
    {
        ctx.r3.u64 = who;
        PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(who) + kCarriesSlot));
        if (!ctx.r3.u32)
            return false;
        uint32_t found[4] = {};
        for (int hand = 0; hand < 2; hand++)
            if (const uint32_t slots = PPC_LOAD_U32(ctx.r3.u32 + hand * 4))
                for (int i = 0; i < 2; i++)
                    found[hand * 2 + i] = PPC_LOAD_U32(slots + 16 + 84 + i * 96);
        if (s_log)
        {
            static uint32_t s_was[4] = {};
            if (std::memcmp(s_was, found, sizeof(found)))
                dtr::Log("Carries: %08X %08X, %08X %08X", found[0], found[1], found[2], found[3]);
            std::memcpy(s_was, found, sizeof(found));
        }
        return found[0] || found[1] || found[2] || found[3];
    }
}

bool dtr::player::AsDog() { return Doing(s_doing.load()) == Doing::Dog; }
dtr::player::Doing dtr::player::Now() { return NowMs() - s_doingAt > 250 ? Doing::Menu : Doing(s_doing.load()); }

// Everybody's own update starts here (r3 = who).
PPC_FUNC(sub_825C9BA8)
{
    const uint32_t who = ctx.r3.u32;
    if (PPC_LOAD_U32(who + kControl) == 1)
    {
        if (s_player.exchange(who) != who)
        {
            dtr::Log("Player: %08X (functions at %08X)%s", who, PPC_LOAD_U32(who), IsDog(base, who) ? ", the dog" : "");
            s_ammoFor = 0;
        }
        {
            using dtr::player::Doing;
            const Doing doing = IsDog(base, who) ? Doing::Dog : HasGun(ctx, base, who) ? Doing::Gun : Doing::Fists;
            if (s_doing.exchange(int(doing)) != int(doing) && s_log)
                dtr::Log("Player: %s", doing == Doing::Dog ? "the dog" : doing == Doing::Gun ? "has a gun" : "has no gun");
            s_doingAt = NowMs();
        }
        static std::atomic<bool> s_saidAmmo{ false }, s_saidFocus{ false };
        if (!IsDog(base, who))
        {
            // Weapons picked up later need it as well.
            static int s_wait = 0;
            const bool want = dtr::options::InfiniteAmmo();
            if (want && (s_ammoFor != who || --s_wait <= 0))
            {
                EndlessAmmo(ctx, base, who, true);
                s_ammoFor = who;
                s_wait = 15;
                Once(s_saidAmmo, "endless ammunition is on");
            }
            else if (!want && s_ammoFor == who)
            {
                EndlessAmmo(ctx, base, who, false);
                s_ammoFor = 0;
            }
        }
        if (dtr::options::InfiniteGauge())
            if (uint32_t focus = PPC_LOAD_U32(who + kFocus); focus && PPC_LOAD_U32(focus + 4))
            {
                // sub_82320030 adds to the charge, up to the most there is (+12), in the same place.
                const uint32_t data = PPC_LOAD_U32(PPC_LOAD_U32(PPC_LOAD_U32(focus + 4) + 8) + 92);
                if (data && LoadF(base, data + 792) < LoadF(base, focus + 12))
                {
                    PPC_STORE_U32(data + 792, PPC_LOAD_U32(focus + 12));
                    Once(s_saidFocus, "the slow motion charge is kept full");
                }
            }
    }
    __imp__sub_825C9BA8(ctx, base);
}

// Every loss of health: r3 = who, f1 = how much, r5 = who did it, r8 = not 0: exactly that much.
PPC_FUNC(sub_825E0A28)
{
    static std::atomic<bool> s_saidGod{ false }, s_saidHit{ false };
    const uint32_t who = ctx.r3.u32, by = ctx.r5.u32;
    if (s_log)
        dtr::Log("Hit: %08X (control %u) by %08X (control %u), %.2f, r6 %08X r7 %u r8 %u", who, PPC_LOAD_U32(who + kControl), by,
                 by ? PPC_LOAD_U32(by + kControl) : 0, ctx.f1.f64, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
    if (ctx.f1.f64 > 0)
    {
        const bool ours = Ours(base, who);
        if (ours && dtr::options::GodMode())
        {
            Once(s_saidGod, "no damage: a hit took no health");
            return;
        }
        if (!ours && by && by != who && Ours(base, by) && dtr::options::OneHitKills())
            if (uint32_t health = PPC_LOAD_U32(who + kHealth))
            {
                PPCContext c = ctx;
                c.r3.u64 = health;
                sub_8231CAB0(c, base);
                if (c.f1.f64 > ctx.f1.f64)
                {
                    ctx.f1.f64 = c.f1.f64;
                    ctx.r8.u64 = 1;
                    Once(s_saidHit, "one-hit kills: a hit took all health");
                }
            }
    }
    auto left = [&]() -> double {
        const uint32_t health = PPC_LOAD_U32(who + kHealth);
        if (!health)
            return -1;
        PPCContext c = ctx;
        c.r3.u64 = health;
        sub_8231CAB0(c, base);
        return c.f1.f64;
    };
    const double before = s_log ? left() : 0;
    __imp__sub_825E0A28(ctx, base);
    if (s_log)
        dtr::Log("Hit: %08X had %.2f, has %.2f", who, before, left());
}

// sub_825E4A30: +52 which chapter to start (0 the prologue), -1 for a level by its name at +53.
extern "C" void __imp__sub_825E4A30(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_825E4A30)
{
    if (const uint32_t at = ctx.r3.u32)
        dtr::Log("Chapter: %d \"%.40s\"", int8_t(PPC_LOAD_U8(at + 52)), reinterpret_cast<const char*>(base + at + 53));
    __imp__sub_825E4A30(ctx, base);
}

// DTR_CHAPTER=n (tests): straight into chapter n from the title screen, DTR_CHAPTER_AT seconds
// (12) after the start.
namespace
{
    void StartChapter(PPCContext ctx, uint8_t* base)
    {
        static const char* s_want = std::getenv("DTR_CHAPTER");
        if (!s_want)
            return;
        static const auto s_begin = std::chrono::steady_clock::now();
        static const char* s_at = std::getenv("DTR_CHAPTER_AT");
        static const double s_wait = s_at ? std::atof(s_at) : 12;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - s_begin).count() < s_wait)
            return;
        const uint32_t what = dtr::SystemAlloc(256);
        PPC_STORE_U8(what + 52, uint8_t(std::atoi(s_want)));
        s_want = nullptr;
        ctx.r3.u64 = what;
        sub_825E4A30(ctx, base);
    }
}

namespace dtr::cheats
{
    void Tick(PPCContext& ctx, uint8_t* base) { StartChapter(ctx, base); }
}
#endif
