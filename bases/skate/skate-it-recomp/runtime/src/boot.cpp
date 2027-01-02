// Loads main.dol and sets up the low-memory boot state normally produced by
// the apploader / IOS.
#include "boot.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#include "hw/ipc.h"
#include "log.h"
#include "memory.h"

namespace boot {

static std::vector<uint8_t> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), {});
}
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

bool load(const std::string& disc_root, Info& info) {
    auto dol = slurp(disc_root + "/sys/main.dol");
    auto bootbin = slurp(disc_root + "/sys/boot.bin");
    auto bi2 = slurp(disc_root + "/sys/bi2.bin");
    auto fst = slurp(disc_root + "/sys/fst.bin");
    auto tmd = slurp(disc_root + "/tmd.bin");
    if (dol.size() < 0x100 || bootbin.size() < 0x440 || fst.empty()) {
        LOG_ERR("boot: missing files under %s/sys", disc_root.c_str());
        return false;
    }

    // DOL sections.
    for (int i = 0; i < 18; i++) {
        uint32_t ofs = be32(&dol[i * 4]), addr = be32(&dol[0x48 + i * 4]), size = be32(&dol[0x90 + i * 4]);
        if (!size) continue;
        if (ofs + size > dol.size()) { LOG_ERR("boot: DOL section %d out of range", i); return false; }
        memcpy(mem::virt(addr), &dol[ofs], size);
    }
    uint32_t bss = be32(&dol[0xD8]), bss_size = be32(&dol[0xDC]);
    // BSS overlaps .sdata etc. in DOLs; __init_data clears the right ranges.
    (void)bss; (void)bss_size;
    info.entry = be32(&dol[0xE0]);

    // Low memory globals.
    memcpy(mem::virt(0x80000000), bootbin.data(), 0x20);
    mem::w32(0x80000018, 0x5D1C9EA3);  // Wii disc magic
    mem::w32(0x8000001C, 0);
    mem::w32(0x80000020, 0x0D15EA5E);  // boot magic
    mem::w32(0x80000024, 1);
    mem::w32(0x80000028, mem::kMem1Size);
    mem::w32(0x8000002C, 0x00000023);  // console type: retail Wii

    uint32_t fst_size = (uint32_t)fst.size();
    uint32_t bi2_addr = 0x817FE000;
    uint32_t fst_addr = (bi2_addr - fst_size) & ~0x1Fu;
    memcpy(mem::virt(fst_addr), fst.data(), fst_size);
    if (bi2.size() >= 0x2000) memcpy(mem::virt(bi2_addr), bi2.data(), 0x2000);

    mem::w32(0x80000030, 0);           // arena lo (use linker default)
    mem::w32(0x80000034, fst_addr);    // arena hi
    mem::w32(0x80000038, fst_addr);    // FST
    mem::w32(0x8000003C, fst_size);
    mem::w32(0x800000CC, 1);           // VI: PAL
    mem::w32(0x800000EC, 0x81800000);  // debugger monitor
    mem::w32(0x800000F0, mem::kMem1Size);
    mem::w32(0x800000F4, bi2_addr);
    mem::w32(0x800000F8, 243000000);   // bus clock
    mem::w32(0x800000FC, 729000000);   // CPU clock

    // Wii globals (as set up by IOS / the system menu).
    uint32_t ios = 33;
    if (tmd.size() >= 0x18C) ios = be32(&tmd[0x188]);
    info.ios = ios;
    mem::w32(0x80003100, mem::kMem1Size);
    mem::w32(0x80003104, mem::kMem1Size);
    mem::w32(0x80003108, mem::kMem1Size);
    mem::w32(0x8000310C, 0);
    mem::w32(0x80003110, 0);
    mem::w32(0x80003114, 0);
    mem::w32(0x80003118, mem::kMem2Size);
    mem::w32(0x8000311C, mem::kMem2Size);
    mem::w32(0x80003120, 0x93400000);
    mem::w32(0x80003124, 0x90000800);  // MEM2 arena lo
    mem::w32(0x80003128, 0x933E0000);  // MEM2 arena hi
    mem::w32(0x80003130, 0x933E0000);  // IPC buffer
    mem::w32(0x80003134, 0x93400000);
    mem::w32(0x80003138, 0x00000011);  // Hollywood revision
    mem::w32(0x80003140, (ios << 16) | 0xFFFF);
    mem::w32(0x80003144, 0x00062507);
    mem::w32(0x80003158, 0x0000FF16);
    mem::w32(0x8000315C, 0x80);
    mem::w32(0x80003188, (ios << 16) | 0xFFFF);
    memcpy(mem::virt(0x80003180), bootbin.data(), 4);
    // System time bias (s64) added by __OSGetSystemTime to the time base.
    mem::w32(0x800030D8, 0);
    mem::w32(0x800030DC, 0);

    info.title_id = tmd.size() >= 0x1E4 ? ((uint64_t)be32(&tmd[0x18C]) << 32 | be32(&tmd[0x190])) : 0x0001000052565350ull;
    LOG_INFO("boot: entry %08X, IOS%u, title %016llX, FST %08X (%u bytes)", info.entry, ios,
             (unsigned long long)info.title_id, fst_addr, fst_size);
    return true;
}

}  // namespace boot
