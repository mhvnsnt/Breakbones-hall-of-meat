// Game-specific hooks (Skate It, PAL RVSP69). Routed from config/hle.txt.
//
// Controls: the skater reads input through Sk8::Input::cInput logical
// channels and gets tricks from Sk8::Input::GestureRecognizer. With the
// Skate 3 control scheme, selected channels are answered from the controller
// and stick-recognized Flick-It gestures are handed to the game as if the
// motion recognizer had produced them.
//
// Post-processing: each deferred post-FX layer can be skipped from settings.

#include <algorithm>
#include <cmath>
#include <cstring>

#include "cpu.h"
#include "config.h"
#include "log.h"
#include "controls.h"
#include "memory.h"
#include "ppc_funcs.h"

namespace {

// Logical channels (from Sk8::Input::InputSK8 getters).
enum Channel {
    CH_NUNCHUK_MANUAL = 3,
    CH_MANUAL = 4,
    CH_GRAB = 9,
    CH_DPAD_BRAKE = 10,
};

void return_float(PPCContext& ctx, float v) {
    ctx.f[1].ps0 = v;
    ctx.f[1].ps1 = v;
}

uint32_t float_bits(float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    return u;
}

}  // namespace

// bool cInput::GetState(int channel, float, float, float, float) const
PPC_FUNC(hle_cInputGetState) {
    const controls::Overrides& o = controls::overrides();
    if (o.active && (int32_t)ctx.r[4] == CH_GRAB) {
        ctx.r[3] = o.grab ? 1 : 0;
        return;
    }
    orig_cInputGetState(ctx, base);
}

// float cInput::GetValue(int channel, float, float, float, float) const
PPC_FUNC(hle_cInputGetValue) {
    const controls::Overrides& o = controls::overrides();
    if (o.active) {
        switch ((int32_t)ctx.r[4]) {
        case CH_NUNCHUK_MANUAL:
        case CH_MANUAL: return_float(ctx, o.manual); return;
        case CH_GRAB: return_float(ctx, o.grab_value); return;
        case CH_DPAD_BRAKE: return_float(ctx, o.brake); return;
        default: break;
        }
    }
    orig_cInputGetValue(ctx, base);
}

// bool GestureRecognizer::PopGesture(lm_Buttonless& id, float& duration, float& peak)
uint64_t sim_step();
int surface_slope();
PPC_FUNC(hle_PopGesture) {
    int32_t id;
    float duration, strength;
    bool first = false;
    if (controls::overrides().active && controls::pop_gesture(id, duration, strength, first)) {
        mem::w32(ctx.r[4], (uint32_t)id);
        mem::w32(ctx.r[5], float_bits(duration));
        mem::w32(ctx.r[6], float_bits(strength));
        if (first) LOG_DBG("game: gesture %d injected (%.2fs, %.1fg) slope %d step %llu", id, duration, strength, surface_slope(), (unsigned long long)sim_step());
        ctx.r[3] = 1;
        return;
    }
    orig_PopGesture(ctx, base);
}

#define POSTFX_HOOK(native, flag)              \
    PPC_FUNC(hle_##native) {                   \
        if (!config::s.flag) return;           \
        orig_##native(ctx, base);              \
    }

POSTFX_HOOK(PostFXBloom, pp_bloom)

// PostFXDepthOfFieldLayer::Render(packet**, uint). It first copies the finished
// scene at half size into a texture that the bloom pass then uses as its input.
// Leaving the whole pass out made bloom reuse its own old output forever: a
// faint, upside-down ghost of an earlier frame lay over the picture. Without
// depth of field only that copy is made.
PPC_FUNC(hle_PostFXDepthOfField) {
    if (config::s.pp_depth_of_field) {
        orig_PostFXDepthOfField(ctx, base);
        return;
    }
    auto size = [](uint32_t a) { float f; uint32_t u = mem::r32(a); memcpy(&f, &u, 4); return (uint32_t)f; };
    uint32_t self = ctx.r[3], lr = ctx.lr;
    ctx.r[3] = mem::r32(self + 8);
    ctx.r[4] = size(self + 16);
    ctx.r[5] = size(self + 20);
    ctx.r[6] = 1;
    ctx.r[7] = 0;
    ctx.r[8] = 0x7FFFFFFF;
    cpu::call(ctx, 0x8027FC38);  // ScreenGrab: resolve the EFB
    ctx.lr = lr;
}

// Behaviours::DisableTricks::Begin: the landing state locks tricks for 0.3 s.
PPC_FUNC(hle_DisableTricks) {
    if (config::s.landing_trick_delay) orig_DisableTricks(ctx, base);
}
// Behaviours::IsDoingTrick::Begin: a trick was started, so a buffered flick has
// been used (see controls::pop_gesture).
PPC_FUNC(hle_TrickStarted) {
    controls::gesture_used();
    LOG_DBG("game: trick started step %llu", (unsigned long long)sim_step());
    orig_TrickStarted(ctx, base);
}
POSTFX_HOOK(PostFXStylized, pp_color_grading)
POSTFX_HOOK(PostFXVignette, pp_vignette)
POSTFX_HOOK(PostFXWipeout, pp_wipeout_effect)
POSTFX_HOOK(SkaterShadow, pp_skater_shadow)

// u8 SCGetAspectRatio(): the game renders anamorphic 16:9 when this returns 1.
// Follow the display aspect setting so the image is never stretched.
PPC_FUNC(hle_SCGetAspectRatio) {
    orig_SCGetAspectRatio(ctx, base);
    static int logged = 0;
    uint32_t want = config::s.aspect == config::ASPECT_4_3 ? 0 : 1;
    if (!logged++) LOG_INFO("game: SCGetAspectRatio system=%u -> %u", ctx.r[3], want);
    ctx.r[3] = want;
}


// Diagnostics: log tasks registered with the game's Sk8::Scheduler and their
// rate parameters (SKATEIT_LOG_TASKS=1).
#include <cstdlib>
#include "cpu.h"
static void log_task(PPCContext& ctx, const char* which) {
    static int on = getenv("SKATEIT_LOG_TASKS") ? 1 : 0;
    if (!on) return;
    uint32_t task = ctx.r[4], vt = task ? mem::r32(task) : 0;
    const char* name = "?";
    for (int i = 0; i < 16 && vt; i++) {
        uint32_t fn = mem::r32(vt + i * 4);
        if (fn < 0x80004000 || fn > 0x80600000) continue;
        const char* s = cpu::symbol_for(fn);
        if (s && strstr(s, "OnTask")) { name = s; break; }
    }
    LOG_INFO("task: %s sched %08X task %08X choice %u f1 %g f2 %g : %s", which, ctx.r[3], task, ctx.r[5],
             ctx.f[1].ps0, ctx.f[2].ps0, name);
}
PPC_FUNC(hle_AddTaskSmall) { log_task(ctx, "S<2,5,7>"); sub_80352988_orig(ctx, base); }
PPC_FUNC(hle_AddTaskLarge) { log_task(ctx, "S<10,5,15>"); sub_803530C0_orig(ctx, base); }

// ---------------------------------------------------------------------------
// Frame rate unlock (config::s.unlock_framerate).
//
// Gameplay runs a fixed-step simulation: an OS alarm samples input at 60 Hz
// (a game variable, lowered for slow motion), and GameSimulationTask advances
// one 1/60 s step per new sample. The step length is hard-coded all over the
// physics (SimulationManager::Step, animation, drags, drives), so the step
// rate must never change: at 120 steps a second the skater covered twice the
// distance. GamePresentationTask splits each rendered frame over two
// scheduler updates (Stage1, then Stage2), so the game natively renders at
// half the step rate (30 fps).
//
// Unlocked, during active (unpaused) gameplay only: both presentation stages
// run in the same update and every simulation step is rendered (60 game
// frames a second). Frames beyond that, up to the FPS cap, are produced by the
// renderer, which blends between the last two game frames (gx/interp.inl).
// ---------------------------------------------------------------------------
#include <string>
#include <unordered_map>
#include <chrono>
#include "hw/hw.h"
#include "gx/gx.h"
#include "gx/render.h"
#include <atomic>
namespace cpu {
extern std::atomic<uint64_t> g_idle_ns;
}

namespace {

constexpr uint32_t kMoviePlaying = 0x806DCDCC;      // -> Sk8AppMan state, byte +48
constexpr uint32_t kLastRetrace = 0x806DCBD8;
constexpr uint32_t kPauseMan = 0x806DCCF4;          // -> Sk8::PauseMan
constexpr uint32_t fn_IsRestoreAllowed = 0x8007B0E0;
constexpr uint32_t fn_PresentationMovie = 0x80368E08;
constexpr uint32_t fn_PresentationStage1 = 0x80368DF8;
constexpr uint32_t fn_PresentationStage2 = 0x80368E00;
constexpr uint32_t fn_VIGetRetraceCount = 0x804FCD78;
constexpr uint32_t fn_PauseIsActive = 0x803A5BAC;

bool g_merge = false;       // render every sim step (both stages per update)
bool g_gameplay = false;    // unlocked gameplay pacing active
bool g_skating = false;     // simulation running, not paused, no movie (input: gameplay mode)
uint64_t g_skating_checked_ns = 0;
uint64_t g_last_sim_ns = 0;
uint64_t g_steps = 0;           // simulation steps so far
uint64_t g_pres_steps = 0;      // g_steps at the last rendered frame
uint64_t g_last_pres_ns = 0;
double g_sim_cost_ns = 5e6, g_pres_cost_ns = 5e6;  // host time per step / rendered frame (average)
bool g_every_second = false;    // too slow to draw every step: draw every second one
constexpr uint32_t kStepRate = 0x806DB8EC;  // steps per second the game asked for (60; less in slow motion)

// The simulation must keep its 60 steps a second, or the game runs in slow
// motion. When the CPU is too busy to also draw every step, only every second
// one is drawn, as the original game does; the renderer blends over the rest.
void balance_load(uint64_t t) {
    static uint64_t start = 0, steps0 = 0, since = 0;
    static int short_windows = 0;
    static int32_t last_want = 0;
    int32_t want = (int32_t)mem::r32(kStepRate);
    if (!g_gameplay || want < 10 || want > 60 || want != last_want || t - start > 1000000000ull) {
        last_want = want;
        start = t;
        steps0 = g_steps;
        short_windows = 0;
        return;
    }
    if (t - start < 400000000ull) return;
    double hz = (double)(g_steps - steps0) * 1e9 / (double)(t - start);
    start = t;
    steps0 = g_steps;
    // (Fewer steps while there is plenty of time left is slow motion.)
    double busy = (g_sim_cost_ns + g_pres_cost_ns) * want / 1e9;
    short_windows = hz < want * 0.975 && busy > 0.6 ? short_windows + 1 : 0;
    bool fits = busy < 0.72;
    bool next = g_every_second ? !(fits && t - since > 3000000000ull) : short_windows >= 2;
    if (next == g_every_second) return;
    g_every_second = next;
    since = t;
    short_windows = 0;
    LOG_INFO("game: drawing every %s (%.1f steps/s, step %.1f ms, frame %.1f ms)",
             next ? "second step, the CPU is busy" : "step again", hz, g_sim_cost_ns / 1e6, g_pres_cost_ns / 1e6);
}

bool g_pause_merge = false;     // pause menu: render every display frame

uint64_t now_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

double target_hz() {
    int cap = config::s.fps_cap > 0 ? config::s.fps_cap : (int)std::lround(render::display_hz());
    if (config::s.vsync) cap = std::min(cap, (int)std::lround(render::display_hz()));
    return std::clamp(cap, 60, 240);
}

uint32_t call_guest(PPCContext& ctx, uint32_t fn, uint32_t r3, double f1 = 0.0, uint32_t r4 = 0) {
    uint32_t lr = ctx.lr;
    ctx.r[3] = r3;
    ctx.r[4] = r4;
    ctx.f[1].ps0 = f1;
    ctx.f[1].ps1 = f1;
    cpu::call(ctx, fn);
    ctx.lr = lr;
    return ctx.r[3];
}

// Called once per presentation update: decides the pacing for the next frames.
void update_pacing(PPCContext& ctx) {
    uint64_t t = now_ns();
    bool movie = mem::r8(mem::r32(kMoviePlaying) + 48) != 0;
    uint32_t pm = mem::r32(kPauseMan);
    // Simulation::Implementation::Simulate only steps the world when
    // PauseMan::IsActive(1) is true (flag 1 = simulation running).
    bool paused = !pm || call_guest(ctx, fn_PauseIsActive, pm, 0.0, 1) == 0;
    bool sim_running = g_last_sim_ns && t - g_last_sim_ns < 250000000ull;
    bool want = config::s.unlock_framerate && sim_running && !movie && !paused;
    g_skating = sim_running && !movie && !paused;
    g_skating_checked_ns = t;
    // Game speed: every step is 1/60 s of game time, so 60 steps per real
    // second is exactly the original speed.
    static const bool dbg = getenv("SKATEIT_DEBUG_PACING") != nullptr;
    static uint64_t dbg_t = 0, dbg_steps = 0;
    if (dbg && (!g_skating || !dbg_t)) {
        dbg_t = t;
        dbg_steps = g_steps;
    } else if (dbg && t - dbg_t > 10000000000ull) {
        double hz = (double)(g_steps - dbg_steps) * 1e9 / (double)(t - dbg_t);
        LOG_INFO("pacing: %.3f steps per second, game speed %.2f%% (unlock %s)", hz, hz / 0.6, g_merge ? "on" : "off");
        dbg_t = t;
        dbg_steps = g_steps;
    }

    if (want != g_gameplay) LOG_INFO("game: gameplay %s", want ? "started (60 steps/s, blended up to the FPS cap)" : "stopped");
    g_gameplay = want;
    // Pause menu (simulation stopped, scene still drawn): natively drawn at
    // 30 fps like gameplay; unlocked it is drawn every display frame (60).
    g_pause_merge = config::s.unlock_framerate && paused && !movie;
    g_merge = g_gameplay || g_pause_merge;
    // Retraces only pace when a finished step may be drawn and how often the
    // controller is read; frames are drawn once per step (PresentationOnTask).
    hw::vi::g_override_hz = g_gameplay ? 240.0 : g_pause_merge ? 60.0 : 0.0;
    double hz = target_hz();
    render::set_blend_rate(g_gameplay && hz > 61.0 ? hz : 0.0);  // (a 60 fps cap needs no blending)
}

}  // namespace

namespace game_hooks {
// True while skating (as opposed to menus, pause, movies). Presentation only
// runs in-game, so a stale answer (front end) counts as "not skating".
bool in_gameplay() { return g_skating && now_ns() - g_skating_checked_ns < 250000000ull; }
}  // namespace game_hooks

#if defined(__linux__) && defined(__x86_64__)
#include <signal.h>
#include <ucontext.h>
#include <xmmintrin.h>
// Debug (SKATEIT_TRAP_NAN=1): records every floating point operation of the
// simulation that creates an invalid number, with the guest call chain; the
// last ones are logged when the skeleton turns invalid.
namespace nan_trap {
struct Hit { uint64_t step; uintptr_t rip; uint32_t lr[8]; };
Hit g_hits[256];
uint64_t g_count = 0;
PPCContext* g_ctx = nullptr;
bool g_on = false;
void on_fpe(int, siginfo_t*, void* uc_) {
    ucontext_t* uc = (ucontext_t*)uc_;
    Hit& h = g_hits[g_count++ % 256];
    h.step = g_steps;
    h.rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    uint32_t sp = g_ctx->r[1];
    for (int i = 0; i < 8; i++) {
        uint32_t next = sp >= 0x80000000u && sp < 0x94000000u ? mem::r32(sp) : 0;
        h.lr[i] = next > sp && next < 0x94000000u ? mem::r32(next + 4) : 0;
        sp = next;
    }
    uc->uc_mcontext.fpregs->mxcsr = (uc->uc_mcontext.fpregs->mxcsr | _MM_MASK_INVALID) & ~0x3Fu;
    uc->uc_mcontext.gregs[REG_EFL] |= 0x100;  // run that one instruction, then trap again
}
void on_step(int, siginfo_t*, void* uc_) {
    ucontext_t* uc = (ucontext_t*)uc_;
    uc->uc_mcontext.gregs[REG_EFL] &= ~0x100ll;
    if (g_on) uc->uc_mcontext.fpregs->mxcsr = uc->uc_mcontext.fpregs->mxcsr & ~(_MM_MASK_INVALID | 0x3Fu);
}
bool enabled() { static const bool on = getenv("SKATEIT_TRAP_NAN") != nullptr; return on; }
void begin(PPCContext& ctx) {
    if (!enabled()) return;
    if (!g_ctx) {
        struct sigaction a = {};
        a.sa_flags = SA_SIGINFO;
        a.sa_sigaction = on_fpe;
        sigaction(SIGFPE, &a, nullptr);
        a.sa_sigaction = on_step;
        sigaction(SIGTRAP, &a, nullptr);
    }
    g_ctx = &ctx;
    g_on = true;
    _mm_setcsr(_mm_getcsr() & ~(_MM_MASK_INVALID | 0x3Fu));
}
void end() {
    if (!enabled()) return;
    g_on = false;
    _mm_setcsr((_mm_getcsr() | _MM_MASK_INVALID) & ~0x3Fu);
}
void report() {
    static bool done = false;
    if (!enabled() || done) return;
    done = true;
    LOG_INFO("nan: %llu hits in total, now step %llu, simulate at %zx", (unsigned long long)g_count, (unsigned long long)g_steps, (size_t)&sub_803A2704_orig);
    for (uint64_t i = g_count > 200 ? g_count - 200 : 0; i < g_count; i++) {
        const Hit& h = g_hits[i % 256];
        std::string t;
        uint32_t fs;
        for (uint32_t lr : h.lr) if (lr) t += std::string(" < ") + std::string(cpu::symbol_for(lr, &fs)).substr(0, 48);
        LOG_INFO("nan: step %llu rip %zx%s", (unsigned long long)h.step, (size_t)h.rip, t.c_str());
    }
}
}  // namespace nan_trap
#else
namespace nan_trap { void begin(PPCContext&) {} void end() {} void report() {} }
#endif

PPC_FUNC(hle_SimulateStep) {
    g_last_sim_ns = now_ns();
    g_steps++;
    cpu::ScopedTime st(cpu::T_SIM);
    nan_trap::begin(ctx);
    sub_803A2704_orig(ctx, base);
    nan_trap::end();
    g_sim_cost_ns += ((double)(now_ns() - g_last_sim_ns) - g_sim_cost_ns) * 0.05;
}

// GamePresentationTask::OnTask(float dt, IScheduler*, uint)
PPC_FUNC(hle_PresentationOnTask) {
    uint32_t self = ctx.r[3];
    double dt = ctx.f[1].ps0;
    uint32_t r4 = ctx.r[4], r5 = ctx.r[5];
    // The scheduler polls this task until the next retrace (~1 million calls
    // a second): the pacing decision is refreshed at most once a millisecond.
    static uint64_t paced_ns = 0;
    uint64_t t = now_ns();
    if (t - paced_ns >= 1000000ull) {
        paced_ns = t;
        update_pacing(ctx);
        balance_load(t);
    }
    if (!g_merge || mem::r8(self + 16)) {  // native pacing (or finish a split frame)
        ctx.r[3] = self;
        ctx.r[4] = r4;
        ctx.r[5] = r5;
        ctx.f[1].ps0 = ctx.f[1].ps1 = dt;
        sub_8035BBA4_orig(ctx, base);
        return;
    }
    bool movie = mem::r8(mem::r32(kMoviePlaying) + 48) != 0;
    if (!movie && g_gameplay && t - g_last_pres_ns < 100000000ull) {
        if (g_steps == g_pres_steps) {
            mem::w8(self + 24, 1);  // no new simulation step to draw yet: retry
            return;
        }
        if (g_every_second && g_steps - g_pres_steps < 2) {
            // Step not drawn. "Done", not "retry": the scheduler only starts the
            // next update (and simulation step) once no task wants a retry.
            mem::w8(self + 24, 0);
            return;
        }
    }
    uint32_t rc = 0;
    if (!movie) {
        // Cheap check first: nothing to do until the next retrace.
        rc = call_guest(ctx, fn_VIGetRetraceCount, 0);
        if (rc == mem::r32(kLastRetrace)) {
            mem::w8(self + 24, 1);  // no retrace since the last frame: retry
            return;
        }
    }
    if (!call_guest(ctx, fn_IsRestoreAllowed, mem::r32(self + 12))) {
        mem::w8(self + 24, 0);
        return;
    }
    mem::w8(self + 24, 0);
    if (movie) {
        call_guest(ctx, fn_PresentationMovie, mem::r32(self + 8), 1.0 / 30.0);
        return;
    }
    mem::w32(kLastRetrace, rc);
    g_last_pres_ns = t;
    cpu::ScopedTime st(cpu::T_PRES);
    // The frame covers the simulation steps since the previous one (natively
    // always two: 1/30 s).
    // Never more than that: the game was never run with longer frames, and
    // e.g. its sound mixer hangs on them (UpdateAREvent below).
    uint64_t steps = std::clamp<uint64_t>(g_steps - g_pres_steps, 1, 2);
    g_pres_steps = g_steps;
    double frame_dt = (double)steps / 60.0;
    // Tell the renderer which moment this frame shows (BP register 0x5A, unused
    // by the hardware; see blend::kStepReg).
    uint32_t rate = std::min<uint32_t>(mem::r32(kStepRate), 255);
    gx::wgpipe_write(0x61, 1);
    gx::wgpipe_write(0x5Au << 24 | (rate & 0xFF) << 16 | (uint32_t)(g_steps & 0xFFFF), 4);
    call_guest(ctx, fn_PresentationStage1, mem::r32(self + 8), frame_dt);
    call_guest(ctx, fn_PresentationStage2, mem::r32(self + 8));
    g_pres_cost_ns += ((double)(now_ns() - t) - g_pres_cost_ns) * 0.05;
    mem::w8(self + 16, 0);
    float f = (float)dt;
    uint32_t u;
    memcpy(&u, &f, 4);
    mem::w32(self + 20, u);
}

// Sk8::Render::ViewCamera::SetPerspectiveMatrixRadians(fov, near, far, aspect).
// The gameplay camera passes aspect -1 ("default"), which the game resolves to
// a fixed 4:3 even in widescreen mode, so gameplay came out horizontally
// stretched on a 16:9 display. Use 16:9 unless the display is set to 4:3.
PPC_FUNC(hle_SetPerspectiveRadians) {
    if (config::s.aspect != config::ASPECT_4_3 && ctx.f[4].ps0 == -1.0) {
        ctx.f[4].ps0 = 16.0 / 9.0;
        ctx.f[4].ps1 = ctx.f[4].ps0;
    }
    sub_8026D8F8_orig(ctx, base);
}

// NFSMixMap::UpdateAREvent(stEvtMixCtlProc*): advances an attack/release sound
// envelope. The game's state machine never returns when the attack phase ends
// while the event is still triggered and retriggering is allowed: attack ends
// -> release from 0 -> retrigger -> attack at its very end -> attack ends...
// That needs the whole attack to pass within one update, so it only happened
// after slow frames, and froze the game. In that case the envelope is held just
// before the end of its attack (full level) until the trigger is gone, as it
// would be with a shorter update.
PPC_FUNC(hle_UpdateAREvent) {
    auto rf = [](uint32_t a) { float f; uint32_t u = mem::r32(a); memcpy(&f, &u, 4); return f; };
    auto wf = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); mem::w32(a, u); };
    uint32_t data = mem::r32(mem::r32(ctx.r[4])), env = mem::r32(ctx.r[4] + 4);
    bool triggered = mem::r32(mem::r32(env + 16)) != 0, retrigger = mem::r32(data) & 0x400;
    if (triggered && retrigger) {
        float unit = rf(ctx.r[2] - 30688), eps = rf(ctx.r[2] - 30684);
        float attack = unit * (float)(mem::r32(data + 12) & 0xFFF), release = unit * (float)(mem::r32(data + 20) & 0xFFF);
        uint32_t state = mem::r32(env);
        float t = rf(env + 4);
        if (state > 1) {  // releasing: goes back into the attack at the matching point
            if (t >= release) t = -1;  // (finished: the envelope is cleared)
            else t = release >= eps ? attack * (release - t) / release : attack;
        }
        if (t >= attack) {
            static bool logged = false;
            if (!logged) LOG_INFO("game: avoided an endless loop in the sound mixer");
            logged = true;
            if (attack <= 0) {
                mem::w32(env + 28, 32767);
                return;
            }
            mem::w32(env, 1);
            wf(env + 4, attack * 0.999f);
        }
    }
    sub_800E7994_orig(ctx, base);
}

// ---------------------------------------------------------------------------
// EA splash skip: the boot screen (fe/main/BootScreen) is a Flash animation
// that opens the title screen when it finishes and has no skip input. After
// A is pressed on it, each frame advances the front end several times so the
// animation plays out almost instantly and the game moves on by itself.
// AptUpdate(level, flags) advances the Flash player by one frame per call.
//
// Its jingle is a fire-and-forget FE sound (ui_splash_movie_sfx) that cannot
// be stopped, so the FE sound effects volume is held at 0 until the jingle
// would have ended (title music is on the music bus and is unaffected).
// ---------------------------------------------------------------------------
#include "hw/ipc.h"
#include "input.h"

namespace {
constexpr uint32_t fn_SetMasterSfxVolumeFe = 0x802F1E44;
constexpr uint64_t kJingleNs = 11000000000ull;  // splash start -> jingle end
int32_t g_fe_sfx_volume = 32767;                // last volume the game set
bool g_fe_sfx_muted = false;
uint64_t g_fe_sfx_mute_until = 0;

void set_fe_sfx_volume(PPCContext& ctx, int32_t v) {
    uint32_t save[11];
    memcpy(save, &ctx.r[3], sizeof(save));
    double f1 = ctx.f[1].ps0;
    uint32_t lr = ctx.lr;
    ctx.r[3] = (uint32_t)v;
    cpu::call(ctx, fn_SetMasterSfxVolumeFe);
    memcpy(&ctx.r[3], save, sizeof(save));
    ctx.f[1].ps0 = ctx.f[1].ps1 = f1;
    ctx.lr = lr;
}
}  // namespace

// Csis::SetMaster_sfx_volume_Fe(int 0..32767)
PPC_FUNC(hle_SetMasterSfxVolumeFe) {
    if (!g_fe_sfx_muted) g_fe_sfx_volume = (int32_t)ctx.r[3];
    else if ((int32_t)ctx.r[3] != 0) {
        g_fe_sfx_volume = (int32_t)ctx.r[3];  // applied when the mute ends
        ctx.r[3] = 0;
    }
    sub_802F1E44_orig(ctx, base);
}

PPC_FUNC(hle_AptUpdate) {
    static bool skipping = false;
    static uint64_t boot_seen_ns = 0;
    uint64_t t = now_ns();
    bool on_boot = disc::was_read("/BootScreen.apt") && !disc::was_read("/TitleScreen.apt");
    if (on_boot && !boot_seen_ns) boot_seen_ns = t;
    if (!on_boot) skipping = false;
    bool burst = false;
    if (on_boot && !skipping && (input::get(0).buttons & input::BTN_A)) {
        skipping = burst = true;
        LOG_INFO("game: skipping the EA splash");
        g_fe_sfx_mute_until = std::max<uint64_t>(t + 1000000000ull, boot_seen_ns + kJingleNs);
        g_fe_sfx_muted = true;
        set_fe_sfx_volume(ctx, 0);
    }
    if (g_fe_sfx_muted && t >= g_fe_sfx_mute_until) {
        g_fe_sfx_muted = false;
        set_fe_sfx_volume(ctx, g_fe_sfx_volume);
    }
    // Skipping: the whole animation (~11 s, 660 frames) is played out within
    // this one update; it stops on its last frame, which opens the title
    // screen. Later updates still run a few frames each in case it needed more.
    uint32_t r3 = ctx.r[3], r4 = ctx.r[4];
    int n = burst ? 720 : skipping ? 12 : 1;
    for (int i = 0; i < n; i++) {
        ctx.r[3] = r3;
        ctx.r[4] = r4;
        sub_80032058_orig(ctx, base);
    }
    if (burst) LOG_DBG("game: splash played out in %.0f ms", (now_ns() - t) / 1e6);
}

// Debug (SKATEIT_TEST_BAIL=1): holding the Nunchuk C button requests a
// wipeout, for testing the wipeout effect from scripts.
PPC_FUNC(hle_DoesPlayerRequestWipeout) {
    static bool on = getenv("SKATEIT_TEST_BAIL") != nullptr;
    if (on && (input::get(0).nc_buttons & input::NC_C)) {
        ctx.r[3] = 1;
        return;
    }
    sub_8021001C_orig(ctx, base);
}

// ---------------------------------------------------------------------------
// Controller checks. The emulated Wii Remote is always connected and, with
// the Skate 3 scheme, always has its Nunchuk. The game polls the extension
// type WPAD reports; any transient "no Nunchuk" (a status handshake) made it
// show the controller popup and reopen the control-scheme screen in-game.
// ---------------------------------------------------------------------------

// int InputManager::GetActiveControlScheme(int): 0 Balance Board,
// 1 Remote + Nunchuk, 2 Remote.
PPC_FUNC(hle_GetActiveControlScheme) {
    sub_8034ACC4_orig(ctx, base);
    if (config::s.control_scheme == config::SCHEME_SKATE3 && ctx.r[3] == 2) ctx.r[3] = 1;
}

// Returns the first remote channel with a pending controller error (the
// "controller disconnected / Nunchuk" popup), or -1.
PPC_FUNC(hle_ControllerErrorChannel) {
    if (config::s.control_scheme == config::SCHEME_SKATE3) {
        ctx.r[3] = 0xFFFFFFFF;
        return;
    }
    sub_80102C5C_orig(ctx, base);
}

// AptSetDPDPosition(int x, int y, uchar remote): the menu cursor for this frame.
// The game derives it from the infrared camera, whose processing reacts late
// and then glides to the new position. The pointer position is known exactly,
// so it is used directly, for drawing and for what the cursor points at
// (AptInputIntegration keeps it at +528/+544; +560/+576 are the drawn ones).
PPC_FUNC(hle_AptSetDPDPosition) {
    input::Wiimote w = input::get(0);
    if (w.pointer_valid && ctx.r[5] == 0) {
        float fx, fy;
        input::pointer_pixels(w, fx, fy);
        int x = (int)std::lround(fx), y = (int)std::lround(fy);
        x = std::clamp(x, -107, 747);
        y = std::clamp(y, 0, 480);
        uint32_t o = mem::r32(mem::r32(ctx.r[13] - 9188) + 20);
        int margin = (int)mem::r32(o + 528) - (int)mem::r32(o + 560);  // 107 in widescreen, else 0
        if (margin != 107) x = std::clamp(x, 0, 640);
        mem::w32(o + 528, (uint32_t)(x + margin));
        mem::w32(o + 544, (uint32_t)y);
        mem::w32(o + 560, (uint32_t)x);
        mem::w32(o + 576, (uint32_t)y);
        ctx.r[3] = (uint32_t)x;
        ctx.r[4] = (uint32_t)y;
    }
    orig_AptSetDPDPosition(ctx, base);
}

// StateGraph::HierarchicalController::GetNextState(State*& out). Debug:
// SKATEIT_LOG_STATES=1 logs every state change of the skater's graphs.
static std::string graph_state_path(uint32_t st) {
    std::string path;
    for (int i = 0; st && i < 24; i++, st = mem::r32(st + 188)) {
        std::string n;
        for (uint32_t p = mem::r32(st + 12); p && n.size() < 40; p++) {
            char ch = (char)mem::r8(p);
            if (!ch) break;
            n += ch;
        }
        path = path.empty() ? n : n + "." + path;
    }
    return path;
}
static uint32_t g_action_graph = 0, g_action_state = 0;  // the graph that reads the controls
PPC_FUNC(hle_GraphNextState) {
    static const bool on = getenv("SKATEIT_LOG_STATES") != nullptr;
    uint32_t out = ctx.r[4], self = ctx.r[3];
    orig_GraphNextState(ctx, base);
    if (self == g_action_graph) g_action_state = mem::r32(out);
    else if (!g_action_graph && mem::r32(out) && graph_state_path(mem::r32(out)).rfind("Action.", 0) == 0) g_action_graph = self;
    if (!on) return;
    static std::unordered_map<uint32_t, std::string> last;
    std::string now = graph_state_path(mem::r32(out));
    if (now == last[self]) return;
    last[self] = now;
    LOG_INFO("state %08X %.3f: %s step %llu", self, (double)now_ns() / 1e9, now.c_str(), (unsigned long long)g_steps);
}

// PhysicalPlayerStateChanger::CalcSuggestedState(state). Debug: logs why the
// skater is respawned (state 602).
uint64_t sim_step() { return g_steps; }
static bool log_states() {
    static const bool on = getenv("SKATEIT_LOG_STATES") != nullptr;
    return on;
}
PPC_FUNC(hle_AllowedToTrick) {
    orig_AllowedToTrick(ctx, base);
    if (log_states() && !ctx.r[3] && controls::gesture_waiting()) LOG_INFO("refused: tricks disabled step %llu", (unsigned long long)g_steps);
}
PPC_FUNC(hle_OkToDoTrickOnStairs) {
    orig_OkToDoTrickOnStairs(ctx, base);
    if (log_states() && !ctx.r[3] && controls::gesture_waiting()) LOG_INFO("refused: stairs step %llu", (unsigned long long)g_steps);
}
static double g_air_since = 0;
static uint32_t g_phys_state = 1;  // 1 on the ground, 2 in the air, 3 grinding, 4 falling, 5 respawning
bool sim_on_ground() { return g_phys_state == 1; }
double sim_air_time() { return g_air_since > 0 ? std::max(1e-3, (double)now_ns() / 1e9 - g_air_since) : 0; }
static uint32_t g_filter_ctx = 0;
static float g_slope = 1;
int surface_slope() { return (int)(std::acos(std::clamp(g_slope, -1.0f, 1.0f)) * 57.3f); }
PPC_FUNC(hle_PhysFilteredState) {
    uint32_t want = mem::r32(ctx.r[3] + 192), self = ctx.r[3];
    g_filter_ctx = ctx.r[4];
    orig_PhysFilteredState(ctx, base);
    // (all conditions together tell the current state)
    static uint32_t cur = ~0u;
    if (ctx.r[3] && want != cur) {
        cur = g_phys_state = want;
        g_air_since = want == 2 ? (double)now_ns() / 1e9 : 0;
        if (log_states()) LOG_INFO("physics state %u step %llu", want, (unsigned long long)g_steps);
    }
    (void)self;
    if (!log_states()) return;
    // The skater's physics output, for the surface slope in the log.
    static uint64_t at = ~0ull;
    if (at == g_steps) return;
    at = g_steps;
    PPCContext saved = ctx;
    uint32_t obj = call_guest(ctx, 0x800F5D28, mem::r32(g_filter_ctx + 4), 0.0, 0x80215134);
    if (obj) {
        ctx.r[3] = obj;
        cpu::call(ctx, mem::r32(mem::r32(obj) + 44));
        uint32_t u = mem::r32(mem::r32(ctx.r[3] + 32) + 64);
        memcpy(&g_slope, &u, 4);
    }
    ctx = saved;
}
PPC_FUNC(hle_CalcSuggestedState) {
    static const bool on = getenv("SKATEIT_LOG_STATES") != nullptr;
    uint32_t self = ctx.r[3], was = ctx.r[4];
    orig_CalcSuggestedState(ctx, base);
    static int n = 0;
    if (!on || ctx.r[3] != 602 || was == 602 || n++ > 60) return;
    auto rf = [](uint32_t a) { float f; uint32_t u = mem::r32(a); memcpy(&f, &u, 4); return f; };
    uint32_t out = mem::r32(self), in = mem::r32(self + 4), ground = mem::r32(out + 24), m = mem::r32(out + 4);
    LOG_INFO("respawn: from state %u, flags %08X %08X, surface %u, bad ground %u, air %u, at %.2f %.2f %.2f", was, mem::r32(in + 1012),
             mem::r32(in + 1016), mem::r32(ground + 16), mem::r8(ground + 170), mem::r32(self + 44), rf(m + 36), rf(m + 40), rf(m + 44));
}
static float dbg_f(uint32_t a) { float f; uint32_t u = mem::r32(a); memcpy(&f, &u, 4); return f; }
PPC_FUNC(hle_SkeletonIsBadData) {
    static const bool on = getenv("SKATEIT_LOG_STATES") != nullptr;
    uint32_t body = ctx.r[3];
    orig_SkeletonIsBadData(ctx, base);
    static int n = 0;
    if (!on || !ctx.r[3] || n++ >= 40) return;
    nan_trap::report();
    uint32_t parts = mem::r32(mem::r32(body + 24) + 8), root = mem::r32(parts + 1900);
    std::string bad;
    for (uint32_t i = 0; i < 24; i++) {
        uint32_t rb = mem::r32(parts + i * 80 + 60);
        for (uint32_t o = 0; o < 64 && rb; o += 4)
            if (!std::isfinite(dbg_f(rb + o))) { bad += " " + std::to_string(i) + "+" + std::to_string(o); break; }
    }
    LOG_INFO("skeleton: bad body, speed %.2f %.2f %.2f limit %.1f, invalid:%s", dbg_f(root + 32), dbg_f(root + 36), dbg_f(root + 40),
             dbg_f(mem::r32(body + 56) + 132), bad.c_str());
}
PPC_FUNC(hle_UpdateHookPositions) {
    static const bool on = getenv("SKATEIT_LOG_STATES") != nullptr;
    uint32_t sk = ctx.r[3];
    orig_UpdateHookPositions(ctx, base);
    static int n = 0;
    if (!on || ctx.r[3] || n++ >= 40) return;
    LOG_INFO("skeleton: hooks out of place, asked %d", (int)((mem::r32(mem::r32(sk) + 1016) >> 15) & 1));
    for (uint32_t m : {9048u, 9096u, 9192u, 9432u, 9528u})
        LOG_INFO("   m%u: %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f | %.2f %.2f %.2f", m, dbg_f(sk + m), dbg_f(sk + m + 4), dbg_f(sk + m + 8),
                 dbg_f(sk + m + 12), dbg_f(sk + m + 16), dbg_f(sk + m + 20), dbg_f(sk + m + 24), dbg_f(sk + m + 28), dbg_f(sk + m + 32),
                 dbg_f(sk + m + 36), dbg_f(sk + m + 40), dbg_f(sk + m + 44));
}

// The game drops "bread crumbs" (positions) while the skater rides and
// respawns at the last one. When a physics glitch made the skater's position
// invalid (NaN), such a crumb was stored too, and respawning there was invalid
// again: the skater was respawned over and over and no longer reacted to
// anything. Invalid crumbs are neither stored nor used.
static bool valid_transform(uint32_t m) {
    for (uint32_t i = 0; i < 12; i++) {
        float f = dbg_f(m + i * 4);
        if (!std::isfinite(f) || std::fabs(f) > (i < 9 ? 2.0f : 1e5f)) return false;
    }
    return true;
}
static uint32_t g_good_crumb[12];
static bool g_have_crumb = false;
PPC_FUNC(hle_DropBreadCrumb) {
    if (!valid_transform(ctx.r[4])) return;
    for (uint32_t i = 0; i < 12; i++) g_good_crumb[i] = mem::r32(ctx.r[4] + i * 4);
    g_have_crumb = true;
    orig_DropBreadCrumb(ctx, base);
}
PPC_FUNC(hle_GetSuggestedBreadCrumb) {
    uint32_t out = ctx.r[3], self = ctx.r[4], lr = ctx.lr;
    for (int i = 0; i < 40; i++) {
        ctx.r[3] = out;
        ctx.r[4] = self;
        ctx.lr = lr;
        orig_GetSuggestedBreadCrumb(ctx, base);
        if (valid_transform(out)) return;  // (each call uses up one crumb)
    }
    LOG_WARN("game: respawn position was invalid, using the last good one");
    if (g_have_crumb)
        for (uint32_t i = 0; i < 12; i++) mem::w32(out + i * 4, g_good_crumb[i]);
}

// Reckoning::CalculateTransform: the skater's heading, up vector and position
// frame, after smoothing them with filters that remember earlier values. If the
// result ever becomes invalid (NaN, e.g. from two directions cancelling out),
// the filters keep it: not even a respawn resets them, so the game respawned
// the skater endlessly. The state after every valid update is kept and put
// back in that case, which skips one update of the heading.
PPC_FUNC(hle_ReckoningCalculateTransform) {
    constexpr uint32_t kFrom = 24, kTo = 664, kWords = (kTo - kFrom) / 4;
    struct Saved { bool valid = false; uint32_t w[kWords]; };
    static std::unordered_map<uint32_t, Saved> saved;
    static const uint64_t test = getenv("SKATEIT_TEST_NAN") ? strtoull(getenv("SKATEIT_TEST_NAN"), nullptr, 10) : 0;
    uint32_t self = ctx.r[3];
    static uint64_t tested = 0;
    if (test && g_skating && g_steps % test == 0 && tested != g_steps) {  // debug: break it every n steps
        tested = g_steps;
        for (uint32_t o = 0; o < 12; o += 4)
            for (uint32_t f : {324u, 512u, 588u}) mem::w32(self + f + o, 0x7FC00000);
        LOG_INFO("test: heading broken");
    }
    orig_ReckoningCalculateTransform(ctx, base);
    auto invalid = [](uint32_t w) { return (w & 0x7F800000u) == 0x7F800000u; };
    uint32_t bad = 0;
    for (uint32_t i = 0; i < kWords && !bad; i++)
        if (invalid(mem::r32(self + kFrom + i * 4))) bad = kFrom + i * 4;
    if (saved.size() > 64) saved.clear();
    Saved& s = saved[self];
    if (!bad) {
        s.valid = true;
        for (uint32_t i = 0; i < kWords; i++) s.w[i] = mem::r32(self + kFrom + i * 4);
        return;
    }
    static int logged = 0;
    if (logged++ < 20) {
        LOG_WARN("game: the skater's heading became invalid (+%u), %s", bad, s.valid ? "restored" : "cleared");
        nan_trap::report();
    }
    for (uint32_t i = 0; i < kWords; i++) {
        uint32_t a = self + kFrom + i * 4;
        if (s.valid) mem::w32(a, s.w[i]);
        else if (invalid(mem::r32(a))) mem::w32(a, 0);
    }
}

// ---------------------------------------------------------------------------
// Falls. The game compares impacts, board angles and landings with fixed limits,
// which are generous. The "Falling" setting scales them. In normal riding they
// stay under about half of the original limits.
// Debug: SKATEIT_DEBUG_FALLS=1 logs which checks would trip with lower limits.
namespace {
const bool g_dbg_falls = getenv("SKATEIT_DEBUG_FALLS") != nullptr;
constexpr float kProbe[] = {0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f};
template <class F> void probe_falls(PPCContext& ctx, const char* name, double f1, double f2, F&& tripped) {
    if (!g_dbg_falls) return;
    static std::unordered_map<std::string, uint64_t> last;
    PPCContext saved = ctx;
    float at = 0;
    for (float k : kProbe) {
        ctx = saved;
        ctx.f[1].ps0 = f1 * k;
        ctx.f[2].ps0 = f2 * k;
        if (tripped(k)) at = k;
    }
    ctx = saved;
    uint64_t& l = last[std::string(name) + std::to_string(at)];
    if (at > 0 && g_steps - l > 20) LOG_INFO("fall check %s: %.0f%% of the limit (%.3f %.3f) step %llu", name, at * 100, f1, f2, (unsigned long long)g_steps);
    if (at > 0) l = g_steps;
}
float fall_scale() {
    static const float scale[] = {1.0f, 0.7f, 0.5f};
    return scale[std::clamp(config::s.falling, 0, 2)];
}
}  // namespace

void log_fall(const char* name) {
    static uint64_t last = 0;
    if (log_states() && g_steps - last > 60) LOG_INFO("fall: %s step %llu", name, (unsigned long long)g_steps);
    last = g_steps;
}

#define FALL_SKELETON(Name)                                                                          \
    PPC_FUNC(hle_##Name) {                                                                           \
        uint32_t r3 = ctx.r[3];                                                                      \
        probe_falls(ctx, #Name, ctx.f[1].ps0, ctx.f[2].ps0, [&](float) {                             \
            ctx.r[3] = r3;                                                                           \
            orig_##Name(ctx, base);                                                                  \
            return ctx.r[3] != 0;                                                                    \
        });                                                                                          \
        ctx.f[1].ps0 *= fall_scale();                                                                \
        ctx.f[2].ps0 *= fall_scale();                                                                \
        orig_##Name(ctx, base);                                                                      \
        if (ctx.r[3]) log_fall(#Name);                                                                         \
    }
FALL_SKELETON(FallCollision)
FALL_SKELETON(FallForce)
FALL_SKELETON(FallSquashed)

#define FALL_BOARD(Name, flag)                                                                       \
    PPC_FUNC(hle_##Name) {                                                                           \
        uint32_t self = ctx.r[3];                                                                    \
        uint8_t was = mem::r8(self + flag);                                                          \
        probe_falls(ctx, #Name, ctx.f[1].ps0, ctx.f[2].ps0, [&](float) {                             \
            mem::w8(self + flag, 0);                                                                 \
            ctx.r[3] = self;                                                                         \
            orig_##Name(ctx, base);                                                                  \
            bool t = mem::r8(self + flag) != 0;                                                      \
            mem::w8(self + flag, was);                                                               \
            return t;                                                                                \
        });                                                                                          \
        ctx.f[1].ps0 *= fall_scale();                                                                \
        ctx.f[2].ps0 *= fall_scale();                                                                \
        orig_##Name(ctx, base);                                                                      \
        if (mem::r8(self + flag)) log_fall(#Name);                                                                         \
    }
FALL_BOARD(FallDeckFlipped, 23)
FALL_BOARD(FallDeckAcceleration, 22)

PPC_FUNC(hle_FallBadLanding) {
    uint32_t self = ctx.r[3], r4 = ctx.r[4], limits = mem::r32(mem::r32(mem::r32(ctx.r[13] - 9220) + 164) + 4);
    auto rf = [](uint32_t a) { float f; uint32_t u = mem::r32(a); memcpy(&f, &u, 4); return f; };
    auto wf = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); mem::w32(a, u); };
    static bool shown = false;
    if (g_dbg_falls && !shown) {
        shown = true;
        for (uint32_t o = 64; o < 288; o += 16)
            LOG_INFO("fall limits +%u: %.3f %.3f %.3f %.3f", o, rf(limits + o), rf(limits + o + 4), rf(limits + o + 8), rf(limits + o + 12));
    }
    const uint32_t scaled[] = {172, 176, 180, 232, 236, 248};
    float keep[6];
    for (int i = 0; i < 6; i++) keep[i] = rf(limits + scaled[i]);
    uint8_t was[4] = {mem::r8(self + 25), mem::r8(self + 26), mem::r8(self + 27), mem::r8(self + 28)};
    probe_falls(ctx, "FallBadLanding", 0, 0, [&](float k) {
        for (int i = 0; i < 6; i++) wf(limits + scaled[i], keep[i] * k);
        for (int i = 0; i < 4; i++) mem::w8(self + 25 + i, 0);
        ctx.r[3] = self;
        ctx.r[4] = r4;
        orig_FallBadLanding(ctx, base);
        bool t = (mem::r8(self + 25) | mem::r8(self + 26) | mem::r8(self + 27) | mem::r8(self + 28)) != 0;
        for (int i = 0; i < 4; i++) mem::w8(self + 25 + i, was[i]);
        for (int i = 0; i < 6; i++) wf(limits + scaled[i], keep[i]);
        return t;
    });
    for (int i = 0; i < 6; i++) wf(limits + scaled[i], keep[i] * fall_scale());
    orig_FallBadLanding(ctx, base);
    for (int i = 0; i < 6; i++) wf(limits + scaled[i], keep[i]);
    if (mem::r8(self + 25) | mem::r8(self + 26) | mem::r8(self + 28)) log_fall("FallBadLanding");
}
// PhysState_WipeoutGround::ManageRecovery(self): decides when a fall is over.
// The original gets up after 6 s of game time (longer in real time, falls run
// in slow motion), or on A once the body has come to rest, and ignores
// everything else. Here any face button or a flick gets up right away, and
// otherwise it happens a second after coming to rest.
PPC_FUNC(hle_ManageRecovery) {
    uint32_t self = ctx.r[3];
    orig_ManageRecovery(ctx, base);
    if (config::s.landing_trick_delay) return;
    static float last = 0;
    static double start = 0, rest = 0;
    double now = (double)now_ns() / 1e9;
    uint32_t bits = mem::r32(self + 44);
    float timer;
    memcpy(&timer, &bits, 4);
    if (timer < last || now - start > 30) {
        start = now;
        rest = 0;
    }
    last = timer;
    bool settled = mem::r8(self + 72), done = mem::r8(self + 73), respawning = mem::r8(self + 92);
    if (!settled) rest = 0;
    else if (!rest) rest = now;
    if (done || respawning) return;
    bool asked = now - start > 0.35 && controls::get_up_asked() < now - start - 0.1;
    if (!asked && !(rest && now - rest > 1.0)) return;
    mem::w8(self + 73, 1);
    controls::forget_gestures();
    LOG_DBG("game: getting up after %.2f s (%s) step %llu", now - start, asked ? "asked" : "at rest", (unsigned long long)g_steps);
}

// ActionGraphInputListener::Fill(self, intents).
// - The crouch before a trick belongs to a Wii Remote pose; here it follows the
//   stick pulled for a trick.
// - The brake only starts after 15 steps, because letting go earlier means a 180
//   slide. Here it brakes meanwhile; a tap still does the slide.
PPC_FUNC(hle_FillActionIntents) {
    uint32_t self = ctx.r[3], intents = ctx.r[4];
    orig_FillActionIntents(ctx, base);
    int crouch = controls::overrides().crouch;
    if (config::s.landing_trick_delay) return;
    constexpr uint32_t fn_Insert = 0x8031BBB0, kAnticMag = 0x8065E9B0, kAnticAngle = 0x8065E998, kBrake = 0x8065EA28;
    uint32_t held = mem::r32(self + 296);  // steps the brake is held
    bool brake = controls::overrides().brake > 0 && held && held < mem::r32(0x806D9E08);
    if (!crouch && !brake) return;
    PPCContext saved = ctx;
    if (brake) call_guest(ctx, fn_Insert, intents, 1.0, kBrake);
    if (crouch) {
        call_guest(ctx, fn_Insert, intents, 1.0, kAnticMag);
        call_guest(ctx, fn_Insert, intents, crouch > 0 ? 0.0 : 3.14, kAnticAngle);
    }
    ctx = saved;
}

// The end of the board the skater grinds on: 1 nose, 2 tail, 0 neither.
int grind_end() {
    std::string s = g_action_state ? graph_state_path(g_action_state) : "";
    return s.find(".Grinding.Nose") != std::string::npos ? 1 : s.find(".Grinding.Tail") != std::string::npos ? 2 : 0;
}
