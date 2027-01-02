// Emulated Wii Remotes at the HID report level.
//
// The game's WPAD/KPAD/WBC libraries stay recompiled. Below them, the
// Broadcom Bluetooth stack (BTA/BTM/L2CAP/HCI over /dev/usb/oh1) and the
// WUD device manager are replaced: WUD reports "ready", remotes connect by
// invoking WPAD's registered connection callback, output reports handed to
// BTA_HhSendData go to the emulated remote, and its input reports are fed
// back through WPAD's receive callback from WPAD's own 1 ms manager alarm.

#include <cmath>
#include <cstring>
#include <algorithm>
#include <deque>
#include <mutex>
#include <vector>

#include "cpu.h"
#include "input.h"
#include "log.h"
#include "memory.h"
#include "ppc_funcs.h"

namespace input {
static std::mutex g_lock;
static Wiimote g_state[kMaxRemotes];

Wiimote get(int chan) {
    std::lock_guard<std::mutex> l(g_lock);
    return g_state[chan];
}
void set(int chan, const Wiimote& w) {
    std::lock_guard<std::mutex> l(g_lock);
    g_state[chan] = w;
}
}  // namespace input

namespace {

// --- Guest memory layout ----------------------------------------------------
// WUD's control block in the PAL DOL. Only fields read by WPAD are kept up to
// date. The 4 KB stack WUD would use for its init fiber is never used now, so
// it hosts the fake device records and the report scratch buffers.
constexpr uint32_t kWud = 0x806D4F40;
constexpr uint32_t kWudLinkCount = kWud + 0x6E5;
constexpr uint32_t kWudRecvCb = kWud + 0x6EC;
constexpr uint32_t kWudConnCb = kWud + 0x6F0;
constexpr uint32_t kWudStatus = kWud + 0x708;
constexpr uint32_t kWudDevAddrTable = 0x806D5D00;  // [16] -> devinfo + 0x40
constexpr uint32_t kScratch = 0x806D5EA0;          // 0x1000 bytes
constexpr uint32_t kDevInfo = kScratch;            // 4 x 0x80
constexpr uint32_t kRecvBuf = kScratch + 0x200;    // 0x40
constexpr uint32_t kGkiPool = kScratch + 0x400;    // 32 x 0x40
constexpr int kGkiBlocks = 32;
constexpr uint32_t kGkiBlockSize = 0x40;

enum : uint8_t { WUD_STATE_INIT = 2, WUD_STATE_READY = 3 };

// --- GKI buffers ---------------------------------------------------------------
uint32_t g_gki_used = 0;

uint32_t gki_alloc(uint32_t size) {
    if (size > kGkiBlockSize) {
        LOG_WARN("wiimote: GKI_getbuf(%u) too large", size);
        return 0;
    }
    for (int i = 0; i < kGkiBlocks; i++) {
        if (!(g_gki_used & (1u << i))) {
            g_gki_used |= 1u << i;
            uint32_t p = kGkiPool + i * kGkiBlockSize;
            memset(mem::virt(p), 0, kGkiBlockSize);
            return p;
        }
    }
    LOG_WARN("wiimote: GKI pool exhausted");
    return 0;
}

void gki_free(uint32_t p) {
    if (p < kGkiPool || p >= kGkiPool + kGkiBlocks * kGkiBlockSize) return;
    g_gki_used &= ~(1u << ((p - kGkiPool) / kGkiBlockSize));
}

// --- Emulated remote ----------------------------------------------------------
constexpr int kZeroG = 0x200;  // 10-bit accelerometer zero
constexpr int kOneG = 0x268;   // 10-bit reading at +1 g

struct Remote {
    bool connected = false;
    uint8_t handle = 0;
    uint8_t leds = 0;
    bool rumble = false;
    bool ir_on = false, ir_on2 = false;
    bool speaker_on = false, speaker_mute = false;
    bool continuous = false;
    uint8_t mode = 0x30;
    bool reporting = false;
    bool ext_connected = false;
    uint64_t last_report = 0;
    uint8_t eeprom[0x1700] = {};
    uint8_t ext_regs[0x100] = {};
    uint8_t ir_regs[0x100] = {};
    uint8_t spk_regs[0x100] = {};
    std::deque<std::vector<uint8_t>> out;  // pending input reports
};

Remote g_remotes[input::kMaxRemotes];
int g_num_remotes = 1;

uint8_t checksum(const uint8_t* p, int n) {
    unsigned s = 0x55;
    for (int i = 0; i < n; i++) s += p[i];
    return (uint8_t)s;
}

void init_eeprom(Remote& r) {
    memset(r.eeprom, 0, sizeof(r.eeprom));
    // IR camera calibration (two copies at 0x00 and 0x0B): four reference
    // points, 10-bit coordinates packed as for the basic IR format.
    const uint16_t pts[4][2] = {{0x0C0, 0x0A0}, {0x340, 0x0A0}, {0x0C0, 0x260}, {0x340, 0x260}};
    uint8_t ir[11] = {};
    for (int i = 0; i < 2; i++) {
        uint8_t* q = ir + i * 5;
        uint16_t x1 = pts[i * 2][0], y1 = pts[i * 2][1], x2 = pts[i * 2 + 1][0], y2 = pts[i * 2 + 1][1];
        q[0] = x1 & 0xFF;
        q[1] = y1 & 0xFF;
        q[2] = (uint8_t)(((y1 >> 8) << 6) | ((x1 >> 8) << 4) | ((y2 >> 8) << 2) | (x2 >> 8));
        q[3] = x2 & 0xFF;
        q[4] = y2 & 0xFF;
    }
    ir[10] = checksum(ir, 10);
    memcpy(r.eeprom + 0x00, ir, 11);
    memcpy(r.eeprom + 0x0B, ir, 11);
    // Accelerometer calibration (two copies at 0x16 and 0x20): zero-g x,y,z
    // high bits, packed low bits, then +1 g x,y,z, low bits, motor/volume, sum.
    uint8_t acc[10] = {};
    acc[0] = acc[1] = acc[2] = kZeroG >> 2;
    acc[3] = 0;
    acc[4] = acc[5] = acc[6] = kOneG >> 2;
    acc[7] = 0;
    acc[8] = 0x40;  // speaker volume / motor
    acc[9] = checksum(acc, 9);
    memcpy(r.eeprom + 0x16, acc, 10);
    memcpy(r.eeprom + 0x20, acc, 10);
}

void init_extension_regs(Remote& r) {
    memset(r.ext_regs, 0, sizeof(r.ext_regs));
    // Nunchuk calibration at 0x20: accel zero/1g (x,y,z), stick max/min/center.
    uint8_t* c = r.ext_regs + 0x20;
    c[0] = c[1] = c[2] = 0x80;
    c[3] = 0;
    c[4] = c[5] = c[6] = 0xB3;
    c[7] = 0;
    c[8] = 0xE0; c[9] = 0x20; c[10] = 0x80;  // stick x max/min/center
    c[11] = 0xE0; c[12] = 0x20; c[13] = 0x80;  // stick y max/min/center
    c[14] = checksum(c, 14);
    c[15] = (uint8_t)(c[14] + 0x55);
    memcpy(r.ext_regs + 0x30, c, 16);
    // Identifier at 0xFA: nunchuk.
    const uint8_t id[6] = {0x00, 0x00, 0xA4, 0x20, 0x00, 0x00};
    memcpy(r.ext_regs + 0xFA, id, 6);
}

int accel_raw(float g, int zero, int one) {
    int v = (int)lroundf(zero + g * (one - zero));
    return v < 0 ? 0 : v > 1023 ? 1023 : v;
}

void put_buttons(std::vector<uint8_t>& rpt, const input::Wiimote& in) {
    rpt.push_back((uint8_t)(in.buttons >> 8) & 0x9F);
    rpt.push_back((uint8_t)in.buttons & 0x9F);
}

void put_accel(std::vector<uint8_t>& rpt, size_t btn_ofs, const input::Wiimote& in) {
    int x = accel_raw(in.accel[0], kZeroG, kOneG);
    int y = accel_raw(in.accel[1], kZeroG, kOneG);
    int z = accel_raw(in.accel[2], kZeroG, kOneG);
    rpt[btn_ofs] |= (uint8_t)((x & 3) << 5);
    rpt[btn_ofs + 1] |= (uint8_t)(((y >> 1) & 1) << 5 | ((z >> 1) & 1) << 6);
    rpt.push_back((uint8_t)(x >> 2));
    rpt.push_back((uint8_t)(y >> 2));
    rpt.push_back((uint8_t)(z >> 2));
}

// Sensor bar dots as seen by the camera (1024x768) for the pointer position.
int ir_dots(const input::Wiimote& in, int out[2][2]) {
    if (!in.pointer_valid) return 0;
    // Camera-space dot position for a screen pointer position, calibrated
    // against KPAD's pointing output (with the default sensor bar setting).
    float cx = 512.0f - in.pointer[0] * 255.0f;
    float cy = 384.0f + (in.pointer[1] - 0.63f) * 218.0f;
    const float half = 110.0f;
    out[0][0] = (int)(cx - half); out[0][1] = (int)cy;
    out[1][0] = (int)(cx + half); out[1][1] = (int)cy;
    int n = 0;
    for (int i = 0; i < 2; i++) {
        if (out[i][0] >= 0 && out[i][0] < 1024 && out[i][1] >= 0 && out[i][1] < 768) {
            out[n][0] = out[i][0];
            out[n][1] = out[i][1];
            n++;
        }
    }
    return n;
}

void put_ir_basic(std::vector<uint8_t>& rpt, const input::Wiimote& in) {
    int d[2][2];
    int n = ir_dots(in, d);
    for (int pair = 0; pair < 2; pair++) {
        int i0 = pair * 2, i1 = pair * 2 + 1;
        bool v0 = i0 < n, v1 = i1 < n;
        uint16_t x1 = v0 ? d[i0][0] : 0x3FF, y1 = v0 ? d[i0][1] : 0x3FF;
        uint16_t x2 = v1 ? d[i1][0] : 0x3FF, y2 = v1 ? d[i1][1] : 0x3FF;
        rpt.push_back(x1 & 0xFF);
        rpt.push_back(y1 & 0xFF);
        rpt.push_back((uint8_t)(((y1 >> 8) << 6) | ((x1 >> 8) << 4) | ((y2 >> 8) << 2) | (x2 >> 8)));
        rpt.push_back(x2 & 0xFF);
        rpt.push_back(y2 & 0xFF);
    }
}

void put_ir_extended(std::vector<uint8_t>& rpt, const input::Wiimote& in) {
    int d[2][2];
    int n = ir_dots(in, d);
    for (int i = 0; i < 4; i++) {
        if (i < n) {
            int x = d[i][0], y = d[i][1];
            rpt.push_back(x & 0xFF);
            rpt.push_back(y & 0xFF);
            rpt.push_back((uint8_t)(((y >> 8) << 6) | ((x >> 8) << 4) | 3));
        } else {
            rpt.push_back(0xFF);
            rpt.push_back(0xFF);
            rpt.push_back(0xFF);
        }
    }
}

void put_ext(std::vector<uint8_t>& rpt, int len, const Remote& r, const input::Wiimote& in) {
    uint8_t e[21];
    memset(e, 0, sizeof(e));
    if (r.ext_connected) {
        // The game reads the stick through KPAD, which applies its own radial
        // clamp to the raw offset from center: under 15 reads as 0, 71 and
        // over as full deflection (kp_fs_fstick_min/max). The host stick has
        // already been through the configured deadzone, so the offset is
        // encoded as the inverse of that clamp: the game gets exactly the
        // host magnitude, with no second deadzone and no early saturation.
        constexpr float kClampMin = 15.0f, kClampMax = 71.0f;
        float sx = in.stick[0], sy = in.stick[1];
        float m = std::min(1.0f, std::sqrt(sx * sx + sy * sy));
        float rx = 0, ry = 0;
        if (m > 0.001f) {
            float r = kClampMin + 0.5f + m * (kClampMax - kClampMin);
            rx = sx / std::max(m, std::sqrt(sx * sx + sy * sy)) * r;
            ry = sy / std::max(m, std::sqrt(sx * sx + sy * sy)) * r;
        }
        auto stick = [](float off) {
            int s = 0x80 + (int)lroundf(off);
            return (uint8_t)(s < 0 ? 0 : s > 255 ? 255 : s);
        };
        e[0] = stick(rx);
        e[1] = stick(ry);
        int ax = accel_raw(in.nc_accel[0], 0x200, 0x2CC);
        int ay = accel_raw(in.nc_accel[1], 0x200, 0x2CC);
        int az = accel_raw(in.nc_accel[2], 0x200, 0x2CC);
        e[2] = (uint8_t)(ax >> 2);
        e[3] = (uint8_t)(ay >> 2);
        e[4] = (uint8_t)(az >> 2);
        // Buttons are active low; bits 2-7 carry accelerometer low bits.
        e[5] = (uint8_t)(((az & 3) << 6) | ((ay & 3) << 4) | ((ax & 3) << 2) |
                         (in.nc_buttons & input::NC_C ? 0 : 2) | (in.nc_buttons & input::NC_Z ? 0 : 1));
    }
    rpt.insert(rpt.end(), e, e + len);
}

void queue(Remote& r, std::vector<uint8_t> rpt) { r.out.push_back(std::move(rpt)); }

// `unsolicited`: sent because the extension changed. Only then does the real
// remote stop data reporting until the host sets the reporting mode again; a
// status the host asked for (0x15) leaves reporting running.
void send_status(Remote& r, bool unsolicited) {
    input::Wiimote in = input::get(&r - g_remotes);
    std::vector<uint8_t> rpt{0x20};
    put_buttons(rpt, in);
    uint8_t flags = (uint8_t)(r.leds << 4);
    if (r.ext_connected) flags |= 0x02;
    if (r.speaker_on) flags |= 0x04;
    if (r.ir_on) flags |= 0x08;
    rpt.push_back(flags);
    rpt.push_back(0);
    rpt.push_back(0);
    rpt.push_back(0xC0);  // battery level
    queue(r, std::move(rpt));
    if (unsolicited) r.reporting = false;
}

void send_ack(Remote& r, uint8_t report, uint8_t err) {
    input::Wiimote in = input::get(&r - g_remotes);
    std::vector<uint8_t> rpt{0x22};
    put_buttons(rpt, in);
    rpt.push_back(report);
    rpt.push_back(err);
    queue(r, std::move(rpt));
}

uint8_t* reg_space(Remote& r, uint8_t which, uint32_t& size) {
    size = 0x100;
    switch (which) {
    case 0xA2: return r.spk_regs;
    case 0xA4: return r.ext_connected ? r.ext_regs : nullptr;
    case 0xB0: return r.ir_regs;
    default: return nullptr;
    }
}

void read_memory(Remote& r, const uint8_t* p) {
    input::Wiimote in = input::get(&r - g_remotes);
    bool reg = p[0] & 0x04;
    uint32_t addr = (uint32_t)p[1] << 16 | p[2] << 8 | p[3];
    uint32_t size = (uint32_t)p[4] << 8 | p[5];
    const uint8_t* src = nullptr;
    uint32_t lim = 0, ofs = addr;
    uint8_t err = 0;
    if (!reg) {
        src = r.eeprom;
        lim = sizeof(r.eeprom);
        if (addr + size > lim) err = 8;
    } else {
        src = reg_space(r, (uint8_t)(addr >> 16), lim);
        ofs = addr & 0xFF;
        if (!src) err = 7;
    }
    LOG_DBG("wiimote: read %s %06X size %X%s", reg ? "reg" : "eeprom", addr, size, err ? " (error)" : "");
    if (err) {
        std::vector<uint8_t> rpt{0x21};
        put_buttons(rpt, in);
        rpt.push_back(0xF0 | err);
        rpt.push_back((uint8_t)(addr >> 8));
        rpt.push_back((uint8_t)addr);
        rpt.insert(rpt.end(), 16, 0);
        queue(r, std::move(rpt));
        return;
    }
    while (size) {
        uint32_t n = size > 16 ? 16 : size;
        std::vector<uint8_t> rpt{0x21};
        put_buttons(rpt, in);
        rpt.push_back((uint8_t)((n - 1) << 4));
        rpt.push_back((uint8_t)(addr >> 8));
        rpt.push_back((uint8_t)addr);
        for (uint32_t i = 0; i < 16; i++) {
            uint32_t o = ofs + i;
            rpt.push_back(i < n && o < lim ? src[o] : 0);
        }
        queue(r, std::move(rpt));
        addr += n;
        ofs += n;
        size -= n;
    }
}

void write_memory(Remote& r, const uint8_t* p) {
    bool reg = p[0] & 0x04;
    uint32_t addr = (uint32_t)p[1] << 16 | p[2] << 8 | p[3];
    uint32_t size = p[4];
    const uint8_t* data = p + 5;
    uint8_t err = 0;
    if (size > 16) size = 16;
    if (!reg) {
        if (addr + size > sizeof(r.eeprom)) err = 8;
        else memcpy(r.eeprom + addr, data, size);
    } else {
        uint32_t lim;
        uint8_t* dst = reg_space(r, (uint8_t)(addr >> 16), lim);
        if (!dst) err = 7;
        else
            for (uint32_t i = 0; i < size; i++)
                if ((addr & 0xFF) + i < lim) dst[(addr & 0xFF) + i] = data[i];
    }
    LOG_DBG("wiimote: write %s %06X size %X", reg ? "reg" : "eeprom", addr, size);
    send_ack(r, 0x16, err);
}

void handle_output(Remote& r, const uint8_t* p, uint32_t len) {
    if (len < 1) return;
    uint8_t id = p[0];
    const uint8_t* d = p + 1;
    if (len >= 2) r.rumble = d[0] & 1;
    bool ack = len >= 2 && (d[0] & 2);
    LOG_TRACE("wiimote: out %02X len %u", id, len);
    switch (id) {
    case 0x10: return;
    case 0x11: r.leds = d[0] >> 4; break;
    case 0x12:
        r.continuous = d[0] & 4;
        r.mode = d[1];
        r.reporting = true;
        r.last_report = 0;
        LOG_INFO("wiimote %d: data reporting mode %02X%s", (int)(&r - g_remotes), r.mode,
                 r.continuous ? " (continuous)" : "");
        break;
    case 0x13: r.ir_on = d[0] & 4; break;
    case 0x1A: r.ir_on2 = d[0] & 4; break;
    case 0x14: r.speaker_on = d[0] & 4; break;
    case 0x19: r.speaker_mute = d[0] & 4; break;
    case 0x15: send_status(r, false); return;
    case 0x16: write_memory(r, d); return;
    case 0x17: read_memory(r, d); return;
    case 0x18: return;  // speaker data
    default: LOG_WARN("wiimote: unhandled output report %02X", id); break;
    }
    if (ack) send_ack(r, id, 0);
}

std::vector<uint8_t> data_report(Remote& r, const input::Wiimote& in) {
    std::vector<uint8_t> rpt{r.mode};
    switch (r.mode) {
    case 0x30: put_buttons(rpt, in); break;
    case 0x31: put_buttons(rpt, in); put_accel(rpt, 1, in); break;
    case 0x32: put_buttons(rpt, in); put_ext(rpt, 8, r, in); break;
    case 0x33: put_buttons(rpt, in); put_accel(rpt, 1, in); put_ir_extended(rpt, in); break;
    case 0x34: put_buttons(rpt, in); put_ext(rpt, 19, r, in); break;
    case 0x35: put_buttons(rpt, in); put_accel(rpt, 1, in); put_ext(rpt, 16, r, in); break;
    case 0x36: put_buttons(rpt, in); put_ir_basic(rpt, in); put_ext(rpt, 9, r, in); break;
    case 0x37: put_buttons(rpt, in); put_accel(rpt, 1, in); put_ir_basic(rpt, in); put_ext(rpt, 6, r, in); break;
    case 0x3D: put_ext(rpt, 21, r, in); break;
    default:
        // Interleaved full-IR modes are not emulated; fall back to buttons+accel.
        rpt[0] = 0x31;
        put_buttons(rpt, in);
        put_accel(rpt, 1, in);
        break;
    }
    return rpt;
}

uint32_t devinfo_addr(int chan) { return kDevInfo + chan * 0x80; }

void setup_devinfo(int chan) {
    uint32_t di = devinfo_addr(chan);
    memset(mem::virt(di), 0, 0x80);
    const char name[] = "Nintendo RVL-CNT-01";
    memcpy(mem::virt(di), name, sizeof(name));
    // Bluetooth device address, unique per remote.
    const uint8_t bd[6] = {0x00, 0x17, 0xAB, 0x5A, 0x6E, (uint8_t)(0x10 + chan)};
    memcpy(mem::virt(di + 0x40), bd, 6);
    mem::w8(di + 0x56, (uint8_t)chan);  // HID handle
    mem::w8(di + 0x59, 8);               // connected
    mem::w32(kWudDevAddrTable + chan * 4, di + 0x40);
}

// Runs a guest callback without disturbing the caller's argument registers.
void guest_call(PPCContext& ctx, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2) {
    uint32_t save[11];
    memcpy(save, &ctx.r[3], sizeof(save));
    uint32_t lr = ctx.lr;
    ctx.r[3] = a0;
    ctx.r[4] = a1;
    ctx.r[5] = a2;
    cpu::call(ctx, fn);
    memcpy(&ctx.r[3], save, sizeof(save));
    ctx.lr = lr;
}

void pump(PPCContext& ctx) {
    if (mem::r8(kWudStatus) != WUD_STATE_READY) return;
    uint32_t conn_cb = mem::r32(kWudConnCb), recv_cb = mem::r32(kWudRecvCb);
    for (int c = 0; c < g_num_remotes; c++) {
        Remote& r = g_remotes[c];
        if (!r.connected) {
            if (!conn_cb || !recv_cb) continue;
            setup_devinfo(c);
            init_eeprom(r);
            init_extension_regs(r);
            r.connected = true;
            r.handle = (uint8_t)c;
            mem::w8(kWudLinkCount, (uint8_t)(mem::r8(kWudLinkCount) + 1));
            LOG_INFO("wiimote %d: connected", c);
            guest_call(ctx, conn_cb, devinfo_addr(c), 1, 0);
            continue;
        }
        input::Wiimote in = input::get(c);
        if (in.nunchuk != r.ext_connected) {
            r.ext_connected = in.nunchuk;
            LOG_INFO("wiimote %d: nunchuk %s", c, in.nunchuk ? "attached" : "detached");
            send_status(r, true);
        }
        if (r.out.empty() && r.reporting) {
            uint64_t now = cpu::timebase();
            if (now - r.last_report >= cpu::kTimebaseHz / 200) {
                r.last_report = now;
                r.out.push_back(data_report(r, in));
            }
        }
        // One report per manager tick keeps WPAD's per-command flow intact.
        if (!r.out.empty() && recv_cb) {
            std::vector<uint8_t> rpt = std::move(r.out.front());
            r.out.pop_front();
            memcpy(mem::virt(kRecvBuf), rpt.data(), rpt.size());
            guest_call(ctx, recv_cb, r.handle, kRecvBuf, (uint32_t)rpt.size());
        }
    }
}

}  // namespace

// --- HLE entry points (config/hle.txt) ---------------------------------------

PPC_FUNC(hle_WUDInit) {
    (void)base;
    // Like the original, a second call (WPADInit runs again from the game's
    // input manager) is a no-op and returns FALSE.
    if (mem::r32(ctx.r[13] - 6712)) {
        ctx.r[3] = 0;
        return;
    }
    mem::w32(ctx.r[13] - 6712, 1);  // WUD initialized flag
    mem::w8(kWudStatus, WUD_STATE_INIT);
    for (int i = 0; i < 16; i++) mem::w32(kWudDevAddrTable + i * 4, 0);
    ctx.r[3] = 1;
}

PPC_FUNC(hle_WUDGetStatus) {
    (void)base;
    // WPAD registers its HID callbacks while WUD is initializing, then waits
    // for the ready state.
    if (mem::r8(kWudStatus) == WUD_STATE_INIT && mem::r32(kWudConnCb) && mem::r32(kWudRecvCb))
        mem::w8(kWudStatus, WUD_STATE_READY);
    ctx.r[3] = (uint32_t)(int32_t)(int8_t)mem::r8(kWudStatus);
}

PPC_FUNC(hle_WUDShutdown) {
    (void)base;
    mem::w8(kWudStatus, 0);
    ctx.r[3] = 1;
}

PPC_FUNC(hle__WUDGetDevName) {
    (void)base;
    uint32_t h = ctx.r[3];
    ctx.r[3] = (h < (uint32_t)g_num_remotes && g_remotes[h].connected) ? devinfo_addr(h) : 0;
}

PPC_FUNC(hle_GKI_getbuf) {
    (void)base;
    ctx.r[3] = gki_alloc(ctx.r[3] & 0xFFFF);
}

PPC_FUNC(hle_GKI_freebuf) {
    (void)base;
    gki_free(ctx.r[3]);
}

PPC_FUNC(hle_BTA_HhSendData) {
    (void)base;
    uint32_t handle = ctx.r[3] & 0xFF, buf = ctx.r[4];
    if (buf) {
        uint16_t len = mem::r16(buf + 2), ofs = mem::r16(buf + 4);
        if (handle < (uint32_t)g_num_remotes && g_remotes[handle].connected && len <= 0x30)
            handle_output(g_remotes[handle], mem::virt(buf + 8 + ofs), len);
        gki_free(buf);
    }
}

PPC_FUNC(hle_WPADiManageHandler) {
    pump(ctx);
    orig_WPADiManageHandler(ctx, base);
}

namespace wiimote {
bool rumble(int chan) { return chan >= 0 && chan < input::kMaxRemotes && g_remotes[chan].connected && g_remotes[chan].rumble; }
void set_count(int n) { g_num_remotes = n < 0 ? 0 : n > input::kMaxRemotes ? input::kMaxRemotes : n; }
}  // namespace wiimote
