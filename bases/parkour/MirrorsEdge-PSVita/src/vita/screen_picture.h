#pragma once
#include <psp2/display.h>
#include <psp2/gxm.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace amr::vita {

// The picture on the display, as a PPM. Call it with no frame in work. It stops the program while the card writes. Null, or what failed.
inline const char* write_screen_picture(const char* path) {
    sceGxmDisplayQueueFinish();
    SceDisplayFrameBuf fb{};
    fb.size = sizeof fb;
    if (sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_IMMEDIATE) < 0 || !fb.base || fb.pixelformat != SCE_DISPLAY_PIXELFORMAT_A8B8G8R8 ||
        fb.width != 960 || fb.height != 544 || fb.pitch < fb.width)
        return "cannot read route frame";
    auto* file = std::fopen(path, "wb");
    if (!file) return "cannot create route screenshot";
    std::setvbuf(file, nullptr, _IOFBF, 64 * 1024);
    std::fprintf(file, "P6\n960 544\n255\n");
    uint8_t rgb[960 * 3];
    for (unsigned y = 0; y < 544; ++y) {
        auto* src = static_cast<const uint8_t*>(fb.base) + y * fb.pitch * 4;
        for (unsigned x = 0; x < 960; ++x) std::memcpy(rgb + 3 * x, src + 4 * x, 3);
        if (std::fwrite(rgb, 1, sizeof rgb, file) != sizeof rgb) break;
    }
    const bool error = std::ferror(file);
    return std::fclose(file) || error ? "short screenshot" : nullptr;
}

}  // namespace amr::vita
