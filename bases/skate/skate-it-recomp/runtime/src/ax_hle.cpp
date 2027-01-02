// Native replacement for the AX DSP microcode.
//
// The AX library (and everything above it) runs as recompiled guest code.
// Each 3 ms audio frame AX mails a command list to the DSP; here the DSP
// library entry points are HLE'd, the command list is interpreted natively
// and the voices' parameter blocks (PBs) are mixed into the AI output buffer.
// PB state that the real microcode writes back (current address, ADPCM
// history, SRC position, envelope and mixer volumes, stop on end) is written
// back the same way so streaming and voice management in the game work.

#include <algorithm>
#include <cstring>

#include "cpu.h"
#include "log.h"
#include "memory.h"
#include "ppc_funcs.h"

namespace ax {
uint64_t g_frames = 0, g_voices = 0, g_assert_count = 0, g_aux_repeats = 0, g_out_repeats = 0;
}

namespace {

constexpr int kFrame = 96;  // samples per AX frame (3 ms at 32 kHz)

// PB layout (Wii AX), byte offsets.
namespace pbo {
constexpr uint32_t next = 0x00, src_type = 0x08, coef_sel = 0x0A, running = 0x10, is_stream = 0x12;
constexpr uint32_t mixer = 0x14;  // 12 x {vol, ramp}
constexpr uint32_t ve_vol = 0x6A, ve_delta = 0x6C;
constexpr uint32_t looping = 0x6E, format = 0x70, loop_addr = 0x72, end_addr = 0x76, cur_addr = 0x7A;
constexpr uint32_t coefs = 0x7E, gain = 0x9E, pred_scale = 0xA0, yn1 = 0xA2, yn2 = 0xA4;
constexpr uint32_t src_ratio = 0xA6, src_frac = 0xAA, src_last = 0xAC;
constexpr uint32_t loop_ps = 0xB4, loop_yn1 = 0xB6, loop_yn2 = 0xB8;
constexpr uint32_t lpf_on = 0xBA, lpf_yn1 = 0xBC, lpf_b0 = 0xBE, lpf_a1 = 0xC0;
}  // namespace pbo

// Mixer slot order in the PB.
enum { M_L, M_R, M_AL, M_AR, M_BL, M_BR, M_CL, M_CR, M_S, M_AS, M_BS, M_CS, M_COUNT };

inline uint16_t r16(uint32_t pa) { uint16_t v; memcpy(&v, mem::phys(pa), 2); return bswap16(v); }
inline uint32_t r32(uint32_t pa) { return (uint32_t)r16(pa) << 16 | r16(pa + 2); }
inline void w16(uint32_t pa, uint16_t v) { v = bswap16(v); memcpy(mem::phys(pa), &v, 2); }
inline void w32(uint32_t pa, uint32_t v) { w16(pa, (uint16_t)(v >> 16)); w16(pa + 2, (uint16_t)v); }
inline int16_t clamp16(int32_t v) { return (int16_t)std::clamp(v, -32768, 32767); }

struct Buses {
    // main L/R/S, aux A/B/C L/R/S
    int32_t ch[12][kFrame];
};
// Bus index for each mixer slot.
constexpr int kSlotBus[M_COUNT] = {0, 1, 3, 4, 6, 7, 9, 10, 2, 5, 8, 11};

struct Voice {
    uint32_t pb;
    uint16_t format, looping, stream;
    uint32_t loop, end, cur;
    int16_t coef[16];
    uint16_t ps;
    int16_t yn1, yn2;
    bool stopped = false;

    void load(uint32_t p) {
        pb = p;
        looping = r16(p + pbo::looping);
        format = r16(p + pbo::format);
        stream = r16(p + pbo::is_stream);
        loop = r32(p + pbo::loop_addr);
        end = r32(p + pbo::end_addr);
        cur = r32(p + pbo::cur_addr);
        for (int i = 0; i < 16; i++) coef[i] = (int16_t)r16(p + pbo::coefs + i * 2);
        ps = r16(p + pbo::pred_scale);
        yn1 = (int16_t)r16(p + pbo::yn1);
        yn2 = (int16_t)r16(p + pbo::yn2);
    }

    void store() {
        w32(pb + pbo::cur_addr, cur);
        w16(pb + pbo::pred_scale, ps);
        w16(pb + pbo::yn1, (uint16_t)yn1);
        w16(pb + pbo::yn2, (uint16_t)yn2);
        if (stopped) w16(pb + pbo::running, 0);
    }

    void at_end() {
        if (looping) {
            cur = loop;
            if (format == 0) {
                ps = r16(pb + pbo::loop_ps);
                if (!stream) {
                    yn1 = (int16_t)r16(pb + pbo::loop_yn1);
                    yn2 = (int16_t)r16(pb + pbo::loop_yn2);
                }
            }
        } else {
            stopped = true;
        }
    }

    int16_t next() {
        if (stopped) return 0;
        int16_t s;
        switch (format) {
        case 0x00: {  // 4-bit ADPCM, nibble addresses
            if ((cur & 15) == 0) {
                ps = *mem::phys(cur >> 1);
                cur += 2;
            }
            uint8_t b = *mem::phys(cur >> 1);
            int nib = (cur & 1) ? (b & 15) : (b >> 4);
            if (nib >= 8) nib -= 16;
            int idx = (ps >> 4) & 7;
            int32_t v = (nib << (ps & 15)) << 11;
            v += coef[idx * 2] * yn1 + coef[idx * 2 + 1] * yn2;
            v = (v + 1024) >> 11;
            s = clamp16(v);
            yn2 = yn1;
            yn1 = s;
            break;
        }
        case 0x0A: s = (int16_t)r16(cur * 2); break;          // PCM16, word addresses
        case 0x19: s = (int16_t)(*mem::phys(cur) << 8); break;  // PCM8, byte addresses
        default:
            LOG_WARN("ax: voice %08X has unknown sample format %04X", pb, format);
            stopped = true;
            return 0;
        }
        if (cur == end) at_end();
        else cur++;
        return s;
    }
};

int32_t interp_cubic(const int16_t h[4], uint32_t frac) {
    float t = frac / 65536.0f;
    float p0 = h[0], p1 = h[1], p2 = h[2], p3 = h[3];
    float v = p1 + 0.5f * t * (p2 - p0 + t * (2 * p0 - 5 * p1 + 4 * p2 - p3 + t * (3 * (p1 - p2) + p3 - p0)));
    return (int32_t)v;
}

void process_voice(uint32_t pb, Buses& bus) {
    if (r16(pb + pbo::running) == 0) return;
    Voice v;
    v.load(pb);

    int16_t samples[kFrame];
    // Sample rate conversion into kFrame output samples.
    uint32_t ratio = r32(pb + pbo::src_ratio);
    uint32_t frac = r16(pb + pbo::src_frac);
    int16_t h[4];
    for (int i = 0; i < 4; i++) h[i] = (int16_t)r16(pb + pbo::src_last + i * 2);
    uint16_t type = r16(pb + pbo::src_type);
    for (int i = 0; i < kFrame; i++) {
        uint32_t pos = frac + ratio;
        uint32_t adv = pos >> 16;
        frac = pos & 0xFFFF;
        if (adv > 64) {  // absurd ratio: skip ahead without decoding history
            for (uint32_t k = 0; k < adv - 4; k++) v.next();
            adv = 4;
        }
        for (uint32_t k = 0; k < adv; k++) {
            h[0] = h[1]; h[1] = h[2]; h[2] = h[3];
            h[3] = v.next();
        }
        int32_t s;
        if (type == 1) s = h[2] + (int32_t)(((int64_t)(h[3] - h[2]) * frac) >> 16);
        else if (type == 2) s = h[3];
        else s = interp_cubic(h, frac);
        samples[i] = clamp16(s);
    }
    w16(pb + pbo::src_frac, (uint16_t)frac);
    for (int i = 0; i < 4; i++) w16(pb + pbo::src_last + i * 2, (uint16_t)h[i]);

    // One-pole low-pass.
    if (r16(pb + pbo::lpf_on)) {
        int32_t y = (int16_t)r16(pb + pbo::lpf_yn1);
        int32_t b0 = r16(pb + pbo::lpf_b0), a1 = r16(pb + pbo::lpf_a1);
        for (int i = 0; i < kFrame; i++) {
            y = clamp16((b0 * samples[i] + a1 * y) >> 15);
            samples[i] = (int16_t)y;
        }
        w16(pb + pbo::lpf_yn1, (uint16_t)y);
    }

    // Volume envelope.
    int32_t ve = r16(pb + pbo::ve_vol);
    int32_t ved = (int16_t)r16(pb + pbo::ve_delta);
    for (int i = 0; i < kFrame; i++) {
        samples[i] = (int16_t)((samples[i] * ve) >> 15);
        ve = std::clamp(ve + ved, 0, 0xFFFF);
    }
    w16(pb + pbo::ve_vol, (uint16_t)ve);

    // Mixer sends with per-sample ramps.
    for (int m = 0; m < M_COUNT; m++) {
        uint32_t o = pb + pbo::mixer + m * 4;
        int32_t vol = r16(o);
        int32_t ramp = (int16_t)r16(o + 2);
        if (vol == 0 && ramp == 0) continue;
        int32_t* dst = bus.ch[kSlotBus[m]];
        for (int i = 0; i < kFrame; i++) {
            dst[i] += (samples[i] * vol) >> 15;
            vol = std::clamp(vol + ramp, 0, 0xFFFF);
        }
        w16(o, (uint16_t)vol);
    }

    v.store();
}

struct AuxCmd {
    bool present = false;
    bool dpl2 = false;
    uint16_t volume = 0;
    uint32_t in = 0, out[4] = {};
};

void write_aux_input(const AuxCmd& a, const Buses& bus, int first_bus) {
    for (int c = 0; c < 3; c++) {
        uint32_t dst = a.in + c * kFrame * 4;
        for (int i = 0; i < kFrame; i++) w32(dst + i * 4, (uint32_t)bus.ch[first_bus + c][i]);
    }
}

// Diagnostics: counts loud 3 ms frames identical to one of the previous two
// (audible as a buzz). Stage 0 = aux return (game's software mixer), 1 = AX output.
struct RepeatDetector {
    uint64_t prev[2] = {};
    void feed(const uint8_t* p, size_t n, uint64_t& counter) {
        uint64_t h = 1469598103934665603ull;
        int lo = 0x7FFFFFFF, hi = -0x7FFFFFFF;
        for (size_t i = 0; i < n; i += 4) {
            int32_t v = (int32_t)((uint32_t)p[i] << 24 | (uint32_t)p[i + 1] << 16 | (uint32_t)p[i + 2] << 8 | p[i + 3]);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
        if (hi - lo > 800 && (h == prev[0] || h == prev[1])) counter++;
        prev[1] = prev[0];
        prev[0] = h;
    }
};
RepeatDetector g_rep_aux, g_rep_out;

void add_aux_return(const AuxCmd& a, Buses& bus) {
    if (a.out[0] && mem::valid_phys(a.out[0] & 0x1FFFFFFF, kFrame * 4))
        g_rep_aux.feed(mem::phys(a.out[0] & 0x1FFFFFFF), kFrame * 4, ax::g_aux_repeats);
    // Aux returns go back into main L/R/S.
    for (int c = 0; c < 3; c++) {
        uint32_t src = a.dpl2 ? a.out[c] : a.out[0] + c * kFrame * 4;
        if (!src) continue;
        for (int i = 0; i < kFrame; i++) {
            int32_t s = (int32_t)r32(src + i * 4);
            bus.ch[c][i] += (int32_t)(((int64_t)s * a.volume) >> 15);
        }
    }
}

void run_command_list(uint32_t list) {
    Buses bus;
    memset(&bus, 0, sizeof(bus));
    AuxCmd aux[3];
    uint32_t pbs = 0, out = 0;
    uint16_t master = 0x8000;
    uint32_t p = list;
    for (int guard = 0; guard < 64; guard++) {
        uint16_t cmd = r16(p);
        p += 2;
        auto arg16 = [&] { uint16_t v = r16(p); p += 2; return v; };
        auto arg32 = [&] { uint32_t v = r32(p); p += 4; return v; };
        switch (cmd) {
        case 0x00: arg32(); break;                 // studio parameters
        case 0x01: case 0x02: case 0x03: arg32(); break;  // main mix upload buffer
        case 0x04: pbs = arg32(); break;
        case 0x05: case 0x06: case 0x07: {
            AuxCmd& a = aux[cmd - 5];
            a.present = true;
            a.volume = arg16();
            a.in = arg32();
            a.out[0] = arg32();
            break;
        }
        case 0x08: case 0x09: {
            AuxCmd& a = aux[cmd - 8];
            a.present = true;
            a.dpl2 = true;
            a.volume = arg16();
            a.in = arg32();
            arg32();  // DPL2 input (rear channels)
            for (int i = 0; i < 4; i++) a.out[i] = arg32();
            break;
        }
        case 0x0A: arg16(); arg16(); arg32(); break;  // compressor table
        case 0x0B: case 0x0C:
            master = arg16();
            arg32();
            out = arg32();
            break;
        case 0x0D: for (int i = 0; i < 4; i++) arg32(); break;  // remote speakers
        case 0x0E: goto done;
        default:
            LOG_WARN("ax: unknown command %04X in list %08X", cmd, list);
            goto done;
        }
    }
done:
    int n = 0, active = 0;
    for (uint32_t pb = pbs; pb && n < 256; pb = r32(pb + pbo::next), n++) {
        if (r16(pb + pbo::running)) active++;
        process_voice(pb, bus);
    }
    ax::g_frames++;
    ax::g_voices = active;
    if (ax::g_frames % 1000 == 1)
        LOG_DBG("ax: list %08X pbs %08X n=%d active=%d aux %d%d%d in %08X/%08X/%08X out %08X/%08X/%08X vol %04X/%04X/%04X master %04X",
                list, pbs, n, active, aux[0].present, aux[1].present, aux[2].present, aux[0].in, aux[1].in, aux[2].in,
                aux[0].out[0], aux[1].out[0], aux[2].out[0], aux[0].volume, aux[1].volume, aux[2].volume, master);

    for (int i = 0; i < 3; i++) {
        if (!aux[i].present) continue;
        write_aux_input(aux[i], bus, 3 + i * 3);
        add_aux_return(aux[i], bus);
    }

    if (out) {
        // AI buffer: big-endian 16-bit, right then left.
        for (int i = 0; i < kFrame; i++) {
            int32_t s = bus.ch[2][i] / 2;  // fold surround into both sides
            int32_t l = (int32_t)(((int64_t)(bus.ch[0][i] + s) * master) >> 15);
            int32_t r = (int32_t)(((int64_t)(bus.ch[1][i] + s) * master) >> 15);
            w16(out + i * 4, (uint16_t)clamp16(r));
            w16(out + i * 4 + 2, (uint16_t)clamp16(l));
        }
        if (mem::valid_phys(out & 0x1FFFFFFF, kFrame * 4))
            g_rep_out.feed(mem::phys(out & 0x1FFFFFFF), kFrame * 4, ax::g_out_repeats);
    }
}

uint32_t g_task = 0;
bool g_expect_list = false;

void guest_call1(PPCContext& ctx, uint32_t fn, uint32_t a0) {
    if (!fn) return;
    uint32_t save[11];
    memcpy(save, &ctx.r[3], sizeof(save));
    uint32_t lr = ctx.lr;
    ctx.r[3] = a0;
    cpu::call(ctx, fn);
    memcpy(&ctx.r[3], save, sizeof(save));
    ctx.lr = lr;
}

}  // namespace

// DSPTaskInfo: init_cb +40, res_cb +44, done_cb +48, req_cb +52.
PPC_FUNC(hle_DSPAddTask) {
    (void)base;
    uint32_t task = ctx.r[3];
    g_task = task;
    mem::w32(task + 0, 0);
    mem::w32(task + 8, 1);
    LOG_INFO("ax: DSP task %08X started (native AX mixer)", task);
    guest_call1(ctx, mem::r32(task + 40), task);
    ctx.r[3] = task;
}

// AX calls this from its AI interrupt when the previous DSP frame has not
// reported completion; on hardware the DSP then yields to the task and runs
// its resume callback, which builds the missing frame (__AXDSPResumeCallback,
// state 2). Doing nothing here makes AX replay an old output buffer.
PPC_FUNC(hle_DSPAssertTask) {
    (void)base;
    uint32_t task = ctx.r[3];
    ax::g_assert_count++;
    LOG_DBG("ax: DSPAssertTask %08X (frame late)", task);
    if (task) guest_call1(ctx, mem::r32(task + 44), task);
    ctx.r[3] = task;
}

PPC_FUNC(hle_DSPSendMailToDSP) {
    (void)base;
    uint32_t mail = ctx.r[3];
    if ((mail >> 16) == 0xBABE) {
        g_expect_list = true;
        return;
    }
    if (g_expect_list) {
        g_expect_list = false;
        run_command_list(mail);
        // Frame complete: the microcode yields back to the CPU.
        if (g_task) guest_call1(ctx, mem::r32(g_task + 44), g_task);
        return;
    }
    LOG_DBG("ax: mail %08X", mail);
}
